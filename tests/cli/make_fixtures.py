#!/usr/bin/env python3
"""TieDirect CLI/e2e 测试夹具生成器（tests/cli/make_fixtures.py）。

全部夹具由本脚本在跑套件时现场生成，不提交二进制夹具；只用 Python
标准库 + 本机系统工具（openssl、aarch64-linux-gnu-gcc；缺失时报清
楚的错）。生成的最小 .so 若无交叉编译器则退化为手工拼的最小 ELF
（e_machine=183，仅供 verify-apk 的结构检查用）。

夹具（写到 <out_dir>/）：
  good.apk        完整签名（v1+v2+v3）、.so 对齐、AXML 正常、无 dex → PASS
  tampered.apk    good 的 .so 数据被改 1 字节 → v1/v2 摘要 FAIL
  no_signature.apk 未签名 ZIP → v1/v2/v3 FAIL
  with_dex.apk    完整签名但含 classes.dex（hasCode=false）→ dex 项 FAIL
  misaligned.apk  完整签名但 .so 未对齐 → .so 对齐 FAIL
  bad_libname.apk 完整签名但 lib_name 指向不存在的 .so → Manifest FAIL
  not_a_zip.bin   纯文本 → verify-apk 退出码 2
"""
import base64
import binascii
import hashlib
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

ANDROID_NS_URI = "http://schemas.android.com/apk/res/android"


def u16(n):
    return struct.pack("<H", n & 0xFFFF)


def u32(n):
    return struct.pack("<I", n & 0xFFFFFFFF)


def u64(n):
    return struct.pack("<Q", n & 0xFFFFFFFFFFFFFFFF)


def lp32(b):
    return u32(len(b)) + b


def lp64(b):
    return u64(len(b)) + b


# ---------------------------------------------------------------------------
# AXML 最小写器（与 src/cli/cmd_verify_apk.cpp 的解析器同一子集）
# ---------------------------------------------------------------------------
class AxmlBuilder:
    def __init__(self):
        self.strings = []

    def s(self, text):
        if text not in self.strings:
            self.strings.append(text)
        return self.strings.index(text)

    def string_pool(self):
        count = len(self.strings)
        offsets = []
        data = b""
        for text in self.strings:
            offsets.append(len(data))
            raw = text.encode("utf-8")
            data += bytes([len(raw)]) + raw + b"\x00"
        strings_start = 28 + 4 * count
        body = u32(count) + u32(0) + u32(0x100) + u32(strings_start) + u32(0)
        for off in offsets:
            body += u32(off)
        body += data
        while len(body) % 4 != 0:
            body += b"\x00"
        return struct.pack("<HHI", 0x0001, 28, 8 + len(body)) + body

    def ns_chunk(self, start, prefix, uri):
        body = u32(1) + u32(0xFFFFFFFF) + u32(prefix) + u32(uri)
        return struct.pack("<HHI", 0x0100 if start else 0x0101, 16,
                           8 + len(body)) + body

    # D-INT-21: resource map (0x0180), one u32 per string-pool entry,
    # indexed by pool index. Same verified table as src/manifest/axml.cpp
    # (AOSP public.xml + real aapt APKs); unknown names map to 0.
    def resource_map(self):
        table = {
            "theme": 0x01010000, "label": 0x01010001,
            "icon": 0x01010002, "name": 0x01010003,
            "manageSpaceActivity": 0x01010004,
            "permission": 0x01010006, "protectionLevel": 0x01010009,
            "permissionGroup": 0x0101000a, "sharedUserId": 0x0101000b,
            "hasCode": 0x0101000c, "persistent": 0x0101000d,
            "enabled": 0x0101000e, "debuggable": 0x0101000f,
            "exported": 0x01010010, "process": 0x01010011,
            "taskAffinity": 0x01010012, "multiprocess": 0x01010013,
            "authorities": 0x01010018, "grantUriPermissions": 0x0101001b,
            "launchMode": 0x0101001d, "screenOrientation": 0x0101001e,
            "configChanges": 0x0101001f, "description": 0x01010020,
            "value": 0x01010024, "resource": 0x01010025,
            "mimeType": 0x01010026, "scheme": 0x01010027,
            "host": 0x01010028, "pathPattern": 0x0101002c,
            "glEsVersion": 0x01010281, "targetActivity": 0x01010202,
            "minSdkVersion": 0x0101020c, "versionCode": 0x0101021b,
            "versionName": 0x0101021c, "windowSoftInputMode": 0x0101022b,
            "targetSdkVersion": 0x01010270, "allowBackup": 0x01010280,
            "largeHeap": 0x0101035a, "supportsRtl": 0x010103af,
            "extractNativeLibs": 0x010104ea,
            "usesCleartextTraffic": 0x010104ec,
            "resizeableActivity": 0x010104f6,
            "directBootAware": 0x01010505,
            "compileSdkVersion": 0x01010572,
            "compileSdkVersionCodename": 0x01010573,
            "appComponentFactory": 0x0101057a,
            "requestLegacyExternalStorage": 0x01010603,
        }
        body = b"".join(u32(table.get(s, 0)) for s in self.strings)
        return struct.pack("<HHI", 0x0180, 8, 8 + len(body)) + body

    def start_element(self, name, attrs):
        # attrs: list of (ns_idx_or_-1, name_idx, (type, value))
        # type: 'string' | 'int' | 'bool'
        attr_bytes = b""
        for ns_idx, name_idx, (typ, value) in attrs:
            if typ == "string":
                raw = value
                data_type = 0x03
                data = value
            elif typ == "int":
                raw = -1
                data_type = 0x10
                data = value & 0xFFFFFFFF
            else:  # bool
                raw = -1
                data_type = 0x12
                data = 0xFFFFFFFF if value else 0
            attr_bytes += struct.pack("<iii", ns_idx, name_idx, raw)
            attr_bytes += struct.pack("<HBBI", 8, 0, data_type, data)
        body = u32(1) + u32(0xFFFFFFFF) + struct.pack("<i", -1) + u32(name)
        # D-INT-20: attributeStart is 20, relative to the end of the
        # 16-byte node header (aapt ground truth), not 36.
        body += struct.pack("<HHHHHH", 20, 20, len(attrs), 0, 0, 0)
        body += attr_bytes
        return struct.pack("<HHI", 0x0102, 16, 8 + len(body)) + body

    def end_element(self, name):
        body = u32(1) + u32(0xFFFFFFFF) + struct.pack("<i", -1) + u32(name)
        return struct.pack("<HHI", 0x0103, 16, 8 + len(body)) + body


def build_axml(package, min_sdk, target_sdk, has_code, lib_name,
               permissions, label="greeting"):
    b = AxmlBuilder()
    android = b.s(ANDROID_NS_URI)
    chunks = []
    chunks.append(b.ns_chunk(True, b.s("android"), android))
    manifest_attrs = [( -1, b.s("package"), ("string", b.s(package)))]
    chunks.append(b.start_element(b.s("manifest"), manifest_attrs))
    chunks.append(b.start_element(b.s("uses-sdk"), [
        (android, b.s("minSdkVersion"), ("int", min_sdk)),
        (android, b.s("targetSdkVersion"), ("int", target_sdk)),
    ]))
    chunks.append(b.end_element(b.s("uses-sdk")))
    for perm in permissions:
        chunks.append(b.start_element(b.s("uses-permission"), [
            (android, b.s("name"), ("string", b.s(perm))),
        ]))
        chunks.append(b.end_element(b.s("uses-permission")))
    chunks.append(b.start_element(b.s("application"), [
        (android, b.s("hasCode"), ("bool", has_code)),
        (android, b.s("label"), ("string", b.s(label))),
    ]))
    chunks.append(b.start_element(b.s("activity"), [
        (android, b.s("name"), ("string", b.s("android.app.NativeActivity"))),
        # D-INT-23：targetSdk 31+ 时带 intent-filter 的 activity 必须
        # 显式声明 exported，主 Activity 为启动入口，取 true。
        (android, b.s("exported"), ("bool", True)),
        # D-INT-22：三者必须是整数（aapt 同款；PackageParser 用 getInt
        # 读，字符串会抛 NumberFormatException）。configChanges 位掩码
        # 0x0FA0 = orientation|keyboardHidden|screenSize|
        # smallestScreenSize|screenLayout|uiMode；launchMode singleTop=1；
        # screenOrientation unspecified=-1。
        (android, b.s("configChanges"), ("int", 0x0FA0)),
        (android, b.s("launchMode"), ("int", 1)),
        (android, b.s("screenOrientation"), ("int", -1)),
    ]))
    chunks.append(b.start_element(b.s("meta-data"), [
        (android, b.s("name"), ("string", b.s("android.app.lib_name"))),
        (android, b.s("value"), ("string", b.s(lib_name))),
    ]))
    chunks.append(b.end_element(b.s("meta-data")))
    chunks.append(b.start_element(b.s("intent-filter"), []))
    chunks.append(b.start_element(b.s("action"), [
        (android, b.s("name"), ("string", b.s("android.intent.action.MAIN"))),
    ]))
    chunks.append(b.end_element(b.s("action")))
    chunks.append(b.start_element(b.s("category"), [
        (android, b.s("name"),
         ("string", b.s("android.intent.category.LAUNCHER"))),
    ]))
    chunks.append(b.end_element(b.s("category")))
    chunks.append(b.end_element(b.s("intent-filter")))
    chunks.append(b.end_element(b.s("activity")))
    chunks.append(b.end_element(b.s("application")))
    chunks.append(b.end_element(b.s("manifest")))
    chunks.append(b.ns_chunk(False, b.s("android"), android))
    pool = b.string_pool()
    body = pool + b.resource_map() + b"".join(chunks)
    return struct.pack("<HHI", 0x0003, 8, 8 + len(body)) + body


# ---------------------------------------------------------------------------
# ZIP 手工写器（定序、定戳 1980-01-01、.so 可指定页对齐）
# ---------------------------------------------------------------------------
def deflate_raw(data):
    co = zlib.compressobj(6, zlib.DEFLATED, -15)
    return co.compress(data) + co.flush()


class ZipWriter:
    def __init__(self):
        self.entries = []  # (name, data, method, align)

    def add(self, name, data, method=0, align=1):
        self.entries.append((name, data, method, align))

    def build(self):
        out = bytearray()
        central = []
        for name, data, method, align in self.entries:
            raw = data if method == 0 else deflate_raw(data)
            name_b = name.encode("utf-8")
            local_off = len(out)
            # 对齐：用本地 extra 字段补 0 字节。
            extra_len = 0
            if align > 1:
                data_off = local_off + 30 + len(name_b)
                pad = (-data_off) % align
                extra_len = pad
            crc = binascii.crc32(data) & 0xFFFFFFFF
            out += struct.pack("<IHHHHHIIIHH", 0x04034B50, 20, 0, method, 0,
                               0x21, crc, len(raw), len(data), len(name_b),
                               extra_len)
            out += name_b + b"\x00" * extra_len + raw
            central.append((name_b, method, crc, len(raw), len(data),
                            extra_len, local_off))
        cd_off = len(out)
        for name_b, method, crc, comp, uncomp, extra_len, local_off in central:
            out += struct.pack("<IHHHHHHIIIHHHHHII", 0x02014B50, 20, 20, 0,
                               method, 0, 0x21, crc, comp, uncomp,
                               len(name_b), extra_len, 0, 0, 0, 0, local_off)
            out += name_b + b"\x00" * extra_len
        cd_size = len(out) - cd_off
        out += struct.pack("<IHHHHIIH", 0x06054B50, 0, 0, len(central),
                           len(central), cd_size, cd_off, 0)
        return bytes(out), cd_off


# ---------------------------------------------------------------------------
# v1/v2/v3 签名
# ---------------------------------------------------------------------------
def run(cmd, input_bytes=None):
    p = subprocess.run(cmd, input=input_bytes, capture_output=True)
    if p.returncode != 0:
        raise RuntimeError("命令失败 %s：%s" % (cmd, p.stderr.decode(
            "utf-8", "replace")))
    return p.stdout


def make_key_cert(workdir):
    key = os.path.join(workdir, "test.key")
    cert = os.path.join(workdir, "test.crt")
    run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-keyout", key,
         "-out", cert, "-days", "3650", "-nodes", "-subj",
         "/CN=TieDirect Test/O=TieDirect"])
    return key, cert


def cert_der(cert_pem):
    out = run(["openssl", "x509", "-in", cert_pem, "-outform", "DER"])
    return out


def sign_rsa(key_pem, data):
    # pkeyutl -sign -pkeyopt digest:sha256 要求输入即 SHA-256 摘要
    #（它只做 DigestInfo 包装 + RSA 私钥运算）。
    digest = hashlib.sha256(data).digest()
    return run(["openssl", "pkeyutl", "-sign", "-inkey", key_pem,
                "-pkeyopt", "digest:sha256"], input_bytes=digest)


def v2_content_digest(sections):
    # sections = 三段摘要输入（[块前][中央目录][EOCD]；EOCD 的 cd_offset
    # 须已是块偏移，见 sign_apk 的两段式）。终值：0x5A || 块数 || 各块
    # 摘要直接拼接。
    # D-INT-19：分块按段切（每段各自按 1 MiB 切块），不得跨段拼流再切；
    # 跨段切块只得 1 块，Android 按段切得 3 块，摘要对不上
    #（"CHUNKED_SHA256 digest mismatch"）。
    # D-INT-15：此前只对块前内容算且给每块摘要加长度前缀，与 verifier
    # 的同错约定互相印证，真实签名器按规范算三段才暴露。
    chunk_digests = []
    for content in sections:
        for off in range(0, len(content), 1024 * 1024):
            chunk = content[off:off + 1024 * 1024]
            chunk_digests.append(
                hashlib.sha256(b"\xa5" + u32(len(chunk)) + chunk).digest())
    buf = b"\x5a" + u32(len(chunk_digests))
    for d in chunk_digests:
        buf += d
    return hashlib.sha256(buf).digest()


# APK Signature Scheme v2/v3 signature algorithm IDs (D-INT-18):
# 0x0101 = RSASSA-PSS + SHA-256, 0x0103 = RSASSA-PKCS1-v1_5 + SHA-256.
# The fixtures sign PKCS#1 v1.5, so the ID is 0x0103; 0x0101 made
# Android verify the PKCS#1 bytes as PSS and reject the APK.
SIG_ALG_RSA_PKCS1_SHA256 = 0x0103


def build_v2_value(digest, cert, sig, spki):
    digests = lp32(u32(SIG_ALG_RSA_PKCS1_SHA256) + lp32(digest))
    certs = lp32(cert)
    signed_data = lp32(digests) + lp32(certs) + lp32(b"")
    signatures = lp32(u32(SIG_ALG_RSA_PKCS1_SHA256) + lp32(sig))
    # Public key 字段是 SubjectPublicKeyInfo，不是证书本身（D-INT-17；
    # 此前写证书，Android 按 SPKI 解析会失败）。
    public_key = lp32(spki)
    signer = lp32(signed_data) + lp32(signatures) + lp32(public_key)
    # v2 值 = Lp(signers 序列)，序列内一项 Lp(signer)（D-INT-17；此前
    # 只有内层 Lp，缺外层长度前缀，Android 读 signers 序列时错位）。
    return lp32(lp32(signer))


def build_v3_value(digest, cert, sig, spki, min_sdk=26, max_sdk=35):
    digests = lp32(u32(SIG_ALG_RSA_PKCS1_SHA256) + lp32(digest))
    certs = lp32(cert)
    signed_data = (lp32(digests) + lp32(certs) + u32(min_sdk) + u32(max_sdk)
                   + lp32(b""))
    signatures = lp32(u32(SIG_ALG_RSA_PKCS1_SHA256) + lp32(sig))
    public_key = lp32(spki)
    signer = (lp32(signed_data) + u32(min_sdk) + u32(max_sdk)
              + lp32(signatures) + lp32(public_key))
    return lp32(u32(len(signer)) + signer)


def build_signing_block(pairs):
    body = b""
    for id_, value in pairs:
        body += u64(4 + len(value)) + u32(id_) + value
    # 规范：size = 除首个 size 字段外的块长度（pairs + 尾 size + magic）。
    # D-INT-13：此前写成总长（含首字段），与 verifier 的同错约定互相印证，
    # 真实签名器按规范写，verifier 反而误报“缺 APK Signing Block”。
    size = len(body) + 8 + 16
    return u64(size) + body + u64(size) + b"APK Sig Block 42"


def spki_der(cert_pem):
    # 证书里的 SubjectPublicKeyInfo（DER），v2/v3 signer 的 public key
    # 字段就写它（D-INT-17）。
    pub_pem = run(["openssl", "x509", "-in", cert_pem, "-pubkey", "-noout"])
    return run(["openssl", "pkey", "-pubin", "-inform", "PEM",
                "-outform", "DER"], input_bytes=pub_pem)


def sign_apk(unsigned_zip, cd_off, key_pem, cert_der_bytes, spki_der_bytes):
    # 两段式（与签名器 sign_apk 一致）：第 1 遍零摘要拼块，只为量块大小
    #（RSA 签名长度固定，块大小与摘要值无关）；内容摘要对 [块前][中央目录]
    # [EOCD（cd_offset 调为最终值 cd_off + block_size）] 算；第 2 遍用真实
    # 摘要重签。
    eocd = unsigned_zip.rfind(b"PK\x05\x06")
    zero_block = build_signing_block([
        (0x7109871A, build_v2_value(bytes(32), cert_der_bytes, b"\x00" * 256,
                                   spki_der_bytes)),
        (0xF05368C0, build_v3_value(bytes(32), cert_der_bytes, b"\x00" * 256,
                                   spki_der_bytes)),
    ])
    eocd_adj = bytearray(unsigned_zip[eocd:])
    # D-INT-19: the digest EOCD's cd_offset is the signing-block offset
    # (cd_off), not the final central-directory offset (cd_off + block).
    struct.pack_into("<I", eocd_adj, 16, cd_off)
    digest = v2_content_digest([unsigned_zip[:cd_off],
                                unsigned_zip[cd_off:eocd],
                                bytes(eocd_adj)])
    # 先拼 signed_data 再签名（v2 与 v3 的 signed_data 形态不同，各签一次）。
    digests = lp32(u32(SIG_ALG_RSA_PKCS1_SHA256) + lp32(digest))
    certs = lp32(cert_der_bytes)
    v2_sd = lp32(digests) + lp32(certs) + lp32(b"")
    v2_sig = sign_rsa(key_pem, v2_sd)
    v2_value = build_v2_value(digest, cert_der_bytes, v2_sig, spki_der_bytes)
    v3_sd = (lp32(digests) + lp32(certs) + u32(26) + u32(35) + lp32(b""))
    v3_sig = sign_rsa(key_pem, v3_sd)
    v3_value = build_v3_value(digest, cert_der_bytes, v3_sig, spki_der_bytes)
    block = build_signing_block([(0x7109871A, v2_value),
                                 (0xF05368C0, v3_value)])
    new_zip = (unsigned_zip[:cd_off] + block + unsigned_zip[cd_off:])
    # EOCD 的 cd_offset 后移一个 block 长度。
    eocd = new_zip.rfind(b"PK\x05\x06")
    new_zip = (new_zip[:eocd + 16] + u32(cd_off + len(block))
               + new_zip[eocd + 20:])
    return new_zip


def manifest_mf(entries):
    # entries: [(name, uncompressed bytes)]，按 ZIP 顺序
    out = "Manifest-Version: 1.0\r\nCreated-By: tiecc 0.0.1-dev\r\n\r\n"
    for name, data in entries:
        digest = base64.b64encode(hashlib.sha256(data).digest()).decode()
        out += "Name: %s\r\nSHA-256-Digest: %s\r\n\r\n" % (name, digest)
    return out.encode("utf-8")


def sf_file(mf_bytes, entries):
    digest = base64.b64encode(hashlib.sha256(mf_bytes).digest()).decode()
    out = ("Signature-Version: 1.0\r\nCreated-By: tiecc 0.0.1-dev\r\n"
           "SHA-256-Digest-Manifest: %s\r\n\r\n" % digest)
    for name, data in entries:
        d = base64.b64encode(hashlib.sha256(data).digest()).decode()
        out += "Name: %s\r\nSHA-256-Digest: %s\r\n\r\n" % (name, d)
    return out.encode("utf-8")


def make_so(workdir):
    """真实 AArch64 .so（交叉编译器可用时）；否则手工最小 ELF。"""
    src = os.path.join(workdir, "greeting.c")
    with open(src, "w") as f:
        f.write("void ANativeActivity_onCreate(void *a, void *b, long c) "
                "{ (void)a; (void)b; (void)c; }\n")
    so_path = os.path.join(workdir, "libgreeting.so")
    gcc = shutil.which("aarch64-linux-gnu-gcc")
    if gcc:
        run([gcc, "-shared", "-fPIC", "-o", so_path, src])
        with open(so_path, "rb") as f:
            return f.read()
    # 手工最小 ELF64 共享库头（e_machine=183，仅供结构检查）。
    eh = struct.pack(
        "<16sHHIQQQIHHHHHH", b"\x7fELF\x02\x01\x01\x00" + b"\x00" * 8,
        3, 183, 1, 0, 0, 0, 0, 64, 0, 0, 0, 0, 0)
    return eh + b"\x00" * 256


def build_apk(workdir, out_path, *, with_dex=False, align_so=True,
              lib_name="greeting", package="com.example.greeting",
              sign=True, tamper=False):
    key_pem, cert_pem = make_key_cert(workdir)
    cert = cert_der(cert_pem)
    axml = build_axml(package, 26, 35, False, lib_name, [])
    so = make_so(workdir)
    zw = ZipWriter()
    zw.add("AndroidManifest.xml", axml, method=8)
    zw.add("lib/arm64-v8a/libgreeting.so", so, method=0,
           align=4096 if align_so else 4095)
    dex = b"\x64\x65\x78\x0a\x30\x33\x39\x00" + b"\x00" * 64
    if with_dex:
        zw.add("classes.dex", dex, method=0)
    signed_entries = [("AndroidManifest.xml", axml),
                      ("lib/arm64-v8a/libgreeting.so", so)]
    if with_dex:
        signed_entries.append(("classes.dex", dex))
    if sign:
        mf = manifest_mf(signed_entries)
        sf = sf_file(mf, signed_entries)
        rsa_path = os.path.join(workdir, "TIECC.RSA")
        sf_path = os.path.join(workdir, "TIECC.SF")
        with open(sf_path, "wb") as f:
            f.write(sf)
        run(["openssl", "cms", "-sign", "-binary", "-in", sf_path,
             "-signer", cert_pem, "-inkey", key_pem, "-outform", "DER",
             "-out", rsa_path, "-md", "sha256"])
        with open(rsa_path, "rb") as f:
            rsa = f.read()
        zw.add("META-INF/MANIFEST.MF", mf, method=0)
        zw.add("META-INF/TIECC.SF", sf, method=0)
        zw.add("META-INF/TIECC.RSA", rsa, method=0)
    unsigned_zip, cd_off = zw.build()
    final = sign_apk(unsigned_zip, cd_off, key_pem, cert,
                     spki_der(cert_pem)) if sign else unsigned_zip
    if tamper:
        # 改 .so 数据区 1 字节：定位本地文件头 → 数据起始偏移。
        pos = final.find(b"lib/arm64-v8a/libgreeting.so")
        lh_start = final.rfind(b"PK\x03\x04", 0, pos)
        extra_len = struct.unpack("<H", final[lh_start + 28:lh_start + 30])[0]
        data_off = pos + len("lib/arm64-v8a/libgreeting.so") + extra_len
        buf = bytearray(final)
        buf[data_off] ^= 0xFF
        final = bytes(buf)
    with open(out_path, "wb") as f:
        f.write(final)
    return out_path


def main():
    out_dir = sys.argv[1]
    os.makedirs(out_dir, exist_ok=True)
    workdir = tempfile.mkdtemp(prefix="tiecc-fixtures-")
    try:
        build_apk(workdir, os.path.join(out_dir, "good.apk"))
        build_apk(workdir, os.path.join(out_dir, "tampered.apk"),
                  tamper=True)
        build_apk(workdir, os.path.join(out_dir, "no_signature.apk"),
                  sign=False)
        build_apk(workdir, os.path.join(out_dir, "with_dex.apk"),
                  with_dex=True)
        build_apk(workdir, os.path.join(out_dir, "misaligned.apk"),
                  align_so=False)
        build_apk(workdir, os.path.join(out_dir, "bad_libname.apk"),
                  lib_name="other")
        with open(os.path.join(out_dir, "not_a_zip.bin"), "w") as f:
            f.write("this is not a zip file\n")
    finally:
        shutil.rmtree(workdir, ignore_errors=True)
    print("fixtures written to %s" % out_dir)


if __name__ == "__main__":
    main()

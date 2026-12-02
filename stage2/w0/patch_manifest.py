#!/usr/bin/env python3
"""W0：把 AXML 清单里 <application> 的 android:hasCode 由 false 翻成 true。

为什么必须翻：第 1 阶段的 manifest_gen 写死 hasCode=false（无 DEX）；
W0 的 APK 带 classes.dex，hasCode=false 时安装器不给应用建类加载器，
FindClass 找不到 Probe（设计 MFT-342 把“DEX 存在但 hasCode=false”
定为错误）。翻法是原地改 4 字节（布尔值 0 -> 1），文件长度不变，
其余偏移全部有效。

定位法（不依赖字符串池）：按 chunk 顺序走，0x0180 资源图按名字索引
查资源 ID；0x0102 start element 的属性里资源 ID == 0x0101000c 的
就是 hasCode。断言：恰好一处、dataType == 0x12（TYPE_INT_BOOLEAN）、
原值 0。改完输出新文件，并打印改动位置供复核。

用法：python3 patch_manifest.py <in.axml> <out.axml>
"""
import struct
import sys

HASCODE_RES_ID = 0x0101000c
TYPE_INT_BOOLEAN = 0x12


def u16(d, o):
    return struct.unpack_from("<H", d, o)[0]


def u32(d, o):
    return struct.unpack_from("<I", d, o)[0]


def main():
    src, dst = sys.argv[1], sys.argv[2]
    data = bytearray(open(src, "rb").read())
    size = len(data)
    if u16(data, 0) != 0x0003:
        raise SystemExit("not an AXML file (type != 0x0003)")

    res_map = []
    off = 8  # 跳过文件头（type/headerSize/size）
    patched = []
    while off + 8 <= size:
        ctype = u16(data, off)
        csize = u32(data, off + 4)
        if csize < 8 or off + csize > size:
            raise SystemExit(f"AXML chunk 越界：off={off} type={ctype:#x} size={csize}")
        if ctype == 0x0180:  # resource map
            hdr = u16(data, off + 2)
            n = (csize - hdr) // 4
            res_map = [u32(data, off + hdr + 4 * i) for i in range(n)]
        elif ctype == 0x0102:  # start element
            # 布局（chunk 相对偏移）：20 name/24 attrStart/26 attrSize/28 attrCount；
            # 属性在 off+16+attrStart，每项 20 字节：0 ns/4 name/8 raw/12 size/14 res0/15 type/16 data。
            attr_start = u16(data, off + 24)
            attr_size = u16(data, off + 26)
            attr_count = u16(data, off + 28)
            for a in range(attr_count):
                aoff = off + 16 + attr_start + a * attr_size
                name_idx = u32(data, aoff + 4)
                res_id = res_map[name_idx] if 0 <= name_idx < len(res_map) else 0
                if res_id == HASCODE_RES_ID:
                    dtype = data[aoff + 15]
                    value = u32(data, aoff + 16)
                    if dtype != TYPE_INT_BOOLEAN:
                        raise SystemExit(
                            f"hasCode dataType != 0x12：{dtype:#x}（aoff={aoff}）")
                    if value != 0:
                        raise SystemExit(f"hasCode 原值不是 0：{value}（aoff={aoff}）")
                    struct.pack_into("<I", data, aoff + 16, 1)
                    patched.append(aoff + 16)
        off += csize

    if len(patched) != 1:
        raise SystemExit(f"hasCode 应恰好一处，实际 {len(patched)} 处")
    open(dst, "wb").write(bytes(data))
    print(f"patched hasCode false->true at file offset {patched[0]} "
          f"({len(data)} bytes, len unchanged)")


if __name__ == "__main__":
    main()

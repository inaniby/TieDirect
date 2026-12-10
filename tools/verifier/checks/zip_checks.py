"""ZIP/APK checks Z1-Z3 (design STAGE4-VERIFIER-DESIGN.md §4.5).

Dual channel (design §3.4): Z1 parses the ZIP container with the
independent ``zip_reader`` (per the ZIP APPNOTE) and cross-checks the
4-byte-alignment part against ``zipalign -c 4``; Z2 parses the APK Signing
Block itself (APK Signature Scheme v2/v3 spec) and cross-checks each
scheme against ``apksigner verify --verbose``; Z3 is ``zipalign -c 4``
itself. A missing tool is TOOL-MISSING; a self-parse/tool disagreement is
TOOL-DIVERGENCE.

Two facts about the available tools, verified 2026-12-11 before writing
this module (do not "fix" them away):

* This zipalign (build-tools r34) has no ``-P`` option and its ``-p``
  page-aligns .so files to 4K, not 16K: ``zipalign -c -p 4`` passes a
  package whose .so sits at data offset 4096. So zipalign can only
  cross-check the 4-byte part of Z1; the 16K .so/dex rule is self-parse
  only, and a zipalign PASS must never be read as contradicting a 16K
  self-parse INFO (they check different properties). 16K is INFO, not
  FAIL: the device-verified vl3-dual pipeline only 4K-aligns (see Z1).
* ``apksigner verify --verbose`` prints per-scheme lines
  ``Verified using v1 scheme (JAR signing): false`` /
  ``Verified using v2 scheme (APK Signature Scheme v2): true`` /
  ``Verified using v3 scheme (APK Signature Scheme v3): true``.
  v1 false is the known self-sign form (V-0 §5: all four probe packages
  are v1=false/v2=true/v3=true) and is INFO, never FAIL.

Tool-missing rule used here: when the self-parse channel already fails,
the missing tool is noted in the FAIL evidence (the run already fails);
when self-parse passes but the tool cannot be consulted, a TOOL-MISSING
finding is appended.
"""
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

import zip_reader
from checker import (
    Finding, register, FAIL_SEVERITIES,
    SEVERITY_PASS, SEVERITY_FAIL, SEVERITY_INFO,
    SEVERITY_TOOL_MISSING, SEVERITY_TOOL_DIVERGENCE,
)
from external_tools import run_tool, ToolMissingError

_TOOLS_DIR = os.path.expanduser(
    "~/workspace/aster-tiecode-plugin/tools/android-14")
APKSIGNER = os.path.join(_TOOLS_DIR, "apksigner")
ZIPALIGN = os.path.join(_TOOLS_DIR, "zipalign")

# APK Signing Block (APK Signature Scheme v2/v3 spec): 24-byte footer before
# the central directory is [uint64 block size][16-byte magic]; the size
# counts the block excluding the leading size field itself, so the block
# starts at central_directory_offset - size - 8. Inside, id-value pairs
# are [uint64 length][uint32 id][value]; length counts id + value.
SIGNING_BLOCK_MAGIC = b"APK Sig Block 42"
SIGNING_ID_V2 = 0x7109871A
SIGNING_ID_V3 = 0xF05368C0
SIGNING_ID_V3_1 = 0x1B93AD61

_SCHEME_RE = re.compile(
    r"Verified using v(\d+(?:\.\d+)?) scheme .*?: (true|false)")

# Expected ZIP entry order (design §4.5 Z1). Names outside these groups are
# not order-checked (they are listed in the PASS evidence when present).
_GROUP_NAMES = ("AndroidManifest.xml", "resources.arsc")


def _group_rank(name):
    if name == "AndroidManifest.xml":
        return 0
    if name == "resources.arsc":
        return 1
    if name.startswith("res/"):
        return 2
    if name.startswith("assets/"):
        return 3
    if name.startswith("lib/"):
        return 4
    if name.endswith(".dex"):
        return 5
    if name.startswith("META-INF/"):
        return 6
    return None


def _not_apk(check_id):
    return [Finding(
        id=check_id, severity=SEVERITY_FAIL,
        expected="Z checks run on an APK target",
        actual="target kind is not apk (Z1-Z3 are APK container checks)")]


def _load_zip(ctx, check_id):
    """(entries, raw, early_findings_or_None). The parse error is cached,
    but the findings are built fresh per check id (see _load_table in
    arsc_checks.py for why the id must not be cached)."""
    cached = ctx.cache("zip_entries")
    if cached is None:
        try:
            entries, raw = zip_reader.read_zip(ctx.target_path)
            cached = (entries, raw, None)
        except (ValueError, OSError, struct.error) as exc:
            cached = (None, None, "%s: %s" % (type(exc).__name__, exc))
        ctx.cache("zip_entries", cached)
    entries, raw, error = cached
    if error is not None:
        return None, None, [Finding(
            id=check_id, severity=SEVERITY_FAIL,
            expected="ZIP container parses per the ZIP APPNOTE",
            actual="ZIP does not parse: %s" % error)]
    return entries, raw, None


def _run_zipalign(ctx):
    """(status, detail) for `zipalign -c 4`; status is 'ok', 'bad' or
    'missing'. Cached on the context: Z1 and Z3 share one invocation."""
    cached = ctx.cache("zip_zipalign_c4")
    if cached is not None:
        return cached
    try:
        rc, out, err = run_tool([ZIPALIGN, "-c", "4", ctx.target_path])
    except ToolMissingError:
        result = ("missing", "zipalign not found at %s" % ZIPALIGN)
        ctx.cache("zip_zipalign_c4", result)
        return result
    if rc == 0:
        result = ("ok", "zipalign -c 4: exit 0")
    else:
        result = ("bad", "zipalign -c 4: exit %d: %s" % (
            rc, ((out or "") + (err or "")).strip()))
    ctx.cache("zip_zipalign_c4", result)
    return result


@register("V-CHK-Z1", ("Z",))
def check_z1(ctx):
    """Z1: ZIP ordering and alignment — entries ordered Manifest -> arsc ->
    res/ -> assets/ -> lib/ -> dex -> META-INF; stored entries 4-byte aligned
    (FAIL if not: the zipalign -c 4 requirement). .so/.dex 4K/16K alignment
    is INFO, not FAIL (V-6 finding, 2026-12-11: the device-verified vl3-dual
    pipeline 4K-aligns .so but only 4-byte-aligns dex, and both run on the
    device; only the icon-fix pipeline does 16K; 4K/16K is best practice for
    mmap, not a hard requirement here). Ground truth: ZIP APPNOTE; zipalign
    -c 4 cross-checks only the 4-byte part (see the module docstring: this
    zipalign cannot check 16K)."""
    check_id = "V-CHK-Z1"
    if ctx.kind != "apk":
        return _not_apk(check_id)
    entries, _raw, early = _load_zip(ctx, check_id)
    if early is not None:
        return early
    findings = []
    names = [e.name for e in entries]
    if "AndroidManifest.xml" not in names:
        findings.append(Finding(
            id=check_id, severity=SEVERITY_FAIL,
            expected="AndroidManifest.xml present as the first entry",
            actual="no AndroidManifest.xml in the APK"))
    ranked = [(i, e.name, _group_rank(e.name)) for i, e in enumerate(entries)]
    ranked = [(i, n, r) for (i, n, r) in ranked if r is not None]
    for (i0, n0, r0), (i1, n1, r1) in zip(ranked, ranked[1:]):
        if r1 < r0:
            findings.append(Finding(
                id=check_id, severity=SEVERITY_FAIL,
                expected="ZIP entries ordered Manifest -> arsc -> res/ -> "
                         "assets/ -> lib/ -> dex -> META-INF",
                actual="order inversion: %s (group %d) after %s (group %d)" % (
                    n1, r1, n0, r0),
                evidence="entry order: %s" % names))
    for prev, cur in zip(entries, entries[1:]):
        if cur.local_header_offset < prev.local_header_offset:
            findings.append(Finding(
                id=check_id, severity=SEVERITY_FAIL,
                expected="local header offsets increase in central-directory order",
                actual="%s local header at %d before %s at %d" % (
                    cur.name, cur.local_header_offset,
                    prev.name, prev.local_header_offset)))
    self_4byte_ok = True
    for entry in entries:
        if entry.name.endswith(".so") or entry.name.endswith(".dex"):
            # .so/.dex alignment is INFO, not FAIL (V-6 finding, 2026-12-11):
            # the device-verified vl3-dual pipeline 4K-aligns .so (4096) but
            # only 4-byte-aligns dex (webview dex at 161192, remainder 1448
            # mod 4096), and both run on the device; only the icon-fix
            # pipeline does 16K. 4-byte alignment is the hard requirement
            # (zipalign -c 4); 4K/16K is best practice for mmap.
            if entry.data_offset % 4 != 0:
                self_4byte_ok = False
                findings.append(Finding(
                    id=check_id, severity=SEVERITY_FAIL,
                    expected="%s data offset 4-byte aligned" % entry.name,
                    actual="data offset %d (remainder %d mod 4)" % (
                        entry.data_offset, entry.data_offset % 4),
                    evidence="local_header_offset=%d method=%d" % (
                        entry.local_header_offset, entry.method)))
            elif entry.data_offset % 4096 != 0:
                findings.append(Finding(
                    id=check_id, severity=SEVERITY_INFO,
                    expected="%s data offset 4K aligned (best practice for "
                             "mmap; current icon-fix packager does 16K)"
                             % entry.name,
                    actual="data offset %d (4-byte aligned, remainder %d mod 4096; "
                           "vl3-dual pipeline only 4-byte-aligns dex, device-verified)"
                           % (entry.data_offset, entry.data_offset % 4096),
                    evidence="local_header_offset=%d method=%d" % (
                        entry.local_header_offset, entry.method)))
            elif entry.data_offset % 16384 != 0:
                findings.append(Finding(
                    id=check_id, severity=SEVERITY_INFO,
                    expected="%s data offset 16K aligned (best practice for "
                             "16K-page devices; current icon-fix packager does 16K)"
                             % entry.name,
                    actual="data offset %d (4K aligned, remainder %d mod 16384; "
                           "vl3-dual pipeline only 4K-aligns, device-verified)"
                           % (entry.data_offset, entry.data_offset % 16384),
                    evidence="local_header_offset=%d method=%d" % (
                        entry.local_header_offset, entry.method)))
        elif entry.method == 0:  # stored: zipalign aligns to 4 bytes
            if entry.data_offset % 4 != 0:
                self_4byte_ok = False
                findings.append(Finding(
                    id=check_id, severity=SEVERITY_FAIL,
                    expected="stored entry %s data offset 4-byte aligned" % entry.name,
                    actual="data offset %d (remainder %d mod 4)" % (
                        entry.data_offset, entry.data_offset % 4),
                    evidence="local_header_offset=%d" % entry.local_header_offset))
    status, detail = _run_zipalign(ctx)
    if status == "ok":
        if not self_4byte_ok:
            # zipalign says the 4-byte alignment is fine but self-parse
            # found a stored entry misaligned: the two channels disagree.
            findings.append(Finding(
                id=check_id, severity=SEVERITY_TOOL_DIVERGENCE,
                expected="zipalign -c 4 agrees with the self-parse 4-byte check",
                actual="zipalign -c 4 exit 0 but self-parse finds a stored "
                       "entry not 4-byte aligned",
                tool="zipalign -c 4"))
        elif not findings:
            pass  # PASS finding below records the tool agreement.
    elif status == "bad":
        if self_4byte_ok and not any(f.severity == SEVERITY_FAIL for f in findings):
            findings.append(Finding(
                id=check_id, severity=SEVERITY_TOOL_DIVERGENCE,
                expected="zipalign -c 4 agrees with the self-parse 4-byte check",
                actual=detail,
                tool="zipalign -c 4"))
        elif findings:
            findings[0].evidence += "; %s" % detail
    else:  # zipalign missing
        if not findings:
            findings.append(Finding(
                id=check_id, severity=SEVERITY_TOOL_MISSING,
                expected="zipalign available for the 4-byte alignment cross-check",
                actual=detail))
        elif findings:
            findings[0].evidence += "; zipalign unavailable: %s" % detail
    if not any(f.severity in FAIL_SEVERITIES for f in findings):
        unranked = [n for n in names if _group_rank(n) is None]
        info_16k = [f for f in findings if f.severity == SEVERITY_INFO]
        findings.append(Finding(
            id=check_id, severity=SEVERITY_PASS,
            expected="entries ordered Manifest -> arsc -> res/ -> assets/ -> "
                     "lib/ -> dex -> META-INF; stored entries 4-byte aligned",
            actual="%d entries in order; stored entries 4-byte aligned%s%s" % (
                       len(entries),
                       "; alignment notes: %d (see INFO findings)"
                       % len(info_16k) if info_16k else "",
                       "; unranked entries (not order-checked): %s" % unranked
                       if unranked else ""),
            tool="zipalign -c 4: exit 0 (4-byte alignment agrees; the 16K "
                 ".so/dex rule has no zipalign equivalent — r34 has no -P "
                 "option and -p page-aligns to 4K, not 16K; self-parse only)"))
    return findings


def _parse_signing_block(raw, entries):
    """Self-parse the APK Signing Block.

    Returns {'present': bool, 'ids': set[int], 'malformed': str|None,
    'v1_entries': bool}. 'present' is False when there is no signing-block
    magic before the central directory (unsigned / v1-only package).
    """
    result = {"present": False, "ids": set(), "malformed": None,
              "v1_entries": False}
    names = [e.name for e in entries]
    has_mf = any(n == "META-INF/MANIFEST.MF" for n in names)
    has_sf = any(n.startswith("META-INF/") and n.endswith(".SF") for n in names)
    has_sig = any(n.startswith("META-INF/") and
                  n.rsplit(".", 1)[-1] in ("RSA", "DSA", "EC") for n in names)
    result["v1_entries"] = has_mf and has_sf and has_sig
    try:
        eocd = zip_reader.find_eocd(raw)
        cd_offset = struct.unpack_from("<I", raw, eocd + 16)[0]
    except (ValueError, struct.error) as exc:
        result["malformed"] = "cannot locate End Of Central Directory: %s" % exc
        return result
    if cd_offset < 24:
        return result
    if raw[cd_offset - 16:cd_offset] != SIGNING_BLOCK_MAGIC:
        return result
    result["present"] = True
    size = struct.unpack_from("<Q", raw, cd_offset - 24)[0]
    block_start = cd_offset - size - 8
    if block_start < 0:
        result["malformed"] = "signing block size %d runs before start of file" % size
        return result
    try:
        leading = struct.unpack_from("<Q", raw, block_start)[0]
    except struct.error as exc:
        result["malformed"] = "cannot read signing block size: %s" % exc
        return result
    if leading != size:
        result["malformed"] = (
            "signing block leading size %d != footer size %d" % (leading, size))
        return result
    pos = block_start + 8
    end = cd_offset - 24
    while pos < end:
        if pos + 12 > end:
            result["malformed"] = "truncated id-value pair at offset %d" % pos
            return result
        length = struct.unpack_from("<Q", raw, pos)[0]
        pair_id = struct.unpack_from("<I", raw, pos + 8)[0]
        if length < 4 or pos + 8 + length > end:
            result["malformed"] = (
                "bad id-value pair at offset %d: length %d" % (pos, length))
            return result
        result["ids"].add(pair_id)
        pos += 8 + length
    if pos != end:
        result["malformed"] = "signing block pairs end at %d, expected %d" % (pos, end)
    return result


@register("V-CHK-Z2", ("Z",))
def check_z2(ctx):
    """Z2: signatures — v1 + v2 + v3 self-sign structure valid,
    `apksigner verify --verbose` true. v1 false is INFO (the known
    self-sign form, V-0 §5); v2/v3 false is FAIL. Ground truth: APK
    Signature Scheme v2/v3 spec (self-parse) + apksigner (external tool)."""
    check_id = "V-CHK-Z2"
    if ctx.kind != "apk":
        return _not_apk(check_id)
    entries, raw, early = _load_zip(ctx, check_id)
    if early is not None:
        return early
    findings = []
    block = _parse_signing_block(raw, entries)
    if block["malformed"] is not None:
        findings.append(Finding(
            id=check_id, severity=SEVERITY_FAIL,
            expected="APK Signing Block parses per the v2/v3 spec",
            actual="signing block malformed: %s" % block["malformed"]))
    try:
        rc, out, err = run_tool([APKSIGNER, "verify", "--verbose", ctx.target_path])
    except ToolMissingError:
        findings.append(Finding(
            id=check_id, severity=SEVERITY_TOOL_MISSING,
            expected="apksigner available for signature verification",
            actual="apksigner not found at %s" % APKSIGNER,
            evidence="self-parse: signing block %s, ids %s, v1 entries %s" % (
                "present" if block["present"] else "absent",
                sorted(hex(i) for i in block["ids"]),
                block["v1_entries"])))
        return findings
    if rc != 0:
        findings.append(Finding(
            id=check_id, severity=SEVERITY_FAIL,
            expected="apksigner verify --verbose exits 0",
            actual="apksigner verify rc=%d: %s" % (rc, (err or out or "").strip()),
            tool="apksigner verify --verbose"))
        return findings
    schemes = {}
    for line in out.splitlines():
        m = _SCHEME_RE.match(line.strip())
        if m:
            schemes[m.group(1)] = (m.group(2) == "true")
    tool_summary = "apksigner verify --verbose: %s" % (
        ", ".join("v%s=%s" % (k, schemes[k]) for k in sorted(schemes))
        or "no per-scheme lines")
    # v1: false is the known self-sign form -> INFO, never FAIL (V-0 §5).
    if "1" in schemes:
        if schemes["1"]:
            findings.append(Finding(
                id=check_id, severity=SEVERITY_PASS,
                expected="v1 (JAR signing) verifies",
                actual="v1=true",
                evidence="v1 META-INF entries present: %s" % block["v1_entries"],
                tool=tool_summary))
        else:
            findings.append(Finding(
                id=check_id, severity=SEVERITY_INFO,
                expected="v1 false is the known self-sign form (V-0 §5)",
                actual="v1=false",
                evidence="v1 META-INF entries present: %s" % block["v1_entries"],
                tool=tool_summary))
    else:
        findings.append(Finding(
            id=check_id, severity=SEVERITY_FAIL,
            expected="apksigner reports a v1 verdict",
            actual="no v1 line in apksigner output",
            evidence=out.strip()[:300],
            tool=tool_summary))
    # v2/v3: tool true needs the block id present, else TOOL-DIVERGENCE;
    # tool false is FAIL.
    for scheme, block_id in (("2", SIGNING_ID_V2), ("3", SIGNING_ID_V3)):
        if scheme not in schemes:
            findings.append(Finding(
                id=check_id, severity=SEVERITY_FAIL,
                expected="apksigner reports a v%s verdict" % scheme,
                actual="no v%s line in apksigner output" % scheme,
                evidence=out.strip()[:300],
                tool=tool_summary))
            continue
        if schemes[scheme]:
            if block_id in block["ids"]:
                findings.append(Finding(
                    id=check_id, severity=SEVERITY_PASS,
                    expected="v%s verifies and signing block contains id 0x%08x"
                             % (scheme, block_id),
                    actual="v%s=true, block id 0x%08x present" % (scheme, block_id),
                    tool=tool_summary))
            else:
                findings.append(Finding(
                    id=check_id, severity=SEVERITY_TOOL_DIVERGENCE,
                    expected="apksigner v%s=true implies signing block id 0x%08x"
                             % (scheme, block_id),
                    actual="v%s=true but no 0x%08x in the signing block "
                           "(ids present: %s)" % (
                               scheme, block_id,
                               sorted(hex(i) for i in block["ids"])),
                    tool=tool_summary))
        else:
            findings.append(Finding(
                id=check_id, severity=SEVERITY_FAIL,
                expected="v%s verifies" % scheme,
                actual="v%s=false" % scheme,
                evidence="signing block %s; id 0x%08x %s" % (
                    "present" if block["present"] else "absent",
                    block_id,
                    "present" if block_id in block["ids"] else "absent"),
                tool=tool_summary))
    return findings


@register("V-CHK-Z3", ("Z",))
def check_z3(ctx):
    """Z3: `zipalign -c 4` passes (exit 0). Same source as Z1's 4-byte
    rule, tool-side recheck (design §4.5)."""
    check_id = "V-CHK-Z3"
    if ctx.kind != "apk":
        return _not_apk(check_id)
    status, detail = _run_zipalign(ctx)
    if status == "missing":
        return [Finding(
            id=check_id, severity=SEVERITY_TOOL_MISSING,
            expected="zipalign available for the alignment check",
            actual=detail)]
    if status == "ok":
        return [Finding(
            id=check_id, severity=SEVERITY_PASS,
            expected="zipalign -c 4 exits 0",
            actual="zipalign -c 4 exits 0",
            tool="zipalign -c 4")]
    return [Finding(
        id=check_id, severity=SEVERITY_FAIL,
        expected="zipalign -c 4 exits 0",
        actual=detail,
        tool="zipalign -c 4")]

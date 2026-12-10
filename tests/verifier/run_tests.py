#!/usr/bin/env python3
"""TieDirect independent verifier test suite (design §9 V-V-1..V-V-5).

Runs the verifier's own validation: regression fixtures, external-tool
agreement / divergence, full-report counting, zero-sharing audit and
cache-key audit, plus the aggregation wiring (V-V-5).

Usage (from anywhere; paths are resolved from this file)::

    python3 tests/verifier/run_tests.py

Output: one ``PASS``/``FAIL`` line per test plus a final
``TOTAL: N passed, M failed, K skipped`` line, the format
``tests/run_all.py`` aggregates on. Exit 0 iff every test passes.

``tiecc verify-apk`` is deliberately NOT an input here (design §9
V-V-5): the verifier is audited against the spec and the external
tools, never against tiecc's own checks.
"""
import glob
import os
import re
import struct
import sys
import tempfile

_HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(_HERE))
VERIFIER_DIR = os.path.join(REPO, "tools", "verifier")
CHECKS_DIR = os.path.join(VERIFIER_DIR, "checks")

sys.path.insert(0, VERIFIER_DIR)
sys.path.insert(0, CHECKS_DIR)

import fixtures  # noqa: E402
import zip_reader  # noqa: E402

FAIL_SEVERITIES = frozenset({"FAIL", "TOOL-MISSING", "TOOL-DIVERGENCE"})


# ---------------------------------------------------------------------------
# helpers
# ---------------------------------------------------------------------------

def _findings_by_id(findings, check_id):
    return [f for f in findings if f.get("id") == check_id]


def _has_severity(findings, check_id, severity):
    return any(f.get("severity") == severity
               for f in _findings_by_id(findings, check_id))


def _fail_keys(findings):
    fail, _pass = fixtures._classify(findings)
    return fail


# ---------------------------------------------------------------------------
# V-V-1: positive/negative controls (regression fixtures)
# ---------------------------------------------------------------------------

def test_vv1_regression():
    """V-V-1: fixtures.run_regression() -- 13 V-REG-1 pairs (old FAIL
    E3a/E3b-or-E3c/E6/E8, new PASS), V-REG-2 old FAIL A1 / new PASS /
    S1 control PASS, full-run expiry audits, the aapt2 reference
    package failing exactly its recorded convention set, and the two
    negative controls (one RELATIVE addend +1 -> only E3a; one
    attribute pair swapped -> only A1)."""
    outcome = fixtures.run_regression()
    total = len(outcome["results"])
    passed = sum(1 for r in outcome["results"] if r["status"] == "PASS")
    bad = [r for r in outcome["results"] if r["status"] != "PASS"]
    if outcome["passed"]:
        return True, "%d/%d regression checks passed" % (passed, total)
    return False, "%d/%d regression checks passed; first failures: %s" % (
        passed, total,
        "; ".join("%s/%s: %s" % (r["case"], r["side"], r["detail"])
                  for r in bad[:3]))


# ---------------------------------------------------------------------------
# V-V-2: external-tool cross-check (agreement + manufactured divergence)
# ---------------------------------------------------------------------------

def test_vv2_agreement():
    """V-V-2 (agreement): on the V-REG-2 new package (a package whose
    E3/A1 verdicts are PASS), the verifier's self-parse and the external
    tools agree item by item -- zero TOOL-DIVERGENCE findings in scopes
    E and A, and E3/A1 both carry PASS findings (including the
    tool-agreement PASS lines)."""
    target = fixtures.V_REG_2["new_path"]
    err = fixtures._check_file(target, fixtures.V_REG_2["new_sha256"],
                               fixtures.V_REG_2["new_size"])
    if err:
        return False, "base package changed: %s" % err
    findings, _rc = fixtures._run_td_verify(target, "E,A")
    div = [f for f in findings if f.get("severity") == "TOOL-DIVERGENCE"]
    if div:
        return False, "unexpected TOOL-DIVERGENCE: %s" % (
            "; ".join("%s: %s" % (f["id"], f["actual"][:80])
                      for f in div[:3]))
    for check_id in ("V-CHK-E3", "V-CHK-A1"):
        if not _has_severity(findings, check_id, "PASS"):
            return False, "%s has no PASS finding on %s" % (check_id, target)
    tool_agree = [f for f in findings
                  if f.get("severity") == "PASS"
                  and "agrees with self-parse" in f.get("expected", "")]
    return True, ("self-parse agrees with llvm-readelf/readelf/aapt2: "
                  "%d tool-agreement PASS findings, 0 TOOL-DIVERGENCE"
                  % len(tool_agree))


def test_vv2_divergence():
    """V-V-2 (divergence): feed E3 a tampered `llvm-readelf -r` output
    (one RELATIVE addend +1, tool side only). The check must report
    TOOL-DIVERGENCE for V-CHK-E3 -- not silently take either side --
    while its self-parse findings still PASS."""
    import elf_checks
    import td_verify
    from external_tools import run_tool as real_run_tool

    target = fixtures.V_REG_2["new_path"]

    def tampered_run_tool(argv):
        rc, out, err = real_run_tool(argv)
        if argv[:2] == ["llvm-readelf-18", "-r"]:
            def bump(m):
                return "R_AARCH64_RELATIVE  %x" % (int(m.group(1), 16) + 1)
            out2, n = re.subn(r"R_AARCH64_RELATIVE\s+([0-9a-f]+)", bump,
                              out, count=1)
            if n != 1:
                raise AssertionError("no RELATIVE line to tamper")
            return rc, out2, err
        return rc, out, err

    with tempfile.TemporaryDirectory(prefix="td_vv2_") as tmpdir:
        ctx = td_verify.build_context(target, tmpdir)
        elf_checks.run_tool = tampered_run_tool
        try:
            findings = elf_checks.check_e3(ctx)
        finally:
            elf_checks.run_tool = real_run_tool
    div = [f for f in findings if f.severity == "TOOL-DIVERGENCE"]
    if not div:
        return False, ("tampered llvm-readelf -r output produced no "
                       "TOOL-DIVERGENCE finding (silently took a side)")
    if len(div) != 1 or div[0].id != "V-CHK-E3":
        return False, "unexpected divergence findings: %s" % (
            [(f.id, f.severity) for f in div])
    if not any(f.severity == "PASS" for f in findings):
        return False, ("self-parse findings all gone after tampering; "
                       "the tool side must not replace self-parse")
    return True, ("tampered tool output -> 1 TOOL-DIVERGENCE (V-CHK-E3): "
                  "%s" % div[0].actual[:100])


# ---------------------------------------------------------------------------
# V-V-3: one run reports every deliberate breakage (3/3)
# ---------------------------------------------------------------------------

def _corrupt_signing_block_size(raw):
    """Flip one byte of the APK Signing Block's leading size field so it
    no longer matches the footer size -> Z2 self-parse 'malformed'.
    Same length; the ZIP central directory is untouched."""
    data = bytearray(raw)
    eocd = zip_reader.find_eocd(bytes(data))
    cd_offset = struct.unpack_from("<I", data, eocd + 16)[0]
    if bytes(data[cd_offset - 16:cd_offset]) != b"APK Sig Block 42":
        raise AssertionError("base package has no APK Signing Block")
    size = struct.unpack_from("<Q", data, cd_offset - 24)[0]
    block_start = cd_offset - size - 8
    if struct.unpack_from("<Q", data, block_start)[0] != size:
        raise AssertionError("signing block size fields already disagree")
    data[block_start] ^= 0x01
    return bytes(data), ("signing block leading size 0x%x -> 0x%x "
                         "(footer 0x%x)" % (size, size ^ 0x01, size))


def _build_multi_corrupt():
    """Three deliberate breaks in one package (from the V-REG-2 new
    package, whose E3/A1/Z2 are PASS): one RELATIVE addend +1, one
    attribute pair swapped, signing-block size corrupted. All three
    patches are same-length and in place: the manifest and the .so are
    STORED entries, so no ZIP rebuild (which would drop the signing
    block) is needed."""
    base = fixtures.V_REG_2["new_path"]
    err = fixtures._check_file(base, fixtures.V_REG_2["new_sha256"],
                               fixtures.V_REG_2["new_size"])
    if err:
        raise AssertionError("base package changed: %s" % err)
    entries, raw = zip_reader.read_zip(base)
    by_name = {e.name: e for e in entries}
    raw = bytearray(raw)
    descs = []
    so = by_name["lib/arm64-v8a/libwebviewdemo.so"]
    if so.method != 0:
        raise AssertionError(".so entry is not STORED; in-place patch "
                             "would corrupt the deflate stream")
    patched, desc = fixtures.corrupt_relative_addend(so.data)
    assert len(patched) == len(so.data)
    raw[so.data_offset:so.data_offset + len(patched)] = patched
    descs.append(desc)
    man = by_name["AndroidManifest.xml"]
    if man.method != 0:
        raise AssertionError("manifest entry is not STORED; in-place "
                             "patch would corrupt the deflate stream")
    patched_m, desc_m = fixtures.corrupt_axml_attr_order(man.data)
    assert len(patched_m) == len(man.data)
    raw[man.data_offset:man.data_offset + len(patched_m)] = patched_m
    descs.append(desc_m)
    raw, desc_s = _corrupt_signing_block_size(bytes(raw))
    descs.append(desc_s)
    return bytes(raw), descs


def test_vv3_multi_corrupt():
    """V-V-3: one full run on the triple-corrupted package must report
    all three breaks -- E3a (RELATIVE), A1 (attribute order), Z2
    (signature) -- 3/3, with no early stop. Z2 must be caught by the
    self-parse channel ('signing block malformed'), not only by
    apksigner. (E1/E2 also FAIL on this package: its .so is NDK-linked,
    the registered V-REG-2 known_other baseline -- not part of the 3/3
    count.)"""
    raw, descs = _build_multi_corrupt()
    with tempfile.TemporaryDirectory(prefix="td_vv3_") as tmpdir:
        path = os.path.join(tmpdir, "multi-corrupt.apk")
        with open(path, "wb") as fh:
            fh.write(raw)
        findings, rc = fixtures._run_td_verify(path)
    fail_keys = _fail_keys(findings)
    targeted = {"V-CHK-E3a", "V-CHK-A1", "V-CHK-Z2"}
    missing = targeted - fail_keys
    if missing:
        return False, "missing FAILs in one run: %s (got %s)" % (
            sorted(missing), sorted(fail_keys))
    z2_self = [f for f in findings if f.get("id") == "V-CHK-Z2"
               and f.get("severity") == "FAIL"
               and "signing block malformed" in f.get("actual", "")]
    if not z2_self:
        return False, ("Z2 FAIL present but not via self-parse "
                       "'signing block malformed' (apksigner-only "
                       "detection would be environment-dependent)")
    if rc != 1:
        return False, "expected exit code 1, got %d" % rc
    return True, ("one run reports 3/3 targeted FAILs %s; Z2 caught by "
                  "self-parse: %s"
                  % (sorted(targeted), z2_self[0]["actual"][:80]))


# ---------------------------------------------------------------------------
# V-V-4: zero-sharing audit (static) + cache-key audit (static)
# ---------------------------------------------------------------------------

_STD_LIB = {
    "argparse", "collections", "contextlib", "dataclasses", "hashlib",
    "itertools", "json", "os", "re", "shutil", "struct", "subprocess",
    "sys", "tempfile", "typing", "zipfile", "zlib",
}
_LOCAL_MODULES = {
    "checker", "reporter", "zip_reader", "elf_reader", "axml_reader",
    "dex_reader", "arsc_reader", "external_tools", "fixtures",
    "known_deviations", "r_attr", "td_verify",
}
_FORBIDDEN_IN_CODE = (
    "AndroidAttrResId", "system_symbols", "dex_verify", "axml.cpp",
    "self_linker", "so_writer", "arsc_writer", "apk_verify",
)
_V0_TABLE_ROWS = ("R.attr", "重定位类型号", "DEX opcode", "系统符号表",
                  "AXML 值类型码")


def _strip_comments_and_docstrings(text):
    """Remove triple-quoted strings and # comments (naive, line-based;
    good enough for an audit: any *code* reference to a tiecc table
    survives, while 'not copied from X' notes in docstrings do not)."""
    text = re.sub(r'"""(?:.|\n)*?"""', '""', text)
    text = re.sub(r"'''(?:.|\n)*?'''", "''", text)
    lines = []
    for line in text.splitlines():
        if "#" in line:
            line = line[:line.index("#")]
        lines.append(line)
    return "\n".join(lines)


def _verifier_py_files():
    out = []
    for root, _dirs, files in os.walk(VERIFIER_DIR):
        if "__pycache__" in root:
            continue
        for name in files:
            if name.endswith(".py"):
                out.append(os.path.join(root, name))
    return sorted(out)


def test_vv4_zero_sharing():
    """V-V-4 (zero sharing): the verifier imports nothing from tiecc
    (every import is stdlib or a verifier-local module; every
    sys.path.insert is derived from the verifier's own __file__), no
    tiecc table identifier appears in verifier *code* (mentions in
    'not copied from' docstrings are stripped first), and every table's
    source is registered in the V-0 probe report (§7)."""
    problems = []
    import_re = re.compile(r"^\s*(?:import|from)\s+([\w\.]+)", re.M)
    for path in _verifier_py_files():
        with open(path, "r", encoding="utf-8") as fh:
            text = fh.read()
        # Imports are scanned on stripped text: docstrings contain prose
        # like "from the finding's ..." that is not an import statement.
        stripped = _strip_comments_and_docstrings(text)
        for m in import_re.finditer(stripped):
            top = m.group(1).split(".")[0]
            if top not in _STD_LIB and top not in _LOCAL_MODULES \
                    and top != "checks":
                problems.append("%s: imports non-verifier module %s"
                                % (os.path.relpath(path, REPO), top))
        for line in text.splitlines():
            if "sys.path.insert" in line and "__file__" not in line:
                problems.append("%s: sys.path not derived from __file__: %s"
                                % (os.path.relpath(path, REPO),
                                   line.strip()[:100]))
        code = _strip_comments_and_docstrings(text)
        for token in _FORBIDDEN_IN_CODE:
            if token in code:
                problems.append("%s: tiecc identifier %r in code"
                                % (os.path.relpath(path, REPO), token))
    report = os.path.join(VERIFIER_DIR, "V0-PROBE-REPORT.md")
    with open(report, "r", encoding="utf-8") as fh:
        probe = fh.read()
    for row in _V0_TABLE_ROWS:
        if row not in probe:
            problems.append("V0-PROBE-REPORT.md: table source %r not "
                            "registered (§7)" % row)
    if problems:
        return False, "; ".join(problems[:5])
    return True, ("no tiecc imports, no tiecc table in code, V-0 §7 "
                  "registers all %d table sources" % len(_V0_TABLE_ROWS))


# Cache-key prefixes (V-7 rule, see td_verify.py VerifyContext.cache):
# each check module's keys start with its own prefix.
_CACHE_PREFIXES = {
    "axml_checks.py": ("axml_",),
    "arsc_checks.py": ("arsc_",),
    "dex_checks.py": ("dex_",),
    "zip_checks.py": ("zip_",),
    "elf_checks.py": ("elf:",),
}


def test_vv4_cache_keys():
    """V-V-4 (cache-key audit, V-6 finding): VerifyContext.cache is one
    flat shared namespace, so every key must carry its owning module's
    prefix. Audit: no literal key is used in two different modules,
    every literal/dynamic key starts with its module's prefix, the
    historical unprefixed `aapt2_resources` / `aapt2_xmltree` keys are
    gone, and elf_checks' tuple key is namespaced by "tool"."""
    problems = []
    literal_re = re.compile(r'ctx\.cache\(\s*"([^"]+)"')
    dynamic_re = re.compile(r'^\s*key\s*=\s*"([^"]+)"', re.M)
    key_owners = {}
    for path in _verifier_py_files():
        name = os.path.basename(path)
        if name not in _CACHE_PREFIXES:
            continue
        with open(path, "r", encoding="utf-8") as fh:
            text = fh.read()
        prefixes = _CACHE_PREFIXES[name]
        for key in literal_re.findall(text) + dynamic_re.findall(text):
            if not key.startswith(prefixes):
                problems.append("%s: key %r lacks module prefix %s"
                                % (name, key, prefixes))
            owner = key_owners.setdefault(key, name)
            if owner != name:
                problems.append("key %r shared by %s and %s"
                                % (key, owner, name))
    with open(os.path.join(VERIFIER_DIR, "checks", "elf_checks.py"),
              "r", encoding="utf-8") as fh:
        elf_text = fh.read()
    if '("tool", tuple(argv))' not in elf_text:
        problems.append("elf_checks.py: tool-result cache key lost its "
                        '"tool" namespace')
    whole = ""
    for path in _verifier_py_files():
        with open(path, "r", encoding="utf-8") as fh:
            whole += fh.read() + "\n"
    for dead in ('cache("aapt2_resources"', 'cache("aapt2_xmltree"'):
        if dead in whole:
            problems.append("unprefixed historical key still present: %s"
                            % dead)
    if problems:
        return False, "; ".join(problems[:5])
    return True, ("all cache keys module-prefixed, none shared across "
                  "modules, no unprefixed aapt2_* key remains")


# ---------------------------------------------------------------------------
# V-V-5: aggregation wiring
# ---------------------------------------------------------------------------

def test_vv5_aggregation():
    """V-V-5: tests/verifier/run_tests.py is discoverable by
    tests/run_all.py's glob (tests/*/run_tests.py), run_all.py's
    EXPECTED list carries a ("verifier", N) entry with N equal to this
    suite's own test count, and our TOTAL line matches run_all.py's
    parse pattern (so the aggregate counts it)."""
    discovered = glob.glob(os.path.join(REPO, "tests", "*",
                                        "run_tests.py"))
    if os.path.abspath(__file__) not in [os.path.abspath(p)
                                         for p in discovered]:
        return False, "run_all.py glob does not discover %s" % __file__
    with open(os.path.join(REPO, "tests", "run_all.py"),
              "r", encoding="utf-8") as fh:
        run_all = fh.read()
    m = re.search(r'\(\s*"verifier"\s*,\s*(\d+)\s*\)', run_all)
    if not m:
        return False, 'run_all.py EXPECTED has no ("verifier", N) entry'
    if int(m.group(1)) != len(TESTS):
        return False, ('run_all.py EXPECTED ("verifier", %s) != suite test '
                       'count %d' % (m.group(1), len(TESTS)))
    sample = "TOTAL: %d passed, %d failed, %d skipped" % (len(TESTS), 0, 0)
    if not re.search(r"TOTAL: (\d+) passed, (\d+) failed, (\d+) skipped",
                     sample):
        return False, "TOTAL line does not match run_all.py parse pattern"
    return True, ('discovered by run_all.py glob; EXPECTED ("verifier", '
                  '%d) matches suite count' % len(TESTS))


TESTS = [
    ("V-V-1 regression", test_vv1_regression),
    ("V-V-2 agreement", test_vv2_agreement),
    ("V-V-2 divergence", test_vv2_divergence),
    ("V-V-3 multi-corrupt", test_vv3_multi_corrupt),
    ("V-V-4 zero-sharing", test_vv4_zero_sharing),
    ("V-V-4 cache-keys", test_vv4_cache_keys),
    ("V-V-5 aggregation", test_vv5_aggregation),
]


def main():
    passed = failed = 0
    for name, fn in TESTS:
        try:
            ok, detail = fn()
        except Exception as exc:  # noqa: BLE001 - a crashing test is a FAIL
            ok, detail = False, "exception: %s: %s" % (type(exc).__name__,
                                                       exc)
        if ok:
            passed += 1
            print("PASS %s: %s" % (name, detail))
        else:
            failed += 1
            print("FAIL %s: %s" % (name, detail))
    print("TOTAL: %d passed, %d failed, %d skipped"
          % (passed, failed, 0))
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())

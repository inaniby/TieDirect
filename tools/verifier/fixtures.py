"""Regression fixtures for the TieDirect independent verifier (V-4).

Registers V-REG-1 (RELATIVE addend) and V-REG-2 (AXML attribute order):
each case records the old (pre-fix) package and the new (post-fix,
device-verified) package by path + SHA-256 + size, plus the expected
verdicts. The packages themselves are NOT stored in the repo
(``*.apk`` is git-ignored); paths point at the retention directories
under ``~/workspace/`` (design STAGE4-VERIFIER-DESIGN.md §6.3).

How to run::

    python3 tools/verifier/fixtures.py            # full regression, exit 0/1
    python3 -c "import tools.verifier.fixtures as f; print(f.run_regression())"

``run_regression()`` shells out to ``td_verify.py`` (``--json``) and
checks, per case, that the old package FAILs exactly the expected
checks and the new package PASSes them. See the expiry rule below.

Check-id spelling
-----------------
Check ids are the verifier's ``V-CHK-*`` ids. V-CHK-E3 emits one
finding per sub-rule, so expectations use suffixed keys classified
from the finding's ``expected`` text (see ``_classify``)::

    V-CHK-E3a  every RELATIVE addend into .rodata lands on a string start
    V-CHK-E3b  .bss addends name a real defined OBJECT symbol
               (the implemented form of "function-pointer-class addends
               land in .text"; V-0 §3)
    V-CHK-E3c  every RELATIVE addend lands inside a valid ALLOC section
    V-CHK-E3-tool  llvm-readelf -r RELATIVE set agrees with self-parse

V-CHK-A1 emits one finding per element; an A1 expectation means "at
least one FAIL finding for V-CHK-A1" (old) / "zero FAIL findings and
at least one PASS finding" (new).

§6.1 revision (V-REG-1 expectation update, 2026-12-11; recorded here,
design-doc body not edited)
---------------------------------------------------------------
The design doc §6.1 says the old package "should only fail on E3".
Measured reality (``--checks E`` on all 13 pairs, 2026-12-11) is that
the old (294b238) packages ALSO fail E6 and E8. That is NOT case
expiry: per §6.3 an old package failing on a check that was itself a
pre-existing bug, fixed later, is expected. The 294b238 packages were
built before the d2 fix (D-INT-125: ``.eh_frame_hdr`` fde_count 254
vs 258 FDEs) and the d5 fix (D-INT-127: no self-referential RELATIVE
at the ``.data.rel.ro`` start), so E6/E8 fail on the old packages for
the same reason E3 does. The V-REG-1 expectation is therefore::

    old: FAIL V-CHK-E3a, V-CHK-E3b (or V-CHK-E3c, see below), V-CHK-E6,
         V-CHK-E8;  new: all four PASS.

Two old packages land the doubled addend differently: greeting and
permission fail E3c (the bad addend lands outside every ALLOC section:
greeting ``r_offset=0x2d768 addend=0x34d3c``, permission
``r_offset=0x2df58 addend=0x3546c``) instead of E3b (the bad addend
lands in ``.bss`` with no covering OBJECT symbol, e.g. webview
``r_offset=0x308a8 addend=0x3786c``). Same root cause (RELATIVE addend
counted twice), different landing zone; the per-pair expectation
records which one (``old_fail_e3_second``).

Out-of-scope known failures (do NOT expire a case)
---------------------------------------------------
A case is scoped to the check groups its bug touches (``scope``).
Failures outside that scope that were already present when the old
package was built -- and are present identically on the new package
-- are recorded in ``known_other`` and do not expire the case. A
failure outside ``expected ∪ known_other`` DOES expire the case (see
``run_regression``).

* V-REG-1 (scope E): the 294b238 AND the d3edac3 packages both carry
  the pre-attrorder-fix manifest, so both fail A1/A2/A4/A6 (+A6
  TOOL-MISSING: no ``resources.arsc`` in the vl3-dual packages;
  d75 has no A4 FAIL). Both sides also have no arsc at all (R1-R4
  TOOL-MISSING) and this VM has no java, so d8/apksigner exit 127
  (D1 TOOL-DIVERGENCE, Z2 FAIL). Verified by full runs on the webview
  pair (primary pair) 2026-12-11; A-scope verified on all 13 pairs.
* V-REG-2 (scope A): old and new packages were both built before the
  self-linker merge, so their ``.so`` is NDK-linked: E1 FAIL (LOAD
  align 0x1000, want 0x4000) and E2 FAIL (VERNEED present, NEEDED
  libdl.so with no dl* reference). D1 TOOL-DIVERGENCE / Z2 FAIL are
  the same missing-java environment effect as above.

Environment note: D1 TOOL-DIVERGENCE and Z2 FAIL exist only because
this VM has no ``java`` on PATH (checked 2026-12-11: no
``/usr/lib/jvm``, no jdk/jre package). If java is installed later,
D1/Z2 should flip to PASS; the subset check in ``run_regression``
tolerates a known failure disappearing, it only fails on a NEW one.

Expiry rule (design §6.3, as implemented here)
----------------------------------------------
A case is EXPIRED when, within its scope, the old package fails a
check outside its expected set, or the new package fails any in-scope
check at all. Out-of-scope failures are checked against
``known_other`` on the primary pair's full run: any failure outside
``expected ∪ known_other`` expires the case too. Expiry means "re-cut
the old package or update the expectation" -- never silently edit the
expectation to match a new failure.
"""

import hashlib
import json
import os
import struct
import subprocess
import sys
import tempfile
import zipfile

_HERE = os.path.dirname(os.path.abspath(__file__))
TD_VERIFY = os.path.join(_HERE, "td_verify.py")

# Severities that make a td_verify run fail (design §7: exit code 1).
FAIL_SEVERITIES = frozenset({"FAIL", "TOOL-MISSING", "TOOL-DIVERGENCE"})

VL3_APKS = os.path.expanduser("~/workspace/vl3-dual/postfix-rebased/apks")
ICON_FIX = os.path.expanduser("~/workspace/icon-fix")

# ---------------------------------------------------------------------------
# V-REG-1: RELATIVE addend counted twice (V-L-4 crash; fix ac9c55e)
# ---------------------------------------------------------------------------
# Old packages: self-linker .so built before the fix (294b238).
# New packages: rebuilt after the fix (d3edac3; webview test-log_230
# device-passed). SHA list verified against
# ~/workspace/vl3-dual/postfix-rebased/apks/SHA256SUMS.txt (26/26 match,
# 2026-12-11).

_V_REG_1_PAIRS = [
    # (name, old_sha, old_size, new_sha, new_size, old E3 second sub-rule)
    ("bridge",    "78a8db0d15425065e9de3f2fe452686b75958e7fad978bece867fcb1dd99609d", 204529,
                  "2fd39fc0d1cb65dc9b2062e80e087b53581e7c4f977a7fd964c95d20d324c6e1", 209969, "E3b"),
    ("bridge2",   "dca327d91f57d13fe0212440f83432dc7124401732ed23fa12a183cc007e5f13", 195278,
                  "4821d9afa784b996d1b99d5d5ccb4fa19bea186f6e31dcffbb769d586fb94461", 225795, "E3b"),
    ("code-a",    "aaf9b6c9297813c30ca155db164238e332bbb40216d1d8622ed464230e30c206", 165156,
                  "10d398b3204d7200a5aecb5d261aa09cf6f538b015259a063a23c1ca7653567b", 170372, "E3b"),
    ("coro",      "a8be43c9a17e9136a41707a5f2ca29be665b1bc122b3d1ed111f7287f8cab951", 179728,
                  "036e0bbebbef12d10ea21a86067d5a3142986762a45695ecafc31e93510ee636", 184912, "E3b"),
    ("d75",       "733a12bd13193f2352fcf0e91b285c15486e75ecc37b3f2a1ced34e6ddc8431f", 179910,
                  "68eef2fcd07d7dbc4b8360f3d8fab066f2b4f3df175b416acb8716350ae95e96", 185382, "E3b"),
    ("greeting",  "6550a213b951b03cd86ca8ace4fd213aa87c4e04c831ca570c12227285ad646c", 150265,
                  "6489675d3e74bbb01a02b93c7b0f713e8562682a3bd84507e3b70fa16555932a", 155465, "E3c"),
    ("notify",    "777db6ce8214f12bfa12b27abad5d5d8ca66b8fd514c11c57c64338d44acfd13", 175106,
                  "d17b2790f04e1adac0230d996b70d6c5fb4a57e12c9469e00811bfeb87172a96", 180306, "E3b"),
    ("overlay",   "334581cc2f3b33d9e301e099c969fabf940135f730fe1a7e0391a1fd2429ae15", 163223,
                  "f2a28015e7241acb60af2571e9ca5db3e8a50ffba79ac28975753a5095a8da25", 168407, "E3b"),
    ("permission","12fe594b6107e898796642261303295dd9e20e2265a3f174c8a55ffe0ecf749f", 162777,
                  "ca1aca20bc878e9d41abb79852da6f9f7bbcc4973d544e0cb671473539b27a6d", 167977, "E3c"),
    ("taskgroup", "53e4e03679721387e8e5c1bf01579d4fc812350f8d7f7176b3c37be5ee31d7bf", 193709,
                  "fb606bec57d3a599a05241a0f7e094bd6865ac867625a8e2c77515d3d8a2d7a9", 198893, "E3b"),
    ("tts",       "348345ff0e812cb16d5fe07012b7ccd7887674876b11390426361f1330c05959", 165670,
                  "1ca663daef3226664b51be75a1fff5564ec524e7dabd321a0ccd5746fb7ea0e0", 170870, "E3b"),
    ("ttsstop",   "6b810f410b6938e0791e28b4496a3fa493b0ada7a28bc2b8715c82163d02577a", 181663,
                  "5b69eb984df997673d4cd644dd9b66fe25bdff6703427165f0b6dfab6c9797e0", 186863, "E3b"),
    ("webview",   "8f7459def6d741a0b8b862ed7a9c2934a53ec65f5e8ef158900d764fabd47d9a", 181089,
                  "3799c13c8c6393f17e0ac9a599f4991e7b42f1f349594080b004bb3b9a9c72e5", 186289, "E3b"),
]

# E3a measured on the old webview package (V-0 §3): 125 of 170 RELATIVE
# addends land mid-string in .rodata; E3b: @.data+0x08 addend 0x3786c in
# .bss with no covering OBJECT symbol. New webview: 0 mid-string, 169
# RELATIVE, 168 to .rodata all on string starts.
V_REG_1 = {
    "id": "V-REG-1",
    "bug": "RELATIVE addend counted twice (V-L-4 crash; fix ac9c55e; "
           "E6 d2/D-INT-125 and E8 d5/D-INT-127 fixed later, same era)",
    "scope": "E",
    "primary_pair": "webview",
    "pairs": [
        {
            "name": name,
            "old_path": os.path.join(VL3_APKS, "%s-self-294b238.apk" % name),
            "old_sha256": old_sha,
            "old_size": old_size,
            "old_fail": {"V-CHK-E3a", "V-CHK-%s" % e3_second, "V-CHK-E6", "V-CHK-E8"},
            "new_path": os.path.join(VL3_APKS, "%s-self-d3edac3.apk" % name),
            "new_sha256": new_sha,
            "new_size": new_size,
            # New packages: zero FAIL in scope E (E3a/E3b/E6/E8 all PASS).
            "new_fail": set(),
        }
        for (name, old_sha, old_size, new_sha, new_size, e3_second)
        in _V_REG_1_PAIRS
    ],
    # Out-of-scope failures present identically on old AND new packages;
    # verified on the webview pair (full run) and A-scope on all 13 pairs.
    "known_other": {
        # Pre-attrorder-fix manifest on both sides (the V-REG-2 bug era).
        "V-CHK-A1", "V-CHK-A2", "V-CHK-A4", "V-CHK-A6",
        # No resources.arsc in any vl3-dual package (R1-R4 TOOL-MISSING;
        # A6 also has a TOOL-MISSING sub-finding in single-AXML mode).
        "V-CHK-R1", "V-CHK-R2", "V-CHK-R3", "V-CHK-R4",
        # This VM has no java: d8/apksigner exit 127.
        "V-CHK-D1", "V-CHK-Z2",
    },
}

# ---------------------------------------------------------------------------
# V-REG-2: AXML attribute order (D-INT-128; fix feccc23 + 2a45df3)
# ---------------------------------------------------------------------------
# Old package: third-round unsorted-manifest package, REBUILT from
# fix-launcher-icon commit 01d9482 (2026-12-11). The rebuild is byte
# identical to the recorded third-round package: 275,037 bytes, SHA
# 9dd6a3ac71b26773cac129dd9588edc63cc8893fe6393820b6f154bf3ea9ca59.
# Rebuild record (commands run 2026-12-11):
#   git -C <TieDirect> worktree add ~/workspace/icon-fix-01d9482-wt 01d9482
#   cmake -S ~/workspace/icon-fix-01d9482-wt -B /tmp/icon-01d9482-build
#   cmake --build /tmp/icon-01d9482-build -j4
#     -> tiecc 0.0.1-dev (IR v1, 01d9482)
#   TIECC_STDLIB=<wt>/stdlib TIEDIRECT_RUNTIME_C=<wt>/src/runtime/td_runtime.c
#   /tmp/icon-01d9482-build/src/cli/tiecc build-apk \
#       --project ~/workspace/icon-fix/custom-demo \
#       --out <outdir> \
#       --android-jar ~/workspace/aster-tiecode-plugin/tools/android.jar \
#       --carrier native
#   (same shape as ~/workspace/icon-fix/build-pkgs.sh build_one; the
#   demo is custom-demo, tiedirect.proj: name 网页演示, package
#   com.example.webviewdemo, native carrier, debug keystore
#   custom-demo/.tie/debug.keystore)
# New package: out-native-custom.apk (attrorder fix; test-log_229
# device-passed). Positive control S1-attrorder.apk (same manifest as
# the new package, reordered by the axml_rewrite.py variant builder;
# device-passed, version 1/1.0).

V_REG_2 = {
    "id": "V-REG-2",
    "bug": "AXML attributes not in resource-id order (D-INT-128; "
           "device parser misses label/icon/version)",
    "scope": "A",
    "old_path": os.path.join(ICON_FIX, "out-native-custom-01d9482.apk"),
    "old_sha256": "9dd6a3ac71b26773cac129dd9588edc63cc8893fe6393820b6f154bf3ea9ca59",
    "old_size": 275037,
    "old_tiecc_commit": "01d9482",
    "old_rebuild": (
        "git worktree add ~/workspace/icon-fix-01d9482-wt 01d9482; "
        "cmake -S ~/workspace/icon-fix-01d9482-wt -B /tmp/icon-01d9482-build; "
        "cmake --build /tmp/icon-01d9482-build -j4; "
        "TIECC_STDLIB=<wt>/stdlib TIEDIRECT_RUNTIME_C=<wt>/src/runtime/td_runtime.c "
        "tiecc build-apk --project ~/workspace/icon-fix/custom-demo "
        "--out <outdir> --android-jar "
        "~/workspace/aster-tiecode-plugin/tools/android.jar --carrier native"
    ),
    # Old: A1 FAIL on manifest, application, activity (3 findings); all
    # other A checks PASS.
    "old_fail": {"V-CHK-A1"},
    "new_path": os.path.join(ICON_FIX, "out-native-custom.apk"),
    "new_sha256": "fa1cabf502f4530df66aa001f79d6d561509043196eadb595f41b34629abaf3e",
    "new_size": 275037,
    "new_fail": set(),  # A1 PASS on all 9 elements; all other A checks PASS.
    "positive_control": {
        "name": "S1-attrorder",
        "path": os.path.join(ICON_FIX, "variants", "S1-attrorder.apk"),
        "sha256": "a22a52d48af58bfae0ac98033906cb235ca182dc9f1872b51a014ead97680add",
        "size": 280208,
        "fail": set(),  # A1 PASS on all 9 elements.
    },
    # Out-of-scope failures present identically on old, new and S1:
    # NDK-linked .so (both built before the self-linker merge).
    "known_other": {
        "V-CHK-E1", "V-CHK-E2",
        # This VM has no java: d8/apksigner exit 127.
        "V-CHK-D1", "V-CHK-Z2",
    },
}

REGRESSION_CASES = [V_REG_1, V_REG_2]

# ---------------------------------------------------------------------------
# Reference package (design §9 V-V-1): aapt2's own output.
# ---------------------------------------------------------------------------
# The design doc's "reference package fully PASSes" bar does NOT hold
# with the checks as implemented (measured 2026-12-11, full run). The
# failures below are aapt2 conventions the checks do not model, NOT
# package defects -- recorded here so V-V-1 stays strict (any failure
# outside this set expires the reference entry) without pretending a
# pass that did not happen. V-7 follow-up: either teach the checks the
# aapt2 conventions or revise the design-doc bar.
REFERENCE_PACKAGE = {
    "id": "REF-aapt2-v3",
    "path": os.path.join(ICON_FIX, "ref-aapt2-v3.apk"),
    "sha256": "b292f448ac964c77d5eff18fc7f35fbc7a54d62be9a3394cf0f3cea7f3cbd91a",
    "size": 16959,
    # Observed full-run failures (2026-12-11):
    "known_fail": {
        # NDK-chain .so: VERNEED present, NEEDED libdl.so, no dl* refs.
        # (E1 PASSES on this package: LOAD align is 0x4000 -- the task
        # brief's "E1 fails" assumption was wrong; NDK r27 defaults to
        # 16K pages.)
        "V-CHK-E2",
        # R.attr table (V-0, from android.jar public stubs) lacks the
        # hidden attributes aapt2 adds: compileSdkVersion 0x01010572,
        # compileSdkVersionCodename 0x01010573.
        "V-CHK-A4",
        # No string/app_name resource: aapt2 leaves label a literal
        # ("网页演示") in the manifest; tiecc convention is 0x7f020000.
        "V-CHK-A6",
        # No string/app_name in arsc (same cause as A6).
        "V-CHK-R3",
        # aapt2 puts mipmap under res/mipmap-<density>-v4/; R4 expects
        # the unqualified directory.
        "V-CHK-R4",
        # aapt2 ZIP order is res/ before resources.arsc; Z1 expects
        # Manifest -> arsc -> res/ -> ... .
        "V-CHK-Z1",
        # apksigner exit 127: no java on this VM (environment, not package).
        "V-CHK-Z2",
    },
    # Failures that may legitimately appear/disappear with the
    # environment (java present/absent); not counted as new failures.
    "env_dependent": {"V-CHK-D1", "V-CHK-Z2"},
    "notes": "D1 is INFO on this package (no classes.dex: hasCode=false).",
}

# ---------------------------------------------------------------------------
# Verification helpers
# ---------------------------------------------------------------------------

def sha256_file(path):
    digest = hashlib.sha256()
    with open(path, "rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def _classify_e3(finding):
    """Split a V-CHK-E3 finding into its sub-rule key."""
    expected = finding.get("expected", "")
    if "into .rodata" in expected:
        return "V-CHK-E3a"
    if "function-pointer" in expected:
        return "V-CHK-E3b"
    if "valid section range" in expected:
        return "V-CHK-E3c"
    return "V-CHK-E3-tool"


def _classify(findings):
    """-> (fail_keys, pass_keys): check ids with a FAIL-severity finding
    (E3 split into a/b/c/tool) and check ids with a PASS finding."""
    fail_keys, pass_keys = set(), set()
    for f in findings:
        cid = f.get("id", "")
        if cid == "V-CHK-E3":
            cid = _classify_e3(f)
        if f.get("severity") in FAIL_SEVERITIES:
            fail_keys.add(cid)
        elif f.get("severity") == "PASS":
            pass_keys.add(cid)
    return fail_keys, pass_keys


def _run_td_verify(target, groups=None):
    """Run td_verify.py on target; return (findings, exit_code).

    Raises RuntimeError if td_verify itself cannot run (exit 2 / no
    JSON output): a harness failure, not a package verdict.
    """
    with tempfile.TemporaryDirectory(prefix="td_fixtures_") as tmpdir:
        out = os.path.join(tmpdir, "report.json")
        argv = [sys.executable, TD_VERIFY, target, "--json", out]
        if groups:
            argv += ["--checks", groups]
        proc = subprocess.run(argv, capture_output=True, text=True)
        if proc.returncode == 2 or not os.path.isfile(out):
            raise RuntimeError(
                "td_verify failed to run on %s (exit %d): %s"
                % (target, proc.returncode, (proc.stderr or proc.stdout)[-500:]))
        with open(out, "r", encoding="utf-8") as fh:
            report = json.load(fh)
        return report.get("findings", []), proc.returncode


def _check_file(path, sha256, size):
    """Return an error string, or None if path/SHA/size match."""
    if not os.path.isfile(path):
        return "missing file: %s" % path
    actual_size = os.path.getsize(path)
    if size is not None and actual_size != size:
        return "%s: size %d != registered %d" % (path, actual_size, size)
    actual_sha = sha256_file(path)
    if actual_sha != sha256:
        return "%s: SHA-256 %s != registered %s" % (path, actual_sha, sha256)
    return None


def _check_pair(pair, scope, results):
    """Verify one old/new pair within scope; append result dicts."""
    name = pair["name"]
    err = _check_file(pair["old_path"], pair["old_sha256"], pair["old_size"])
    if err:
        results.append({"case": name, "side": "old", "status": "FAIL",
                        "detail": err})
        return
    err = _check_file(pair["new_path"], pair["new_sha256"], pair["new_size"])
    if err:
        results.append({"case": name, "side": "new", "status": "FAIL",
                        "detail": err})
        return
    old_findings, _rc = _run_td_verify(pair["old_path"], scope)
    old_fail, _old_pass = _classify(old_findings)
    expected_old = set(pair["old_fail"])
    if old_fail != expected_old:
        results.append({"case": name, "side": "old", "status": "FAIL",
                        "detail": "old FAIL set %s != expected %s"
                                  % (sorted(old_fail), sorted(expected_old))})
    else:
        results.append({"case": name, "side": "old", "status": "PASS",
                        "detail": "old FAIL %s as expected"
                                  % sorted(old_fail)})
    new_findings, _rc = _run_td_verify(pair["new_path"], scope)
    new_fail, new_pass = _classify(new_findings)
    expected_new = set(pair["new_fail"])
    if new_fail != expected_new:
        results.append({"case": name, "side": "new", "status": "FAIL",
                        "detail": "new FAIL set %s != expected %s"
                                  % (sorted(new_fail), sorted(expected_new))})
    else:
        missing_pass = {c for c in expected_old if c not in new_pass}
        # Every check the old package failed must PASS on the new one
        # (for A1: at least one PASS finding and no FAIL finding).
        if missing_pass:
            results.append({"case": name, "side": "new", "status": "FAIL",
                            "detail": "new package lacks PASS for %s"
                                      % sorted(missing_pass)})
        else:
            results.append({"case": name, "side": "new", "status": "PASS",
                            "detail": "new FAIL %s as expected (none)"
                                      % sorted(new_fail)})


def _check_full_audit(label, path, expected_fail, known_other, results):
    """Full-run audit for one package: no failure outside
    expected_fail ∪ known_other (the expiry rule across all groups)."""
    findings, _rc = _run_td_verify(path)
    fail_keys, _pass = _classify(findings)
    allowed = set(expected_fail) | set(known_other)
    extra = fail_keys - allowed
    if extra:
        results.append({"case": label, "side": "full-audit",
                        "status": "EXPIRED",
                        "detail": "unexpected failures outside expected ∪ "
                                  "known_other: %s" % sorted(extra)})
    else:
        results.append({"case": label, "side": "full-audit",
                        "status": "PASS",
                        "detail": "full-run failures %s within expected ∪ "
                                  "known_other" % sorted(fail_keys)})


# ---------------------------------------------------------------------------
# Negative controls (design §9 V-V-1): deliberately corrupted packages.
# Generated on the fly from the registered NEW packages (deterministic,
# stdlib only) so no corrupted binaries are stored anywhere.
# ---------------------------------------------------------------------------

def corrupt_relative_addend(so_bytes):
    """Return (patched .so bytes, description). Adds +1 to the addend of
    one RELATIVE relocation into .rodata, moving it from a string start
    to mid-string. Only the 8-byte addend field of one .rela.dyn entry
    changes; everything else is byte-identical."""
    data = bytearray(so_bytes)

    def u16(o):
        return struct.unpack_from("<H", data, o)[0]

    def u64(o):
        return struct.unpack_from("<Q", data, o)[0]

    e_shoff = u64(0x28)
    e_shentsize = u16(0x3A)
    e_shnum = u16(0x3C)
    e_shstrndx = u16(0x3E)
    secs = []
    for i in range(e_shnum):
        o = e_shoff + i * e_shentsize
        name, _typ, _flags, addr, off, size = struct.unpack_from("<IIQQQQ", data, o)
        secs.append({"name": name, "addr": addr, "off": off, "size": size})
    shstr = secs[e_shstrndx]

    def sname(s):
        end = data.index(b"\0", shstr["off"] + s["name"])
        return data[shstr["off"] + s["name"]:end].decode()

    byname = {sname(s): s for s in secs}
    rela = byname[".rela.dyn"]
    rodata = byname[".rodata"]
    starts = set()
    p, end = rodata["off"], rodata["off"] + rodata["size"]
    while p < end:
        nxt = data.index(b"\0", p)
        if nxt > p:
            starts.add(rodata["addr"] + (p - rodata["off"]))
        p = nxt + 1
    for i in range(rela["size"] // 24):
        o = rela["off"] + i * 24
        r_off, r_info, r_add = struct.unpack_from("<QQq", data, o)
        if (r_info & 0xFFFFFFFF) == 1027 and r_add in starts:  # RELATIVE
            struct.pack_into("<q", data, o + 16, r_add + 1)
            return bytes(data), (
                "rela entry %d r_offset=0x%x addend 0x%x -> 0x%x"
                % (i, r_off, r_add, r_add + 1))
    raise RuntimeError("no RELATIVE into a .rodata string start found")


def corrupt_axml_attr_order(axml_bytes):
    """Return (patched AXML bytes, description). Swaps the first two
    attribute records of the <application> element (theme <-> label),
    so A1 fails on that one element only. Same length; only the two
    20-byte records move."""
    data = bytearray(axml_bytes)
    orig = bytes(data)

    def u16(o):
        return struct.unpack_from("<H", data, o)[0]

    def u32(o):
        return struct.unpack_from("<I", data, o)[0]

    pool_str_off = u32(8 + 20)

    def pool_str(idx):
        off = 8 + pool_str_off + u32(8 + 28 + idx * 4)
        p = off

        def varint(p):
            b0 = data[p]
            if b0 & 0x80:
                return ((b0 & 0x7F) | (data[p + 1] << 7)), p + 2
            return b0, p + 1

        _c, p = varint(p)
        ln, p = varint(p)
        return data[p:p + ln].decode("utf-8")

    pos, target = 8, None
    while pos < len(data):
        ctype = u16(pos)
        csize = u32(pos + 4)
        if ctype == 0x0102 and pool_str(u32(pos + 20)) == "application":
            target = pos
            break
        pos += csize
    if target is None:
        raise RuntimeError("no <application> element found")
    attr_start = u16(target + 24)
    attr_size = u16(target + 26)
    attr_count = u16(target + 28)
    base = target + 16 + attr_start  # node (16) + attrStart
    before = [pool_str(u32(base + i * attr_size + 4)) for i in range(attr_count)]
    a0 = bytes(data[base:base + 20])
    a1 = bytes(data[base + 20:base + 40])
    data[base:base + 20] = a1
    data[base + 20:base + 40] = a0
    after = [pool_str(u32(base + i * attr_size + 4)) for i in range(attr_count)]
    assert len(data) == len(orig) and bytes(data) != orig
    return bytes(data), "application attrs %s -> %s" % (before, after)


def _check_negative_controls(results):
    """V-V-1 negative controls: corrupted new packages must fail exactly
    the targeted check and nothing else (in the targeted scope)."""
    # 1. One RELATIVE addend +1 (mid-string) in the new webview .so.
    new_webview = V_REG_1["pairs"][-1]["new_path"]
    with zipfile.ZipFile(new_webview) as zf:
        so_name = [n for n in zf.namelist() if n.endswith(".so")][0]
        so_bytes = zf.read(so_name)
    with tempfile.TemporaryDirectory(prefix="td_neg_so_") as tmpdir:
        patched, desc = corrupt_relative_addend(so_bytes)
        path = os.path.join(tmpdir, "libwebviewdemo-corrupt.so")
        with open(path, "wb") as fh:
            fh.write(patched)
        findings, _rc = _run_td_verify(path, "E")
        fail_keys, _pass = _classify(findings)
        if fail_keys == {"V-CHK-E3a"}:
            results.append({"case": "NEG-RELATIVE", "side": "corrupt-so",
                            "status": "PASS",
                            "detail": "%s; only V-CHK-E3a FAILs" % desc})
        else:
            results.append({"case": "NEG-RELATIVE", "side": "corrupt-so",
                            "status": "FAIL",
                            "detail": "%s; FAIL set %s != {V-CHK-E3a}"
                                      % (desc, sorted(fail_keys))})
    # 2. One attribute pair swapped in the new manifest.
    with zipfile.ZipFile(V_REG_2["new_path"]) as zf:
        axml_bytes = zf.read("AndroidManifest.xml")
    with tempfile.TemporaryDirectory(prefix="td_neg_axml_") as tmpdir:
        patched, desc = corrupt_axml_attr_order(axml_bytes)
        path = os.path.join(tmpdir, "AndroidManifest-corrupt.xml")
        with open(path, "wb") as fh:
            fh.write(patched)
        findings, _rc = _run_td_verify(path, "A")
        fail_keys, _pass = _classify(findings)
        # A6 is TOOL-MISSING in single-AXML mode (no sibling arsc);
        # that is inherent to the --axml input mode, not the corruption.
        tolerated = {"V-CHK-A6"}
        if fail_keys - tolerated == {"V-CHK-A1"}:
            results.append({"case": "NEG-ATTRORDER", "side": "corrupt-axml",
                            "status": "PASS",
                            "detail": "%s; only V-CHK-A1 FAILs "
                                      "(A6 TOOL-MISSING is mode-inherent)"
                                      % desc})
        else:
            results.append({"case": "NEG-ATTRORDER", "side": "corrupt-axml",
                            "status": "FAIL",
                            "detail": "%s; FAIL set %s != {V-CHK-A1} "
                                      "(+ tolerated A6)" % (desc, sorted(fail_keys))})


def _check_reference_package(results):
    """V-V-1 reference package: actual failures must be exactly the
    recorded known set (modulo environment-dependent ones)."""
    ref = REFERENCE_PACKAGE
    err = _check_file(ref["path"], ref["sha256"], ref["size"])
    if err:
        results.append({"case": ref["id"], "side": "ref",
                        "status": "FAIL", "detail": err})
        return
    findings, _rc = _run_td_verify(ref["path"])
    fail_keys, _pass = _classify(findings)
    known = set(ref["known_fail"])
    env = set(ref["env_dependent"])
    extra = fail_keys - known - env
    missing = (known - env) - fail_keys
    if extra or missing:
        results.append({"case": ref["id"], "side": "ref",
                        "status": "EXPIRED" if extra else "FAIL",
                        "detail": "actual %s; unexpected extra %s; "
                                  "recorded but absent %s"
                                  % (sorted(fail_keys), sorted(extra),
                                     sorted(missing))})
    else:
        results.append({"case": ref["id"], "side": "ref",
                        "status": "PASS",
                        "detail": "failures exactly the recorded aapt2-"
                                  "convention set %s" % sorted(fail_keys)})


# ---------------------------------------------------------------------------
# Entry point
# ---------------------------------------------------------------------------

def run_regression():
    """Run every registered regression case + V-V-1 controls.

    Returns a dict: {"passed": bool, "results": [per-check dicts]}.
    A case is reported EXPIRED (not silently re-baselined) when a
    failure appears outside its expected ∪ known_other set.
    """
    results = []
    # V-REG-1: all 13 pairs in scope E.
    for pair in V_REG_1["pairs"]:
        _check_pair(pair, V_REG_1["scope"], results)
    # Full-run expiry audit on the primary pair (webview), both sides.
    primary = V_REG_1["pairs"][-1]
    _check_full_audit("V-REG-1/webview", primary["old_path"],
                      primary["old_fail"], V_REG_1["known_other"], results)
    _check_full_audit("V-REG-1/webview-new", primary["new_path"],
                      primary["new_fail"], V_REG_1["known_other"], results)
    # V-REG-2: old/new + positive control, in scope A.
    reg2 = V_REG_2
    pair2 = {
        "name": "V-REG-2",
        "old_path": reg2["old_path"], "old_sha256": reg2["old_sha256"],
        "old_size": reg2["old_size"], "old_fail": reg2["old_fail"],
        "new_path": reg2["new_path"], "new_sha256": reg2["new_sha256"],
        "new_size": reg2["new_size"], "new_fail": reg2["new_fail"],
    }
    _check_pair(pair2, reg2["scope"], results)
    ctrl = reg2["positive_control"]
    err = _check_file(ctrl["path"], ctrl["sha256"], ctrl["size"])
    if err:
        results.append({"case": "V-REG-2/S1", "side": "control",
                        "status": "FAIL", "detail": err})
    else:
        findings, _rc = _run_td_verify(ctrl["path"], reg2["scope"])
        fail_keys, _pass = _classify(findings)
        if fail_keys != set(ctrl["fail"]):
            results.append({"case": "V-REG-2/S1", "side": "control",
                            "status": "FAIL",
                            "detail": "S1 FAIL set %s != expected %s"
                                      % (sorted(fail_keys), sorted(ctrl["fail"]))})
        else:
            results.append({"case": "V-REG-2/S1", "side": "control",
                            "status": "PASS",
                            "detail": "S1 A1 PASS on all elements"})
    _check_full_audit("V-REG-2", reg2["old_path"],
                      reg2["old_fail"], reg2["known_other"], results)
    _check_full_audit("V-REG-2-new", reg2["new_path"],
                      reg2["new_fail"], reg2["known_other"], results)
    # V-V-1: aapt2 reference package + negative controls.
    _check_reference_package(results)
    _check_negative_controls(results)
    passed = all(r["status"] == "PASS" for r in results)
    return {"passed": passed, "results": results}


if __name__ == "__main__":
    outcome = run_regression()
    for r in outcome["results"]:
        print("%-6s %-18s %-12s %s"
              % (r["status"], r["case"], r["side"], r["detail"]))
    print("REGRESSION %s (%d checks)"
          % ("PASS" if outcome["passed"] else "FAIL",
             len(outcome["results"])))
    raise SystemExit(0 if outcome["passed"] else 1)

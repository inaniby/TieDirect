"""arsc checks R1-R4 (design STAGE4-VERIFIER-DESIGN.md §4.4).

Dual channel (design §3.4): every check first parses resources.arsc with
the independent ``arsc_reader`` (per AOSP ResourceTypes.h), then cross-checks
against ``aapt2 dump resources``. A missing aapt2 is TOOL-MISSING; a
disagreement between the two channels is TOOL-DIVERGENCE. One exception:
aapt2 does not report TypeSpec flags, so R2 has no tool cross-check and says
so in its finding instead of faking one.

A package without resources.arsc reports TOOL-MISSING for R1-R4, never a
silent skip: the V-REG-1 webview packages (old 294b238 / new d3edac3) have
no arsc, which is expected for them.

Tool-missing rule used here: when the self-parse channel already fails, the
missing tool is noted in the FAIL evidence (the run already fails); when
self-parse passes but the tool cannot be consulted, a TOOL-MISSING finding
is appended.
"""
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

import arsc_reader
from arsc_reader import (
    ArscError, ArscTable, TYPESPEC_FLAG_HAS_NON_DEFAULT_CONFIG, TYPE_STRING,
)
from checker import (
    Finding, register,
    SEVERITY_PASS, SEVERITY_FAIL, SEVERITY_INFO,
    SEVERITY_TOOL_MISSING, SEVERITY_TOOL_DIVERGENCE,
)
from external_tools import run_tool, ToolMissingError

AAPT2 = os.path.join(
    os.path.expanduser("~/workspace/aster-tiecode-plugin/tools/android-14"),
    "aapt2")

# Canonical entry ids for TieDirect packages (design §4.4 R3, V-0 §5:
# aapt2 dump resources on the icon-fix package shows exactly these).
EXPECTED_MIPMAP_ID = 0x7F010000  # mipmap/ic_launcher
EXPECTED_STRING_ID = 0x7F020000  # string/app_name

_RESOURCE_RE = re.compile(
    r"^\s*resource\s+(0x[0-9a-fA-F]+)\s+(\S+)/(\S+)\s*$")
_CONFIG_FILE_RE = re.compile(
    r"^\s*\(([^)]*)\)\s+\(file\)\s+(\S+)\s+type=\S+\s*$")
_CONFIG_STRING_RE = re.compile(r'^\s*\(([^)]*)\)\s+"(.*)"\s*$')


def _missing_arsc(check_id):
    return [Finding(
        id=check_id, severity=SEVERITY_TOOL_MISSING,
        expected="resources.arsc present in the APK",
        actual="no resources.arsc in the APK (V-REG-1 webview packages "
               "have no arsc; this is expected for them, not a skip)",
        evidence="ctx.arsc_name() is None")]


def _load_table(ctx, check_id):
    """Returns (table_or_None, early_findings_or_None).

    early_findings is set when the check cannot run at all: no arsc
    (TOOL-MISSING) or unparsable arsc bytes (FAIL). The parsed table (or
    the parse error) is cached on the context so R1-R4 parse the file
    once; the findings themselves are built fresh per check id, so a
    cached miss still reports under the calling check's own id.
    """
    cached = ctx.cache("arsc_table")
    if cached is None:
        if ctx.arsc_name() is None:
            cached = (None, "missing", None)
        else:
            try:
                cached = (ArscTable(ctx.files[ctx.arsc_name()]), None, None)
            except ArscError as exc:
                cached = (None, "parse-error", str(exc))
        ctx.cache("arsc_table", cached)
    table, kind, detail = cached
    if table is not None:
        return table, None
    if kind == "missing":
        return None, _missing_arsc(check_id)
    return None, [Finding(
        id=check_id, severity=SEVERITY_FAIL,
        expected="resources.arsc parses per AOSP ResourceTypes.h",
        actual="arsc bytes do not parse: %s" % detail,
        evidence="arsc size %d bytes" % len(ctx.files[ctx.arsc_name()]))]


def _run_aapt2(ctx):
    """Run `aapt2 dump resources` once per verify run (cached on ctx).

    The cache key is namespaced (``arsc_aapt2_resources``): the A-checks
    used to cache a different-shaped tuple under the plain
    ``aapt2_resources`` key, and sharing it produced false
    TOOL-DIVERGENCE findings. V-7 renamed the A-checks key to
    ``axml_aapt2_resources``; see the cache-key rule in
    ``td_verify.py`` (VerifyContext.cache): every key carries its
    owning module's prefix, and ``tests/verifier/`` audits that no key
    is shared across modules.

    Returns (status, resources, detail) where status is 'ok', 'missing',
    'failed' or 'unparsable' and resources maps res id (int) ->
    {'type': str, 'name': str, 'configs': [(qualifier, kind, value)]}
    with kind 'file' or 'string'.
    """
    cached = ctx.cache("arsc_aapt2_resources")
    if cached is not None:
        return cached
    try:
        rc, out, err = run_tool([AAPT2, "dump", "resources", ctx.target_path])
    except ToolMissingError:
        result = ("missing", {}, "aapt2 not found at %s" % AAPT2)
        ctx.cache("arsc_aapt2_resources", result)
        return result
    if rc != 0:
        result = ("failed", {},
                  "aapt2 dump resources rc=%d: %s" % (rc, (err or out or "").strip()))
        ctx.cache("arsc_aapt2_resources", result)
        return result
    resources = {}
    current = None
    for line in out.splitlines():
        m = _RESOURCE_RE.match(line)
        if m:
            res_id = int(m.group(1), 16)
            current = {"type": m.group(2), "name": m.group(3), "configs": []}
            resources[res_id] = current
            continue
        if current is None:
            continue
        m = _CONFIG_FILE_RE.match(line)
        if m:
            current["configs"].append((m.group(1), "file", m.group(2)))
            continue
        m = _CONFIG_STRING_RE.match(line)
        if m:
            current["configs"].append((m.group(1), "string", m.group(2)))
    if not resources:
        result = ("unparsable", {}, "aapt2 output has no resource lines: %r" % out[:200])
    else:
        result = ("ok", resources, "aapt2 dump resources: %d resources" % len(resources))
    ctx.cache("arsc_aapt2_resources", result)
    return result


def _aapt2_status(ctx):
    """(status, resources, detail) from the cached aapt2 run."""
    return _run_aapt2(ctx)


def _tool_missing_finding(ctx, check_id):
    _status, _res, detail = _aapt2_status(ctx)
    return Finding(
        id=check_id, severity=SEVERITY_TOOL_MISSING,
        expected="aapt2 dump resources available for dual-channel cross-check",
        actual=detail)


def _self_resource_map(table):
    """res id -> {'type', 'name', 'configs': [(qualifier, kind, value)]} from
    the independent parse, in the same shape as the aapt2 map."""
    out = {}
    for res_id, _pkg, _tid, type_name, _idx, key, configs in table.iter_resources():
        entries = []
        for config, entry in configs:
            if entry.value is None:
                entries.append((config.describe(), "complex", ""))
            elif entry.value.data_type == TYPE_STRING and entry.value.string is not None:
                kind = "file" if entry.value.string.startswith("res/") else "string"
                entries.append((config.describe(), kind, entry.value.string))
            else:
                entries.append((config.describe(), "value", entry.value.describe()))
        out[res_id] = {"type": type_name, "name": key, "configs": sorted(entries)}
    return out


def _compare_maps(check_id, self_map, tool_map, what):
    """TOOL-DIVERGENCE findings for self-parse vs aapt2 disagreements."""
    findings = []
    for res_id in sorted(set(self_map) | set(tool_map)):
        mine = self_map.get(res_id)
        theirs = tool_map.get(res_id)
        if mine is None:
            findings.append(Finding(
                id=check_id, severity=SEVERITY_TOOL_DIVERGENCE,
                expected="%s: resource 0x%08x absent from arsc (self-parse)" % (what, res_id),
                actual="aapt2 lists 0x%08x %s/%s" % (
                    res_id, theirs["type"], theirs["name"]),
                evidence="self-parse vs aapt2 dump resources",
                tool="aapt2 dump resources"))
        elif theirs is None:
            findings.append(Finding(
                id=check_id, severity=SEVERITY_TOOL_DIVERGENCE,
                expected="%s: aapt2 lists resource 0x%08x %s/%s" % (
                    what, res_id, mine["type"], mine["name"]),
                actual="aapt2 dump resources has no 0x%08x" % res_id,
                evidence="self-parse vs aapt2 dump resources",
                tool="aapt2 dump resources"))
        elif (mine["type"], mine["name"], mine["configs"]) != (
                theirs["type"], theirs["name"], sorted(theirs["configs"])):
            findings.append(Finding(
                id=check_id, severity=SEVERITY_TOOL_DIVERGENCE,
                expected="%s: 0x%08x %s/%s configs %s" % (
                    what, res_id, mine["type"], mine["name"], mine["configs"]),
                actual="aapt2: 0x%08x %s/%s configs %s" % (
                    res_id, theirs["type"], theirs["name"],
                    sorted(theirs["configs"])),
                evidence="self-parse vs aapt2 dump resources",
                tool="aapt2 dump resources"))
    return findings


def _finish_with_aapt2(ctx, check_id, findings, self_map, what):
    """Append the aapt2 dual-channel outcome to a check's findings.

    On agreement, records the tool agreement on the PASS finding (or notes
    it in evidence when there is no PASS finding). On disagreement, appends
    TOOL-DIVERGENCE findings. On a missing/failed tool, appends TOOL-MISSING
    (when self-parse passed) or notes it in the FAIL evidence.
    """
    status, tool_map, detail = _aapt2_status(ctx)
    if status == "ok":
        divergences = _compare_maps(check_id, self_map, tool_map, what)
        if divergences:
            findings.extend(divergences)
        else:
            for f in findings:
                if f.severity == SEVERITY_PASS:
                    f.tool = "aapt2 dump resources: agrees (%s)" % detail
                    break
            else:
                if findings:
                    findings[0].tool = (
                        "aapt2 dump resources: agrees on %s (%s)"
                        % (what, detail))
    elif status == "missing":
        if not any(f.severity == SEVERITY_FAIL for f in findings):
            findings.append(_tool_missing_finding(ctx, check_id))
        elif findings:
            findings[0].evidence += "; aapt2 unavailable: %s" % detail
    else:  # 'failed' or 'unparsable': self-parse OK but aapt2 cannot read it
        if not any(f.severity == SEVERITY_FAIL for f in findings):
            findings.append(Finding(
                id=check_id, severity=SEVERITY_TOOL_DIVERGENCE,
                expected="%s: aapt2 dump resources reads the same table" % what,
                actual=detail,
                evidence="self-parse OK; aapt2 cannot read the table",
                tool="aapt2 dump resources"))
        elif findings:
            findings[0].evidence += "; aapt2 disagrees: %s" % detail
    return findings


def _summarize_types(table):
    parts = []
    for package in table.packages:
        for tid in sorted(set([s.type_id for s in package.type_specs] +
                              [t.type_id for t in package.types])):
            spec = package.spec_for(tid)
            chunks = package.types_for(tid)
            parts.append("%s: %d spec, %d Type chunks, %d entries" % (
                package.type_name(tid),
                package.spec_count(tid), len(chunks),
                spec.entry_count if spec else -1))
    return "; ".join(parts)


@register("V-CHK-R1", ("R",))
def check_r1(ctx):
    """R1: package / TypeSpec / Type structure — 1 package, 1 TypeSpec per
    type, 1 Type chunk per entry id per density config (1 entry id x N
    density configs, not N entry ids). Ground truth: AOSP ResourceTypes.h;
    aapt2 dump resources dual channel."""
    check_id = "V-CHK-R1"
    table, early = _load_table(ctx, check_id)
    if early is not None:
        return early
    findings = []
    if len(table.packages) != 1:
        findings.append(Finding(
            id=check_id, severity=SEVERITY_FAIL,
            expected="exactly 1 package in resources.arsc",
            actual="%d packages" % len(table.packages),
            evidence="package ids: %s" % [hex(p.id) for p in table.packages]))
    if table.package_count_declared != len(table.packages):
        findings.append(Finding(
            id=check_id, severity=SEVERITY_FAIL,
            expected="ResTable_header packageCount matches parsed packages",
            actual="declared %d, parsed %d" % (
                table.package_count_declared, len(table.packages))))
    for package in table.packages:
        type_ids = sorted(set([s.type_id for s in package.type_specs] +
                              [t.type_id for t in package.types]))
        for tid in type_ids:
            tname = package.type_name(tid)
            if package.spec_count(tid) != 1:
                findings.append(Finding(
                    id=check_id, severity=SEVERITY_FAIL,
                    expected="exactly 1 TypeSpec for type %s (id %d)" % (tname, tid),
                    actual="%d TypeSpec chunks" % package.spec_count(tid)))
                continue
            spec = package.spec_for(tid)
            chunks = package.types_for(tid)
            raws = [c.config.raw for c in chunks]
            if len(set(raws)) != len(raws):
                findings.append(Finding(
                    id=check_id, severity=SEVERITY_FAIL,
                    expected="one Type chunk per distinct config for type %s" % tname,
                    actual="%d Type chunks but only %d distinct configs" % (
                        len(chunks), len(set(raws))),
                    evidence="duplicate config bytes: %s" % [
                        c.config.describe() for c in chunks]))
            for chunk in chunks:
                if chunk.entry_count != spec.entry_count:
                    findings.append(Finding(
                        id=check_id, severity=SEVERITY_FAIL,
                        expected="Type chunk entryCount == TypeSpec entryCount "
                                 "(%d) for type %s" % (spec.entry_count, tname),
                        actual="Type chunk config %s has entryCount %d" % (
                            chunk.config.describe() or "default",
                            chunk.entry_count)))
            for index in range(spec.entry_count):
                if not package.entry_configs(tid, index):
                    findings.append(Finding(
                        id=check_id, severity=SEVERITY_FAIL,
                        expected="entry index %d of type %s present in >= 1 Type chunk"
                                 % (index, tname),
                        actual="entry 0x%08x has no Type chunk" % arsc_reader.resource_id(
                            package.id, tid, index)))
    if not findings:
        findings.append(Finding(
            id=check_id, severity=SEVERITY_PASS,
            expected="1 package; 1 TypeSpec per type; 1 Type chunk per "
                     "entry id per density config",
            actual="1 package (id 0x%02x, %s); %s" % (
                table.packages[0].id, table.packages[0].name,
                _summarize_types(table))))
    return _finish_with_aapt2(ctx, check_id, findings,
                              _self_resource_map(table), "R1 structure")


@register("V-CHK-R2", ("R",))
def check_r2(ctx):
    """R2: TypeSpec flags — an entry with a non-zero-density config carries
    0x100, an entry with only the default config carries 0x0 (aapt2 2.19
    observed behaviour, design §4.4 R2; verified on out-native-custom.apk).
    aapt2 dump resources does not report TypeSpec flags, so R2 has no tool
    cross-check; that is stated in the finding, not faked."""
    check_id = "V-CHK-R2"
    table, early = _load_table(ctx, check_id)
    if early is not None:
        return early
    findings = []
    checked = 0
    for package in table.packages:
        for spec in package.type_specs:
            tname = package.type_name(spec.type_id)
            for index in range(spec.entry_count):
                checked += 1
                configs = package.entry_configs(spec.type_id, index)
                densities = sorted(set(c.density for c, _e in configs))
                expected = (TYPESPEC_FLAG_HAS_NON_DEFAULT_CONFIG
                            if any(d != 0 for d in densities) else 0x0)
                actual = spec.flag_for(index)
                if actual != expected:
                    findings.append(Finding(
                        id=check_id, severity=SEVERITY_FAIL,
                        expected="TypeSpec flag 0x%03x for %s entry %d "
                                 "(0x%08x): %s" % (
                                     expected, tname, index,
                                     arsc_reader.resource_id(
                                         package.id, spec.type_id, index),
                                     "non-zero-density config present"
                                     if expected else "default config only"),
                        actual="flag 0x%03x" % actual if actual is not None else "no flag",
                        evidence="configs present: densities %s" % densities))
    if not findings:
        findings.append(Finding(
            id=check_id, severity=SEVERITY_PASS,
            expected="entries with a non-zero-density config flag 0x100; "
                     "default-only entries flag 0x0",
            actual="%d entries checked, all flags match" % checked,
            tool="no tool cross-check: aapt2 dump resources does not "
                 "report TypeSpec flags"))
    return findings


@register("V-CHK-R3", ("R",))
def check_r3(ctx):
    """R3: entry ids agree with the manifest references — mipmap/ic_launcher
    is 0x7f010000, string/app_name is 0x7f020000 (design §4.4 R3, V-0 §5).
    The manifest side is a byte-level presence check (the icon reference
    bytes and the app_name string bytes in AndroidManifest.xml); the full
    attribute-level cross-check is A6's job (V-3)."""
    check_id = "V-CHK-R3"
    table, early = _load_table(ctx, check_id)
    if early is not None:
        return early
    findings = []
    app_name_value = None
    for type_name, key, expected_id in (
            ("mipmap", "ic_launcher", EXPECTED_MIPMAP_ID),
            ("string", "app_name", EXPECTED_STRING_ID)):
        found = None
        for package in table.packages:
            tid = package.type_id_for(type_name)
            if tid is None:
                continue
            index = package.entry_index_for_key(tid, key)
            if index is not None:
                found = (package, tid, index)
                break
        if found is None:
            findings.append(Finding(
                id=check_id, severity=SEVERITY_FAIL,
                expected="%s/%s present in arsc with id 0x%08x" % (
                    type_name, key, expected_id),
                actual="no %s entry named %s" % (type_name, key)))
            continue
        package, tid, index = found
        actual_id = arsc_reader.resource_id(package.id, tid, index)
        if actual_id != expected_id:
            findings.append(Finding(
                id=check_id, severity=SEVERITY_FAIL,
                expected="%s/%s has id 0x%08x" % (type_name, key, expected_id),
                actual="id 0x%08x (package 0x%02x, type %d, entry %d)" % (
                    actual_id, package.id, tid, index)))
        if type_name == "string":
            configs = package.entry_configs(tid, index)
            if configs and configs[0][1].value is not None:
                app_name_value = configs[0][1].value.string
    if not any(f.severity == SEVERITY_FAIL for f in findings):
        manifest_name = ctx.manifest_name()
        if manifest_name is None:
            findings.append(Finding(
                id=check_id, severity=SEVERITY_FAIL,
                expected="AndroidManifest.xml present for the R3 cross-check",
                actual="no AndroidManifest.xml in the APK"))
        else:
            manifest = ctx.files[manifest_name]
            icon_bytes = struct.pack("<I", EXPECTED_MIPMAP_ID)
            count = manifest.count(icon_bytes)
            if count < 1:
                findings.append(Finding(
                    id=check_id, severity=SEVERITY_FAIL,
                    expected="manifest references icon 0x%08x (LE bytes present)"
                             % EXPECTED_MIPMAP_ID,
                    actual="0x%08x byte pattern not found in AndroidManifest.xml"
                           % EXPECTED_MIPMAP_ID,
                    evidence="byte-level presence check; attribute-level "
                             "cross-check is A6 (V-3)"))
            if app_name_value is not None:
                present = (app_name_value.encode("utf-8") in manifest
                           or app_name_value.encode("utf-16-le") in manifest)
                if not present:
                    findings.append(Finding(
                        id=check_id, severity=SEVERITY_FAIL,
                        expected="manifest label text matches arsc string/app_name "
                                 "(%r)" % app_name_value,
                        actual="label bytes not found in AndroidManifest.xml "
                               "(neither UTF-8 nor UTF-16LE)",
                        evidence="byte-level presence check; attribute-level "
                                 "cross-check is A6 (V-3)"))
    if not findings:
        findings.append(Finding(
            id=check_id, severity=SEVERITY_PASS,
            expected="mipmap/ic_launcher 0x7f010000, string/app_name "
                     "0x7f020000, both referenced by the manifest",
            actual="ids match; manifest contains icon reference bytes and "
                   "label text %r" % app_name_value))
    return _finish_with_aapt2(ctx, check_id, findings,
                              _self_resource_map(table), "R3 entry ids")


@register("V-CHK-R4", ("R",))
def check_r4(ctx):
    """R4: config densities match res/ files one-to-one — every density
    config has its PNG file, no dangling config, no missing file (design
    §4.4 R4). The entry's STRING value is the file path; the check verifies
    it exists in the ZIP and that its directory qualifier matches the
    config density, and the reverse: every res/<arsc-type>-*/ file is
    referenced by some config."""
    check_id = "V-CHK-R4"
    table, early = _load_table(ctx, check_id)
    if early is not None:
        return early
    findings = []
    referenced = set()
    checked_configs = 0
    for package in table.packages:
        for res_id, _pkg, _tid, type_name, _idx, key, configs in table.iter_resources():
            for config, entry in configs:
                if entry.value is None or entry.value.data_type != TYPE_STRING:
                    continue
                path = entry.value.string
                if path is None or not path.startswith("res/"):
                    continue
                checked_configs += 1
                referenced.add(path)
                if path not in ctx.files:
                    findings.append(Finding(
                        id=check_id, severity=SEVERITY_FAIL,
                        expected="density config %s of 0x%08x %s/%s has its file" % (
                            config.describe() or "default", res_id, type_name, key),
                        actual="file %s missing from the APK" % path,
                        evidence="config density %d, value %r" % (
                            config.density, path)))
                    continue
                dirname = path.split("/")[1] if path.count("/") >= 2 else ""
                if config.density != 0 and config.density in arsc_reader.DENSITY_NAMES:
                    expected_dir = "%s-%s" % (
                        type_name, arsc_reader.DENSITY_NAMES[config.density])
                    if dirname != expected_dir:
                        findings.append(Finding(
                            id=check_id, severity=SEVERITY_FAIL,
                            expected="density %d (%s) config value under res/%s/" % (
                                config.density,
                                arsc_reader.DENSITY_NAMES[config.density],
                                expected_dir),
                            actual="value %s is under res/%s/" % (path, dirname)))
                elif config.is_default():
                    if dirname != type_name:
                        findings.append(Finding(
                            id=check_id, severity=SEVERITY_FAIL,
                            expected="default-config value under res/%s/" % type_name,
                            actual="value %s is under res/%s/" % (path, dirname)))
    arsc_types = set()
    for package in table.packages:
        for tid in set([s.type_id for s in package.type_specs] +
                       [t.type_id for t in package.types]):
            arsc_types.add(package.type_name(tid))
    for name in sorted(ctx.files):
        if not name.startswith("res/") or name.count("/") != 2:
            continue
        dirname, basename = name.split("/")[1], name.split("/")[2]
        type_part = dirname.split("-", 1)[0]
        if type_part not in arsc_types:
            continue  # not an arsc-backed type (e.g. res/layout/*.xml)
        if name not in referenced:
            key = basename.rsplit(".", 1)[0]
            findings.append(Finding(
                id=check_id, severity=SEVERITY_FAIL,
                expected="res file %s referenced by an arsc config" % name,
                actual="no arsc config value points at %s "
                       "(entry key %s, type %s)" % (name, key, type_part)))
    if not findings:
        findings.append(Finding(
            id=check_id, severity=SEVERITY_PASS,
            expected="every density config has its res/ file; every res/ "
                     "file under an arsc type is referenced",
            actual="%d file-valued configs checked, %d files referenced, "
                   "no dangling config, no missing file" % (
                       checked_configs, len(referenced))))
    return _finish_with_aapt2(ctx, check_id, findings,
                              _self_resource_map(table), "R4 config files")

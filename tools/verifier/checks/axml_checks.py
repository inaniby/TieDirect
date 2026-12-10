"""AXML checks V-CHK-A1..A6 (group "A").

Ground truth: AOSP ``libandroidfw`` ``ResourceTypes.h`` (see axml_reader)
plus ``aapt2 dump xmltree`` / ``aapt2 dump resources`` as the second
channel (design STAGE4-VERIFIER-DESIGN.md §4.2, §5; V-0 probe report
§4/§5). The framework resource-id table comes from ``r_attr.py``
(rebuilt from android.jar API 35); it is never copied from tiecc's
``axml.cpp`` ``AndroidAttrResId`` table (red line I-1).

Checks:
  A1  element attribute order (android-ns attrs by framework res id
      ascending first, then no-ns / unknown-id attrs, order preserved)
  A2  attribute value types (label STRING, icon REFERENCE 0x7f010000,
      versionCode INT_DEC, versionName STRING, theme REFERENCE)
  A3  string pool (UTF-8/UTF-16 flag vs actual encoding, valid refs)
  A4  resource map (ids in R.attr or app range; count vs attribute names)
  A5  chunk structure (START_ELEM headerSize 16 / attributeStart 20 /
      attributeSize 20; chunk sizes tile the file; D-INT-20)
  A6  manifest vs arsc (label/icon refs exist; TEMPORARY form: aapt2
      dump resources is the primary channel and the raw resources.arsc
      bytes are only existence-checked -- see _raw_arsc_probe -- until
      V-6 lands arsc_reader, when A6 switches to it)

Dual channel: every check first judges from our own parse, then cross-
checks with aapt2. A missing aapt2 is TOOL-MISSING (a FAIL, never a
silent skip); a disagreement between our parse and aapt2 is
TOOL-DIVERGENCE with both sides attached. In single-AXML mode
(--axml) aapt2 runs against a temporary minimal ZIP holding the
manifest (aapt2 dump xmltree needs an APK container; the temp ZIP is
only a tool-input shim, the artifact itself is untouched). A6 has no
arsc in single-AXML mode and reports TOOL-MISSING rather than skipping.
"""
import os
import re
import struct
import sys
import tempfile
import zipfile
from contextlib import contextmanager

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

import axml_reader
from axml_reader import (
    ANDROID_NS_URI, RES_XML_TYPE, RES_STRING_POOL_TYPE,
    RES_XML_RESOURCE_MAP_TYPE, RES_XML_START_NAMESPACE_TYPE,
    RES_XML_END_NAMESPACE_TYPE, RES_XML_START_ELEMENT_TYPE,
    RES_XML_END_ELEMENT_TYPE, RES_XML_CDATA_TYPE,
    TYPE_STRING, TYPE_REFERENCE, TYPE_INT_DEC,
    STRING_POOL_HEADER_SIZE, NODE_SIZE, ATTR_EXT_SIZE, ATTRIBUTE_SIZE,
    RES_VALUE_SIZE,
)
from checker import (
    Finding, register,
    SEVERITY_PASS, SEVERITY_FAIL,
    SEVERITY_TOOL_MISSING, SEVERITY_TOOL_DIVERGENCE,
)
from external_tools import run_tool, ToolMissingError
from r_attr import R_ATTR, R_ATTR_BY_ID

AAPT2 = os.path.expanduser(
    "~/workspace/aster-tiecode-plugin/tools/android-14/aapt2")

# aapt2-observed canonical attribute orders (design §1.2, V-0 §5: the
# S1 package's orders, verified byte-identical with the fixed package).
# Only applied when an element's attribute multiset matches exactly.
PINNED_ORDERS = {
    "manifest": ["android:versionCode", "android:versionName", "package"],
    "application": ["android:theme", "android:label", "android:icon",
                    "android:hasCode"],
    "activity": ["android:label", "android:name", "android:exported",
                 "android:launchMode", "android:screenOrientation",
                 "android:configChanges"],
    "uses-sdk": ["android:minSdkVersion", "android:targetSdkVersion"],
    "uses-permission": ["android:name"],
    "meta-data": ["android:name", "android:value"],
}

# A2: attribute name -> (expected Res_value dataType, type name).
EXPECTED_TYPES = {
    "label": (TYPE_STRING, "STRING"),
    "icon": (TYPE_REFERENCE, "REFERENCE"),
    "versionCode": (TYPE_INT_DEC, "INT_DEC"),
    "versionName": (TYPE_STRING, "STRING"),
    "theme": (TYPE_REFERENCE, "REFERENCE"),
}

ICON_RES_ID = 0x7F010000       # mipmap/ic_launcher
APP_NAME_RES_ID = 0x7F020000   # string/app_name

APP_RES_MIN = 0x7F000000
APP_RES_MAX = 0x7FFFFFFF
FRAMEWORK_RES_MIN = 0x01000000
FRAMEWORK_RES_MAX = 0x01FFFFFF


# ---------------------------------------------------------------------------
# Input helpers
# ---------------------------------------------------------------------------

def _manifest(ctx):
    """(name, bytes) of the manifest: AndroidManifest.xml in APK mode,
    the single file in --axml mode; (None, None) when absent."""
    name = ctx.manifest_name()
    if name is not None:
        return name, ctx.files[name]
    if ctx.kind == "axml":
        for n, data in ctx.files.items():
            return n, data
    return None, None


def _parse_doc(ctx):
    """Cached (doc, error): doc is None when parsing failed outright."""
    cached = ctx.cache("axml_doc")
    if cached is None:
        _name, data = _manifest(ctx)
        if data is None:
            cached = (None, "no AndroidManifest.xml in target")
        else:
            try:
                cached = (axml_reader.parse_axml(data), None)
            except axml_reader.AxmlError as exc:
                cached = (None, str(exc))
        ctx.cache("axml_doc", cached)
    return cached


def _doc_or_fail(ctx, check_id):
    """(doc, findings): findings is non-None when the check cannot run."""
    doc, error = _parse_doc(ctx)
    if doc is None:
        return None, [Finding(
            id=check_id, severity=SEVERITY_FAIL,
            expected="AndroidManifest.xml parses as AXML",
            actual="unparsable: %s" % error)]
    return doc, None


@contextmanager
def _temp_apk(manifest_bytes=None, arsc_bytes=None):
    """Context manager yielding a minimal ZIP path holding the given
    entries, so aapt2 (which needs an APK container) can read a bare
    AXML / arsc in single-file mode. The artifact is never modified."""
    tmp = tempfile.TemporaryDirectory(prefix="td_verify_aapt2_")
    path = os.path.join(tmp.name, "probe.apk")
    with zipfile.ZipFile(path, "w", zipfile.ZIP_STORED) as zf:
        if manifest_bytes is not None:
            zf.writestr("AndroidManifest.xml", manifest_bytes)
        if arsc_bytes is not None:
            zf.writestr("resources.arsc", arsc_bytes)
    try:
        yield path
    finally:
        tmp.cleanup()


# ---------------------------------------------------------------------------
# aapt2 second channel
# ---------------------------------------------------------------------------

_ATTR_RE = re.compile(
    r"^(?:(.+):)?([^:=\(]+)(?:\(0x([0-9a-fA-F]+)\))?=(.*)$")
_ELEM_RE = re.compile(r"^E: (\S+)(?: \(line=(\d+)\))?$")


def _parse_aapt2_xmltree(text):
    """Parse `aapt2 dump xmltree` output into
    [{path, attrs: [(ns_uri|None, name, res_id|None, value_text)]}].
    Nesting is read from indentation: an E/A line belongs to the
    nearest preceding line with a strictly smaller indent (aapt2
    indents a child element 4 spaces deeper than its parent and an
    attribute 2 spaces deeper than its element)."""
    elements = []
    stack = []  # (indent, element), innermost last
    for raw in text.splitlines():
        if not raw.strip():
            continue
        indent = len(raw) - len(raw.lstrip(" "))
        body = raw.strip()
        if body.startswith("N:"):
            continue
        if body.startswith("E:"):
            m = _ELEM_RE.match(body)
            if not m:
                continue
            elem = {"name": m.group(1), "attrs": []}
            while stack and stack[-1][0] >= indent:
                stack.pop()
            if stack:
                elem["path"] = stack[-1][1]["path"] + "/" + elem["name"]
            else:
                elem["path"] = elem["name"]
            stack.append((indent, elem))
            elements.append(elem)
        elif body.startswith("A:"):
            m = _ATTR_RE.match(body[3:].strip())
            if not m:
                continue
            while stack and stack[-1][0] >= indent:
                stack.pop()
            if not stack:
                continue
            value = m.group(4)
            if " (Raw: " in value:
                value = value.split(" (Raw: ", 1)[0]
            stack[-1][1]["attrs"].append((
                m.group(1),
                m.group(2),
                int(m.group(3), 16) if m.group(3) else None,
                value.strip(),
            ))
    return elements


def _aapt2_value_type(value):
    """Map an aapt2 attribute value rendering to a Res_value type name."""
    v = value.strip()
    if v.startswith('"'):
        return "STRING"
    if v.startswith("@"):
        return "REFERENCE"
    if v in ("true", "false"):
        return "INT_BOOLEAN"
    if re.fullmatch(r"-?\d+", v):
        return "INT_DEC"
    if re.fullmatch(r"0x[0-9a-fA-F]+", v):
        return "INT_HEX"
    return "UNKNOWN(%s)" % v


def _aapt2_xmltree(ctx):
    """Cached (elements|None, status, detail).

    status: "ok" | "missing" (no aapt2) | "failed" (aapt2 errored).
    In --axml mode aapt2 runs on a temp minimal ZIP (see _temp_apk)."""
    cached = ctx.cache("axml_aapt2_xmltree")
    if cached is not None:
        return cached
    _name, manifest_bytes = _manifest(ctx)
    try:
        if ctx.kind == "apk":
            rc, out, err = run_tool([AAPT2, "dump", "xmltree",
                                     "--file", "AndroidManifest.xml",
                                     ctx.target_path])
        else:
            with _temp_apk(manifest_bytes=manifest_bytes) as apk_path:
                rc, out, err = run_tool([AAPT2, "dump", "xmltree",
                                         "--file", "AndroidManifest.xml",
                                         apk_path])
    except ToolMissingError:
        cached = (None, "missing", "aapt2 not found: %s" % AAPT2)
        ctx.cache("axml_aapt2_xmltree", cached)
        return cached
    if rc != 0:
        cached = (None, "failed",
                  "aapt2 dump xmltree rc=%d: %s" % (rc, (err or out).strip()))
    else:
        cached = (_parse_aapt2_xmltree(out), "ok", "aapt2 dump xmltree: OK")
    ctx.cache("axml_aapt2_xmltree", cached)
    return cached


def _parse_aapt2_resources(text):
    """Parse `aapt2 dump resources` into
    {res_id: {"type": str, "name": str, "value": str|None, "configs": []}}."""
    resources = {}
    current = None
    for raw in text.splitlines():
        m = re.match(r"\s*resource 0x([0-9a-fA-F]+) (\S+)/(\S+)\s*$", raw)
        if m:
            current = {"type": m.group(2), "name": m.group(3),
                       "value": None, "configs": []}
            resources[int(m.group(1), 16)] = current
            continue
        if current is not None:
            m = re.match(r'\s*\(([^)]*)\)\s*"(.*)"\s*$', raw)
            if m:
                current["value"] = m.group(2)
                current["configs"].append(m.group(1))
                continue
            m = re.match(r"\s*\(([^)]*)\) \(file\) (\S+)", raw)
            if m:
                current["configs"].append(m.group(1))
    return resources


def _sibling_arsc(ctx):
    """resources.arsc sitting next to a single --axml manifest, if any."""
    _name, _data = _manifest(ctx)
    path = ctx.paths.get(_name) if _name else None
    if not path:
        return None
    sibling = os.path.join(os.path.dirname(path), "resources.arsc")
    if os.path.isfile(sibling):
        with open(sibling, "rb") as fh:
            return fh.read()
    return None


def _aapt2_resources(ctx):
    """Cached (resources|None, status, detail) for `aapt2 dump resources`.

    status: "ok" | "missing" (no aapt2) | "failed" (aapt2 errored) |
    "no-arsc" (no resources.arsc available to check)."""
    cached = ctx.cache("axml_aapt2_resources")
    if cached is not None:
        return cached
    if ctx.kind == "apk":
        arsc_bytes = ctx.files.get("resources.arsc")
        if arsc_bytes is None:
            cached = (None, "no-arsc", "APK has no resources.arsc")
            ctx.cache("axml_aapt2_resources", cached)
            return cached
        apk_path = ctx.target_path
        try:
            rc, out, err = run_tool([AAPT2, "dump", "resources", apk_path])
        except ToolMissingError:
            cached = (None, "missing", "aapt2 not found: %s" % AAPT2)
            ctx.cache("axml_aapt2_resources", cached)
            return cached
    else:
        arsc_bytes = _sibling_arsc(ctx)
        if arsc_bytes is None:
            cached = (None, "no-arsc",
                      "single-AXML mode: no sibling resources.arsc")
            ctx.cache("axml_aapt2_resources", cached)
            return cached
        _name, manifest_bytes = _manifest(ctx)
        try:
            with _temp_apk(manifest_bytes=manifest_bytes,
                           arsc_bytes=arsc_bytes) as apk_path:
                rc, out, err = run_tool([AAPT2, "dump", "resources", apk_path])
        except ToolMissingError:
            cached = (None, "missing", "aapt2 not found: %s" % AAPT2)
            ctx.cache("axml_aapt2_resources", cached)
            return cached
    if rc != 0:
        cached = (None, "failed",
                  "aapt2 dump resources rc=%d: %s" % (rc, (err or out).strip()))
    else:
        cached = (_parse_aapt2_resources(out), "ok",
                  "aapt2 dump resources: OK")
    ctx.cache("axml_aapt2_resources", cached)
    return cached


def _tool_missing_finding(check_id, detail):
    return Finding(id=check_id, severity=SEVERITY_TOOL_MISSING,
                   expected="external tool available for cross-check",
                   actual=detail)


# ---------------------------------------------------------------------------
# A1: attribute order
# ---------------------------------------------------------------------------

def _expected_attr_order(elem):
    """android-ns attrs by framework res id ascending first, then no-ns /
    unknown-id attrs with relative order preserved (stable sort)."""
    def key(item):
        index, attr = item
        if attr.is_android_ns and attr.res_id is not None:
            return (0, attr.res_id)
        return (1, index)
    return [attr for _i, attr in
            sorted(enumerate(elem.attrs), key=key)]


@register("V-CHK-A1", {"A"})
def check_a1(ctx):
    findings = []
    doc, fail = _doc_or_fail(ctx, "V-CHK-A1")
    if fail:
        return fail
    aapt2_elems, aapt2_status, aapt2_detail = _aapt2_xmltree(ctx)
    # Own parse vs aapt2, computed first so the per-element tool note
    # only claims agreement where the two actually agree.
    aapt2_orders = {}
    aapt2_divergence = None
    if aapt2_status == "ok":
        own = [(e.path, e.attr_names()) for e in doc.elements]
        theirs = [(e["path"],
                   [("android:" + n if ns == ANDROID_NS_URI else n)
                    for (ns, n, _rid, _v) in e["attrs"]])
                  for e in aapt2_elems]
        aapt2_orders = {path: names for path, names in theirs}
        if own != theirs:
            diffs = []
            for o, t in zip(own, theirs):
                if o != t:
                    diffs.append("%s: own %s vs aapt2 %s"
                                 % (o[0], o[1], t[1]))
            if len(own) != len(theirs):
                diffs.append("element count: own %d vs aapt2 %d"
                             % (len(own), len(theirs)))
            aapt2_divergence = "; ".join(diffs)

    for elem in doc.elements:
        expected = _expected_attr_order(elem)
        actual_names = elem.attr_names()
        expected_names = [a.qualified_name() for a in expected]
        pinned = PINNED_ORDERS.get(elem.name)
        pinned_ok = True
        if pinned is not None and sorted(actual_names) == sorted(pinned):
            pinned_ok = actual_names == pinned
        evidence = "element %s: %d attrs" % (elem.path, len(elem.attrs))
        if pinned is not None and sorted(actual_names) == sorted(pinned):
            evidence += "; S1 pinned order: %s" % ", ".join(pinned)
        agrees = (aapt2_status == "ok"
                  and aapt2_orders.get(elem.path) == actual_names)
        if actual_names == expected_names and pinned_ok:
            findings.append(Finding(
                id="V-CHK-A1", severity=SEVERITY_PASS,
                expected="attrs in id order: %s" % ", ".join(expected_names),
                actual="attrs in id order: %s" % ", ".join(actual_names),
                evidence=evidence,
                tool="aapt2 dump xmltree: agrees" if agrees else ""))
        else:
            findings.append(Finding(
                id="V-CHK-A1", severity=SEVERITY_FAIL,
                expected="attrs in id order: %s" % ", ".join(expected_names),
                actual="attrs in file order: %s" % ", ".join(actual_names),
                evidence=evidence + ("; pinned order violated"
                                     if not pinned_ok else "")))

    if aapt2_status == "missing":
        findings.append(_tool_missing_finding("V-CHK-A1", aapt2_detail))
    elif aapt2_status == "failed":
        findings.append(Finding(
            id="V-CHK-A1", severity=SEVERITY_TOOL_DIVERGENCE,
            expected="aapt2 dump xmltree parses the manifest",
            actual=aapt2_detail))
    elif aapt2_divergence is not None:
        findings.append(Finding(
            id="V-CHK-A1", severity=SEVERITY_TOOL_DIVERGENCE,
            expected="own parse and aapt2 agree on element/attribute order",
            actual=aapt2_divergence,
            tool=aapt2_detail))
    return findings


# ---------------------------------------------------------------------------
# A2: attribute value types
# ---------------------------------------------------------------------------

@register("V-CHK-A2", {"A"})
def check_a2(ctx):
    findings = []
    doc, fail = _doc_or_fail(ctx, "V-CHK-A2")
    if fail:
        return fail
    aapt2_elems, aapt2_status, aapt2_detail = _aapt2_xmltree(ctx)
    aapt2_by_path = {}
    if aapt2_status == "ok":
        for elem in aapt2_elems:
            aapt2_by_path[elem["path"]] = {
                (ns, name): (res_id, value)
                for (ns, name, res_id, value) in elem["attrs"]}

    checked = 0
    for elem in doc.elements:
        for attr in elem.attrs:
            if not attr.is_android_ns or attr.name not in EXPECTED_TYPES:
                continue
            checked += 1
            exp_type, exp_name = EXPECTED_TYPES[attr.name]
            problems = []
            if attr.value.data_type != exp_type:
                problems.append("type %s != %s"
                                % (attr.value.type_name, exp_name))
            if attr.name == "icon" and attr.value.data != ICON_RES_ID:
                problems.append("icon data 0x%08x != 0x%08x"
                                % (attr.value.data, ICON_RES_ID))
            tool_note = ""
            if aapt2_status == "ok":
                entry = aapt2_by_path.get(elem.path, {}).get(
                    (ANDROID_NS_URI, attr.name))
                if entry is None:
                    findings.append(Finding(
                        id="V-CHK-A2", severity=SEVERITY_TOOL_DIVERGENCE,
                        expected="aapt2 sees %s:%s on %s"
                        % (ANDROID_NS_URI, attr.name, elem.path),
                        actual="aapt2 does not list it (own parse does)",
                        tool=aapt2_detail))
                else:
                    _rid, aapt2_value = entry
                    # Divergence means own parse and aapt2 disagree with
                    # each other -- not that both disagree with the spec
                    # (that is the FAIL finding below).
                    if _aapt2_value_type(aapt2_value) != attr.value.type_name:
                        findings.append(Finding(
                            id="V-CHK-A2", severity=SEVERITY_TOOL_DIVERGENCE,
                            expected="%s:%s is %s (own parse)"
                            % (ANDROID_NS_URI, attr.name,
                               attr.value.type_name),
                            actual="aapt2 renders it as %r (%s)"
                            % (aapt2_value,
                               _aapt2_value_type(aapt2_value)),
                            tool=aapt2_detail))
                    else:
                        tool_note = "aapt2 dump xmltree: type agrees"
            if problems:
                findings.append(Finding(
                    id="V-CHK-A2", severity=SEVERITY_FAIL,
                    expected="%s:%s is %s%s"
                    % (ANDROID_NS_URI, attr.name, exp_name,
                       " = 0x%08x" % ICON_RES_ID
                       if attr.name == "icon" else ""),
                    actual="%s:%s is %s = %s (%s)"
                    % (ANDROID_NS_URI, attr.name, attr.value.type_name,
                       attr.value.describe(doc.string_pool), elem.path),
                    tool=tool_note))
            else:
                findings.append(Finding(
                    id="V-CHK-A2", severity=SEVERITY_PASS,
                    expected="%s:%s is %s"
                    % (ANDROID_NS_URI, attr.name, exp_name),
                    actual="%s:%s is %s = %s (%s)"
                    % (ANDROID_NS_URI, attr.name, attr.value.type_name,
                       attr.value.describe(doc.string_pool), elem.path),
                    tool=tool_note))
    if checked == 0:
        findings.append(Finding(
            id="V-CHK-A2", severity=SEVERITY_FAIL,
            expected="manifest has label/icon/versionCode/versionName/theme",
            actual="none of label/icon/versionCode/versionName/theme found"))
    if aapt2_status == "missing":
        findings.append(_tool_missing_finding("V-CHK-A2", aapt2_detail))
    elif aapt2_status == "failed":
        findings.append(Finding(
            id="V-CHK-A2", severity=SEVERITY_TOOL_DIVERGENCE,
            expected="aapt2 dump xmltree parses the manifest",
            actual=aapt2_detail))
    return findings


# ---------------------------------------------------------------------------
# A3: string pool
# ---------------------------------------------------------------------------

@register("V-CHK-A3", {"A"})
def check_a3(ctx):
    findings = []
    doc, fail = _doc_or_fail(ctx, "V-CHK-A3")
    if fail:
        return fail
    pool = doc.string_pool
    pool_problems = [p for p in doc.problems
                     if p.startswith("string pool")
                     or p.startswith("string index")]
    encoding = "UTF-8" if pool.is_utf8 else "UTF-16"
    summary = ("string pool: %d strings, %s (flags 0x%03x), "
               "stringsStart %d" % (pool.count, encoding, pool.flags,
                                    pool.strings_start))
    aapt2_elems, aapt2_status, aapt2_detail = _aapt2_xmltree(ctx)
    if pool_problems:
        for problem in pool_problems:
            findings.append(Finding(
                id="V-CHK-A3", severity=SEVERITY_FAIL,
                expected="string pool flags match actual encoding; "
                         "all string references valid and in bounds",
                actual=problem, evidence=summary))
    else:
        findings.append(Finding(
            id="V-CHK-A3", severity=SEVERITY_PASS,
            expected="string pool flags match actual encoding; "
                     "all string references valid and in bounds",
            actual=summary + "; all %d strings decode and round-trip"
                     % len(pool.strings),
            tool="aapt2 dump xmltree: pool readable"
            if aapt2_status == "ok" else ""))
    if aapt2_status == "missing":
        findings.append(_tool_missing_finding("V-CHK-A3", aapt2_detail))
    elif aapt2_status == "failed":
        findings.append(Finding(
            id="V-CHK-A3", severity=SEVERITY_TOOL_DIVERGENCE,
            expected="aapt2 dump xmltree parses the manifest",
            actual=aapt2_detail))
    return findings


# ---------------------------------------------------------------------------
# A4: resource map
# ---------------------------------------------------------------------------

@register("V-CHK-A4", {"A"})
def check_a4(ctx):
    findings = []
    doc, fail = _doc_or_fail(ctx, "V-CHK-A4")
    if fail:
        return fail
    violations = []
    android_attrs = [a for e in doc.elements for a in e.attrs
                     if a.is_android_ns]
    distinct_names = sorted({a.name for a in android_attrs})
    name_indices = {a.name_idx for a in android_attrs}
    resmap = doc.resource_map
    if not android_attrs:
        violations.append("manifest has no android-namespace attributes "
                          "to map")
    elif not resmap:
        violations.append("resource map is empty but %d android-namespace "
                          "attributes are present" % len(android_attrs))
    else:
        # Count must match the attribute-name count; the only accepted
        # variant is a map padded to max(name index)+1 with zeroes in the
        # non-attribute slots (string-pool-indexed layout).
        if len(resmap) == len(distinct_names):
            pass
        elif name_indices and len(resmap) == max(name_indices) + 1 and \
                all(resmap[i] == 0 for i in range(len(resmap))
                    if i not in name_indices):
            pass
        else:
            violations.append(
                "resource map has %d entries but %d distinct "
                "android-namespace attribute names (%s)"
                % (len(resmap), len(distinct_names),
                   ", ".join(distinct_names)))
        for i, rid in enumerate(resmap):
            if rid == 0:
                if i not in name_indices:
                    continue  # accepted padding (see count rule above)
                violations.append(
                    "resource map[%d] is 0 for an attribute-name string"
                    % i)
            elif rid in R_ATTR_BY_ID:
                pass
            elif APP_RES_MIN <= rid <= APP_RES_MAX:
                pass  # application resource id
            else:
                violations.append(
                    "resource map[%d] = 0x%08x is neither in android.jar "
                    "R.attr nor in the app range 0x7f000000-0x7fffffff"
                    % (i, rid))
        for attr in android_attrs:
            if attr.name_idx >= len(resmap):
                violations.append(
                    "android:%s (string %d) has no resource-map entry "
                    "(map has %d entries)"
                    % (attr.name, attr.name_idx, len(resmap)))
            elif attr.name in R_ATTR:
                if resmap[attr.name_idx] != R_ATTR[attr.name]:
                    violations.append(
                        "android:%s maps to 0x%08x, but android.jar R.attr "
                        "says 0x%08x"
                        % (attr.name, resmap[attr.name_idx],
                           R_ATTR[attr.name]))
            elif resmap[attr.name_idx] != 0 and not (
                    FRAMEWORK_RES_MIN <= resmap[attr.name_idx]
                    <= FRAMEWORK_RES_MAX
                    or APP_RES_MIN <= resmap[attr.name_idx] <= APP_RES_MAX):
                violations.append(
                    "android:%s (unknown to R.attr) maps to 0x%08x, "
                    "outside framework and app ranges"
                    % (attr.name, resmap[attr.name_idx]))
    if violations:
        for v in violations:
            findings.append(Finding(
                id="V-CHK-A4", severity=SEVERITY_FAIL,
                expected="every resource-map id is in android.jar R.attr "
                         "or the app range, and map count matches the "
                         "attribute-name count",
                actual=v,
                evidence="map: %s"
                % ", ".join("0x%08x" % r for r in resmap)))
    else:
        findings.append(Finding(
            id="V-CHK-A4", severity=SEVERITY_PASS,
            expected="every resource-map id is in android.jar R.attr "
                     "or the app range, and map count matches the "
                     "attribute-name count",
            actual="map has %d entries for %d distinct android-namespace "
                   "attribute names; all ids check against R.attr"
                   % (len(resmap), len(distinct_names)),
            evidence="map: %s"
            % ", ".join("0x%08x" % r for r in resmap)))
    return findings


# ---------------------------------------------------------------------------
# A5: chunk structure
# ---------------------------------------------------------------------------

def _walk_chunks(data):
    """Re-walk the chunk stream from raw bytes, independently of the
    reader's walk. Returns (chunk_list, problems)."""
    problems = []
    chunks = []
    if len(data) < 8:
        return chunks, ["file too short for an AXML header"]
    ctype, hs, size = struct.unpack_from("<HHI", data, 0)
    if ctype != RES_XML_TYPE:
        return chunks, ["file type 0x%04x != 0x%04x" % (ctype, RES_XML_TYPE)]
    if hs != 8:
        problems.append("file headerSize %d != 8" % hs)
    if size != len(data):
        problems.append("file chunk size %d != file length %d"
                        % (size, len(data)))
    chunks.append((0, ctype, hs, size))
    off = 8
    while off < len(data):
        if off + 8 > len(data):
            problems.append("trailing %d bytes after last chunk"
                            % (len(data) - off))
            break
        ctype, hs, size = struct.unpack_from("<HHI", data, off)
        if size < 8:
            problems.append("chunk @%d type 0x%04x: size %d < 8"
                            % (off, ctype, size))
            break
        if hs < 8 or hs > size:
            problems.append("chunk @%d type 0x%04x: headerSize %d "
                            "outside [8, size %d]" % (off, ctype, hs, size))
        if off + size > len(data):
            problems.append("chunk @%d type 0x%04x: size %d overruns file "
                            "(%d bytes left)" % (off, ctype, size,
                                                len(data) - off))
            break
        chunks.append((off, ctype, hs, size))
        if ctype == RES_STRING_POOL_TYPE:
            if hs != STRING_POOL_HEADER_SIZE:
                problems.append("string pool @%d: headerSize %d != %d"
                                % (off, hs, STRING_POOL_HEADER_SIZE))
        elif ctype == RES_XML_RESOURCE_MAP_TYPE:
            if hs != 8:
                problems.append("resource map @%d: headerSize %d != 8"
                                % (off, hs))
        elif ctype in (RES_XML_START_NAMESPACE_TYPE,
                       RES_XML_END_NAMESPACE_TYPE,
                       RES_XML_END_ELEMENT_TYPE):
            if hs != NODE_SIZE or size != 24:
                problems.append(
                    "chunk @%d type 0x%04x: headerSize %d / size %d "
                    "(expected 16 / 24)" % (off, ctype, hs, size))
        elif ctype == RES_XML_START_ELEMENT_TYPE:
            if size < NODE_SIZE + ATTR_EXT_SIZE:
                problems.append("START_ELEMENT @%d: size %d < 36"
                                % (off, size))
            else:
                (_ns, _name, attr_start, attr_size, attr_count,
                 _id, _cls, _style) = struct.unpack_from(
                    "<iiHHHHHH", data, off + NODE_SIZE)
                if hs != NODE_SIZE:
                    problems.append("START_ELEMENT @%d: headerSize %d != 16"
                                    % (off, hs))
                if attr_start != ATTR_EXT_SIZE:
                    problems.append("START_ELEMENT @%d: attributeStart %d "
                                    "!= 20" % (off, attr_start))
                if attr_size != ATTRIBUTE_SIZE:
                    problems.append("START_ELEMENT @%d: attributeSize %d "
                                    "!= 20" % (off, attr_size))
                if size != NODE_SIZE + ATTR_EXT_SIZE + \
                        attr_count * ATTRIBUTE_SIZE:
                    problems.append(
                        "START_ELEMENT @%d: chunk size %d != 16+20+%d*20 "
                        "(%d)" % (off, size, attr_count,
                                  NODE_SIZE + ATTR_EXT_SIZE
                                  + attr_count * ATTRIBUTE_SIZE))
        elif ctype == RES_XML_CDATA_TYPE:
            if hs != NODE_SIZE:
                problems.append("CDATA @%d: headerSize %d != 16" % (off, hs))
        off += size
    if off != len(data) and not problems:
        problems.append("chunk stream ends at %d, file is %d bytes"
                        % (off, len(data)))
    return chunks, problems


@register("V-CHK-A5", {"A"})
def check_a5(ctx):
    findings = []
    doc, fail = _doc_or_fail(ctx, "V-CHK-A5")
    if fail:
        return fail
    _name, data = _manifest(ctx)
    _chunks, problems = _walk_chunks(data)
    # Res_value well-formedness, straight from the parsed attributes.
    for elem in doc.elements:
        for i, attr in enumerate(elem.attrs):
            if attr.value.size != RES_VALUE_SIZE:
                problems.append(
                    "element %s attribute %d: Res_value size %d != 8"
                    % (elem.path, i, attr.value.size))
            if attr.value.res0 != 0:
                problems.append(
                    "element %s attribute %d: Res_value res0 %d != 0"
                    % (elem.path, i, attr.value.res0))
    # Structural reader problems the re-walk cannot see (nesting errors).
    for p in doc.problems:
        if p.startswith(("unknown chunk", "unclosed", "END_ELEMENT",
                         "trailing")):
            problems.append(p)
    aapt2_elems, aapt2_status, aapt2_detail = _aapt2_xmltree(ctx)
    if problems:
        for problem in problems:
            findings.append(Finding(
                id="V-CHK-A5", severity=SEVERITY_FAIL,
                expected="chunks tile the file; START_ELEM headerSize 16, "
                         "attributeStart 20, attributeSize 20; chunk size "
                         "matches actual length (D-INT-20)",
                actual=problem))
    else:
        findings.append(Finding(
            id="V-CHK-A5", severity=SEVERITY_PASS,
            expected="chunks tile the file; START_ELEM headerSize 16, "
                     "attributeStart 20, attributeSize 20; chunk size "
                     "matches actual length (D-INT-20)",
            actual="%d chunks tile %d bytes; all START_ELEMENT headers "
                   "16/20/20; all Res_value headers size 8, res0 0"
                   % (len(_chunks), len(data)),
            tool="aapt2 dump xmltree: chunk stream readable"
            if aapt2_status == "ok" else ""))
    if aapt2_status == "missing":
        findings.append(_tool_missing_finding("V-CHK-A5", aapt2_detail))
    elif aapt2_status == "failed":
        findings.append(Finding(
            id="V-CHK-A5", severity=SEVERITY_TOOL_DIVERGENCE,
            expected="aapt2 dump xmltree parses the manifest",
            actual=aapt2_detail))
    return findings


# ---------------------------------------------------------------------------
# A6: manifest vs arsc (TEMPORARY form until V-6 lands arsc_reader)
# ---------------------------------------------------------------------------

def _raw_arsc_probe(arsc_bytes, label_text):
    """Existence spot-check on the raw resources.arsc bytes (NOT a parse:
    the full 32-bit resource ids 0x7f010000 / 0x7f020000 do not occur
    literally in arsc -- the id is split across package/type/entry
    fields -- so this checks the table header, the label text bytes and
    the mipmap path bytes instead). Returns a list of defects."""
    defects = []
    if len(arsc_bytes) < 12:
        return ["resources.arsc is %d bytes, too short for a ResTable header"
                % len(arsc_bytes)]
    rtype, _hs, _size = struct.unpack_from("<HHI", arsc_bytes, 0)
    if rtype != 0x0002:
        defects.append("resources.arsc table type 0x%04x != 0x0002" % rtype)
    (pkg_count,) = struct.unpack_from("<I", arsc_bytes, 8)
    if pkg_count < 1:
        defects.append("resources.arsc packageCount %d < 1" % pkg_count)
    if label_text:
        if label_text.encode("utf-8") not in arsc_bytes and \
                label_text.encode("utf-16-le") not in arsc_bytes:
            defects.append("label text %r not found in resources.arsc bytes"
                           % label_text)
    if b"mipmap" not in arsc_bytes:
        defects.append("no mipmap path found in resources.arsc bytes")
    return defects


@register("V-CHK-A6", {"A"})
def check_a6(ctx):
    findings = []
    doc, fail = _doc_or_fail(ctx, "V-CHK-A6")
    if fail:
        return fail
    app = doc.find_element("manifest/application")
    if app is None:
        return [Finding(
            id="V-CHK-A6", severity=SEVERITY_FAIL,
            expected="manifest has an application element",
            actual="no manifest/application element")]
    label_attr = app.attr("label")
    icon_attr = app.attr("icon")
    label_text = None
    label_ref = None
    if label_attr is None:
        findings.append(Finding(
            id="V-CHK-A6", severity=SEVERITY_FAIL,
            expected="application has an android:label",
            actual="no android:label on manifest/application"))
    elif label_attr.value.data_type == TYPE_STRING:
        label_text = doc.string_pool.get(label_attr.value.data)
    elif label_attr.value.data_type == TYPE_REFERENCE:
        label_ref = label_attr.value.data
    else:
        findings.append(Finding(
            id="V-CHK-A6", severity=SEVERITY_FAIL,
            expected="android:label is STRING or REFERENCE",
            actual="android:label is %s" % label_attr.value.type_name))
    icon_ref = None
    if icon_attr is None:
        findings.append(Finding(
            id="V-CHK-A6", severity=SEVERITY_FAIL,
            expected="application has an android:icon",
            actual="no android:icon on manifest/application"))
    elif icon_attr.value.data_type == TYPE_REFERENCE:
        icon_ref = icon_attr.value.data
    else:
        findings.append(Finding(
            id="V-CHK-A6", severity=SEVERITY_FAIL,
            expected="android:icon is REFERENCE",
            actual="android:icon is %s" % icon_attr.value.type_name))

    # Raw-bytes spot check needs the arsc bytes; in APK mode they are in
    # ctx.files, in --axml mode next to the manifest (or absent).
    if ctx.kind == "apk":
        arsc_bytes = ctx.files.get("resources.arsc")
    else:
        arsc_bytes = _sibling_arsc(ctx)
    if arsc_bytes is None:
        findings.append(Finding(
            id="V-CHK-A6", severity=SEVERITY_TOOL_MISSING,
            expected="resources.arsc available so label/icon references "
                     "can be checked",
            actual="no resources.arsc (single-AXML mode, no sibling "
                   "resources.arsc)"))
        return findings
    raw_defects = _raw_arsc_probe(arsc_bytes, label_text)

    resources, status, detail = _aapt2_resources(ctx)
    if status == "missing":
        findings.append(_tool_missing_finding(
            "V-CHK-A6",
            detail + "; raw arsc probe: %s"
            % ("OK" if not raw_defects else "; ".join(raw_defects))))
        return findings
    if status == "failed":
        findings.append(Finding(
            id="V-CHK-A6", severity=SEVERITY_TOOL_DIVERGENCE,
            expected="aapt2 dump resources reads resources.arsc",
            actual=detail,
            evidence="raw arsc probe: %s"
            % ("OK" if not raw_defects else "; ".join(raw_defects))))
        return findings
    if status == "no-arsc":
        findings.append(Finding(
            id="V-CHK-A6", severity=SEVERITY_FAIL,
            expected="resources.arsc present in target",
            actual=detail))
        return findings

    # Primary channel: aapt2 dump resources.
    icon_entry = resources.get(ICON_RES_ID)
    if icon_ref is not None and icon_ref != ICON_RES_ID:
        findings.append(Finding(
            id="V-CHK-A6", severity=SEVERITY_FAIL,
            expected="android:icon references 0x%08x (mipmap/ic_launcher)"
                     % ICON_RES_ID,
            actual="android:icon references 0x%08x" % icon_ref))
    elif icon_entry is None:
        findings.append(Finding(
            id="V-CHK-A6", severity=SEVERITY_FAIL,
            expected="resource 0x%08x (mipmap/ic_launcher) exists in arsc"
                     % ICON_RES_ID,
            actual="aapt2 dump resources has no 0x%08x" % ICON_RES_ID,
            tool=detail))
    elif icon_entry["type"] != "mipmap":
        findings.append(Finding(
            id="V-CHK-A6", severity=SEVERITY_FAIL,
            expected="resource 0x%08x is type mipmap" % ICON_RES_ID,
            actual="resource 0x%08x is type %s"
                   % (ICON_RES_ID, icon_entry["type"]),
            tool=detail))
    else:
        findings.append(Finding(
            id="V-CHK-A6", severity=SEVERITY_PASS,
            expected="resource 0x%08x (mipmap/ic_launcher) exists in arsc"
                     % ICON_RES_ID,
            actual="resource 0x%08x mipmap/ic_launcher, configs: %s"
                   % (ICON_RES_ID, ", ".join(icon_entry["configs"])),
            evidence="raw arsc probe: %s"
                     % ("OK" if not raw_defects else "; ".join(raw_defects)),
            tool=detail))

    name_entry = resources.get(APP_NAME_RES_ID)
    if label_ref is not None:
        if label_ref != APP_NAME_RES_ID:
            findings.append(Finding(
                id="V-CHK-A6", severity=SEVERITY_FAIL,
                expected="android:label references 0x%08x (string/app_name)"
                         % APP_NAME_RES_ID,
                actual="android:label references 0x%08x" % label_ref))
        elif name_entry is None:
            findings.append(Finding(
                id="V-CHK-A6", severity=SEVERITY_FAIL,
                expected="resource 0x%08x (string/app_name) exists in arsc"
                         % APP_NAME_RES_ID,
                actual="aapt2 dump resources has no 0x%08x"
                       % APP_NAME_RES_ID,
                tool=detail))
        else:
            findings.append(Finding(
                id="V-CHK-A6", severity=SEVERITY_PASS,
                expected="resource 0x%08x (string/app_name) exists in arsc"
                         % APP_NAME_RES_ID,
                actual="resource 0x%08x string/app_name = %r"
                       % (APP_NAME_RES_ID, name_entry["value"]),
                tool=detail))
    elif label_text is not None:
        if name_entry is None:
            findings.append(Finding(
                id="V-CHK-A6", severity=SEVERITY_FAIL,
                expected="resource 0x%08x (string/app_name) exists in arsc"
                         % APP_NAME_RES_ID,
                actual="aapt2 dump resources has no 0x%08x"
                       % APP_NAME_RES_ID,
                tool=detail))
        elif name_entry["type"] != "string":
            findings.append(Finding(
                id="V-CHK-A6", severity=SEVERITY_FAIL,
                expected="resource 0x%08x is type string" % APP_NAME_RES_ID,
                actual="resource 0x%08x is type %s"
                       % (APP_NAME_RES_ID, name_entry["type"]),
                tool=detail))
        elif name_entry["value"] != label_text:
            findings.append(Finding(
                id="V-CHK-A6", severity=SEVERITY_FAIL,
                expected="string/app_name value == manifest label %r"
                         % label_text,
                actual="string/app_name value == %r" % name_entry["value"],
                tool=detail))
        else:
            findings.append(Finding(
                id="V-CHK-A6", severity=SEVERITY_PASS,
                expected="string/app_name value == manifest label %r"
                         % label_text,
                actual="resource 0x%08x string/app_name = %r"
                       % (APP_NAME_RES_ID, name_entry["value"]),
                evidence="raw arsc probe: %s"
                         % ("OK" if not raw_defects else
                            "; ".join(raw_defects)),
                tool=detail))
    if raw_defects:
        # aapt2 says the references exist but the raw bytes do not
        # corroborate: a genuine tool disagreement, not a silent pass.
        findings.append(Finding(
            id="V-CHK-A6", severity=SEVERITY_TOOL_DIVERGENCE,
            expected="raw resources.arsc bytes corroborate aapt2",
            actual="; ".join(raw_defects),
            tool=detail))
    return findings

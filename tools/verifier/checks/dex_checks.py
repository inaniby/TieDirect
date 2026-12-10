"""DEX checks V-CHK-D1--D6 for the TieDirect independent verifier.

Design STAGE4-VERIFIER-DESIGN.md §4.3 (D1-D6), §5 (d8对照), §2.1 (three
red lines), §8 (relation to tiecc's dex_verify.cpp: same check criteria,
zero shared code or tables -- see dex_reader.py).

d8对照 scoping (deliberate, see §3.4): d8 is run once per DEX in D1. It
cross-checks what d8 actually validates -- the file's overall integrity
(magic / checksum / structure / decodable code). d8 does *not* check id
table ordering (D2), class_data ordering (D3) or debug_info parameter
consistency (D5), so a d8 PASS alongside a D2/D3/D5 FAIL is not a
divergence. TOOL-DIVERGENCE is reported only when d8 rejects a DEX whose
D1 self-parse subchecks all pass. When d8 rejects a DEX that self-parse
also rejects, the d8 finding is INFO ("d8 agrees") -- the self-parse
FAIL findings already carry the verdict.

d8 call form is pinned by V-0 (V0-PROBE-REPORT.md §2):
``d8 --release --output <existing dir> <dex>`` (D8 8.2.2-dev, input may
be a bare .dex, output is ``classes.dex``, exit 0). The output directory
must already exist.

D6 (.so cross-check): the .so side is read from ``llvm-readelf-18
--dyn-syms`` output (readelf as fallback), because the ELF reader (V-2)
has not landed yet; there is no independent second channel for .so
symbols until then. JNI symbol mangling follows the JNI specification
(``Java_<class with / as _>_<method>``; ``_`` -> ``_1``, ``;`` -> ``_2``,
``[`` -> ``_3``, ``$`` -> ``_00024``; non-ASCII bytes pass through as
UTF-8 -- verified against the V-0 probe .so, which exports e.g.
``Java_com_example_webviewdemo_桥接_nativeJs_1报告``).

D6 reverse direction is scoped to classes declared in the DEX: the .so
is a shared runtime and legitimately exports stubs for listener classes
a given app's DEX does not declare (V-0 probe DEX: 15 native methods,
.so exports 24 ``Java_*`` symbols; the 9 extra belong to classes absent
from the DEX). Those are reported INFO, not FAIL. A stub whose class *is*
in the DEX but whose method is not declared native there is FAIL.
"""
import os
import re
import shutil
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

import checker
import dex_reader
from checker import Finding, register
from dex_reader import DexError, DexFile, utf16_units
from external_tools import ToolMissingError, run_tool

CHECK_D1 = "V-CHK-D1"
CHECK_D2 = "V-CHK-D2"
CHECK_D3 = "V-CHK-D3"
CHECK_D4 = "V-CHK-D4"
CHECK_D5 = "V-CHK-D5"
CHECK_D6 = "V-CHK-D6"

# d8 location: build-tools r34 copy (same path td_verify.py reports), with
# a PATH lookup as fallback. V-0 pinned D8 8.2.2-dev.
_D8_BUNDLED = os.path.expanduser(
    "~/workspace/aster-tiecode-plugin/tools/android-14/d8")


def _d8_path():
    if os.path.isfile(_D8_BUNDLED) and os.access(_D8_BUNDLED, os.X_OK):
        return _D8_BUNDLED
    return shutil.which("d8")


def _dex_datas(ctx):
    """[(dex name, bytes)] for every DEX in the target, in name order."""
    return [(name, ctx.files[name]) for name in ctx.dex_names()]


def _parsed(ctx, name, data):
    """Cached DexFile for a DEX, or None when it cannot even be parsed
    (the caller then reports the DexError as a FAIL finding)."""
    key = "dex_parsed_" + name
    cached = ctx.cache(key)
    if cached is not None:
        return cached
    try:
        dex = DexFile(data, name)
    except DexError as exc:
        ctx.cache(key + "_error", str(exc))
        return None
    ctx.cache(key, dex)
    return dex


def _parse_error(ctx, name):
    return ctx.cache("dex_parsed_" + name + "_error")


def _no_dex(check_id):
    return [Finding(id=check_id, severity="INFO",
                    expected="target contains a DEX to check",
                    actual="no .dex entries in target")]


def _run_d8(ctx, name, dex_path):
    """Run d8 on one DEX (cached per DEX). Returns (rc, stdout, stderr)
    or raises ToolMissingError. Output goes to a fresh temp dir."""
    key = "dex_d8_" + name
    cached = ctx.cache(key)
    if cached is not None:
        return cached
    d8 = _d8_path()
    if d8 is None:
        raise ToolMissingError("d8 not found (bundled path or PATH)")
    outdir = tempfile.mkdtemp(prefix="td_verify_d8_")
    try:
        result = run_tool([d8, "--release", "--output", outdir, dex_path],
                          timeout=180)
    finally:
        try:
            for entry in os.listdir(outdir):
                os.unlink(os.path.join(outdir, entry))
            os.rmdir(outdir)
        except OSError:
            pass
    ctx.cache(key, result)
    return result


# ---------------------------------------------------------------------------
# D1: header -- magic, checksum, SHA-1, file_size, header_size, map_list.
# Ground truth: DEX format spec; d8对照 (design §4.3 D1, §5).
# ---------------------------------------------------------------------------

@register(CHECK_D1, {"D"})
def check_d1_header(ctx):
    findings = []
    dexes = _dex_datas(ctx)
    if not dexes:
        return _no_dex(CHECK_D1)
    for name, data in dexes:
        self_ok = True  # every self-parse subcheck passed

        def sub(expected, actual, ok, evidence=""):
            nonlocal self_ok
            if not ok:
                self_ok = False
            findings.append(Finding(
                id=CHECK_D1, severity="PASS" if ok else "FAIL",
                expected="%s: %s" % (name, expected),
                actual="%s: %s" % (name, actual),
                evidence=evidence))

        # magic (checked on raw bytes so a bad magic is a finding, not a
        # parse crash).
        if len(data) >= 8:
            magic = data[0:8]
            ok = (magic[:4] == dex_reader.DEX_MAGIC_PREFIX
                  and magic[4:7] in dex_reader.DEX_VERSIONS
                  and magic[7:8] == b"\x00")
            sub("magic 'dex\\n<035|036|037|038>\\0'",
                "magic %r" % magic, ok, "offset 0x0")
        else:
            sub("DEX header present (112 bytes)",
                "file only %d bytes" % len(data), False, "offset 0x0")

        dex = _parsed(ctx, name, data)
        if dex is None:
            findings.append(Finding(
                id=CHECK_D1, severity="FAIL",
                expected="%s: header parses" % name,
                actual="%s: unparseable: %s" % (name, _parse_error(ctx, name)),
                evidence="len=%d" % len(data)))
            continue

        sub("checksum == Adler-32 of bytes [12:]",
            "stored %#010x computed %#010x"
            % (dex.checksum, dex.computed_checksum()),
            dex.verify_checksum(), "offset 0x8")
        sub("SHA-1 == SHA-1 of bytes [32:]",
            "stored %s computed %s"
            % (dex.sha1.hex(), dex.computed_sha1().hex()),
            dex.verify_sha1(), "offset 0xc")
        sub("file_size == actual length",
            "header %d actual %d" % (dex.file_size, len(data)),
            dex.file_size == len(data), "offset 0x20")
        sub("header_size == 112",
            "header_size %d" % dex.header_size,
            dex.header_size == dex_reader.HEADER_SIZE, "offset 0x24")
        sub("endian_tag == 0x12345678",
            "endian_tag %#010x" % dex.endian_tag,
            dex.endian_tag == dex_reader.ENDIAN_TAG, "offset 0x28")
        if dex.link_size == 0 and dex.link_off == 0:
            sub("link_size/link_off == 0/0 (no link data)",
                "link_size 0 link_off 0", True, "offset 0x2c")
        else:
            ok = 0 <= dex.link_off < len(data) and \
                dex.link_off + dex.link_size <= len(data)
            sub("link data within file",
                "link_size %d link_off %#x" % (dex.link_size, dex.link_off),
                ok, "offset 0x2c")

        # map_list: present, well-formed, and consistent with the header
        # counts for the six id/class tables, the header and itself.
        try:
            if dex.map_off == 0:
                raise DexError("map_off is 0 (no map_list)")
            map_items = dex.map_list
            problems = []
            seen_types = set()
            for item in map_items:
                if item.type in seen_types:
                    problems.append("duplicate map type %#06x" % item.type)
                seen_types.add(item.type)
                if item.type not in dex_reader.MAP_TYPE_NAMES:
                    problems.append("unknown map type %#06x" % item.type)
                    continue
                if item.offset >= len(data):
                    problems.append(
                        "%s offset %#x outside file"
                        % (dex_reader.MAP_TYPE_NAMES[item.type], item.offset))
                    continue
                fixed = dex_reader.MAP_FIXED_ITEM_SIZES.get(item.type)
                if fixed is not None and \
                        item.offset + fixed * item.size > len(data):
                    problems.append(
                        "%s overruns file (off %#x size %d)"
                        % (dex_reader.MAP_TYPE_NAMES[item.type],
                           item.offset, item.size))
            expected = {
                dex_reader.MAP_TYPE_HEADER_ITEM: (1, 0),
                dex_reader.MAP_TYPE_STRING_ID_ITEM:
                    (dex.string_ids_size, dex.string_ids_off),
                dex_reader.MAP_TYPE_TYPE_ID_ITEM:
                    (dex.type_ids_size, dex.type_ids_off),
                dex_reader.MAP_TYPE_PROTO_ID_ITEM:
                    (dex.proto_ids_size, dex.proto_ids_off),
                dex_reader.MAP_TYPE_FIELD_ID_ITEM:
                    (dex.field_ids_size, dex.field_ids_off),
                dex_reader.MAP_TYPE_METHOD_ID_ITEM:
                    (dex.method_ids_size, dex.method_ids_off),
                dex_reader.MAP_TYPE_CLASS_DEF_ITEM:
                    (dex.class_defs_size, dex.class_defs_off),
                dex_reader.MAP_TYPE_MAP_LIST: (1, dex.map_off),
            }
            by_type = {item.type: item for item in map_items}
            for type_, (size, off) in expected.items():
                item = by_type.get(type_)
                if item is None:
                    problems.append("map_list lacks %s entry"
                                    % dex_reader.MAP_TYPE_NAMES[type_])
                elif item.size != size or item.offset != off:
                    problems.append(
                        "%s map entry (size %d off %#x) != header "
                        "(size %d off %#x)"
                        % (dex_reader.MAP_TYPE_NAMES[type_], item.size,
                           item.offset, size, off))
            sub("map_list at %#x consistent with header (%d entries)"
                % (dex.map_off, len(map_items)),
                ("map_list consistent" if not problems
                 else "; ".join(problems)),
                not problems, "map_off=%#x" % dex.map_off)
        except DexError as exc:
            self_ok = False
            findings.append(Finding(
                id=CHECK_D1, severity="FAIL",
                expected="%s: map_list parses" % name,
                actual="%s: %s" % (name, exc),
                evidence="map_off=%#x" % dex.map_off))

        # d8对照 (V-0 pinned call form). Diverges only when d8 rejects a
        # DEX whose self-parse subchecks all pass.
        dex_path = ctx.paths.get(name)
        if dex_path is None:
            findings.append(Finding(
                id=CHECK_D1, severity="TOOL-MISSING",
                expected="%s: d8 cross-check runs" % name,
                actual="%s: no filesystem path for the DEX" % name))
            continue
        try:
            rc, _out, err = _run_d8(ctx, name, dex_path)
        except ToolMissingError as exc:
            findings.append(Finding(
                id=CHECK_D1, severity="TOOL-MISSING",
                expected="%s: d8 cross-check runs" % name,
                actual="%s: %s" % (name, exc)))
            continue
        if rc == 0:
            findings.append(Finding(
                id=CHECK_D1, severity="PASS",
                expected="%s: d8 --release accepts the DEX" % name,
                actual="%s: d8 exit 0" % name,
                evidence="d8 --release --output <dir> <dex>",
                tool="d8 exit 0"))
        elif self_ok:
            findings.append(Finding(
                id=CHECK_D1, severity="TOOL-DIVERGENCE",
                expected="%s: d8 agrees with self-parse (all PASS)" % name,
                actual="%s: d8 exit %d but self-parse passed" % (name, rc),
                evidence=(err or "").strip().splitlines()[-1]
                if (err or "").strip() else "d8 exit %d, no stderr" % rc,
                tool="d8 exit %d" % rc))
        else:
            findings.append(Finding(
                id=CHECK_D1, severity="INFO",
                expected="%s: d8 agrees the DEX is bad" % name,
                actual="%s: d8 exit %d (self-parse also FAILs)" % (name, rc),
                evidence=(err or "").strip().splitlines()[-1]
                if (err or "").strip() else "d8 exit %d, no stderr" % rc,
                tool="d8 exit %d" % rc))
    return findings


# ---------------------------------------------------------------------------
# D2: id tables sorted and de-duplicated.
# Ground truth: DEX format spec (string_ids by UTF-16 code unit; type_ids
# by descriptor; proto_ids by (return, params); field_ids by
# (class, name, type); method_ids by (class, name, proto)).
# ---------------------------------------------------------------------------

def _first_violation(keys, label):
    """First i where keys[i] <= keys[i-1] (not strictly increasing)."""
    for i in range(1, len(keys)):
        if keys[i] <= keys[i - 1]:
            return i, keys[i - 1], keys[i]
    return None


@register(CHECK_D2, {"D"})
def check_d2_id_tables(ctx):
    findings = []
    dexes = _dex_datas(ctx)
    if not dexes:
        return _no_dex(CHECK_D2)
    for name, data in dexes:
        dex = _parsed(ctx, name, data)
        if dex is None:
            findings.append(Finding(
                id=CHECK_D2, severity="FAIL",
                expected="%s: DEX parses" % name,
                actual="%s: unparseable: %s" % (name, _parse_error(ctx, name))))
            continue
        try:
            strings = dex.strings
            types = dex.types
            protos = dex.protos
            fields = dex.fields
            methods = dex.methods
        except DexError as exc:
            findings.append(Finding(
                id=CHECK_D2, severity="FAIL",
                expected="%s: id tables parse" % name,
                actual="%s: %s" % (name, exc)))
            continue

        def table(table_name, keys, detail):
            bad = _first_violation(keys, table_name)
            if bad is None:
                findings.append(Finding(
                    id=CHECK_D2, severity="PASS",
                    expected="%s: %s sorted, no duplicates (%d entries)"
                    % (name, table_name, len(keys)),
                    actual="%s: %s sorted, no duplicates" % (name, table_name)))
            else:
                i, prev, cur = bad
                findings.append(Finding(
                    id=CHECK_D2, severity="FAIL",
                    expected="%s: %s strictly increasing" % (name, table_name),
                    actual="%s: %s[%d] <= %s[%d]" % (name, table_name, i,
                                                     table_name, i - 1),
                    evidence="%s: %s vs %s" % (detail, prev, cur)))

        table("string_ids", [utf16_units(s) for s in strings],
              "string contents (UTF-16 units)")
        table("type_ids", [utf16_units(t) for t in types],
              "type descriptors (UTF-16 units)")
        table("proto_ids",
              [(p.return_type_idx, tuple(p.parameters)) for p in protos],
              "proto (return_type_idx, parameters)")
        table("field_ids",
              [(f.class_idx, f.name_idx, f.type_idx) for f in fields],
              "field (class_idx, name_idx, type_idx)")
        table("method_ids",
              [(m.class_idx, m.name_idx, m.proto_idx) for m in methods],
              "method (class_idx, name_idx, proto_idx)")
    return findings


# ---------------------------------------------------------------------------
# D3: class_defs order + class_data four-list order.
# Ground truth: DEX format spec (class_defs sorted by class_idx; each of
# static_fields / instance_fields / direct_methods / virtual_methods
# strictly increasing by field/method index within its own list).
# ---------------------------------------------------------------------------

@register(CHECK_D3, {"D"})
def check_d3_class_defs(ctx):
    findings = []
    dexes = _dex_datas(ctx)
    if not dexes:
        return _no_dex(CHECK_D3)
    for name, data in dexes:
        dex = _parsed(ctx, name, data)
        if dex is None:
            findings.append(Finding(
                id=CHECK_D3, severity="FAIL",
                expected="%s: DEX parses" % name,
                actual="%s: unparseable: %s" % (name, _parse_error(ctx, name))))
            continue
        try:
            class_defs = dex.class_defs
        except DexError as exc:
            findings.append(Finding(
                id=CHECK_D3, severity="FAIL",
                expected="%s: class_defs parse" % name,
                actual="%s: %s" % (name, exc)))
            continue
        bad = _first_violation([c.class_idx for c in class_defs], "class")
        if bad is None:
            findings.append(Finding(
                id=CHECK_D3, severity="PASS",
                expected="%s: class_defs sorted by class_idx (%d classes)"
                % (name, len(class_defs)),
                actual="%s: class_defs sorted" % name))
        else:
            i, prev, cur = bad
            findings.append(Finding(
                id=CHECK_D3, severity="FAIL",
                expected="%s: class_defs strictly increasing by class_idx"
                % name,
                actual="%s: class_defs[%d] class_idx %d <= class_defs[%d] %d"
                % (name, i, cur, i - 1, prev),
                evidence="class_idx %d then %d" % (prev, cur)))

        all_ok = True
        for class_def in class_defs:
            try:
                cdata = dex.class_data(class_def)
            except DexError as exc:
                all_ok = False
                findings.append(Finding(
                    id=CHECK_D3, severity="FAIL",
                    expected="%s: class_data parses for class_idx %d"
                    % (name, class_def.class_idx),
                    actual="%s: %s" % (name, exc),
                    evidence="class_data_off=%#x" % class_def.class_data_off))
                continue
            if cdata is None:
                continue
            try:
                cls = dex.type_descriptor(class_def.class_idx)
            except DexError:
                cls = "class_idx %d" % class_def.class_idx
            for list_name, entries in (
                    ("static_fields", cdata.static_fields),
                    ("instance_fields", cdata.instance_fields),
                    ("direct_methods", cdata.direct_methods),
                    ("virtual_methods", cdata.virtual_methods)):
                idxs = [e.field_idx if hasattr(e, "field_idx")
                        else e.method_idx for e in entries]
                bad = _first_violation(idxs, list_name)
                if bad is not None:
                    all_ok = False
                    i, prev, cur = bad
                    findings.append(Finding(
                        id=CHECK_D3, severity="FAIL",
                        expected="%s: %s[%d] strictly increasing in %s"
                        % (name, list_name, i, cls),
                        actual="%s: %s[%d] %d <= %s[%d] %d"
                        % (name, list_name, i, cur, list_name, i - 1, prev),
                        evidence="class %s class_data_off=%#x"
                        % (cls, class_def.class_data_off)))
        if all_ok:
            findings.append(Finding(
                id=CHECK_D3, severity="PASS",
                expected="%s: class_data four lists strictly increasing "
                "in every class" % name,
                actual="%s: all class_data lists ordered" % name))
    return findings


# ---------------------------------------------------------------------------
# D4: code_item structure -- return opcode matches proto return type.
# Ground truth: DEX format spec; D-INT-30 (return opcode vs proto return
# type mismatch once failed the ART verifier).
# ---------------------------------------------------------------------------

@register(CHECK_D4, {"D"})
def check_d4_code_items(ctx):
    findings = []
    dexes = _dex_datas(ctx)
    if not dexes:
        return _no_dex(CHECK_D4)
    for name, data in dexes:
        dex = _parsed(ctx, name, data)
        if dex is None:
            findings.append(Finding(
                id=CHECK_D4, severity="FAIL",
                expected="%s: DEX parses" % name,
                actual="%s: unparseable: %s" % (name, _parse_error(ctx, name))))
            continue
        try:
            class_defs = dex.class_defs
            protos = dex.protos
            types = dex.types
        except DexError as exc:
            findings.append(Finding(
                id=CHECK_D4, severity="FAIL",
                expected="%s: class_defs/proto_ids parse" % name,
                actual="%s: %s" % (name, exc)))
            continue
        n_code = 0
        n_bad = 0
        for class_def in class_defs:
            try:
                cdata = dex.class_data(class_def)
            except DexError as exc:
                n_bad += 1
                findings.append(Finding(
                    id=CHECK_D4, severity="FAIL",
                    expected="%s: class_data parses for class_idx %d"
                    % (name, class_def.class_idx),
                    actual="%s: %s" % (name, exc)))
                continue
            if cdata is None:
                continue
            for method in cdata.all_methods():
                if method.code_off == 0:
                    continue  # abstract / native: no code_item by design
                n_code += 1
                try:
                    cls, mname, proto_idx = dex.method_name(
                        method.method_idx)
                    ret_desc = types[protos[proto_idx].return_type_idx]
                    code = dex.code_item(method.code_off)
                    returns = dex.return_opcodes(code)
                except (DexError, IndexError) as exc:
                    n_bad += 1
                    findings.append(Finding(
                        id=CHECK_D4, severity="FAIL",
                        expected="%s: code_item walks for method_idx %d"
                        % (name, method.method_idx),
                        actual="%s: %s" % (name, exc),
                        evidence="code_off=%#x" % method.code_off))
                    continue
                want = dex_reader.expected_return_opcode(ret_desc)
                if want is None:
                    n_bad += 1
                    findings.append(Finding(
                        id=CHECK_D4, severity="FAIL",
                        expected="%s: proto return type parses for %s.%s"
                        % (name, cls, mname),
                        actual="%s: return descriptor %r" % (name, ret_desc),
                        evidence="code_off=%#x" % method.code_off))
                    continue
                if not returns:
                    n_bad += 1
                    findings.append(Finding(
                        id=CHECK_D4, severity="FAIL",
                        expected="%s: %s.%s ends in a return opcode "
                        "(proto returns %s)" % (name, cls, mname, ret_desc),
                        actual="%s: no return opcode in %d insns"
                        % (name, code.insns_size),
                        evidence="code_off=%#x want=%s"
                        % (method.code_off,
                           dex_reader.opcode_name(want))))
                    continue
                wrong = [(pc, op) for pc, op in returns if op != want]
                if wrong:
                    n_bad += 1
                    pc, op = wrong[0]
                    findings.append(Finding(
                        id=CHECK_D4, severity="FAIL",
                        expected="%s: %s.%s returns with %s (proto returns "
                        "%s)" % (name, cls, mname,
                                 dex_reader.opcode_name(want), ret_desc),
                        actual="%s: %s at insn %#x (code_off %#x)"
                        % (name, dex_reader.opcode_name(op), pc,
                           method.code_off),
                        evidence="%d return(s), %d wrong; want %s"
                        % (len(returns), len(wrong),
                           dex_reader.opcode_name(want))))
        if n_bad == 0:
            findings.append(Finding(
                id=CHECK_D4, severity="PASS",
                expected="%s: every code_item's return opcode matches its "
                "proto return type (%d code_items)" % (name, n_code),
                actual="%s: %d code_items, all return opcodes match"
                % (name, n_code)))
    return findings


# ---------------------------------------------------------------------------
# D5: debug_info fully decodes (LEB128 / MUTF-8 state machine runs to
# DBG_END_SEQUENCE, no truncation). Decode depth per design §11: structure
# walked through (full decoding is a later decision, not blocking).
# Ground truth: DEX format spec.
# ---------------------------------------------------------------------------

@register(CHECK_D5, {"D"})
def check_d5_debug_info(ctx):
    findings = []
    dexes = _dex_datas(ctx)
    if not dexes:
        return _no_dex(CHECK_D5)
    for name, data in dexes:
        dex = _parsed(ctx, name, data)
        if dex is None:
            findings.append(Finding(
                id=CHECK_D5, severity="FAIL",
                expected="%s: DEX parses" % name,
                actual="%s: unparseable: %s" % (name, _parse_error(ctx, name))))
            continue
        try:
            class_defs = dex.class_defs
            protos = dex.protos
        except DexError as exc:
            findings.append(Finding(
                id=CHECK_D5, severity="FAIL",
                expected="%s: class_defs/proto_ids parse" % name,
                actual="%s: %s" % (name, exc)))
            continue
        n_dbg = 0
        n_bad = 0
        param_mismatch = []
        for class_def in class_defs:
            try:
                cdata = dex.class_data(class_def)
            except DexError as exc:
                n_bad += 1
                findings.append(Finding(
                    id=CHECK_D5, severity="FAIL",
                    expected="%s: class_data parses for class_idx %d"
                    % (name, class_def.class_idx),
                    actual="%s: %s" % (name, exc)))
                continue
            if cdata is None:
                continue
            for method in cdata.all_methods():
                if method.code_off == 0:
                    continue
                try:
                    code = dex.code_item(method.code_off)
                except DexError as exc:
                    n_bad += 1
                    findings.append(Finding(
                        id=CHECK_D5, severity="FAIL",
                        expected="%s: code_item parses for method_idx %d"
                        % (name, method.method_idx),
                        actual="%s: %s" % (name, exc),
                        evidence="code_off=%#x" % method.code_off))
                    continue
                if code.debug_info_off == 0:
                    continue
                n_dbg += 1
                try:
                    info = dex.debug_info(code.debug_info_off)
                except DexError as exc:
                    n_bad += 1
                    try:
                        cls, mname, _p = dex.method_name(method.method_idx)
                        who = "%s.%s" % (cls, mname)
                    except (DexError, IndexError):
                        who = "method_idx %d" % method.method_idx
                    findings.append(Finding(
                        id=CHECK_D5, severity="FAIL",
                        expected="%s: debug_info for %s decodes to "
                        "END_SEQUENCE" % (name, who),
                        actual="%s: %s" % (name, exc),
                        evidence="debug_info_off=%#x code_off=%#x"
                        % (code.debug_info_off, method.code_off)))
                    continue
                # parameters_size vs the proto's parameter count is *not*
                # a decode failure (the state machine walks fine either
                # way), so it is INFO, not FAIL: tiecc emits
                # parameters_size 0 for methods with parameters (V-0 probe
                # DEX: 27 of 36 debug_info items), ART and d8 both accept
                # the file, and dexdump only complains in its parameter
                # iterator. Recorded here so the quirk stays visible.
                try:
                    _cls, _mname, proto_idx = dex.method_name(
                        method.method_idx)
                    n_params = len(protos[proto_idx].parameters)
                except (DexError, IndexError):
                    n_params = None
                if n_params is not None and \
                        info.parameters_size != n_params:
                    param_mismatch.append(
                        "%s (debug %d vs proto %d)"
                        % (method.method_idx, info.parameters_size, n_params))
        if n_bad == 0:
            findings.append(Finding(
                id=CHECK_D5, severity="PASS",
                expected="%s: every debug_info decodes to END_SEQUENCE "
                "(%d items)" % (name, n_dbg),
                actual="%s: %d debug_info items decoded, none truncated"
                % (name, n_dbg)))
        if param_mismatch:
            findings.append(Finding(
                id=CHECK_D5, severity="INFO",
                expected="%s: debug_info parameters_size matches proto "
                "parameter count" % name,
                actual="%s: %d of %d debug_info items have "
                "parameters_size != proto parameter count (tiecc emits 0; "
                "ART/d8 accept, dexdump parameter iterator complains)"
                % (name, len(param_mismatch), n_dbg),
                evidence="method_idx: " + ", ".join(param_mismatch[:8])
                + (" ..." if len(param_mismatch) > 8 else "")))
    return findings


# ---------------------------------------------------------------------------
# D6: DEX native methods <-> .so forwarding stubs.
# Ground truth: overall design §5.5; JNI specification for symbol names.
# .so symbols come from llvm-readelf-18 --dyn-syms (readelf fallback);
# elf_reader (V-2) has not landed, so there is no independent second
# channel for the .so side yet.
# ---------------------------------------------------------------------------

_DYN_SYM_RE = re.compile(
    r"^\s*\d+:\s+[0-9a-fA-F]+\s+\d+\s+(\S+)\s+(\S+)\s+(\S+)\s+(\S+)\s+(.*\S)\s*$")


def _so_java_symbols(ctx):
    """Defined FUNC symbols starting with 'Java_' from every .so in the
    target, via llvm-readelf-18 --dyn-syms (readelf fallback).
    Returns (symbols, tool_note) or raises ToolMissingError."""
    symbols = set()
    notes = []
    for so_name in ctx.so_names():
        so_path = ctx.paths.get(so_name)
        if so_path is None:
            continue
        got = False
        for tool in ("llvm-readelf-18", "readelf"):
            try:
                rc, out, err = run_tool(
                    [tool, "--dyn-syms", so_path], timeout=120)
            except ToolMissingError:
                continue
            if rc != 0:
                notes.append("%s --dyn-syms %s exit %d: %s"
                             % (tool, so_name, rc, (err or "").strip()))
                continue
            for line in (out or "").splitlines():
                match = _DYN_SYM_RE.match(line)
                if not match:
                    continue
                sym_type, _bind, _vis, ndx, sym_name = match.groups()
                if sym_type != "FUNC" or ndx == "UND":
                    continue
                if sym_name.startswith("Java_"):
                    symbols.add(sym_name)
            notes.append("%s --dyn-syms %s" % (tool, so_name))
            got = True
            break
        if not got:
            raise ToolMissingError(
                "could not read .dynsym of %s (%s)"
                % (so_name, "; ".join(notes) if notes
                   else "llvm-readelf-18 and readelf both missing"))
    if not notes:
        raise ToolMissingError("no .so path available to read symbols from")
    return symbols, "; ".join(notes)


def _jni_mangle(text):
    """JNI name mangling (JNI spec): _ -> _1, ; -> _2, [ -> _3,
    $ -> _00024; all other characters pass through (non-ASCII as UTF-8)."""
    out = []
    for ch in text:
        if ch == "_":
            out.append("_1")
        elif ch == ";":
            out.append("_2")
        elif ch == "[":
            out.append("_3")
        elif ch == "$":
            out.append("_00024")
        else:
            out.append(ch)
    return "".join(out)


def _jni_class_part(class_desc):
    """Mangled class part of a JNI symbol: each '/'-separated segment is
    mangled on its own (a literal '_' becomes '_1'), then the segments
    are joined with a plain '_' (the '/' itself becomes '_', unescaped)."""
    inner = class_desc[1:-1] if class_desc.startswith("L") \
        and class_desc.endswith(";") else class_desc
    return "_".join(_jni_mangle(part) for part in inner.split("/"))


def _jni_symbol(class_desc, method_name):
    """Expected .so symbol for a DEX native method (without the
    ``__<signature>`` overload suffix)."""
    return "Java_" + _jni_class_part(class_desc) + "_" + \
        _jni_mangle(method_name)


@register(CHECK_D6, {"D"})
def check_d6_so_stubs(ctx):
    findings = []
    dexes = _dex_datas(ctx)
    if not dexes:
        return _no_dex(CHECK_D6)
    for name, data in dexes:
        dex = _parsed(ctx, name, data)
        if dex is None:
            findings.append(Finding(
                id=CHECK_D6, severity="FAIL",
                expected="%s: DEX parses" % name,
                actual="%s: unparseable: %s" % (name, _parse_error(ctx, name))))
            continue
        try:
            natives = dex.native_methods()
            class_descs = set(dex.types)
        except DexError as exc:
            findings.append(Finding(
                id=CHECK_D6, severity="FAIL",
                expected="%s: native methods enumerate" % name,
                actual="%s: %s" % (name, exc)))
            continue
        if not ctx.so_names():
            if not natives:
                findings.append(Finding(
                    id=CHECK_D6, severity="PASS",
                    expected="%s: no native methods, no .so needed" % name,
                    actual="%s: 0 native methods, no .so in target" % name))
            else:
                findings.append(Finding(
                    id=CHECK_D6, severity="TOOL-MISSING",
                    expected="%s: %d native methods checked against a .so"
                    % (name, len(natives)),
                    actual="%s: no .so in target (single-DEX mode)" % name,
                    evidence="native methods: "
                    + ", ".join("%s.%s" % (c, m) for c, m, _ in natives[:5])
                    + (" ..." if len(natives) > 5 else "")))
            continue
        try:
            symbols, tool_note = _so_java_symbols(ctx)
        except ToolMissingError as exc:
            findings.append(Finding(
                id=CHECK_D6, severity="TOOL-MISSING",
                expected="%s: .so symbols read via llvm-readelf-18" % name,
                actual="%s: %s" % (name, exc)))
            continue
        # Forward: every DEX native method needs a .so stub (exact symbol,
        # or the overloaded form with a "__<signature>" suffix).
        n_bad = 0
        for cls, mname, _idx in natives:
            want = _jni_symbol(cls, mname)
            if want in symbols or any(
                    s.startswith(want + "__") for s in symbols):
                continue
            n_bad += 1
            findings.append(Finding(
                id=CHECK_D6, severity="FAIL",
                expected="%s: native %s.%s has a .so forwarding stub"
                % (name, cls, mname),
                actual="%s: no symbol %s in any .so" % (name, want),
                evidence="so symbols: %d Java_*; %s"
                % (len(symbols), tool_note),
                tool=tool_note))
        # Reverse, scoped to classes declared in this DEX (see module
        # docstring): a stub for a DEX class whose method is not a DEX
        # native method is a mismatch; stubs for classes absent from the
        # DEX are runtime/shared-runtime exports, reported INFO.
        # Prefixes cover *all* DEX classes, not only the ones with native
        # methods: a stub for a DEX class with no natives at all is still
        # a mismatch.
        def _class_prefix(desc):
            return "Java_" + _jni_class_part(desc) + "_"

        class_prefixes = [_class_prefix(d) for d in class_descs
                          if d.startswith("L") and d.endswith(";")]
        declared = {}  # mangled class prefix -> set of mangled native names
        for cls, mname, _idx in natives:
            declared.setdefault(_class_prefix(cls),
                                set()).add(_jni_mangle(mname))
        absent_class = []
        for sym in sorted(symbols):
            best = None
            for prefix in class_prefixes:
                if sym.startswith(prefix) and (
                        best is None or len(prefix) > len(best)):
                    best = prefix
            if best is None:
                # Class not declared in this DEX at all (nor any native
                # method of it): shared-runtime stub, not a mismatch.
                absent_class.append(sym)
                continue
            rest = sym[len(best):]
            method_part = rest.split("__", 1)[0]
            if method_part not in declared.get(best, set()):
                n_bad += 1
                findings.append(Finding(
                    id=CHECK_D6, severity="FAIL",
                    expected="%s: .so stub %s has a matching DEX native "
                    "method" % (name, sym),
                    actual="%s: class declares no such native method"
                    % name,
                    evidence="stub %s; %s" % (sym, tool_note),
                    tool=tool_note))
        if n_bad == 0:
            findings.append(Finding(
                id=CHECK_D6, severity="PASS",
                expected="%s: %d DEX native methods each have a .so stub; "
                "no .so stub for a declared class lacks a DEX method"
                % (name, len(natives)),
                actual="%s: %d native methods, %d .so Java_* symbols, "
                "all matched" % (name, len(natives), len(symbols)),
                tool=tool_note))
        if absent_class:
            findings.append(Finding(
                id=CHECK_D6, severity="INFO",
                expected="%s: .so stubs all belong to DEX-declared classes"
                % name,
                actual="%s: %d .so Java_* stubs belong to classes absent "
                "from this DEX (shared-runtime exports, not checked "
                "against DEX methods)" % (name, len(absent_class)),
                evidence=", ".join(absent_class[:10])
                + (" ..." if len(absent_class) > 10 else ""),
                tool=tool_note))
    return findings

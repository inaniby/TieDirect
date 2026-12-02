#!/usr/bin/env python3
"""P0-4: DEX 最小 section 集核查脚本（独立实现，不 import emit_min_dex）。

读 stage0-probes/min-dex/classes.dex，逐项核对设计文档 §5.1 的推断必要集
与 §5.3 的结构约束在该文件里的实际存在/缺省状态，并打印对照表。

用法：
    python3 check_section_set.py [classes.dex 路径，默认 ../min-dex/classes.dex]
退出码 0 = 全部核查通过；非 0 = 有一项与预期不符（并打印哪一项）。
"""
import hashlib
import struct
import sys
import zlib
from pathlib import Path

DEX = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).parent.parent / "min-dex" / "classes.dex"

# DEX map_list 类型码（DEX format 规范）
MAP_TYPES = {
    0x0000: "HEADER_ITEM", 0x0001: "STRING_ID_ITEM", 0x0002: "TYPE_ID_ITEM",
    0x0003: "PROTO_ID_ITEM", 0x0004: "FIELD_ID_ITEM", 0x0005: "METHOD_ID_ITEM",
    0x0006: "CLASS_DEF_ITEM", 0x0007: "CALL_SITE_ID_ITEM",
    0x0008: "METHOD_HANDLE_ITEM", 0x1000: "MAP_LIST", 0x1001: "TYPE_LIST",
    0x1002: "ANNOTATION_SET_REF_LIST", 0x1003: "ANNOTATION_SET_ITEM",
    0x2000: "CLASS_DATA_ITEM", 0x2001: "CODE_ITEM", 0x2002: "STRING_DATA_ITEM",
    0x2003: "DEBUG_INFO_ITEM", 0x2004: "ANNOTATION_ITEM",
    0x2005: "ENCODED_ARRAY_ITEM", 0x2006: "ANNOTATIONS_DIRECTORY_ITEM",
}

FIXED_ITEM_SIZE = {  # 定长节每项字节数（变长节不在此列）
    "STRING_ID_ITEM": 4, "TYPE_ID_ITEM": 4, "PROTO_ID_ITEM": 12,
    "FIELD_ID_ITEM": 8, "METHOD_ID_ITEM": 8, "CLASS_DEF_ITEM": 32,
    "CALL_SITE_ID_ITEM": 4, "METHOD_HANDLE_ITEM": 8,
}


def uleb(data, off):
    """返回 (值, 消耗字节数)。"""
    v, shift = 0, 0
    while True:
        b = data[off]
        off += 1
        v |= (b & 0x7F) << shift
        if b < 0x80:
            return v, off
        shift += 7


def main():
    data = DEX.read_bytes()
    checks = []

    def check(name, ok, detail=""):
        checks.append((name, ok, detail))
        print(f"[{'PASS' if ok else 'FAIL'}] {name}" + (f" — {detail}" if detail else ""))

    # ---- header（逐字段读，避免一次 unpack 的偏移错位） ----
    magic = data[0:8]
    check("magic == dex\\n038\\0", magic == b"dex\n038\x00", repr(magic))

    def u32(o):
        return struct.unpack_from("<I", data, o)[0]

    fsize = u32(32); hsize = u32(36); etag = u32(40)
    lsize = u32(44); loff = u32(48); moff = u32(52)
    sids_n, sids_o = u32(56), u32(60)
    tids_n, tids_o = u32(64), u32(68)
    pids_n, pids_o = u32(72), u32(76)
    fids_n, fids_o = u32(80), u32(84)
    mids_n, mids_o = u32(88), u32(92)
    cdefs_n, cdefs_o = u32(96), u32(100)
    dsize, doff = u32(104), u32(108)

    check("file_size == 实际文件长", fsize == len(data), f"{fsize} == {len(data)}")
    check("header_size == 112", hsize == 112, str(hsize))
    check("endian_tag == 0x12345678", etag == 0x12345678, hex(etag))
    check("checksum (Adler-32) 与内容一致",
          u32(8) == zlib.adler32(data[12:]) & 0xFFFFFFFF,
          f"header 0x{u32(8):08x}")
    check("signature (SHA-1) 与内容一致",
          data[12:32] == hashlib.sha1(data[32:]).digest(),
          data[12:32].hex())
    check("map_off 非零", moff != 0, f"map_off={moff}")
    check("link_size/link_off 为 0（无 link_data）", lsize == 0 and loff == 0,
          f"link_size={lsize} link_off={loff}")
    check("data_off + data_size == file_size", doff + dsize == fsize,
          f"{doff}+{dsize}={doff + dsize}")

    # ---- map_list ----
    map_size = u32(moff)
    entries = []
    for i in range(map_size):
        t, _unused, size, off = struct.unpack_from("<HHII", data, moff + 4 + i * 12)
        entries.append((MAP_TYPES.get(t, f"0x{t:04x}"), size, off))
    check("map_list 条目数 == 10", map_size == 10, str(map_size))
    present = {name: (size, off) for name, size, off in entries}
    for name in ("HEADER_ITEM", "STRING_ID_ITEM", "TYPE_ID_ITEM", "PROTO_ID_ITEM",
                 "METHOD_ID_ITEM", "CLASS_DEF_ITEM", "STRING_DATA_ITEM",
                 "CLASS_DATA_ITEM", "CODE_ITEM", "MAP_LIST"):
        check(f"map_list 含 {name}", name in present,
              f"size={present[name][0]} off={present[name][1]}" if name in present else "")
    for name in ("FIELD_ID_ITEM", "CALL_SITE_ID_ITEM", "METHOD_HANDLE_ITEM",
                 "TYPE_LIST", "ANNOTATION_ITEM", "ANNOTATIONS_DIRECTORY_ITEM",
                 "ENCODED_ARRAY_ITEM", "DEBUG_INFO_ITEM",
                 "ANNOTATION_SET_ITEM", "ANNOTATION_SET_REF_LIST"):
        check(f"map_list 不含 {name}（空节不列入）", name not in present)
    # map_list 按偏移升序且不重叠（变长节跨度取下一节起点）
    offs = sorted(off for _, _, off in entries)
    check("map_list 按偏移升序", [off for _, _, off in entries] == offs)
    spans = sorted((off, off + (FIXED_ITEM_SIZE[name] * size if name in FIXED_ITEM_SIZE
                                else (next((o for _, _, o in entries if o > off), len(data)) - off)))
                   for name, size, off in entries)
    overlap = any(spans[i][1] > spans[i + 1][0] for i in range(len(spans) - 1))
    check("map_list 各节不重叠且覆盖 [0, file_size)",
          not overlap and spans[0][0] == 0 and spans[-1][1] == len(data),
          f"首节 off={spans[0][0]} 末节 end={spans[-1][1]} file_size={len(data)}")

    # ---- §5.1 推断必要集逐项 ----
    check("header 存在", True, "off=0 size=112")
    check("string_ids 存在", sids_n == 6 and sids_o == 112, f"size={sids_n} off={sids_o}")
    check("type_ids 存在", tids_n == 3 and tids_o == 136, f"size={tids_n} off={tids_o}")
    check("proto_ids 存在", pids_n == 1 and pids_o == 148, f"size={pids_n} off={pids_o}")
    check("field_ids 为 0 缺省（无字段）", fids_n == 0 and fids_o == 0,
          f"size={fids_n} off={fids_o}")
    check("method_ids 存在", mids_n == 1 and mids_o == 160, f"size={mids_n} off={mids_o}")
    check("class_defs 存在", cdefs_n == 1 and cdefs_o == 168, f"size={cdefs_n} off={cdefs_o}")
    check("string_data_item 存在（data 区）", "STRING_DATA_ITEM" in present,
          f"size={present['STRING_DATA_ITEM'][0]} off={present['STRING_DATA_ITEM'][1]}")
    check("class_data_item 存在", "CLASS_DATA_ITEM" in present,
          f"size={present['CLASS_DATA_ITEM'][0]} off={present['CLASS_DATA_ITEM'][1]}")
    check("code_item 存在", "CODE_ITEM" in present,
          f"size={present['CODE_ITEM'][0]} off={present['CODE_ITEM'][1]}")
    check("type_list 为 0 缺省（无参数、无接口）", "TYPE_LIST" not in present,
          "proto parameters_off=0、class_def interfaces_off=0")
    check("map_list 存在", "MAP_LIST" in present,
          f"size={present['MAP_LIST'][0]} off={present['MAP_LIST'][1]}")

    # ---- class_def 细节：annotations / static_values / source_file ----
    (cidx, aflags, super_idx, ifaces_off, src_idx, ann_off, cdata_off,
     svals_off) = struct.unpack_from("<IIIIIIII", data, cdefs_o)
    check("class_def.annotations_off == 0", ann_off == 0, f"annotations_off={ann_off}")
    check("class_def.static_values_off == 0", svals_off == 0, f"static_values_off={svals_off}")
    check("class_def.source_file_idx == NO_INDEX", src_idx == 0xFFFFFFFF,
          f"source_file_idx=0x{src_idx:08x}")
    check("class_def.interfaces_off == 0", ifaces_off == 0, f"interfaces_off={ifaces_off}")
    check("class_def.class_data_off == 290", cdata_off == 290, f"class_data_off={cdata_off}")

    # ---- class_data：字段数为 0，direct 方法 1 个 ----
    sf, inf, dm, vm = (None,) * 4
    p = cdata_off
    sf, p2 = uleb(data, p)
    inf, p2 = uleb(data, p2)
    dm, p2 = uleb(data, p2)
    vm, p2 = uleb(data, p2)
    check("class_data: static_fields=0 instance_fields=0",
          sf == 0 and inf == 0, f"static={sf} instance={inf}")
    check("class_data: direct_methods=1 virtual_methods=0",
          dm == 1 and vm == 0, f"direct={dm} virtual={vm}")
    midx_diff, p2 = uleb(data, p2)
    mflags, p2 = uleb(data, p2)
    code_off, p2 = uleb(data, p2)
    check("class_data: direct 方法 code_off == 300", code_off == 300,
          f"method_idx_diff={midx_diff} access=0x{mflags:x} code_off={code_off}")

    # ---- code_item：debug_info_off == 0，insns 3 码元 ----
    regs, ins, outs, tries, dbg_off, insns_size = struct.unpack_from("<HHHHII", data, code_off)
    check("code_item 4 字节对齐", code_off % 4 == 0, f"code_off={code_off}")
    check("code_item.debug_info_off == 0（无 debug_info_item）", dbg_off == 0,
          f"debug_info_off={dbg_off}")
    check("code_item: registers=1 ins=0 outs=0 tries=0 insns=3",
          (regs, ins, outs, tries, insns_size) == (1, 0, 0, 0, 3),
          f"regs={regs} ins={ins} outs={outs} tries={tries} insns_size={insns_size}")
    insns = struct.unpack_from("<HHH", data, code_off + 16)
    # D-INT-30: the third unit was 0x000e (opcode 0x0e = return-void);
    # a String-returning method must end with 0x0011 (opcode 0x11 =
    # return-object).  The old value passed this check because the
    # expected tuple shared the emitter's wrong opcode table.
    check("code_item 指令 == const-string + return-object",
          insns == (0x001A, 0x0004, 0x0011),
          " ".join(f"0x{x:04x}" for x in insns))

    failed = [n for n, ok, _ in checks if not ok]
    print(f"\n{len(checks) - len(failed)}/{len(checks)} 通过" +
          ("" if not failed else f"；失败：{', '.join(failed)}"))
    return 0 if not failed else 1


if __name__ == "__main__":
    sys.exit(main())

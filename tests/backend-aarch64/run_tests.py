#!/usr/bin/env python3
"""Backend-aarch64 external tests.

Builds the in-process test program (test_backend.cpp), runs it (it writes
greeting.o), then cross-checks the object with the host aarch64 toolchain:
  * readelf -h/-S/-s/-r structure checks,
  * link greeting.o + td_runtime.c into a .so,
  * run a qemu-aarch64 harness that calls ANativeActivity_onCreate and
    checks stdout for the greeting,
  * diff golden files (tests/backend-aarch64/expected/).

Usage:
  python3 tests/backend-aarch64/run_tests.py [--update-goldens]

Exit code 0 when every check passes. Build warnings are errors
(-Wall -Wextra -Werror on the host build; -Wall -Wextra -Werror on the
cross build of td_runtime.c).
"""
import argparse
import difflib
import os
import re
import subprocess
import sys

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
TEST_DIR = os.path.join(REPO, "tests", "backend-aarch64")
EXPECTED_DIR = os.path.join(TEST_DIR, "expected")
BUILD_DIR = os.path.join(TEST_DIR, ".build")

# Undefined dynamic symbols a linked .so may still carry (libc only,
# plus the weak CRT bookkeeping symbols gcc injects into shared objects).
# Stage 2 (D-INT-26): the runtime's input pump calls libandroid
# (ALooper_*/AInputQueue_*/ANativeActivity_finish). On the host these
# are weak undefined symbols (td_runtime.c declares them weak and the
# pump no-ops when they are absent); an NDK link resolves them
# against -landroid. They are allowed here exactly by name.
ALLOWED_UNDEFINED = {
    "malloc", "free", "strlen", "strcmp", "memcpy", "memset", "memcmp",
    "abort",
    "fputs", "fputc", "fflush", "fprintf", "fwrite", "stderr", "stdout",
    "__stack_chk_fail", "__stack_chk_guard", "__fprintf_chk",
    "__vsnprintf_chk",
    # 第 4 阶段 C10：td_tts_speak_task 用 snprintf 组话语编号
    # "td-tts-<序号>"，fortify 版即 __snprintf_chk（与已列的
    # __vsnprintf_chk 同类，皆为 libc 的 fortify 包装；NDK 链接时
    # bionic 同样提供）。
    "__snprintf_chk",
    # 第 2 件：测试日志镜像写文件用 fopen/fclose（打开/关闭
    # test-log.txt）与 clock_gettime/localtime_r（每行时间戳
    # HH:MM:SS.mmm，本地 wall clock）；四者皆为纯 libc 调用，
    # bionic（minSdk 26）与 glibc 均提供，与已列的 stdio 同类。
    "fopen", "fclose", "clock_gettime", "localtime_r",
    "_ITM_deregisterTMCloneTable", "_ITM_registerTMCloneTable",
    "__gmon_start__", "__cxa_finalize",
    "ALooper_forThread", "ALooper_prepare",
    "AInputQueue_attachLooper", "AInputQueue_detachLooper",
    "AInputQueue_getEvent", "AInputQueue_preDispatchEvent",
    "AInputQueue_finishEvent", "AInputEvent_getType",
    "AKeyEvent_getAction", "AKeyEvent_getKeyCode",
    "ANativeActivity_finish",
    # Stage 3 W6: the input pump dispatches touch by action/coords
    # (AMotionEvent_getAction/getX/getY, weak in td_runtime.c, null-
    # checked before use like the AKeyEvent calls above); the JS
    # method table (__td_js_methods/__td_js_method_count) is a weak
    # extern in td_runtime.h -- a program without JS methods emits no
    # table, so the reference stays weak-undefined and the runtime
    # walk is skipped (count == NULL -> 0 entries).
    "AMotionEvent_getAction", "AMotionEvent_getX", "AMotionEvent_getY",
    "__td_js_methods", "__td_js_method_count",
    # D-INT-69: the native-window lifecycle draws the first frame
    # (ANativeWindow_getWidth/getHeight/lock/unlockAndPost, weak in
    # td_runtime.c, null-checked before use like the input-pump
    # calls above); the NDK link resolves them against -landroid.
    # D-INT-77: ANativeWindow_getFormat joins them (weak in
    # td_runtime.c, null-checked; the window-geometry diagnostic
    # logs the buffer format on creation).
    # D-INT-78: ANativeWindow_setBuffersGeometry joins them (weak
    # in td_runtime.c, null-checked; the window format is set to
    # RGBA_8888 on creation).
    "ANativeWindow_getWidth", "ANativeWindow_getHeight",
    "ANativeWindow_getFormat",
    "ANativeWindow_setBuffersGeometry",
    "ANativeWindow_lock", "ANativeWindow_unlockAndPost",
    # S4-DBG：缎带 surface 转 ANativeWindow 用 fromSurface/release
    # （__attribute__((weak))，host 构建无 libandroid 时为 NULL、
    # badge 通路 fail-open；真机上 NDK 链接由 -landroid 解析，
    # 与上列 ANativeWindow_* 同款）。
    "ANativeWindow_fromSurface", "ANativeWindow_release",
    # 第 4 阶段 C6：调度器（pthread 在 glibc >= 2.34 与 bionic 里均在
    # libc 内，无须 -lpthread；eventfd/sysconf/read/write/errno 亦属
    # libc；ALooper_addFd/removeFd 是弱 libandroid 符号，NDK 链接时
    # 由 -landroid 解析，与上列 ALooper_* 同款）。
    "calloc", "eventfd", "sysconf", "read", "write",
    "__errno_location", "__getauxval",
    "pthread_cond_broadcast", "pthread_cond_destroy",
    "pthread_cond_init", "pthread_cond_signal", "pthread_cond_wait",
    # 桥第二批 B2-E6：超时计时器（条件变量 + CLOCK_MONOTONIC；
    # pthread_condattr_setclock 设单调钟、pthread_cond_timedwait
    # 等最早 deadline；与上列同款——pthread 在 glibc >= 2.34 与
    # bionic 里均在 libc 内，无须 -lpthread）。
    "pthread_cond_timedwait", "pthread_condattr_destroy",
    "pthread_condattr_init", "pthread_condattr_setclock",
    "pthread_create", "pthread_detach", "pthread_join",
    "pthread_mutex_destroy", "pthread_mutex_init", "pthread_mutex_lock",
    "pthread_mutex_unlock", "pthread_self",
    "ALooper_addFd", "ALooper_removeFd",
}

PASS = 0
FAIL = 0


def check(cond, label):
    global PASS, FAIL
    if cond:
        PASS += 1
        print(f"  PASS {label}")
    else:
        FAIL += 1
        print(f"  FAIL {label}")
    return cond


def run(cmd, **kw):
    return subprocess.run(cmd, capture_output=True, text=True, **kw)


# Golden disasm.txt: `objdump -d` echoes the input .o path in its header
# line ("<path>:     file format elf64-littleaarch64"), and the golden
# was generated with the main-checkout absolute path baked in. Running
# the suite from any other checkout (e.g. a git worktree) then fails on
# that one line although the disassembly is identical. Normalize the
# header to the bare file name so the comparison is independent of the
# checkout location. Scoped to disasm.txt only; the other goldens carry
# no input path and are compared byte-for-byte as before.
_OBJDUMP_HEADER_RE = re.compile(r"^\S*\.build/greeting\.o:", re.M)


def _normalize_objdump_header(text):
    return _OBJDUMP_HEADER_RE.sub("greeting.o:", text, count=1)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--update-goldens", action="store_true",
                        help="regenerate tests/backend-aarch64/expected/*")
    args = parser.parse_args()

    os.makedirs(BUILD_DIR, exist_ok=True)

    print("== host build: test program ==")
    test_bin = os.path.join(BUILD_DIR, "test_backend")
    backend_dir = os.path.join(REPO, "src", "backend-aarch64")
    common_dir = os.path.join(REPO, "src", "common")
    r = run([
        "g++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
        "-I", os.path.join(REPO, "src"),
        os.path.join(TEST_DIR, "test_backend.cpp"),
    ] + [os.path.join(backend_dir, f)
         for f in sorted(os.listdir(backend_dir))
         if f.endswith(".cpp")] + [
        # Stage 2: the real DEX backend (dex_stub.cpp / TD-N-401 is gone;
        # see tests/dex for the emitter/verifier suites).
        os.path.join(REPO, "src", "backend-dex", "dex_backend.cpp"),
        os.path.join(REPO, "src", "backend-dex", "dex_emit.cpp"),
        os.path.join(REPO, "src", "backend-dex", "dex_verify.cpp"),
        os.path.join(REPO, "src", "backend-dex", "dex_debug.cpp"),
        os.path.join(REPO, "src", "backend-dex", "carrier_templates.cpp"),
        os.path.join(REPO, "src", "backend-dex", "synth_classes.cpp"),
        # Stage-3 W4: synth_classes.cpp calls compile_ir_to_dalvik.
        os.path.join(REPO, "src", "backend-dex", "ir_to_dalvik.cpp"),
        # Stage-3 W7: dex_emit.cpp references partition_carriers (multidex)
        # and DexCache (dex_cache).
        os.path.join(REPO, "src", "backend-dex", "multidex.cpp"),
        os.path.join(REPO, "src", "backend-dex", "dex_cache.cpp"),
        # Stage-3 W4: synth_classes.cpp / isel.cpp call the shared
        # ir_type_descriptor / ir_signature_descriptor (ir.cpp).
        os.path.join(REPO, "src", "ir", "ir.cpp"),
        # Stage-3 W3: synth_classes.cpp calls BindingTable::find_class
        # (TD-D-121); the binding sources are self-contained (no sema).
        os.path.join(REPO, "src", "binding", "binding_table.cpp"),
        os.path.join(REPO, "src", "binding", "class_file.cpp"),
        os.path.join(REPO, "src", "binding", "descriptor.cpp"),
        os.path.join(REPO, "src", "binding", "r_table.cpp"),
        # Stage-3 W8: dex_verify.cpp item 133 allows R$<type>
        # (IsResourceType lives in resource_pool.cpp; it reads AXML).
        os.path.join(REPO, "src", "binding", "resource_pool.cpp"),
        os.path.join(REPO, "src", "manifest", "axml.cpp"),
        # axml.cpp 调用 EncodeUtf8String（清单串池 UTF-8），须链 arsc_writer。
        os.path.join(REPO, "src", "packaging", "arsc_writer.cpp"),
        os.path.join(REPO, "src", "binding", "zip_reader.cpp"),
        os.path.join(REPO, "src", "binding", "hash_util.cpp"),
        os.path.join(REPO, "src", "binding", "dt_parser.cpp"),
        os.path.join(REPO, "src", "binding", "dt_validator.cpp"),
        os.path.join(REPO, "src", "binding", "dependency.cpp"),
        # Integration: the real Diagnostics lives in common (the
        # provisional sema/ast.h it replaced was header-only).
        os.path.join(common_dir, "diagnostics.cpp"),
        os.path.join(common_dir, "source_table.cpp"),
        os.path.join(common_dir, "utf8.cpp"),
        os.path.join(common_dir, "crypto.cpp"),
        "-o", test_bin,
    ])
    check(r.returncode == 0, "test program builds with 0 warnings")
    if r.returncode != 0:
        print(r.stderr[:4000])
        return 1

    print("== in-process tests ==")
    r = run([test_bin, BUILD_DIR])
    print(r.stdout, end="")
    if r.returncode != 0:
        check(False, "in-process tests pass")
        return 1
    check("0 failed" in r.stdout, "in-process tests pass")

    greeting_o = os.path.join(BUILD_DIR, "greeting.o")
    check(os.path.exists(greeting_o), "greeting.o written")

    print("== readelf structure checks ==")
    r = run(["aarch64-linux-gnu-readelf", "-h", greeting_o])
    check("REL (Relocatable file)" in r.stdout, "ELF header: ET_REL")
    check("Machine:" in r.stdout and "AArch64" in r.stdout,
          "ELF header: EM_AARCH64")

    r = run(["aarch64-linux-gnu-readelf", "-sW", greeting_o])
    syms = r.stdout
    check("ANativeActivity_onCreate" in syms and "FUNC" in syms,
          "ANativeActivity_onCreate exported as FUNC")
    check("__td_string_table" in syms, "__td_string_table symbol present")
    check("__td_string_table_count" in syms,
          "__td_string_table_count symbol present")
    check("td_print" in syms and "UND" in syms, "td_print undefined (runtime)")
    check("td_alloc" in syms, "td_alloc referenced (entry wrapper)")
    check("td_string_from_utf8" in syms,
          "td_string_from_utf8 referenced (handler)")
    # Stage 2 (W3): wrapper input-pump wiring + JNI cache slots.
    check("td_input_init" in syms, "td_input_init referenced (wrapper)")
    check("td_set_activity_handle" in syms,
          "td_set_activity_handle referenced (wrapper)")
    check("td_on_input_queue_created" in syms,
          "td_on_input_queue_created referenced (callback table)")
    check("td_on_input_queue_destroyed" in syms,
          "td_on_input_queue_destroyed referenced (callback table)")
    check("__td_jni_class_0" in syms, "__td_jni_class_0 slot present")
    check("__td_jni_method_7" in syms, "__td_jni_method_7 slot present")
    # No package is set in this flow, so no Java_* forwarders exist
    # (the in-process tests cover the packaged case).
    check("Java_" not in syms, "no Java_* without an app package")

    r = run(["aarch64-linux-gnu-readelf", "-SW", greeting_o])
    sections = r.stdout
    check(".rodata.str" in sections, "section .rodata.str present")
    check(".data.rel.ro.tdstrtab" in sections, "section .data.rel.ro.tdstrtab present")
    check(".data.rel.ro.tdinputcbs" in sections,
          "section .data.rel.ro.tdinputcbs present (stage-2 input pump)")
    check(".bss.__td_jni_cache" in sections,
          "section .bss.__td_jni_cache present (D-INT-60: merged slots)")
    check(".bss.__td_jni_class_0" not in sections,
          "no per-slot .bss section remains (D-INT-60)")
    check(".debug_line" in sections, "section .debug_line present")
    check(".debug_info" in sections, "section .debug_info present")
    check(".eh_frame" in sections, "section .eh_frame present")
    check(".comment" in sections, "section .comment present")
    check(".vtable" in sections, "vtable section present")

    r = run(["aarch64-linux-gnu-readelf", "-rW", greeting_o])
    relocs = r.stdout
    check("R_AARCH64_CALL26" in relocs, "CALL26 relocs present")
    check("R_AARCH64_ADR_PREL_PG_HI21" in relocs,
          "ADR_PREL_PG_HI21 relocs present")
    check("R_AARCH64_ADD_ABS_LO12_NC" in relocs,
          "ADD_ABS_LO12_NC relocs present")
    check("R_AARCH64_ABS64" in relocs, "ABS64 relocs present (vtable/table)")

    print("== cross build: runtime + link .so ==")
    runtime_o = os.path.join(BUILD_DIR, "td_runtime.o")
    r = run(["aarch64-linux-gnu-gcc", "-O2", "-fPIC", "-Wall", "-Wextra",
             "-Werror", "-c", os.path.join(REPO, "src", "runtime", "td_runtime.c"),
             "-o", runtime_o])
    check(r.returncode == 0, "td_runtime.c compiles with 0 warnings")
    if r.returncode != 0:
        print(r.stderr[:4000])

    so_path = os.path.join(BUILD_DIR, "libgreeting.so")
    r = run(["aarch64-linux-gnu-gcc", "-shared", greeting_o, runtime_o,
             "-o", so_path])
    check(r.returncode == 0, "greeting.o + td_runtime.o link into .so")
    if r.returncode != 0:
        print(r.stderr[:4000])
        return 1

    r = run(["aarch64-linux-gnu-readelf", "--dyn-syms", "-W", so_path])
    undef = set()
    for line in r.stdout.splitlines():
        m = re.match(
            r"\s*\d+:\s+[0-9a-f]+\s+\d+\s+\S+\s+\S+\s+\S+\s+UND\s+(\S+)",
            line)
        if m:
            name = m.group(1)
            name = name.split("@")[0]  # strip version suffix
            undef.add(name)
    extra = undef - ALLOWED_UNDEFINED
    check(not extra,
          f".so undefined symbols are libc-only (extra: {sorted(extra)})")

    print("== qemu execution: ANativeActivity_onCreate ==")
    harness_c = os.path.join(BUILD_DIR, "harness.c")
    with open(harness_c, "w") as f:
        f.write("extern void ANativeActivity_onCreate(void*, void*, long);\n"
                "int main(void) {\n"
                "  ANativeActivity_onCreate((void*)0, (void*)0, 0);\n"
                "  return 0;\n"
                "}\n")
    harness = os.path.join(BUILD_DIR, "harness")
    # Static link: qemu-aarch64 has no sysroot here, so the harness must
    # not need /lib/ld-linux-aarch64.so.1 at run time.
    r = run(["aarch64-linux-gnu-gcc", "-O2", "-static", harness_c,
             greeting_o, runtime_o, "-o", harness])
    check(r.returncode == 0, "qemu harness links (static, no .so path)")
    if r.returncode == 0:
        r = run(["qemu-aarch64", harness])
        check(r.returncode == 0, "harness exits 0 under qemu-aarch64")
        check("你好 TieDirect" in r.stdout,
              "harness prints 你好 TieDirect to stdout")
        if "你好 TieDirect" not in r.stdout:
            print(f"  stdout was: {r.stdout!r} stderr: {r.stderr!r}")

    print("== qemu execution: D-INT-49 null method ID ==")
    jni_o = os.path.join(BUILD_DIR, "jni_null_mid.o")
    check(os.path.exists(jni_o), "jni_null_mid.o written (D-INT-49)")
    fake_c = os.path.join(TEST_DIR, "fake_jni_null_mid.c")
    harness2 = os.path.join(BUILD_DIR, "harness_jni_null_mid")
    r = run(["aarch64-linux-gnu-gcc", "-O2", "-static", fake_c, jni_o,
             "-o", harness2])
    check(r.returncode == 0, "null-mid harness links (static)")
    if r.returncode != 0:
        print(r.stderr[:4000])
    else:
        r = run(["qemu-aarch64", harness2])
        check(r.returncode == 0,
              "null-mid harness exits 0 (no abort on NULL probe)")
        check("D-INT-49 PASS" in r.stdout,
              "null-mid harness: probe fails cleanly, call never made")
        check("D-INT-90 DIAG code call $code$0 failed reason 1" in r.stdout,
              "null-mid harness: D-INT-90 fail-path log fires (method lookup)")
        check("D-INT-91 DIAG code call $code$0" in r.stdout and
              "exception: java.lang.NoSuchMethodError" in r.stdout,
              "null-mid harness: D-INT-91 exception capture fires (method lookup)")
        if "D-INT-49 PASS" not in r.stdout:
            print(f"  stdout was: {r.stdout!r} stderr: {r.stderr!r}")

    print("== golden files ==")
    goldens = {
        "symbols.txt": ["aarch64-linux-gnu-readelf", "-sW", greeting_o],
        "sections.txt": ["aarch64-linux-gnu-readelf", "-SW", greeting_o],
        "relocs.txt": ["aarch64-linux-gnu-readelf", "-rW", greeting_o],
        "disasm.txt": ["aarch64-linux-gnu-objdump", "-d", greeting_o],
        "debugline.txt": ["aarch64-linux-gnu-readelf",
                          "--debug-dump=decodedline", greeting_o],
    }
    for name, cmd in goldens.items():
        r = run(cmd)
        path = os.path.join(EXPECTED_DIR, name)
        if args.update_goldens:
            os.makedirs(EXPECTED_DIR, exist_ok=True)
            with open(path, "w") as f:
                f.write(_normalize_objdump_header(r.stdout)
                        if name == "disasm.txt" else r.stdout)
            check(r.returncode == 0, f"golden {name} regenerated")
            continue
        if not os.path.exists(path):
            check(False, f"golden {name} exists")
            continue
        with open(path) as f:
            expected = f.read()
        actual = r.stdout
        if name == "disasm.txt":
            expected = _normalize_objdump_header(expected)
            actual = _normalize_objdump_header(actual)
        if actual == expected:
            check(True, f"golden {name} matches")
        else:
            check(False, f"golden {name} matches")
            diff = list(difflib.unified_diff(
                expected.splitlines(), actual.splitlines(),
                fromfile=f"expected/{name}", tofile=f"actual/{name}"))[:40]
            print("\n".join(diff))

    print(f"\nbackend-aarch64 external: {PASS} passed, {FAIL} failed")
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())

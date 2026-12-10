"""TieDirect independent verifier: main entry.

Reads only final artifacts (APK / .so / DEX / AXML). Rejects intermediate
inputs (tiecc .o / IR / build logs) with exit code 2 (fail-closed).
See design STAGE4-VERIFIER-DESIGN.md §3.1, §3.3, §7.

Usage:
  python3 tools/verifier/td_verify.py <apk> [--checks E,A,D,R,Z] [--json out.json]
  python3 tools/verifier/td_verify.py --so <file.so> [--checks E] [--json out.json]
  python3 tools/verifier/td_verify.py --dex <file.dex> [--checks D] [--json out.json]
  python3 tools/verifier/td_verify.py --axml <file.xml> [--checks A] [--json out.json]
"""
import argparse
import hashlib
import os
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import checker
import reporter
import zip_reader
from external_tools import tool_version

VERIFIER_VERSION = "0.0.1-dev"

# Suffixes that mark tiecc intermediate products; these are never valid input.
INTERMEDIATE_SUFFIXES = (".o", ".ir", ".hir", ".mir", ".ast", ".t", ".log")
INTERMEDIATE_NAMES = ("build.log",)


def sha256_file(path):
    digest = hashlib.sha256()
    with open(path, "rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


class VerifyContext:
    """What a check may read: final-artifact bytes and extracted file paths.

    Parsers live in the check modules (elf_reader, axml_reader, dex_reader,
    arsc_reader); this context only carries bytes and paths so the main entry
    does not depend on any one format's parser.
    """

    def __init__(self, target_path, target_sha256, kind, files, paths):
        self.target_path = target_path
        self.target_sha256 = target_sha256
        self.kind = kind            # "apk" | "so" | "dex" | "axml"
        self.files = files          # name -> bytes (APK entries or single file)
        self.paths = paths          # name -> filesystem path (temp dir)
        self._cache = {}

    def cache(self, key, value=None):
        """Flat shared namespace: every check module reads and writes
        the same dict, so a bare key (``aapt2_resources``) can silently
        collide with another module's different-shaped value (V-6: the
        A-checks and R-checks both cached ``aapt2_resources`` tuples of
        different shapes, producing false TOOL-DIVERGENCE findings).

        Rule (V-7): every cache key MUST carry its owning module's
        prefix -- ``elf:`` / ``axml_`` / ``dex_`` / ``arsc_`` /
        ``zip_`` (``("tool", argv)`` tuple keys are namespaced by the
        leading ``"tool"``). ``tests/verifier/`` audits this statically:
        no literal key may appear in two different check modules, and
        no unprefixed ``aapt2_resources`` / ``aapt2_xmltree`` key may
        remain. A new module adds its prefix to the audit's allow-list
        when it adds its first key."""
        if value is None:
            return self._cache.get(key)
        self._cache[key] = value
        return value

    def so_names(self):
        return sorted(n for n in self.files if n.endswith(".so"))

    def dex_names(self):
        return sorted(n for n in self.files if n.endswith(".dex"))

    def manifest_name(self):
        for n in ("AndroidManifest.xml",):
            if n in self.files:
                return n
        return None

    def arsc_name(self):
        for n in ("resources.arsc",):
            if n in self.files:
                return n
        return None


def _load_checks():
    """Import check modules so they register themselves. New check modules
    are added here (one import per format group). A module that cannot be
    imported yet (not implemented) is skipped with a warning; the final
    test suite (V-V-1) asserts every expected check id is registered."""
    for module in ("checks.elf_checks", "checks.axml_checks",
                   "checks.dex_checks", "checks.arsc_checks",
                   "checks.zip_checks"):
        try:
            __import__(module)
        except ImportError:
            print("warning: check module not present yet: %s" % module,
                  file=sys.stderr)


def _is_apk(path):
    return path.lower().endswith(".apk")


def _reject_intermediate(path):
    name = os.path.basename(path)
    if name in INTERMEDIATE_NAMES or path.lower().endswith(INTERMEDIATE_SUFFIXES):
        return "refused intermediate product as input: %s" % path
    return None


def build_context(target_path, tmpdir):
    """Load the target into a VerifyContext. Raises ValueError on bad input."""
    reason = _reject_intermediate(target_path)
    if reason:
        raise ValueError(reason)
    if not os.path.isfile(target_path):
        raise ValueError("target does not exist: %s" % target_path)
    digest = sha256_file(target_path)
    if _is_apk(target_path):
        entries, _raw = zip_reader.read_zip(target_path)
        files, paths = {}, {}
        for entry in entries:
            files[entry.name] = entry.data
            dest = os.path.join(tmpdir, entry.name)
            os.makedirs(os.path.dirname(dest), exist_ok=True)
            with open(dest, "wb") as fh:
                fh.write(entry.data)
            paths[entry.name] = dest
        return VerifyContext(target_path, digest, "apk", files, paths)
    if target_path.lower().endswith(".so"):
        with open(target_path, "rb") as fh:
            data = fh.read()
        name = os.path.basename(target_path)
        return VerifyContext(target_path, digest, "so", {name: data},
                             {name: target_path})
    if target_path.lower().endswith(".dex"):
        with open(target_path, "rb") as fh:
            data = fh.read()
        name = os.path.basename(target_path)
        return VerifyContext(target_path, digest, "dex", {name: data},
                             {name: target_path})
    if target_path.lower().endswith(".xml"):
        with open(target_path, "rb") as fh:
            data = fh.read()
        name = os.path.basename(target_path)
        return VerifyContext(target_path, digest, "axml", {name: data},
                             {name: target_path})
    raise ValueError("unsupported target (expected .apk / .so / .dex / .xml): %s"
                     % target_path)


def _parse_check_groups(text):
    groups = set()
    for part in text.split(","):
        part = part.strip().upper()
        if part:
            groups.update(part)
    return groups


def main(argv=None):
    parser = argparse.ArgumentParser(
        prog="td_verify",
        description="TieDirect independent verifier (reads final artifacts only).")
    parser.add_argument("target", nargs="?", help="APK file to verify")
    parser.add_argument("--so", dest="so", help="verify a single .so file")
    parser.add_argument("--dex", dest="dex", help="verify a single .dex file")
    parser.add_argument("--axml", dest="axml", help="verify a single AXML file")
    parser.add_argument("--checks", default="",
                        help="check groups to run, e.g. E,A (default: all)")
    parser.add_argument("--json", dest="json_out", help="write JSON report to file")
    args = parser.parse_args(argv)

    targets = [t for t in (args.target, args.so, args.dex, args.axml) if t]
    if len(targets) != 1:
        print("error: exactly one target is required", file=sys.stderr)
        return 2
    target = targets[0]
    reason = _reject_intermediate(target)
    if reason:
        print("error: %s" % reason, file=sys.stderr)
        return 2
    only_groups = _parse_check_groups(args.checks) if args.checks else None

    _load_checks()
    with tempfile.TemporaryDirectory(prefix="td_verify_") as tmpdir:
        try:
            ctx = build_context(target, tmpdir)
        except ValueError as exc:
            print("error: %s" % exc, file=sys.stderr)
            return 2
        findings = checker.run_checks(ctx, only_groups)
        header = {
            "verifier_version": VERIFIER_VERSION,
            "target": target,
            "target_sha256": ctx.target_sha256,
            "checks_scope": args.checks or "all",
            "tool_versions": {
                "llvm-readelf-18": tool_version(["llvm-readelf-18", "--version"]),
                "llvm-objdump-18": tool_version(["llvm-objdump-18", "--version"]),
                "aapt2": tool_version(
                    [os.path.expanduser("~/workspace/aster-tiecode-plugin/tools/android-14/aapt2"),
                     "version"]),
                "apksigner": tool_version(
                    [os.path.expanduser("~/workspace/aster-tiecode-plugin/tools/android-14/apksigner"),
                     "--version"]),
                "zipalign": tool_version(
                    [os.path.expanduser("~/workspace/aster-tiecode-plugin/tools/android-14/zipalign")]),
                "d8": tool_version(
                    [os.path.expanduser("~/workspace/aster-tiecode-plugin/tools/android-14/d8"),
                     "--version"]),
            },
        }
        text = reporter.render_text(findings, header)
        print(text, end="")
        if args.json_out:
            with open(args.json_out, "w", encoding="utf-8") as fh:
                fh.write(reporter.render_json_text(findings, header))
        return reporter.exit_code(findings)


if __name__ == "__main__":
    raise SystemExit(main())

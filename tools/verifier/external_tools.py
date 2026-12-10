"""External-tool invocation for the independent verifier.

Ground truth lives outside tiecc (S4-V-3): these tools are the second channel
of the dual-channel cross-check (S4-V-7). A missing tool is TOOL-MISSING
(a FAIL, never silently skipped); a disagreement between the verifier's own
parsing and a tool's output is TOOL-DIVERGENCE (also a FAIL).
See design STAGE4-VERIFIER-DESIGN.md §3.4, §5.
"""
import shutil
import subprocess


class ToolMissingError(Exception):
    """Raised when the external tool executable cannot be found."""


def tool_path(name):
    """Resolve an external tool executable, or None if not installed."""
    return shutil.which(name)


def run_tool(argv, timeout=120):
    """Run an external tool. Returns (returncode, stdout, stderr) as text.
    Raises ToolMissingError if the executable does not exist.
    Raises subprocess.TimeoutExpired on timeout (caller turns it into a finding)."""
    exe = argv[0]
    if tool_path(exe) is None:
        raise ToolMissingError("external tool not found: %s" % exe)
    proc = subprocess.run(argv, capture_output=True, text=True, timeout=timeout)
    return proc.returncode, proc.stdout, proc.stderr


def tool_version(argv):
    """Best-effort version string for a tool (for the report header)."""
    try:
        rc, out, err = run_tool(argv, timeout=30)
        text = (out or err or "").strip().splitlines()
        return text[0] if text else "unknown"
    except Exception:  # noqa: BLE001 - version is informational only
        return "unavailable"

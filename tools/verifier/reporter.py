"""Report rendering and exit codes for the independent verifier.

Report form (S4-V-4): human-readable text on stdout + machine-readable JSON
with --json. Exit codes (design §7): 0 = no FAIL (WARN/INFO do not block),
1 = any FAIL (including TOOL-MISSING and TOOL-DIVERGENCE), 2 = usage error.
"""
import json

from checker import FAIL_SEVERITIES


def exit_code(findings):
    """0 when no finding has a failing severity, else 1."""
    for f in findings:
        if f.severity in FAIL_SEVERITIES:
            return 1
    return 0


def _summary(findings):
    counts = {}
    for f in findings:
        counts[f.severity] = counts.get(f.severity, 0) + 1
    return counts


def render_text(findings, header):
    """Human-readable report. Lists every check id with verdict and evidence."""
    lines = []
    lines.append("TieDirect independent verifier")
    for key in ("verifier_version", "target", "target_sha256", "checks_scope",
                "tool_versions"):
        if key in header:
            lines.append("%s: %s" % (key, header[key]))
    lines.append("")
    counts = _summary(findings)
    lines.append("summary: " + ", ".join(
        "%s=%d" % (sev, counts.get(sev, 0))
        for sev in ("PASS", "FAIL", "WARN", "INFO", "TOOL-MISSING", "TOOL-DIVERGENCE")
        if counts.get(sev, 0)))
    lines.append("")
    for f in findings:
        lines.append("[%s] %s" % (f.severity, f.id))
        lines.append("  expected: %s" % f.expected)
        lines.append("  actual:   %s" % f.actual)
        if f.evidence:
            lines.append("  evidence: %s" % f.evidence)
        if f.tool:
            lines.append("  tool:     %s" % f.tool)
    return "\n".join(lines) + "\n"


def render_json(findings, header):
    """Machine-readable report. Same findings as the text report."""
    return {
        "verifier": "td_verify",
        "header": header,
        "summary": _summary(findings),
        "findings": [
            {"id": f.id, "severity": f.severity, "expected": f.expected,
             "actual": f.actual, "evidence": f.evidence, "tool": f.tool}
            for f in findings
        ],
    }


def render_json_text(findings, header):
    return json.dumps(render_json(findings, header), indent=2, ensure_ascii=False) + "\n"

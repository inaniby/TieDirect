"""Check registry and finding model for the TieDirect independent verifier.

Independence: this module (and the whole verifier) shares no tables, code or
assumptions with tiecc. Check ids are V-CHK-*; diagnostics are VER-1xx.
See design STAGE4-VERIFIER-DESIGN.md §2.1 (three red lines), §4, §7.
"""
from dataclasses import dataclass, field

SEVERITY_PASS = "PASS"
SEVERITY_FAIL = "FAIL"
SEVERITY_WARN = "WARN"
SEVERITY_INFO = "INFO"
SEVERITY_TOOL_MISSING = "TOOL-MISSING"
SEVERITY_TOOL_DIVERGENCE = "TOOL-DIVERGENCE"

# Any of these severities makes the run fail (exit code 1).
FAIL_SEVERITIES = frozenset({SEVERITY_FAIL, SEVERITY_TOOL_MISSING, SEVERITY_TOOL_DIVERGENCE})


@dataclass
class Finding:
    """One check verdict. A check may emit several findings (one per item)."""
    id: str            # e.g. "V-CHK-E3"
    severity: str      # one of the SEVERITY_* constants
    expected: str      # what the spec / external tool says should hold
    actual: str        # what the bytes actually contain
    evidence: str = "" # offsets, values, tool output lines
    tool: str = ""     # external-tool cross-check result for this finding


# check_id -> (groups, function). groups is a set like {"E"} or {"E", "Z"}.
_REGISTRY = {}


def register(check_id, groups):
    """Decorator: register a check function. groups is an iterable of group letters."""
    def deco(fn):
        _REGISTRY[check_id] = (frozenset(groups), fn)
        return fn
    return deco


def all_check_ids():
    return sorted(_REGISTRY)


def run_checks(ctx, only_groups=None):
    """Run every registered check (or only the given groups) and collect all
    findings. Never stops at the first FAIL (S4-V-N4 / S4-V-4). A check that
    raises is reported as a FAIL for that check id, not swallowed."""
    findings = []
    for cid in sorted(_REGISTRY):
        groups, fn = _REGISTRY[cid]
        if only_groups and not (groups & only_groups):
            continue
        try:
            findings.extend(fn(ctx))
        except Exception as exc:  # noqa: BLE001 - a crashing check must be visible
            findings.append(Finding(
                id=cid, severity=SEVERITY_FAIL,
                expected="check runs without exception",
                actual="exception: %s: %s" % (type(exc).__name__, exc),
                evidence=repr(exc)))
    return findings

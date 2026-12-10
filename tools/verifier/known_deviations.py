"""Known-deviation -> DEVIATIONS registration map (fail-closed WARN rule).

A deviation may only be downgraded to WARN when it has a DEVIATIONS entry
(design §2.3). This map is part of the verifier source and must be updated
in step with src/sema/DEVIATIONS.md. Anything not in this map is FAIL.
"""
# key -> (DEVIATIONS id, description)
KNOWN_DEVIATIONS = {
    # d1 remainder: LOCAL OBJECT / NOTYPE LOCAL / FILE still missing from
    # .symtab after the LOCAL FUNC fix (D-INT-126 legacy line).
    "symtab-local-object-notype-file": (
        "D-INT-126",
        ".symtab LOCAL OBJECT/NOTYPE/FILE incomplete (d1 remainder)"),
    # Weak UND symbols duplicated with definitions in .dynsym (29/demo).
    "weak-und-duplicate": (
        "D-INT-124",
        "weak UND symbols duplicated with definitions in .dynsym"),
    # ADRP+ADD (277) against DEFAULT named targets currently goes via GOT;
    # not verified against real input yet (D-INT-121 legacy line).
    "adrp-add-default-got": (
        "D-INT-121",
        "ADRP+ADD against DEFAULT named target goes via GOT (unverified)"),
}


def deviation_id(key):
    """DEVIATIONS registration number for a known deviation key, or None."""
    entry = KNOWN_DEVIATIONS.get(key)
    return entry[0] if entry else None

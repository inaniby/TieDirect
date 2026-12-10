"""Check modules, one per format group.

Each module owns its reader (written from scratch per the format spec) and
registers its V-CHK-* checks with checker.register. Modules must not import
tiecc code or copy tiecc tables (independence red lines I-1/I-2).
"""

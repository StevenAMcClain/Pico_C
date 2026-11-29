#!/usr/bin/env python3
"""Increment the sw_rev subversion (last) number in a C source file.

    SW-1.0.0  ->  SW-1.0.1

The original file is saved as <filename>.bak and the updated version
replaces the original.

Usage:
    python bump_sw_rev.py dev_info_service.c
"""

import re
import shutil
import sys
from pathlib import Path

# Matches: PRIVATE const char sw_rev[] = "SW-1.0.0";
# Groups: 1 = up to and including "SW-", 2/3/4 = major/minor/sub, 5 = closing quote
SW_REV_RE = re.compile(
    r'(\bsw_rev\s*\[\s*\]\s*=\s*"SW-)(\d+)\.(\d+)\.(\d+)(")'
)


def bump(text: str) -> tuple[str, str, str]:
    """Return (new_text, old_version, new_version)."""
    match = SW_REV_RE.search(text)
    if not match:
        raise ValueError('Could not find a sw_rev string of the form "SW-x.y.z"')

    major, minor, sub = match.group(2), match.group(3), int(match.group(4))
    old = f"SW-{major}.{minor}.{sub}"
    new = f"SW-{major}.{minor}.{sub + 1}"

    new_text = SW_REV_RE.sub(
        lambda m: f"{m.group(1)}{major}.{minor}.{sub + 1}{m.group(5)}",
        text,
        count=1,
    )
    return new_text, old, new


def main() -> int:
    if len(sys.argv) != 2:
        print(f"Usage: {Path(sys.argv[0]).name} <filename>", file=sys.stderr)
        return 1

    src = Path(sys.argv[1])
    bak = src.with_name(src.name + ".bak")

    if not src.is_file():
        print(f"Error: file not found: {src}", file=sys.stderr)
        return 1

    # newline="" preserves the original line endings (CRLF/LF)
    with open(src, "r", encoding="utf-8", newline="") as f:
        text = f.read()

    try:
        new_text, old, new = bump(text)
    except ValueError as e:
        print(f"Error: {e}", file=sys.stderr)
        return 1

    # Back up first, then overwrite the original
    shutil.copy2(src, bak)
    with open(src, "w", encoding="utf-8", newline="") as f:
        f.write(new_text)

    print(f"{src}: {old} -> {new}  (original saved as {bak})")
    return 0


if __name__ == "__main__":
    sys.exit(main())

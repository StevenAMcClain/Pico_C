#!/usr/bin/env python3
"""
Join all .c, .h, and .py files in a selected directory into one text file.

Output file:
    <directory-name>-out.txt

Example:
    C:\Projects\Firmware
        -> Firmware-out.txt
"""

from pathlib import Path
from tkinter import Tk, filedialog

# Directories to ignore anywhere in the tree
EXCLUDED_DIRS = {
    "updatedfiles",
    "__pycache__",
    ".venv",
    ".idea",
    ".old-scrap",
    "pico-sdk",
    ".vscode"
    "build"
    "docs"
    "tools"
}


def select_directory():
    root = Tk()
    root.withdraw()
    root.attributes("-topmost", True)

    folder = filedialog.askdirectory(title="Select source code directory")
    root.destroy()

    return Path(folder) if folder else None


def is_excluded(path: Path) -> bool:
    """Return True if any directory in the path is excluded."""
    return any(part in EXCLUDED_DIRS for part in path.parts)


def find_source_files(source_dir: Path):
    files = []

    for pattern in ("*.py", "*.c", "*.h"):
        for file_path in source_dir.rglob(pattern):
            if not is_excluded(file_path.relative_to(source_dir)):
                files.append(file_path)

    return sorted(files)


def main():
    source_dir = select_directory()

    if source_dir is None:
        print("No directory selected.")
        return

    output_file = source_dir / f"{source_dir.name}-out.txt"

    # Find all source files recursively, excluding specific directories
    files = find_source_files(source_dir)

    # Prevent output file from being included if re-run
    files = [f for f in files if f.resolve() != output_file.resolve()]

    if not files:
        print("No source files found.")
        return

    with open(output_file, "w", encoding="utf-8", errors="ignore") as out:
        out.write(f"Combined source listing for: {source_dir}\n")
        out.write("=" * 80 + "\n\n")

        for file_path in files:
            relative_name = file_path.relative_to(source_dir)

            print(f"Adding: {relative_name}")

            out.write("\n")
            out.write("=" * 80 + "\n")
            out.write(f"FILE: {relative_name}\n")
            out.write("=" * 80 + "\n\n")

            try:
                with open(file_path, "r", encoding="utf-8", errors="ignore") as src:
                    out.write(src.read())
            except Exception as e:
                out.write(f"\n[ERROR READING FILE: {e}]\n")

            out.write("\n\n")

    print(f"\nCreated: {output_file}")


if __name__ == "__main__":
    main()


#!/usr/bin/env python3
"""
Join all .c and .h files in a selected directory into one text file.

Output file:
    <directory-name>-out.txt

Example:
    C:\Projects\Firmware
        -> Firmware-out.txt
"""

from pathlib import Path
from tkinter import Tk, filedialog


def select_directory():
    root = Tk()
    root.withdraw()
    root.attributes("-topmost", True)

    folder = filedialog.askdirectory(title="Select source code directory")
    root.destroy()

    return Path(folder) if folder else None


def main():
    source_dir = select_directory()

    if source_dir is None:
        print("No directory selected.")
        return

    output_file = source_dir / f"{source_dir.name}-out.txt"

    # Find all .c and .h files recursively
    files = sorted(
        list(source_dir.rglob("*.c")) +
        list(source_dir.rglob("*.h"))
    )

    # Prevent output file from being included if re-run
    files = [f for f in files if f.resolve() != output_file.resolve()]

    if not files:
        print("No .c or .h files found.")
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


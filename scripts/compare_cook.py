#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2015-2026 Tomislav Radanovic

"""Lists the files that differ between two cooks of a project (alpha_cook
output directories), so a cook that is meant to be deterministic can be
held to it.

  compare_cook.py A/ B/ [--report-only]

Every file under A and B is compared byte for byte by its path relative to
its directory; a file one of them lacks is listed as missing. An archive
of cooked content (*.apak, as alpha_cook --archive writes it) is compared
entry by entry as well, each entry listed as <archive>:<path>, so a
difference inside it is named. Prints one line per difference and a
summary; exits 1 when anything differs, unless --report-only, which
reports and exits 0 (a comparison of cooks from different operating
systems, which may differ where assets/cook.hpp says).

The engine's source tree has it in scripts/, and an installed package in
lib/cmake/AlphaEngine/scripts/; a game's build names the directory in
ALPHAENGINE_SCRIPTS_DIR.

Stability: unstable. The command line and the output may change in a
minor release of the engine.
"""

import argparse
import hashlib
import os
import struct
import sys


def files_under(root):
    """Every regular file under root, by its '/'-separated relative path."""
    found = {}
    for directory, _, names in os.walk(root):
        for name in names:
            path = os.path.join(directory, name)
            found[os.path.relpath(path, root).replace(os.sep, "/")] = path
    return found


def digest(path):
    hasher = hashlib.sha256()
    with open(path, "rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            hasher.update(block)
    return hasher.hexdigest()


def archive_entries(path):
    """The entries of an .apak archive by path, each as its bytes' SHA-256,
    or None when the file is not one (core/vfs/archive.hpp)."""
    with open(path, "rb") as stream:
        header = stream.read(40)
        if len(header) != 40 or header[:4] != b"APAK":
            return None
        _, count, _, table_offset, table_size, _ = struct.unpack("<IIIQQQ", header[4:])
        stream.seek(table_offset)
        table = stream.read(table_size)
        entries = {}
        at = 0
        for _ in range(count):
            (length,) = struct.unpack_from("<I", table, at)
            at += 4
            name = table[at : at + length].decode("utf-8")
            at += length
            offset, size = struct.unpack_from("<QQ", table, at)
            at += 16
            stream.seek(offset)
            entries[name] = hashlib.sha256(stream.read(size)).hexdigest()
        return entries


def compare(a, b):
    """The differences between the cook directories a and b, as lines."""
    lines = []
    files_a = files_under(a)
    files_b = files_under(b)
    for path in sorted(set(files_a) | set(files_b)):
        if path not in files_b:
            lines.append(f"only in {a}: {path}")
            continue
        if path not in files_a:
            lines.append(f"only in {b}: {path}")
            continue
        if digest(files_a[path]) == digest(files_b[path]):
            continue
        lines.append(f"differs: {path}")
        if path.endswith(".apak"):
            entries_a = archive_entries(files_a[path])
            entries_b = archive_entries(files_b[path])
            if entries_a is None or entries_b is None:
                continue
            for entry in sorted(set(entries_a) | set(entries_b)):
                if entry not in entries_b:
                    lines.append(f"only in {a}: {path}:{entry}")
                elif entry not in entries_a:
                    lines.append(f"only in {b}: {path}:{entry}")
                elif entries_a[entry] != entries_b[entry]:
                    lines.append(f"differs: {path}:{entry}")
    return lines, len(set(files_a) | set(files_b))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("a", help="the first cook's output directory")
    parser.add_argument("b", help="the second cook's output directory")
    parser.add_argument("--report-only", action="store_true", help="list the differences but exit 0")
    arguments = parser.parse_args()
    for directory in (arguments.a, arguments.b):
        if not os.path.isdir(directory):
            print(f"compare_cook.py: {directory} is not a directory", file=sys.stderr)
            return 2
    lines, total = compare(arguments.a, arguments.b)
    for line in lines:
        print(line)
    if lines:
        print(f"{len(lines)} difference(s) among {total} file(s)")
        return 0 if arguments.report_only else 1
    print(f"the cooks are the same: {total} file(s), byte for byte")
    return 0


if __name__ == "__main__":
    sys.exit(main())

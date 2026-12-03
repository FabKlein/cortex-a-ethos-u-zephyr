#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Fold a binary dump of the Zephyr RTSS-HP perf buffer for FlameGraph."""

import argparse
from collections import Counter
from pathlib import Path
import struct
import subprocess
import sys


def collapse(data, elf, addr2line):
    if not data or len(data) % 4:
        raise ValueError("Expected a nonempty buffer of little-endian 32-bit words")
    words = tuple(word for word, in struct.iter_unpack("<I", data))
    stacks = []
    offset = 0
    while offset < len(words):
        count = words[offset]
        end = offset + 1 + count
        if not count or end > len(words):
            raise ValueError(f"Invalid perf record at word {offset} (depth {count})")
        addresses = words[offset + 1:end]
        # Thumb symbols can carry the mode bit. Caller addresses are return
        # addresses, so attribute them to the preceding instruction.
        stack = tuple(
            (address & ~1) - (2 if i else 0) for i, address in enumerate(addresses)
        )
        if any(address <= 0 for address in stack):
            raise ValueError(f"Invalid program counter at word {offset}")
        stacks.append(stack)
        offset = end

    addresses = sorted({address for stack in stacks for address in stack})
    resolved = subprocess.run(
        [addr2line, "-f", "-C", "-e", str(elf)],
        input="".join(f"{address:#x}\n" for address in addresses),
        capture_output=True, text=True, check=True,
    ).stdout.splitlines()
    if len(resolved) != 2 * len(addresses):
        raise ValueError("Unexpected addr2line output")
    symbols = dict(zip(addresses, resolved[::2]))
    if "??" in symbols.values():
        raise ValueError("Unresolved PC. Check that the ELF matches the capture and the dump is complete")
    folded = Counter(
        ";".join(symbols[address].replace(";", ":") for address in reversed(stack))
        for stack in stacks
    )
    leaves = Counter(symbols[stack[0]] for stack in stacks)
    return folded, leaves


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("buffer", type=Path)
    parser.add_argument("elf", type=Path)
    parser.add_argument("--addr2line", default="arm-zephyr-eabi-addr2line")
    args = parser.parse_args()
    try:
        folded, leaves = collapse(args.buffer.read_bytes(), args.elf, args.addr2line)
    except (ValueError, OSError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"{error}\n")
    for stack, count in sorted(folded.items()):
        print(f"{stack} {count}")
    total = sum(leaves.values())
    print(f"{total} samples", file=sys.stderr)
    for name, count in leaves.most_common(12):
        print(f"{100 * count / total:5.1f}% {name}", file=sys.stderr)


if __name__ == "__main__":
    main()

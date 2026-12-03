# SPDX-License-Identifier: Apache-2.0
import struct
import subprocess
import unittest
from unittest.mock import patch

from scripts.collapse_rtss_hp_perf import collapse


def words(*values):
    return struct.pack(f"<{len(values)}I", *values)


class PerfCollapseTest(unittest.TestCase):
    @patch("scripts.collapse_rtss_hp_perf.subprocess.run")
    def test_deep_thumb_stack(self, addr2line):
        leaf = 0x1001
        caller = 0x2003
        addr2line.return_value = subprocess.CompletedProcess(
            args=[], returncode=0, stdout="leaf\nleaf.c:1\ncaller\ncaller.c:2\n"
        )
        folded, leaves = collapse(
            words(65, leaf, *([caller] * 64)), "firmware.elf", "addr2line"
        )
        self.assertEqual(addr2line.call_args.kwargs["input"], "0x1000\n0x2000\n")
        self.assertEqual(folded, {";".join(["caller"] * 64 + ["leaf"]): 1})
        self.assertEqual(leaves, {"leaf": 1})

    def test_truncated_record(self):
        with self.assertRaisesRegex(ValueError, "Invalid perf record"):
            collapse(words(2, 0x1001), "firmware.elf", "addr2line")

    def test_invalid_program_counter(self):
        with self.assertRaisesRegex(ValueError, "Invalid program counter"):
            collapse(words(2, 0x1001, 1), "firmware.elf", "addr2line")

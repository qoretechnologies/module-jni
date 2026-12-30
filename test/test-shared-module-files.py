#!/usr/bin/env python3
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Checks that the files that several modules have a copy of are the same in each module.

Each module has a copy, as a module must not load another one for a private class.

usage: test-shared-module-files.py [<module source directory>]
"""

import sys
import unittest
from pathlib import Path

ROOT = Path(sys.argv.pop(1) if len(sys.argv) > 1 and not sys.argv[1].startswith("-") else Path(__file__).parents[1])

FILES = {
    "JavaObjectCloser.qc": 6,
    "WriteProviderOutput.qc": 10,
}


class SharedModuleFilesTest(unittest.TestCase):
    def test_same(self):
        for name, count in FILES.items():
            with self.subTest(name):
                paths = sorted((ROOT / "qlib").glob(f"*/{name}"))
                self.assertEqual(count, len(paths), [str(i) for i in paths])
                contents = {i.read_bytes(): str(i.relative_to(ROOT)) for i in paths}
                self.assertEqual(1, len(contents), f"different copies: {sorted(contents.values())}")


if __name__ == "__main__":
    unittest.main()

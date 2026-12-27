#!/usr/bin/env python3
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Check that make-jar merges its archives and that make-jar and make-inc need no tool but the JDK's jar, and stop
with an error when it fails: a missing tool must not give an archive without classes."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
import zipfile

ARGS = None


class MakeJarTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory(prefix="make jar ")    # a path with a space
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.first = self.archive("first.jar", {"a/A.class": b"first", "a/Both.class": b"first"})
        self.second = self.archive("second.jar", {"b/B$Inner.class": b"second", "a/Both.class": b"second"})

    def archive(self, name, entries):
        path = self.root / name
        with zipfile.ZipFile(path, "w") as archive:
            for entry, data in entries.items():
                archive.writestr(entry, data)
        return path

    def run_script(self, script, *args, jar=None, path=None):
        env = dict(os.environ)
        if path is not None:
            env["PATH"] = path
        return subprocess.run([ARGS.qore, f"{ARGS.source}/{script}", f"--jar={jar or ARGS.jar}", *map(str, args)],
                              cwd=self.root, env=env, capture_output=True, text=True, timeout=60)

    def contents(self, path):
        with zipfile.ZipFile(path) as archive:
            return {name: archive.read(name) for name in archive.namelist()
                    if not name.endswith("/") and not name.startswith("META-INF/")}

    def test_archives_are_merged_and_the_last_one_wins(self):
        expected = {"a/A.class": b"first", "a/Both.class": b"second", "b/B$Inner.class": b"second"}
        for first in (self.first, self.first.name):    # absolute and relative
            with self.subTest(first=first):
                result = self.run_script("make-jar", "-o", "out.jar", first, self.second)
                self.assertEqual(0, result.returncode, result.stdout + result.stderr)
                self.assertEqual(expected, self.contents(self.root / "out.jar"))
        self.assertEqual({"first.jar", "second.jar", "out.jar"}, {path.name for path in self.root.iterdir()})

    def test_no_other_tool_is_needed(self):
        # only a shell is on the PATH: system() needs it
        tools = self.root / "bin"
        tools.mkdir()
        (tools / "sh").symlink_to("/bin/sh")
        result = self.run_script("make-jar", "-o", "out.jar", self.first, self.second, path=str(tools))
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        self.assertEqual(3, len(self.contents(self.root / "out.jar")))
        result = self.run_script("make-inc", self.first, self.root / "out.inc", path=str(tools))
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        self.assertIn('"a.Both"', (self.root / "out.inc").read_text())

    def test_a_failure_stops_the_scripts(self):
        broken = self.root / "broken.jar"
        broken.write_bytes(b"not an archive")
        for what, jar, source in (("no tool", self.root / "no-such-jar", self.first),
                                  ("no archive", None, self.root / "no-such.jar"), ("broken", None, broken)):
            with self.subTest(what=what, script="make-jar"):
                result = self.run_script("make-jar", "-o", "out.jar", source, self.second, jar=jar)
                self.assertNotEqual(0, result.returncode)
                self.assertIn("MAKE-JAR-ERROR", result.stdout + result.stderr)
                self.assertFalse((self.root / "out.jar").exists())
            with self.subTest(what=what, script="make-inc"):
                result = self.run_script("make-inc", source, self.root / "out.inc", jar=jar)
                self.assertNotEqual(0, result.returncode)
                self.assertIn("MAKE-INC-ERROR", result.stdout + result.stderr)
                self.assertFalse((self.root / "out.inc").exists())


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--qore", required=True)
    parser.add_argument("--source", required=True, help="the directory of make-jar and make-inc")
    parser.add_argument("--jar", default=shutil.which("jar"), help="the JDK's jar tool with its path")
    ARGS, rest = parser.parse_known_args()
    unittest.main(argv=[__file__, *rest])

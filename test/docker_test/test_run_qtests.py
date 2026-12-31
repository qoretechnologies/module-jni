#!/usr/bin/env python3
"""Exercise the JNI file runner with disposable stand-ins, without a JVM or broker."""

import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

from run_qtests import job_count


class RunnerTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)

    @patch("subprocess.check_output", return_value=b"64")
    def test_pod_budget(self, _):
        group = self.root / "pod"
        group.mkdir()
        (self.root / "self").mkdir()
        (self.root / "self/cgroup").write_text("0::/pod/job\n")
        (self.root / "meminfo").write_text("MemAvailable: 16777216 kB\n")
        (group / "cpu.max").write_text("250000 100000")
        (group / "memory.max").write_text("max")
        with patch.dict(os.environ, {"QORE_TEST_JOBS": "64"}):
            self.assertEqual(2, job_count(self.root, self.root))
            (group / "cpu.max").write_text("max 100000")
            self.assertEqual(4, job_count(self.root, self.root))
            (group / "memory.max").write_text(str(6 * 1024 ** 3))
            self.assertEqual(3, job_count(self.root, self.root))
            (self.root / "meminfo").write_text("MemAvailable: 1048576 kB\n")
            self.assertEqual(1, job_count(self.root, self.root))

    def test_serial_lane_overlaps_only_independent_work(self):
        # The first serial file and an ordinary file must start together. A second serial file
        # started while the first waited would either fail mkdir or leave the first waiting.
        for name in ("a", "b", "c"):
            (self.root / name).write_text("# test-parallel: serial - fixture lock" if name != "c" else "")
        worker = self.root / "worker"
        worker.write_text("""#!/bin/sh
set -eu
case "$1" in
    a) mkdir lock
       while ! test -f ready; do sleep 0.02; done
       rmdir lock
       touch finished ;;
    b) test -f finished ;;
    c) while ! test -d lock; do sleep 0.02; done
       touch ready ;;
esac
""")
        runner = Path(__file__).with_name("run_qtests.py").resolve()
        code = """
import sys
from pathlib import Path
sys.path.insert(0, sys.argv[1])
from run_qtests import run
sys.exit(bool(run([Path(n) for n in "abc"], ["/bin/sh", "worker"], 2, 4, {"PATH": "/usr/bin:/bin"})))
"""
        subprocess.run([sys.executable, "-B", "-c", code, str(runner.parent)], cwd=self.root, timeout=12,
                       check=True, stdout=subprocess.PIPE)

    def test_parallel_files(self):
        for directory in ("test/docker_test", "test/log4q", "test/JakartaJms/unit", "test/JakartaJms/integration"):
            (self.root / directory).mkdir(parents=True)
        check = self.root / "test/docker_test/check-loaded-modules.sh"
        check.write_text("#!/bin/sh\ntouch checked\n")
        check.chmod(0o700)
        for name in ("a", "b", "independent", "jms", "log4q/logger", "JakartaJms/unit/unit",
                     "JakartaJms/integration/broker"):
            (self.root / f"test/{name}.qtest").write_text(
                "# test-parallel: serial - shared file\n" if name in ("a", "b") else "")
        (self.root / "artemis-jakarta-client-all.jar").touch()
        fake = self.root / "qore"
        fake.write_text("""#!/bin/sh
set -eu
file=$2
echo "begin $file"
case "$file" in
    test/a.qtest|test/b.qtest)
        mkdir shared
        sleep 0.2
        rmdir shared ;;
    test/independent.qtest) sleep 0.1 ;;
    test/fail.qtest) exit 7 ;;
    test/slow.qtest) sleep 15 ;;
    test/log4q/*) test "$QORE_JNI_CLASSPATH" = fixture ;;
    test/JakartaJms/unit/*) test -f checked ;;
    test/JakartaJms/integration/*) test -f "$ARTEMIS_CLASSPATH" ;;
esac
echo "end $file"
""")
        fake.chmod(0o700)
        env = dict(PATH=f"{self.root}:/usr/bin:/bin", QTEST_FILE_TIMEOUT="", QORE_TEST_JOBS="", LOG4Q_TEST_CLASSPATH="fixture",
                   JMS_CONNECTION="local", ARTEMIS_JAR_DIR=str(self.root))
        runner = Path(__file__).with_name("run_qtests.py").resolve()
        for fail in (False, True):
            if fail:
                env["QTEST_FILE_TIMEOUT"] = "2"
                for name in ("fail", "slow"):
                    (self.root / f"test/{name}.qtest").touch()
            result = subprocess.run([sys.executable, runner], cwd=self.root, env=env, text=True,
                                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=12)
            self.assertEqual(int(fail), result.returncode, result.stdout)
            self.assertNotIn("begin test/jms.qtest", result.stdout)
            self.assertIn("end test/JakartaJms/integration/broker.qtest", result.stdout)
            for name in ("a", "b", "independent"):
                self.assertIn(f"begin test/{name}.qtest\nend test/{name}.qtest", result.stdout)
            if fail:
                self.assertIn("timeout after 2s", result.stdout)
                self.assertIn("FAILED 7", result.stdout)
                self.assertCountEqual(result.stdout.splitlines()[-1].split()[3:],
                                      ["test/fail.qtest", "test/slow.qtest"])


if __name__ == "__main__":
    unittest.main()

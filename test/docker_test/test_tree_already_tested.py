#!/usr/bin/env python3
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Check which earlier pipelines make tree-already-tested.sh end a develop pipeline without a second test."""

import http.server
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import threading
import unittest
from urllib.parse import parse_qs, urlsplit

SCRIPT = Path(__file__).resolve().parent / "tree-already-tested.sh"


class GitLab(http.server.BaseHTTPRequestHandler):
    """The list of pipelines, with the filters of GitLab: child pipelines are left out unless they are asked for"""

    def do_GET(self):
        url = urlsplit(self.path)
        query = {key: value[0] for key, value in parse_qs(url.query).items()}
        found = [item for item in self.server.pipelines
                 if item["sha"] == query["sha"] and item["status"] == query.get("status", item["status"])
                 and (item["source"] == query["source"] if "source" in query else item["source"] != "parent_pipeline")]
        self.server.seen.append(url.path)
        body = json.dumps(found, separators=(",", ":")).encode()
        self.send_response(self.server.answer)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        pass


@unittest.skipUnless(shutil.which("curl") and shutil.which("git"), "curl and git are needed")
class TreeAlreadyTestedTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="qore-tree-tested-")
        self.addCleanup(tmp.cleanup)
        self.dir = Path(tmp.name)
        self.server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), GitLab)
        self.server.pipelines, self.server.seen, self.server.answer = [], [], 200
        thread = threading.Thread(target=self.server.serve_forever)
        thread.start()
        self.addCleanup(self.server.server_close)
        self.addCleanup(thread.join)
        self.addCleanup(self.server.shutdown)
        self.env = {"PATH": os.environ["PATH"], "HOME": tmp.name, "GIT_CONFIG_NOSYSTEM": "1"}
        for role in ("AUTHOR", "COMMITTER"):
            self.env.update({f"GIT_{role}_NAME": "test", f"GIT_{role}_EMAIL": "test@example.com"})
        # a merge commit with the tree of the merged branch, as after a merge of an up-to-date pull request
        self.git("init", "-q", "-b", "develop")
        self.git("commit", "-q", "--allow-empty", "-m", "base")
        self.git("checkout", "-q", "-b", "work")
        (self.dir / "file").write_text("new")
        self.git("add", "file")
        self.git("commit", "-q", "-m", "work")
        self.work = self.git("rev-parse", "HEAD")
        self.git("checkout", "-q", "develop")
        self.base = self.git("rev-parse", "HEAD")
        self.git("merge", "-q", "--no-ff", "-m", "merge", "work")
        self.head = self.git("rev-parse", "HEAD")

    def git(self, *args):
        return subprocess.run(["git", *args], cwd=self.dir, env=self.env, check=True, capture_output=True,
                              text=True).stdout.strip()

    def tested_in(self, *pipelines):
        """The ID of the pipeline that the script takes as the test of the tree, or None"""
        self.server.pipelines = [{"id": number, "sha": sha, "status": status, "source": source}
                                 for number, sha, status, source in pipelines]
        self.server.seen.clear()
        env = dict(self.env, CI_API_V4_URL="http://127.0.0.1:{}/api/v4".format(self.server.server_address[1]),
                   CI_PROJECT_ID="7", CI_PIPELINE_ID="100", CI_JOB_TOKEN="stand-in", no_proxy="*")
        subprocess.run(["sh", str(SCRIPT)], cwd=self.dir, env=env, check=True, capture_output=True, timeout=60)
        self.assertEqual({"/api/v4/projects/7/pipelines"}, set(self.server.seen))
        report = dict(line.split("=", 1) for line in (self.dir / "tree-tested.env").read_text().splitlines())
        self.assertEqual("1", report["QORE_TREE_TESTED_CHECKED"])
        return report.get("QORE_TREE_TESTED_IN")

    def test_the_pipeline_of_a_push_counts(self):
        self.assertEqual("5", self.tested_in((5, self.work, "success", "push")))
        self.assertEqual("6", self.tested_in((6, self.head, "success", "push")))

    def test_other_pipelines_do_not_count(self):
        for source in ("schedule", "web", "api", "trigger", "parent_pipeline"):
            with self.subTest(source=source):
                self.assertIsNone(self.tested_in((5, self.head, "success", source), (6, self.work, "success", source)))
                # they do not hide the pipeline of a push either
                self.assertEqual("7", self.tested_in((8, self.head, "success", source),
                                                     (7, self.work, "success", "push")))

    def test_no_successful_pipeline_of_the_tree(self):
        self.assertIsNone(self.tested_in())
        self.assertIsNone(self.tested_in((5, self.work, "failed", "push"), (6, self.work, "canceled", "push"),
                                         (7, self.base, "success", "push"), (100, self.head, "success", "push")))

    def test_the_pipelines_cannot_be_read(self):
        self.server.answer = 403
        self.assertIsNone(self.tested_in((5, self.work, "success", "push")))


if __name__ == "__main__":
    unittest.main()

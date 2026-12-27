#!/usr/bin/env python3
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Tests of test/docker_test/check-java-dependencies.py with an own service on 127.0.0.1.

usage: test-java-dependency-check.py [<module source directory>]
"""

import http.server
import io
import json
import socket
import subprocess
import sys
import tempfile
import threading
import unittest
import zipfile
from pathlib import Path

ROOT = Path(sys.argv.pop(1) if len(sys.argv) > 1 and not sys.argv[1].startswith("-") else Path(__file__).parents[1])
SCRIPT = ROOT.resolve() / "test/docker_test/check-java-dependencies.py"
CONTROL = "org.apache.logging.log4j:log4j-core"
PAGE_TOKEN = "page 2"


def metadata(*versions):
    return "<metadata><versioning><versions>%s</versions></versioning></metadata>" % "".join(
        f"<version>{i}</version>" for i in versions)


class Service(http.server.BaseHTTPRequestHandler):
    """Answers like osv.dev and like Maven Central from the data of the server."""

    def log_message(self, *args):
        pass

    def answer(self, body, status=200, headers=()):
        if isinstance(body, dict):
            body = json.dumps(body)
        body = body.encode()
        self.send_response(status)
        self.send_header("Content-Length", str(len(body)))
        for header in headers:
            self.send_header(*header)
        self.end_headers()
        self.wfile.write(body)

    def redirect(self, target):
        """Sends a redirect whose body is much larger than any buffer; notes whether all of it was taken."""
        self.send_response(302)
        self.send_header("Location", target)
        self.end_headers()
        self.close_connection = True
        try:
            for _ in range(64):
                self.wfile.write(bytes(1 << 20))
            self.server.whole_body = True
        except OSError:
            pass
        self.server.redirect_ended.set()

    def do_POST(self):
        data = self.server.data
        body = self.rfile.read(int(self.headers["Content-Length"])).decode()
        self.server.requests.append((self.path, dict(self.headers), body))
        if "osv_status" in data:
            return self.answer("no", data["osv_status"])
        if "osv_raw" in data:
            self.wfile.write(data["osv_raw"])
            self.close_connection = True
            return None
        if data.get("osv_silent"):
            self.server.stop.wait(30)
            self.close_connection = True
            return None
        if "osv_body" in data:
            return self.answer(data["osv_body"])
        if "osv_second" in data and len(self.server.requests) > 1:
            return self.answer(data["osv_second"])
        results = []
        for query in json.loads(body)["queries"]:
            key = f"{query['package']['name']} {query['version']}"
            ids = data["osv"].get(key, [])
            if data.get("paged") and ids:
                # one advisory on each page
                page = int(query.get("page_token", PAGE_TOKEN[:-1] + "0").split()[1])
                result = {"vulns": [{"id": ids[page]}]}
                if page + 1 < len(ids):
                    result["next_page_token"] = f"page {page + 1}"
                results.append(result)
            else:
                results.append({"vulns": [{"id": i} for i in ids]} if ids else {})
        return self.answer({"results": results})

    def do_GET(self):
        data = self.server.data
        self.server.requests.append((self.path, dict(self.headers), ""))
        if self.path.startswith("/osv/v1/vulns/"):
            info = data["vulns"].get(self.path.rpartition("/")[2])
        elif self.path == "/moved":
            info = metadata("1.2", "9.9")
        else:
            info = data["maven"].get(self.path)
        if isinstance(info, int):
            return self.answer("no", info)
        if isinstance(info, tuple):
            return self.redirect(*info)
        return self.answer(info) if info else self.answer("not found", 404)


class DependencyCheckTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        (self.root / "debian").mkdir()
        (self.root / "maven/one").mkdir(parents=True)
        (self.root / "jar").mkdir()
        self.write_jar("one-1.2.jar")
        self.write_jar("two-2.0.jar", **{"org.inner:shaded": "0.9"})
        self.write_json("debian/java-dependencies.json", {"dependencies": {
            "one-1.2.jar": {"coordinate": "org.one:one:1.2", "paths": ["jar/one-1.2.jar"]},
            "two-2.0.jar": {"coordinate": "org.two:two:2.0", "paths": ["jar/two-2.0.jar"]}}})
        self.write_pom("<dependency><groupId>org.one</groupId><artifactId>one</artifactId>"
                       "<version>${one.version}</version></dependency>")
        self.exceptions = {}

        self.server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Service)
        self.server.requests = []
        self.server.stop = threading.Event()
        self.server.redirect_ended = threading.Event()
        self.server.whole_body = False
        self.server.data = {
            "osv": {f"{CONTROL} 2.14.1": ["GHSA-control"]},
            "vulns": {i: {"id": i, "aliases": [f"CVE-{i}"], "summary": f"text of\n{i}",
                          "database_specific": {"severity": "HIGH"},
                          "affected": [{"package": {"name": "org.inner:shaded"},
                                        "ranges": [{"events": [{"introduced": "0"}, {"fixed": "0.10"}]},
                                                   {"events": [{"fixed": "0.9.1"}]}]},
                                       {"package": {"name": "org.other:other"},
                                        "ranges": [{"events": [{"fixed": "77"}]}]}]}
                      for i in ("GHSA-1", "GHSA-2", "GHSA-control")},
            "maven": {"/maven/org/one/one/maven-metadata.xml": metadata("1.1", "1.2"),
                      "/maven/org/two/two/maven-metadata.xml": metadata("2.0")}}
        thread = threading.Thread(target=self.server.serve_forever, args=(0.01,))
        thread.start()
        self.addCleanup(thread.join)
        self.addCleanup(self.server.server_close)
        self.addCleanup(self.server.shutdown)
        self.addCleanup(self.server.stop.set)

    def write_json(self, name, data):
        (self.root / name).write_text(json.dumps(data), encoding="utf-8")

    def write_pom(self, dependencies):
        (self.root / "maven/one/pom.xml").write_text(
            '<project xmlns="http://maven.apache.org/POM/4.0.0"><properties><one.version>1.2</one.version></properties>'
            f"<dependencies>{dependencies}</dependencies></project>", encoding="utf-8")

    def write_jar(self, name, **libraries):
        with zipfile.ZipFile(self.root / "jar" / name, "w") as jar:
            jar.writestr("org/A.class", b"")
            for coordinate, version in libraries.items():
                group, artifact = coordinate.split(":")
                jar.writestr(f"META-INF/maven/{group}/{artifact}/pom.properties",
                             f"#comment=1\ngroupId={group}\nartifactId={artifact}\nversion={version}\n")

    def set_versions(self, *versions):
        self.server.data["maven"]["/maven/org/one/one/maven-metadata.xml"] = metadata(*versions)

    def check(self, status, *texts, url=None, absent=(), timeout=10):
        self.write_json("exceptions.json", self.exceptions)
        url = url or f"http://127.0.0.1:{self.server.server_port}"
        result = subprocess.run(
            [sys.executable, "-I", str(SCRIPT), "--root", str(self.root), "--exceptions",
             str(self.root / "exceptions.json"), "--osv-url", f"{url}/osv", "--maven-url", f"{url}/maven",
             "--timeout", str(timeout)], capture_output=True, text=True, timeout=60)
        output = result.stdout + result.stderr
        self.assertEqual(status, result.returncode, output)
        self.assertNotIn("Traceback", output)
        for text in texts:
            self.assertIn(text, output)
        for text in absent:
            self.assertNotIn(text, output)
        return output

    def test_clean(self):
        output = self.check(0, "3 shipped libraries, 1 compared with Maven Central, 0 of them")
        self.assertEqual(1, len(output.splitlines()), output)
        # only public coordinates are sent
        path, headers, body = self.server.requests[0]
        self.assertEqual("/osv/v1/querybatch", path)
        self.assertEqual("java-dependency-check", headers["User-Agent"])
        self.assertEqual({(CONTROL, "2.14.1"), ("org.one:one", "1.2"), ("org.two:two", "2.0"),
                          ("org.inner:shaded", "0.9")},
                         {(i["package"]["name"], i["version"]) for i in json.loads(body)["queries"]})

    def test_advisory(self):
        # for a library inside of a jar; the advisory of the control query is not reported
        self.server.data["osv"]["org.inner:shaded 0.9"] = ["GHSA-1"]
        self.check(1, "ADVISORY: org.inner:shaded 0.9: GHSA-1 CVE-GHSA-1 (HIGH), fixed in 0.9.1, 0.10: text of GHSA-1",
                   "in: two-2.0.jar", absent=("77", "GHSA-control"))

    def test_advisory_pages(self):
        self.server.data["osv"]["org.one:one 1.2"] = ["GHSA-1", "GHSA-2"]
        self.server.data["paged"] = True
        self.check(1, "GHSA-1 CVE", "GHSA-2 CVE")

    def test_withdrawn_advisory(self):
        self.server.data["osv"]["org.one:one 1.2"] = ["GHSA-1"]
        self.server.data["vulns"]["GHSA-1"]["withdrawn"] = "2026-01-01T00:00:00Z"
        self.check(0, absent=("GHSA-1",))

    def test_accepted_advisory(self):
        self.server.data["osv"]["org.one:one 1.2"] = ["GHSA-1"]
        entry = {"id": "GHSA-1", "coordinate": "org.one:one", "version": "1.2", "reason": "the class is not used"}
        for i in ("GHSA-1", "CVE-GHSA-1"):
            with self.subTest(id=i):
                self.exceptions = {"advisories": [entry | {"id": i}]}
                self.check(0, "accepted: org.one:one 1.2: GHSA-1", "reason: the class is not used",
                           absent=("ADVISORY", "unused"))
        # not for another advisory, library or version
        for change in ({"id": "GHSA-2"}, {"coordinate": "org.two:two"}, {"version": "1.1"}):
            with self.subTest(change=change):
                self.exceptions = {"advisories": [entry | change]}
                self.check(1, "ADVISORY: org.one:one 1.2: GHSA-1", "unused exception: ")

    def test_newer_version(self):
        for versions, newest in (
                (("1.2", "1.10", "1.9"), "1.10"),
                (("1.2", "1.2.1", "1.3-rc1", "1.3.0-M2", "2.0-alpha", "2.0.0-beta.3", "2-SNAPSHOT",
                  "1.3-jre"), "1.2.1"),
                (("0.9", "1.2", "1.2-rc3"), None), (("1.1", "1.2"), None)):
            with self.subTest(versions=versions):
                self.set_versions(*versions)
                if newest:
                    self.check(0, f"newer: org.one:one 1.2 -> {newest}\n")
                else:
                    self.check(0, absent=("newer",))

    def test_kept_version(self):
        self.set_versions("1.2", "2.0")
        entry = {"coordinate": "org.one:one", "version": "1.2", "reason": "2.0 needs a change of our classes"}
        self.exceptions = {"kept": [entry]}
        self.check(0, "kept: org.one:one 1.2: 2.0 needs a change of our classes", absent=("newer", "unused"))
        # the decision is for one version
        self.exceptions = {"kept": [entry | {"version": "1.1"}]}
        self.check(0, "newer: org.one:one 1.2 -> 2.0", "unused exception: ", "1.1")

    def test_direct(self):
        self.server.data["maven"]["/maven/org/two/two/maven-metadata.xml"] = metadata("2.0", "2.1")
        self.check(0, absent=("newer",))
        self.exceptions = {"direct": ["org.two:two"]}
        self.check(0, "2 compared", "newer: org.two:two 2.0 -> 2.1")
        self.exceptions = {"direct": ["org.two:three"]}
        self.check(2, "does not ship org.two:three")

    def test_version_of_bom(self):
        # a pom's dependency without a version is compared with the shipped version
        self.write_pom("<dependency><groupId>org.one</groupId><artifactId>one</artifactId></dependency>")
        self.set_versions("1.2", "1.3")
        self.check(0, "newer: org.one:one 1.2 -> 1.3")

    def test_library_that_is_not_shipped(self):
        # a BOM is only used for the build; without a version there is nothing to compare
        for version, texts in (("<version>1.0</version>", ("1 compared", "1 of them", "newer: org.bom:bom 1.0 -> 1.1")),
                               ("", ("0 compared", "0 of them", "not compared: org.bom:bom"))):
            with self.subTest(version=version):
                self.write_pom("<dependency><groupId>org.bom</groupId><artifactId>bom</artifactId>"
                               f"{version}</dependency>")
                self.server.data["maven"]["/maven/org/bom/bom/maven-metadata.xml"] = metadata("1.0", "1.1")
                self.check(0, *texts)

    def test_unknown_library(self):
        del self.server.data["maven"]["/maven/org/one/one/maven-metadata.xml"]
        self.check(1, "UNKNOWN: org.one:one is not on Maven Central")

    def test_unreachable(self):
        with socket.socket() as sock:
            # a bound port that does not listen refuses each connection
            sock.bind(("127.0.0.1", 0))
            self.check(69, "unavailable: ", "/osv/v1/querybatch", "/maven/org/one/one",
                       url=f"http://127.0.0.1:{sock.getsockname()[1]}")

    def test_time_limit(self):
        self.server.data["osv_silent"] = True
        self.check(69, "unavailable: ", "timed out", timeout=0.5)

    def test_redirect(self):
        path = "/maven/org/one/one/maven-metadata.xml"
        port = self.server.server_port
        for target, status, text in (("/moved", 0, "newer: org.one:one 1.2 -> 9.9"),
                                     (f"http://localhost:{port}/moved", 69, "a redirect to another service"),
                                     (f"https://127.0.0.1:{port}/moved", 69, "a redirect to another service"),
                                     ("http://127.0.0.1:1/moved", 69, "a redirect to another service")):
            with self.subTest(target=target):
                self.server.requests.clear()
                self.server.redirect_ended.clear()
                self.server.data["maven"][path] = (target,)
                self.check(status, text)
                self.assertEqual(status == 0, "/moved" in [i[0] for i in self.server.requests])
                self.assertTrue(self.server.redirect_ended.wait(30))
                self.assertFalse(self.server.whole_body, "the body of the redirect was read")

    def test_details_not_available(self):
        # an advisory that the service names stays one without its details, and the others are reported
        self.server.data["osv"] |= {"org.inner:shaded 0.9": ["GHSA-9"], "org.one:one 1.2": ["GHSA-1"]}
        entry = {"id": "GHSA-9", "coordinate": "org.inner:shaded", "version": "0.9", "reason": "not used"}
        for info in (None, 503, "<html>", {"id": "GHSA-9", "affected": [7]}, {"id": "GHSA-9", "aliases": 7},
                     {"id": "GHSA-9", "database_specific": 7},
                     *({"affected": [{"package": {"name": "org.inner:shaded"}, "ranges": [{"events": [{"fixed": i}]}]}]}
                       for i in ("1" * 101, "1" * 5000, 7, None))):
            with self.subTest(info=str(info)[:80]):
                self.server.data["vulns"]["GHSA-9"] = info
                self.exceptions = {}
                self.check(1, "ADVISORY: org.inner:shaded 0.9: GHSA-9 (unknown), fixed in no known version: its det",
                           "ADVISORY: org.one:one 1.2: GHSA-1", "unavailable: ")
                self.exceptions = {"advisories": [entry]}
                self.check(1, "accepted: org.inner:shaded 0.9: GHSA-9", "ADVISORY: org.one:one 1.2: GHSA-1")
        # with nothing else the missing answer decides, and an entry with another name is not called unused
        self.server.data["vulns"]["GHSA-9"] = 503
        del self.server.data["osv"]["org.one:one 1.2"]
        self.exceptions = {"advisories": [entry, entry | {"id": "CVE-9"}]}
        self.check(69, "accepted: ", "unavailable: ", absent=("ADVISORY", "unused"))

    def test_wrong_part_of_an_answer(self):
        # the rest of the answer is used
        control, one = {"vulns": [{"id": "GHSA-control"}]}, {"vulns": [{"id": "GHSA-1"}]}
        for wrong in ({"vulns": [{}]}, {"vulns": [{"id": 7}]}, {"vulns": ["GHSA-1"]}, {"vulns": 7}, 7, [7]):
            with self.subTest(wrong=wrong):
                self.server.data["osv_body"] = {"results": [control, wrong, one, {}]}
                self.check(1, "ADVISORY: org.one:one 1.2: GHSA-1", "unavailable: ",
                           "a wrong answer for org.inner:shaded")
                self.server.data["osv_body"] = {"results": [control, wrong, {}, {}]}
                self.check(69, "a wrong answer for org.inner:shaded", absent=("ADVISORY", "has known ones"))
        self.server.data["osv_body"] = {"results": [control, {}, {"vulns": [{}, *one["vulns"]]}, {}]}
        self.check(1, "ADVISORY: org.one:one 1.2: GHSA-1", "a wrong answer for org.one:one")

    def test_later_answer_not_available(self):
        # what the first page has named is reported
        self.server.data["osv"]["org.one:one 1.2"] = ["GHSA-1", "GHSA-2"]
        self.server.data |= {"paged": True, "osv_second": "<html>"}
        self.check(1, "ADVISORY: org.one:one 1.2: GHSA-1", "unavailable: ", absent=("GHSA-2",))

    def test_text_of_the_service(self):
        # it stays on its line and has no control characters
        self.server.data["osv"]["org.one:one 1.2"] = ["GHSA-1"]
        self.server.data["vulns"]["GHSA-1"] |= {
            "aliases": ["CVE\n1"], "database_specific": {"severity": "HIGH\naccepted: x"},
            "summary": "a\x1b[31mb\x00\u202e\u2028c " + "d" * 1000}
        output = self.check(1, "ADVISORY: org.one:one 1.2: GHSA-1 CVE 1 (HIGH accepted: x), fixed in", ": a[31mb c dd")
        self.assertEqual(3, len(output.splitlines()), output)
        self.assertLess(max(map(len, output.splitlines())), 300)
        self.assertEqual("", "".join(i for i in output if i != "\n" and not i.isprintable()))

    def test_wrong_answers(self):
        good = dict(self.server.data)
        head = b"HTTP/1.1 200 OK\r\n"
        results = [{}, {}, {}, {}]
        for change in ({"osv_raw": b"garbage\r\n\r\n"}, {"osv_raw": head + b"Content-Length: 100\r\n\r\n{}"},
                       {"osv_raw": head + b"Transfer-Encoding: chunked\r\n\r\n5\r\n{}"},
                       {"osv_body": "[" * 100000},
                       {"osv_body": {"results": [{"vulns": [{}]}, *results[1:]]}},
                       {"osv_body": {"results": [{"vulns": [{"id": 7}]}, *results[1:]]}},
                       {"osv_body": {"results": [{"vulns": 7}, *results[1:]]}},
                       {"osv_body": {"results": [{"vulns": ["GHSA-1"]}, *results[1:]]}},
                       {"osv_body": {"results": [7, *results[1:]]}},
                       {"maven": dict.fromkeys(good["maven"], "<?xml version='1.0' encoding='none'?><a/>")},
                       {"maven": dict.fromkeys(good["maven"], metadata("1" * 5000))},
                       {"osv_status": 503}, {"osv_status": 404}, {"osv_body": "<html>"}, {"osv_body": "[]"},
                       {"osv_body": '{"results": []}'}, {"osv": {}}, {"maven": dict.fromkeys(good["maven"], 502)},
                       {"maven": dict.fromkeys(good["maven"], "<html>")},
                       {"maven": dict.fromkeys(good["maven"], metadata("2-rc1"))},
                       {"maven": dict.fromkeys(good["maven"], "<!DOCTYPE a>" + metadata("9"))}):
            with self.subTest(change=change):
                self.server.data = good | change
                self.check(69, "unavailable: ", absent=("newer",))

    def test_advisory_with_unavailable_service(self):
        # the advisory decides
        self.server.data["osv"]["org.one:one 1.2"] = ["GHSA-1"]
        self.server.data["maven"]["/maven/org/one/one/maven-metadata.xml"] = 503
        self.check(1, "ADVISORY: org.one:one", "unavailable: ")

    def test_unused_exception_not_listed_without_an_answer(self):
        self.exceptions = {"advisories": [
            {"id": "GHSA-1", "coordinate": "org.one:one", "version": "1.2", "reason": "text"}]}
        self.server.data["osv_status"] = 500
        self.check(69, absent=("unused",))

    def test_wrong_files(self):
        for exceptions in ({"advisory": []}, {"kept": [{"coordinate": "org.one:one", "version": "1.2"}]},
                           {"advisories": [{"id": "GHSA-1", "coordinate": "org.one:one", "version": "1.2",
                                            "reason": " "}]}):
            with self.subTest(exceptions=exceptions):
                self.exceptions = exceptions
                self.check(2, "error: ")
        self.exceptions = {}
        self.write_pom("<dependency><groupId>org.one</groupId><artifactId>one</artifactId>"
                       "<version>${none}</version></dependency>")
        self.check(2, "cannot read the dependency org.one:one:${none}")
        self.write_pom("")
        (self.root / "jar/one-1.2.jar").write_bytes(b"text")
        self.check(2, "one-1.2.jar")
        self.write_json("debian/java-dependencies.json", {})
        self.check(2, "has no dependencies")
        self.assertEqual([], self.server.requests)

    def test_files_of_the_module(self):
        # the module's own files can be read; the service knows no library, so that each one is unknown
        self.server.data["maven"] = {}
        result = subprocess.run(
            [sys.executable, "-I", str(SCRIPT), "--osv-url", f"http://127.0.0.1:{self.server.server_port}/osv",
             "--maven-url", f"http://127.0.0.1:{self.server.server_port}/maven"],
            capture_output=True, text=True, timeout=60)
        self.assertEqual(1, result.returncode, result.stdout + result.stderr)
        self.assertIn("UNKNOWN: org.apache.kafka:kafka-clients", result.stdout)
        self.assertEqual("", result.stderr)


if __name__ == "__main__":
    unittest.main()

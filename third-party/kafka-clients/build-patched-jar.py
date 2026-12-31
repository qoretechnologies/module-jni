#!/usr/bin/env python3
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Builds kafka-clients-4.3.2-qore1.jar reproducibly.

The patched jar is the Apache Kafka client 4.3.2 release jar from Maven Central with the classes of the source files
that the patch in this directory changes replaced by the ones compiled with the patch.  The same files are also
compiled without the patch, against the release jar and with --release 11 -g as in the upstream build, and every class
must then be equal to the one in the release jar: this proves that the compiler makes the same code as the one of the
release (JDK 25 does), and that a replaced class has no other change than the patch.  All other members are copied with
their upstream compressed bytes; the replaced and added members are stored uncompressed, so the jar does not depend on
the zlib that makes it.

Usage: build-patched-jar.py --work DIR [--cache DIR] [--output JAR] [--javac JAVAC]
"""

import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import zipfile

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))

from patched_jar import ZipWriter, fetch, sha256  # noqa: E402

PATCH = HERE / "kafka-clients-4.3.2-qore.patch"
JAR_DIR = HERE.parent.parent / "qlib/KafkaDataProvider/jar"
DEFAULT_OUTPUT = JAR_DIR / "kafka-clients-4.3.2-qore1.jar"
MAVEN = "https://repo.maven.apache.org/maven2/"

INPUTS = {
    "source": ("kafka-clients-4.3.2-sources.jar",
               MAVEN + "org/apache/kafka/kafka-clients/4.3.2/kafka-clients-4.3.2-sources.jar",
               "167b14e51aa30c52e83815af859c4c4290b1b8d051cfb3d3ad720dfb0aeac419"),
    "jar": ("kafka-clients-4.3.2.jar",
            MAVEN + "org/apache/kafka/kafka-clients/4.3.2/kafka-clients-4.3.2.jar",
            "edaf0818414a61a98d1d2e58d6966be8c9f780cef6ded2ffbab10dd841b2bfb8"),
    "slf4j": ("slf4j-api-2.0.20.jar",
              MAVEN + "org/slf4j/slf4j-api/2.0.20/slf4j-api-2.0.20.jar",
              "7e1446499b359675d8aabe6af2de86b85e72ae8a2a932c0b40d0e5ba57097439"),
}

NOTICE_NAME = "META-INF/QORE-MODIFICATIONS.txt"
NOTICE = """This archive is a modified version of the Apache Kafka client 4.3.2 release jar
(org.apache.kafka:kafka-clients:4.3.2), made available under the Apache License, Version 2.0 (see META-INF/LICENSE
or LICENSE and NOTICE).

Modified by Qore Technologies, s.r.o. (2026): the source files that the patch
third-party/kafka-clients/kafka-clients-4.3.2-qore.patch of the Qore jni module
(https://github.com/qoretechnologies/module-jni) changes are compiled from the upstream 4.3.2 source with that patch:
the size of a record, of the records of a poll and of a response is limited.  All other members are unchanged.  The
source code of this version is the upstream source with that patch; see third-party/kafka-clients/README.md in the
module's source.
"""


def patched_files():
    """Returns the source files that the patch changes, and the ones that it adds"""
    changed, added = [], []
    old = None
    for line in PATCH.read_text(encoding="utf-8").splitlines():
        m = re.match(r"(---|\+\+\+) [ab]/(\S+\.java)$", line)
        if m and m[1] == "---":
            old = m[2]
        elif m and old == m[2]:
            old = None
            changed.append(m[2])
        elif line.startswith("@@ -0,0 "):
            added.append(changed.pop())
    return changed, added


def compile_files(javac, root, files, classpath, classes):
    classes.mkdir()
    # options of the environment must not change the result
    env = {k: v for k, v in os.environ.items() if k not in ("JAVA_TOOL_OPTIONS", "JDK_JAVAC_OPTIONS", "CLASSPATH")}
    subprocess.run([javac, "--release", "11", "-g", "-proc:none", "-nowarn", "-encoding", "UTF-8", "-implicit:none",
                    "-d", str(classes), "-cp", classpath] + files, cwd=root, env=env, check=True)
    return {p.relative_to(classes).as_posix(): p.read_bytes() for p in classes.rglob("*.class")}


def outer_class(name):
    return name[:-len(".class")].split("$")[0]


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--work", required=True, type=Path, help="an empty or new scratch directory")
    ap.add_argument("--cache", type=Path, help="directory of the downloaded inputs (default: WORK/cache)")
    ap.add_argument("--output", type=Path, default=DEFAULT_OUTPUT)
    ap.add_argument("--javac", default="javac", help="the Java compiler (JDK 25)")
    args = ap.parse_args()

    work = args.work.resolve()
    work.mkdir(parents=True, exist_ok=True)
    if any(p.name != "cache" for p in work.iterdir()):
        raise SystemExit(f"{work} is not empty")
    cache = (args.cache or work / "cache").resolve()
    cache.mkdir(parents=True, exist_ok=True)
    source, release, slf4j = (fetch(INPUTS[key], cache) for key in ("source", "jar", "slf4j"))
    classpath = os.pathsep.join((str(release), str(slf4j)))

    changed_files, added_files = patched_files()
    trees = {}
    for kind in ("upstream", "patched"):
        root = work / kind
        with zipfile.ZipFile(source) as z:
            z.extractall(root, members=changed_files)
        files = changed_files
        if kind == "patched":
            subprocess.run(["patch", "-p1", "--batch", "--forward", "-d", str(root), "-i", str(PATCH)], check=True)
            files = changed_files + added_files
        trees[kind] = compile_files(args.javac, root, files, classpath, work / (kind + "-classes"))
    upstream, patched = trees["upstream"], trees["patched"]
    if set(upstream) - set(patched):
        raise SystemExit("the patch removes classes: " + ", ".join(sorted(set(upstream) - set(patched))))
    changed = {n for n in upstream if upstream[n] != patched[n]}
    added = sorted(set(patched) - set(upstream))
    if not changed:
        raise SystemExit("the patch changes no class")

    out_tmp = work / "patched.jar"
    with zipfile.ZipFile(release) as zin, open(release, "rb") as src, open(out_tmp, "wb") as out:
        names = set(zin.namelist())
        differ = sorted(n for n in upstream if n not in names or zin.read(n) != upstream[n])
        if differ:
            raise SystemExit("the compiler does not make the classes of the release jar: " + ", ".join(differ))
        outer = {outer_class(n) for n in upstream}
        missing = sorted(n for n in names if n.endswith(".class") and outer_class(n) in outer and n not in upstream)
        if missing or set(added) & names:
            raise SystemExit("the release jar does not match the source: " + ", ".join(missing or added))
        zw = ZipWriter(out)

        def store(name, model, data):
            info = zipfile.ZipInfo(name, model.date_time)
            info.create_system, info.create_version = model.create_system, model.create_version
            info.extract_version, info.external_attr = model.extract_version, model.external_attr
            zw.store(info, data)

        for info in zin.infolist():
            name = info.filename
            if name in changed:
                zw.store(info, patched[name])
            else:
                zw.copy(info, src)
            if name == "META-INF/MANIFEST.MF":
                manifest = info
                store(NOTICE_NAME, info, NOTICE.encode("utf-8"))
        # the classes that only the patched source has
        for name in added:
            store(name, manifest, patched[name])
        zw.close()

    # the archive is read back: every member must be readable and have its CRC
    with zipfile.ZipFile(out_tmp) as z:
        bad = z.testzip()
        if bad:
            raise SystemExit(f"{bad}: CRC error in the output")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(out_tmp, args.output)
    print("replaced: " + ", ".join(sorted(changed)))
    print("added: " + ", ".join(added))
    print(f"{sha256(args.output)}  {args.output}")


if __name__ == "__main__":
    main()

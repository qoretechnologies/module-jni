#!/usr/bin/env python3
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Builds org.eclipse.paho.mqttv5.client-1.2.5-qore1.jar reproducibly.

The patched jar is the Eclipse Paho MQTTv5 client 1.2.5 release jar from Maven Central with the classes that the patch
in this directory changes replaced by the ones compiled from the upstream v1.2.5 source with the patch.  The upstream
source is compiled with and without the patch, with ECJ 3.21.0, the compiler of the upstream release build (Tycho
1.7.0), with -1.8 -g as in that build; the classes whose bytes differ are replaced, and the classes that only the
patched source has are added.  All other members are copied with their upstream compressed bytes; the replaced and
added members and the changed metadata are stored uncompressed, so the jar does not depend on the zlib that makes it.
The Eclipse signature (which no longer verifies) is removed, and the bundle version gets the qore1 qualifier.

Usage: build-patched-jar.py --work DIR [--cache DIR] [--output JAR] [--java JAVA]
"""

import argparse
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tarfile
import zipfile

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))

from patched_jar import ZipWriter, fetch, sha256  # noqa: E402

PATCH = HERE / "paho-1.2.5-qore.patch"
DEFAULT_OUTPUT = HERE.parent.parent / "qlib/MqttDataProvider/jar/org.eclipse.paho.mqttv5.client-1.2.5-qore1.jar"

# upstream tag v1.2.5 is commit 570ed6eeaba81b0865821fed6de0d36142fedfde
INPUTS = {
    "source": ("paho-mqtt-java-1.2.5.tar.gz",
               "https://codeload.github.com/eclipse-paho/paho.mqtt.java/tar.gz/"
               "570ed6eeaba81b0865821fed6de0d36142fedfde",
               "751bf17c0ba37f5963deab4c5dc47707e6e0c57476a5bfa331f9b075a682c402"),
    "jar": ("org.eclipse.paho.mqttv5.client-1.2.5.jar",
            "https://repo.maven.apache.org/maven2/org/eclipse/paho/org.eclipse.paho.mqttv5.client/1.2.5/"
            "org.eclipse.paho.mqttv5.client-1.2.5.jar",
            "d71fe7fcd63dbeb5241b415c25af621acc55fc5e6ec65c036115d16a8e790188"),
    "ecj": ("ecj-3.21.0.jar",
            "https://repo.maven.apache.org/maven2/org/eclipse/jdt/ecj/3.21.0/ecj-3.21.0.jar",
            "9082211f48782750093f07822d1ae481e8ece250449578f372334da626ccdead"),
}

MODULE = "org.eclipse.paho.mqttv5.client"
VERSION = "1.2.5.qore1"
SIGNATURE_FILES = ("META-INF/ECLIPSE_.SF", "META-INF/ECLIPSE_.RSA")
NOTICE_NAME = "META-INF/QORE-MODIFICATIONS.txt"
NOTICE = """This archive is a modified version of the Eclipse Paho MQTTv5 client 1.2.5 release jar
(org.eclipse.paho:org.eclipse.paho.mqttv5.client:1.2.5), made available under the Eclipse Public License
v2.0 and the Eclipse Distribution License v1.0 (see about.html).

Modified by Qore Technologies, s.r.o. (2026): the classes that the patch
third-party/paho-mqttv5-client/paho-1.2.5-qore.patch of the Qore jni module
(https://github.com/qoretechnologies/module-jni) changes are compiled from the upstream v1.2.5 source
(commit 570ed6eeaba81b0865821fed6de0d36142fedfde) with that patch: a connect that starts while the callback
thread of the earlier connection is still finishing a callback starts a new callback thread, a message is
acknowledged only on its own connection, an acknowledgment (automatic or manual) is made only while the
client is connected, and Paho's connect thread is named when it is created.  The Eclipse signature was
removed.  All other members are unchanged.  The source code of this version is the upstream source with that
patch; see third-party/paho-mqttv5-client/README.md in the module's source.
"""


def manifest(data):
    """Returns the main section of the manifest with the bundle version changed; per-entry digests are removed"""
    text = data.decode("utf-8")
    main = text.split("\r\n\r\n", 1)[0]
    main, n = re.subn(r"^Bundle-Version: .*$", "Bundle-Version: " + VERSION, main, flags=re.M)
    if n != 1:
        raise SystemExit("the upstream manifest has no Bundle-Version")
    return (main + "\r\n\r\n").encode("utf-8")


def compile_tree(java, ecj, root, classes, argfile):
    sources = sorted(str(p) for p in (root / MODULE / "src/main/java").rglob("*.java"))
    argfile.write_text("\n".join(sources) + "\n")
    subprocess.run([java, "-jar", str(ecj), "-1.8", "-g", "-nowarn", "-encoding", "UTF-8", "-d", str(classes),
                    "@" + str(argfile)], check=True)
    return {p.relative_to(classes).as_posix(): p.read_bytes() for p in classes.rglob("*.class")}


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--work", required=True, type=Path, help="an empty or new scratch directory")
    ap.add_argument("--cache", type=Path, help="directory of the downloaded inputs (default: WORK/cache)")
    ap.add_argument("--output", type=Path, default=DEFAULT_OUTPUT)
    ap.add_argument("--java", default="java", help="the java launcher that runs ECJ (Java 8 or later)")
    args = ap.parse_args()

    work = args.work.resolve()
    work.mkdir(parents=True, exist_ok=True)
    if any(p.name != "cache" for p in work.iterdir()):
        raise SystemExit(f"{work} is not empty")
    cache = (args.cache or work / "cache").resolve()
    cache.mkdir(parents=True, exist_ok=True)
    source = fetch(INPUTS["source"], cache)
    upstream_jar = fetch(INPUTS["jar"], cache)
    ecj = fetch(INPUTS["ecj"], cache)

    trees = {}
    for kind in ("upstream", "patched"):
        root = work / kind
        with tarfile.open(source) as t:
            t.extractall(root, filter="data")
        (top,) = list(root.iterdir())
        if kind == "patched":
            subprocess.run(["patch", "-p1", "--batch", "--forward", "-d", str(top), "-i", str(PATCH)], check=True)
        trees[kind] = compile_tree(args.java, ecj, top, work / (kind + "-classes"), work / (kind + "-sources.txt"))
    upstream, patched = trees["upstream"], trees["patched"]
    if set(upstream) - set(patched):
        raise SystemExit("the patch removes classes: " + ", ".join(sorted(set(upstream) - set(patched))))
    changed = {n for n in upstream if upstream[n] != patched[n]}
    added = sorted(set(patched) - set(upstream))
    if not changed:
        raise SystemExit("the patch changes no class")

    out_tmp = work / "patched.jar"
    with zipfile.ZipFile(upstream_jar) as zin, open(upstream_jar, "rb") as src, open(out_tmp, "wb") as out:
        names = set(zin.namelist())
        missing = (changed - names) | (set(added) & names)
        if missing:
            raise SystemExit("the release jar does not match the source: " + ", ".join(sorted(missing)))
        zw = ZipWriter(out)
        for info in zin.infolist():
            name = info.filename
            if name in SIGNATURE_FILES:
                continue
            if name == "META-INF/MANIFEST.MF":
                zw.store(info, manifest(zin.read(name)))
                notice = zipfile.ZipInfo(NOTICE_NAME, info.date_time)
                notice.create_system, notice.create_version = info.create_system, info.create_version
                notice.extract_version, notice.external_attr = info.extract_version, info.external_attr
                zw.store(notice, NOTICE.encode("utf-8"))
            elif name in changed:
                zw.store(info, patched[name])
                # the classes that only the patched source has follow the changed class of the same outer class
                outer = name[:-len(".class")].split("$")[0]
                for extra in [a for a in added if a[:-len(".class")].split("$")[0] == outer]:
                    added.remove(extra)
                    new = zipfile.ZipInfo(extra, info.date_time)
                    new.create_system, new.create_version = info.create_system, info.create_version
                    new.extract_version, new.external_attr = info.extract_version, info.external_attr
                    zw.store(new, patched[extra])
            else:
                zw.copy(info, src)
        if added:
            raise SystemExit("added classes without a changed outer class: " + ", ".join(added))
        zw.close()

    # the archive is read back: every member must be readable and have its CRC
    with zipfile.ZipFile(out_tmp) as z:
        bad = z.testzip()
        if bad:
            raise SystemExit(f"{bad}: CRC error in the output")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(out_tmp, args.output)
    print("changed: " + ", ".join(sorted(changed)))
    print(f"{sha256(args.output)}  {args.output}")


if __name__ == "__main__":
    main()

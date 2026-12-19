#!/usr/bin/env python3
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Builds org.eclipse.paho.mqttv5.client-1.2.5-qore1.jar reproducibly.

The patched jar is the Eclipse Paho MQTTv5 client 1.2.5 release jar from Maven Central with the classes of
CommsCallback replaced by the ones compiled from the upstream v1.2.5 source with the patch in this directory.  All
other members keep their upstream bytes; the Eclipse signature (which no longer verifies) is removed, and the
bundle version gets the qore1 qualifier.  The classes are compiled with ECJ 3.21.0, the compiler of the upstream
release build (Tycho 1.7.0), with -1.8 -g as in that build.

Usage: build-patched-jar.py --work DIR [--cache DIR] [--output JAR] [--java JAVA]
"""

import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tarfile
import urllib.request
import zipfile

HERE = Path(__file__).resolve().parent
PATCH = HERE / "paho-1.2.5-commscallback-restart.patch"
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
PATCHED_CLASS = "org/eclipse/paho/mqttv5/client/internal/CommsCallback"
VERSION = "1.2.5.qore1"
SIGNATURE_FILES = ("META-INF/ECLIPSE_.SF", "META-INF/ECLIPSE_.RSA")
NOTICE_NAME = "META-INF/QORE-MODIFICATIONS.txt"
NOTICE = """This archive is a modified version of the Eclipse Paho MQTTv5 client 1.2.5 release jar
(org.eclipse.paho:org.eclipse.paho.mqttv5.client:1.2.5), made available under the Eclipse Public License
v2.0 and the Eclipse Distribution License v1.0 (see about.html).

Modified by Qore Technologies, s.r.o. (2026): the classes of
org.eclipse.paho.mqttv5.client.internal.CommsCallback are compiled from the upstream v1.2.5 source
(commit 570ed6eeaba81b0865821fed6de0d36142fedfde) with the patch
third-party/paho-mqttv5-client/paho-1.2.5-commscallback-restart.patch of the Qore jni module
(https://github.com/qoretechnologies/module-jni), which starts a new callback thread when a connect starts while the
callback thread of the earlier connection is still finishing a callback.  The Eclipse signature was removed.
All other members are unchanged.  The source code of this version is the upstream source with that patch; see
third-party/paho-mqttv5-client/README.md in the module's source.
"""


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def fetch(key, cache):
    name, url, digest = INPUTS[key]
    path = cache / name
    if not path.exists():
        tmp = cache / (name + ".part")
        with urllib.request.urlopen(url) as r, open(tmp, "wb") as f:
            shutil.copyfileobj(r, f)
        tmp.replace(path)
    actual = sha256(path)
    if actual != digest:
        raise SystemExit(f"{path}: sha256 {actual} does not match the pinned {digest}")
    return path


def manifest(data):
    """Returns the main section of the manifest with the bundle version changed; per-entry digests are removed"""
    text = data.decode("utf-8")
    main = text.split("\r\n\r\n", 1)[0]
    main, n = re.subn(r"^Bundle-Version: .*$", "Bundle-Version: " + VERSION, main, flags=re.M)
    if n != 1:
        raise SystemExit("the upstream manifest has no Bundle-Version")
    return (main + "\r\n\r\n").encode("utf-8")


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
    source = fetch("source", cache)
    upstream_jar = fetch("jar", cache)
    ecj = fetch("ecj", cache)

    src = work / "src"
    with tarfile.open(source) as t:
        t.extractall(src, filter="data")
    (top,) = list(src.iterdir())
    subprocess.run(["patch", "-p1", "--batch", "--forward", "-d", str(top), "-i", str(PATCH)], check=True)

    java_root = top / MODULE / "src/main/java"
    sources = sorted(str(p) for p in java_root.rglob("*.java"))
    classes = work / "classes"
    argfile = work / "sources.txt"
    argfile.write_text("\n".join(sources) + "\n")
    subprocess.run([args.java, "-jar", str(ecj), "-1.8", "-g", "-nowarn", "-encoding", "UTF-8", "-d", str(classes),
                    "@" + str(argfile)], check=True)

    compiled = {str(p.relative_to(classes)).replace(os.sep, "/"): p
                for p in (classes / PATCHED_CLASS).parent.glob(Path(PATCHED_CLASS).name + "*.class")}
    if PATCHED_CLASS + ".class" not in compiled:
        raise SystemExit("CommsCallback.class was not compiled")

    out_tmp = work / "patched.jar"
    with zipfile.ZipFile(upstream_jar) as zin, zipfile.ZipFile(out_tmp, "w") as zout:
        names = zin.namelist()
        for info in zin.infolist():
            name = info.filename
            if name in SIGNATURE_FILES:
                continue
            data = zin.read(name)
            if name == "META-INF/MANIFEST.MF":
                data = manifest(data)
            elif name == PATCHED_CLASS + ".class":
                # the nested classes that the patch does not change (CommsCallback$State) keep their upstream bytes
                data = compiled[name].read_bytes()
            zout.writestr(info, data)
            if name == "META-INF/MANIFEST.MF":
                notice = zipfile.ZipInfo(NOTICE_NAME, info.date_time)
                notice.compress_type = zipfile.ZIP_DEFLATED
                notice.external_attr = info.external_attr
                zout.writestr(notice, NOTICE.encode("utf-8"))
            if name == PATCHED_CLASS + ".class":
                # classes the patch adds (its anonymous Runnable) follow the patched class
                for extra in sorted(set(compiled) - set(names)):
                    added = zipfile.ZipInfo(extra, info.date_time)
                    added.compress_type = info.compress_type
                    added.external_attr = info.external_attr
                    zout.writestr(added, compiled[extra].read_bytes())
    args.output.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(out_tmp, args.output)
    print(f"{sha256(args.output)}  {args.output}")


if __name__ == "__main__":
    main()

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
import hashlib
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tarfile
import urllib.request
import zipfile
import zlib

HERE = Path(__file__).resolve().parent
# seconds without data after which a download fails
DOWNLOAD_TIMEOUT = 60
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

# ZIP record signatures
LOCAL_HEADER = 0x04034b50
CENTRAL_HEADER = 0x02014b50
END_OF_CENTRAL_DIR = 0x06054b50
# general purpose flag bits: sizes in a data descriptor, UTF-8 names
FLAG_DATA_DESCRIPTOR = 0x08
FLAG_UTF8 = 0x800


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def fetch(key, cache):
    """Returns the cached input, downloading it first if needed; a download is verified before it is cached"""
    name, url, digest = INPUTS[key]
    path = cache / name
    if not path.exists():
        tmp = cache / (name + ".part")
        try:
            with urllib.request.urlopen(url, timeout=DOWNLOAD_TIMEOUT) as r, open(tmp, "wb") as f:
                shutil.copyfileobj(r, f)
            actual = sha256(tmp)
            if actual != digest:
                raise SystemExit(f"{url}: sha256 {actual} does not match the pinned {digest}")
            tmp.replace(path)
        finally:
            # a failed or interrupted download leaves no partial file
            tmp.unlink(missing_ok=True)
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


def compile_tree(java, ecj, root, classes, argfile):
    sources = sorted(str(p) for p in (root / MODULE / "src/main/java").rglob("*.java"))
    argfile.write_text("\n".join(sources) + "\n")
    subprocess.run([java, "-jar", str(ecj), "-1.8", "-g", "-nowarn", "-encoding", "UTF-8", "-d", str(classes),
                    "@" + str(argfile)], check=True)
    return {p.relative_to(classes).as_posix(): p.read_bytes() for p in classes.rglob("*.class")}


def dos_time(date_time):
    y, mo, d, h, mi, s = date_time
    return (h << 11) | (mi << 5) | (s // 2), ((y - 1980) << 9) | (mo << 5) | d


class ZipWriter:
    """Writes a ZIP archive: copies members with their compressed bytes, or stores new data uncompressed"""

    def __init__(self, out):
        self.out = out
        self.central = []
        self.offset = 0

    def write(self, b):
        self.out.write(b)
        self.offset += len(b)

    def add(self, info, flags, method, crc, csize, usize, local_extra, data):
        name = info.filename.encode("utf-8")
        t, d = dos_time(info.date_time)
        header_offset = self.offset
        self.write(struct.pack("<IHHHHHIIIHH", LOCAL_HEADER, info.extract_version, flags, method, t, d, crc, csize,
                               usize, len(name), len(local_extra)) + name + local_extra)
        self.write(data)
        comment = info.comment
        self.central.append(struct.pack("<IHHHHHHIIIHHHHHII", CENTRAL_HEADER,
                                        (info.create_system << 8) | info.create_version, info.extract_version, flags,
                                        method, t, d, crc, csize, usize, len(name), len(info.extra), len(comment), 0,
                                        info.internal_attr, info.external_attr, header_offset)
                            + name + info.extra + comment)

    def copy(self, info, src):
        """Copies a member of the source archive with its compressed bytes"""
        src.seek(info.header_offset)
        fixed = src.read(30)
        sig, _, _, _, _, _, _, _, _, name_len, extra_len = struct.unpack("<IHHHHHIIIHH", fixed)
        if sig != LOCAL_HEADER:
            raise SystemExit(f"{info.filename}: no local header")
        src.read(name_len)
        local_extra = src.read(extra_len)
        data = src.read(info.compress_size)
        # the sizes are written in the local header, so no data descriptor follows the data
        self.add(info, info.flag_bits & ~FLAG_DATA_DESCRIPTOR, info.compress_type, info.CRC, info.compress_size,
                 info.file_size, local_extra, data)

    def store(self, info, data):
        """Stores data uncompressed, with the name, time and attributes of the given member"""
        flags = info.flag_bits & FLAG_UTF8
        info.extra = b""
        self.add(info, flags, zipfile.ZIP_STORED, zlib.crc32(data), len(data), len(data), b"", data)

    def close(self):
        cd_offset = self.offset
        for c in self.central:
            self.write(c)
        self.write(struct.pack("<IHHHHIIH", END_OF_CENTRAL_DIR, 0, 0, len(self.central), len(self.central),
                               self.offset - cd_offset, cd_offset, 0))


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

"""Print the pre-manifest JAR inventory from a full module-jni Git checkout."""
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

import hashlib
import subprocess


def git(*args):
    return subprocess.check_output(["git", *args])


def jars(rev):
    for line in git("ls-tree", "-r", rev, "qlib").decode().splitlines():
        info, path = line.split("\t", 1)
        if info.startswith("100644 ") and "/jar/" in path and path.endswith(".jar"):
            yield path[len("qlib/"):], info.split()[2]


# Installs have a record since the commit after this one, so the list is complete and needs no update.  It has the JARs
# that were current then as well: the installer keeps those that it installs, and the others may be retired later.
head = "2ba7754a4fad399a6d4a557be341ed168041983d"
versions = git("tag", "--merged", head, "-l", "v[0-9]*", "release-*").decode().splitlines()
versions += git("log", "--first-parent", "--format=%H", head, "--", "qlib/*/jar/*.jar").decode().splitlines()
shipped = {(path, oid) for rev in [head, *versions] for path, oid in jars(rev) if "/qore-dataprovider-" not in path}
print("# SHA-256 and exact paths of all provider dependencies in release tags and")
print("# first-parent module-jni history through 2ba7754a. See README for regeneration.")
for path, oid in sorted(shipped):
    print(hashlib.sha256(git("cat-file", "blob", oid)).hexdigest(), path)

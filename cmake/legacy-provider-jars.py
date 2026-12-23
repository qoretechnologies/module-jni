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


# The first install with the new installer may replace a release or a development snapshot.
head = "2ba7754a4fad399a6d4a557be341ed168041983d"
current = dict(jars(head))
versions = git("tag", "--merged", head, "-l", "v[0-9]*", "release-*").decode().splitlines()
versions += git("log", "--first-parent", "--format=%H", head, "--", "qlib/*/jar/*.jar").decode().splitlines()
retired = {(path, oid) for rev in versions for path, oid in jars(rev)
           if path not in current and "/qore-dataprovider-" not in path}
print("# SHA-256 and exact paths of retired provider dependencies from release tags and")
print("# first-parent module-jni history through 2ba7754a. See README for regeneration.")
for path, oid in sorted(retired):
    print(hashlib.sha256(git("cat-file", "blob", oid)).hexdigest(), path)

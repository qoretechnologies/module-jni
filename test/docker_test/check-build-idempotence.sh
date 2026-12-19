#!/bin/bash
# Checks that a built module-jni tree is stable when it is reconfigured and installed (qore#9532):
# 1. a check of the build system finds no GLOB mismatch and leaves CMakeFiles/CMakeRuleHashes.txt unchanged
# 2. "cmake ." leaves the rule hashes identical and qore-jni-qore.jar and qore-jni.jar in place (the Makefile
#    generator deletes the outputs of a rule that changed)
# 3. two installs into a scratch DESTDIR run no build step and do not reconfigure: no file of the build tree is newer
#    than a marker made before them except install_manifest.txt, and "git status --porcelain --ignored" of the source
#    tree is unchanged
# 4. after a dirty incremental build (a .java source of the Java chain and a .qm module touched, then make), an
#    install runs no build step either
# 5. after a .java source is touched, an install builds nothing (CMAKE_SKIP_INSTALL_ALL_DEPENDENCY: "sudo make install"
#    must not rebuild the tree as root) and writes no file of the build tree; a build afterwards makes the tree up to
#    date again
# Before step 1 and after step 4, the entries of qore-jni-qore.jar must be sorted by name (when jar is found), and the
# build directory itself must have no org/ directory: add_jar() puts the build
# directory on the classpath of every jar without an OUTPUT_DIR, so classes there would let such a jar compile without
# the jars that it needs in INCLUDE_JARS.
#
# usage: check-build-idempotence.sh <source dir> <build dir> <scratch dir>
#
# The build tree must be built with the Makefile generator.  The scratch directory, outside the build tree, takes the
# marker files, the logs and the DESTDIR trees; it is made if needed.  When the check ends (also when it fails or is
# interrupted), the DESTDIR trees that it made are removed (each is a new directory, destdir-<step>.XXXXXX, of this
# run; nothing else in the scratch directory is removed, so the logs stay), and the install_manifest.txt of the build
# tree is put back as it was (or removed when there was none).  MAKE_JOBS (default 4) is the number of jobs of the
# incremental build.
#
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

set -euo pipefail

die() {
    echo "ERROR: check-build-idempotence: $*" >&2
    exit 1
}

if [ "$#" -ne 3 ]; then
    die "usage: $0 <source dir> <build dir> <scratch dir>"
fi

src=$(cd "$1" && pwd -P) || die "no source directory $1"
build=$(cd "$2" && pwd -P) || die "no build directory $2"
mkdir -p "$3"
scratch=$(cd "$3" && pwd -P)
jobs=${MAKE_JOBS:-4}

case "$scratch/" in
    "$build/"*) die "the scratch directory $scratch is in the build tree $build" ;;
esac
[ -f "$build/Makefile" ] || die "$build has no Makefile: the check needs the Makefile generator"
hashes=$build/CMakeFiles/CMakeRuleHashes.txt
[ -f "$hashes" ] || die "$hashes does not exist: the tree is not configured"
for jar in qore-jni-qore.jar qore-jni.jar; do
    [ -f "$build/$jar" ] || die "$build/$jar does not exist: the tree is not built"
done

# no class is compiled into the build directory itself
check_no_build_dir_classes() {
    local what=$1
    if [ -e "$build/org" ]; then
        find "$build/org" -name '*.class' -print | head -20
        die "$what: $build/org exists: a rule compiled classes into the build directory itself (above)"
    fi
}
check_no_build_dir_classes "the build"

# the entries of qore-jni-qore.jar are in the sorted order of their names (after the manifest), whatever the order of
# the directory listing (needs jar)
check_jar_order() {
    local what=$1 entries sorted
    if ! command -v jar >/dev/null 2>&1; then
        echo "-- check-build-idempotence: $what: jar is not found: the order of the jar entries is not checked"
        return 0
    fi
    entries=$(jar tf "$build/qore-jni-qore.jar" | grep -v '^META-INF/') || die "$what: jar tf failed"
    sorted=$(printf '%s\n' "$entries" | LC_ALL=C sort)
    if [ "$entries" != "$sorted" ]; then
        diff <(printf '%s\n' "$sorted") <(printf '%s\n' "$entries") | head -20
        die "$what: the entries of qore-jni-qore.jar are not sorted (above)"
    fi
    [ -n "$entries" ] || die "$what: qore-jni-qore.jar has no entries"
}
check_jar_order "the build"

# the source and incremental sources touched in step 4: a source of the Java chain and a module that is compiled
java_src=$src/src/java/org/qore/jni/QoreJavaApi.java
qm_src=$src/qlib/BusyLightDataProvider/BusyLightDataProvider.qm
for f in "$java_src" "$qm_src"; do
    [ -f "$f" ] || die "$f does not exist"
done

# git status of the source tree, when it is a git checkout ("" otherwise); safe.directory: the tree can belong to
# another user than the one running the check (as in CI containers)
have_git=
if command -v git >/dev/null 2>&1 \
        && git -c safe.directory='*' -C "$src" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
    have_git=1
fi
git_status() {
    git -c safe.directory='*' -C "$src" status --porcelain --ignored
}
if [ -n "$have_git" ]; then
    git_status > "$scratch/git-status.before"
else
    echo "-- check-build-idempotence: $src is not a git checkout (or git is missing): the source tree is not checked"
fi
check_git_status() {
    if [ -n "$have_git" ]; then
        git_status > "$scratch/git-status.after"
        if ! diff -u "$scratch/git-status.before" "$scratch/git-status.after"; then
            die "$1 changed the source tree (git status --porcelain --ignored above)"
        fi
    fi
}

# the output of a step reconfigured the tree
check_no_reconfigure() {
    local log=$1 what=$2
    if grep -E 'GLOB mismatch|Re-run cmake|-- Configuring done|-- Generating done' "$log"; then
        die "$what reconfigured the tree (see $log)"
    fi
}

check_hashes() {
    local what=$1
    if ! diff -u "$scratch/rule-hashes.before" "$hashes"; then
        die "$what changed the rules (CMakeRuleHashes.txt above): the Makefile generator deletes their outputs"
    fi
}

check_jars() {
    local what=$1
    for jar in qore-jni-qore.jar qore-jni.jar; do
        [ -f "$build/$jar" ] || die "$what deleted $build/$jar"
    done
}

# an install into a DESTDIR of its own; it must run no build step, not reconfigure, and change no file of the build
# tree but install_manifest.txt
check_install() {
    local name=$1 marker=$2
    local log=$scratch/$name.log
    echo "-- check-build-idempotence: $name"
    local destdir
    destdir=$(mktemp -d "$scratch/destdir-$name.XXXXXX") || die "cannot make a DESTDIR in $scratch"
    destdirs+=("$destdir")
    if ! make -C "$build" install DESTDIR="$destdir" > "$log" 2>&1; then
        cat "$log"
        die "$name failed"
    fi
    check_no_reconfigure "$log" "$name"
    # a build step prints a progress line, a target that is up to date only "Built target"
    if grep -E '^\[ *[0-9]+%\] ' "$log" | grep -v '\] Built target '; then
        die "$name ran the build steps above (see $log)"
    fi
    local newer
    newer=$(find "$build" -newer "$marker" ! -type d ! -path "$build/install_manifest.txt" -print) \
        || die "$name: cannot list the files of $build newer than $marker"
    if [ -n "$newer" ]; then
        echo "$newer" | head -50
        die "$name wrote the files of the build tree above (newer than $marker)"
    fi
    [ -s "$build/install_manifest.txt" ] || die "$name wrote no install_manifest.txt"
    check_hashes "$name"
    check_jars "$name"
}

# the installs into the DESTDIR trees write install_manifest.txt: the one of the tree, if any, is put back at the end
manifest=$build/install_manifest.txt
rm -f "$scratch/install_manifest.txt.saved"
if [ -e "$manifest" ]; then
    cp -p "$manifest" "$scratch/install_manifest.txt.saved"
fi
restore_manifest() {
    if [ -e "$scratch/install_manifest.txt.saved" ]; then
        cp -p "$scratch/install_manifest.txt.saved" "$manifest"
    else
        rm -f "$manifest"
    fi
}
# the DESTDIR trees made by check_install(), each a new directory of this run
destdirs=()
cleanup() {
    local rc=$? d
    restore_manifest || rc=1
    for d in ${destdirs[@]+"${destdirs[@]}"}; do
        rm -rf -- "$d" || { echo "ERROR: check-build-idempotence: cannot remove $d" >&2; rc=1; }
    done
    exit "$rc"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

cp "$hashes" "$scratch/rule-hashes.before"

# 1. a check of the build system
echo "-- check-build-idempotence: 1. check of the build system"
make -C "$build" cmake_check_build_system > "$scratch/check-build-system.log" 2>&1 \
    || { cat "$scratch/check-build-system.log"; die "the check of the build system failed"; }
check_no_reconfigure "$scratch/check-build-system.log" "the check of the build system"
check_hashes "the check of the build system"
check_jars "the check of the build system"

# 2. a reconfigure
echo "-- check-build-idempotence: 2. cmake ."
(cd "$build" && cmake .) > "$scratch/reconfigure.log" 2>&1 \
    || { cat "$scratch/reconfigure.log"; die "cmake . failed"; }
if grep 'GLOB mismatch' "$scratch/reconfigure.log"; then
    die "cmake . found a GLOB mismatch (see $scratch/reconfigure.log)"
fi
check_hashes "cmake ."
check_jars "cmake ."

# 3. two installs
touch "$scratch/marker-install"
check_install install-1 "$scratch/marker-install"
check_install install-2 "$scratch/marker-install"
check_git_status "the installs"

# 4. a dirty incremental build, then an install
echo "-- check-build-idempotence: 4. incremental build after touching $java_src and $qm_src"
touch "$java_src" "$qm_src"
if ! make -C "$build" -j"$jobs" > "$scratch/incremental-build.log" 2>&1; then
    tail -100 "$scratch/incremental-build.log"
    die "the incremental build failed (see $scratch/incremental-build.log)"
fi
check_no_reconfigure "$scratch/incremental-build.log" "the incremental build"
# the incremental build made the Java chain again: both jars and the embedded class of the source touched
for out in qore-jni-qore.jar qore-jni.jar JavaClassQoreJavaApi.inc; do
    [ "$build/$out" -nt "$java_src" ] || die "the incremental build did not make $out again"
done
check_hashes "the incremental build"
check_no_build_dir_classes "the incremental build"
check_jar_order "the incremental build"
touch "$scratch/marker-incremental"
check_install install-3 "$scratch/marker-incremental"
check_git_status "the incremental build and its install"

# 5. an install of a tree that is not up to date builds nothing
echo "-- check-build-idempotence: 5. install after touching $java_src"
touch "$java_src"
touch "$scratch/marker-stale"
check_install install-4 "$scratch/marker-stale"
[ "$java_src" -nt "$build/qore-jni-qore.jar" ] || die "install-4 made qore-jni-qore.jar again"
check_git_status "the install of a tree that is not up to date"
if ! make -C "$build" -j"$jobs" > "$scratch/final-build.log" 2>&1; then
    tail -100 "$scratch/final-build.log"
    die "the build after step 5 failed (see $scratch/final-build.log)"
fi
[ "$build/qore-jni-qore.jar" -nt "$java_src" ] || die "the build after step 5 did not make qore-jni-qore.jar again"

echo "-- check-build-idempotence: the build tree is stable when it is reconfigured and installed"

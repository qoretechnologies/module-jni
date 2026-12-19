#!/bin/sh
# The launcher of the build rules of a module-jni build tree that a user other than root owns (qore#9532): it runs the
# command of the rule, unless it runs as root (uid 0) while the build tree is owned by another user, as when
# "sudo make install" finds the tree out of date and would build as root, leaving root-owned files that the next build
# of the owner cannot replace.  It runs only when a rule runs, so an install of an up-to-date tree is not affected.
#
# These commands run without the check, as they build nothing:
# - the install scripts of CMake ("... -P cmake_install.cmake", as the install targets run them: the launcher of
#   custom rules is also the one of the install targets)
# - a reconfigure ("... --regenerate-during-build", the rebuild_cache target and the reconfigure of Ninja), which the
#   configure check of the module refuses for root in a build tree of another user
# - "<cmake> -E echo ..." (the edit_cache target without a dialog)
# - "<cmake> -E env QORE_JNI_ROOT_BUILD_GUARD_EXEMPT=1 ...": a custom target of the module that runs on every build and
#   leaves an up-to-date tree as it is
#
# usage: qore-jni-root-build-guard.sh <build dir> <command> [<arg>...]
#
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

if [ "$#" -lt 2 ]; then
    echo "usage: $0 <build dir> <command> [<arg>...]" >&2
    exit 2
fi

build_dir=$1
shift

# prints $1 quoted for a POSIX shell, for the commands that the message suggests: in single quotes, with each single
# quote in it written as '\'' (the "x" keeps the trailing newlines that the command substitution would remove)
shell_quote() {
    quoted=$(printf '%sx' "$1" | sed "s/'/'\\\\''/g")
    printf "'%s'" "${quoted%x}"
}

# the commands that build nothing (see above)
exempt=
if [ "$#" -ge 2 ] && [ "$2" = "-E" ]; then
    case "$3" in
        echo) exempt=1 ;;
        env) [ "$4" = "QORE_JNI_ROOT_BUILD_GUARD_EXEMPT=1" ] && exempt=1 ;;
    esac
fi
if [ -z "$exempt" ]; then
    previous=
    for arg in "$@"; do
        if [ "$arg" = "--regenerate-during-build" ] \
                || { [ "$previous" = "-P" ] && [ "$arg" = "cmake_install.cmake" ]; }; then
            exempt=1
            break
        fi
        previous=$arg
    done
fi

if [ -z "$exempt" ]; then
    uid=$(id -u 2>/dev/null) || uid=
    if [ "$uid" = 0 ]; then
        # the numeric owner of the directory ("<dir>/": of the directory a symbolic link names) is the third field of
        # "ls -ldn" with GNU, BSD and busybox ls alike
        listing=$(LC_ALL=C ls -ldn "$build_dir/" 2>/dev/null) || listing=
        owner=$(printf '%s\n' "$listing" | sed -n 's/^[^ 	]*[ 	][ 	]*[0-9][0-9]*[ 	][ 	]*\([0-9][0-9]*\)[ 	].*/\1/p')
        if [ -n "$owner" ] && [ "$owner" != 0 ]; then
            # it ends with a quote, so the command substitution removes nothing
            quoted_dir=$(shell_quote "$build_dir")
            cat >&2 <<EOF
ERROR: the build tree $build_dir is owned by uid $owner, but this build step runs as root:
the files that root writes there cannot be replaced by the next build of the owner (qore#9532).
The tree is not up to date, so "make install" (or "ninja install") as root would rebuild it.
Build the tree as its owner first, then install as root without building:
  cmake --build $quoted_dir
  sudo cmake --install $quoted_dir
EOF
            exit 1
        fi
    fi
fi

exec "$@"

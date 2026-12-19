#!/bin/bash
# Checks the commands that a message of the build of module-jni suggests (qore#9532), such as
# "  sudo chown -R 1000:1000 '<build dir>'": each line of the output whose text (without the leading whitespace)
# starts with one of the given prefixes must be valid shell syntax ("bash -n" and "sh -n"), and when it is run, with
# the commands replaced by stubs that record their arguments, it must run the prefix with the expected path as its last
# argument, one word: so a path with spaces or quotes, pasted from the message, names exactly that path.
#
# usage: check-shell-hints.sh <output file> <expected path> <prefix>...
#   <prefix> is a command as the message writes it, such as "cmake --build" or "sudo rm -r"; between the prefix and
#   the path, one further argument is allowed (the owner of "chown -R"); each prefix must be found at least once
#
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

if [ "$#" -lt 3 ]; then
    echo "usage: $0 <output file> <expected path> <prefix>..." >&2
    exit 2
fi

output_file=$1
expected=$2
shift 2

if [ ! -r "$output_file" ]; then
    echo "ERROR: cannot read $output_file" >&2
    exit 2
fi

rc=0
for prefix in "$@"; do
    read -r -a words <<<"$prefix"
    # the words that the stub of the command gets: without "sudo", whose stub runs the rest
    if [ "${words[0]}" = sudo ]; then
        words=("${words[@]:1}")
    fi
    found=0
    while IFS= read -r line || [ -n "$line" ]; do
        line="${line#"${line%%[![:space:]]*}"}"
        case "$line" in
            "$prefix "*) ;;
            *) continue ;;
        esac
        found=$((found + 1))
        if ! bash -n -c "$line" 2>/dev/null || ! sh -n -c "$line" 2>/dev/null; then
            echo "ERROR: the suggested command is not valid shell syntax: $line" >&2
            rc=1
            continue
        fi
        # the stubs write their arguments, each followed by a NUL byte, to the standard output
        args_file=$(mktemp) || exit 2
        (
            set -f
            stub() { printf '%s\0' "$@"; }
            sudo() { "$@"; }
            cmake() { stub cmake "$@"; }
            chown() { stub chown "$@"; }
            rm() { stub rm "$@"; }
            eval "$line"
        ) >"$args_file" 2>&1
        eval_rc=$?
        args=()
        while IFS= read -r -d '' arg; do
            args+=("$arg")
        done <"$args_file"
        command rm -f -- "$args_file"
        if [ "$eval_rc" -ne 0 ]; then
            echo "ERROR: running the suggested command with stubs failed ($eval_rc): $line" >&2
            rc=1
            continue
        fi
        n=${#words[@]}
        if [ "${#args[@]}" -lt $((n + 1)) ] || [ "${#args[@]}" -gt $((n + 2)) ]; then
            echo "ERROR: the suggested command has ${#args[@]} words, not $((n + 1)) or $((n + 2)): $line" >&2
            printf '  word: [%s]\n' "${args[@]}" >&2
            rc=1
            continue
        fi
        for ((i = 0; i < n; ++i)); do
            if [ "${args[i]}" != "${words[i]}" ]; then
                echo "ERROR: word $((i + 1)) of the suggested command is '${args[i]}', not '${words[i]}': $line" >&2
                rc=1
                continue 2
            fi
        done
        last=${args[${#args[@]} - 1]}
        if [ "$last" != "$expected" ]; then
            echo "ERROR: the suggested command names [$last], not [$expected]: $line" >&2
            rc=1
            continue
        fi
        echo "ok: $line"
    done <"$output_file"
    if [ "$found" -eq 0 ]; then
        echo "ERROR: no suggested command starting with '$prefix' in the output" >&2
        rc=1
    fi
done
exit "$rc"

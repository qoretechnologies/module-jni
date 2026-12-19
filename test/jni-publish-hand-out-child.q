#!/usr/bin/env qore
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# run by test/jni-publish-hand-out.qtest: collects a child process that exits with status 3 with
# Jni::org::qore::jni::dbg_jni_wait_child_status(), whose string cannot be formatted (the fail point
# "wait-child-status"), then collects another one; run it with valgrind to see a leak of the string (qore#8872)
#
# prints "error: <err>" for the error of the first call, "pending: <bool>" if the fail point was not reached,
# "status: <status>" for the second call, and "end" at its end; the child processes use no Java

%modern
%prepend-module-path "${SCRIPT_DIR}/../build"

%requires jni

#! starts a child process that exits with status 3 at once; returns its pid
int sub start_child() {
    flush();
    int pid = fork();
    if (!pid) {
        exit(3);
    }
    return pid;
}

int pid = start_child();
Jni::org::qore::jni::dbg_jni_fail_point("wait-child-status");
try {
    Jni::org::qore::jni::dbg_jni_wait_child_status(pid);
    printf("no error\n");
} catch (hash<ExceptionInfo> ex) {
    printf("error: %s\n", ex.err);
}
printf("pending: %y\n", Jni::org::qore::jni::dbg_jni_fail_point_pending());
Jni::org::qore::jni::dbg_jni_fail_point();

printf("status: %s\n", Jni::org::qore::jni::dbg_jni_wait_child_status(start_child()));
printf("end\n");

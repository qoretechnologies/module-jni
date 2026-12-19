#!/usr/bin/env qore
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# run by test/jni-release-before-push.qtest with QORE_JNI_DBG_FAIL_POINT set: the module is loaded at run time, so
# that the error of its initialization is raised to this Program, which prints it as "exception: <err>: <desc>"; the
# child prints "end" when it reaches its end (qore#8737)

%modern
%prepend-module-path "${SCRIPT_DIR}/../build"

try {
    load_module("jni");
    printf("loaded\n");
} catch (hash<ExceptionInfo> ex) {
    printf("exception: %s: %s\n", ex.err, ex.desc);
}
printf("end\n");

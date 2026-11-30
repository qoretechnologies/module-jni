#!/usr/bin/env qore
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# run by test/jni-startup-failure.qtest with the QORE_JNI_DBG_FAIL_POINT environment variable set, so that a step of
# the module's initialization fails.  The child loads the jni module at run time in its own Program (the Program in
# which a Java exception of a failed initialization was converted before the fix), so that an initialization error is
# raised to it, which it prints as "exception: <err>: <desc>"; if the module is loaded, the child uses a Java class in
# a Program that it creates and prints "result: loaded: <size>".  The child prints "end" when it reaches its end.

%modern
%no-child-restrictions
%prepend-module-path "${SCRIPT_DIR}/../build"

#! the source of a Program that uses a Java class
const Source = "%requires jni
%module-cmd(jni) import java.util.LinkedList
int sub use() {
    LinkedList l();
    l.add(\"x\");
    return l.size();
}
";

sub main() {
    try {
        load_module("jni");
    } catch (hash<ExceptionInfo> ex) {
        printf("exception: %s: %s\n", ex.err, ex.desc);
        printf("end\n");
        return;
    }
    Program p(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS);
    p.parse(Source, "startup");
    printf("result: loaded: %d\n", p.callFunction("use"));
    printf("end\n");
}

main();

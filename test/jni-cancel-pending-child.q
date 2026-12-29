#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# run by test/jni-cancel-pending.qtest: a request to end the thread or the Program's code is pending while the jni module
# looks up a class for a parse, or while the process ends
#
# arguments:
# - "parse", then "none", "cancel" or "interrupt" (the request), then the name of the code to parse
# - "exit": the process ends with a cancellation pending

%modern
%no-child-restrictions
%prepend-module-path "${SCRIPT_DIR}/../build"
%requires jni
%module-cmd(jni) import java.lang.Integer

const Sources = {
    # the lookup is the last thing that the parse does
    "last": "sub t() { ArrayBlockingQueue q(5); }",
    "more": "sub t() { ArrayBlockingQueue q(5); }\nsub u() { int i = 1; }\nclass X { t() { LinkedBlockingQueue q(); } }",
    "missing": "sub t() { NoSuchJavaClass q(5); }",
};

#! makes a cancellation of this thread pending
sub cancel_self() {
    int tid = gettid();
    Counter done(1);
    try {
        background sub () {
            on_exit done.dec();
            cancel_thread(tid, "requested by the test");
        }();
        done.waitForZero();
        # raised here if the wait had ended before
        usleep(1);
    } catch (hash<ExceptionInfo> ex) {
        if (ex.err != "THREAD-CANCELLED") {
            rethrow;
        }
    }
}

sub parse_case(string request, string name) {
    Program p(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS);
    SandboxManager sm();
    sm.setFilesystemDefaultPolicy(True);
    sm.setNetworkDefaultPolicy(True);
    sm.setNetworkBindDefaultPolicy(True);
    sm.setUncontrolledApiPolicy(True);
    p.setSandboxManager(sm);
    switch (request) {
        case "cancel": cancel_self(); break;
        case "interrupt": sm.requestInterrupt(); break;
    }
    string parsed = "ok";
    try {
        p.parse("%requires jni\n%module-cmd(jni) import java.util.concurrent.*\n" + Sources{name}, "code");
    } catch (hash<ExceptionInfo> ex) {
        parsed = ex.err;
    }
    string called = "ok";
    if (parsed == "ok") {
        try {
            p.callFunction("t");
        } catch (hash<ExceptionInfo> ex) {
            called = ex.err;
        }
    }
    clear_thread_cancel();
    sm.clearInterrupt();
    printf("parse: %s\ncall: %s\n", parsed, called);
}

switch (ARGV[0]) {
    case "parse":
        parse_case(ARGV[1], ARGV[2]);
        break;
    case "exit":
        printf("java: %d\n", Integer::parseInt("5"));
        flush();
        cancel_self();
        break;
}

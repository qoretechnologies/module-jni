#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# run by test/jni-process-end-gate.qtest: the process ends while a class loader access check holds the jni module's
# shutdown gate, or with no check (qore#7173)
#
# the argument names the case:
# - "check": a Java thread holds an access check in flight (org.qore.jni.test.ProcessEndGateProbe), and the script
#   ends, which runs qore_cleanup(); the closing of the shutdown gate releases the check
# - "none": no check; the script ends
# - "exit": no check; exit() with no other thread, which ends the process with C exit(), without qore_cleanup()
# - "quick-exit": no check; exit() while another thread runs, which ends the process with _Exit()
# - "quick-exit-check": as "quick-exit", while a Java thread holds an access check in flight, which is never released
# - "new-loader": a Java thread creating a class loader is held where its access check is about to attach the thread
#   to Qore (org.qore.jni.test.ClassLoaderAttachProbe), and the script ends; the closing of the shutdown gate creates
#   a second class loader, which must be refused before it attaches, and releases the first one (qore#8228)
# - "new-loader-lookup": as "new-loader", but the creation is held where the lookup of its Program is about to attach
#   the thread, after its access check
#
# it prints "debug: <bool>" (whether the module is a debug build) and "feature: <bool>" (whether the module was built
# with the process-end callback), and then "armed: <case>" once the case is set up; the module's markers and the
# probe's lines are written on stderr

%modern
%prepend-module-path "${SCRIPT_DIR}/../build"
%prepend-module-path "${SCRIPT_DIR}/qore-modules"
%requires jni
%requires JniProcessEndGate
%module-cmd(jni) add-relative-classpath qore-jni-test.jar
%module-cmd(jni) import org.qore.jni.test.ProcessEndGateProbe
%module-cmd(jni) import org.qore.jni.test.ClassLoaderAttachProbe

const Dbg = "Jni::org::qore::jni::dbg_jni_";

string case_name = ARGV[0] ?? "check";

bool debug = False;
try {
    call_function(Dbg + "context_program_counts");
    debug = True;
} catch (hash<ExceptionInfo> ex) {
    # the diagnostics exist in debug builds only
}
bool feature = debug ? call_function(Dbg + "has_process_end_callback") : False;
printf("debug: %y\nfeature: %y\n", debug, feature);
flush();

#! holds an access check in flight on a Java thread; returns once the check holds the shutdown gate
sub hold_check() {
    ProcessEndGateProbe probe(JniProcessEndGate::getLoader());
    call_function(Dbg + "set_java_program_ptr_hook", probe);
    call_function(Dbg + "set_shutdown_gate_closing_hook", probe);
    probe.start();
}

#! holds the creation of a class loader at its attach point on a Java thread; returns once it is held there
sub hold_new_loader(int skip) {
    ClassLoaderAttachProbe probe(skip);
    call_function(Dbg + "set_class_loader_attach_hook", probe);
    call_function(Dbg + "set_shutdown_gate_closing_hook", probe);
    probe.start();
}

#! starts a thread that runs until the process ends, so that exit() ends the process with _Exit()
sub start_blocked_thread() {
    Counter started(1);
    Counter never(1);
    code run = sub () {
        started.dec();
        never.waitForZero();
    };
    background run();
    started.waitForZero();
}

if (debug && feature) {
    switch (case_name) {
        case "check":
            hold_check();
            break;
        case "new-loader":
            hold_new_loader(0);
            break;
        case "new-loader-lookup":
            hold_new_loader(1);
            break;
        case "none":
            break;
        case "exit":
            printf("armed: %s\n", case_name);
            flush();
            exit(0);
        case "quick-exit":
            start_blocked_thread();
            printf("armed: %s\n", case_name);
            flush();
            exit(0);
        case "quick-exit-check":
            hold_check();
            start_blocked_thread();
            printf("armed: %s\n", case_name);
            flush();
            exit(0);
        default:
            throw "UNKNOWN-CASE", case_name;
    }
}
printf("armed: %s\n", case_name);
flush();

#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# run by test/jni-fork.qtest: a thread of the parent waits on the condition of the class creations
# (QoreJniClassMap::class_create_cond) for a class that another thread creates when the parent calls fork(); the child
# ends without those threads, by the route given (qore#8229)
#
# the test jar must be on the JVM's classpath (QORE_JNI_JVM_ARGS=-Djava.class.path=<jar>), so that both Programs use
# the class of the JVM's class loader, which one thread creates while the other waits for it
#
# arguments: the route ("exit": Qore::exit() with the status given; "end": the end of the script) and the status; the
# script prints the stages of the child and then "status: <how the child ended>", or "skip: <why>"
#
# The static condition and the class map lock that it is used with were destroyed by the static destructors of the
# child; glibc's pthread_cond_destroy() waits for the waiters of the condition, and the waiter, a thread of the
# parent, does not exist in the child: the child never ended

%modern
%no-child-restrictions
%prepend-module-path "${SCRIPT_DIR}/../build"
%requires jni

%include jni-fork-progress.ql

const WaitChild = "Jni::org::qore::jni::dbg_jni_wait_child_status";
const Dbg = "Jni::org::qore::jni::dbg_jni_";
const Class = "org/qore/jni/test/CrossA";

string route = ARGV[0] ?? "exit";
int status = (ARGV[1] ?? "0").toInt();

try {
    call_function(Dbg + "context_program_counts");
} catch (hash<ExceptionInfo> ex) {
    # the diagnostics exist in debug builds only
    printf("skip: the module has no test hooks (not a debug build)\n");
    exit(0);
}

Program p1(PO_NEW_STYLE);
Program p2(PO_NEW_STYLE);
Queue q1();
Queue q2();

code import = sub (Program p, Queue q) {
    try {
        p.issueModuleCmd("jni", "import org.qore.jni.test.CrossA");
        q.push("ok");
    } catch (hash<ExceptionInfo> ex) {
        q.push(ex.err + ": " + ex.desc);
    }
};

# thread 1 creates the class and is held by the gate once it has installed the class's marker; thread 2 then waits
# on the condition for the creation by thread 1
call_function(Dbg + "arm_class_build_gate", Class);
background import(p1, q1);
call_function(Dbg + "wait_class_build_gate", Class);
background import(p2, q2);
call_function(Dbg + "wait_class_create_waiter", Class);
# thread 2 holds the class map lock until it is in the wait
call_function(Dbg + "sync_class_map_lock");

int parent_pid = getpid();
# the child until it has been collected
*int uncollected;
# only the parent has the threads
on_exit {
    if (getpid() == parent_pid) {
        if (uncollected) {
            kill(uncollected, SIGKILL);
        }
        call_function(Dbg + "release_class_build_gate", Class);
        printf("thread 1: %s\nthread 2: %s\n", q1.get(), q2.get());
        call_function(Dbg + "clear_class_build_gates");
    }
}

hash<PipeInfo> pipe = File::getPipe();
flush();
int pid = fork();
if (!pid) {
    # the write end stays open until this process has exited: as standard error, which no Qore object owns, so that
    # the parent does not read the status of a child that is still in its teardown
    pipe.read.close();
    stderr.redirect(pipe.write);
    pipe.write.close();
    stderr.printf("child: ending\n");
    stderr.sync();
    if (route == "exit") {
        Qore::exit(status);
    }
} else {
    uncollected = pid;
    pipe.write.close();
    # the stages that the child reports are printed for the test to check
    bool ended = wait_fork_child(pipe.read, pid, sub (binary data) { print(data.toString()); });
    string result;
    if (ended) {
        result = call_function(WaitChild, pid);
        remove uncollected;
    } else {
        result = "did not exit";
        fork_hang_stack(pid);
        kill(pid, SIGKILL);
        remove uncollected;
        call_function(WaitChild, pid);
    }
    printf("status: %s\n", result);
}

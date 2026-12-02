#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# run by test/jni-fork.qtest (qore#7287): a thread of the parent is held in the middle of changing a container of the jni
# data of a Program, and the main thread creates a child with fork(), which then ends its script: the child must end
# normally, and must not walk the container that the held thread was changing
#
# the argument is the container: "cache-clear" holds the thread in the clear of the Program's compilation cache, with
# some entries released (freed, and still linked in the container)
#
# the child's stderr is the write end of a pipe, which stays open until the child has ended; the parent reports a blocked
# child (see wait_fork_child()), kills it, and prints how the child ended

%modern
%no-child-restrictions
%prepend-module-path "${SCRIPT_DIR}/../build"
%requires jni
%module-cmd(jni) import java.util.ArrayList

%include jni-fork-progress.ql

const Dbg = "Jni::org::qore::jni::dbg_jni_";
const NumClasses = 24;

string container = ARGV[0] ?? "cache-clear";

# a Program whose compilation cache has entries: each class created is a cache entry
string src = "%requires jni\n%module-cmd(jni) import java.util.ArrayList\n";
for (int i = 0; i < NumClasses; ++i) {
    src += sprintf("class C%d {\n}\n", i);
}
src += "string sub run(string cls) {\n    object o = create_object(cls);\n    ArrayList l();\n    l.add(o);\n"
    "    return l.toString();\n}\n";

Program p(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS);
p.parse(src, "jni-fork-container");
for (int i = 0; i < NumClasses; ++i) {
    p.callFunction("run", sprintf("C%d", i));
}
try {
    printf("parent: cache entries: %d\n", call_function(Dbg + "compilation_cache_size", p));
} catch (hash<ExceptionInfo> ex) {
    # only the hooks' absence from a build that is not a debug build is a skip
    if (ex.desc =~ /dbg_jni_compilation_cache_size/) {
        printf("skip: the module has no test hook (not a debug build)\n");
        exit(0);
    }
    rethrow;
}

if (container == "cache-clear") {
    # the thread is held in the release of the third entry, with the code generation lock of the Program held, until the
    # process ends
    background sub () {
        call_function(Dbg + "hold_in_compilation_cache_clear", p);
    }();
    bool held = call_function(Dbg + "wait_for_cache_clear_hold", 30000);
    printf("parent: thread held in the clear of the cache: %y\n", held);
    if (!held) {
        flush();
        exit(3);
    }
} else {
    printf("parent: unknown container: %s\n", container);
    flush();
    exit(2);
}
flush();

int parent_pid = getpid();
# the child until it has ended: it is killed also if the parent fails, as it holds the parent's output open
*int uncollected;
on_exit {
    if (uncollected && getpid() == parent_pid) {
        kill(uncollected, SIGKILL);
    }
}

hash<PipeInfo> pipe = File::getPipe();
int pid = fork();
if (!pid) {
    pipe.read.close();
    stderr.redirect(pipe.write);
    pipe.write.close();
    stderr.printf("child: done\n");
    stderr.sync();
    # the child ends its script: its Program and the module's data are deleted in the child
} else {
    uncollected = pid;
    pipe.write.close();
    if (wait_fork_child(pipe.read, pid, sub (binary data) { print(data.toString()); })) {
        *int status = fork_child_exit_status(pid);
        remove uncollected;
        printf("parent: the child has ended: %s\n", exists status ? string(status) : "unknown");
    } else {
        printf("parent: the child did not exit\n");
        flush();
        fork_hang_stack(pid);
    }
    flush();
    # the held thread does not end: the parent ends without waiting for it
    exit(0);
}

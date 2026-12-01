#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The child of test/jni-class-build-concurrent.qtest, run with qore-jni-test.jar on the JVM's classpath, so that the
# Qore classes of its Java classes are created for the JVM's class loader, for all Programs, by any thread (qore#7985):
# - thread 1 creates the Qore class of CycleBase, which creates the Qore class of CycleChild, which uses the partial
#   class of CycleBase; reading the value of CycleBase.VALUE then holds thread 1
# - thread 2 creates the Qore class of CycleOther, which needs the Qore class of CycleChild: it does not wait for
#   thread 1, and completes while thread 1 is held
# - thread 1 goes on, and uses the Qore class of CycleOther that thread 2 created
# Prints "result: " lines, then "end".

%modern
%prepend-module-path "${SCRIPT_DIR}/../build"

%requires jni
%module-cmd(jni) import org.qore.jni.test.CycleMap

const Timeout = 2m;

Program p1(PO_NEW_STYLE | PO_REQUIRE_TYPES | PO_STRICT_ARGS);
Program p2(PO_NEW_STYLE | PO_REQUIRE_TYPES | PO_STRICT_ARGS);
Queue q1();
Queue q2();

code import = sub (Program p, string cls, Queue q) {
    try {
        p.issueModuleCmd("jni", "import org.qore.jni.test." + cls);
        q.push("ok");
    } catch (hash<ExceptionInfo> ex) {
        q.push(ex.err + ": " + ex.desc);
    }
};

background import(p1, "CycleBase", q1);
# thread 1 has created the Qore class of CycleChild and reads the value of CycleBase.VALUE
CycleMap::awaitEntered();
background import(p2, "CycleOther", q2);
try {
    # thread 2 completes while thread 1 is held
    printf("result: thread 2 (thread 1 held): %s\n", q2.get(Timeout.durationMilliseconds()));
} catch (hash<ExceptionInfo> ex) {
    printf("result: thread 2 (thread 1 held): no result: %s: %s\n", ex.err, ex.desc);
}
CycleMap::release();
try {
    printf("result: thread 1: %s\n", q1.get(Timeout.durationMilliseconds()));
} catch (hash<ExceptionInfo> ex) {
    printf("result: thread 1: no result: %s: %s\n", ex.err, ex.desc);
    printf("end\n");
    # a thread is blocked
    exit(1);
}

# the classes are created once, and work in both Programs
foreach Program p in ((p1, p2)) {
    p.issueModuleCmd("jni", "import org.qore.jni.test.CycleBase");
    p.issueModuleCmd("jni", "import org.qore.jni.test.CycleChild");
    p.issueModuleCmd("jni", "import org.qore.jni.test.CycleOther");
}
string code = "
bool sub is_base() { Jni::org::qore::jni::test::CycleChild c(); return c instanceof Jni::org::qore::jni::test::CycleBase; }
int sub child_value() { Jni::org::qore::jni::test::CycleOther o(); return o.child().child_value(); }
";
p1.parse(code, "p1");
p2.parse(code, "p2");
printf("result: p1: %y %y\n", p1.callFunction("is_base"), p1.callFunction("child_value"));
printf("result: p2: %y %y\n", p2.callFunction("is_base"), p2.callFunction("child_value"));
printf("end\n");

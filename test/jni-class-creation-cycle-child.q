#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The child of test/jni-class-creation-cycle.qtest, run with qore-jni-test.jar on the JVM's classpath and the case as
# its argument.  Two threads create the Qore classes of Java classes that need each other, in an order that the class
# build gates of the module make deterministic:
# - "mutual": ValueA and ValueB have constants whose values are objects of each other; thread 1 creates ValueA and
#   thread 2 ValueB; thread 1 is released first and waits for ValueB to convert the value of its constant, then thread
#   2 is released and needs ValueA for the value of its constant: its wait would close the cycle and is refused, and
#   the constant is a static variable set when it is first read
# - "cross": CrossZ has a method returning CrossA, which extends CrossC, which extends CrossZ; thread 1 creates
#   CrossZ and is held, thread 2 creates CrossC and waits for its superclass CrossZ, then thread 1 is released: CrossA,
#   named in a method signature, is not created in the build of CrossZ (qore#7703), so there is no cycle
# - "wake-throw": thread 2 creates C and waits for its superclass B, which thread 1 creates; thread 3 waits for C;
#   thread 2 fails once it is woken, while the class map lock is released (the "class-wake" fail point): the lock is
#   held again before its wait and its creation of C are removed, and thread 3 then creates C
# Each thread prints its result ("ok" or the exception) as a "result: " line; a thread that has no result within the
# timeout is blocked, and the child then exits with status 1, as it does when a wait for a hook's event does not end
# within the timeout (a hang guard; no case reaches it when it passes).  Prints "end" at its end.
#
# The static initializers of ValueA, ValueB and HandoffY create objects of the other classes: they are run first, on
# this thread, by CycleInit; the JVM would block two threads that initialize ValueA and ValueB at the same time.

%modern
%prepend-module-path "${SCRIPT_DIR}/../build"

%requires jni

const Timeout = 2m;
const Pkg = "org/qore/jni/test/";

#! ends the child if a wait for a hook's event did not end within the timeout
sub guard(bool ok, string label) {
    if (!ok) {
        printf("result: hang: %s\n", label);
        printf("end\n");
        exit(1);
    }
}

#! waits until a thread is held by the build gate of the class
sub wait_build(string cls) {
    guard(Jni::org::qore::jni::dbg_jni_wait_class_build_gate(Pkg + cls, Timeout.durationMilliseconds()),
        "build gate of " + cls);
}

#! waits until a thread waits for the creation of the class by another thread
sub wait_waiter(string cls) {
    guard(Jni::org::qore::jni::dbg_jni_wait_class_create_waiter(Pkg + cls, Timeout.durationMilliseconds()) > 0,
        "waiter for " + cls);
}

#! waits until a thread is held by the wake gate of the class
sub wait_wake(string cls) {
    guard(Jni::org::qore::jni::dbg_jni_wait_class_wake_gate(Pkg + cls, Timeout.durationMilliseconds()),
        "wake gate of " + cls);
}

#! waits for the given number of class creation events (waits, pokes and refusals) and returns them
string sub events(int count) {
    hash<auto> h = Jni::org::qore::jni::dbg_jni_class_create_events(count, Timeout.durationMilliseconds());
    guard(!h.timeout, sprintf("%d class creation event(s): %y", count, h));
    return sprintf("waits %d pokes %d refusals %d", h.waits, h.pokes, h.refusals);
}

# the static initializers of the classes that create objects of each other are run on this thread first
{
    Program pi(PO_NEW_STYLE);
    pi.issueModuleCmd("jni", "import org.qore.jni.test.CycleInit");
    pi.parse("string sub init() { return Jni::org::qore::jni::test::CycleInit::init(); }", "init");
    printf("result: init: %s\n", pi.callFunction("init"));
}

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

#! imports a class and counts a poke once it has its result
code import_poke = sub (Program p, string cls, Queue q) {
    string rv;
    try {
        p.issueModuleCmd("jni", "import org.qore.jni.test." + cls);
        rv = "ok";
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err + ": " + ex.desc;
    }
    Jni::org::qore::jni::dbg_jni_class_create_poke();
    q.push(rv);
};

#! prints the result of a function called in a Program, or its exception (ex: the class was not created)
sub program_result(string label, Program p, string func, ...) {
    try {
        printf("result: %s: %s\n", label, p.callFunctionArgs(func, argv));
    } catch (hash<ExceptionInfo> ex) {
        printf("result: %s: %s: %s\n", label, ex.err, ex.desc);
    }
}

#! prints the result of a thread, or exits if it has none (it is blocked)
sub result(string label, Queue q) {
    try {
        printf("result: %s: %s\n", label, q.get(Timeout.durationMilliseconds()));
    } catch (hash<ExceptionInfo> ex) {
        printf("result: %s: no result: %s: %s\n", label, ex.err, ex.desc);
        printf("end\n");
        # a thread is blocked
        exit(1);
    }
}

switch (ARGV[0]) {
    case "mutual": {
        Jni::org::qore::jni::dbg_jni_arm_class_build_gate(Pkg + "ValueA");
        Jni::org::qore::jni::dbg_jni_arm_class_build_gate(Pkg + "ValueB");
        background import(p1, "ValueA", q1);
        background import(p2, "ValueB", q2);
        # each thread has installed the marker of its class
        wait_build("ValueA");
        wait_build("ValueB");
        # thread 1 adds the members of ValueA and waits for ValueB to convert the value of ValueA::B
        Jni::org::qore::jni::dbg_jni_release_class_build_gate(Pkg + "ValueA");
        wait_waiter("ValueB");
        # thread 2 adds the members of ValueB and needs ValueA for the value of ValueB::A
        Jni::org::qore::jni::dbg_jni_release_class_build_gate(Pkg + "ValueB");
        result("thread 1", q1);
        result("thread 2", q2);
        # the wait of thread 2 for ValueA was refused, as it would close the cycle; the value of ValueB::A was then
        # not converted, so ValueB::A is a static variable set when it is first read
        printf("result: mutual events: %s\n", events(2));
        program_result("ValueA::B kind", p1, "Jni::org::qore::jni::dbg_jni_class_member_kind",
            "Jni::org::qore::jni::test::ValueA", "B");
        program_result("ValueB::A kind", p2, "Jni::org::qore::jni::dbg_jni_class_member_kind",
            "Jni::org::qore::jni::test::ValueB", "A");
        break;
    }
    case "mutual-handler": {
        # as "mutual", but thread 2 needs ValueB while it parses code, through the class handler of the namespace of a
        # wildcard import, which the Qore library calls and which cannot raise an exception; the code is parsed in
        # another Program, as p2 is parsed at the end
        Program p3(PO_NEW_STYLE | PO_REQUIRE_TYPES | PO_STRICT_ARGS);
        p3.issueModuleCmd("jni", "import org.qore.jni.test.*");
        code parse_b = sub (Program p, Queue q) {
            try {
                p.parse("string sub b() { Jni::org::qore::jni::test::ValueB b(); return b.name(); }", "b");
                q.push("ok");
            } catch (hash<ExceptionInfo> ex) {
                q.push(ex.err + ": " + ex.desc);
            }
        };
        Jni::org::qore::jni::dbg_jni_arm_class_build_gate(Pkg + "ValueA");
        Jni::org::qore::jni::dbg_jni_arm_class_build_gate(Pkg + "ValueB");
        background import(p1, "ValueA", q1);
        background parse_b(p3, q2);
        wait_build("ValueA");
        wait_build("ValueB");
        Jni::org::qore::jni::dbg_jni_release_class_build_gate(Pkg + "ValueA");
        wait_waiter("ValueB");
        Jni::org::qore::jni::dbg_jni_release_class_build_gate(Pkg + "ValueB");
        result("thread 1", q1);
        result("thread 2", q2);
        printf("result: mutual events: %s\n", events(2));
        program_result("ValueB::A kind", p3, "Jni::org::qore::jni::dbg_jni_class_member_kind",
            "Jni::org::qore::jni::test::ValueB", "A");
        program_result("b()", p3, "b");
        break;
    }
    case "chain": {
        # negative: thread 2 waits for a class that thread 1 creates, with no cycle; both complete
        Jni::org::qore::jni::dbg_jni_arm_class_build_gate(Pkg + "CrossA");
        background import(p1, "CrossA", q1);
        wait_build("CrossA");
        background import(p2, "CrossA", q2);
        wait_waiter("CrossA");
        Jni::org::qore::jni::dbg_jni_release_class_build_gate(Pkg + "CrossA");
        result("thread 1", q1);
        result("thread 2", q2);
        break;
    }
    case "wake-throw": {
        # thread 2 is woken from its wait for B and fails with the class map lock released (a failed superclass is not
        # relaxed, unlike a member type); its wait and its creation of C are removed with the lock held again, which
        # wakes thread 3, and the lock is released once
        code import_fail = sub (Program p, string cls, Queue q) {
            try {
                Jni::org::qore::jni::dbg_jni_fail_point("class-wake");
                p.issueModuleCmd("jni", "import org.qore.jni.test." + cls);
                q.push("ok");
            } catch (hash<ExceptionInfo> ex) {
                q.push(ex.err + ": " + ex.desc);
            }
        };
        Queue q3();
        Jni::org::qore::jni::dbg_jni_arm_class_build_gate(Pkg + "B");
        background import(p1, "B", q1);
        # thread 1 has installed the marker of B
        wait_build("B");
        background import_fail(p2, "C", q2);
        # thread 2 creates C and waits for its superclass B
        wait_waiter("B");
        background import(p1, "C", q3);
        # thread 3 waits for C, which thread 2 creates
        wait_waiter("C");
        Jni::org::qore::jni::dbg_jni_release_class_build_gate(Pkg + "B");
        result("thread 1", q1);
        result("thread 2", q2);
        result("thread 3", q3);
        # the failed thread can import the class, and another thread can create a class with the lock
        background import(p2, "C", q2);
        result("thread 2 again", q2);
        background import(p1, "ValueA", q1);
        result("thread 4", q1);
        break;
    }
    case "handoff": {
        # a creation that ends while a thread that waited for it has not run yet: thread 2 waits for HandoffX, which
        # thread 1 creates, in the creation of HandoffY, to convert the value of HandoffY::X; once HandoffX is created,
        # thread 2 is held before it runs again,
        # and thread 1 then needs HandoffY, which thread 2 creates: it waits, as thread 2 no longer waits for it (a
        # wait for an ended creation was a false cycle)
        Queue go();
        code t1 = sub () {
            try {
                p1.issueModuleCmd("jni", "import org.qore.jni.test.HandoffX");
                q1.push("ok");
            } catch (hash<ExceptionInfo> ex) {
                q1.push(ex.err + ": " + ex.desc);
            }
            go.get();
            try {
                p1.issueModuleCmd("jni", "import org.qore.jni.test.HandoffY");
                q1.push("ok");
            } catch (hash<ExceptionInfo> ex) {
                q1.push(ex.err + ": " + ex.desc);
            }
        };
        Jni::org::qore::jni::dbg_jni_arm_class_build_gate(Pkg + "HandoffX");
        Jni::org::qore::jni::dbg_jni_arm_class_wake_gate(Pkg + "HandoffX");
        background t1();
        # thread 1 has installed the marker of HandoffX
        wait_build("HandoffX");
        background import(p2, "HandoffY", q2);
        # thread 2 waits for HandoffX
        wait_waiter("HandoffX");
        Jni::org::qore::jni::dbg_jni_release_class_build_gate(Pkg + "HandoffX");
        # thread 1 has created HandoffX; thread 2 is woken and held before it runs again
        result("thread 1 (HandoffX)", q1);
        wait_wake("HandoffX");
        go.push(True);
        # thread 1 waits for HandoffY, which thread 2 creates
        wait_waiter("HandoffY");
        Jni::org::qore::jni::dbg_jni_release_class_wake_gate(Pkg + "HandoffX");
        result("thread 1 (HandoffY)", q1);
        result("thread 2", q2);
        break;
    }
    case "handed": {
        # thread 2 creates HandedB, whose superclass HandedS has a method returning HandedB; thread 1 creates HandedA,
        # which has a method returning HandedB.  The classes named in the method signatures are not created in the
        # builds (qore#7703): the partial class of HandedB is not given to HandedS, and thread 1 does not wait for
        # HandedB (before, it did, and thread 2 was then refused for a cycle and published HandedB without its own
        # members, qore#7985)
        Jni::org::qore::jni::dbg_jni_arm_class_build_gate(Pkg + "HandedA");
        Jni::org::qore::jni::dbg_jni_arm_class_build_gate(Pkg + "HandedB");
        background import_poke(p1, "HandedA", q1);
        background import_poke(p2, "HandedB", q2);
        wait_build("HandedA");
        wait_build("HandedB");
        Jni::org::qore::jni::dbg_jni_release_class_build_gate(Pkg + "HandedA");
        # thread 1 ends while thread 2 is held with HandedB in progress
        printf("result: handed events: %s\n", events(1));
        Jni::org::qore::jni::dbg_jni_release_class_build_gate(Pkg + "HandedB");
        result("thread 1", q1);
        result("thread 2", q2);
        # the class of HandedB that a later import gets has its getA() method; checked in another Program, as p2 is
        # parsed below
        Program p3(PO_NEW_STYLE | PO_REQUIRE_TYPES | PO_STRICT_ARGS);
        p3.issueModuleCmd("jni", "import org.qore.jni.test.HandedB");
        p3.parse("string sub handed_get_a() { Jni::org::qore::jni::test::HandedB b(); try { "
            "call_object_method(b, \"getA\"); return \"present\"; } catch (hash<ExceptionInfo> ex) { "
            "return ex.err; } }", "handed");
        printf("result: handed getA: %s\n", p3.callFunction("handed_get_a"));
        break;
    }
    case "cross": {
        Jni::org::qore::jni::dbg_jni_arm_class_build_gate(Pkg + "CrossZ");
        background import(p1, "CrossZ", q1);
        # thread 1 has installed the marker of CrossZ
        wait_build("CrossZ");
        background import(p2, "CrossC", q2);
        # thread 2 waits for its superclass CrossZ
        wait_waiter("CrossZ");
        # thread 1 adds the members of CrossZ; CrossA, named in the signature of make(), is not created in its build
        Jni::org::qore::jni::dbg_jni_release_class_build_gate(Pkg + "CrossZ");
        result("thread 1", q1);
        result("thread 2", q2);
        break;
    }
    default:
        printf("unknown case %y\n", ARGV[0]);
        exit(1);
}
Jni::org::qore::jni::dbg_jni_clear_class_build_gates();

# the classes are complete and usable in both Programs, also the class whose creation was refused, which is created
# again now that no other thread creates a class
foreach Program p in ((p1, p2)) {
    foreach string cls in ("MutualA", "MutualB", "CrossZ", "CrossC", "CrossA", "ValueA", "ValueB") {
        p.issueModuleCmd("jni", "import org.qore.jni.test." + cls);
    }
}
string code = "
bool sub check() {
    Jni::org::qore::jni::test::MutualA a();
    Jni::org::qore::jni::test::MutualB b = a.getB();
    Jni::org::qore::jni::test::CrossZ z();
    Jni::org::qore::jni::test::CrossA ca = z.make();
    return (b.getA() instanceof Jni::org::qore::jni::test::MutualA)
        && (ca instanceof Jni::org::qore::jni::test::CrossC)
        && (ca instanceof Jni::org::qore::jni::test::CrossZ)
        && Jni::org::qore::jni::test::ValueA::B.name() == \"ValueB\"
        && Jni::org::qore::jni::test::ValueB::A.name() == \"ValueA\";
}
";
p1.parse(code, "p1");
p2.parse(code, "p2");
printf("result: p1: %y\n", p1.callFunction("check"));
printf("result: p2: %y\n", p2.callFunction("check"));
printf("end\n");

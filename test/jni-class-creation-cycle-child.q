#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The child of test/jni-class-creation-cycle.qtest, run with qore-jni-test.jar on the JVM's classpath and the case as
# its argument.  Two threads create the Qore classes of Java classes that need each other, in an order that the class
# build gates of the module make deterministic:
# - "mutual": MutualA and MutualB refer to each other in method signatures; thread 1 creates MutualA and thread 2
#   MutualB; thread 1 is released first and waits for MutualB, then thread 2 is released and needs MutualA
# - "cross": CrossZ has a method returning CrossA, which extends CrossC, which extends CrossZ; thread 1 creates
#   CrossZ and is held, thread 2 creates CrossC and waits for its superclass CrossZ, then thread 1 is released and
#   needs CrossC (the superclass of CrossA)
# - "wake-throw": thread 2 creates C and waits for its superclass B, which thread 1 creates; thread 3 waits for C;
#   thread 2 fails once it is woken, while the class map lock is released (the "class-wake" fail point): the lock is
#   held again before its wait and its creation of C are removed, and thread 3 then creates C
# Each thread prints its result ("ok" or the exception) as a "result: " line; a thread that has no result within the
# timeout is blocked, and the child then exits with status 1.  Prints "end" at its end.

%modern
%prepend-module-path "${SCRIPT_DIR}/../build"

%requires jni

const Timeout = 2m;
const Pkg = "org/qore/jni/test/";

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
        Jni::org::qore::jni::dbg_jni_arm_class_build_gate(Pkg + "MutualA");
        Jni::org::qore::jni::dbg_jni_arm_class_build_gate(Pkg + "MutualB");
        background import(p1, "MutualA", q1);
        background import(p2, "MutualB", q2);
        # each thread has installed the marker of its class
        Jni::org::qore::jni::dbg_jni_wait_class_build_gate(Pkg + "MutualA");
        Jni::org::qore::jni::dbg_jni_wait_class_build_gate(Pkg + "MutualB");
        # thread 1 adds the members of MutualA and waits for MutualB
        Jni::org::qore::jni::dbg_jni_release_class_build_gate(Pkg + "MutualA");
        Jni::org::qore::jni::dbg_jni_wait_class_create_waiter(Pkg + "MutualB");
        # thread 2 adds the members of MutualB and needs MutualA
        Jni::org::qore::jni::dbg_jni_release_class_build_gate(Pkg + "MutualB");
        result("thread 1", q1);
        result("thread 2", q2);
        break;
    }
    case "mutual-handler": {
        # as "mutual", but thread 2 needs MutualB while it parses code, through the class handler of the namespace of a
        # wildcard import, which the Qore library calls and which cannot raise an exception
        p2.issueModuleCmd("jni", "import org.qore.jni.test.*");
        code parse_b = sub (Program p, Queue q) {
            try {
                p.parse("int sub b() { Jni::org::qore::jni::test::MutualB b(); return b.getA() ? 1 : 0; }", "b");
                q.push("ok");
            } catch (hash<ExceptionInfo> ex) {
                q.push(ex.err + ": " + ex.desc);
            }
        };
        Jni::org::qore::jni::dbg_jni_arm_class_build_gate(Pkg + "MutualA");
        Jni::org::qore::jni::dbg_jni_arm_class_build_gate(Pkg + "MutualB");
        background import(p1, "MutualA", q1);
        background parse_b(p2, q2);
        Jni::org::qore::jni::dbg_jni_wait_class_build_gate(Pkg + "MutualA");
        Jni::org::qore::jni::dbg_jni_wait_class_build_gate(Pkg + "MutualB");
        Jni::org::qore::jni::dbg_jni_release_class_build_gate(Pkg + "MutualA");
        Jni::org::qore::jni::dbg_jni_wait_class_create_waiter(Pkg + "MutualB");
        Jni::org::qore::jni::dbg_jni_release_class_build_gate(Pkg + "MutualB");
        result("thread 1", q1);
        result("thread 2", q2);
        break;
    }
    case "chain": {
        # negative: thread 2 waits for a class that thread 1 creates, with no cycle; both complete
        Jni::org::qore::jni::dbg_jni_arm_class_build_gate(Pkg + "CrossA");
        background import(p1, "CrossA", q1);
        Jni::org::qore::jni::dbg_jni_wait_class_build_gate(Pkg + "CrossA");
        background import(p2, "CrossA", q2);
        Jni::org::qore::jni::dbg_jni_wait_class_create_waiter(Pkg + "CrossA");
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
        Jni::org::qore::jni::dbg_jni_wait_class_build_gate(Pkg + "B");
        background import_fail(p2, "C", q2);
        # thread 2 creates C and waits for its superclass B
        Jni::org::qore::jni::dbg_jni_wait_class_create_waiter(Pkg + "B");
        background import(p1, "C", q3);
        # thread 3 waits for C, which thread 2 creates
        Jni::org::qore::jni::dbg_jni_wait_class_create_waiter(Pkg + "C");
        Jni::org::qore::jni::dbg_jni_release_class_build_gate(Pkg + "B");
        result("thread 1", q1);
        result("thread 2", q2);
        result("thread 3", q3);
        # the failed thread can import the class, and another thread can create a class with the lock
        background import(p2, "C", q2);
        result("thread 2 again", q2);
        background import(p1, "MutualA", q1);
        result("thread 4", q1);
        break;
    }
    case "handoff": {
        # a creation that ends while a thread that waited for it has not run yet: thread 2 waits for HandoffX, which
        # thread 1 creates, in the creation of HandoffY; once HandoffX is created, thread 2 is held before it runs again,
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
        Jni::org::qore::jni::dbg_jni_wait_class_build_gate(Pkg + "HandoffX");
        background import(p2, "HandoffY", q2);
        # thread 2 waits for HandoffX
        Jni::org::qore::jni::dbg_jni_wait_class_create_waiter(Pkg + "HandoffX");
        Jni::org::qore::jni::dbg_jni_release_class_build_gate(Pkg + "HandoffX");
        # thread 1 has created HandoffX; thread 2 is woken and held before it runs again
        result("thread 1 (HandoffX)", q1);
        Jni::org::qore::jni::dbg_jni_wait_class_wake_gate(Pkg + "HandoffX");
        go.push(True);
        # thread 1 waits for HandoffY, which thread 2 creates
        Jni::org::qore::jni::dbg_jni_wait_class_create_waiter(Pkg + "HandoffY");
        Jni::org::qore::jni::dbg_jni_release_class_wake_gate(Pkg + "HandoffX");
        result("thread 1 (HandoffY)", q1);
        result("thread 2", q2);
        break;
    }
    case "handed": {
        # the refused creation had given its partial class to another class: thread 2 creates HandedB, whose
        # superclass HandedS has a method returning HandedB (the partial class of HandedB is given to HandedS); thread 1
        # creates HandedA and waits for HandedB; thread 2 then needs HandedA and is refused: HandedB is published as it
        # is, without its own members (qore#7985), and a later import gets that class
        Jni::org::qore::jni::dbg_jni_arm_class_build_gate(Pkg + "HandedA");
        Jni::org::qore::jni::dbg_jni_arm_class_build_gate(Pkg + "HandedB");
        background import(p1, "HandedA", q1);
        background import(p2, "HandedB", q2);
        Jni::org::qore::jni::dbg_jni_wait_class_build_gate(Pkg + "HandedA");
        Jni::org::qore::jni::dbg_jni_wait_class_build_gate(Pkg + "HandedB");
        Jni::org::qore::jni::dbg_jni_release_class_build_gate(Pkg + "HandedA");
        Jni::org::qore::jni::dbg_jni_wait_class_create_waiter(Pkg + "HandedB");
        Jni::org::qore::jni::dbg_jni_release_class_build_gate(Pkg + "HandedB");
        result("thread 1", q1);
        result("thread 2", q2);
        # the class of HandedB that a later import gets has no getA() method; checked in another Program, as p2 is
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
        Jni::org::qore::jni::dbg_jni_wait_class_build_gate(Pkg + "CrossZ");
        background import(p2, "CrossC", q2);
        # thread 2 waits for its superclass CrossZ
        Jni::org::qore::jni::dbg_jni_wait_class_create_waiter(Pkg + "CrossZ");
        # thread 1 adds the members of CrossZ, creates CrossA, and needs its superclass CrossC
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
    foreach string cls in ("MutualA", "MutualB", "CrossZ", "CrossC", "CrossA") {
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
        && (ca instanceof Jni::org::qore::jni::test::CrossZ);
}
";
p1.parse(code, "p1");
p2.parse(code, "p2");
printf("result: p1: %y\n", p1.callFunction("check"));
printf("result: p2: %y\n", p2.callFunction("check"));
printf("end\n");

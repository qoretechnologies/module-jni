#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The child of test/jni-class-pending-type.qtest, run with the case as its first argument; a case that imports the
# test classes globally is run with qore-jni-test.jar on the JVM's classpath, and a case that imports them into a
# Program gets the path of the jar as its second argument.  Threads that import classes are ordered with the class
# build gates of a debug build of the module; each result is printed as a "result: <label>: <value>" line.  A wait
# that does not end within its bound (the threads are blocked: a test failure) prints a "hang:" line and exits with
# status 1; "end" is printed at the end.

%modern
%prepend-module-path "${SCRIPT_DIR}/../build"

%requires jni

#! the bound of a wait: a hang guard, which no case reaches when it passes
const Guard = 60000;
const Pkg = "org/qore/jni/test/";
const Ns = "Jni::org::qore::jni::test::";

#! prints a result
sub result(string label, auto value) {
    printf("result: %s: %s\n", label, value.typeCode() == NT_STRING ? value : sprintf("%y", value));
}

#! ends the child if a wait did not end within its bound
sub guard(bool ok, string label) {
    if (!ok) {
        printf("hang: %s\n", label);
        printf("end\n");
        exit(1);
    }
}

#! prints the result of a thread, or ends the child if it has none within the bound
sub thread_result(string label, Queue q) {
    try {
        result(label, q.get(Guard));
    } catch (hash<ExceptionInfo> ex) {
        guard(False, label + ": " + ex.err + ": " + ex.desc);
    }
}

#! imports a class into a Program and returns "ok" or the exception
string sub import(Program p, string cls) {
    try {
        p.issueModuleCmd("jni", "import org.qore.jni.test." + cls);
        return "ok";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + ": " + ex.desc;
    }
}

#! runs code and returns its value, or the exception as a string
auto sub run(code c) {
    try {
        return c();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + ": " + ex.desc;
    }
}

#! imports a class in a thread and pushes its result, then counts a poke
sub import_poke(Program p, string cls, Queue q) {
    string rv = import(p, cls);
    Jni::org::qore::jni::dbg_jni_class_create_poke();
    q.push(rv);
}

#! returns the events since the start as a string with the counts that the cases compare
string sub events(int count) {
    hash<auto> h = Jni::org::qore::jni::dbg_jni_class_create_events(count, Guard);
    guard(!h.timeout, sprintf("%d class creation event(s): %y", count, h));
    return sprintf("waits %d pokes %d refusals %d", h.waits, h.pokes, h.refusals);
}

#! returns a new Program with the given code parsed
Program sub program(*string code) {
    Program p(PO_NEW_STYLE | PO_STRICT_ARGS);
    if (code) {
        p.parse(code, "code");
    }
    return p;
}

#! returns the kind of a member of a class imported into a Program: "constant" or "other"
string sub kind(Program p, string cls, string name) {
    # called in the Program, where the class is found
    return p.callFunction("Jni::org::qore::jni::dbg_jni_class_member_kind", Ns + cls, name);
}

#! code that checks PartialArgsFactory and PartialArgsFactoryChild (qore#8439)
const FactoryCode = "string sub make(auto a) {
    Jni::org::qore::jni::test::PartialArgsFactory f();
    auto c = f.child();
    return c.make(a);
}
string sub make2() {
    Jni::org::qore::jni::test::PartialArgsFactory f();
    return f.child().make(1, \"x\");
}";

#! code that uses PtDep through PtUseA
const UseACode = "string sub use_a() {
    Jni::org::qore::jni::test::PtUseA a();
    Jni::org::qore::jni::test::PtDep d = a.dep();
    return a.take(d);
}";

#! code that uses PtDep through PtUseB
const UseBCode = "string sub use_b() {
    Jni::org::qore::jni::test::PtUseB b();
    Jni::org::qore::jni::test::PtDep d = b.dep();
    return b.take(d);
}";

#! prints the results of the calls of FactoryCode in a Program
sub factory_results(string label, Program p) {
    result(label + " make(\"s\")", run(auto sub () { return p.callFunction("make", "s"); }));
    result(label + " make(1)", run(auto sub () { return p.callFunction("make", 1); }));
    result(label + " make(1, \"x\")", run(auto sub () { return p.callFunction("make2"); }));
}

string case_name = shift ARGV;
# the execution mode of the %modern Programs of this process, which the test checks against the one given to its own
# process; a Program takes its execution mode when its code is committed
{
    Program mode_pgm();
    mode_pgm.parse("%modern\nint sub f() { return 1; }\n", "exec-mode");
    printf("result: exec mode: %d\n", mode_pgm.getExecMode());
}
switch (case_name) {
    case "8439": {
        # the parent class is imported first, or the subclass is: the subclass gets the methods of its parent class
        Program p = program();
        list<string> classes = ("PartialArgsFactory", "PartialArgsFactoryChild");
        if (ARGV[0] == "child") {
            classes = reverse(classes);
        }
        foreach string cls in (classes) {
            result("import " + cls, import(p, cls));
        }
        p.parse(FactoryCode, "factory");
        factory_results("p", p);
        break;
    }

    case "publish-race": {
        # thread 1 is held after PartialArgsFactory has its members and before it is published: the subclass named in
        # its method signature is not created (it has a pending class type); thread 2 then creates the subclass and
        # waits for its parent class
        Program p1 = program();
        Program p2 = program();
        Queue q1();
        Queue q2();
        Jni::org::qore::jni::dbg_jni_arm_class_publish_gate(Pkg + "PartialArgsFactory");
        background import_poke(p1, "PartialArgsFactory", q1);
        guard(Jni::org::qore::jni::dbg_jni_wait_class_publish_gate(Pkg + "PartialArgsFactory", Guard),
            "publication gate of PartialArgsFactory");
        result("child state", Jni::org::qore::jni::dbg_jni_class_state(Pkg + "PartialArgsFactoryChild"));
        result("child pending", Jni::org::qore::jni::dbg_jni_pending_class_state(Pkg + "PartialArgsFactoryChild"));
        background import_poke(p2, "PartialArgsFactoryChild", q2);
        result("events", events(1));
        Jni::org::qore::jni::dbg_jni_release_class_publish_gate(Pkg + "PartialArgsFactory");
        thread_result("thread 1", q1);
        thread_result("thread 2", q2);
        result("child pending after", Jni::org::qore::jni::dbg_jni_pending_class_state(
            Pkg + "PartialArgsFactoryChild"));
        result("import p1", import(p1, "PartialArgsFactoryChild"));
        result("import p2", import(p2, "PartialArgsFactory"));
        p1.parse(FactoryCode, "factory");
        p2.parse(FactoryCode, "factory");
        factory_results("p1", p1);
        factory_results("p2", p2);
        break;
    }

    case "value": {
        # thread 1 is held before PtValA is published; PtValB, named in its method signature, is not created; thread 2
        # creates PtValB, whose constant INSTANCE is an object of PtValA: it waits for PtValA, and the constant then
        # has an object of the complete class
        Program p1 = program();
        Program p2 = program();
        Queue q1();
        Queue q2();
        Jni::org::qore::jni::dbg_jni_arm_class_publish_gate(Pkg + "PtValA");
        background import_poke(p1, "PtValA", q1);
        guard(Jni::org::qore::jni::dbg_jni_wait_class_publish_gate(Pkg + "PtValA", Guard),
            "publication gate of PtValA");
        result("B state", Jni::org::qore::jni::dbg_jni_class_state(Pkg + "PtValB"));
        background import_poke(p2, "PtValB", q2);
        result("events", events(1));
        Jni::org::qore::jni::dbg_jni_release_class_publish_gate(Pkg + "PtValA");
        thread_result("thread 1", q1);
        thread_result("thread 2", q2);
        result("INSTANCE kind", kind(p2, "PtValB", "INSTANCE"));
        result("import A", import(p2, "PtValA"));
        p2.parse("string sub name() { return Jni::org::qore::jni::test::PtValB::INSTANCE.name(); }
string sub typed() { Jni::org::qore::jni::test::PtValA a = Jni::org::qore::jni::test::PtValB::INSTANCE;
    return sprintf(\"%s %y\", a.name(), a instanceof Jni::org::qore::jni::test::PtValA); }", "value");
        result("INSTANCE name", run(auto sub () { return p2.callFunction("name"); }));
        # the value has the complete class of PtValA, whose type accepts it
        result("INSTANCE typed", run(auto sub () { return p2.callFunction("typed"); }));
        break;
    }

    case "enum": {
        # the enum is imported first, or the class of the body of PLUS is
        Program p = program();
        if (ARGV[0] == "body") {
            result("import PtOp$1", import(p, "PtOp$1"));
        }
        result("import PtOp", import(p, "PtOp"));
        result("PLUS kind", kind(p, "PtOp", "PLUS"));
        result("TIMES kind", kind(p, "PtOp", "TIMES"));
        p.parse("auto sub plus() { return Jni::org::qore::jni::test::PtOp::PLUS; }
auto sub times() { return Jni::org::qore::jni::test::PtOp::TIMES; }
bool sub same() { return Jni::org::qore::jni::test::PtOp::PLUS == Jni::org::qore::jni::test::PtOp::PLUS; }
bool sub is_op() { return Jni::org::qore::jni::test::PtOp::PLUS instanceof Jni::org::qore::jni::test::PtOp; }",
            "enum");
        result("PLUS apply", run(auto sub () { return p.callFunction("plus").apply(2, 3); }));
        result("TIMES apply", run(auto sub () { return p.callFunction("times").apply(2, 3); }));
        result("PLUS same", run(auto sub () { return p.callFunction("same"); }));
        result("PLUS is PtOp", run(auto sub () { return p.callFunction("is_op"); }));
        result("PLUS name", run(auto sub () { return p.callFunction("plus").name(); }));
        # a constant of a Program, a hash constant, a class constant and a case of a switch statement take the values
        # of TIMES and of PLUS; the static variable is read when the constant's expression is evaluated
        foreach string field in ("TIMES", "PLUS") {
            Program pc = program();
            result("import " + field, import(pc, "PtOp"));
            result("const " + field, run(auto sub () {
                pc.parse("const X = Jni::org::qore::jni::test::PtOp::" + field + ";
const H = {\"op\": Jni::org::qore::jni::test::PtOp::" + field + "};
class C {
    const Y = Jni::org::qore::jni::test::PtOp::" + field + ";
}
string sub x() {
    string c;
    switch (X) {
        case Jni::org::qore::jni::test::PtOp::" + field + ": c = \"case\"; break;
        default: c = \"default\";
    }
    return sprintf(\"%d %y %y %y %s\", X.apply(2, 3), X == Jni::org::qore::jni::test::PtOp::" + field + ",
        H.op == X, C::Y == X, c);
}", "const");
                return pc.callFunction("x");
            }));
        }
        break;
    }

    case "same-thread": {
        # classes that name each other in method signatures, and a class whose method returns a subclass that
        # returns it, imported on one thread
        Program p = program();
        result("import MutualA", import(p, "MutualA"));
        result("import CrossZ", import(p, "CrossZ"));
        result("import MutualB", import(p, "MutualB"));
        result("import CrossA", import(p, "CrossA"));
        p.parse("bool sub check() {
    Jni::org::qore::jni::test::MutualA a();
    Jni::org::qore::jni::test::MutualB b = a.getB();
    Jni::org::qore::jni::test::CrossZ z();
    Jni::org::qore::jni::test::CrossA ca = z.make();
    return (b.getA() instanceof Jni::org::qore::jni::test::MutualA)
        && (ca instanceof Jni::org::qore::jni::test::CrossC) && (ca instanceof Jni::org::qore::jni::test::CrossZ);
}", "check");
        result("check", run(auto sub () { return p.callFunction("check"); }));
        foreach string cls in ("MutualB", "CrossA") {
            result(cls + " pending", Jni::org::qore::jni::dbg_jni_pending_class_state(Pkg + cls));
        }
        result("events", events(0));
        break;
    }

    case "cross-thread": {
        # two threads create MutualA and MutualB, which name each other in method signatures: neither waits for the
        # other
        Program p1 = program();
        Program p2 = program();
        Queue q1();
        Queue q2();
        Jni::org::qore::jni::dbg_jni_arm_class_build_gate(Pkg + "MutualA");
        Jni::org::qore::jni::dbg_jni_arm_class_build_gate(Pkg + "MutualB");
        background import_poke(p1, "MutualA", q1);
        background import_poke(p2, "MutualB", q2);
        guard(Jni::org::qore::jni::dbg_jni_wait_class_build_gate(Pkg + "MutualA", Guard), "build gate of MutualA");
        guard(Jni::org::qore::jni::dbg_jni_wait_class_build_gate(Pkg + "MutualB", Guard), "build gate of MutualB");
        # thread 1 adds the members of MutualA while thread 2 is held with MutualB in progress
        Jni::org::qore::jni::dbg_jni_release_class_build_gate(Pkg + "MutualA");
        result("events", events(1));
        Jni::org::qore::jni::dbg_jni_release_class_build_gate(Pkg + "MutualB");
        thread_result("thread 1", q1);
        thread_result("thread 2", q2);
        result("events after", events(2));
        foreach Program p in ((p1, p2)) {
            import(p, "MutualA");
            import(p, "MutualB");
            p.parse("bool sub check() { Jni::org::qore::jni::test::MutualA a(); "
                "return a.getB().getA() instanceof Jni::org::qore::jni::test::MutualA; }", "check");
        }
        result("p1", run(auto sub () { return p1.callFunction("check"); }));
        result("p2", run(auto sub () { return p2.callFunction("check"); }));
        break;
    }

    case "fail-retry": {
        # the build of the subclass, created once PartialArgsFactory is published, fails once it has its members: the
        # parent class is complete, and the pending class type of the subclass stays unbound until it is created
        Program p = program();
        Jni::org::qore::jni::dbg_jni_fail_point("class-populate", 1);
        result("import", import(p, "PartialArgsFactory"));
        Jni::org::qore::jni::dbg_jni_fail_point();
        result("child state", Jni::org::qore::jni::dbg_jni_class_state(Pkg + "PartialArgsFactoryChild"));
        result("child pending", Jni::org::qore::jni::dbg_jni_pending_class_state(Pkg + "PartialArgsFactoryChild"));
        result("import child", import(p, "PartialArgsFactoryChild"));
        result("child pending after", Jni::org::qore::jni::dbg_jni_pending_class_state(
            Pkg + "PartialArgsFactoryChild"));
        p.parse(FactoryCode + "\nstring sub take() { Jni::org::qore::jni::test::PartialArgsFactory f(); "
            "Jni::org::qore::jni::test::PartialArgsFactoryChild c = f.child(); return c.make(\"s\"); }", "factory");
        factory_results("p", p);
        result("typed", run(auto sub () { return p.callFunction("take"); }));
        break;
    }

    case "bind-fail": {
        # the binding of the pending class type of PartialArgsFactoryChild, created once PartialArgsFactory is
        # published, fails with the class map lock held, in the check of the binding ("check") or in the binding
        # itself ("bind"): the warning is printed once, after the lock is released
        Program p = program();
        hash<auto> before = Jni::org::qore::jni::dbg_jni_class_map_warning_counts();
        Jni::org::qore::jni::dbg_jni_fail_point("pending-bind", ARGV[0] == "bind" ? 1 : 0);
        result("import", import(p, "PartialArgsFactory"));
        Jni::org::qore::jni::dbg_jni_fail_point();
        hash<auto> after = Jni::org::qore::jni::dbg_jni_class_map_warning_counts();
        result("after unlock", after.after_unlock - before.after_unlock);
        result("locked", after.locked - before.locked);
        result("child state", Jni::org::qore::jni::dbg_jni_class_state(Pkg + "PartialArgsFactoryChild"));
        result("child pending", Jni::org::qore::jni::dbg_jni_pending_class_state(Pkg + "PartialArgsFactoryChild"));
        # the names of compound types that name the unbound pending class type as a whole name, and that do not (a
        # longer name that starts with its path, also with a non-ASCII character, or a path that ends with it)
        # the path of a class type, as libqore gives it
        string path = "::" + Ns + "PartialArgsFactoryChild";
        foreach hash<auto> t in ({"label": "list", "name": "list<" + path + ">"},
                {"label": "or nothing", "name": "*list<" + path + ">"},
                {"label": "hash", "name": "hash<string, " + path + ">"},
                {"label": "longer", "name": "list<" + path + "Builder>"},
                {"label": "longer utf-8", "name": "list<" + path + "Ä>"},
                {"label": "suffix", "name": "list<::Other" + path + ">"}) {
            result("names " + t.label, Jni::org::qore::jni::dbg_jni_type_name_names_unbound_pending(t.name));
        }
        # importing the class, which is already created, makes no new warning
        result("import child", import(p, "PartialArgsFactoryChild"));
        result("child pending after", Jni::org::qore::jni::dbg_jni_pending_class_state(
            Pkg + "PartialArgsFactoryChild"));
        hash<auto> end = Jni::org::qore::jni::dbg_jni_class_map_warning_counts();
        result("after unlock end", end.after_unlock - before.after_unlock);
        break;
    }

    case "same-deferred": {
        # two threads name PtDep in the method signatures of the classes that they create: it has one pending class
        # type, bound once to the one class created
        Program p1 = program();
        Program p2 = program();
        Queue q1();
        Queue q2();
        Jni::org::qore::jni::dbg_jni_arm_class_publish_gate(Pkg + "PtUseA");
        Jni::org::qore::jni::dbg_jni_arm_class_publish_gate(Pkg + "PtUseB");
        background import_poke(p1, "PtUseA", q1);
        background import_poke(p2, "PtUseB", q2);
        guard(Jni::org::qore::jni::dbg_jni_wait_class_publish_gate(Pkg + "PtUseA", Guard),
            "publication gate of PtUseA");
        guard(Jni::org::qore::jni::dbg_jni_wait_class_publish_gate(Pkg + "PtUseB", Guard),
            "publication gate of PtUseB");
        result("dep state", Jni::org::qore::jni::dbg_jni_class_state(Pkg + "PtDep"));
        result("dep pending", Jni::org::qore::jni::dbg_jni_pending_class_state(Pkg + "PtDep"));
        Jni::org::qore::jni::dbg_jni_release_class_publish_gate(Pkg + "PtUseA");
        thread_result("thread 1", q1);
        result("dep pending after 1", Jni::org::qore::jni::dbg_jni_pending_class_state(Pkg + "PtDep"));
        Jni::org::qore::jni::dbg_jni_release_class_publish_gate(Pkg + "PtUseB");
        thread_result("thread 2", q2);
        result("events", events(2));
        import(p1, "PtDep");
        import(p2, "PtDep");
        p1.parse(UseACode, "use");
        p2.parse(UseBCode, "use");
        result("p1", run(auto sub () { return p1.callFunction("use_a"); }));
        result("p2", run(auto sub () { return p2.callFunction("use_b"); }));
        break;
    }

    case "drain-race": {
        # thread 2 creates PtDep while thread 1, which named it in a method signature of PtUseA, is held before its
        # publication; thread 1 does not create it or wait for it once it is published, and thread 2 binds its
        # pending class type
        Program p1 = program();
        Program p2 = program();
        Queue q1();
        Queue q2();
        Jni::org::qore::jni::dbg_jni_arm_class_publish_gate(Pkg + "PtUseA");
        background import_poke(p1, "PtUseA", q1);
        guard(Jni::org::qore::jni::dbg_jni_wait_class_publish_gate(Pkg + "PtUseA", Guard),
            "publication gate of PtUseA");
        result("dep state", Jni::org::qore::jni::dbg_jni_class_state(Pkg + "PtDep"));
        # armed once thread 1 has named PtDep
        Jni::org::qore::jni::dbg_jni_arm_class_build_gate(Pkg + "PtDep");
        background import_poke(p2, "PtDep", q2);
        guard(Jni::org::qore::jni::dbg_jni_wait_class_build_gate(Pkg + "PtDep", Guard), "build gate of PtDep");
        result("dep state 2", Jni::org::qore::jni::dbg_jni_class_state(Pkg + "PtDep"));
        Jni::org::qore::jni::dbg_jni_release_class_publish_gate(Pkg + "PtUseA");
        # thread 1 ends while thread 2 is held with PtDep in progress
        thread_result("thread 1", q1);
        result("dep pending held", Jni::org::qore::jni::dbg_jni_pending_class_state(Pkg + "PtDep"));
        Jni::org::qore::jni::dbg_jni_release_class_build_gate(Pkg + "PtDep");
        thread_result("thread 2", q2);
        result("dep pending after", Jni::org::qore::jni::dbg_jni_pending_class_state(Pkg + "PtDep"));
        result("events", events(2));
        import(p1, "PtDep");
        p1.parse(UseACode, "use");
        result("p1", run(auto sub () { return p1.callFunction("use_a"); }));
        break;
    }

    case "existing": {
        # a class that exists is returned for the type: it has no pending class type
        Program p = program();
        result("import PtDep", import(p, "PtDep"));
        result("import PtUseA", import(p, "PtUseA"));
        result("dep pending", Jni::org::qore::jni::dbg_jni_pending_class_state(Pkg + "PtDep"));
        p.parse(UseACode, "use");
        result("use", run(auto sub () { return p.callFunction("use_a"); }));
        break;
    }

    case "hash": {
        # the signature hashes of the classes, which the compilation cache uses, in the given import order
        Program p = program();
        list<string> classes = ("PartialArgsFactory", "PartialArgsFactoryChild", "MutualA", "MutualB", "PtUseA",
            "PtDep");
        if (ARGV[0] == "reverse") {
            classes = reverse(classes);
        }
        foreach string cls in (classes) {
            import(p, cls);
        }
        foreach string cls in (sort(classes)) {
            result("hash " + cls, p.callFunction("Jni::org::qore::jni::dbg_jni_get_class_hash", Ns + cls));
        }
        break;
    }

    case "handler": {
        # thread 1 is held before PtUseA is published with PtDep's pending class type unbound; thread 2 parses code
        # that names PtDep, which the class handler of a wildcard import creates: it binds the pending class type
        Program p1 = program();
        Program p2 = program();
        p2.issueModuleCmd("jni", "import org.qore.jni.test.*");
        Queue q1();
        Jni::org::qore::jni::dbg_jni_arm_class_publish_gate(Pkg + "PtUseA");
        background import_poke(p1, "PtUseA", q1);
        guard(Jni::org::qore::jni::dbg_jni_wait_class_publish_gate(Pkg + "PtUseA", Guard),
            "publication gate of PtUseA");
        result("dep state", Jni::org::qore::jni::dbg_jni_class_state(Pkg + "PtDep"));
        Queue q2();
        background sub () {
            q2.push(run(auto sub () {
                p2.parse("string sub dep() { Jni::org::qore::jni::test::PtDep d(); return d.name(); }", "dep");
                return p2.callFunction("dep");
            }));
        }();
        thread_result("thread 2", q2);
        result("dep pending held", Jni::org::qore::jni::dbg_jni_pending_class_state(Pkg + "PtDep"));
        Jni::org::qore::jni::dbg_jni_release_class_publish_gate(Pkg + "PtUseA");
        thread_result("thread 1", q1);
        result("events", events(1));
        import(p1, "PtDep");
        p1.parse(UseACode, "use");
        result("p1", run(auto sub () { return p1.callFunction("use_a"); }));
        break;
    }

    case "callback": {
        # the static initializer of PtCbOuter, run when the class is loaded, calls Qore code with an object of its
        # subclass PtCbSub, whose class is built with PtCbOuter in the static initializer
        Program p = program("string sub pt_cb(object o) { return sprintf(\"%s %s\", o.className(), o.sub()); }");
        result("import", import(p, "PtCbOuter"));
        result("RESULT kind", kind(p, "PtCbOuter", "RESULT"));
        # the classes are used in another Program, as p is parsed
        Program pc = program();
        result("import sub", import(pc, "PtCbSub"));
        import(pc, "PtCbOuter");
        pc.parse("string sub get() { return Jni::org::qore::jni::test::PtCbOuter::RESULT; }
string sub sub_name() { Jni::org::qore::jni::test::PtCbSub s(); return s.sub() + \" \" + s.name(); }", "cb");
        result("RESULT", run(auto sub () { return pc.callFunction("get"); }));
        result("sub", run(auto sub () { return pc.callFunction("sub_name"); }));
        result("events", events(0));
        break;
    }

    case "nested-program": {
        # the static initializer of PtNestOuter, run in its build for Program pa (the class loader of a Program does
        # not initialize the class when it loads it), calls Qore code of pa that imports PtUseA into Program pb: the
        # build of PtUseA for pb is nested in the build of PtNestOuter for pa on the thread, and PtDep, which PtUseA
        # names, gets a pending class type of pb; the class of PtDep is not created in pa with the class loader of pb;
        # with PtNestOuterDep, the build for pa names PtDep after the nested build, and the class is created in pa
        string jar = shift ARGV;
        string outer = shift ARGV ?? "PtNestOuter";
        Program pb = program();
        pb.issueModuleCmd("jni", "add-classpath " + jar);
        Program pa = program("our Program pb;
our *string nested;
string sub pt_nest() {
    pb.issueModuleCmd(\"jni\", \"import org.qore.jni.test.PtUseA\");
    nested = \"ran\";
    return \"nested\";
}");
        pa.setGlobalVarValue("pb", pb);
        pa.issueModuleCmd("jni", "add-classpath " + jar);
        result("import", import(pa, outer));
        result("RESULT kind", kind(pa, outer, "RESULT"));
        result("nested", pa.getGlobalVariable("nested"));
        result("A PtDep state", pa.callFunction("Jni::org::qore::jni::dbg_jni_class_state", Pkg + "PtDep", True));
        result("B PtDep state", pb.callFunction("Jni::org::qore::jni::dbg_jni_class_state", Pkg + "PtDep", True));
        result("B PtDep pending", pb.callFunction("Jni::org::qore::jni::dbg_jni_pending_class_state", Pkg + "PtDep",
            True));
        # pb gets an object of PtDep, which PtUseA's types name: its class is created in pb, for the class loader of pb
        pb.parse("string sub use_a() {
    Jni::org::qore::jni::test::PtUseA a();
    auto d = a.dep();
    return a.take(d);
}", "use");
        result("B use", run(auto sub () { return pb.callFunction("use_a"); }));
        result("B PtDep pending after", pb.callFunction("Jni::org::qore::jni::dbg_jni_pending_class_state",
            Pkg + "PtDep", True));
        break;
    }

    case "program": {
        # the classes are imported into a Program, from its classpath: the pending class types are the Program's; the
        # hooks are called in the Program, where its classes are found
        string jar = shift ARGV;
        Program p = program();
        p.issueModuleCmd("jni", "add-classpath " + jar);
        if (ARGV[0] == "body") {
            result("import PtOp$1", import(p, "PtOp$1"));
        }
        foreach string cls in ("PtOp", "PtIface", "PtUseA") {
            result("import " + cls, import(p, cls));
        }
        foreach list<string> l in (("PtOp", "PLUS"), ("PtOp", "TIMES"), ("PtIface", "DEFAULT"), ("PtIface", "ONE")) {
            result(l[0] + "::" + l[1] + " kind", kind(p, l[0], l[1]));
        }
        result("PtDep pending", p.callFunction("Jni::org::qore::jni::dbg_jni_pending_class_state", Pkg + "PtDep",
            True));
        result("PtDep global pending", p.callFunction("Jni::org::qore::jni::dbg_jni_pending_class_state",
            Pkg + "PtDep"));
        result("PtDep state", p.callFunction("Jni::org::qore::jni::dbg_jni_class_state", Pkg + "PtDep", True));
        result("PtDep global state", p.callFunction("Jni::org::qore::jni::dbg_jni_class_state", Pkg + "PtDep"));
        result("import PtDep", import(p, "PtDep"));
        p.parse("int sub plus() { return Jni::org::qore::jni::test::PtOp::PLUS.apply(2, 3); }
int sub dflt() { return Jni::org::qore::jni::test::PtIface::DEFAULT.value(); }
int sub one() { return Jni::org::qore::jni::test::PtIface::ONE; }
bool sub same() { return Jni::org::qore::jni::test::PtIface::DEFAULT == Jni::org::qore::jni::test::PtIface::DEFAULT; }
" + UseACode, "program");
        result("PLUS apply", run(auto sub () { return p.callFunction("plus"); }));
        result("DEFAULT value", run(auto sub () { return p.callFunction("dflt"); }));
        result("ONE", run(auto sub () { return p.callFunction("one"); }));
        result("DEFAULT same", run(auto sub () { return p.callFunction("same"); }));
        result("use", run(auto sub () { return p.callFunction("use_a"); }));
        break;
    }

    case "program-placeholders": {
        # Programs whose pending class type of PtDep (named by PtUseA) is bound, deleted one after the other: the
        # placeholder class of a bound pending class type is no longer kept once its Program is deleted
        string jar = shift ARGV;
        list<int> counts = ();
        for (int i = 0; i < 3; ++i) {
            {
                Program p = program();
                p.issueModuleCmd("jni", "add-classpath " + jar);
                result("import " + i, import(p, "PtUseA"));
                result("import dep " + i, import(p, "PtDep"));
                result("pending " + i, p.callFunction("Jni::org::qore::jni::dbg_jni_pending_class_state",
                    Pkg + "PtDep", True));
            }
            counts += Jni::org::qore::jni::dbg_jni_pending_placeholder_count();
        }
        # the first Program can create global pending class types, which are kept; the others create none
        result("placeholders after", counts[1]);
        result("placeholders after last", counts[2]);
        break;
    }

    case "program-teardown": {
        # a Program with an unbound pending class type (the creation of PtDep, named by PtUseA, fails), and a child
        # Program created in it, are deleted, the parent Program first
        string jar = shift ARGV;
        Program p = program("Program sub child() { return new Program(PO_NEW_STYLE | PO_STRICT_ARGS); }");
        p.issueModuleCmd("jni", "add-classpath " + jar);
        Jni::org::qore::jni::dbg_jni_fail_point("class-populate", 1);
        result("import", import(p, "PtUseA"));
        Jni::org::qore::jni::dbg_jni_fail_point();
        result("pending", p.callFunction("Jni::org::qore::jni::dbg_jni_pending_class_state", Pkg + "PtDep", True));
        Program c = p.callFunction("child");
        # the child Program has the class of PtUseA, whose types name the parent Program's pending class type of
        # PtDep; the child Program has no pending class type of its own, and the class of PtDep that it imports is
        # the one of the class loader of the parent Program, which binds the parent Program's pending class type
        result("child pending", c.callFunction("Jni::org::qore::jni::dbg_jni_pending_class_state", Pkg + "PtDep",
            True));
        result("child import", import(c, "PtUseA"));
        result("child import dep", import(c, "PtDep"));
        c.parse(UseACode, "use");
        result("child use", run(auto sub () { return c.callFunction("use_a"); }));
        result("parent pending", p.callFunction("Jni::org::qore::jni::dbg_jni_pending_class_state", Pkg + "PtDep",
            True));
        # the parent Program is deleted first
        delete p;
        delete c;
        result("deleted", True);
        break;
    }

    default:
        printf("unknown case %y\n", case_name);
        exit(1);
}
printf("end\n");

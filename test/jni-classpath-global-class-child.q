#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# child of test/jni-classpath-global-class.qtest: the object of a constant of a class of the JVM's classpath has the
# global class, which a Program does not own, and a class built while its static initializer runs ("init" mode);
# prints "result: <label>: <value>" lines and "end"

%modern
%no-child-restrictions
%prepend-module-path "${SCRIPT_DIR}/../build"

%requires jni

const Ns = "Jni::org::qore::jni::test::";

string mode = shift ARGV;
# the execution mode of the %modern Programs of this process, which the test checks against the one given to its own
# process; a Program takes its execution mode when its code is committed
{
    Program mode_pgm();
    mode_pgm.parse("%modern\nint sub f() { return 1; }\n", "exec-mode");
    printf("result: exec mode: %d\n", mode_pgm.getExecMode());
}

sub result(string label, auto value) {
    printf("result: %s: %s\n", label, value);
}

#! returns a Program that imports the given classes
Program sub program(list<string> classes) {
    Program p(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS);
    if (mode == "nocp") {
        # the jar is not on the JVM's classpath: the classes are loaded by the class loader of the Program
        p.issueModuleCmd("jni", "add-classpath " + get_script_dir() + "qore-jni-test.jar");
    }
    foreach string c in (classes) {
        p.issueModuleCmd("jni", "import " + c);
    }
    return p;
}

sub init_case() {
    # the static initializer of InitSelf, run when the class is loaded for the import, calls Qore code with an object
    # of InitSelf, whose global class is built then, before InitSelf::VALUE is set; the value is read in a child
    # Program, created once the class is imported
    Program p(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS);
    p.parse("string init_class;
nothing sub init_self(object o) {
    init_class = o.className();
}
string sub value() {
    Program c(PO_NEW_STYLE);
    c.parse(\"auto sub v() { return Jni::org::qore::jni::test::InitSelf::VALUE; }
bool sub same() {
    return Jni::org::qore::jni::test::InitSelf::TOKEN == Jni::org::qore::jni::test::InitSelf::TOKEN;
}\",
        \"v\");
    return sprintf(\"%s %y %y\", init_class, c.callFunction(\"v\"), c.callFunction(\"same\"));
}", "init");
    p.issueModuleCmd("jni", "import org.qore.jni.test.InitSelf");
    result("init value", p.callFunction("value"));
}

# the constant of a plain enum, whose value is converted while the enum class is built for the first Program, is used
# in a second Program once the first one is deleted (qore#8640)
sub plain_case() {
    Program p1 = program(("org.qore.jni.test.PlainColor",));
    Program p2 = program(("org.qore.jni.test.PlainColor",));
    p1.parse("auto sub red() { return " + Ns + "PlainColor::RED; }", "plain");
    p2.parse("auto sub red() { return " + Ns + "PlainColor::RED; }
string sub typed() { " + Ns + "PlainColor c = " + Ns + "PlainColor::RED; return c.label(); }
string sub label(" + Ns + "PlainColor c) { return c.label(); }", "plain");
    result("plain typed", p2.callFunction("typed"));
    # the object of the first Program is passed to a parameter of the class in the second one
    try {
        result("plain cross", p2.callFunction("label", p1.callFunction("red")));
    } catch (hash<ExceptionInfo> ex) {
        result("plain cross", ex.err);
    }
    # an object of the first Program, kept once it is deleted: its class is the global class with the JVM's
    # classpath, a class of the first Program otherwise
    object o1 = p1.callFunction("red");
    delete p1;
    try {
        result("plain after delete", p2.callFunction("red").label());
    } catch (hash<ExceptionInfo> ex) {
        result("plain after delete", sprintf("%s: %s", ex.err, ex.desc));
    }
    try {
        result("plain first object after delete", o1.label());
    } catch (hash<ExceptionInfo> ex) {
        result("plain first object after delete", ex.err);
    }
}

# an enum constant without a body of an enum that has a constant with a body, whose value is converted while the enum
# class is built for the first Program
sub enum_case() {
    Program p1 = program(("org.qore.jni.test.PtOp",));
    Program p2 = program(("org.qore.jni.test.PtOp",));
    p2.parse("auto sub t() { return " + Ns + "PtOp::TIMES; } bool sub isa() { return " + Ns + "PtOp::TIMES instanceof "
        + Ns + "PtOp; }", "enum");
    result("enum isa", p2.callFunction("isa") ? "True" : "False");
    delete p1;
    try {
        object o = p2.callFunction("t");
        result("enum after delete", sprintf("%s %d", o.className(), o.apply(2, 3)));
    } catch (hash<ExceptionInfo> ex) {
        result("enum after delete", sprintf("%s: %s", ex.err, ex.desc));
    }
}

# a constant whose value is an object of another class, converted while its class is built for the second Program
sub value_case() {
    Program p1 = program(());
    Program p2 = program(("org.qore.jni.test.PtValB",));
    p1.issueModuleCmd("jni", "import org.qore.jni.test.PtValB");
    p1.issueModuleCmd("jni", "import org.qore.jni.test.PtValA");
    p1.parse("auto sub i() { return " + Ns + "PtValB::INSTANCE; } bool sub isa() { return " + Ns
        + "PtValB::INSTANCE instanceof " + Ns + "PtValA; }", "value");
    result("value isa", p1.callFunction("isa") ? "True" : "False");
    delete p2;
    try {
        object o = p1.callFunction("i");
        result("value after delete", sprintf("%s %s", o.className(), o.name()));
    } catch (hash<ExceptionInfo> ex) {
        result("value after delete", sprintf("%s: %s", ex.err, ex.desc));
    }
}

if (mode == "init") {
    init_case();
} else {
    plain_case();
    enum_case();
    value_case();
}
print("end\n");

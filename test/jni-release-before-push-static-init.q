#!/usr/bin/env qore
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# run by test/jni-release-before-push.qtest in a child process, whose own Program does not have the test jar, so that
# the classes of the jar are loaded by the class loader of each Program that imports them, and their static
# initializers run in each of these Programs (qore#8737)
#
# the static initializer of a class, which runs while the Qore class of the class is being built, gives Qore code an
# object made with the partial class of the class, also with pending class types (qore#7703):
# - "self": an object of InitSelf itself; the class map entry of InitSelf, the only class of the Program built by the
#   import, then cannot be allocated
# - "parent": an object of HandOutChild, a subclass of HandOutParent, whose class is built then with the partial class
#   of HandOutParent as its parent class; the entry of HandOutChild is added (skipped), then the entry of
#   HandOutParent cannot be allocated
# the object, which has its own reference to its class, and whose class has its own reference to its parent class, can
# still be used; the class whose entry could not be allocated is deleted with the Program and the object; it is
# unusable in the Program's class map, so that no other Qore class is built for it (qore#8872)
#
# usage: jni-release-before-push-static-init.q self|parent; prints:
# - "kept: <n>": the number of classes that a Program that imports the class with no error keeps once it is deleted
# - "import error: <err>" for the error of the import whose class map entry cannot be allocated
# - "pending: <bool>" if the fail point was not reached
# - "state: <jpath> <state>" for the state of the class whose entry failed, and of the other class, if any, in the
#   Program's class map
# - "f: <value>" for the value of the code that uses the object after the error
# - "new classes: <n>": the number of classes made by the Program whose import failed that are still alive once it is
#   deleted
# - "end" at its end
# a use of a deleted class is seen with valgrind (invalid reads in the call of the object's methods)

%modern
%prepend-module-path "${SCRIPT_DIR}/../build"

%requires jni

const Cases = {
    "self": {
        "name": "org.qore.jni.test.InitSelf",
        "code": "our auto obj; sub init_self(auto o) { obj = o; } auto sub f() { return obj.className(); }",
        "skip": 0,
    },
    "parent": {
        "name": "org.qore.jni.test.HandOutParent",
        "code": "our auto obj; sub hand_out(auto o) { obj = o; } "
            "auto sub f() { return obj.child() * 10 + obj.parent(); }",
        "skip": 1,
        "other": "org.qore.jni.test.HandOutChild",
    },
};

*hash<auto> c = Cases{ARGV[0] ?? ""};
if (!c) {
    stderr.printf("usage: %s self|parent\n", get_script_name());
    exit(1);
}

#! imports the class into a new Program, then uses the object; with \a fail, the class map entry of the class cannot
#! be allocated
sub run(hash<auto> c, bool fail) {
    Program p(PO_NEW_STYLE | PO_REQUIRE_TYPES | PO_STRICT_ARGS);
    p.issueModuleCmd("jni", "add-classpath " + get_script_dir() + "qore-jni-test.jar");
    # parsed before the import, which runs the static initializer; a Program is parsed once
    p.parse(c.code + "\nstring sub state(string jpath) { "
        "return Jni::org::qore::jni::dbg_jni_class_state(jpath, True); }", "static-init");
    if (fail) {
        Jni::org::qore::jni::dbg_jni_fail_point("class-map-add", c.skip);
        try {
            p.issueModuleCmd("jni", "import " + c.name);
            printf("no error\n");
        } catch (hash<ExceptionInfo> ex) {
            printf("import error: %s\n", ex.err);
        }
        printf("pending: %y\n", Jni::org::qore::jni::dbg_jni_fail_point_pending());
        Jni::org::qore::jni::dbg_jni_fail_point();
        foreach *string name in (c.name, c.other) {
            if (name) {
                string jpath = replace(name, ".", "/");
                printf("state: %s %s\n", jpath, p.callFunction("state", jpath));
            }
        }
        printf("f: %y\n", p.callFunction("f"));
    } else {
        p.issueModuleCmd("jni", "import " + c.name);
        # the static initializer gave the object, and the object can be used
        if (p.callFunction("f") == NOTHING) {
            throw "STATIC-INIT-ERROR", sprintf("the static initializer of %s gave no object", c.name);
        }
    }
}

# the classes of the JDK that the classes and the code use are made first, in the module's class map, which keeps them
run(c, False);
# the classes that a Program whose classes are built so keeps after it is deleted, if any
int classes = Jni::org::qore::jni::dbg_jni_live_count("class");
run(c, False);
printf("kept: %d\n", Jni::org::qore::jni::dbg_jni_live_count("class") - classes);
classes = Jni::org::qore::jni::dbg_jni_live_count("class");
run(c, True);
printf("new classes: %d\n", Jni::org::qore::jni::dbg_jni_live_count("class") - classes);
printf("end\n");

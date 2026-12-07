#!/usr/bin/env qore
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# run by test/jni-release-before-push.qtest with the test jar in the JVM's classpath (-Djava.class.path in
# QORE_JNI_JVM_ARGS), so that MutualA and MutualB are loaded by the JVM's own class loader, and their classes are built
# in the module's own class map, in its namespace, which no Program owns (qore#8737)
#
# the class map entry of MutualA cannot be allocated after the class of MutualB, built in the meantime, was given the
# partial class of MutualA as the return type of MutualB.getA(): the class of MutualB has no reference to it, so the
# class of MutualA is kept (and leaked, qore#8872) instead of being deleted under the class of MutualB, which another
# Program then uses.  Prints:
# - "import error: <err>" for the error of the import
# - "pending: <bool>" if the fail point was not reached
# - "new classes: <n>": the number of classes made by the failed import that are still alive once its Program is
#   deleted
# - "get_a: <class name>" for the class of the object returned by MutualB.getA() in another Program
# - "end" at its end
# a use of the deleted class is seen with valgrind (invalid reads in the parse of the call of MutualB.getA())

%modern
%prepend-module-path "${SCRIPT_DIR}/../build"

%requires jni

# the classes of the JDK that the classes use exist already: their signatures name only each other and
# java.lang.Object
int classes = Jni::org::qore::jni::dbg_jni_live_count("class");
{
    Program p(PO_NEW_STYLE | PO_REQUIRE_TYPES | PO_STRICT_ARGS);
    # the entry of MutualB, built first, is skipped; the entry of MutualA fails
    Jni::org::qore::jni::dbg_jni_fail_point("class-map-add", 1);
    try {
        p.issueModuleCmd("jni", "import org.qore.jni.test.MutualA");
        printf("no error\n");
    } catch (hash<ExceptionInfo> ex) {
        printf("import error: %s\n", ex.err);
    }
    printf("pending: %y\n", Jni::org::qore::jni::dbg_jni_fail_point_pending());
    Jni::org::qore::jni::dbg_jni_fail_point();
}
printf("new classes: %d\n", Jni::org::qore::jni::dbg_jni_live_count("class") - classes);
{
    Program p(PO_NEW_STYLE | PO_REQUIRE_TYPES | PO_STRICT_ARGS);
    p.issueModuleCmd("jni", "import org.qore.jni.test.MutualB");
    p.parse("string sub get_a() { Jni::org::qore::jni::test::MutualB b(); return b.getA().className(); }", "global");
    printf("get_a: %s\n", p.callFunction("get_a"));
}
printf("end\n");

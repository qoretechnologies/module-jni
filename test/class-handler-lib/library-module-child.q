#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# The child of test/jni-class-handler-static-init.qtest that a library module needs: library code comes only from a
# module directory that the process has from its start (QORE_MODULE_DIR), which the test gives it.  A Program without
# uncontrolled APIs loads JniClassHandlerLibProbe first; the module's Program inherits the parse options of that
# Program, which do not restrict the module's own code.  Then the Program's own code names a class of a package that
# the host imported into it.
#
# usage: library-module-child.q <classpath dir> <user package>
# the classpath of the module is in QORE_JNI_TEST_CLASS_HANDLER_LIB

%new-style
%strict-args
%require-types
%no-child-restrictions
%prepend-module-path "${SCRIPT_DIR}/../../build"
%prepend-module-path "${SCRIPT_DIR}/../../qlib"
%requires jni

%module-cmd(jni) import java.lang.System

string dir = ARGV[0];
string pkg = ARGV[1];

Program p(PO_NEW_STYLE | PO_NO_UNCONTROLLED_APIS);
p.loadModule("jni");
p.issueModuleCmd("jni", "add-classpath " + dir);
p.issueModuleCmd("jni", "import " + pkg + ".*");

try {
    p.loadModule("JniClassHandlerLibProbe");
    printf("load: ok\n");
} catch (hash<ExceptionInfo> ex) {
    printf("load: %s: %s\n", ex.err, ex.desc);
}
printf("lib initializer: %y\n", System::getProperty("qore.test8238lib.LibType"));

try {
    p.parse(sprintf("sub t() { if (False) { auto v = Jni::%s::LibUser::f(); } }", replace(pkg, ".", "::")), "user");
    printf("user: ok\n");
} catch (hash<ExceptionInfo> ex) {
    printf("user: %s\n", ex.err);
}
printf("user initializer: %y\n", System::getProperty("qore.test8238.LibUser"));

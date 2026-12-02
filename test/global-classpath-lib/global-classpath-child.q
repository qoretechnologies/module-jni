#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# run by test/jni-global-classpath-library.qtest: a Program created from this root Program (or from one of its child
# Programs) adds a classpath with global-add-classpath, and then loads a library module first, whose code looks up a
# class there (qore#8288)
#
# arguments: the case ("child": a child Program of this one issues the command; "grandchild": a child Program of a
# child Program issues it; "relative": a child Program issues global-add-relative-classpath, relative to its script
# directory, which is set to the parent directory of the classpath), the classpath, and the internal name of the class
# there; one line is printed per lookup

%modern
%no-child-restrictions
%prepend-module-path "${SCRIPT_DIR}/../../build"
%requires jni

string case_name = ARGV[0];
string dir = ARGV[1];
string cls = ARGV[2];

string own = sprintf("string sub own() { try { return Jni::org::qore::jni::load_class(%y) ? \"found\" : \"none\"; } "
    "catch (hash<ExceptionInfo> ex) { return ex.err; } }", cls);

#! returns a new Program with the jni module and a function that looks up the class
Program sub program(string label) {
    Program p(PO_NEW_STYLE);
    p.loadModule("jni");
    p.parse(own, label);
    return p;
}

string sub root_lookup() {
    try {
        return Jni::org::qore::jni::load_class(cls) ? "found" : "none";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

# the class is on no classpath yet
printf("before: %s\n", root_lookup());

Program issuer;
switch (case_name) {
    case "child":
        issuer = program("child");
        break;
    case "relative":
        issuer = program("relative");
        issuer.setScriptPath(dirname(dir) + "/relative-issuer.q");
        break;
    case "grandchild": {
        Program parent(PO_NEW_STYLE);
        parent.loadModule("jni");
        parent.parse("Program sub create(string code) { Program p(PO_NEW_STYLE); p.loadModule(\"jni\"); "
            "p.parse(code, \"grandchild\"); return p; }", "parent");
        issuer = parent.callFunction("create", own);
        break;
    }
    default:
        throw "UNKNOWN-CASE", case_name;
}
if (case_name == "relative") {
    issuer.issueModuleCmd("jni", "global-add-relative-classpath " + basename(dir));
} else {
    issuer.issueModuleCmd("jni", "global-add-classpath " + dir);
}
printf("issuer: %s\n", issuer.callFunction("own"));
printf("sibling: %s\n", program("sibling").callFunction("own"));
printf("root: %s\n", root_lookup());
# the issuer loads the library module first: the module's own Program is a root Program
issuer.loadModule("JniGlobalClasspathLib");
printf("library module: %s\n", issuer.callFunction("JniGlobalClasspathLib::lookup", cls));

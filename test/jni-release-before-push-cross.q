#!/usr/bin/env qore
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# run by test/jni-release-before-push.qtest in a child process, so that the classes of org.w3c.dom are not built yet
# (qore#8737)
#
# a Program defines its own org.w3c.dom.Document, whose class is built in the Program's class map and namespace; its
# parent interface org.w3c.dom.Node, which the JDK loads, is built in the meantime in the module's own class map, in a
# namespace that no Program owns, and is given the partial class of the Program's Document as the return type of
# Node.getOwnerDocument(), with no reference to it.  When the class map entry of the Program's Document cannot be
# allocated, its class is kept (and leaked, qore#8872) instead of being deleted under the class of Node, which another
# Program then uses.
#
# usage: jni-release-before-push-cross.q count|fail <skip>
# - "count": defines the class with no failure, and prints "hits: <n>", the number of class map entries that it
#   adds (the entry of Document is the last one), and "new classes: <n>", the number of classes that it made that
#   are alive while its Program exists
# - "fail <skip>": defines the class with the class map entry <skip> + 1 failing, and prints "define error: <err>",
#   "pending: <bool>" if the fail point was not reached, "new classes: <n>" as above, and "parsed" once another
#   Program has parsed a call of Node.getOwnerDocument()
# both print "end" at their end
#
# a use of the deleted class is seen with valgrind (invalid reads in the import and parse of the other Program):
# run "fail <n - 1>" with valgrind, where <n> is the number of hits that "count" prints

%modern
%prepend-module-path "${SCRIPT_DIR}/../build"

%requires jni

const BigSkip = 1000000;

string mode = ARGV[0] ?? "";
if ((mode != "count" && mode != "fail") || (mode == "fail" && ARGV[1] !~ /^[0-9]+$/)) {
    stderr.printf("usage: %s count|fail <skip>\n", get_script_name());
    exit(1);
}

binary byte_code = Jni::java::lang::ClassLoader::getSystemResourceAsStream("org/w3c/dom/Document.class")
    .readAllBytes();
int classes = Jni::org::qore::jni::dbg_jni_live_count("class");
{
    Program p(PO_NEW_STYLE | PO_REQUIRE_TYPES | PO_STRICT_ARGS);
    Jni::org::qore::jni::dbg_jni_fail_point("class-map-add", mode == "count" ? BigSkip : ARGV[1].toInt());
    try {
        # the name is given with slashes: it is the name of the class in the class maps, which a type lookup uses
        p.issueModuleCmd("jni", "define-class org/w3c/dom/Document " + byte_code.toBase64());
        printf("no error\n");
    } catch (hash<ExceptionInfo> ex) {
        printf("define error: %s\n", ex.err);
    }
    if (mode == "count") {
        printf("hits: %d\n", BigSkip - Jni::org::qore::jni::dbg_jni_fail_point_skip());
    } else {
        printf("pending: %y\n", Jni::org::qore::jni::dbg_jni_fail_point_pending());
    }
    Jni::org::qore::jni::dbg_jni_fail_point();
    printf("new classes: %d\n", Jni::org::qore::jni::dbg_jni_live_count("class") - classes);
}
if (mode == "fail") {
    Program p(PO_NEW_STYLE | PO_REQUIRE_TYPES | PO_STRICT_ARGS);
    p.issueModuleCmd("jni", "import org.w3c.dom.Node");
    p.parse("sub get_doc(Jni::org::w3c::dom::Node n) { auto d = n.getOwnerDocument(); }", "cross");
    printf("parsed\n");
}
printf("end\n");

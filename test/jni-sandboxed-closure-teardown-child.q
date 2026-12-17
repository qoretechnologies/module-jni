#!/usr/bin/env qore
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# run by test/jni-sandboxed-closure-teardown.qtest: Java keeps a Qore closure that code governed by a sandbox created in
# a method of a class of its Program, after the Program has been deleted (qore#8894)
#
# the first argument names the case:
# - "exit": the closure is the dispatcher of an invocation handler, which the module's shutdown releases at the end of
#   the process
# - "destroy": the handler is destroyed after the Program's deletion, which releases the closure
# - "call": Java calls the proxy after the Program's deletion, then the handler is destroyed
# - "closure-object": the closure is handed to Java as an org.qore.jni.QoreClosure, which the module's shutdown
#   releases at the end of the process
# the second argument is "class" (the closure is created in a static method of a class, the default), "method" (in a
# method of an object of the class that Java does not keep), or "plain" (in a function: no class context)
# the third argument is "1" (the default: the Program has a sandbox that restricts nothing, allowing uncontrolled APIs,
# the filesystem, the network and binding) or "0" (no sandbox)
# it prints "exec mode: <the Program's execution mode>", the result of each step, and "after: <case>"

%modern
%prepend-module-path "${SCRIPT_DIR}/../build"
%requires jni
%module-cmd(jni) import java.util.ArrayList
%module-cmd(jni) import java.lang.reflect.Proxy
%module-cmd(jni) import java.lang.Runnable

#! the code of the Program, which creates the closure
const Source = "%modern
%requires jni
class Holder {
    static code make() {
        return string sub (*object m, *list<auto> args) { return \"called\"; };
    }

    code makeFromMethod() {
        return string sub (*object m, *list<auto> args) { return \"called\"; };
    }
}

#! tells whether a sandbox manager governs this code: provenance is captured for the closure only then
bool sub governed() {
    return SandboxManager::isSandboxed();
}

code sub make_plain() {
    return string sub (*object m, *list<auto> args) { return \"called\"; };
}

code sub make(string how) {
    switch (how) {
        case \"class\": return Holder::make();
        case \"method\": return (new Holder()).makeFromMethod();
        case \"plain\": return make_plain();
    }
    throw \"UNKNOWN-HOW\", how;
}

#! returns the invocation handler and a java.lang.Runnable proxy of the closure
list<auto> sub handler(string how) {
    Jni::org::qore::jni::QoreInvocationHandler h(make(how));
    return (h, implement_interface(h, load_class(\"java/lang/Runnable\")));
}

#! adds the closure to the Java list as an org.qore.jni.QoreClosure
sub add_closure(string how, object list) {
    list.add(make(how));
}
";

#! the objects that keep the closure: Java keeps it until they are released (at the end of the process, or explicitly)
our *Jni::org::qore::jni::QoreInvocationHandler handler;
our *object proxy;
our *ArrayList list;

sub out(string label, string result) {
    printf("%s: %s\n", label, result);
    flush();
}

string case_name = ARGV[0] ?? "exit";
string how = ARGV[1] ?? "class";
bool sandboxed = (ARGV[2] ?? "1") == "1";

{
    Program p(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS);
    if (sandboxed) {
        # the sandbox governs the code without restricting a class that jni does not enforce: a sandbox that restricts
        # the filesystem or the network refuses jni, an uncontrolled API (qore#7832), and one that does not set the
        # bind policy restricts the network (qore#9158), so the bind policy is set too
        SandboxManager sm();
        sm.setFilesystemDefaultPolicy(True);
        sm.setNetworkDefaultPolicy(True);
        if (sm.hasCallableMethod("setNetworkBindDefaultPolicy")) {
            call_object_method(sm, "setNetworkBindDefaultPolicy", True);
        }
        sm.setUncontrolledApiPolicy(True);
        p.setSandboxManager(sm);
    }
    p.loadModule("jni");
    p.parse(Source, "closure-teardown");
    # the Program takes its execution mode when its code is committed: the mode given to this process
    out("exec mode", sprintf("%d", p.getExecMode()));
    # the regression cases reach the bug only when the closure captures sandbox provenance, which needs a governing
    # manager; the parent checks this line so that a sandbox that stops governing the code fails the test
    out("governed", p.callFunction("governed") ? "True" : "False");
    if (case_name == "closure-object") {
        list = new ArrayList();
        p.callFunction("add_closure", how, list);
        out("closures", sprintf("%d", list.size()));
    } else {
        (handler, proxy) = p.callFunction("handler", how);
        out("proxy", (Proxy::isProxyClass(proxy.getClass()) && proxy instanceof Runnable) ? "Runnable proxy"
            : "unexpected: " + proxy.getClass().getName());
    }
    # the Program is deleted here, while Java keeps the closure
}
out("program", "deleted");

switch (case_name) {
    case "exit":
    case "closure-object":
        # released by the module's shutdown
        break;

    case "call":
        try {
            proxy.run();
            out("call", "no exception");
        } catch (hash<ExceptionInfo> ex) {
            out("call", ex.err);
        }
        # fall through: the handler is then destroyed
    case "destroy":
        handler.destroy();
        out("destroy", "done");
        break;

    default:
        printf("unknown case: %s\n", case_name);
        exit(1);
}
out("after", case_name);

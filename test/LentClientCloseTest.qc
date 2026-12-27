# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# The host lends a data provider to code in a restricted Program, and the last reference to it ends there: the Java
# client of the provider must be closed.  Include this file in the test of a module whose providers have such a client.

class LentClientCloseTest {
    public {
        const Src = "our auto o;
sub take(auto x) { o = x; }
sub drop() { remove o; }
sub explicit_delete() { delete o; }
sub use(string method) { call_object_method(o, method); }";

        #! The restrictions of the Program that the provider is lent to
        const ParseOptions = {
            "no restriction": 0,
            "no file system, network and uncontrolled APIs": PO_NO_FILESYSTEM | PO_NO_NETWORK
                | PO_NO_UNCONTROLLED_APIS,
            "lockdown": PO_LOCKDOWN,
            "lockdown, no reflection and threads": PO_LOCKDOWN | PO_NO_REFLECTION | PO_NO_THREADS,
        };

        #! How the last reference ends
        const Ways = ("drop", "explicit_delete", "delete the Program");
    }

    #! Checks all restrictions, with and without a sandbox manager, and all ways
    /** @param t the test
        @param label the name of the provider for the assertions
        @param create creates a provider with a client that is open
        @param count returns the number of open clients of this kind
        @param use the name of a method of the provider that the code calls before its reference ends, if any; it can be
        refused
    */
    static check(QUnit::Test t, string label, code create, code count, *string use) {
        foreach hash<auto> i in (ParseOptions.pairIterator()) {
            foreach string way in (Ways) {
                foreach bool manager in ((False, True)) {
                    string desc = sprintf("%s: %s%s: %s", label, i.key, manager ? " with a sandbox manager" : "", way);
                    int before = count();
                    Program p(PO_NEW_STYLE | i.value);
                    if (manager) {
                        p.setSandboxManager(new SandboxManager());
                    }
                    p.parse(Src, "restricted");
                    p.callFunction("take", create());
                    t.assertEq(before + 1, count(), desc + ": the client is open");
                    if (use) {
                        try {
                            p.callFunction("use", use);
                        } catch (hash<ExceptionInfo> ex) {
                            # the sandbox of the code can refuse what the method does
                            t.assertEq("INVALID-FUNCTION-ACCESS", ex.err, desc);
                        }
                    }
                    if (way == "delete the Program") {
                        delete p;
                    } else {
                        try {
                            p.callFunction(way);
                        } catch (hash<ExceptionInfo> ex) {
                            # code under a sandbox may not delete an object that was lent to it, but its reference ends
                            t.assertEq("explicit_delete: SANDBOX-OBJECT-ACCESS-ERROR", way + ": " + ex.err, desc);
                        }
                    }
                    t.assertEq(before, count(), desc + ": the client is closed");
                }
            }
        }
    }
}

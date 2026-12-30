# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# The host lends a data provider to code in a restricted Program, and the last reference to it ends there: the Java
# client of the provider must be closed.  Include this file in the test of a module whose providers have such a client.

class LentClientCloseTest {
    public {
        const Src = "our auto o;
sub take(auto x) { o = x; }
sub drop() { remove o; }
sub until_the_time_limit() { object x = remove o; while (True) { int i = 1; ++i; } }
sub explicit_delete() { delete o; }
sub use(string method) { call_object_method(o, method); }";

        #! Code that copies the object that it was lent and drops the copy
        /** At the stack limit, the call of copy() itself fails: the copy has the members of the original, but its
            copy() method did not run, and its destructor does

            How much of the stack is left at the last call before the limit depends on the size of the frames, and it
            can be enough for copy(): on the way back from the limit, the call is repeated below more and more frames,
            of two sizes, until less is left than copy() needs.  Only failures of copy() itself are counted
        */
        const CopySrc = "our auto o;
our int calls;
our int failed;
our bool in_copy;
sub take(auto x) { o = x; calls = 0; failed = 0; in_copy = False; }
sub copy_and_drop() { in_copy = True; auto c = o.copy(); in_copy = False; remove c; }
sub copy_below(int frames, int large) {
    if (large > 0) {
        copy_below_large(frames, large - 1);
    } else if (frames > 0) {
        copy_below(frames - 1, 0);
    } else {
        copy_and_drop();
    }
}
sub copy_below_large(int frames, int large) {
    try {
        copy_below(frames, large);
    } catch (hash<ExceptionInfo> ex) {
        rethrow;
    }
}
sub copy_until_it_fails(int large) {
    for (int i = 0; i < 1000; ++i) {
        in_copy = False;
        try {
            copy_below(i, large);
        } catch (hash<ExceptionInfo> ex) {
            # a class can refuse copy() with another error
            if (ex.err == 'STACK-LIMIT-EXCEEDED') {
                # otherwise, a call before copy() failed
                if (in_copy) {
                    ++failed;
                }
                return;
            }
        }
    }
}
sub copy_at_the_stack_limit() {
    try {
        copy_at_the_stack_limit();
    } catch (hash<ExceptionInfo> ex) {
    }
    # on the way back from the limit
    if (++calls <= 50 && !failed) {
        try {
            for (int i = 0; i < 4 && !failed; ++i) {
                copy_until_it_fails(i);
            }
        } catch (hash<ExceptionInfo> ex) {
            # too little is left for these calls here
        }
    }
}
int sub get_failed() { return failed; }";

        #! The restrictions of the Program that the provider is lent to
        const ParseOptions = {
            "no restriction": 0,
            "no file system, network and uncontrolled APIs": PO_NO_FILESYSTEM | PO_NO_NETWORK
                | PO_NO_UNCONTROLLED_APIS,
            "lockdown": PO_LOCKDOWN,
            "lockdown, no reflection and threads": PO_LOCKDOWN | PO_NO_REFLECTION | PO_NO_THREADS,
        };

        #! The restrictions of the Programs in withBorrowers(), which can load the module
        const BorrowerOptions = {
            "no uncontrolled APIs": PO_NO_UNCONTROLLED_APIS,
            "lockdown with modules": PO_LOCKDOWN & ~PO_NO_MODULES,
        };

        #! How the last reference ends
        const Ways = ("drop", "explicit_delete", "delete the Program", LateWay);

        #! The time limit of the sandbox ends the code that has the last reference; only with a sandbox manager
        const LateWay = "until_the_time_limit";
    }

    #! Returns the number of providers that check() creates
    static int countProviders() {
        # each way with and without a sandbox manager, but the time limit only with one, and the cancelled thread
        return ParseOptions.size() * (Ways.size() * 2 - 1) + 1;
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
                    if (way == LateWay && !manager) {
                        continue;
                    }
                    string desc = sprintf("%s: %s%s: %s", label, i.key, manager ? " with a sandbox manager" : "", way);
                    int before = count();
                    Program p(PO_NEW_STYLE | i.value);
                    SandboxManager sm();
                    if (manager) {
                        p.setSandboxManager(sm);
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
                    } else if (way == LateWay) {
                        # set here, so that it does not apply to the calls above
                        sm.setWallTimeLimit(300);
                        string err = "none";
                        try {
                            p.callFunction(way);
                        } catch (hash<ExceptionInfo> ex) {
                            err = ex.err;
                        }
                        t.assertEq("SANDBOX-TIMEOUT", err, desc);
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
        LentClientCloseTest::checkCancelled(t, label, create, count);
    }

    #! Code that an object was lent to, and trusted code, copies it and drops the copy: its owner can still use it
    /** @param t the test
        @param label the name of the object for the assertions
        @param o the object
        @param refused the error of copy(), if the class refuses it
        @param use called with a description after each copy: checks that the owner can use the object
        @param restricted the error of copy() in code with a sandbox manager, which refuses uncontrolled APIs, if it is
        another one
    */
    static checkCopies(QUnit::Test t, string label, object o, *string refused, code use, *string restricted) {
        use(label + ": before the copies");
        foreach hash<auto> i in (ParseOptions.pairIterator()) {
            foreach bool manager in ((False, True)) {
                string desc = sprintf("%s: %s%s: ", label, i.key, manager ? " with a sandbox manager" : "");
                Program p(PO_NEW_STYLE | i.value);
                if (manager) {
                    p.setSandboxManager(new SandboxManager());
                }
                p.parse(CopySrc, "restricted");
                p.callFunction("take", o);
                *hash<ExceptionInfo> err;
                try {
                    p.callFunction("copy_and_drop");
                } catch (hash<ExceptionInfo> ex) {
                    err = ex;
                }
                t.assertEq((manager ? restricted : NOTHING) ?? refused, err.err, desc + "copy()");
                t.assertNothing(err.next, desc + "the release of the copy raises no error");
                use(desc + "after a copy");
                p.callFunction("copy_at_the_stack_limit");
                t.assertGt(0, p.callFunction("get_failed"), desc + "calls of copy() fail at the stack limit");
                use(desc + "after a copy that failed at the stack limit");
            }
        }
    }

    #! Calls the code with Programs whose sandbox refuses uncontrolled APIs
    /** @param module the module to load in each Program
        @param c called with the Program, which has parsed nothing yet, and a description
    */
    static withBorrowers(string module, code c) {
        foreach hash<auto> i in (BorrowerOptions.pairIterator()) {
            Program p(PO_NEW_STYLE | i.value);
            # without a sandbox manager, the parse options do not restrict what the module does for the code
            p.setSandboxManager(new SandboxManager());
            p.loadModule(module);
            c(p, i.key);
        }
    }

    #! The thread that has the last reference is cancelled, without any restriction
    private static checkCancelled(QUnit::Test t, string label, code create, code count) {
        string desc = label + ": a cancelled thread";
        int before = count();
        Queue providers();
        providers.push(create());
        t.assertEq(before + 1, count(), desc + ": the client is open");
        Queue started();
        Queue result();
        int tid = background sub () {
            string err = "none";
            try {
                sub () {
                    object o = providers.get();
                    started.push(True);
                    while (True) {
                        int i = 1;
                        ++i;
                    }
                }();
            } catch (hash<ExceptionInfo> ex) {
                err = ex.err;
            }
            result.push(err);
        }();
        started.get(60s);
        cancel_thread(tid);
        t.assertEq("THREAD-CANCELLED", result.get(60s), desc);
        t.assertEq(before, count(), desc + ": the client is closed");
    }
}

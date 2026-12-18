#!/usr/bin/env qore
# Copyright 2026 Qore Technologies, s.r.o.
# keeps a Log4q registration until the process ends (see shutdown.qtest): ARGV[0] says where it is kept
%modern
%prepend-module-path "${SCRIPT_DIR}"
%prepend-module-path "${SCRIPT_DIR}/../../build"
%ifndef LOG4Q_TEST_AOT
%prepend-module-path "${SCRIPT_DIR}/../../qlib"
%endif
# Qore deletes the modules at shutdown after the script's Program; with HOLDER_FIRST, the holder module is loaded
# before Log4q, otherwise after it
%ifdef HOLDER_FIRST
%requires Log4qTestHolder
%endif
%requires Logger
%requires Log4q
%requires jni
%ifndef HOLDER_FIRST
%requires Log4qTestHolder
%endif
%module-cmd(jni) import org.qore.log4q.test.Log4qFixture

class SilentLogger inherits Qore::Logger::Logger {
    constructor() : Qore::Logger::Logger("shutdown", "TRACE") {
    }

    logEvent(LoggerEvent ev) {
    }
}

our Log4qFixture fixture();
our *Log4qRegistration registration;
our *Program sandboxed;

switch (ARGV[0]) {
    # a module's static member keeps the registration: its destructor runs when Qore deletes the module, after the
    # script's Program and the statics of Log4q
    case "module": {
        Holder::keep = new Log4qRegistration(new SilentLogger(), fixture.newAppender());
        break;
    }
    # a global variable of the script keeps it
    case "global":
    case "exit": {
        registration = new Log4qRegistration(new SilentLogger(), fixture.newAppender());
        break;
    }
    # a global variable of a sandboxed Program that a global variable of the script keeps
    case "sandboxed": {
        Program p(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS);
        SandboxManager sm();
        sm.setFilesystemDefaultPolicy(False);
        sm.setNetworkDefaultPolicy(False);
        sm.setUncontrolledApiPolicy(False);
        p.setSandboxManager(sm);
        p.loadModule("jni");
        p.parse("%requires Logger
%requires Log4q
class SilentLogger inherits Qore::Logger::Logger {
    constructor() : Qore::Logger::Logger(\"sandboxed\", \"TRACE\") {
    }
    logEvent(LoggerEvent ev) {
    }
}
our *Log4qRegistration registration;
sub register(object obj) {
    registration = new Log4qRegistration(new SilentLogger(), obj);
}
", "sandboxed");
        p.callFunction("register", fixture.newAppender());
        sandboxed = p;
        break;
    }
    default: {
        throw "SHUTDOWN-CHILD-ERROR", sprintf("unknown case %y", ARGV[0]);
    }
}
printf("module: %s\n", get_module_hash().Log4q.filename);
printf("attached: %d\n", fixture.count());
if (ARGV[0] == "exit") {
    print("end\n");
    exit(0);
}
print("end\n");

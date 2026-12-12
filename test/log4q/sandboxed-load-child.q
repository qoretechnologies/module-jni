#!/usr/bin/env qore
# Copyright 2026 Qore Technologies, s.r.o.
# a sandboxed Program whose sandbox refuses uncontrolled APIs is the first to load Log4q, then attaches its logger to
# a registration that the host hands it (see sandboxed.qtest, qore#8888)
%modern
%prepend-module-path "${SCRIPT_DIR}/../../build"
%ifndef LOG4Q_TEST_AOT
%prepend-module-path "${SCRIPT_DIR}/../../qlib"
%endif
%requires reflection
%requires jni
%module-cmd(jni) import org.qore.log4q.test.Log4qFixture
%exec-class Child

class Child {
    public {
        #! the code of the sandboxed Program, which loads Log4q
        const Source = "%requires Logger
%requires Log4q

class RecordingLogger inherits Qore::Logger::Logger {
    public {
        list<string> messages = ();
    }

    constructor() : Qore::Logger::Logger(\"sandboxed\", \"TRACE\") {
    }

    logEvent(LoggerEvent ev) {
        push messages, ev.getMessage();
    }
}

our *RecordingLogger logger;
our *Log4qRegistration registration;

string sub register(object obj) {
    try {
        logger = new RecordingLogger();
        registration = new Log4qRegistration(logger, obj);
        return \"ACCEPTED\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + \": \" + ex.desc;
    }
}

int sub unregister() {
    registration.close();
    return logger.messages.size();
}
";
    }

    constructor() {
        # the host has not loaded Log4q: the sandboxed Program's %requires is its first load
        printf("loaded first: %y\n", !(get_module_hash().Log4q));
        Log4qFixture fixture();
        on_exit fixture.close();
        {
            Program p = newSandboxed();
            string result = p.callFunction("register", fixture.newAppender());
            printf("result: %s\n", result);
            if (result == "ACCEPTED") {
                fixture.emit("INFO");
                printf("messages: %d\n", p.callFunction("unregister"));
            }
            printf("module: %s\n", get_module_hash().Log4q.filename);
            # the last reference to the Program that loaded the module first goes out of scope here
        }
        # the capabilities that the module registered while the sandboxed Program loaded it are trusted code: they
        # are not under that Program's sandbox, and they do not belong to it, as they work after it is gone
        load_module("Logger");
        load_module("Log4q");
        {
            Class reg_class = Class::forName("Log4qRegistration");
            object registration = reg_class.newObject(Class::forName("Logger").newObject("host"),
                fixture.newAppender());
            on_exit registration.close();
            object attachment = cast<NormalMember>(reg_class.getMember("attachment")).getValue(registration);
            foreach string name in ("attach_cap", "close_cap") {
                auto cap = Class::getClass(attachment).getStaticMember(name).getValue();
                printf("%s: %s, restricted: %y\n", name, cap.type(), cap
                    ? SandboxManager::isCodeFromRestrictedProgram(cap)
                    : NOTHING);
            }
        }
        Program p2 = newSandboxed();
        string result = p2.callFunction("register", fixture.newAppender());
        printf("after the first Program: %s\n", result);
        if (result == "ACCEPTED") {
            fixture.emit("INFO");
            printf("messages after the first Program: %d\n", p2.callFunction("unregister"));
        }
        printf("end\n");
    }

    #! returns a Program with a sandbox that refuses filesystem and network access and uncontrolled APIs, with Source
    #! parsed
    private static Program newSandboxed() {
        Program p(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS);
        SandboxManager sm();
        sm.setFilesystemDefaultPolicy(False);
        sm.setNetworkDefaultPolicy(False);
        sm.setUncontrolledApiPolicy(False);
        p.setSandboxManager(sm);
        p.loadModule("jni");
        p.parse(Source, "sandboxed");
        return p;
    }
}

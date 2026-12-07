#!/usr/bin/env qore
# Copyright 2026 Qore Technologies, s.r.o.
# presents a look-alike of org.qore.log4q.Log4qAppender$Registration to Log4qRegistration
# (see registration-check.qtest)
# usage: registration-check-child.q loader|define_class|pure-java
%modern
%prepend-module-path "${SCRIPT_DIR}/../../build"
%prepend-module-path "${SCRIPT_DIR}/../../qlib"
%requires Logger
%requires Log4q
%requires jni
%module-cmd(jni) add-relative-classpath ../../build/qore-jni-compiler.jar
%module-cmd(jni) import org.qore.jni.compiler.QoreJavaCompiler
%exec-class Child

# the Qore parent of a look-alike, which implements attach() and close()
class SpoofBase {
    public {
        int attached = 0;
    }

    attach(auto sink, auto cleanup) {
        ++attached;
    }

    close() {
    }
}

class Child {
    public {
        #! the Java name of the registration class
        const RegName = "org.qore.log4q.Log4qAppender$Registration";

        #! a look-alike that extends a Qore class of this Program
        const QoreParentSource = "package org.qore.log4q;

public class Log4qAppender$Registration extends qore.SpoofBase {
    public Log4qAppender$Registration() throws Throwable {
    }
}
";

        #! a pure Java look-alike: final, with java.lang.Object as its superclass
        const PureJavaSource = "package org.qore.log4q;

public final class Log4qAppender$Registration {
    public int attached;
    public int closed;
    private Runnable release;

    public void attach(java.util.function.Consumer<java.util.Map<String, Object>> sink, Runnable release) {
        ++attached;
        this.release = release;
    }

    public void close() {
        ++closed;
        Runnable r = release;
        release = null;
        if (r != null) {
            r.run();
        }
    }
}
";
    }

    constructor() {
        string how = ARGV[0];
        QoreJavaCompiler compiler();
        auto out = compiler.compile(RegName, how == "pure-java" ? PureJavaSource : QoreParentSource);
        object spoof;
        if (how == "define_class") {
            spoof = define_class("org/qore/log4q/Log4qAppender$Registration",
                out.file.openInputStream().readAllBytes()).newInstance();
        } else {
            # the compiler's own class loader
            spoof = compiler.loadClass(RegName).getDeclaredConstructor().newInstance();
        }
        try {
            Log4qRegistration registration(new Logger(), spoof);
            printf("result: ACCEPTED\n");
            printf("attached: %d\n", spoof.attached);
            registration.close();
        } catch (hash<ExceptionInfo> ex) {
            printf("result: %s: %s\n", ex.err, ex.desc);
            printf("attached: %d\n", spoof.attached);
        }
        if (how == "pure-java") {
            printf("closed: %d\n", spoof.closed);
        }
        printf("end\n");
    }
}

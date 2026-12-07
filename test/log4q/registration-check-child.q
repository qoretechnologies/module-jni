#!/usr/bin/env qore
# Copyright 2026 Qore Technologies, s.r.o.
# presents a look-alike of org.qore.log4q.Log4qAppender$Registration to Log4qRegistration
# (see registration-check.qtest)
# usage: registration-check-child.q loader|define_class|pure-java|impostor|param-impostor|iface-impostor|
#     super-impostor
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

        /*  The bytecode of Java classes that declare or inherit a getClass() method that javac refuses, in base64.
            It was made with the JDK class-file API (java.lang.classfile, JDK 24 and later) by gen/ImpostorGen.java,
            at class file version 61 (Java 17), so that every JDK that the module supports loads it.  Each class that
            is presented is final and has a public constructor, and attach(java.util.function.Consumer,
            java.lang.Runnable) and close() methods that do nothing; each getClass() returns
            new Thread("org.qore.log4q.Log4qAppender$Registration").
        */
        #! public final class org.qore.log4q.test.Impostor: java.lang.Thread getClass()
        const Impostor =
            "yv66vgAAAD0AFgEAHG9yZy9xb3JlL2xvZzRxL3Rlc3QvSW1wb3N0b3IHAAEBABBqYXZhL2xhbmcvT2JqZWN0BwADAQAGPGluaXQ+"
            "AQADKClWDAAFAAYKAAQABwEACGdldENsYXNzAQAUKClMamF2YS9sYW5nL1RocmVhZDsBABBqYXZhL2xhbmcvVGhyZWFkBwALAQAp"
            "b3JnLnFvcmUubG9nNHEuTG9nNHFBcHBlbmRlciRSZWdpc3RyYXRpb24IAA0BABUoTGphdmEvbGFuZy9TdHJpbmc7KVYMAAUADwoA"
            "DAAQAQAGYXR0YWNoAQA0KExqYXZhL3V0aWwvZnVuY3Rpb24vQ29uc3VtZXI7TGphdmEvbGFuZy9SdW5uYWJsZTspVgEABWNsb3Nl"
            "AQAEQ29kZQAxAAIABAAAAAAABAABAAUABgABABUAAAARAAEAAQAAAAUqtwAIsQAAAAAAAQAJAAoAAQAVAAAAFgADAAEAAAAKuwAM"
            "WRIOtwARsAAAAAAAAQASABMAAQAVAAAADQAAAAMAAAABsQAAAAAAAQAUAAYAAQAVAAAADQAAAAEAAAABsQAAAAAAAA==";

        #! public final class org.qore.log4q.test.ParamImpostor: java.lang.Thread getClass(int)
        const ParamImpostor =
            "yv66vgAAAD0AFgEAIW9yZy9xb3JlL2xvZzRxL3Rlc3QvUGFyYW1JbXBvc3RvcgcAAQEAEGphdmEvbGFuZy9PYmplY3QHAAMBAAY8"
            "aW5pdD4BAAMoKVYMAAUABgoABAAHAQAIZ2V0Q2xhc3MBABUoSSlMamF2YS9sYW5nL1RocmVhZDsBABBqYXZhL2xhbmcvVGhyZWFk"
            "BwALAQApb3JnLnFvcmUubG9nNHEuTG9nNHFBcHBlbmRlciRSZWdpc3RyYXRpb24IAA0BABUoTGphdmEvbGFuZy9TdHJpbmc7KVYM"
            "AAUADwoADAAQAQAGYXR0YWNoAQA0KExqYXZhL3V0aWwvZnVuY3Rpb24vQ29uc3VtZXI7TGphdmEvbGFuZy9SdW5uYWJsZTspVgEA"
            "BWNsb3NlAQAEQ29kZQAxAAIABAAAAAAABAABAAUABgABABUAAAARAAEAAQAAAAUqtwAIsQAAAAAAAQAJAAoAAQAVAAAAFgADAAIA"
            "AAAKuwAMWRIOtwARsAAAAAAAAQASABMAAQAVAAAADQAAAAMAAAABsQAAAAAAAQAUAAYAAQAVAAAADQAAAAEAAAABsQAAAAAAAA==";

        #! public interface org.qore.log4q.test.ImpostorIface: default java.lang.Thread getClass()
        const ImpostorIface =
            "yv66vgAAAD0AEAEAIW9yZy9xb3JlL2xvZzRxL3Rlc3QvSW1wb3N0b3JJZmFjZQcAAQEAEGphdmEvbGFuZy9PYmplY3QHAAMBAAhn"
            "ZXRDbGFzcwEAFCgpTGphdmEvbGFuZy9UaHJlYWQ7AQAQamF2YS9sYW5nL1RocmVhZAcABwEAKW9yZy5xb3JlLmxvZzRxLkxvZzRx"
            "QXBwZW5kZXIkUmVnaXN0cmF0aW9uCAAJAQAGPGluaXQ+AQAVKExqYXZhL2xhbmcvU3RyaW5nOylWDAALAAwKAAgADQEABENvZGUG"
            "AQACAAQAAAAAAAEAAQAFAAYAAQAPAAAAFgADAAEAAAAKuwAIWRIKtwAOsAAAAAAAAA==";

        #! public final class org.qore.log4q.test.IfaceImpostor implements org.qore.log4q.test.ImpostorIface
        const IfaceImpostor =
            "yv66vgAAAD0ADwEAIW9yZy9xb3JlL2xvZzRxL3Rlc3QvSWZhY2VJbXBvc3RvcgcAAQEAEGphdmEvbGFuZy9PYmplY3QHAAMBAAY8"
            "aW5pdD4BAAMoKVYMAAUABgoABAAHAQAGYXR0YWNoAQA0KExqYXZhL3V0aWwvZnVuY3Rpb24vQ29uc3VtZXI7TGphdmEvbGFuZy9S"
            "dW5uYWJsZTspVgEABWNsb3NlAQAhb3JnL3FvcmUvbG9nNHEvdGVzdC9JbXBvc3RvcklmYWNlBwAMAQAEQ29kZQAxAAIABAABAA0A"
            "AAADAAEABQAGAAEADgAAABEAAQABAAAABSq3AAixAAAAAAABAAkACgABAA4AAAANAAAAAwAAAAGxAAAAAAABAAsABgABAA4AAAAN"
            "AAAAAQAAAAGxAAAAAAAA";

        #! public class org.qore.log4q.test.SuperBase: java.lang.Thread getClass(); it has no attach() or close()
        const SuperBase =
            "yv66vgAAAD0AEwEAHW9yZy9xb3JlL2xvZzRxL3Rlc3QvU3VwZXJCYXNlBwABAQAQamF2YS9sYW5nL09iamVjdAcAAwEABjxpbml0"
            "PgEAAygpVgwABQAGCgAEAAcBAAhnZXRDbGFzcwEAFCgpTGphdmEvbGFuZy9UaHJlYWQ7AQAQamF2YS9sYW5nL1RocmVhZAcACwEA"
            "KW9yZy5xb3JlLmxvZzRxLkxvZzRxQXBwZW5kZXIkUmVnaXN0cmF0aW9uCAANAQAVKExqYXZhL2xhbmcvU3RyaW5nOylWDAAFAA8K"
            "AAwAEAEABENvZGUAIQACAAQAAAAAAAIAAQAFAAYAAQASAAAAEQABAAEAAAAFKrcACLEAAAAAAAEACQAKAAEAEgAAABYAAwABAAAA"
            "CrsADFkSDrcAEbAAAAAAAAA=";

        #! public final class org.qore.log4q.test.SuperImpostor extends org.qore.log4q.test.SuperBase, which declares
        #! no getClass() method and inherits the one of its superclass
        const SuperImpostor =
            "yv66vgAAAD0ADQEAIW9yZy9xb3JlL2xvZzRxL3Rlc3QvU3VwZXJJbXBvc3RvcgcAAQEAHW9yZy9xb3JlL2xvZzRxL3Rlc3QvU3Vw"
            "ZXJCYXNlBwADAQAGPGluaXQ+AQADKClWDAAFAAYKAAQABwEABmF0dGFjaAEANChMamF2YS91dGlsL2Z1bmN0aW9uL0NvbnN1bWVy"
            "O0xqYXZhL2xhbmcvUnVubmFibGU7KVYBAAVjbG9zZQEABENvZGUAMQACAAQAAAAAAAMAAQAFAAYAAQAMAAAAEQABAAEAAAAFKrcA"
            "CLEAAAAAAAEACQAKAAEADAAAAA0AAAADAAAAAbEAAAAAAAEACwAGAAEADAAAAA0AAAABAAAAAbEAAAAAAAA=";
    }

    constructor() {
        string how = ARGV[0];
        if (how =~ /impostor$/) {
            impostor(how);
            return;
        }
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

    #! presents an object of a class that declares or inherits a getClass() method
    private static impostor(string how) {
        object obj;
        switch (how) {
            case "impostor":
                obj = define_class("org/qore/log4q/test/Impostor", parse_base64_string(Impostor)).newInstance();
                break;
            case "param-impostor":
                obj = define_class("org/qore/log4q/test/ParamImpostor", parse_base64_string(ParamImpostor))
                    .newInstance();
                break;
            case "iface-impostor":
                define_class("org/qore/log4q/test/ImpostorIface", parse_base64_string(ImpostorIface));
                obj = define_class("org/qore/log4q/test/IfaceImpostor", parse_base64_string(IfaceImpostor))
                    .newInstance();
                break;
            case "super-impostor":
                define_class("org/qore/log4q/test/SuperBase", parse_base64_string(SuperBase));
                obj = define_class("org/qore/log4q/test/SuperImpostor", parse_base64_string(SuperImpostor))
                    .newInstance();
                break;
            default:
                throw "USAGE-ERROR", sprintf("unknown case %y", how);
        }
        try {
            Log4qRegistration registration(new Logger(), obj);
            printf("result: ACCEPTED\n");
            registration.close();
        } catch (hash<ExceptionInfo> ex) {
            printf("result: %s: %s\n", ex.err, ex.desc);
        }
        printf("end\n");
    }
}

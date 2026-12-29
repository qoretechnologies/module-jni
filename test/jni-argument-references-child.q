#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# Run by test/jni-argument-references.qtest with a Java heap that is smaller than the arguments of all calls of one kind
# (qore#10443): each kind of call is made on a Qore thread of its own, which Java did not start

%modern
%prepend-module-path "${SCRIPT_DIR}/../build"

%requires jni

%module-cmd(jni) add-relative-classpath ./qore-jni-test.jar
%module-cmd(jni) import java.lang.StringBuilder
%module-cmd(jni) import java.math.BigDecimal
%module-cmd(jni) import java.util.ArrayList
%module-cmd(jni) import java.util.Arrays
%module-cmd(jni) import java.util.Objects
%module-cmd(jni) import java.util.Optional
%module-cmd(jni) import java.util.function.Function
%module-cmd(jni) import org.qore.jni.test.ClosureArguments
%module-cmd(jni) import org.qore.jni.test.ValueTypeMapping

#! the number of calls of each kind
const Calls = 120;

#! an argument that takes one MiB in Java
our string data = strmul("x", 1024 * 1024);

our StringBuilder sb();
our ArrayList l();
our ValueTypeMapping obj();
our Function func = cast<Function>(jni::implement_interface(
    new org::qore::jni::QoreInvocationHandler(auto sub (auto method, auto args) { return args[0]; }),
    jni::load_class("java/util/function/Function")));

our code closure = ClosureArguments::get();

const Kinds = {
    "static method": sub () { Objects::hashCode(data); },
    "constructor": sub () { new StringBuilder(data); },
    "method of an object": sub () { sb.append(data); sb.setLength(0); },
    "variable arguments": sub () { Objects::hash(data, 1); },
    "binary": sub () { Objects::hashCode(binary(data)); },
    "jni::invoke()": sub () { jni::invoke(hash_code, NOTHING, data); },
    "array": sub () { Arrays::hashCode((data, 1)); },
    "map": sub () { Objects::hashCode({"a": data}); },
    "list": sub () { l.addAll((data, 1)); l.clear(); },
    "Java closure": sub () { closure(1, data); },
    "field": sub () { obj.fieldString = data; obj.fieldString = "a"; },
    "static field": sub () { ValueTypeMapping::staticString = data; ValueTypeMapping::staticString = "a"; },
    "callback": sub () { Optional::of(data).map(func); },
    "exception in a method": sub () { expect_error(sub () { Objects::requireNonNull(NOTHING, data); }); },
    "exception in a constructor": sub () { expect_error(sub () { new BigDecimal(data); }); },
};

our object hash_code = jni::load_class("java/util/Objects").getMethod("hashCode",
    (jni::load_class("java/lang/Object"),));

sub expect_error(code<nothing()> call) {
    try {
        call();
    } catch (hash<ExceptionInfo> ex) {
        # a java.lang.OutOfMemoryError is raised as "JNI-ERROR" as well
        if (ex.err == "JNI-ERROR" && ex.desc !~ /OutOfMemory/) {
            return;
        }
        rethrow;
    }
    throw "TEST-ERROR", "the call did not fail";
}

sub run_kind(string kind, code<nothing()> call, Counter done) {
    on_exit done.dec();
    string result = "ok";
    try {
        for (int i = 0; i < Calls; ++i) {
            call();
        }
    } catch (hash<ExceptionInfo> ex) {
        result = sprintf("%s: %s", ex.err, (ex.desc =~ x/^([^\n]*)/)[0]);
    }
    printf("result: %s: %s\n", kind, result);
}

foreach hash<auto> i in (Kinds.pairIterator()) {
    Counter done(1);
    background run_kind(i.key, i.value, done);
    # the end of a thread releases what it left
    done.waitForZero();
}
printf("end\n");

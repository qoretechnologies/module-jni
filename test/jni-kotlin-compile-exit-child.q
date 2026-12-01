#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# a process of its own for test/jni-kotlin-compile-exit.qtest: it starts a Kotlin compile that is held while its
# temporary directory exists, prints the directory as "dir: <path>", and exits while the compile is in progress, without
# closing the compiler (qore#7172)
# usage: <Kotlin compiler jar> <Kotlin stdlib jar>

%modern
%no-child-restrictions
%prepend-module-path "${SCRIPT_DIR}/../build"
%requires jni
%module-cmd(jni) add-relative-classpath qore-jni-test.jar
%module-cmd(jni) add-relative-classpath ../build/qore-jni-compiler.jar
%module-cmd(jni) import org.qore.jni.test.KotlinCompileExitProbe

Program::issueModuleCmd("jni", "global-add-classpath " + ARGV[0]);
Program::issueModuleCmd("jni", "global-add-classpath " + ARGV[1]);

Program p(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS);
p.loadModule("jni");
p.issueModuleCmd("jni", "add-classpath " + get_script_dir() + "/../build/qore-jni-compiler.jar");
p.parse("%modern
%requires jni
%module-cmd(jni) import org.qore.jni.compiler.QoreKotlinCompiler
object sub make_compiler() {
    return new QoreKotlinCompiler(get_class_loader(), NOTHING);
}
", "compiler");
object compiler = p.callFunction("make_compiler");
printf("dir: %s\n", KotlinCompileExitProbe::startHeldCompile(compiler));
flush();
# the process exits with the compile in progress, and the compiler is never closed

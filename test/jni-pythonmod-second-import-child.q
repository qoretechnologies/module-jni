#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# a process of its own for test/jni-pythonmod-runtime-import.qtest: PYTHONPATH must be set before the first Python
# interpreter is created, for every Program that could import the module
# usage: compile <Java source> | load <class name>... | stubs <directory> <Kotlin source file>
# prints "ok" or the exception

%modern
%no-child-restrictions
%prepend-module-path "${SCRIPT_DIR}/../build"
%requires jni
%module-cmd(jni) add-relative-classpath ../build/qore-jni-compiler.jar
%module-cmd(jni) import org.qore.jni.QoreURLClassLoader
%module-cmd(jni) import org.qore.jni.compiler.QoreJavaCompiler
%module-cmd(jni) import org.qore.jni.compiler.QoreDynamicImportStubs

%exec-class SecondImportChild

class SecondImportChild {
    constructor() {
        try {
            string mode = shift ARGV;
            switch (mode) {
                case "compile": {
                    QoreJavaCompiler compiler();
                    on_exit compiler.close();
                    compiler.compile({"SecondImport": ARGV[0]});
                    break;
                }
                case "load": {
                    foreach string name in (ARGV) {
                        try {
                            QoreURLClassLoader::getCurrent().loadClass(name);
                            printf("loaded %s\n", name);
                        } catch (hash<ExceptionInfo> ex) {
                            printf("%s: %s\n", name, ex.desc =~ /ClassNotFoundException/ ? "not found" : ex.desc);
                        }
                    }
                    break;
                }
                case "stubs": {
                    printf("%d classes\n", QoreDynamicImportStubs::writeStubs(ARGV[0], (ARGV[1],)));
                    break;
                }
                default:
                    throw "USAGE", sprintf("unknown mode %y", mode);
            }
            print("ok\n");
        } catch (hash<ExceptionInfo> ex) {
            printf("%s: %s\n", ex.err, ex.desc);
        }
    }
}

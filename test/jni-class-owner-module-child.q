#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# loads the modules given (after the kind of class: "shared" or "own"), in their order, in a Program, and prints the tag
# of the class of the kind given of each of them (see jni-class-owner-module.qtest)

%modern

string kind = shift ARGV;
string code;
foreach string name in (ARGV) {
    code += sprintf("%%requires %s\n", name);
}
foreach string name in (ARGV) {
    code += sprintf("printf(\"tag: %s %%s\\n\", %s::tags().%s);\n", name, name, kind);
}
Program p(PO_NEW_STYLE);
p.parse(code, "tags");
p.run();

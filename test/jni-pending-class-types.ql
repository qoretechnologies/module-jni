# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# included by the tests that do not load the jni module in their own Program (their checks run in child processes)

#! Returns True if the jni module creates the classes named in signatures after the class that names them
#! (Jni::org::qore::jni::pending_class_types_supported(), decided by the Qore library that the module was built with;
#! qore#7703); without, the classes are created in the build of the class that names them
/** The module is loaded in a Program of its own, so that the test's Program does not need it to be parsed
*/
bool sub jni_test_pending_class_types() {
    Program p(PO_NEW_STYLE);
    p.parse("%requires jni
bool sub has() { return Jni::org::qore::jni::pending_class_types_supported(); }", "has");
    return p.callFunction("has");
}

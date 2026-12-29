/*
 * Copyright (C) 2026 Qore Technologies, s.r.o.
 */
package org.qore.jni.test;

import org.qore.jni.QoreClosureMarker;

/** A closure for %Qore code that takes any object and a variable number of further objects. */
public class ClosureArguments implements QoreClosureMarker {
    /** Returns the number of arguments. */
    public int call(Object first, Object... more) {
        return 1 + more.length;
    }

    /** Returns the closure; %Qore code gets it as a closure and not as an object. */
    public static QoreClosureMarker get() {
        return new ClosureArguments();
    }
}

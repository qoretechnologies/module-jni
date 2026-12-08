/* -*- mode: java; indent-tabs-mode: nil -*- */
/** Copyright (C) 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
    documentation files (the "Software"), to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to
    permit persons to whom the Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in all copies or substantial portions of
    the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO
    THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
    TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
    SOFTWARE.
*/

package org.qore.jni.test;

import org.qore.jni.QoreJavaApi;

//! Calls Qore code from its static initializer with an object of its subclass HandOutFailChild, so that the Qore class
//! of HandOutFailChild is built while the Qore class of this class is built, and has its partial class as its parent
//! class; then the static initializer fails, so that the build of the Qore class of this class fails after its partial
//! class was given to other code (qore#8872, test/jni-publish-hand-out.qtest)
public class HandOutFailParent {
    public static final String VALUE = call();

    private static String call() {
        try {
            QoreJavaApi.callFunction("hand_out", new HandOutFailChild());
        } catch (Throwable e) {
            return "exception: " + e.getMessage();
        }
        throw new IllegalStateException("the static initializer of HandOutFailParent fails");
    }

    public int parent() {
        return 1;
    }
}

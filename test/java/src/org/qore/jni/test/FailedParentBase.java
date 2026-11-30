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

/** An interface whose constant cannot be read the first time (qore#7985)

    The type of VALUE is resolved before its value is read: resolving it makes the Qore class of FailedParentChild,
    which implements this interface, while the Qore class of this interface is being built.  Reading the value then
    fails the first time, as converting the map to a Qore hash fails (see FailedParentChild.entrySet()); the build of
    the Qore class of this interface failed then, and the Qore class of FailedParentChild kept the partial class.
*/
public interface FailedParentBase {
    FailedParentChild VALUE = new FailedParentChild();

    //! Returns the name of the class of the argument
    static String name(FailedParentBase b) {
        return b.getClass().getName();
    }
}

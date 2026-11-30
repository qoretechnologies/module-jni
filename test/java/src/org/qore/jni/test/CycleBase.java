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

import java.util.Map;

/** A class whose Qore class is built by one thread while another thread needs a class that uses it (qore#7985)

    The methods of a Qore class are added before its fields: the return type of child() makes the Qore class of the
    subclass CycleChild, which uses the partial class of this class.  Reading the value of VALUE then converts the map
    (see CycleMap.entrySet()), which holds the test there the first time; the type of the next field, OTHER, then
    needs the Qore class of CycleOther, which the other thread creates in the meantime.  The fields are added in the
    order that Class.getDeclaredFields() returns them, which is their order in the source in HotSpot.
*/
public class CycleBase {
    public static final Map<String, Object> VALUE = new CycleMap();
    public static CycleOther OTHER;

    public CycleBase() {
    }

    public CycleChild child() {
        return null;
    }
}

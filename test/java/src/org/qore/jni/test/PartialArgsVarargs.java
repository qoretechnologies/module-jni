// Copyright (C) 2026 Qore Technologies, s.r.o.
//
// Permission is hereby granted, free of charge, to any person obtaining a
// copy of this software and associated documentation files (the "Software"),
// to deal in the Software without restriction, including without limitation
// the rights to use, copy, modify, merge, publish, distribute, sublicense,
// and/or sell copies of the Software, and to permit persons to whom the
// Software is furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
// FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
// DEALINGS IN THE SOFTWARE.

package org.qore.jni.test;

import java.util.List;

/**
 * Varargs overloads with a shorter overload (qore#7990): a call giving the fixed parameters and no variable arguments
 * gives every parameter, also with a Java list for a list parameter (the variant taking Java objects)
 */
public class PartialArgsVarargs {
    private final String created;

    public PartialArgsVarargs(int i) {
        created = "PartialArgsVarargs(int): " + i;
    }

    public PartialArgsVarargs(int i, List<String> l, String... rest) {
        created = "PartialArgsVarargs(int, List, String...): " + i + ", " + l + ", " + rest.length;
    }

    public String getCreated() {
        return created;
    }

    public String f(int i) {
        return "f(int): " + i;
    }

    public String f(int i, List<String> l, String... rest) {
        return "f(int, List, String...): " + i + ", " + l + ", " + rest.length;
    }

    /** byte... is declared as binary */
    public String b(int i) {
        return "b(int): " + i;
    }

    public String b(String a, byte... bs) {
        return "b(String, byte...): " + a + ", " + (bs == null ? "null" : bs.length);
    }

    public String p(int i) {
        return "p(int): " + i;
    }

    public String p(String a, int... is) {
        return "p(String, int...): " + a + ", " + (is == null ? "null" : is.length);
    }
}

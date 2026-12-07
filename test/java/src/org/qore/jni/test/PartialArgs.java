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

/**
 * Overloads where a call with fewer arguments than the parameters of one overload must not select it (qore#7990).
 *
 * Each pair has an overload with one {@code Object} parameter and one with an {@code int} parameter before it, as
 * {@code java.util.LinkedList.add(E)} and {@code add(int, E)}: a call with one {@code int} argument is a call of the
 * overload with one parameter.  Each method returns which overload was called, with its arguments.
 */
public class PartialArgs {
    private final String created;

    public PartialArgs(Object o) {
        created = "PartialArgs(Object): " + o;
    }

    public PartialArgs(int i, Object o) {
        created = "PartialArgs(int, Object): " + i + ", " + o;
    }

    public String getCreated() {
        return created;
    }

    public String pick(Object o) {
        return "pick(Object): " + o;
    }

    public String pick(int i, Object o) {
        return "pick(int, Object): " + i + ", " + o;
    }

    public static String staticPick(Object o) {
        return "staticPick(Object): " + o;
    }

    public static String staticPick(int i, Object o) {
        return "staticPick(int, Object): " + i + ", " + o;
    }

    /** A static method whose name a normal method has, which %Qore renames (java_copy) */
    public static String copy(Object o) {
        return "static copy(Object): " + o;
    }

    public String copy(Object a, Object b) {
        return "copy(Object, Object): " + a + ", " + b;
    }

    /** A static overload with fewer parameters than a normal method, which a call on an object can call */
    public static String st(Object o) {
        return "static st(Object): " + o;
    }

    public String st(int i, Object o) {
        return "st(int, Object): " + i + ", " + o;
    }

    public String varargsPick(Object o) {
        return "varargsPick(Object): " + o;
    }

    public String varargsPick(int i, int j, Object... rest) {
        return "varargsPick(int, int, Object...): " + i + ", " + j + ", " + rest.length;
    }

    /** Has only an overload with two parameters: a call that leaves out the last one gives it null */
    public String twoOnly(int i, Object o) {
        return "twoOnly(int, Object): " + i + ", " + o;
    }

    /** An overload with one parameter that does not take a string */
    public String strPick(int i) {
        return "strPick(int): " + i;
    }

    /** An overload with more parameters, none of which takes any value ({@code auto}) */
    public String strPick(String a, String b) {
        return "strPick(String, String): " + a + ", " + b;
    }

    /** A call without arguments still matches a method with parameters, which are given null */
    public String one(Object o) {
        return "one(Object): " + o;
    }
}

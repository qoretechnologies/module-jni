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

//! Interface methods with each primitive and boxed return type, implemented in Qore with implement_interface() and
//! called from Java (qore#8253)
public class HandlerReturnTypes {
    public interface Values {
        int i();
        short s();
        byte b();
        char c();
        long l();
        float f();
        double d();
        boolean z();
        Integer boxedI();
        Short boxedS();
        Byte boxedB();
        Character boxedC();
        Long boxedL();
        Float boxedF();
        Double boxedD();
        Boolean boxedZ();
        void v();
    }

    public interface Containers {
        java.util.List<Object> list();
        java.util.Map<String, Object> map();
        String[] strings();
        java.time.LocalDate date();
        Object any();
        java.util.AbstractMap<String, Object> abstractMap();
        java.util.AbstractList<Object> abstractList();
    }

    //! calls the methods returning abstract collection classes and describes the results
    public static String describeAbstract(Containers c) {
        java.util.AbstractMap<String, Object> m = c.abstractMap();
        java.util.AbstractList<Object> l = c.abstractList();
        return m.get("k") + " | " + l.size() + " " + l.get(0);
    }

    //! calls each method of the given object from Java and describes the results
    public static String describe(Containers c) {
        java.util.List<Object> l = c.list();
        java.util.Map<String, Object> m = c.map();
        String[] a = c.strings();
        java.time.LocalDate d = c.date();
        Object o = c.any();
        return l.size() + " " + l.get(0) + " | " + m.get("k") + " | " + String.join(",", a) + " | "
            + d + " | " + o.getClass().getName();
    }

    //! adds two distinct objects to a HashSet: as they are not the same reference, Java calls hashCode() of both and
    //! equals() to compare them
    public static int hashSetSize(Object a, Object b) {
        java.util.HashSet<Object> set = new java.util.HashSet<>();
        set.add(a);
        set.add(b);
        return set.size() * 1000 + (a.hashCode() == 42 ? 42 : 0);
    }

    //! calls each method of the given object from Java, with the declared types, and returns the results as a string
    public static String callAll(Values v) {
        int i = v.i();
        short s = v.s();
        byte b = v.b();
        char c = v.c();
        long l = v.l();
        float f = v.f();
        double d = v.d();
        boolean z = v.z();
        Integer bi = v.boxedI();
        Short bs = v.boxedS();
        Byte bb = v.boxedB();
        Character bc = v.boxedC();
        Long bl = v.boxedL();
        Float bf = v.boxedF();
        Double bd = v.boxedD();
        Boolean bz = v.boxedZ();
        v.v();
        return i + " " + s + " " + b + " " + c + " " + l + " " + f + " " + d + " " + z + " | " + bi + " " + bs + " "
            + bb + " " + bc + " " + bl + " " + bf + " " + bd + " " + bz;
    }

    //! calls one method of the given object from Java and returns the class of its result (null for a null result)
    public static String boxedNullClass(Values v) {
        Integer bi = v.boxedI();
        return bi == null ? "null" : bi.getClass().getName();
    }
}

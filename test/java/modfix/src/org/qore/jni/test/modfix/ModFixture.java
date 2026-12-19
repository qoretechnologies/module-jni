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

package org.qore.jni.test.modfix;

import java.util.List;

//! A class of a named module whose package is exported but not open (qore#8285)
/** Each overloaded member has a public variant taking an Object and a variant with package access taking a more
    specific type, which is the better match for an int (or a list) argument: the variant with package access is
    chosen only while the package is open to the caller; each returns "public" or "package", so that the test sees
    which one was called
*/
public class ModFixture {
    private final String how;

    public ModFixture(Object o) {
        how = "public";
    }

    ModFixture(int i) {
        how = "package";
    }

    public String how() {
        return how;
    }

    public String f(Object o) {
        return "public";
    }

    String f(int i) {
        return "package";
    }

    public static String sf(Object o) {
        return "public";
    }

    static String sf(int i) {
        return "package";
    }

    public String va(Object... args) {
        return "public";
    }

    String va(int... args) {
        return "package";
    }

    public String g(Object o) {
        return "public";
    }

    String g(List<?> l) {
        return "package";
    }

    String pkgOnly() {
        return "package-only";
    }

    //! Called only through Qore classes of child Programs that inherit this class: the reflection object of a member
    //! is shared by all Programs and made accessible by its first call that Java allows, so the test needs a member
    //! that no other call has made accessible
    public String h(Object o) {
        return "public";
    }

    String h(int i) {
        return "package";
    }

    //! Called only once the package is open, by the test of a check of the package that fails: the member with
    //! package access is checked at its first call after the package is opened, which a test fail point makes fail
    public String chk(Object o) {
        return "public";
    }

    String chk(int i) {
        return "package";
    }

    //! Returns an object of a public class that implements the abstract method with package access of
    //! AbstractFixture, in the module layer of this class
    /** The return type is Object, as the class loader of a Program cannot load the classes of the module layer by
        name
    */
    public static Object newAbstract() {
        return new AbstractFixtureImpl();
    }

    //! Opens the package of the class to the given module, as only the module itself can (Module.addOpens())
    public static void openTo(Module m) {
        ModFixture.class.getModule().addOpens(ModFixture.class.getPackageName(), m);
    }

    //! Returns true if the package of the class is open to the given module
    public static boolean isOpenTo(Module m) {
        return ModFixture.class.getModule().isOpen(ModFixture.class.getPackageName(), m);
    }

    //! Map a fresh class only after opening the package to the parent (qore#8566)
    public static Object newEarlyOpen(Module parent) {
        openTo(parent);
        return new EarlyOpen("x");
    }

    public static class EarlyOpen {
        private final String how;

        public EarlyOpen(Object o) {
            how = "public";
        }

        EarlyOpen(int i) {
            how = "package";
        }

        public String how() {
            return how;
        }

        public String h(Object o) {
            return "public";
        }

        String h(int i) {
            return "package";
        }

        public static String sf(Object o) {
            return "public";
        }

        static String sf(int i) {
            return "package";
        }

        String pkgOnly() {
            return "package-only";
        }
    }
}

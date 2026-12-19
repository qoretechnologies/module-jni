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

import java.lang.module.Configuration;
import java.lang.module.ModuleFinder;
import java.nio.file.Paths;
import java.util.Set;

//! Loads a class of a modular jar in a module layer of its own, as a named module (qore#8285)
/** The jar's module is defined in a new layer over the boot layer, with one class loader whose parent is the loader
    of this class; the packages of the module are open only as its module descriptor declares (or as the module opens
    them later)
*/
public class ModuleLayerLoader {
    //! Creates an object of a class of the module of a modular jar with its public constructor taking an Object
    /** @param jar the path of the modular jar
        @param module the name of the module in the jar
        @param className the name of the class
        @param arg the argument of the constructor

        @return the new object
    */
    public static Object newInstance(String jar, String module, String className, Object arg) throws Exception {
        return loadClass(jar, module, className).getConstructor(Object.class).newInstance(arg);
    }

    //! Loads a class of the module of a modular jar in a new module layer
    /** @param jar the path of the modular jar
        @param module the name of the module in the jar
        @param className the name of the class

        @return the class, in the named module of a new layer
    */
    public static Class<?> loadClass(String jar, String module, String className) throws Exception {
        ModuleLayer parent = ModuleLayer.boot();
        Configuration cf = parent.configuration().resolve(ModuleFinder.of(Paths.get(jar)), ModuleFinder.of(),
            Set.of(module));
        ModuleLayer layer = parent.defineModulesWithOneLoader(cf, ModuleLayerLoader.class.getClassLoader());
        return layer.findLoader(module).loadClass(className);
    }
}

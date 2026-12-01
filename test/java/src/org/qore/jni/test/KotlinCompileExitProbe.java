/* Copyright (C) 2026 Qore Technologies, s.r.o.
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
package org.qore.jni.test;

import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.nio.file.Path;
import java.util.HashMap;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

//! Holds a Kotlin compile while its temporary directory exists, so that the process can exit during it (qore#7172)
/** The sources of the compile are a map whose entrySet() blocks: the compiler iterates them to write the source files
    after it created its temporary directory.  The compile runs in a daemon thread, which does not keep the JVM from
    ending, so the process exits while the compile is in progress, with no timing.
*/
public class KotlinCompileExitProbe {
    //! the sources of a compile: the iteration that writes the files waits forever
    private static class HeldSources extends HashMap<String, String> {
        private static final long serialVersionUID = 1L;
        private final CountDownLatch entered;

        HeldSources(CountDownLatch entered) {
            this.entered = entered;
        }

        @Override
        public Set<Map.Entry<String, String>> entrySet() {
            entered.countDown();
            // held until the process ends
            while (true) {
                try {
                    Thread.sleep(Long.MAX_VALUE);
                } catch (InterruptedException e) {
                    // held all the same
                }
            }
        }
    }

    //! Starts a compile with \a compiler in a daemon thread and returns its temporary directory once it exists
    /** @param compiler a QoreKotlinCompiler (given as an object, so that this class does not need the compiler jar)

        @return the path of the temporary directory of the compile, which is held in its source iteration
    */
    public static String startHeldCompile(Object compiler) throws Exception {
        CountDownLatch entered = new CountDownLatch(1);
        HeldSources sources = new HeldSources(entered);
        sources.put("heldprobe.Held", "package heldprobe\nclass Held\n");
        Method compile = compiler.getClass().getMethod("compile", Map.class, Map.class);
        Thread t = new Thread(() -> {
            try {
                compile.invoke(compiler, sources, null);
            } catch (Throwable e) {
                // the compile never returns
            }
        }, "kotlin-compile-exit-probe");
        t.setDaemon(true);
        t.start();
        if (!entered.await(60, TimeUnit.SECONDS)) {
            throw new IllegalStateException("the compile did not reach its source files");
        }
        // the compile holds the compiler's lock; its directory is read without it
        Field f = compiler.getClass().getDeclaredField("tempDir");
        f.setAccessible(true);
        Path dir = (Path)f.get(compiler);
        if (dir == null) {
            throw new IllegalStateException("the compile has no temporary directory");
        }
        return dir.toString();
    }
}

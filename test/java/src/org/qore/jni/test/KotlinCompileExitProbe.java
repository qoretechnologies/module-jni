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
    //! the sources of a compile: the iteration that writes the files waits until it is released, or forever
    private static class HeldSources extends HashMap<String, String> {
        private static final long serialVersionUID = 1L;
        private final CountDownLatch entered;
        private final CountDownLatch release;

        HeldSources(CountDownLatch entered, CountDownLatch release) {
            this.entered = entered;
            this.release = release;
        }

        @Override
        public Set<Map.Entry<String, String>> entrySet() {
            entered.countDown();
            while (true) {
                try {
                    release.await();
                    return super.entrySet();
                } catch (InterruptedException e) {
                    // held all the same
                }
            }
        }
    }

    //! the release of the last held compile
    private static CountDownLatch lastRelease;
    //! the thread of the last held compile
    private static Thread lastThread;
    //! the outcome of the last held compile once it ended
    private static volatile String lastOutcome = "running";

    //! Starts a compile with \a compiler in a daemon thread and returns its temporary directory once it exists
    /** @param compiler a QoreKotlinCompiler (given as an object, so that this class does not need the compiler jar)

        @return the path of the temporary directory of the compile, which is held in its source iteration
    */
    public static String startHeldCompile(Object compiler) throws Exception {
        CountDownLatch entered = new CountDownLatch(1);
        CountDownLatch release = new CountDownLatch(1);
        HeldSources sources = new HeldSources(entered, release);
        sources.put("heldprobe.Held", "package heldprobe\nclass Held\n");
        Method compile = compiler.getClass().getMethod("compile", Map.class, Map.class);
        lastOutcome = "running";
        Thread t = new Thread(() -> {
            try {
                compile.invoke(compiler, sources, null);
                lastOutcome = "compiled";
            } catch (java.lang.reflect.InvocationTargetException e) {
                lastOutcome = "failed: " + e.getCause();
            } catch (Throwable e) {
                lastOutcome = "failed: " + e;
            }
        }, "kotlin-compile-exit-probe");
        lastRelease = release;
        lastThread = t;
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

    //! Runs the module's removal of the temporary directories at the JVM's exit, then lets the held compile go on
    /** @return the outcome of the compile, which must not write its directory again
    */
    public static String sweepAndResume() throws Exception {
        Class<?> c = Class.forName("org.qore.jni.QoreTempDirs");
        Method m = c.getDeclaredMethod("removeAtExit");
        m.setAccessible(true);
        m.invoke(null);
        lastRelease.countDown();
        lastThread.join(60000);
        return lastOutcome;
    }

    //! Returns the shutdown hooks that remove temporary directories: "<count> <context loader null> <no inherited
    //! thread locals>" (needs --add-opens java.base/java.lang=ALL-UNNAMED)
    public static String cleanupHooks() throws Exception {
        Class<?> c = Class.forName("java.lang.ApplicationShutdownHooks");
        Field f = c.getDeclaredField("hooks");
        f.setAccessible(true);
        Map<?, ?> hooks = (Map<?, ?>)f.get(null);
        Field itl = Thread.class.getDeclaredField("inheritableThreadLocals");
        itl.setAccessible(true);
        int count = 0;
        boolean noLoader = true;
        boolean noLocals = true;
        synchronized (c) {
            for (Object o : hooks.keySet()) {
                Thread t = (Thread)o;
                if (t.getName().equals("qore-temp-dirs-cleanup") || t.getName().equals("qore-kotlin-temp-cleanup")) {
                    ++count;
                    noLoader &= t.getContextClassLoader() == null;
                    noLocals &= itl.get(t) == null;
                }
            }
        }
        return count + " " + noLoader + " " + noLocals;
    }
}

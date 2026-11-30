/*
    Copyright (C) 2026 Qore Technologies, s.r.o.
    SPDX-License-Identifier: MIT
*/

package org.qore.jni.test;

import java.util.concurrent.CountDownLatch;
import java.util.function.BooleanSupplier;

import org.qore.jni.QoreURLClassLoader;

//! Holds a class loader access check in flight while qore_cleanup() starts (qore#7173)
/** Used by test/jni-process-end-gate-child.q.  The probe's thread makes an access check that takes the jni module's
    shutdown gate: QoreURLClassLoader.clearCompilationCache(), whose native method holds the gate while it checks the
    access of the caller and clears the compilation cache of the class loader's Program.

    The probe is set as two debug hooks:
    - Jni::dbg_jni_set_java_program_ptr_hook() (a BooleanSupplier): the native method runs it once it holds the gate
      and has received the Program pointer, before it uses it; on the probe's thread, the probe holds the check there
      until the closing of the gate releases it;
    - Jni::dbg_jni_set_shutdown_gate_closing_hook() (a Runnable): the code that closes the gate runs it once it has
      announced the closing and before it waits for the checks that hold the gate; the probe then makes a second
      check on that thread, which must not get past the gate, and releases the first one.

    Every step is reported on \c stderr with a line that starts with <tt>probe: </tt>.  The probe's thread is not a
    daemon thread, so that the JVM is destroyed only once the check has returned.
*/
public final class ProcessEndGateProbe implements BooleanSupplier, Runnable {
    private final QoreURLClassLoader loader;
    private final CountDownLatch held = new CountDownLatch(1);
    private final CountDownLatch proceed = new CountDownLatch(1);
    private final Thread thread;
    //! the thread of the second check, made by run()
    private volatile Thread late_thread;
    //! true if the second check got past the gate, to where the native method uses the Program pointer
    private volatile boolean late_reached;

    //! creates the probe for the class loader \a loader; its thread is started by start()
    public ProcessEndGateProbe(QoreURLClassLoader loader) {
        this.loader = loader;
        thread = new Thread(() -> {
            String result;
            try {
                loader.clearCompilationCache();
                result = "ok";
            } catch (Throwable t) {
                result = t.getClass().getName() + ": " + t.getMessage();
            } finally {
                // start() also returns if the check was not held
                held.countDown();
            }
            report("check returned: " + result);
        }, "process-end-gate-probe");
    }

    //! starts the check, and returns once it holds the shutdown gate (or has returned without being held)
    public void start() {
        thread.start();
        awaitUninterruptibly(held);
    }

    //! the hook of the native method, which holds the shutdown gate here
    @Override
    public boolean getAsBoolean() {
        Thread current = Thread.currentThread();
        if (current != thread) {
            if (current == late_thread) {
                late_reached = true;
            }
            return false;
        }
        report("check holds the shutdown gate");
        held.countDown();
        awaitUninterruptibly(proceed);
        report("check resumed");
        return true;
    }

    //! the hook of the closing of the shutdown gate, run on the thread that closes it, before it waits for the check
    @Override
    public void run() {
        late_thread = Thread.currentThread();
        try {
            // a check that starts once the closing has been announced returns at once, using no Qore API
            loader.clearCompilationCache();
            report("late check reached the Program: " + late_reached);
        } catch (Throwable t) {
            report("late check failed: " + t.getClass().getName() + ": " + t.getMessage());
        } finally {
            late_thread = null;
            proceed.countDown();
        }
    }

    private static void report(String msg) {
        System.err.println("probe: " + msg);
        System.err.flush();
    }

    private static void awaitUninterruptibly(CountDownLatch latch) {
        boolean interrupted = false;
        while (true) {
            try {
                latch.await();
                break;
            } catch (InterruptedException e) {
                interrupted = true;
            }
        }
        if (interrupted) {
            Thread.currentThread().interrupt();
        }
    }
}

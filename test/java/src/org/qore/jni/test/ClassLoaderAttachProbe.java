/*
    Copyright (C) 2026 Qore Technologies, s.r.o.
    SPDX-License-Identifier: MIT
*/

package org.qore.jni.test;

import java.util.concurrent.CountDownLatch;
import java.util.function.BooleanSupplier;

import org.qore.jni.QoreURLClassLoader;

//! Holds the creation of a class loader at the point where it attaches its thread to Qore while the process ends
//! (qore#8228)
/** Used by test/jni-process-end-gate-child.q.  The probe's thread creates an org.qore.jni.QoreURLClassLoader, whose
    access check (checkNewLoader0()) and lookup of the global context Program (getContextProgram0()) attach the thread
    to Qore and use Qore APIs; both hold the jni module's shutdown gate while they do.

    The probe is set as two debug hooks:
    - Jni::dbg_jni_set_class_loader_attach_hook() (a BooleanSupplier): the natives run it once they hold the gate and
      before they attach the thread; on the probe's thread, the probe holds the check there until the closing of the
      gate releases it;
    - Jni::dbg_jni_set_shutdown_gate_closing_hook() (a Runnable): the code that closes the gate runs it once it has
      announced the closing and before it waits for the checks that hold the gate; the probe then creates a second
      class loader on a thread of its own, whose natives must not get past the gate (they neither attach the thread
      nor use a Qore API, and it gets no Program), and releases the first one.

    The probe holds the first creation at the given attach point: 0 for the access check (checkNewLoader0()), 1 for
    the lookup of the Program (getContextProgram0()), which runs after the access check.  Each creation reports
    whether its class loader got a Program pointer.

    Every step is reported on \c stderr with a line that starts with <tt>probe: </tt>.  The probe's thread is not a
    daemon thread, so that the JVM is destroyed only once the creation has returned.
*/
public final class ClassLoaderAttachProbe implements BooleanSupplier, Runnable {
    //! the number of attach points that the probe's thread passes before it is held
    private final int skip;
    //! the attach points that the probe's thread has reached; only used on that thread
    private int reached;
    private final CountDownLatch held = new CountDownLatch(1);
    private final CountDownLatch proceed = new CountDownLatch(1);
    private final Thread thread;
    //! the thread of the second creation, started by run()
    private volatile Thread late_thread;
    //! true if the second creation got past the gate, to where its natives attach the thread
    private volatile boolean late_reached;

    //! creates the probe, which holds its creation at the attach point \a skip (0 or 1); its thread is started by
    //! start()
    public ClassLoaderAttachProbe(int skip) {
        this.skip = skip;
        thread = new Thread(() -> {
            String result = create();
            // start() also returns if the creation was not held
            held.countDown();
            report("creation returned: " + result);
        }, "class-loader-attach-probe");
    }

    //! starts the creation, and returns once it is held at the attach point (or has returned without being held)
    public void start() {
        thread.start();
        awaitUninterruptibly(held);
    }

    //! the hook of the natives, which hold the shutdown gate here and have not attached the thread
    @Override
    public boolean getAsBoolean() {
        Thread current = Thread.currentThread();
        if (current != thread) {
            if (current == late_thread) {
                late_reached = true;
            }
            return false;
        }
        if (reached++ < skip) {
            return false;
        }
        report("creation holds the shutdown gate at the attach point");
        held.countDown();
        awaitUninterruptibly(proceed);
        report("creation resumed");
        return true;
    }

    //! the hook of the closing of the shutdown gate, run on the thread that closes it, before it waits for the check
    @Override
    public void run() {
        try {
            // a creation that starts once the closing has been announced attaches no thread and uses no Qore API
            String[] result = new String[1];
            Thread late = new Thread(() -> result[0] = create(), "class-loader-attach-probe-late");
            late_thread = late;
            late.start();
            joinUninterruptibly(late);
            report("late creation returned: " + result[0]);
            report("late creation reached the attach point: " + late_reached);
        } catch (Throwable t) {
            report("late creation failed: " + t.getClass().getName() + ": " + t.getMessage());
        } finally {
            late_thread = null;
            proceed.countDown();
        }
    }

    //! creates a class loader, and returns "ok" with whether it got a Program, or the description of the exception
    //! raised
    private static String create() {
        try {
            QoreURLClassLoader loader = new QoreURLClassLoader("class-loader-attach-probe",
                ClassLoader.getSystemClassLoader());
            return "ok, program: " + (loader.getPtr() != 0 ? "set" : "none");
        } catch (Throwable t) {
            return t.getClass().getName() + ": " + t.getMessage();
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

    private static void joinUninterruptibly(Thread t) {
        boolean interrupted = false;
        while (true) {
            try {
                t.join();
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

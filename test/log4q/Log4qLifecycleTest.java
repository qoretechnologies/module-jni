// Copyright 2026 Qore Technologies, s.r.o.
package org.qore.log4q.test;

import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;
import org.apache.logging.log4j.core.config.DefaultConfiguration;
import org.qore.log4q.Log4qAppender;

public final class Log4qLifecycleTest {
    private static void require(boolean value, String message) {
        if (!value) {
            throw new AssertionError(message);
        }
    }

    private static void await(CountDownLatch latch) {
        try {
            require(latch.await(10, TimeUnit.SECONDS), "timed out waiting for logging thread");
        } catch (InterruptedException interrupted) {
            throw new AssertionError(interrupted);
        }
    }

    public static void main(String[] args) throws Exception {
        try {
            Log4qAppender.forLogger(new DefaultConfiguration().getRootLogger());
            throw new AssertionError("attached to a root logger");
        } catch (IllegalArgumentException expected) {
            // A registration requires an explicitly named configuration.
        }
        try (Log4qFixture app = new Log4qFixture(); var registration = app.newAppender()) {
            CountDownLatch entered = new CountDownLatch(1);
            CountDownLatch release = new CountDownLatch(1);
            AtomicInteger delivered = new AtomicInteger();
            AtomicInteger released = new AtomicInteger();
            registration.attach(data -> {
                delivered.incrementAndGet();
                entered.countDown();
                await(release);
            }, released::incrementAndGet);
            try {
                registration.attach(data -> {}, () -> {});
                throw new AssertionError("replaced a live sink");
            } catch (IllegalStateException expected) {
                require(app.count() == 1, "duplicate attach changed configuration");
            }
            Thread producer = new Thread(() -> app.emit("INFO"));
            Thread closer = new Thread(registration::close);
            producer.start();
            try {
                await(entered);
                closer.start();
                long start = System.nanoTime();
                while (closer.getState() != Thread.State.WAITING) {
                    require(closer.isAlive() && System.nanoTime() - start < TimeUnit.SECONDS.toNanos(10),
                            "close did not wait for the in-flight delivery");
                    Thread.yield();
                }
                require(app.count() == 0, "the appender is still attached during the drain");
                app.emit("INFO");
                require(delivered.get() == 1, "an event was admitted after close");
            } finally {
                release.countDown();
                producer.join(10000);
                closer.join(10000);
            }
            require(!producer.isAlive() && !closer.isAlive(), "delivery or close did not finish");
            registration.close();
            require(released.get() == 1, "release action did not run exactly once");
        }
    }
}

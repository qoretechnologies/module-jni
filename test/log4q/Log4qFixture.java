// Copyright 2026 Qore Technologies, s.r.o.
package org.qore.log4q.test;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.ObjectInputStream;
import java.io.ObjectOutputStream;
import org.apache.logging.log4j.CloseableThreadContext;
import org.apache.logging.log4j.Level;
import org.apache.logging.log4j.core.impl.Log4jLogEvent;
import org.apache.logging.log4j.message.SimpleMessage;
import org.apache.logging.log4j.status.StatusData;
import org.apache.logging.log4j.status.StatusListener;
import org.apache.logging.log4j.status.StatusLogger;
import org.apache.logging.log4j.core.Logger;
import org.apache.logging.log4j.core.LogEvent;
import org.apache.logging.log4j.core.LoggerContext;
import org.apache.logging.log4j.core.config.DefaultConfiguration;
import org.apache.logging.log4j.core.config.LoggerConfig;
import org.qore.log4q.Log4qAppender;

/** An isolated, application-owned logging configuration. */
public final class Log4qFixture implements AutoCloseable {
    private final LoggerContext context = new LoggerContext("log4q-tests");
    private final String category = "example.orders";
    private final LoggerConfig config = new LoggerConfig(category, Level.ALL, false);
    private final Logger logger;

    public Log4qFixture() {
        DefaultConfiguration configuration = new DefaultConfiguration();
        configuration.addLogger(category, config);
        context.start(configuration);
        logger = context.getLogger(category);
    }

    public Log4qAppender.Registration newAppender() {
        return Log4qAppender.forLogger(config);
    }

    public int count() {
        return config.getAppenders().size();
    }

    public void emit(String level) {
        logger.log(Level.toLevel(level), "Processed {} at 100%: %s", "café");
    }

    public void emitCustom() {
        logger.log(Level.forName("LOG4Q_NOTICE", 350), "custom");
    }

    /** Logs an event that was stored and read again, which has only the proxy of its exception. */
    public void emitProxyOnly() throws IOException, ClassNotFoundException {
        var cause = new IllegalArgumentException("saved", new IllegalStateException("earlier"));
        var stored = new ByteArrayOutputStream();
        try (var out = new ObjectOutputStream(stored)) {
            out.writeObject(Log4jLogEvent.newBuilder().setLoggerName(category).setLevel(Level.ERROR)
                    .setMessage(new SimpleMessage("replayed")).setThrown(cause).build());
        }
        try (var in = new ObjectInputStream(new ByteArrayInputStream(stored.toByteArray()))) {
            var event = (LogEvent)in.readObject();
            if (event.getThrown() != null) {
                throw new IllegalStateException("the event has its exception");
            }
            config.log(event);
        }
    }

    public String emitAndCaptureError() {
        return emitAndCaptureError("ERROR");
    }

    /** Emits an event at the given level and returns the Log4j status errors reported while it is logged. */
    public String emitAndCaptureError(String level) {
        StringBuilder report = new StringBuilder();
        StatusListener listener = new StatusListener() {
            @Override public Level getStatusLevel() { return Level.ERROR; }
            @Override public void close() {}
            @Override public void log(StatusData data) { report.append(data.getFormattedStatus()); }
        };
        StatusLogger status = StatusLogger.getLogger();
        status.registerListener(listener);
        try {
            emit(level);
        } finally {
            status.removeListener(listener);
        }
        return report.toString();
    }

    public void threshold(String level) {
        config.setLevel(Level.toLevel(level));
        context.updateLoggers();
    }

    public void fromJavaThread() throws InterruptedException {
        Thread thread = new Thread(() -> {
            try (var scope = CloseableThreadContext.put("order", "123").push("outer").push("inner")) {
                logger.error("Java failure {}", 7, new IllegalArgumentException("outer failure",
                        new IllegalStateException("inner failure")));
            }
        }, "log4q-test-worker");
        thread.start();
        thread.join(10000);
        if (thread.isAlive()) {
            throw new IllegalStateException("Java logging thread did not finish");
        }
    }

    /** Runs fromJavaThread() while capturing Log4j status errors reported during the delivery. */
    public String fromJavaThreadAndCaptureError() throws InterruptedException {
        StringBuilder report = new StringBuilder();
        StatusListener listener = new StatusListener() {
            @Override public Level getStatusLevel() { return Level.ERROR; }
            @Override public void close() {}
            @Override public void log(StatusData data) { report.append(data.getFormattedStatus()); }
        };
        StatusLogger status = StatusLogger.getLogger();
        status.registerListener(listener);
        try {
            fromJavaThread();
        } finally {
            status.removeListener(listener);
        }
        return report.toString();
    }

    /** Returns a Runnable that releases a waiting Java daemon thread to log an event during the jni module's
     * shutdown window (see Jni::dbg_jni_set_shutdown_window_hook()) and prints the result on stderr. */
    public Runnable shutdownWindowProbe() {
        java.util.concurrent.CountDownLatch go = new java.util.concurrent.CountDownLatch(1);
        String[] result = new String[] { "no result from the Java thread" };
        Thread thread = new Thread(() -> {
            try {
                go.await();
            } catch (InterruptedException e) {
                result[0] = "interrupted";
                return;
            }
            try {
                String report = fromJavaThreadAndCaptureError();
                result[0] = "ok: " + report.replace('\r', ' ').replace('\n', ' ').trim();
            } catch (Throwable t) {
                result[0] = t.getClass().getName() + ": " + t.getMessage();
            }
        }, "log4q-shutdown-probe");
        thread.setDaemon(true);
        thread.start();
        return () -> {
            go.countDown();
            try {
                thread.join(10000);
                if (thread.isAlive()) {
                    result[0] = "timed out waiting for Java logging thread";
                }
            } catch (InterruptedException e) {
                result[0] = "interrupted while waiting";
            }
            System.err.println("probe: " + result[0]);
            System.err.flush();
        };
    }

    @Override public void close() {
        context.stop();
    }
}

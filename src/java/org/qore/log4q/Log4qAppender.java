// Copyright 2026 Qore Technologies, s.r.o.
package org.qore.log4q;

import java.io.PrintWriter;
import java.io.StringWriter;
import java.util.ArrayList;
import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.Map;
import java.util.Objects;
import java.util.UUID;
import java.util.concurrent.CountDownLatch;
import java.util.function.Consumer;
import org.apache.logging.log4j.core.LogEvent;
import org.apache.logging.log4j.core.filter.AbstractFilter;
import org.apache.logging.log4j.core.appender.AbstractAppender;
import org.apache.logging.log4j.core.config.LoggerConfig;
import org.apache.logging.log4j.core.config.Property;

/** Forwards events of an application-owned named Log4j 2 configuration to one Qore sink. */
public final class Log4qAppender extends AbstractAppender {
    private LoggerConfig config;
    private final ThreadLocal<Boolean> delivering = new ThreadLocal<>();
    private Consumer<Map<String, Object>> sink;
    private Runnable cleanup = () -> {};
    private final CountDownLatch drained = new CountDownLatch(1);
    private Thread finishing;
    private boolean closed;
    private int active;

    /** Creates the registration that the application passes to Qore. Its public API uses only JDK types,
     * so JNI need not reflect optional Log4j backend classes into the receiving Program. */
    public static Registration forLogger(LoggerConfig config) {
        return new Registration(new Log4qAppender(config));
    }

    public static final class Registration implements AutoCloseable {
        private final Log4qAppender appender;

        private Registration(Log4qAppender appender) {
            this.appender = appender;
        }

        /** The release action runs once after the last admitted delivery, including a self-close. */
        public void attach(Consumer<Map<String, Object>> sink, Runnable release) {
            appender.attach(sink, release);
        }

        @Override public void close() {
            appender.detach();
        }
    }

    private Log4qAppender(LoggerConfig config) {
        super("log4q-" + UUID.randomUUID(), null, null, true, Property.EMPTY_ARRAY);
        this.config = Objects.requireNonNull(config, "logger configuration");
        if (config.getName().isEmpty()) {
            throw new IllegalArgumentException("log4q requires a named logger configuration");
        }
    }

    /** Called once by Log4qRegistration, after the owning Qore Program has created its sink. */
    private void attach(Consumer<Map<String, Object>> target, Runnable release) {
        Objects.requireNonNull(target, "log sink");
        Objects.requireNonNull(release, "release action");
        RuntimeException failure;
        synchronized (this) {
            if (closed || sink != null) {
                throw new IllegalStateException("log4q registration has already been attached or closed");
            }
            cleanup = release;
            sink = target;
            try {
                start();
                // AppenderControl checks its filter before reporting recursion to the StatusLogger.
                config.addAppender(this, null, new AbstractFilter() {
                    @Override public Result filter(LogEvent event) {
                        return delivering.get() == null ? Result.NEUTRAL : Result.DENY;
                    }
                });
                return;
            } catch (RuntimeException e) {
                failure = e;
            }
        }
        detach();
        throw failure;
    }

    @Override
    public void append(LogEvent event) {
        // A second line of defense: the appender's filter already denies a recursive call, so this only drops one
        // that reaches append() some other way.
        if (delivering.get() != null) {
            return;
        }
        Consumer<Map<String, Object>> target;
        synchronized (this) {
            target = sink;
            if (target == null) {
                return;
            }
            ++active;
        }
        try {
            delivering.set(true);
            String level = event.getLevel().getStandardLevel().name();
            if ("OFF".equals(level) || "ALL".equals(level)) {
                return;
            }
            Map<String, Object> data = new LinkedHashMap<>();
            data.put("level", level);
            data.put("category", event.getLoggerName());
            data.put("fqcn", event.getLoggerFqcn());
            data.put("message", event.getMessage().getFormattedMessage());
            data.put("time", event.getTimeMillis());
            data.put("threadId", event.getThreadId());
            data.put("threadName", event.getThreadName());
            data.put("context", event.getContextData() == null ? Collections.emptyMap()
                    : new LinkedHashMap<>(event.getContextData().toMap()));
            data.put("contextStack", event.getContextStack() == null ? Collections.emptyList()
                    : new ArrayList<>(event.getContextStack().asList()));
            Throwable thrown = event.getThrown();
            if (thrown != null) {
                StringWriter stack = new StringWriter();
                thrown.printStackTrace(new PrintWriter(stack));
                data.put("exception", thrown.getClass().getName());
                data.put("description", thrown.getMessage());
                data.put("stackTrace", stack.toString());
            } else {
                addThrownProxy(event, data);
            }
            target.accept(data);
        } catch (RuntimeException failure) {
            error("Could not deliver a Log4j event to Qore", failure);
        } finally {
            delivering.remove();
            Runnable release;
            synchronized (this) {
                --active;
                release = takeCleanup();
            }
            finish(release);
        }
    }

    // An event that was made from a stored one can have only the proxy, which Log4j deprecates since 2.25 without
    // another way to get the exception of such an event.
    @SuppressWarnings("deprecation")
    private static void addThrownProxy(LogEvent event, Map<String, Object> data) {
        var proxy = event.getThrownProxy();
        if (proxy != null) {
            data.put("exception", proxy.getName());
            data.put("description", proxy.getMessage());
            data.put("stackTrace", proxy.getExtendedStackTraceAsString());
        }
    }

    // Called with this monitor held. Only the last delivery or the closer can take the release action.
    private Runnable takeCleanup() {
        if (!closed || active != 0 || cleanup == null) {
            return null;
        }
        Runnable release = cleanup;
        cleanup = null;
        finishing = Thread.currentThread();
        return release;
    }

    private void finish(Runnable release) {
        if (release != null) {
            try {
                release.run();
            } finally {
                synchronized (this) {
                    finishing = null;
                }
                drained.countDown();
            }
        }
    }

    private void detach() {
        Runnable release;
        boolean wait;
        synchronized (this) {
            if (!closed) {
                closed = true;
                sink = null;
                if (config.getAppenders().get(getName()) == this) {
                    config.removeAppender(getName());
                }
                config = null;
                stop();
            }
            wait = delivering.get() == null && finishing != Thread.currentThread();
            release = takeCleanup();
        }
        finish(release);
        if (wait) {
            boolean interrupted = false;
            while (true) {
                try {
                    drained.await();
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
}

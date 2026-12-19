// Copyright 2026 Qore Technologies, s.r.o.
package org.qore.log4q.test;

import org.qore.jni.QoreJavaApi;
import org.qore.jni.QoreObject;
import org.qore.jni.QoreURLClassLoader;

/** Registers from a JVM-primary application and verifies output from Qore Logger itself. */
public final class Log4qJavaCaller {
    public static void main(String[] args) throws Throwable {
        ((QoreURLClassLoader)ClassLoader.getSystemClassLoader()).setContext();
        QoreJavaApi.callFunction("load_module", "jni");
        QoreJavaApi.callFunction("load_module", "Logger");
        QoreJavaApi.callFunction("load_module", "Log4q");
        QoreObject logger = QoreJavaApi.newObjectSave("Qore::Logger::Logger", "orders", "INFO");
        QoreObject stream = QoreJavaApi.newObjectSave("Qore::StringOutputStream");
        QoreObject writer = QoreJavaApi.newObjectSave("Qore::StreamWriter", stream);
        QoreObject layout = QoreJavaApi.newObjectSave("Logger::LoggerLayoutPattern", "%c/%m");
        QoreObject output = QoreJavaApi.newObjectSave("Logger::LoggerAppenderStream", "test", layout, writer);
        logger.callMethod("addAppender", output);
        output.callMethod("open");
        try (Log4qFixture app = new Log4qFixture()) {
            QoreObject registration = QoreJavaApi.newObjectSave("Log4q::Log4qRegistration", logger, app.newAppender());
            try {
                app.emit("INFO");
                String expected = "example.orders/Processed café at 100%: %s";
                String actual = (String)stream.callMethod("getData");
                if (!expected.equals(actual)) {
                    throw new AssertionError("Qore Logger output: " + actual);
                }
            } finally {
                registration.callMethod("close");
            }
            if (app.count() != 0) {
                throw new AssertionError("registration still attached");
            }
        } finally {
            output.callMethod("close");
        }
    }
}

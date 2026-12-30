/*
    StubConnectionFactory.java

    Copyright (C) 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.

    SPDX-License-Identifier: MIT
*/

package org.qore.jni.test.provcred;

import jakarta.jms.Connection;
import jakarta.jms.ConnectionFactory;
import jakarta.jms.JMSContext;
import jakarta.jms.MessageConsumer;
import jakarta.jms.MessageProducer;
import jakarta.jms.Queue;
import jakarta.jms.Session;
import jakarta.jms.TextMessage;
import java.lang.reflect.InvocationHandler;
import java.lang.reflect.Proxy;
import java.util.HashMap;
import java.util.Map;
import java.util.concurrent.atomic.AtomicBoolean;

//! a JMS connection factory for test/jni-provider-credentials-restricted.qtest that needs no broker
/** Its connections create sessions whose producers record what they send instead of sending it.  It is on no
    classpath, so it is loaded through the \c provider_classpath option of the JMS data provider, by a class loader
    of its own: it reports what it did in system properties, which every class loader shares:
    - \c org.qore.jni.test.provcred.user and \c org.qore.jni.test.provcred.password: the credentials of the last
      connection created
    - \c org.qore.jni.test.provcred.sent: the number of messages sent
    - \c org.qore.jni.test.provcred.text: the text of the last text message sent
    - \c org.qore.jni.test.provcred.open: the number of connections, sessions and consumers that are not closed
*/
public class StubConnectionFactory implements ConnectionFactory {
    //! the prefix of the system properties
    public static final String PREFIX = "org.qore.jni.test.provcred.";

    public StubConnectionFactory() {
    }

    //! creates the object, as a JMS connection factory class is instantiated with its URL
    public StubConnectionFactory(String url) {
    }

    //! returns a proxy of the interface that handles the methods of Object itself, and the others with the handler
    private static <T> T proxy(Class<T> cls, InvocationHandler h) {
        return cls.cast(Proxy.newProxyInstance(StubConnectionFactory.class.getClassLoader(), new Class<?>[] {cls},
            (p, m, a) -> {
                switch (m.getName()) {
                    case "toString": return "Stub" + cls.getSimpleName();
                    case "hashCode": return System.identityHashCode(p);
                    case "equals": return p == a[0];
                    default: return h.invoke(p, m, a);
                }
            }));
    }

    //! changes the number of objects that are open
    private static void countOpen(int change) {
        synchronized (System.getProperties()) {
            System.setProperty(PREFIX + "open", Integer.toString(Integer.getInteger(PREFIX + "open", 0) + change));
        }
    }

    //! returns a proxy as proxy() does, for an object that is counted as open until it is closed
    private static <T> T openProxy(Class<T> cls, InvocationHandler h) {
        AtomicBoolean closed = new AtomicBoolean();
        T rv = proxy(cls, (p, m, a) -> {
            if (m.getName().equals("close")) {
                if (closed.compareAndSet(false, true)) {
                    countOpen(-1);
                }
                return null;
            }
            return h.invoke(p, m, a);
        });
        countOpen(1);
        return rv;
    }

    //! a text message that keeps its text and properties
    private static TextMessage textMessage() {
        Map<String, Object> state = new HashMap<>();
        return proxy(TextMessage.class, (p, m, a) -> {
            switch (m.getName()) {
                case "setText": state.put("text", a[0]); return null;
                case "getText": return state.get("text");
                default: return null;
            }
        });
    }

    //! a session that creates destinations, text messages and producers that record what they send
    private static Session session() {
        return openProxy(Session.class, (p, m, a) -> {
            switch (m.getName()) {
                case "createTextMessage": return textMessage();
                case "createQueue": {
                    String name = (String)a[0];
                    return proxy(Queue.class, (qp, qm, qa) ->
                        qm.getName().equals("getQueueName") ? name : null);
                }
                case "createConsumer":
                    // there is never a message
                    return openProxy(MessageConsumer.class, (cp, cm, ca) -> null);
                case "createProducer":
                    return proxy(MessageProducer.class, (pp, pm, pa) -> {
                        if (pm.getName().equals("send")) {
                            synchronized (System.getProperties()) {
                                int count = Integer.getInteger(PREFIX + "sent", 0);
                                System.setProperty(PREFIX + "sent", Integer.toString(count + 1));
                                String text = pa[0] instanceof TextMessage ? ((TextMessage)pa[0]).getText() : null;
                                System.setProperty(PREFIX + "text", text == null ? "" : text);
                            }
                        }
                        return null;
                    });
                default: return null;
            }
        });
    }

    //! a connection that creates sessions
    private static Connection connection(String user, String password) {
        synchronized (System.getProperties()) {
            System.setProperty(PREFIX + "user", user == null ? "" : user);
            System.setProperty(PREFIX + "password", password == null ? "" : password);
        }
        return openProxy(Connection.class, (p, m, a) -> m.getName().equals("createSession") ? session() : null);
    }

    public Connection createConnection() {
        return connection(null, null);
    }

    public Connection createConnection(String user, String password) {
        return connection(user, password);
    }

    public JMSContext createContext() {
        return null;
    }

    public JMSContext createContext(String user, String password) {
        return null;
    }

    public JMSContext createContext(String user, String password, int mode) {
        return null;
    }

    public JMSContext createContext(int mode) {
        return null;
    }
}

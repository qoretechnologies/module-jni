/*
    UrlEchoLateConnectionFactory.java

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

import java.lang.reflect.InvocationHandler;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;

import jakarta.jms.Connection;
import jakarta.jms.ConnectionFactory;
import jakarta.jms.JMSContext;
import jakarta.jms.JMSException;
import jakarta.jms.JMSRuntimeException;
import jakarta.jms.Session;

//! a JMS connection factory for test/ConnectionUrlMasking.qtest whose connections fail with the broker URL later
/** Its connections are created, as a client that connects when it is used does, and fail with the URL that the factory
    was created with in the message of the exception at the stage that the \c failAt property of the URL names:
    - \c clientid: when the client ID is set
    - \c session: when a session is created
    - \c start: when the connection is started
    - \c send: when a message is sent by a producer of a session

    so that the test can check that the JMS data provider masks the credentials of the URL in the errors of each stage
    (qore#9296)
*/
public class UrlEchoLateConnectionFactory implements ConnectionFactory {
    //! the URL that the factory was created with
    private final String url;

    //! the stage where the connections fail
    private final String failAt;

    public UrlEchoLateConnectionFactory() {
        this(null);
    }

    //! creates the object, as a JMS connection factory class is instantiated with its URL
    public UrlEchoLateConnectionFactory(String url) {
        this.url = url;
        String stage = "";
        if (url != null) {
            int i = url.indexOf("failAt=");
            if (i >= 0) {
                stage = url.substring(i + 7).replaceAll("[^a-z].*$", "");
            }
        }
        failAt = stage;
    }

    private JMSException fail(String what) {
        return new JMSException("cannot " + what + " with the broker at " + url);
    }

    //! a session whose objects do nothing, except that their send() methods fail at the \c send stage
    private Session createSession() {
        return (Session)createObject(Session.class);
    }

    //! an object of the given interface whose methods return objects of the same kind or default values
    private Object createObject(Class<?> cls) {
        InvocationHandler handler = (Object proxy, Method method, Object[] args) -> {
            switch (method.getName()) {
                case "send":
                    if (failAt.equals("send")) {
                        throw fail("send a message");
                    }
                    return null;
                case "toString":
                    return cls.getSimpleName();
                case "hashCode":
                    return System.identityHashCode(proxy);
                case "equals":
                    return proxy == args[0];
                default:
                    break;
            }
            Class<?> rt = method.getReturnType();
            if (rt.isInterface()) {
                return createObject(rt);
            }
            if (rt == boolean.class) {
                return false;
            }
            if (rt == int.class) {
                return 0;
            }
            if (rt == long.class) {
                return 0L;
            }
            return null;
        };
        return Proxy.newProxyInstance(cls.getClassLoader(), new Class<?>[] { cls }, handler);
    }

    //! a connection that fails at the stage of the factory
    private Connection create() {
        InvocationHandler handler = (Object proxy, Method method, Object[] args) -> {
            switch (method.getName()) {
                case "setClientID":
                    if (failAt.equals("clientid")) {
                        throw fail("set the client ID");
                    }
                    return null;
                case "createSession":
                    if (failAt.equals("session")) {
                        throw fail("create a session");
                    }
                    return createSession();
                case "start":
                    if (failAt.equals("start")) {
                        throw fail("start the connection");
                    }
                    return null;
                case "toString":
                    return "UrlEchoLateConnection";
                case "hashCode":
                    return System.identityHashCode(proxy);
                case "equals":
                    return proxy == args[0];
                default:
                    return null;
            }
        };
        return (Connection)Proxy.newProxyInstance(Connection.class.getClassLoader(),
            new Class<?>[] { Connection.class }, handler);
    }

    public Connection createConnection() throws JMSException {
        return create();
    }

    public Connection createConnection(String user, String password) throws JMSException {
        return create();
    }

    public JMSContext createContext() {
        throw new JMSRuntimeException("not supported");
    }

    public JMSContext createContext(String user, String password) {
        throw new JMSRuntimeException("not supported");
    }

    public JMSContext createContext(String user, String password, int sessionMode) {
        throw new JMSRuntimeException("not supported");
    }

    public JMSContext createContext(int sessionMode) {
        throw new JMSRuntimeException("not supported");
    }
}

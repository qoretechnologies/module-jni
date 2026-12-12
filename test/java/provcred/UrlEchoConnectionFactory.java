/*
    UrlEchoConnectionFactory.java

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
import jakarta.jms.JMSException;
import jakarta.jms.JMSRuntimeException;

//! a JMS connection factory for test/ConnectionUrlMasking.qtest whose connections fail with the broker URL
/** As the client of a broker that cannot be reached, it names the URL that it was created with in the message of the
    exception of each connection, so that the test can check that the JMS data provider masks the credentials of the
    URL in the error (qore#9296)
*/
public class UrlEchoConnectionFactory implements ConnectionFactory {
    //! the URL that the factory was created with
    private final String url;

    public UrlEchoConnectionFactory() {
        url = null;
    }

    //! creates the object, as a JMS connection factory class is instantiated with its URL
    public UrlEchoConnectionFactory(String url) {
        this.url = url;
    }

    private JMSException fail() {
        return new JMSException("cannot connect to the broker at " + url);
    }

    public Connection createConnection() throws JMSException {
        throw fail();
    }

    public Connection createConnection(String user, String password) throws JMSException {
        throw fail();
    }

    public JMSContext createContext() {
        throw new JMSRuntimeException(fail().getMessage());
    }

    public JMSContext createContext(String user, String password) {
        throw new JMSRuntimeException(fail().getMessage());
    }

    public JMSContext createContext(String user, String password, int sessionMode) {
        throw new JMSRuntimeException(fail().getMessage());
    }

    public JMSContext createContext(int sessionMode) {
        throw new JMSRuntimeException(fail().getMessage());
    }
}

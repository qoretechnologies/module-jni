/*
    StubDriver.java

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
import java.lang.reflect.Proxy;
import java.sql.Connection;
import java.sql.DatabaseMetaData;
import java.sql.DriverManager;
import java.sql.DriverPropertyInfo;
import java.sql.ResultSet;
import java.sql.ResultSetMetaData;
import java.sql.SQLException;
import java.sql.SQLFeatureNotSupportedException;
import java.sql.Statement;
import java.sql.Types;
import java.util.Properties;
import java.util.logging.Logger;

//! a JDBC driver for test/jni-provider-credentials-restricted.qtest that needs no database
/** It accepts "jdbc:qore-provcred:" URLs and registers itself when its class is initialized, as JDBC drivers do,
    so that the JDBC data provider uses it when its \c driver_class option names it.  Every query returns one row
    with a column \c value whose value is the SQL.  It reports what it did in system properties, which every class
    loader shares:
    - \c org.qore.jni.test.provcred.jdbc.user and \c org.qore.jni.test.provcred.jdbc.password: the credentials of
      the last connection
    - \c org.qore.jni.test.provcred.jdbc.sql: the last SQL executed
*/
public final class StubDriver implements java.sql.Driver {
    //! the prefix of the system properties
    public static final String PREFIX = "org.qore.jni.test.provcred.jdbc.";

    static {
        try {
            DriverManager.registerDriver(new StubDriver());
        } catch (SQLException e) {
            throw new ExceptionInInitializerError(e);
        }
    }

    //! returns a proxy of the interface that handles the methods of Object itself, and the others with the handler
    private static <T> T proxy(Class<T> cls, InvocationHandler h) {
        return cls.cast(Proxy.newProxyInstance(StubDriver.class.getClassLoader(), new Class<?>[] {cls},
            (p, m, a) -> {
                switch (m.getName()) {
                    case "toString": return "Stub" + cls.getSimpleName();
                    case "hashCode": return System.identityHashCode(p);
                    case "equals": return p == a[0];
                    default: return h.invoke(p, m, a);
                }
            }));
    }

    //! the default value of the method's return type
    private static Object defaultValue(Class<?> type) {
        if (type == boolean.class) {
            return false;
        }
        if (type == int.class) {
            return 0;
        }
        if (type == long.class) {
            return 0L;
        }
        return null;
    }

    //! a result set with one row with a column "value", whose value is the SQL
    private static ResultSet resultSet(String sql) {
        ResultSetMetaData md = proxy(ResultSetMetaData.class, (p, m, a) -> {
            switch (m.getName()) {
                case "getColumnCount": return 1;
                case "getColumnLabel":
                case "getColumnName": return "value";
                case "getColumnType": return Types.VARCHAR;
                default: return defaultValue(m.getReturnType());
            }
        });
        boolean[] row = {false};
        return proxy(ResultSet.class, (p, m, a) -> {
            switch (m.getName()) {
                case "getMetaData": return md;
                case "next": {
                    boolean rv = !row[0];
                    row[0] = true;
                    return rv;
                }
                case "getString":
                case "getObject": return sql;
                default: return defaultValue(m.getReturnType());
            }
        });
    }

    //! a statement that records the SQL of its queries
    private static Statement statement() {
        return proxy(Statement.class, (p, m, a) -> {
            switch (m.getName()) {
                case "executeQuery": {
                    String sql = (String)a[0];
                    System.setProperty(PREFIX + "sql", sql);
                    return resultSet(sql);
                }
                case "getMoreResults": return false;
                case "getUpdateCount": return -1;
                default: return defaultValue(m.getReturnType());
            }
        });
    }

    @Override
    public Connection connect(String url, Properties info) throws SQLException {
        if (!acceptsURL(url)) {
            return null;
        }
        synchronized (System.getProperties()) {
            System.setProperty(PREFIX + "user", info.getProperty("user", ""));
            System.setProperty(PREFIX + "password", info.getProperty("password", ""));
        }
        DatabaseMetaData md = proxy(DatabaseMetaData.class, (p, m, a) -> {
            switch (m.getName()) {
                case "getURL": return url;
                case "getUserName": return info.getProperty("user");
                default: return defaultValue(m.getReturnType());
            }
        });
        return proxy(Connection.class, (p, m, a) -> {
            switch (m.getName()) {
                case "createStatement": return statement();
                case "getMetaData": return md;
                case "getAutoCommit": return true;
                case "isValid": return true;
                default: return defaultValue(m.getReturnType());
            }
        });
    }

    @Override public boolean acceptsURL(String url) {
        return url.startsWith("jdbc:qore-provcred:");
    }

    @Override public DriverPropertyInfo[] getPropertyInfo(String url, Properties info) {
        return new DriverPropertyInfo[0];
    }

    @Override public int getMajorVersion() {
        return 1;
    }

    @Override public int getMinorVersion() {
        return 0;
    }

    @Override public boolean jdbcCompliant() {
        return false;
    }

    @Override public Logger getParentLogger() throws SQLFeatureNotSupportedException {
        throw new SQLFeatureNotSupportedException();
    }
}

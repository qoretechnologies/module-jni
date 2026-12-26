/*  OwnValuesDataSource.java Copyright 2026 Qore Technologies, s.r.o.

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
*/

package org.qore.dataprovider.flyway;

import java.io.PrintWriter;
import java.sql.Connection;
import java.sql.Driver;
import java.sql.SQLException;
import java.sql.SQLFeatureNotSupportedException;
import java.util.Properties;
import java.util.logging.Logger;

import javax.sql.DataSource;

import org.qore.jni.QoreJavaApi;

/**
 * Makes connections that have only the given values.
 *
 * Flyway's own data source completes a login from its environment variables and the password files of the user, and
 * takes any driver that accepts the URL.  This one uses only the given driver classes, properties and login.
 */
class OwnValuesDataSource implements DataSource {
    private final ClassLoader loader;
    private final String url;
    private final Properties properties;
    private final String[] driverClasses;

    /**
     * @param loader        The class loader of the database drivers
     * @param url           The JDBC connection URL
     * @param properties    The driver properties, with the user and the password
     * @param driverClasses The classes of the drivers that can be used, with their minimum versions; see
     *                      QoreJavaApi.checkRestrictedJdbcDriver()
     */
    OwnValuesDataSource(ClassLoader loader, String url, Properties properties, String[] driverClasses) {
        this.loader = loader;
        this.url = url;
        this.properties = properties;
        this.driverClasses = driverClasses;
    }

    @Override
    public Connection getConnection() throws SQLException {
        Driver driver = getDriver();
        QoreJavaApi.checkRestrictedJdbcDriver(driver.getClass().getName(), driver.getMajorVersion(),
            driver.getMinorVersion(), driverClasses);
        Connection connection = driver.connect(url, (Properties)properties.clone());
        if (connection == null) {
            throw new SQLException("the JDBC driver of class '" + driver.getClass().getName()
                + "' did not accept the URL");
        }
        return connection;
    }

    /** Returns the first driver of the given classes that can be loaded */
    private Driver getDriver() throws SQLException {
        StringBuilder names = new StringBuilder();
        for (String driverClass : driverClasses) {
            String name = driverClass.substring(0, driverClass.indexOf('@'));
            try {
                return Class.forName(name, true, loader).asSubclass(Driver.class).getDeclaredConstructor()
                    .newInstance();
            } catch (ClassNotFoundException e) {
                names.append(names.length() > 0 ? ", " : "").append(name);
            } catch (ReflectiveOperationException e) {
                throw new SQLException("cannot create the JDBC driver of class '" + name + "'", e);
            }
        }
        throw new SQLException("no JDBC driver for the URL is on the classpath: " + names);
    }

    @Override
    public Connection getConnection(String user, String password) throws SQLException {
        throw new SQLFeatureNotSupportedException("the login of the connections is fixed");
    }

    @Override
    public PrintWriter getLogWriter() {
        return null;
    }

    @Override
    public void setLogWriter(PrintWriter out) throws SQLException {
        throw new SQLFeatureNotSupportedException("setLogWriter");
    }

    @Override
    public void setLoginTimeout(int seconds) throws SQLException {
        throw new SQLFeatureNotSupportedException("setLoginTimeout");
    }

    @Override
    public int getLoginTimeout() {
        return 0;
    }

    @Override
    public Logger getParentLogger() throws SQLFeatureNotSupportedException {
        throw new SQLFeatureNotSupportedException("getParentLogger");
    }

    @Override
    public <T> T unwrap(Class<T> type) throws SQLException {
        if (type.isInstance(this)) {
            return type.cast(this);
        }
        throw new SQLException("not a wrapper for " + type.getName());
    }

    @Override
    public boolean isWrapperFor(Class<?> type) {
        return type.isInstance(this);
    }
}

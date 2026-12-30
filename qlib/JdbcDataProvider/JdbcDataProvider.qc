# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore JdbcDataProvider module definition

/** JdbcDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the JdbcDataProvider module
public namespace JdbcDataProvider {
#! Data provider for JDBC database access
/** getConnection(), getIntrospector() and getExecutor() are \c final and refuse the open JDBC connection
    (\c PERMISSION-DENIED) to code restricted from the \c DATABASE, \c FILESYSTEM or \c NETWORK functional domain, also
    to the code that the provider was lent to, and to sandboxed code; the members that hold it are \c private:internal.

    Objects of this class cannot be serialized (\c SERIALIZATION-ERROR), as they hold the open JDBC connection of their
    creator; the members that hold them are \c transient (qore#7944).  A copy uses the connection of the original, which
    closes it when it is deleted.

    @note The credentials are protected from code restricted by parse options (such as \c PO_NO_DATABASE or
    \c PO_NO_FILESYSTEM) and from code that a restricting sandbox governs.  A sandbox that trusts the code with
    uncontrolled APIs (\c SandboxManager::setUncontrolledApiPolicy()) lets it read the internals of objects with the
    reflection module, so it is not a credential boundary
*/
public class JdbcDataProvider inherits DataProvider::AbstractDataProvider {
    #! Refuses the serialization of the object (qore#7944)
    /** The object holds a connection or client authenticated with the credentials of its creator, or the options
        with them; the members that hold them are \c transient, so they are never serialized, and an object restored
        without them could not work, so serialization is refused; a data provider is created again instead

        @throw SERIALIZATION-ERROR always
    */
    private:internal *hash<auto> serializeMembers(*hash<auto> members) {
        throw "SERIALIZATION-ERROR", sprintf("a data provider of the %s module (class %y) cannot be serialized, as it "
            "holds a connection or client authenticated with the credentials of its creator; create a new data "
            "provider instead", "jdbc-dp", self.className());
    }

    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "jdbc-dp",
            "desc": "Parent data provider for JDBC database access",
            "supports_children": True,
            "children_can_support_apis": True,
            "children_can_support_records": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = {
            "url": <DataProviderOptionInfo>{
                "display_name": "JDBC URL",
                "short_desc": "The JDBC URL for the database connection",
                "desc": "The JDBC connection URL for the database (e.g. "
                    "`jdbc:postgresql://localhost:5432/mydb`)",
                "type": AbstractDataProviderTypeMap."string",
                "sensitive": True,
                "required": True,
            },
            "user": <DataProviderOptionInfo>{
                "display_name": "Username",
                "short_desc": "The database username",
                "desc": "The username for the database connection",
                "type": AbstractDataProviderTypeMap."string",
                "required": True,
            },
            "password": <DataProviderOptionInfo>{
                "display_name": "Password",
                "short_desc": "The database password",
                "desc": "The password for the database connection",
                "type": AbstractDataProviderTypeMap."string",
                "required": True,
                "sensitive": True,
            },
            "classpath": <DataProviderOptionInfo>{
                "display_name": "Driver Classpath",
                "short_desc": "Classpath for JDBC driver JAR files",
                "desc": "JDBC driver JAR file, directory, or classpath list to add to the JNI "
                    "classpath before opening the connection. Comma-separated entries are also "
                    "accepted.",
                "type": AbstractDataProviderTypeMap."string",
                "example_value": "/usr/share/java/postgresql.jar",
            },
            "driver_class": <DataProviderOptionInfo>{
                "display_name": "Driver Class",
                "short_desc": "Java JDBC driver class name",
                "desc": "Optional Java JDBC driver class to instantiate before connecting, for "
                    "example `org.postgresql.Driver`. This triggers JDBC driver registration "
                    "when the driver is not auto-discovered.",
                "type": AbstractDataProviderTypeMap."string",
                "example_value": "org.postgresql.Driver",
            },
        };

        #! Child data provider names
        const ChildList = ("tables", "query", "exec");
    }

    private:internal {
        # private:internal: the JDBC connection, and the introspector and executor that use it, are open and
        # authenticated with the credentials of the provider's creator, so subclasses, which restricted code can
        # declare, cannot read them (qore#7944)

        #! The JDBC connection
        transient auto connection;

        #! The schema introspector
        transient JdbcSchemaIntrospector introspector;

        #! The query executor
        transient JdbcQueryExecutor executor;
    }

    private {
        #! The name of the provider
        string name = "jdbc-dp";
    }

    #! Creates the object from constructor options
    constructor(*hash<auto> options) {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(JdbcDataProvider::AppName);
        # code restricted from the connection's domains uses the data provider of a lent connection (qore#7811)
        Priv::check_creator();
        *hash<auto> copts = checkOptions("JDBC-CONSTRUCTOR-ERROR", ConstructorOptions, options);
        if (!copts.url) {
            error("JDBC-CONSTRUCTOR-ERROR", "the \"url\" option is required");
        }
        if (!copts.user) {
            error("JDBC-CONSTRUCTOR-ERROR", "the \"user\" option is required");
        }
        if (!copts.password) {
            error("JDBC-CONSTRUCTOR-ERROR", "the \"password\" option is required");
        }
        Priv::prepareJdbcDriver(copts);
        bool own_values = Jni::org::qore::jni::jdbc_own_values_required();
        # the driver's error can name the URL: it is given with its credentials masked (qore#9296)
        connection = Priv::ConnectionUrlMasker::call(auto sub () {
            return Priv::get_java_connection(copts, own_values);
        }, copts.url);
        introspector = new JdbcSchemaIntrospector(connection);
        executor = new JdbcQueryExecutor(connection);
    }

    #! Creates the object from a connection object
    constructor(JdbcConnection conn, *hash<auto> options) {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(JdbcDataProvider::AppName);
        # the options of the connection's creator for code that was lent the connection (qore#7811); a static
        # method of the connection proves the connection is genuine and confines the options (qore#7944)
        JdbcConnection src = JdbcConnection::getConfiguredSource(conn, options);
        hash<auto> copts = src.getJdbcOptions();
        # the classpath entries of the connection's creator are added under the creator's sandbox policy, any other
        # entry under the calling code's; the connection's classpath member must be the one recorded when it was
        # created (qore#7350)
        *Jni::org::qore::jni::CreatorClasspath creator_classpath = JdbcConnection::getCreatorClasspath(conn, copts);
        if (options) {
            # check any caller-supplied constructor options that select a class, classpath or URL properties (qore#8315)
            Priv::checkJdbcClassOptions(options);
            copts += options;
        }
        # a class option of the connection's creator is not refused to code that the host lent it to (qore#5742)
        Priv::prepareJdbcDriver(copts, src, creator_classpath);
        bool own_values = JdbcConnection::hasOwnValues(conn, copts, options);
        # the driver's error can name the URL: it is given with its credentials masked (qore#9296)
        connection = Priv::ConnectionUrlMasker::call(auto sub () {
            return Priv::get_java_connection(copts, own_values);
        }, copts.url);
        introspector = new JdbcSchemaIntrospector(connection);
        executor = new JdbcQueryExecutor(connection);
    }

    private:internal {
        #! The unique hash of the object that made the connection, and closes it
        /** Copied with the other members, and set for a deserialized object: a copy, also one whose copy() was refused
            or ended by a limit before it started, is not this object, and its destructor leaves what the original holds
        */
        transient string owner = self.uniqueHash();
    }

    #! Closes the JDBC connection
    /** If auto-commit was turned off for the connection, an open transaction is rolled back first; this waits for the
        answer of the server; the socket timeout of the driver limits the wait, if one is set.  The connection is also
        closed if the last reference to the provider ends in code that the provider was lent to, whatever that code is
        restricted from, unless the module itself was loaded by code that a sandbox refuses uncontrolled APIs
    */
    destructor() {
        if (owner != self.uniqueHash()) {
            return;
        }
        if (connection) {
            Priv::JdbcConnectionCloser::close(connection);
        }
    }

    string getName() {
        return name;
    }

    #! Returns the JDBC connection
    /** @return the open \c java.sql.Connection, authenticated with the credentials of the provider's creator

        @throw PERMISSION-DENIED the calling code, or the code that the provider was lent to, is restricted from the
        \c DATABASE, \c FILESYSTEM or \c NETWORK functional domain (see
        @ref Qore::SandboxManager::isLentToRestricted() "SandboxManager::isLentToRestricted()"), or is sandboxed (see
        @ref Qore::SandboxManager::callerMayReceiveHostSecrets() "SandboxManager::callerMayReceiveHostSecrets()");
        such code uses the provider's child data providers

        @note since qore#7944 this method is \c final and refuses restricted and sandboxed code; a sandbox that
        trusts the code with uncontrolled APIs can read the internals of objects with the reflection module, so it is
        not a credential boundary (see the class documentation)
    */
    final auto getConnection() {
        Priv::check_host_secrets("connection");
        return connection;
    }

    #! Returns the schema introspector
    /** @return the schema introspector, which uses the provider's JDBC connection

        @throw PERMISSION-DENIED the calling code, or the code that the provider was lent to, is restricted from the
        \c DATABASE, \c FILESYSTEM or \c NETWORK functional domain (see
        @ref Qore::SandboxManager::isLentToRestricted() "SandboxManager::isLentToRestricted()"), or is sandboxed (see
        @ref Qore::SandboxManager::callerMayReceiveHostSecrets() "SandboxManager::callerMayReceiveHostSecrets()");
        such code uses the provider's child data providers

        @note since qore#7944 this method is \c final and refuses restricted and sandboxed code; a sandbox that
        trusts the code with uncontrolled APIs can read the internals of objects with the reflection module, so it is
        not a credential boundary (see the class documentation)
    */
    final JdbcSchemaIntrospector getIntrospector() {
        Priv::check_host_secrets("schema introspector");
        return introspector;
    }

    #! Returns the query executor
    /** @return the query executor, which uses the provider's JDBC connection

        @throw PERMISSION-DENIED the calling code, or the code that the provider was lent to, is restricted from the
        \c DATABASE, \c FILESYSTEM or \c NETWORK functional domain (see
        @ref Qore::SandboxManager::isLentToRestricted() "SandboxManager::isLentToRestricted()"), or is sandboxed (see
        @ref Qore::SandboxManager::callerMayReceiveHostSecrets() "SandboxManager::callerMayReceiveHostSecrets()");
        such code uses the provider's child data providers

        @note since qore#7944 this method is \c final and refuses restricted and sandboxed code; a sandbox that
        trusts the code with uncontrolled APIs can read the internals of objects with the reflection module, so it is
        not a credential boundary (see the class documentation)
    */
    final JdbcQueryExecutor getExecutor() {
        Priv::check_host_secrets("query executor");
        return executor;
    }

    #! Returns data provider static info
    hash<DataProvider::DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Returns a list of child data provider names, if any
    /** @return a list of child data provider names, if any
    */
    private *list<string> getChildProviderNamesImpl() {
        return ChildList;
    }

    #! Returns the given child provider or @ref nothing if the given child is unknown
    /** @return the given child provider or @ref nothing if the given child is unknown

        @see getChildProviderEx()
    */
    private *DataProvider::AbstractDataProvider getChildProviderImpl(string name) {
        switch (name) {
            case "tables":
                return new JdbcTablesDataProvider(introspector, executor);
            case "query":
                return new JdbcQueryDataProvider(executor);
            case "exec":
                return new JdbcExecDataProvider(executor);
        }
    }
}
}

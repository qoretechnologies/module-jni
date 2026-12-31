# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore JdbcDataProvider module definition

/** JdbcConnection.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! Class for JDBC database connections
/** The members that select the code that the connection loads (the \c classpath and \c driver_class options and
    the URL) are fixed when the connection is created: a connection whose member differs from the one recorded then is
    refused when it is used (\c CONNECTION-OPTION-ERROR); create a new connection for other values (qore#7350)
*/
public class JdbcConnection inherits ConnectionProvider::AbstractConnectionWithInfo {
    #! Returns the functional domains of the connection's clients (qoretechnologies/qore#7096)
    /** The clients open a database and load the driver classes of the \c classpath option from the file system
    */
    private final int getConnectionDomainsImpl() {
        return DOM_DATABASE | DOM_FILESYSTEM;
    }

    public {
        #! Connection entry info
        const ConnectionScheme = ConnectionProvider::connection_scheme_presentation("JdbcDataProvider",
            "JdbcConnection", "en", <ConnectionSchemeInfo>{
            "display_name": "JDBC Database Connection",
            "short_desc": "A connection for JDBC database access",
            "desc": "A connection for JDBC database access providing JDBC URL, credentials, and "
                "optional driver classpath",
            "cls": Class::forName("JdbcConnection"),
            "options": {
                "url": <ConnectionOptionInfo>{
                    "display_name": "JDBC URL",
                    "short_desc": "The JDBC URL for the database connection",
                    "type": "string",
                    "desc": "The JDBC connection URL for the database (e.g. "
                        "`jdbc:postgresql://localhost:5432/mydb`)",
                    "sensitive": True,
                    "required": True,
                },
                "user": <ConnectionOptionInfo>{
                    "display_name": "Username",
                    "short_desc": "The database username",
                    "type": "string",
                    "desc": "The username for the database connection",
                    "required": True,
                },
                "password": <ConnectionOptionInfo>{
                    "display_name": "Password",
                    "short_desc": "The database password",
                    "type": "string",
                    "desc": "The password for the database connection",
                    "sensitive": True,
                    "required": True,
                },
                "classpath": <ConnectionOptionInfo>{
                    "display_name": "Driver classpath",
                    "short_desc": "Classpath for JDBC driver JAR files",
                    "type": "string",
                    "desc": "JDBC driver JAR file, directory, or classpath list to add to the "
                        "JNI classpath before opening the connection. Comma-separated entries "
                        "are also accepted",
                    "example_value": "/usr/share/java/postgresql.jar",
                },
                "driver_class": <ConnectionOptionInfo>{
                    "display_name": "Driver class",
                    "short_desc": "Java JDBC driver class name",
                    "type": "string",
                    "desc": "Optional Java JDBC driver class to instantiate before connecting, "
                        "for example `org.postgresql.Driver`",
                    "example_value": "org.postgresql.Driver",
                },
            },
            "schemes": {
                "jdbc-dp": True,
            },
        });
    }

    private:internal {
        #! The entries of the \c classpath option that the connection's creator gave, with the creator's sandbox
        /** Taken when the connection is created, also when it is deserialized: they are added under the sandbox
            policy of the code that created the connection, whoever uses it (qore#7350; see getCreatorClasspath())
        */
        transient *Jni::org::qore::jni::CreatorClasspath creator_classpath;

        #! The members that select the code that the connection loads, as its creator set them (qore#7350)
        /** Taken when the connection is created, also when it is deserialized: the \c driver_class option and the
            URL, by the names of the members, which must have these values when the connection is used (see
            checkCreatorMembers())
        */
        transient *hash<auto> creator_members;

        #! True if the connection has only the values that it was given, as sandboxed code created it
        /** Taken when the connection is created, also when it is deserialized, as the members above
        */
        transient bool creator_own_values = True;

        #! The user name and the password, as the connection's creator set them
        /** Taken when the connection is created, also when it is deserialized: code that changes one of these members
            chooses the login (see hasOwnValues())
        */
        transient *hash<auto> creator_login;
    }

    #! Creates the object from the arguments
    constructor(string name, string desc, string url, hash<auto> attr = {}, hash<auto> options = {},
            *LoggerInterface logger) : AbstractConnectionWithInfo(name, desc, url, attr, options, logger) {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(JdbcDataProvider::AppName);
        # check the creator's class, classpath and URL-property options at creation (qore#8315)
        hash<auto> jdbc_opts = getJdbcOptions();
        Priv::checkJdbcClassOptions(jdbc_opts);
        # the creator's classpath, judged by the creator's sandbox policy (qore#7350)
        creator_classpath = Priv::get_creator_classpath(jdbc_opts.classpath);
        creator_members = JdbcConnection::getCodeMembers(jdbc_opts);
        creator_own_values = Jni::org::qore::jni::jdbc_own_values_required();
        creator_login = JdbcConnection::getLogin(jdbc_opts);
    }

    #! Creates the object from the arguments
    /** @param config with the following keys:
        - name (required string): the connection name
        - display_name (optional string): the display name
        - short_desc (optional string): a short description in plain text
        - desc (optional string): a long description with markdown formatting
        - url (required string): the connection URL
        - opts (optional hash): connection options
        - logger (optional LoggerInterface object): logger for the connection
        @param attr optional connection attributes
        - monitor (optional bool): should the connection be monitored? Default: True
        - enabled (optional bool): is the connection enabled? Default: True
        - locked (optional bool): is the connection locked? Default: False
        - debug_data (optional bool): debug data? Default: False
        - tags (optional hash): tags for the connection; no default value

        @throw CONNECTION-OPTION-ERROR missing or invalid connection option or attribute
    */
    constructor(hash<auto> config, *hash<auto> attr) : AbstractConnectionWithInfo(config, attr) {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(JdbcDataProvider::AppName);
        # check the creator's class, classpath and URL-property options at creation (qore#8315)
        hash<auto> jdbc_opts = getJdbcOptions();
        Priv::checkJdbcClassOptions(jdbc_opts);
        # the creator's classpath, judged by the creator's sandbox policy (qore#7350)
        creator_classpath = Priv::get_creator_classpath(jdbc_opts.classpath);
        creator_members = JdbcConnection::getCodeMembers(jdbc_opts);
        creator_own_values = Jni::org::qore::jni::jdbc_own_values_required();
        creator_login = JdbcConnection::getLogin(jdbc_opts);
    }

    #! Takes the creator's classpath after deserialization: the deserializing code creates the connection (qore#7350)
    /** The base class assigns its members first, so the options are those of the deserialized connection
    */
    private:internal deserializeMembers(*hash<auto> members) {
        hash<auto> jdbc_opts = getJdbcOptions();
        Priv::checkJdbcClassOptions(jdbc_opts);
        creator_classpath = Priv::get_creator_classpath(jdbc_opts.classpath);
        creator_members = JdbcConnection::getCodeMembers(jdbc_opts);
        creator_own_values = Jni::org::qore::jni::jdbc_own_values_required();
        creator_login = JdbcConnection::getLogin(jdbc_opts);
    }

    #! Returns the string type name for the connection object
    string getType() {
        return "jdbc-dp";
    }

    #! Returns @ref True, as this connection class returns a data provider with the @ref getDataProvider() method
    /** @return @ref True, as this connection class returns a data provider with the @ref getDataProvider() method

        @see @ref getDataProvider()
    */
    bool hasDataProvider() {
        return True;
    }

    #! Returns the data provider application name this connection serves
    /** @return the data provider application name this connection serves
    */
    *string getAppName() {
        return "JdbcDP";
    }

    #! Returns a @ref JdbcDataProvider object for this connection
    /** @param constructor_options any additional constructor options for the data provider

        @return a data provider object for this connection, if supported
    */
    AbstractDataProvider getDataProvider(*hash<auto> constructor_options) {
        # the data provider takes its options from getDataProviderSource() (qore#7811)
        return new JdbcDataProvider(self, constructor_options);
    }

    #! Returns the object that a data provider of the connection is created from for the calling code (qore#7811)
    /** The connection itself, or, for code that the host lent the connection to and that is restricted from a
        domain of its clients, a private copy with the members that its creator set; such code may give the data
        provider only the options that cannot change its target (see
        \c ConnectionProvider::AbstractConnection::getLentDataProviderSource()).  The data providers of the module
        that are created from a connection take their options from the object returned, also when the calling code
        creates them itself or creates them with library code.

        @param constructor_options the constructor options of the data provider

        @return the object to take the options of the data provider from

        @throw PERMISSION-DENIED the calling code is restricted from a domain of the connection's clients, and the
        connection's members are not the ones that its creator set, or the options can change the target
    */
    final JdbcConnection getDataProviderSource(*hash<auto> constructor_options) {
        return cast<JdbcConnection>(getLentDataProviderSource(constructor_options));
    }

    #! Returns @ref True if a value of a class option is its creator's, and that creator may load classes (qore#5742)
    /** The module's code checks an option that names Java classes or code that it is about to use with
        \c Jni::org::qore::jni::check_class_option(), which refuses it to code restricted from the \c UNCONTROLLED_API
        functional domain unless this method returns @ref True for it (see
        \c ConnectionProvider::AbstractConnection::isCreatorClassOption()): such code can then use the classes of a
        connection that the host created and lent to it, but cannot choose classes itself.

        The module's code calls it only with a connection that it proved genuine (getConfiguredSource(), or the
        connection's own methods).  With a ConnectionProvider module that does not record the classes of a
        connection's creator, it returns @ref False (fails closed).

        @param conn the connection, if any; @ref False is returned without one
        @param opt the name of the option
        @param value the value that the module's code is about to use

        @return @ref True if \a value is the value that a creator that may load classes gave the option

        @since JdbcDataProvider 1.0
    */
    static bool isCreatorClassValue(*JdbcConnection conn, string opt, auto value) {
        if (!Priv::HaveCreatorClassApi || !(conn instanceof AbstractConnection)) {
            return False;
        }
        # resolved at run time, so that the module also loads with an older ConnectionProvider; the method is final
        # in the base class, so no subclass can declare a method that this call selects
        auto c = conn;
        return c.isCreatorClassOption(opt, value);
    }

    #! Returns @ref True if a URL that can name classes is its creator's, who may load classes (qore#5742)
    /** As isCreatorClassValue(), for the URL that the module's code is about to use: the connection's \c url option,
        or, without one, the connection's <tt>real_url ?? url</tt> (see the \c url key of the options that the
        connection returns; qore#9330); see \c ConnectionProvider::AbstractConnection::isCreatorClassOption() and
        \c ConnectionProvider::AbstractConnection::isCreatorClassUrl()

        @param conn the connection, if any; @ref False is returned without one
        @param url the URL that the module's code is about to use

        @return @ref True if \a url is the \c url option or the real URL that a creator that may load classes gave
        the connection

        @since JdbcDataProvider 1.0
    */
    static bool isCreatorClassUrlValue(*JdbcConnection conn, auto url) {
        if (!Priv::HaveCreatorClassApi || !(conn instanceof AbstractConnection)) {
            return False;
        }
        auto c = conn;
        return c.isCreatorClassOption("url", url) || c.isCreatorClassUrl(url);
    }

    #! Returns the confined source connection for a data provider, and proves the connection is genuine (qore#7944)
    /** The data providers call this static method instead of getDataProviderSource() on a connection object given to
        them: that method is public and overridable, so an object of a class that other code declares with the name
        and signature of this class (which the type check of the parameter accepts) would run its own.
        getLentDataProviderSource() is a \c final \c private method of the base connection class, which such a
        look-alike object does not have, so this method is refused for one; for a genuine connection it confines the
        members and options for a restricted borrower exactly as getDataProviderSource() does.
    */
    static JdbcConnection getConfiguredSource(JdbcConnection conn, *hash<auto> constructor_options) {
        return cast<JdbcConnection>(conn.getLentDataProviderSource(constructor_options));
    }

    #! Returns the entries of the connection's classpath option that its creator gave, with the creator's sandbox
    /** The data providers of the module add these entries under the sandbox policy of the code that created the
        connection (qore#7350).  The classpath is fixed when the connection is created: the classpath member given
        must be the one recorded then.  The object adds only those entries, so it grants nothing that using the connection
        does not.  A static method, as getConfiguredSource(), so that no method of an object of a look-alike class
        that other code declares is called; the data providers call it only for a connection that
        getConfiguredSource() has proven genuine

        @param conn the connection
        @param jdbc_opts the options of the connection that the data provider is created from (the connection itself,
        or the private copy of it that ConnectionProvider makes for a restricted borrower), as getJdbcOptions()
        returned them, read once for this check and for their use

        @return the creator's classpath entries; @ref nothing if the connection has none recorded

        @throw CONNECTION-OPTION-ERROR the classpath member, the \c driver_class member or the URL differs from the one
        recorded when the connection was created
    */
    static *Jni::org::qore::jni::CreatorClasspath getCreatorClasspath(JdbcConnection conn, hash<auto> jdbc_opts) {
        JdbcConnection::checkCreatorMembers(conn, jdbc_opts);
        return conn.creator_classpath;
    }

    #! Returns True if a connection made with the given values has only its own values
    /** The creator of the connection chose its values, and the calling code chooses the options that it gives and the
        login if a member with it was changed after the connection was created (see @ref jdbc_own_values in the
        documentation of the jni module).  A static method, as getCreatorClasspath()

        @param conn the connection
        @param login_opts the options that the connection is made with, read once for this check and for their use
        @param options the options that the calling code gives, if any

        @return True if the driver is not given any value of the process
    */
    static bool hasOwnValues(JdbcConnection conn, hash<auto> login_opts, *hash<auto> options) {
        return conn.creator_own_values
            || ((options || conn.creator_login !== JdbcConnection::getLogin(login_opts))
                && Jni::org::qore::jni::jdbc_own_values_required());
    }

    #! Returns the user name and the password of the options
    private:internal static hash<auto> getLogin(hash<auto> login_opts) {
        return {
            "user": login_opts.user,
            "password": login_opts.password,
        };
    }

    #! Refuses the options if the members that select code are not the ones recorded when the connection was created
    /** The classpath, the \c driver_class option and the URL are fixed when the connection is created (qore#7350)

        @param conn the connection
        @param jdbc_opts the options of the connection as getJdbcOptions() returned them, read once for this check and
        for their use

        @throw CONNECTION-OPTION-ERROR a member differs from the one recorded when the connection was created
    */
    private:internal static checkCreatorMembers(JdbcConnection conn, hash<auto> jdbc_opts) {
        Priv::check_creator_classpath(conn.name, "opts.classpath", jdbc_opts.classpath, conn.creator_classpath);
        Priv::check_creator_members(conn.name, conn.creator_members, JdbcConnection::getCodeMembers(jdbc_opts));
    }

    #! Returns the members that select the code that the connection loads, by member name (qore#7350)
    /** @param jdbc_opts the options as getJdbcOptions() returns them
    */
    private:internal static hash<auto> getCodeMembers(hash<auto> jdbc_opts) {
        return {
            # the URL, whose properties can name classes for the driver to load
            "url": jdbc_opts.url,
            "opts.driver_class": jdbc_opts.driver_class,
        };
    }

    #! Returns options that can be used to create JDBC data providers
    /** The \c url key is the JDBC URL that the driver is given: the \c url option, or, if the connection has no
        \c url option, the URL of the connection itself, which is then a JDBC URL (as \c jdbc:postgresql://host/db).
        A connection URL with the connection's own scheme (as <tt>jdbc-dp://name</tt>) is not a JDBC URL, and no driver
        accepts it (qore#9330)

        @note since qore#7944 this method is \c final, so that the data providers can call it on a genuine source
        connection without a subclass overriding it
    */
    final hash<auto> getJdbcOptions() {
        return self.opts + {
            "url": self.opts.url ?? real_url ?? url,
        };
    }

    #! Returns the hash of the connection's URL, made from the URL with its credentials masked (qore#9296)
    /** The URL is not parsed with \c Qore::parse_url(), which refuses a URL whose scheme has a \c ":" (as
        \c jdbc:postgresql); the hash, which is given as the \c url_hash of the connection's information, has no
        credential (see \c Priv::ConnectionUrlMasker::parseUrl())
    */
    private hash<auto> parseUrl(string url) {
        return Priv::ConnectionUrlMasker::parseUrl(url);
    }

    #! Returns the URL of the connection with its credentials masked (qore#9296)
    /** The safe URL, which the connection gives in its information, its ping results and getSafeUrl(), has the
        password of any user information and the values of the URL properties with a sensitive name masked (see
        \c Priv::ConnectionUrlMasker)
    */
    private string getSafeUrl(hash<auto> urlh) {
        return Priv::ConnectionUrlMasker::maskUrl(url);
    }

    #! Returns the ConnectionSchemeInfo hash for this object
    private hash<ConnectionSchemeInfo> getConnectionSchemeInfoImpl() {
        return ConnectionScheme;
    }

    #! Override to set child data provider capabilities once per child class
    private setChildCapabilities() {
        children_can_support_apis = True;
        children_can_support_records = True;
    }

    #! This method must return the connection object corresponding to the object's configuration
    /** @param connect if @ref True "True" then the connection should be returned connected (and if
        possible a round-trip "ping" of the server should be made)
        @param rtopts options to override connection options

        @return the connection object
    */
    private object getImpl(bool connect = True, *hash<auto> rtopts) {
        # ConnectionProvider confines the members and runtime options for code that the host lent the connection to,
        # also when a subclass calls this method directly, as in MqttConnection
        JdbcConnection src = cast<JdbcConnection>(getLentTargetSource(rtopts));
        # the options are read once, and the classpath that is checked is the one that is used: the classpath is fixed
        # when the connection is created, so a changed member is refused before any entry is added (qore#7350)
        hash<auto> copts = src.getJdbcOptions();
        JdbcConnection::checkCreatorMembers(src, copts);
        if (rtopts) {
            # check any caller-supplied runtime options that select a class, classpath or URL properties (qore#8315)
            Priv::checkJdbcClassOptions(rtopts);
            copts += rtopts;
        }
        # a class option of the connection's creator is not refused to code that the host lent it to (qore#5742), and
        # the creator's classpath entries are added under the creator's sandbox policy (qore#7350)
        Priv::prepareJdbcDriver(copts, src, src.creator_classpath);
        bool own_values = JdbcConnection::hasOwnValues(src, copts, rtopts);
        # the driver's error can name the URL: it is given with its credentials masked (qore#9296)
        return Priv::ConnectionUrlMasker::call(auto sub () {
            return Priv::get_java_connection(copts, own_values);
        }, copts.url);
    }
}
}

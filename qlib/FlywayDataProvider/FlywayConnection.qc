# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore FlywayDataProvider module definition

/** FlywayConnection.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the FlywayDataProvider module
public namespace FlywayDataProvider {
#! Class for Flyway connections
public class FlywayConnection inherits ConnectionProvider::AbstractConnectionWithInfo {
    #! Returns the functional domains of the connection's clients (qoretechnologies/qore#7096)
    /** The clients migrate a database with the SQL migration files of the \c locations option
    */
    private final int getConnectionDomainsImpl() {
        return DOM_DATABASE | DOM_FILESYSTEM;
    }

    public {
        #! Connection entry info
        const ConnectionScheme = ConnectionProvider::connection_scheme_presentation("FlywayDataProvider",
            "FlywayConnection", "en", <ConnectionSchemeInfo>{
            "display_name": "Flyway Connection",
            "short_desc": "A connection for Flyway database schema migration",
            "desc": "A connection for Flyway database schema migration providing JDBC URL, "
                "credentials, and migration locations",
            "cls": Class::forName("FlywayConnection"),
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
                "locations": <ConnectionOptionInfo>{
                    "display_name": "Migration locations",
                    "short_desc": "Filesystem paths to SQL migration directories",
                    "type": "list",
                    "desc": "A list of filesystem paths to directories containing SQL migration "
                        "files.\n\nPaths are automatically prefixed with `filesystem:` if no prefix "
                        "is given",
                },
                "schemas": <ConnectionOptionInfo>{
                    "display_name": "Schemas",
                    "short_desc": "Database schemas to manage",
                    "type": "list",
                    "desc": "An optional list of database schema names to manage with Flyway",
                },
                "table": <ConnectionOptionInfo>{
                    "display_name": "History table",
                    "short_desc": "The name of the Flyway schema history table",
                    "type": "string",
                    "desc": "The name of the Flyway schema history table; default is "
                        "`flyway_schema_history`",
                },
            },
            "schemes": {
                "flyway": True,
            },
        });
    }

    private:internal {
        #! The code-selecting members (\c url and normalized \c locations) recorded at creation/deserialization (qore#8315)
        transient *hash<auto> creator_code_members;

        #! True if the connection has only the values that it was given, as sandboxed code created it
        /** Taken when the connection is created, also when it is deserialized, as creator_code_members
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
        DataProviderActionCatalog::checkSandboxAccess(FlywayDataProvider::AppName);
        recordCreatorCodeMembers();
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
        DataProviderActionCatalog::checkSandboxAccess(FlywayDataProvider::AppName);
        recordCreatorCodeMembers();
    }

    #! Checks and records the creator's code-selecting members on deserialization (qore#8315)
    private:internal deserializeMembers(*hash<auto> members) {
        recordCreatorCodeMembers();
    }

    #! Checks the creator's URL-property and location options and records them (qore#8315)
    private:internal recordCreatorCodeMembers() {
        hash<auto> copts = getFlywayOptions();
        list<string> locations = Priv::get_flyway_locations(copts.locations);
        Priv::checkFlywayClassOptionsNormalized(copts.url, locations);
        creator_code_members = {
            "url": copts.url,
            "locations": locations,
        };
        creator_own_values = Jni::org::qore::jni::jdbc_own_values_required();
        creator_login = FlywayConnection::getLogin(copts);
    }

    #! Reads, normalizes once, and checks the connection options and any caller overrides (qore#8315)
    /** Reads getFlywayOptions() once and normalizes locations once (avoiding TOCTOU races and stateful toString()
        double-evaluation); returns a hash whose \c locations key is the exact normalized \c list<string> to pass to
        QoreFlywayRunner
    */
    private:internal hash<auto> getCheckedFlywayOptions(*hash<auto> override_opts) {
        hash<auto> src_opts = getFlywayOptions();
        list<string> src_locs = Priv::get_flyway_locations(src_opts.locations);
        hash<auto> copts = src_opts;
        copts.locations = src_locs;
        *list<string> ov_locs;
        if (override_opts) {
            if (exists override_opts.locations) {
                ov_locs = Priv::get_flyway_locations(override_opts.locations);
            }
            copts += override_opts;
            if (exists override_opts.locations) {
                copts.locations = ov_locs;
            }
        }
        if (creator_code_members) {
            if (creator_code_members.url !== src_opts.url) {
                throw "CONNECTION-OPTION-ERROR", sprintf("connection %y: the member 'url' differs from the one "
                    "recorded when the connection was created; the members of a connection that select the code that "
                    "it loads are fixed when it is created: create a new connection for other values", name);
            }
            if (creator_code_members.locations !== src_locs) {
                throw "CONNECTION-OPTION-ERROR", sprintf("connection %y: the member 'opts.locations' differs from the "
                    "one recorded when the connection was created; the members of a connection that select the code "
                    "that it loads are fixed when it is created: create a new connection for other values", name);
            }
            if (override_opts) {
                Priv::checkFlywayClassOptionsNormalized(override_opts.url, ov_locs);
            }
            # a class option of the connection's creator is not refused to code that the host lent it to (qore#5742);
            # sandboxed borrowers and older ConnectionProvider modules without isCreatorClassOption() are still checked
            Priv::checkFlywayClassOptionsNormalized(src_opts.url, src_locs, self, src_opts.locations);
        } else {
            Priv::checkFlywayClassOptionsNormalized(copts.url, copts.locations);
        }
        return copts;
    }

    #! Returns the string type name for the connection object
    string getType() {
        return "flyway";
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
        return "Flyway";
    }

    #! Returns a @ref FlywayDataProvider object for this connection
    /** @param constructor_options any additional constructor options for the data provider

        @return a data provider object for this connection, if supported
    */
    AbstractDataProvider getDataProvider(*hash<auto> constructor_options) {
        # the data provider takes its options from getDataProviderSource() (qore#7811)
        return new FlywayDataProvider(self, constructor_options);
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
    final FlywayConnection getDataProviderSource(*hash<auto> constructor_options) {
        return cast<FlywayConnection>(getLentDataProviderSource(constructor_options));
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

        @since FlywayDataProvider 1.0
    */
    static bool isCreatorClassValue(*FlywayConnection conn, string opt, auto value) {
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

        @since FlywayDataProvider 1.0
    */
    static bool isCreatorClassUrlValue(*FlywayConnection conn, auto url) {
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
    static FlywayConnection getConfiguredSource(FlywayConnection conn, *hash<auto> constructor_options) {
        return cast<FlywayConnection>(conn.getLentDataProviderSource(constructor_options));
    }

    #! Returns the single-read, normalized and validated Flyway options for a genuine connection (qore#8315)
    static hash<auto> getCheckedOptions(FlywayConnection conn, *hash<auto> constructor_options,
            Priv::CreatorOptions token) {
        Priv::check_token(token);
        FlywayConnection src = cast<FlywayConnection>(conn.getLentDataProviderSource(constructor_options));
        return src.getCheckedFlywayOptions(constructor_options);
    }

    #! Returns True if a connection made with the given values has only its own values
    /** The creator of the connection chose its values, and the calling code chooses the options that it gives and the
        login if a member with it was changed after the connection was created (see @ref jdbc_own_values in the
        documentation of the jni module).  A static method, as getCheckedOptions()

        @param conn the connection
        @param login_opts the options that the connection is made with, read once for this check and for their use
        @param options the options that the calling code gives, if any

        @return True if the driver is not given any value of the process
    */
    static bool hasOwnValues(FlywayConnection conn, hash<auto> login_opts, *hash<auto> options) {
        return conn.creator_own_values
            || ((options || conn.creator_login !== FlywayConnection::getLogin(login_opts))
                && Jni::org::qore::jni::jdbc_own_values_required());
    }

    #! Returns the user name and the password of the options
    private:internal static hash<auto> getLogin(hash<auto> login_opts) {
        return {
            "user": login_opts.user,
            "password": login_opts.password,
        };
    }

    #! Returns options that can be used to create Flyway data providers
    /** The \c url key is the JDBC URL that the driver is given: the \c url option, or, if the connection has no
        \c url option, the URL of the connection itself, which is then a JDBC URL (as \c jdbc:postgresql://host/db).
        A connection URL with the connection's own scheme (as <tt>flyway://name</tt>) is not a JDBC URL, and no driver
        accepts it (qore#9330)

        @note since qore#7944 this method is \c final, so that the data providers can call it on a genuine source
        connection without a subclass overriding it
    */
    final hash<auto> getFlywayOptions() {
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
        FlywayConnection src = cast<FlywayConnection>(getLentTargetSource(rtopts));
        hash<auto> copts = src.getCheckedFlywayOptions(rtopts);
        return get_flyway_runner(copts, False, FlywayConnection::hasOwnValues(src, copts, rtopts));
    }
}
}

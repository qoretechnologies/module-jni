# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore JakartaJmsDataProvider module definition

/** JmsConnection.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the JakartaJmsDataProvider module
public namespace JakartaJmsDataProvider {
#! Class for JMS connections
/** supports the options from @ref JakartaJmsDataProvider::JmsDataProvider::ConstructorOptions
*/
public class JmsConnection inherits ConnectionProvider::AbstractConnectionWithInfo {
    #! Returns the functional domains of the connection's clients (qoretechnologies/qore#7096)
    /** The clients connect to a JMS broker and load the provider classes of the \c provider_classpath option from
        the file system
    */
    private final int getConnectionDomainsImpl() {
        return DOM_NETWORK | DOM_FILESYSTEM;
    }

    public {
        #! Connection entry info
        const ConnectionScheme = ConnectionProvider::connection_scheme_presentation("JakartaJmsDataProvider",
            "JmsConnection", "en", <ConnectionSchemeInfo>{
            "display_name": "JMS Connection",
            "short_desc": "A connection to a Jakarta JMS messaging broker",
            "desc": "A connection to a Jakarta JMS 3.x messaging broker (e.g. ActiveMQ Artemis, TIBCO EMS, "
                "IBM MQ, Oracle AQ)",
            "cls": Class::forName("JmsConnection"),
            "options": {
                "connection_factory_class": <ConnectionOptionInfo>{
                    "display_name": "Connection factory class",
                    "short_desc": "Fully-qualified Java class name of the JMS ConnectionFactory",
                    "type": "string",
                    "desc": "Fully-qualified Java class name of the JMS ConnectionFactory implementation "
                        "(e.g. `org.apache.activemq.artemis.jms.client.ActiveMQConnectionFactory`)",
                    "required": True,
                },
                "provider_classpath": <ConnectionOptionInfo>{
                    "display_name": "Provider classpath",
                    "short_desc": "Comma-separated list of JAR files or directories for the JMS provider",
                    "type": "string",
                    "desc": "Comma-separated list of JAR files or directories to add to the classpath "
                        "for the JMS provider (e.g. the Artemis client JARs)",
                },
                "username": <ConnectionOptionInfo>{
                    "display_name": "Username",
                    "short_desc": "The username for authentication",
                    "type": "string",
                    "desc": "The username for authentication with the JMS broker; if any",
                },
                "password": <ConnectionOptionInfo>{
                    "display_name": "Password",
                    "short_desc": "The password for authentication",
                    "type": "string",
                    "desc": "The password for authentication with the JMS broker; if any",
                    "sensitive": True,
                },
                "client_id": <ConnectionOptionInfo>{
                    "display_name": "Client ID",
                    "short_desc": "The JMS client ID for durable subscriptions",
                    "type": "string",
                    "desc": "The JMS client ID; required for durable topic subscriptions",
                },
                "session_mode": <ConnectionOptionInfo>{
                    "display_name": "Session mode",
                    "short_desc": "The JMS session acknowledgment mode",
                    "type": "string",
                    "desc": "The JMS session acknowledgment mode of the pooled sessions; the polling provider "
                        "always uses a transacted session of its own, so that a message is acknowledged only "
                        "after its observers have accepted it",
                    "default_value": "AUTO_ACKNOWLEDGE",
                    "allowed_values": (
                        <AllowedValueInfo>{
                            "display_name": "Auto Acknowledge",
                            "short_desc": "Automatic message acknowledgment",
                            "desc": "The session automatically acknowledges a client's receipt of a message "
                                "either when the session has successfully returned from a call to receive "
                                "or when the message listener the session has called to process the message "
                                "successfully returns",
                            "value": "AUTO_ACKNOWLEDGE",
                        },
                        <AllowedValueInfo>{
                            "display_name": "Client Acknowledge",
                            "short_desc": "Client explicitly acknowledges messages",
                            "desc": "The client acknowledges a consumed message by calling the message's "
                                "acknowledge method. Acknowledging a consumed message acknowledges all "
                                "messages that the session has consumed",
                            "value": "CLIENT_ACKNOWLEDGE",
                        },
                        <AllowedValueInfo>{
                            "display_name": "Dups OK Acknowledge",
                            "short_desc": "Lazy acknowledgment allowing duplicates",
                            "desc": "The session lazily acknowledges the delivery of messages. This is "
                                "likely to result in the delivery of some duplicate messages if the JMS "
                                "provider fails, so it should only be used by consumers that can tolerate "
                                "duplicate messages",
                            "value": "DUPS_OK_ACKNOWLEDGE",
                        },
                        <AllowedValueInfo>{
                            "display_name": "Session Transacted",
                            "short_desc": "Transactional session",
                            "desc": "The session is transacted; messages are delivered in a transaction "
                                "and must be committed or rolled back",
                            "value": "SESSION_TRANSACTED",
                        },
                    ),
                },
                "connection_timeout_ms": <ConnectionOptionInfo>{
                    "display_name": "Connection timeout (ms)",
                    "short_desc": "Connection timeout in milliseconds",
                    "type": "int",
                    "desc": "Connection timeout in milliseconds; used for ping/connection test",
                    "default_value": 5000,
                },
                "max_sessions": <ConnectionOptionInfo>{
                    "display_name": "Max sessions",
                    "short_desc": "Maximum number of pooled JMS sessions",
                    "type": "int",
                    "desc": "Maximum number of JMS sessions in the session pool",
                    "default_value": 4,
                },
            },
            "schemes": {
                "jms": True,
            },
        });
    }

    #! Creates the object from the arguments
    constructor(string name, string desc, string url, hash<auto> attr = {}, hash<auto> options = {},
            *LoggerInterface logger) : AbstractConnectionWithInfo(name, desc, url, attr, options, logger) {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(JakartaJmsDataProvider::AppName);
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
        DataProviderActionCatalog::checkSandboxAccess(JakartaJmsDataProvider::AppName);
    }

    #! returns the string type name for the connection object
    string getType() {
        return "jms";
    }

    #! Returns @ref True, as this connection class returns a data provider with the @ref getDataProvider() method
    bool hasDataProvider() {
        return True;
    }

    #! Returns the data provider application name this connection serves
    *string getAppName() {
        return "JakartaJMS";
    }

    #! Returns a @ref JmsDataProvider object for this connection
    /** @param constructor_options any additional constructor options for the data provider

        @return a data provider object for this connection, if supported
    */
    AbstractDataProvider getDataProvider(*hash<auto> constructor_options) {
        # the data provider is created from the members that the connection's creator set and only with options that
        # cannot change its target, for code that the host lent the connection to and that is restricted from a
        # domain of its clients (ConnectionProvider's getLentDataProviderSource(); qore#7811)
        JmsConnection src = cast<JmsConnection>(getLentDataProviderSource(constructor_options));
        return new JmsDataProvider(src.orig_opts + {"url": src.url} + constructor_options,
            Priv::Token, src);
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

        @since JakartaJmsDataProvider 1.0
    */
    static bool isCreatorClassValue(*JmsConnection conn, string opt, auto value) {
        if (!Priv::HaveCreatorClassApi || !(conn instanceof AbstractConnection)) {
            return False;
        }
        # resolved at run time, so that the module also loads with an older ConnectionProvider; the method is final
        # in the base class, so no subclass can declare a method that this call selects
        auto c = conn;
        return c.isCreatorClassOption(opt, value);
    }

    #! Returns @ref True if a URL that can name classes is its creator's, who may load classes (qore#5742)
    /** As isCreatorClassValue(), for the URL that the module's code is about to use (the connection's
        <tt>real_url ?? url</tt>; see \c ConnectionProvider::AbstractConnection::isCreatorClassUrl())

        @param conn the connection, if any; @ref False is returned without one
        @param url the URL that the module's code is about to use

        @return @ref True if \a url is the real URL that a creator that may load classes gave the connection

        @since JakartaJmsDataProvider 1.0
    */
    static bool isCreatorClassUrlValue(*JmsConnection conn, auto url) {
        if (!Priv::HaveCreatorClassApi || !(conn instanceof AbstractConnection)) {
            return False;
        }
        auto c = conn;
        return c.isCreatorClassUrl(url);
    }

    #! Returns the ConnectionSchemeInfo hash for this object
    private hash<ConnectionSchemeInfo> getConnectionSchemeInfoImpl() {
        return ConnectionScheme;
    }

    #! Returns a hash of data provider constructor option info, if applicable
    private *hash<string, hash<DataProviderOptionInfo>> getDataProviderConstructorOptionsImpl() {
        return JmsDataProvider::ConstructorOptions;
    }

    #! Override to set child data provider capabilities once per child class
    private setChildCapabilities() {
        children_can_support_observers = True;
        children_can_support_messages = True;
    }

    #! this method must return the connection object corresponding to the object's configuration
    /** @param connect if @ref True "True" then the connection should be returned connected
        @param rtopts options to override connection options

        @return the connection object
    */
    private JmsConnectionWrapper getImpl(bool connect = True, *hash<auto> rtopts) {
        # the members of the creator and only runtime options that cannot change the target for code that the host
        # lent the connection to, also when a subclass calls this method directly (qore#7811)
        JmsConnection src = cast<JmsConnection>(getLentTargetSource(rtopts));
        hash<auto> copts = src.orig_opts + {"url": src.url} + rtopts;
        # ConnectionProvider confines the members and runtime options for code that the host lent the connection to
        ConnectionFactory factory = JmsDataProviderBase::createConnectionFactory(copts, Priv::Token, src);
        if (!connect) {
            return new JmsConnectionWrapper(factory);
        }
        Connection conn = JmsDataProviderBase::createJmsConnection(factory, copts);
        # create a test session for ping
        int mode = JmsDataProviderBase::getSessionMode(copts.session_mode ?? "AUTO_ACKNOWLEDGE");
        Session test_session = conn.createSession(mode);
        test_session.close();
        return new JmsConnectionWrapper(factory, conn);
    }
}
}

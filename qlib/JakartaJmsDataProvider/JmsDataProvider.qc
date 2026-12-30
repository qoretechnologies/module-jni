# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore JakartaJmsDataProvider module definition

/** JmsDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! Root data provider for JMS messaging functionality
/** getConnectionOptions(), getJmsConnection(), getConnectionFactory() and getSessionPool() are \c final and refuse the
    credentials and the broker connection authenticated with them (\c PERMISSION-DENIED) to code restricted from the
    \c NETWORK or \c FILESYSTEM functional domain, also to the code that the provider was lent to, and to sandboxed
    code; the members that hold them are \c private:internal.

    Objects of this class cannot be serialized (\c SERIALIZATION-ERROR), as they hold the broker connection, the
    connection factory and the session pool, authenticated with the credentials of their creator; the members that hold
    them are \c transient (qore#7944).  A copy uses the connection and the session pool of the original, which closes
    them when it is deleted.

    @note The credentials are protected from code that a restricting sandbox governs.  The reflection module lets
    code that is restricted only by parse options (such as \c PO_NO_FILESYSTEM) read the internals of objects, and a
    sandbox that trusts the code with uncontrolled APIs (\c SandboxManager::setUncontrolledApiPolicy()) does so,
    too, so neither of them is a credential boundary
*/
public class JmsDataProvider inherits JmsDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "jms",
            "desc": "Parent data provider for Jakarta JMS messaging functionality",
            "supports_children": True,
            "children_can_support_apis": True,
            "children_can_support_observers": True,
            "children_can_support_messages": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = {
            "url": <DataProviderOptionInfo>{
                "display_name": "URL",
                "short_desc": "The URL to the JMS broker",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The URL to the JMS broker (e.g. `tcp://localhost:61616`)",
                "sensitive": True,
                "required": True,
            },
            "connection_factory_class": <DataProviderOptionInfo>{
                "display_name": "Connection Factory Class",
                "short_desc": "Fully-qualified Java class name of the JMS ConnectionFactory",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "Fully-qualified Java class name of the JMS ConnectionFactory implementation "
                    "(e.g. `org.apache.activemq.artemis.jms.client.ActiveMQConnectionFactory`)",
                "required": True,
            },
            "provider_classpath": <DataProviderOptionInfo>{
                "display_name": "Provider Classpath",
                "short_desc": "Comma-separated list of JAR files for the JMS provider",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "Comma-separated list of JAR files or directories to add to the classpath "
                    "for the JMS provider at runtime",
            },
            "username": <DataProviderOptionInfo>{
                "display_name": "Username",
                "short_desc": "The username for authentication",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The username for authentication with the JMS broker; if any",
            },
            "password": <DataProviderOptionInfo>{
                "display_name": "Password",
                "short_desc": "The password for authentication",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The password for authentication with the JMS broker; if any",
                "sensitive": True,
            },
            "client_id": <DataProviderOptionInfo>{
                "display_name": "Client ID",
                "short_desc": "The JMS client ID for durable subscriptions",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The JMS client ID; required for durable topic subscriptions",
            },
            "session_mode": <DataProviderOptionInfo>{
                "display_name": "Session Mode",
                "short_desc": "The JMS session acknowledgment mode",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The JMS session acknowledgment mode of the pooled sessions; the polling provider "
                    "always uses a transacted session of its own, so that a message is acknowledged only after "
                    "its observers have accepted it",
                "default_value": "AUTO_ACKNOWLEDGE",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "display_name": "Auto Acknowledge",
                        "short_desc": "Automatic message acknowledgment",
                        "desc": "The session automatically acknowledges a client's receipt of a message",
                        "value": "AUTO_ACKNOWLEDGE",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Client Acknowledge",
                        "short_desc": "Client explicitly acknowledges messages",
                        "desc": "The client acknowledges a consumed message by calling the message's "
                            "acknowledge method",
                        "value": "CLIENT_ACKNOWLEDGE",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Dups OK Acknowledge",
                        "short_desc": "Lazy acknowledgment allowing duplicates",
                        "desc": "The session lazily acknowledges the delivery of messages",
                        "value": "DUPS_OK_ACKNOWLEDGE",
                    },
                    <AllowedValueInfo>{
                        "display_name": "Session Transacted",
                        "short_desc": "Transactional session",
                        "desc": "The session is transacted",
                        "value": "SESSION_TRANSACTED",
                    },
                ),
            },
            "destination": <DataProviderOptionInfo>{
                "display_name": "Destination",
                "short_desc": "Default destination for messaging operations",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "Default destination in format `queue://name` or `topic://name`; "
                    "used by the polling provider for event subscription",
            },
            "message_selector": <DataProviderOptionInfo>{
                "display_name": "Message Selector",
                "short_desc": "JMS message selector for filtering messages",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "A JMS SQL-92 message selector expression for filtering incoming messages "
                    "(e.g. `priority > 5 AND color = 'red'`)",
            },
            "refusal_delay_ms": <DataProviderOptionInfo>{
                "display_name": "Refusal Delay (ms)",
                "short_desc": "The initial delay in milliseconds before a refused message is delivered again",
                "type": AbstractDataProviderTypeMap."int",
                "desc": "The delay in milliseconds before the polling provider rolls back the transaction of a "
                    "message that an observer refused, so that the broker delivers it again; it doubles with "
                    "each delivery of the message up to `max_refusal_delay_ms`",
                "default_value": 1000,
            },
            "max_refusal_delay_ms": <DataProviderOptionInfo>{
                "display_name": "Max Refusal Delay (ms)",
                "short_desc": "The maximum delay in milliseconds before a refused message is delivered again",
                "type": AbstractDataProviderTypeMap."int",
                "desc": "The maximum delay in milliseconds before the polling provider rolls back the "
                    "transaction of a message that an observer refused",
                "default_value": 60000,
            },
            "dead_letter_destination": <DataProviderOptionInfo>{
                "display_name": "Dead-Letter Destination",
                "short_desc": "The destination of the messages that an observer refuses permanently",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The destination, in format `queue://name` or `topic://name`, to which the polling "
                    "provider moves a message that an observer refuses permanently (by throwing "
                    "`JMS-MESSAGE-REJECTED`) or that cannot be converted to an event; without it, such a "
                    "message is acknowledged and logged as an error",
            },
            "max_sessions": <DataProviderOptionInfo>{
                "display_name": "Max Sessions",
                "short_desc": "Maximum number of pooled JMS sessions",
                "type": AbstractDataProviderTypeMap."int",
                "desc": "Maximum number of JMS sessions in the session pool",
                "default_value": 4,
            },
            "connection_timeout_ms": <DataProviderOptionInfo>{
                "display_name": "Connection Timeout (ms)",
                "short_desc": "Connection timeout in milliseconds",
                "type": AbstractDataProviderTypeMap."int",
                "desc": "Connection timeout in milliseconds for operations like request-reply",
                "default_value": 5000,
            },
        };

        #! Child data provider map
        const ChildMap = {
            "producer": Class::forName("JmsProducerDataProvider"),
            "browser": Class::forName("JmsBrowserDataProvider"),
            "polling": Class::forName("JmsPollingDataProvider"),
        };
    }

    private:internal {
        # private:internal: the factory, the connection and the session pool give the host's broker connection,
        # authenticated with its credentials, so subclasses, which restricted code can declare, cannot read them; the
        # module's classes use the token-gated accessors (qore#7944)

        #! The JMS ConnectionFactory
        transient ConnectionFactory factory;

        #! The JMS Connection
        transient Connection jms_conn;

        #! The session pool
        transient JmsSessionPool session_pool;
    }

    #! Creates the object from constructor options
    constructor(*hash<auto> options) : JmsDataProviderBase(options ?? {}) {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(JakartaJmsDataProvider::AppName);
        init(options, False, NOTHING);
    }

    #! Creates the object from the options of a connection's creator (qore#7811)
    /** The connection is confined to the members and options that its creator gave it for code that it was lent to

        @param options the options
        @param token the module's token
        @param src the connection that the options were taken from: a class option that its creator gave it, when
        that creator may load classes, is not refused to code restricted from the \c UNCONTROLLED_API functional
        domain (qore#5742)
        @param creator_classpath the entries of the connection's \c provider_classpath option that its creator gave,
        which are added under the creator's sandbox policy (qore#7350)
    */
    constructor(*hash<auto> options, Priv::CreatorOptions token, *JmsConnection src,
            *Jni::org::qore::jni::CreatorClasspath creator_classpath) : JmsDataProviderBase(options ?? {}) {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(JakartaJmsDataProvider::AppName);
        # the token is checked by identity: other code can declare a class that the type check accepts (qore#7944)
        Priv::check_token(token);
        init(options, True, src, creator_classpath);
    }

    #! Creates the object from the options
    /** @param options the options of the calling code, or of a connection's creator
        @param creator_options if the options are those of a connection's creator
        @param src the connection that the options were taken from, if any
        @param creator_classpath the provider classpath entries of a connection's creator
    */
    private:internal init(*hash<auto> options, bool creator_options, *JmsConnection src,
            *Jni::org::qore::jni::CreatorClasspath creator_classpath) {
        # private:internal: a subclass, which code restricted from the file system can declare, cannot call it
        # (qore#7811)
        # not a virtual call: the options can be those of a connection's creator, with its password, which an
        # override of checkOptions() in a subclass would receive (qore#7944)
        hash<auto> copts = AbstractDataProvider::checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options);
        setOptionsIntern(copts, Priv::Token);

        # create connection factory
        factory = creator_options
            ? JmsDataProviderBase::createConnectionFactory(copts, Priv::Token, src, creator_classpath)
            : JmsDataProviderBase::createConnectionFactory(copts);

        # create JMS connection
        jms_conn = JmsDataProviderBase::createJmsConnection(factory, copts);

        # create session pool
        int ack_mode = JmsDataProviderBase::getSessionMode(copts.session_mode ?? "AUTO_ACKNOWLEDGE");
        session_pool = new JmsSessionPool(jms_conn, ack_mode, copts.max_sessions ?? 4, copts.url);

        # start the connection to allow message delivery; a client can connect then: its error is given with the URL
        # masked (qore#9296)
        Priv::ConnectionUrlMasker::call(sub () { jms_conn.start(); }, copts.url);
    }

    private:internal {
        #! The unique hash of the object that made the connection and the session pool, and closes them
        /** Copied with the other members, and set for a deserialized object: a copy, also one whose copy() was refused
            or ended by a limit before it started, is not this object, and its destructor leaves what the original holds
        */
        transient string owner = self.uniqueHash();
    }

    destructor() {
        if (owner != self.uniqueHash()) {
            return;
        }
        # the connection is closed whatever happens to the sessions, which end with it
        on_exit if (jms_conn) {
            try {
                Priv::JavaObjectCloser::close(jms_conn);
            } catch () {
                # ignore
            }
        }
        if (session_pool) {
            session_pool.close();
        }
    }

    string getName() {
        return "jms";
    }

    #! Returns the JMS Connection
    /** The connection to the broker is authenticated with the credentials of the provider's creator.

        @return the JMS Connection

        @throw PERMISSION-DENIED the calling code, or the code that the provider was lent to, is restricted from the
        \c NETWORK or \c FILESYSTEM functional domain (see
        @ref Qore::SandboxManager::isLentToRestricted() "SandboxManager::isLentToRestricted()"), or is sandboxed (see
        @ref Qore::SandboxManager::callerMayReceiveHostSecrets() "SandboxManager::callerMayReceiveHostSecrets()")

        @note since qore#7944 this method is \c final and refuses restricted and sandboxed code; a sandbox that
        trusts the code with uncontrolled APIs can read the internals of objects with the reflection module, so it is
        not a credential boundary (see the class documentation)
    */
    final Connection getJmsConnection() {
        Priv::check_host_secrets("connection");
        return jms_conn;
    }

    #! Returns the JMS ConnectionFactory
    /** @return the JMS ConnectionFactory, which is configured for the broker of the provider's creator

        @throw PERMISSION-DENIED the calling code, or the code that the provider was lent to, is restricted from the
        \c NETWORK or \c FILESYSTEM functional domain (see
        @ref Qore::SandboxManager::isLentToRestricted() "SandboxManager::isLentToRestricted()"), or is sandboxed (see
        @ref Qore::SandboxManager::callerMayReceiveHostSecrets() "SandboxManager::callerMayReceiveHostSecrets()")

        @note since qore#7944 this method is \c final and refuses restricted and sandboxed code; a sandbox that
        trusts the code with uncontrolled APIs can read the internals of objects with the reflection module, so it is
        not a credential boundary (see the class documentation)
    */
    final ConnectionFactory getConnectionFactory() {
        Priv::check_host_secrets("connection factory");
        return factory;
    }

    #! Returns the session pool
    /** The sessions are created with the connection to the broker, authenticated with the credentials of the
        provider's creator.

        @return the session pool

        @throw PERMISSION-DENIED the calling code, or the code that the provider was lent to, is restricted from the
        \c NETWORK or \c FILESYSTEM functional domain (see
        @ref Qore::SandboxManager::isLentToRestricted() "SandboxManager::isLentToRestricted()"), or is sandboxed (see
        @ref Qore::SandboxManager::callerMayReceiveHostSecrets() "SandboxManager::callerMayReceiveHostSecrets()")

        @note since qore#7944 this method is \c final and refuses restricted and sandboxed code; a sandbox that
        trusts the code with uncontrolled APIs can read the internals of objects with the reflection module, so it is
        not a credential boundary (see the class documentation)
    */
    final JmsSessionPool getSessionPool() {
        Priv::check_host_secrets("session pool");
        return session_pool;
    }

    #! Returns the connection options
    /** The options are the ones that the provider's creator gave it, with the credentials (\c username and
        \c password).

        @return the connection options

        @throw PERMISSION-DENIED the calling code, or the code that the provider was lent to, is restricted from the
        \c NETWORK or \c FILESYSTEM functional domain (see
        @ref Qore::SandboxManager::isLentToRestricted() "SandboxManager::isLentToRestricted()"), or is sandboxed (see
        @ref Qore::SandboxManager::callerMayReceiveHostSecrets() "SandboxManager::callerMayReceiveHostSecrets()")

        @par Example:
        @code{.py}
hash<auto> opts = provider.getConnectionOptions();
        @endcode

        @note since qore#7944 this method is \c final and refuses restricted and sandboxed code; a sandbox that
        trusts the code with uncontrolled APIs can read the internals of objects with the reflection module, so it is
        not a credential boundary (see the class documentation)
    */
    final hash<auto> getConnectionOptions() {
        Priv::check_host_secrets("connection options");
        return getOptionsIntern(Priv::Token);
    }

    #! Returns the session pool of a data provider for the module's child providers (qore#7944)
    /** Only the module's own token is accepted (Priv::check_token()).

        No method of the object given is called: the type check of the parameter also accepts an object of a class
        that other code declares with the name and signature of this class, whose methods would receive the token;
        such an object has no member of this class, so reading the member fails
    */
    static JmsSessionPool getSessionPoolOf(JmsDataProvider provider, Priv::CreatorOptions token) {
        Priv::check_token(token);
        return provider.session_pool;
    }

    #! Returns the connection factory of a data provider for the module's child providers (qore#7944)
    /** Only the module's own token is accepted (Priv::check_token()).

        No method of the object given is called: the type check of the parameter also accepts an object of a class
        that other code declares with the name and signature of this class, whose methods would receive the token;
        such an object has no member of this class, so reading the member fails
    */
    static ConnectionFactory getConnectionFactoryOf(JmsDataProvider provider, Priv::CreatorOptions token) {
        Priv::check_token(token);
        return provider.factory;
    }

    #! Returns data provider static info
    hash<DataProvider::DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Return data provider summary info
    *list<hash<DataProvider::DataProviderSummaryInfo>> getChildProviderSummaryInfo() {
        return map $1.getConstant("ProviderSummaryInfo").getValue(), ChildMap.iterator();
    }

    #! Returns a list of child data provider names, if any
    private *list<string> getChildProviderNamesImpl() {
        return keys ChildMap;
    }

    #! Returns the given child provider or @ref nothing if the given child is unknown
    private *DataProvider::AbstractDataProvider getChildProviderImpl(string name) {
        if (*Class cls = ChildMap{name}) {
            return cls.newObject(self);
        }
    }
}
}

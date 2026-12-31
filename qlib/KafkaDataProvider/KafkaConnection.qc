# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore KafkaDataProvider module definition

/** KafkaConnection.qc Copyright 2022 - 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the KafkaDataProvider module
public namespace KafkaDataProvider {
#! Class for Kafka connections
/** The connection's options that name a class for the Kafka client to load (@ref KafkaDataProviderBase::ClassOptions,
    the serializers and deserializers, \c sasl.jaas.config) and any client option that is neither an option of the
    connection nor of the data providers (@ref KafkaDataProviderBase::KnownClientOptions) are the choice of the code
    that creates the connection: they are checked for that code when the connection is created or deserialized
    (@ref KafkaDataProviderBase::checkClassOptions()), and the data providers of the connection use them for any code
    that uses the connection, also for code that the host lent it to, which is checked only for the options that it
    gives itself.  They are fixed when the connection is created: a connection whose such member differs from the one
    recorded then is refused when it is used (\c CONNECTION-OPTION-ERROR), whoever changed it; create a new connection
    for other values (qore#8326).  The command of \c sasl.kerberos.kinit.cmd is not fixed: it is checked for the code
    that uses the connection each time (see @ref KafkaDataProviderBase::checkCommandOptions())
*/
public class KafkaConnection inherits ConnectionProvider::AbstractConnectionWithInfo {
    #! Returns the functional domains of the connection's clients (qoretechnologies/qore#7096)
    /** The clients connect to a Kafka broker and read the AsyncAPI schema of the \c asyncapi option, which can be a
        file
    */
    private final int getConnectionDomainsImpl() {
        return DOM_NETWORK | DOM_FILESYSTEM;
    }

    public {
        #! Connection entry info
        const ConnectionScheme = ConnectionProvider::connection_scheme_presentation("KafkaDataProvider",
            "KafkaConnection", "en", <ConnectionSchemeInfo>{
            "display_name": "Kafka Connection",
            "short_desc": "A connection to a KAFKA server",
            "desc": "A connection to a KAFKA server",
            "cls": Class::forName("KafkaConnection"),
            "options": {
                # no default value: a connection without the option is told apart from one with "PLAINTEXT"
                "security.protocol": <ConnectionOptionInfo>{
                    "display_name": "Security protocol",
                    "short_desc": "The protocol used to connect to the brokers",
                    "type": "string",
                    "desc": "The protocol used to connect to the brokers:\n- `PLAINTEXT`: no TLS and no login\n"
                        "- `SSL`: TLS without a login\n- `SASL_PLAINTEXT`: a login without TLS\n"
                        "- `SASL_SSL`: TLS and a login\n\n"
                        "With `SASL_PLAINTEXT` and the `PLAIN` mechanism, the password is sent in readable form "
                        "over the network: use `SASL_SSL`\n\nIf no value is given, `PLAINTEXT` is used; "
                        "`ssl.*` and `sasl.*` options are then refused when the connection is used",
                    "allowed_values": (
                        <AllowedValueInfo>{
                            "value": "PLAINTEXT",
                        },
                        <AllowedValueInfo>{
                            "value": "SSL",
                        },
                        <AllowedValueInfo>{
                            "value": "SASL_PLAINTEXT",
                        },
                        <AllowedValueInfo>{
                            "value": "SASL_SSL",
                        },
                    ),
                },
                "bootstrap.servers": <ConnectionOptionInfo>{
                    "display_name": "Additional servers",
                    "short_desc": "One or more additional servers to use to connect to the Kafka cluster",
                    "desc": "A list of additional `host:port` pair strings to use for establishing the initial "
                        "connection to the Kafka cluster to be used in addition to the main server provided in the "
                        "connection URL. The client will make use of all servers irrespective of which servers are "
                        "specified here for bootstrapping; this list only impacts the initial "
                        "hosts used to discover the full set of servers.\n\n"
                        "This list should be in the form `host1:port1,host2:port2,...`\n\n"
                        "Since these servers are just used for the initial "
                        "connection to discover the full cluster membership (which may change dynamically), this "
                        "list need not contain the full set of servers (you may want more than one, though, in case "
                        "a server is down).",
                    "type": "list",
                },
                "asyncapi": <ConnectionOptionInfo>{
                    "display_name": "AsyncAPI schema",
                    "short_desc": "AsyncAPI schema URL or file path",
                    "type": "string",
                    "desc": "AsyncAPI schema URL or file path used by child producer and consumer providers to "
                        "validate Kafka message values. This option conflicts with `validator`",
                },
                "asyncapi_channel": <ConnectionOptionInfo>{
                    "display_name": "AsyncAPI channel",
                    "short_desc": "AsyncAPI channel for validation",
                    "type": "string",
                    "desc": "AsyncAPI channel name to use when `asyncapi` or `validator` is configured",
                },
                "validator": <ConnectionOptionInfo>{
                    "display_name": "AsyncAPI validator",
                    "short_desc": "AsyncAPI schema location or file data",
                    "type": "file-as-string",
                    "freeform": True,
                    "desc": "An AsyncAPI schema location or schema file data used by child producer and consumer "
                        "providers to validate Kafka message values. This option conflicts with `asyncapi` "
                        "and requires `asyncapi_channel`",
                },
                "ssl.key.password": <ConnectionOptionInfo>{
                    "display_name": "SSL key password",
                    "short_desc": "The password of the private key in the key store file",
                    "type": "string",
                    "desc": "The password of the private key in the key store file",
                    "sensitive": True,
                },
                "ssl.keystore.location": <ConnectionOptionInfo>{
                    "display_name": "SSL keystore location",
                    "short_desc": "The location of the key store file",
                    "type": "string",
                    "desc": "The location of the key store file. This is optional for clients and can be used "
                        "for two-way authentication for clients",
                },
                "ssl.keystore.password": <ConnectionOptionInfo>{
                    "display_name": "SSL keystore password",
                    "short_desc": "The store password for the key store file",
                    "type": "string",
                    "desc": "The store password for the key store file. This is optional for client and only needed "
                        "if `ssl.keystore.location` is configured.",
                    "sensitive": True,
                },
                "ssl.keystore.type": <ConnectionOptionInfo>{
                    "display_name": "SSL keystore type",
                    "short_desc": "The file format of the key store file",
                    "type": "string",
                    "desc": "The file format of the key store file",
                    "allowed_values": (
                        <AllowedValueInfo>{
                            "value": "JKS",
                        },
                        <AllowedValueInfo>{
                            "value": "PKCS12",
                        },
                        <AllowedValueInfo>{
                            "value": "PEM",
                        },
                    ),
                    "default_value": "PEM",
                },
                "ssl.truststore.location": <ConnectionOptionInfo>{
                    "display_name": "SSL truststore location",
                    "short_desc": "The location of the trust store file",
                    "type": "string",
                    "desc": "The location of the trust store file",
                },
                "ssl.truststore.password": <ConnectionOptionInfo>{
                    "display_name": "SSL truststore password",
                    "short_desc": "The password for the trust store file",
                    "type": "string",
                    "desc": "The password for the trust store file. If a password is not set, access to the "
                        "truststore is still available, but integrity checking is disabled",
                    "sensitive": True,
                },
                "ssl.protocol": <ConnectionOptionInfo>{
                    "display_name": "SSL protocol",
                    "short_desc": "The SSL protocol to use",
                    "type": "string",
                    "desc": "The SSL protocol used to generate the `SSLContext`.\n\nThe default is `TLSv1.3`. This "
                        "value should be fine for most use cases.\n\nWith the default "
                        "value for this config and `ssl.enabled.protocols`, clients will downgrade to `TLSv1.2` if "
                        "the server does not support `TLSv1.3`.\n\nIf this config is set to `TLSv1.2`, clients will "
                        "not use `TLSv1.3` even if it is one of the values in `ssl.enabled.protocols` and the server "
                        "only supports `TLSv1.3`",
                    "allowed_values": (
                        <AllowedValueInfo>{
                            "value": "TLSv1.3",
                        },
                        <AllowedValueInfo>{
                            "value": "TLSv1.2",
                        },
                    ),
                    "default_value": "TLSv1.3",
                },
                "ssl.provider": <ConnectionOptionInfo>{
                    "display_name": "SSL provider",
                    "short_desc": "The name of the security provider used for SSL connections",
                    "type": "string",
                    "desc": "The name of the security provider used for SSL connections. Default value is the "
                        "default security provider of the JVM",
                },
                "ssl.truststore.type": <ConnectionOptionInfo>{
                    "display_name": "SSL truststore type",
                    "short_desc": "The file format of the trust store file",
                    "type": "string",
                    "desc": "The file format of the trust store file",
                    "allowed_values": (
                        <AllowedValueInfo>{
                            "value": "JKS",
                        },
                        <AllowedValueInfo>{
                            "value": "PKCS12",
                        },
                        <AllowedValueInfo>{
                            "value": "PEM",
                        },
                    ),
                    "default_value": "PEM",
                },
                "ssl.enabled.protocols": <ConnectionOptionInfo>{
                    "display_name": "SSL protocols",
                    "short_desc": "A comma-separated list of protocols enabled for SSL connections",
                    "type": "string",
                    "desc": "A comma-separated list of protocols enabled for SSL connections.\n\nThe default is "
                        "`TLSv1.2,TLSv1.3`.\n\nWith the default value, clients and servers will prefer `TLSv1.3` if "
                        "both support it and fallback to `TLSv1.2` otherwise (assuming both support at least "
                        "`TLSv1.2`). This default should be fine for most cases. Also see the config documentation "
                        "for `ssl.protocol`",
                    "default_value": "TLSv1.2,TLSv1.3",
                },
                "ssl.cipher.suites": <ConnectionOptionInfo>{
                    "display_name": "SSL cipher suites",
                    "short_desc": "A comma-separated list of cipher suites",
                    "type": "string",
                    "desc": "A comma-separated list of cipher suites. This is a named combination of authentication, "
                        "encryption, MAC and key exchange algorithm used to negotiate the security settings for a "
                        "network connection using TLS or SSL network protocol.\n\nBy default all the available "
                        "cipher suites are supported",
                },
                "ssl.endpoint.identification.algorithm": <ConnectionOptionInfo>{
                    "display_name": "SSL endpoint identification algorithm",
                    "short_desc": "Algorithm for verifying the server hostname in its certificate",
                    "type": "string",
                    "desc": "The endpoint identification algorithm to validate server hostname using server "
                        "certificate",
                },
                "ssl.engine.factory.class": <ConnectionOptionInfo>{
                    "display_name": "SSL engine factory class",
                    "short_desc": "The class to provide SSLEngine objects",
                    "type": "string",
                    "desc": "The class of type `org.apache.kafka.common.security.auth.SslEngineFactory` to provide "
                        "`SSLEngine` objects",
                    "default_value": "org.apache.kafka.common.security.ssl.DefaultSslEngineFactory",
                },
                "ssl.keymanager.algorithm": <ConnectionOptionInfo>{
                    "display_name": "SSL keymanager algorithm",
                    "short_desc": "The algorithm used by key manager factory for SSL connections",
                    "type": "string",
                    "desc": "The algorithm used by key manager factory for SSL connections. The default value is the "
                        "key manager factory algorithm configured for the Java Virtual Machine",
                },
                "ssl.secure.random.implementation": <ConnectionOptionInfo>{
                    "display_name": "SSL SecureRandom implementation",
                    "short_desc": "The SecureRandom PRNG implementation to use for SSL cryptography operations",
                    "type": "string",
                    "desc": "The SecureRandom PRNG implementation to use for SSL cryptography operations",
                },
                "ssl.trustmanager.algorithm": <ConnectionOptionInfo>{
                    "display_name": "SSL trustmanager algorithm",
                    "short_desc": "The algorithm used by trust manager factory for SSL connections",
                    "type": "string",
                    "desc": "The algorithm used by trust manager factory for SSL connections. The default value is "
                        "the trust manager factory algorithm configured for the Java Virtual Machine",
                },
                "sasl.client.callback.handler.class": <ConnectionOptionInfo>{
                    "display_name": "SASL client callback handler class",
                    "short_desc": "The fully qualified name of a SASL client callback handler class",
                    "type": "string",
                    "desc": "The fully qualified name of a SASL client callback handler class that implements the "
                        "`AuthenticateCallbackHandler` interface",
                },
                "sasl.jaas.config": <ConnectionOptionInfo>{
                    "display_name": "SASL JAAS config",
                    "short_desc": "JAAS login context parameters for SASL connections",
                    "type": "string",
                    "desc": "JAAS login context parameters for SASL connections in the format used by JAAS "
                        "configuration files.\n\nJAAS configuration file format is described here. The format for "
                        "the value is: `loginModuleClass controlFlag (optionName=optionValue)*;`.\n\nFor brokers, "
                        "the config must be prefixed with listener prefix and SASL mechanism name in lower-case.\n\n"
                        "`listener.name.sasl_ssl.scram-sha-256.sasl.jaas.config=com.example.ScramLoginModule "
                        "required;`",
                    "sensitive": True,
                },
                "sasl.kerberos.service.name": <ConnectionOptionInfo>{
                    "display_name": "SASL Kerberos service name",
                    "short_desc": "The Kerberos principal name that Kafka runs as",
                    "type": "string",
                    "desc": "The Kerberos principal name that Kafka runs as. This can be defined either in Kafka's "
                        "JAAS config or in Kafka's config",
                },
                "sasl.login.callback.handler.class": <ConnectionOptionInfo>{
                    "display_name": "SASL login callback handler class",
                    "short_desc": "The fully qualified name of a SASL login callback handler class",
                    "type": "string",
                    "desc": "The fully qualified name of a SASL login callback handler class that implements the "
                        "`AuthenticateCallbackHandler` interface.\n\nFor brokers, the login callback handler config "
                        "must be prefixed with the listener prefix and the SASL mechanism name in lower-case.\n\nFor "
                        "example, `listener.name.sasl_ssl.scram-sha-256.sasl.login.callback.handler.class="
                        "com.example.CustomScramLoginCallbackHandler`",
                },
                "sasl.login.class": <ConnectionOptionInfo>{
                    "display_name": "SASL login class",
                    "short_desc": "The fully qualified name of a class that implements the Login interface",
                    "type": "string",
                    "desc": "The fully qualified name of a class that implements the Login interface. For brokers, "
                        "the login config must be prefixed with the listener prefix and the SASL mechanism name in "
                        "lower-case.\n\nFor example, "
                        "`listener.name.sasl_ssl.scram-sha-256.sasl.login.class=com.example.CustomScramLogin`",
                },
                "sasl.mechanism": <ConnectionOptionInfo>{
                    "display_name": "SASL mechanism",
                    "short_desc": "SASL mechanism used for client connections",
                    "type": "string",
                    "desc": "SASL mechanism used for client connections. This may be any mechanism for which a "
                        "security provider is available. GSSAPI is the default mechanism",
                    "default_value": "GSSAPI",
                },
                "sasl.kerberos.kinit.cmd": <ConnectionOptionInfo>{
                    "display_name": "SASL Kerberos kinit command path",
                    "short_desc": "Kerberos kinit command path",
                    "type": "string",
                    "desc": "Kerberos kinit command path",
                    "default_value": "/usr/bin/kinit",
                },
                "sasl.kerberos.min.time.before.relogin": <ConnectionOptionInfo>{
                    "display_name": "SASL Kerberos minimum relogin time",
                    "short_desc": "Login thread sleep time between refresh attempts in milliseconds",
                    "type": "int",
                    "desc": "Login thread sleep time between refresh attempts in milliseconds",
                    "default_value": 60000,
                },
                "sasl.kerberos.ticket.renew.jitter": <ConnectionOptionInfo>{
                    "display_name": "SASL Kerberos ticket renew jitter",
                    "short_desc": "Percentage of random jitter added to the renewal time",
                    "type": "float",
                    "desc": "Percentage of random jitter added to the renewal time",
                    "default_value": 0.05,
                },
                "sasl.kerberos.ticket.renew.window.factor": <ConnectionOptionInfo>{
                    "display_name": "SASL Kerberos ticket renew window factor",
                    "short_desc": "Login thread sleep window factor time from the last ticket expiry",
                    "type": "float",
                    "desc": "Login thread will sleep until the specified window factor of time from last refresh to "
                        "ticket's expiry has been reached, at which time it will try to renew the ticket",
                    "default_value": 0.8,
                },
                "sasl.login.refresh.buffer.seconds": <ConnectionOptionInfo>{
                    "display_name": "SASL login refresh buffer seconds",
                    "short_desc": "Refresh buffer before credentials expire, in seconds",
                    "type": "int",
                    "desc": "The amount of buffer time before credential expiration to maintain when refreshing a "
                        "credential, in seconds.\n\nIf a refresh would otherwise occur closer to expiration than the "
                        "number of buffer seconds then the refresh will be moved up to maintain as much of the "
                        "buffer time as possible.\n\nLegal values are between `0` and `3600` (1 hour); a default "
                        "value of `300` (5 minutes) is used if no value is specified.\n\nThis value and "
                        "`sasl.login.refresh.min.period.seconds` are both ignored if their sum exceeds the remaining "
                        "lifetime of a credential.\n\nCurrently applies only to `OAUTHBEARER`",
                    "default_value": 300,
                },
                "sasl.login.refresh.min.period.seconds": <ConnectionOptionInfo>{
                    "display_name": "SASL login refresh minimum period seconds",
                    "short_desc": "Minimum interval between credential refreshes, in seconds",
                    "type": "int",
                    "desc": "The desired minimum time for the login refresh thread to wait before refreshing a "
                        "credential, in seconds.\n\nLegal values are between `0` and `900` (15 minutes); a default "
                        "value of `60` (1 minute) is used if no value is specified.\n\nThis value and "
                        "`sasl.login.refresh.buffer.seconds` are both ignored if their sum exceeds the remaining "
                        "lifetime of a credential.\n\nCurrently applies only to `OAUTHBEARER`",
                    "default_value": 60,
                },
                "sasl.login.refresh.window.factor": <ConnectionOptionInfo>{
                    "display_name": "SASL login refresh window factor",
                    "short_desc": "Credential lifetime fraction before the next login refresh",
                    "type": "float",
                    "desc": "Login refresh thread will sleep until the specified window factor relative to the "
                        "credential's lifetime has been reached, at which time it will try to refresh the "
                        "credential.\n\nLegal values are between `0.5` (50%) and `1.0` (100%) inclusive; a default "
                        "value of `0.8` (80%) is used if no value is specified.\n\nCurrently applies only to "
                        "`OAUTHBEARER`",
                    "default_value": 0.8,
                },
                "sasl.login.refresh.window.jitter": <ConnectionOptionInfo>{
                    "display_name": "SASL login refresh window jitter",
                    "short_desc": "Maximum random refresh delay as a credential lifetime fraction",
                    "type": "float",
                    "desc": "The maximum amount of random jitter relative to the credential's lifetime added to the "
                        "login refresh thread's sleep time.\n\nLegal values are between `0` and `0.25` (25%) "
                        "inclusive; a default value of `0.05` (5%) is used if no value is specified.\n\nCurrently "
                        "applies only to `OAUTHBEARER`",
                    "default_value": 0.05,
                },
                "batch.size": <ConnectionOptionInfo>{
                    "display_name": "Batch size",
                    "short_desc": "The default batch size in bytes",
                    "type": "int",
                    "desc": "The producer will attempt to batch records together into fewer requests whenever "
                        "multiple records are being sent to the same partition. This helps performance on both the "
                        "client and the server. This configuration controls the default batch size in bytes.\n\nNo "
                        "attempt will be made to batch records larger than this size.\n\nRequests sent to brokers "
                        "will contain multiple batches, one for each partition with data available to be sent.\n\nA "
                        "small batch size will make batching less common and may reduce throughput (a batch size of "
                        "zero will disable batching entirely). A very large batch size may use memory a bit more "
                        "wastefully as we will always allocate a buffer of the specified batch size in anticipation "
                        "of additional records",
                },
            },
            "schemes": {
                "kafka": True,
            },
        });
    }

    private:internal {
        #! The connection's client options that select the code that the client loads, as its creator set them
        /** Taken when the connection is created, also when it is deserialized, by member name (\c "opts." and the
            option): the options of @ref KafkaDataProviderBase::ClassValuedOptions, also when they are not set, and
            any client option that is not one of @ref KafkaDataProviderBase::KnownClientOptions; the connection's
            options must have these values, and no other such option, when the connection is used (see
            getCheckedKafkaOptions(); qore#8326)
        */
        transient *hash<auto> creator_members;
    }

    #! Creates the object from the arguments
    /** @throw JNI-SANDBOX-ERROR an option names a class that is not one of Kafka's own, and the calling code may not
        load arbitrary classes (see KafkaDataProviderBase::checkClassOptions())
        @throw JNI-SANDBOX-ERROR, PERMISSION-DENIED \c sasl.kerberos.kinit.cmd names a command other than the
        default, and the calling code may not run one (see KafkaDataProviderBase::checkCommandOptions())
        @throw KAFKA-OPTION-ERROR an option is not supported (see KafkaDataProviderBase::checkSupportedOptions())
        @throw CONNECTION-OPTION-ERROR the \c security.protocol option is given, and the protocol does not use a login
        or TLS option that is given as well, or a server is given with another protocol
    */
    constructor(string name, string desc, string url, hash<auto> attr = {}, hash<auto> options = {},
            *LoggerInterface logger) : AbstractConnectionWithInfo(name, desc, url, attr,
                KafkaConnection::getSupportedOptions(options), logger) {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(KafkaDataProvider::AppName);
        setRealUrl(url);
        # the creator's options that name classes or a command are checked for it, and recorded (qore#8326)
        recordCreatorMembers();
        checkSecurityProtocol();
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

        @throw CONNECTION-OPTION-ERROR missing or invalid connection option or attribute, or the
        \c security.protocol option is given, and the protocol does not use a login or TLS option that is given as well,
        or a server is given with another protocol
        @throw JNI-SANDBOX-ERROR an option names a class that is not one of Kafka's own, and the calling code may not
        load arbitrary classes (see KafkaDataProviderBase::checkClassOptions())
        @throw JNI-SANDBOX-ERROR, PERMISSION-DENIED \c sasl.kerberos.kinit.cmd names a command other than the default,
        and the calling code may not run one (see KafkaDataProviderBase::checkCommandOptions())
        @throw KAFKA-OPTION-ERROR an option is not supported (see KafkaDataProviderBase::checkSupportedOptions())
    */
    constructor(hash<auto> config, *hash<auto> attr) : AbstractConnectionWithInfo(
            KafkaConnection::getSupportedConfig(config), attr) {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(KafkaDataProvider::AppName);
        # the creator's options that name classes or a command are checked for it, and recorded (qore#8326)
        recordCreatorMembers();
        checkSecurityProtocol();
    }

    #! Checks and records the options of the deserialized connection: the deserializing code creates it (qore#8326)
    /** The base class assigns its members first, so the options are those of the deserialized connection, which can
        hold any client option.  The record of the creator's members is taken for the deserializing code, never from
        the data.

        As this method is defined, %Qore does not assign the members of this class, and gives them in \a members.
        This class declares no member that is serialized, so any member data for it is forged, and is refused: it
        would be assigned with the access of this class, so it could overwrite members of the base classes after they
        were deserialized (ex: \c real_url).  A non-transient member added to this class must be assigned explicitly
        here.

        @throw DESERIALIZATION-ERROR the data has members for this class
        @throw KAFKA-OPTION-ERROR an option is not supported (see KafkaDataProviderBase::checkSupportedOptions())
    */
    private:internal deserializeMembers(*hash<auto> members) {
        if (members) {
            throw "DESERIALIZATION-ERROR", sprintf("the serialized data of a %s object has unexpected members for "
                "class KafkaConnection, which declares no serialized member: %y", self.className(), keys members);
        }
        recordCreatorMembers();
    }

    #! Returns the options of a new connection after a check that they are supported
    /** Called before the base class checks the options against the connection's scheme, so that the error says that
        the option is not supported
    */
    private static hash<auto> getSupportedOptions(hash<auto> options) {
        KafkaDataProviderBase::checkSupportedOptions(options);
        return options;
    }

    #! Returns the configuration of a new connection after a check that its options are supported
    /** The base class refuses options that are not a hash
    */
    private static hash<auto> getSupportedConfig(hash<auto> config) {
        if (config.opts.typeCode() == NT_HASH) {
            KafkaDataProviderBase::checkSupportedOptions(config.opts);
        }
        return config;
    }

    #! Refuses options and servers of a new connection that do not match its security protocol (qore#9812)
    /** Only if the \c security.protocol option is given: a stored connection without it, which can have been created
        before the option was supported, is created again in the same way as a new one, so it can still be loaded; it
        is refused when a data provider creates a client (see checkUnusedOptions())
    */
    private:internal checkSecurityProtocol() {
        if (!opts."security.protocol".val()) {
            return;
        }
        refuseUnusedOptions(name, opts);
        refuseOtherServerProtocol(name, getKafkaOptions());
    }

    #! Refuses the client options for TLS or a login if the security protocol does not use them (qore#9812)
    /** Without the option, the client would connect without TLS and without a login.  The error gives the names of the
        options, never a value.
    */
    private:internal static refuseUnusedOptions(string name, *hash<auto> opts) {
        *list<string> unused = KafkaDataProviderBase::getUnusedSecurityOptions(opts);
        if (!unused) {
            return;
        }
        string missing = KafkaDataProviderBase::getMissingSecurity(opts);
        if (opts."security.protocol".val()) {
            throw "CONNECTION-OPTION-ERROR", sprintf("connection %y uses %s with the given \"security.protocol\" "
                "option, so the options %y have no effect; remove these options, or use another one of the possible "
                "values: %s", name, missing, unused, KafkaDataProviderBase::SecurityProtocolDesc);
        }
        throw "CONNECTION-OPTION-ERROR", sprintf("connection %y has the options %y, but no \"security.protocol\" "
            "option, without which it uses %s; give this option with one of the possible values, or remove the other "
            "options: %s", name, unused, missing, KafkaDataProviderBase::SecurityProtocolDesc);
    }

    #! Refuses a server that is given with another protocol than the one that the client uses (qore#9812)
    /** The client would ignore the protocol of the server, so it would connect without TLS to a server that is given as
        <tt>SSL://host:9093</tt>.  The error does not give the server, as it can have a login.
    */
    private:internal static refuseOtherServerProtocol(string name, *hash<auto> opts) {
        if (!KafkaDataProviderBase::hasOtherServerProtocol(opts)) {
            return;
        }
        if (opts."security.protocol".val()) {
            throw "CONNECTION-OPTION-ERROR", sprintf("connection %y has a server that is given with another protocol "
                "than the given \"security.protocol\" option, which is %y and is used for all servers; give each "
                "server as host:port, or use another one of the possible values: %s", name,
                KafkaDataProviderBase::getSecurityProtocol(opts), KafkaDataProviderBase::SecurityProtocolDesc);
        }
        throw "CONNECTION-OPTION-ERROR", sprintf("connection %y has a server that is given with a protocol, but no "
            "\"security.protocol\" option, without which it uses %s; give this option with one of the possible values, "
            "and each server as host:port: %s", name, KafkaDataProviderBase::getMissingSecurity(opts),
            KafkaDataProviderBase::SecurityProtocolDesc);
    }

    #! Checks the client options against the security protocol of a connection (qore#9812)
    /** The data providers call it before they create a client.

        @param conn the connection
        @param opts the options that the client is created from

        @throw CONNECTION-OPTION-ERROR there are \c ssl.* or \c sasl.* options that the security protocol does not use,
        or a server is given with another protocol

        @since KafkaDataProvider 2.2
    */
    static checkUnusedOptions(KafkaConnection conn, hash<auto> opts) {
        refuseUnusedOptions(conn.name, opts);
        refuseOtherServerProtocol(conn.name, opts);
    }

    #! Checks the creator's options that name classes or a command, and records the ones that select code (qore#8326)
    /** The options are read once for the check and the record
    */
    private:internal recordCreatorMembers() {
        hash<auto> kopts = getKafkaOptions();
        # the options that name classes, any client option outside of the connection's, data providers' and plain
        # client options, and the options that name a command (qore#5742, qore#5743, qore#8326)
        KafkaDataProviderBase::checkClassOptions(kopts, True);
        KafkaDataProviderBase::checkCommandOptions(kopts);
        creator_members = KafkaConnection::getCodeMembers(kopts);
    }

    #! returns the string type name for the connection object
    string getType() {
        return "kafka";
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
        return "Kafka";
    }

    #! Returns a @ref KafkaDataProvider object for this connection
    /** @param constructor_options any additional constructor options for the data provider

        @return a data provider object for this connection, if supported
    */
    AbstractDataProvider getDataProvider(*hash<auto> constructor_options) {
        # the data provider takes its options from getDataProviderSource() (qore#7811)
        return new KafkaDataProvider(self, constructor_options);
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
    final KafkaConnection getDataProviderSource(*hash<auto> constructor_options) {
        return cast<KafkaConnection>(getLentDataProviderSource(constructor_options));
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

        @since KafkaDataProvider 2.1
    */
    static bool isCreatorClassValue(*KafkaConnection conn, string opt, auto value) {
        if (!Priv::HaveCreatorClassApi || !(conn instanceof AbstractConnection)) {
            return False;
        }
        # resolved at run time, so that the module also loads with an older ConnectionProvider; the method is final
        # in the base class, so no subclass can declare a method that this call selects
        auto c = conn;
        return c.isCreatorClassOption(opt, value);
    }

    #! Returns the confined source connection for a data provider, and proves the connection is genuine (qore#7944)
    /** The data providers call this static method instead of getDataProviderSource() on a connection object given to
        them: that method is public and overridable, so an object of a class that other code declares with the name
        and signature of this class (which the type check of the parameter accepts) would run its own.
        getLentDataProviderSource() is a \c final \c private method of the base connection class, which cannot be
        called on such a look-alike object from this class, so this method is refused for one; for a genuine
        connection it confines the members and options for a restricted borrower exactly as getDataProviderSource()
        does.
    */
    static KafkaConnection getConfiguredSource(KafkaConnection conn, *hash<auto> constructor_options) {
        return cast<KafkaConnection>(conn.getLentDataProviderSource(constructor_options));
    }

    #! Returns the connection's client options, read once, if its members that select code are its creator's
    /** The data providers of the module create their Kafka clients with the options returned, which are read once for
        this check and for their use: the options of @ref KafkaDataProviderBase::ClassValuedOptions and any client
        option that is neither in @ref KafkaDataProviderBase::KnownClientOptions nor in
        @ref KafkaDataProviderBase::PlainClientOptions must be the ones that the connection's creator set (they are
        fixed when the connection is created; qore#8326).  The data providers then pass the combined options through
        @ref KafkaDataProviderBase::checkClientOptions(), which judges the connection's creator-set values via
        @ref isCreatorClassValue() (failing closed on an older \c ConnectionProvider), enforces the administrator class
        allowlist for every caller, and checks any command options for the caller.  A static method, as
        getConfiguredSource(), so that no method of an object of a look-alike class that other code declares is
        called; the data providers call it only for a connection that getConfiguredSource() has proven genuine

        @param conn the connection (the connection itself, or the private copy of it that ConnectionProvider makes for
        a restricted borrower)

        @return the client options of the connection, as getKafkaOptions() returns them

        @throw KAFKA-OPTION-ERROR an option is not supported (see KafkaDataProviderBase::checkSupportedOptions())
        @throw CONNECTION-OPTION-ERROR a member that selects code differs from the one recorded when the connection
        was created, or an option that selects code was added

        @since KafkaDataProvider 2.1
    */
    static hash<auto> getCheckedKafkaOptions(KafkaConnection conn) {
        hash<auto> kopts = conn.getKafkaOptions();
        KafkaDataProviderBase::checkSupportedOptions(kopts);
        Priv::check_creator_members(conn.name, conn.creator_members, KafkaConnection::getCodeMembers(kopts));
        return kopts;
    }

    #! Returns the client options that select the code that the client loads, by member name (qore#8326)
    /** @param kopts the options as getKafkaOptions() returns them

        @return the options of @ref KafkaDataProviderBase::ClassValuedOptions, also when they are not set, and any
        client option that is not one of @ref KafkaDataProviderBase::KnownClientOptions, with \c "opts." before the
        name of each option
    */
    private:internal static hash<auto> getCodeMembers(hash<auto> kopts) {
        hash<auto> rv = {};
        foreach string opt in (KafkaDataProviderBase::ClassValuedOptions) {
            rv{"opts." + opt} = kopts{opt};
        }
        foreach string opt in (keys kopts) {
            if (!KafkaDataProviderBase::KnownClientOptions{opt} && !KafkaDataProviderBase::PlainClientOptions{opt}) {
                rv{"opts." + opt} = kopts{opt};
            }
        }
        return rv;
    }

    #! Returns Kafka servers for display with their credentials masked
    /** @param servers a comma-separated list of servers (\c host:port), as in the \c bootstrap.servers option

        @return \a servers with the credentials of each server masked (qore#9331); a server without a scheme is
        masked as the user information and host of a URL; the white space around each server is kept, and the values of
        URL parameters with a sensitive name are masked.  A server that Kafka accepts has no \c "@", so if there is a
        \c "," before the last \c "@", all of the text before that \c "@" is masked as one value, with any valid
        servers in it; the servers after it are shown, unless a part of them is masked as well.  The same is done if the
        last \c "@" is percent-encoded, or a \c ":" before it is encoded more than once.  An entry that is not a server
        that Kafka accepts (see KafkaDataProviderBase::isValidServer()) is masked whole.  Servers in an encoding such as
        UTF-16 are given in UTF-8
    */
    static string maskServers(string servers) {
        servers = getServerText(servers);
        # masked as bytes, as the masker does, as the encoding can be invalid
        string b = getServerBytes(servers);
        # a server can have a security protocol as its scheme (as "SASL_SSL://"); a server without one can have
        # "://" in its password, or a password that starts with "//", which makes its user look like a scheme (as
        # u://pw\@host:9092) (qore#9331)
        string masked = Priv::ConnectionUrlMasker::maskServerUri(b, KafkaServerSchemes);
        int at = findLastAt(b);
        if (at >= 0 && (b[at] != "@" || b.substr(0, at) =~ /,|%(?:25)+3a/i)) {
            # the rest is given only if nothing in it is masked, as in the value of a URL parameter
            string rest = b.substr(at);
            # both parts have one character for each byte, so that nothing is converted when they are joined
            masked = getServerBytes(Priv::ConnectionUrlMasker::Mask) + (masked.length() >= rest.length()
                && masked.substr(masked.length() - rest.length()) == rest ? rest : "");
        }
        # joined as bytes as well; split() does not give an empty string after the last ","
        masked = foldl $1 + "," + $2, (map maskInvalidServer($1), (masked + ",").split(","));
        return force_encoding(masked, servers.encoding());
    }

    #! Returns an entry of masked Kafka servers, or the mask if it is not a server; both are as getServerBytes() gives them
    private static string maskInvalidServer(string server) {
        string entry = trim(server);
        if (entry == "" || KafkaDataProviderBase::isValidServer(entry)) {
            return server;
        }
        if (entry.find(Priv::ConnectionUrlMasker::Mask) >= 0) {
            # the user information and the values of URL parameters are masked: the server is the text between them;
            # user information without a mask is not a part of a server
            *string rest = (entry =~ x/^(?:.*<masked>@)?(.*?)(?:\/?[?&;][^=?&;]*=<masked>)*\z/s)[0];
            if (exists rest && KafkaDataProviderBase::isValidServer(rest)) {
                return server;
            }
        }
        return getServerBytes(Priv::ConnectionUrlMasker::Mask);
    }

    #! Returns the URL of a connection, which is a list of servers after \c "kafka://", with its credentials masked
    private static string maskServerUrl(string url) {
        string scheme = (url =~ x/^(kafka:\/\/)/i)[0] ?? "";
        return scheme + KafkaConnection::maskServers(url.substr(scheme.length()));
    }

    #! Returns the position of the last \c "@" in Kafka servers, also a percent-encoded one, or -1
    private static int findLastAt(string b) {
        *list<*string> m = (b =~ x/^(.*)(?:@|%(?:25)*40)/is);
        return m ? m[0].length() : -1;
    }

    #! Returns Kafka servers in an encoding that has the ASCII characters as single bytes, which the masker needs
    /** @param servers the servers

        @return \a servers as they are, also with an invalid encoding, or converted to UTF-8 from an encoding such as
        UTF-16; the mask with an \c "@" if they cannot be converted, so that they are masked as servers with a login
    */
    private static string getServerText(string servers) {
        string enc = servers.encoding();
        if (enc == "UTF-8") {
            return servers;
        }
        try {
            return getServerBytes(convert_encoding("@", enc)) == "@" ? servers : convert_encoding(servers, "UTF-8");
        } catch (hash<ExceptionInfo> ex) {
            return Priv::ConnectionUrlMasker::Mask + "@";
        }
    }

    #! Returns Kafka servers as text with one character for each byte, as they can have an invalid encoding
    private static string getServerBytes(string servers) {
        return force_encoding(servers, "ISO-8859-1");
    }

    #! Returns a list of Kafka servers with the credentials of the servers masked
    /** @param servers the original values

        @return a list with the same number of elements, masked as maskServers() masks the servers in one string: if
        an element after the first one has an \c "@", the elements before the last one with an \c "@" are masked
        whole, also if they are valid servers; an element that is not a string, which Kafka refuses, is masked whole,
        as are the elements before it
    */
    private static list<auto> maskServerList(list<auto> servers) {
        # the last element with an "@", or of another type
        int last = -1;
        for (int i = 0; i < servers.size(); ++i) {
            if (servers[i].typeCode() == NT_STRING) {
                servers[i] = getServerText(servers[i]);
            }
            if (exists servers[i] && (servers[i].typeCode() != NT_STRING
                    || findLastAt(getServerBytes(servers[i])) >= 0)) {
                last = i;
            }
        }
        list<auto> rv = ();
        for (int i = 0; i < servers.size(); ++i) {
            if (!exists servers[i]) {
                push rv, NOTHING;
            } else if (i < last || servers[i].typeCode() != NT_STRING) {
                rv += Priv::ConnectionUrlMasker::Mask;
            } else if (i && i == last) {
                # the text can be the end of a password with a comma, which starts in the elements before
                rv += KafkaConnection::maskServers("," + servers[i]);
            } else {
                rv += KafkaConnection::maskServers(servers[i]);
            }
        }
        return rv;
    }

    #! Returns options for a debug message with the values of sensitive options and the credentials of URLs and servers
    #! masked
    /** @param opts the options
        @param option_info the option descriptions, which give the options marked sensitive

        @return \a opts as Priv::ConnectionUrlMasker::maskOptions() gives them, with the credentials of the servers of
        the \c bootstrap.servers, \c bootstrap_servers and \c bootstrap.controllers options masked as well (qore#9331)
    */
    static *hash<auto> maskDebugOptions(*hash<auto> opts, *hash<auto> option_info) {
        *hash<auto> rv = Priv::ConnectionUrlMasker::maskOptions(opts, option_info);
        foreach string key in ("bootstrap.servers", "bootstrap_servers", "bootstrap.controllers") {
            auto v = opts{key};
            if (v.typeCode() == NT_STRING) {
                rv{key} = KafkaConnection::maskServers(v);
            } else if (v.typeCode() == NT_LIST && rv{key}.typeCode() == NT_LIST) {
                # a list that maskOptions() masked whole is kept
                rv{key} = KafkaConnection::maskServerList(v);
            } else if (exists v) {
                # the text of a value of another type can hold credentials in any form
                rv{key} = Priv::ConnectionUrlMasker::Mask;
            }
        }
        return rv;
    }

    #! Returns the options of the connection without the values of its sensitive options, and with the credentials of
    #! its servers masked
    /** Used for the information (getInfo() without the \c with_passwords option), the extended information and the
        ping results of the connection: the base implementation removes the options that are declared sensitive and
        gives the other options as its version of ConnectionProvider does; the servers of the \c bootstrap.servers,
        \c bootstrap_servers and \c bootstrap.controllers options are masked from their original values as in debug
        messages (see maskDebugOptions()), also when they have no scheme, so that they are given in the same form with
        every version of ConnectionProvider (qore#9331)

        @param opts the options of the connection

        @return the options to show
    */
    private *hash<auto> getSafeOptions(*hash<auto> opts) {
        *hash<auto> rv = AbstractConnectionWithInfo::getSafeOptions(opts);
        # the servers are masked from the original values, as the base implementation can give them masked in a form
        # of its own; only those that the base kept, so an option declared sensitive stays removed
        *hash<auto> servers = opts{(map $1, ("bootstrap.servers", "bootstrap_servers", "bootstrap.controllers"),
            rv.hasKey($1))};
        return servers ? rv + KafkaConnection::maskDebugOptions(servers) : rv;
    }

    #! Returns options that can be used to create Kafka data providers
    /** The \c bootstrap.servers option returned is a comma-separated string with the server of the URL and the servers
        of the connection's \c bootstrap.servers option (qore#9813), and those of a \c bootstrap_servers option, which
        only code that changes the options of a connection can set; no client can be created with that option

        @note since qore#7944 this method is \c final, so that the data providers can call it on a genuine source
        connection without a subclass overriding it
    */
    final hash<auto> getKafkaOptions() {
        list<string> servers = (real_url,);
        bool valid_types = True;
        foreach string opt in ("bootstrap.servers", "bootstrap_servers") {
            softlist<auto> additional = self.opts{opt};
            # the client refuses a value of another type, which is not given in its error
            foreach auto server in (additional) {
                if (!server.val()) {
                    continue;
                }
                bool valid = server.typeCode() == NT_STRING;
                servers += valid ? server : "<" + server.type() + ">";
                valid_types = valid_types && valid;
            }
        }
        hash<auto> opts = self.opts + {
            "bootstrap.servers": servers.join(","),
        };
        @debug {
            # the credentials of the URLs are masked (qore#9331), or all servers if there is a value of another type, as
            # a password with a comma can end in it
            LoggerWrapper::debug("KafkaConnection::getKafkaOptions() bootstrap.servers: %y",
                valid_types ? KafkaConnection::maskServers(opts."bootstrap.servers") : Priv::ConnectionUrlMasker::Mask);
        }
        return opts;
    }

    #! Returns the hash of the connection's URL, made from the URL with its credentials masked (qore#9331)
    /** The URL is checked as by the base class; the hash, which is given as the \c url_hash of the connection's
        information, has no credential, also in a path parameter or a query parameter of the URL (see
        \c Priv::ConnectionUrlMasker::parseUrl())
    */
    private hash<auto> parseUrl(string url) {
        AbstractConnectionWithInfo::parseUrl(url);
        return Priv::ConnectionUrlMasker::parseUrl(KafkaConnection::maskServerUrl(url));
    }

    #! Returns the URL of the connection with its credentials masked (qore#9331)
    /** The safe URL, which the connection gives in its information, its ping results and getSafeUrl(), has the
        password of any user information and the values of the URL parameters with a sensitive name masked, also
        without a scheme and in a list of servers (see maskServers())
    */
    private string getSafeUrl(hash<auto> urlh) {
        return KafkaConnection::maskServerUrl(url);
    }

    #! Returns the ConnectionSchemeInfo hash for this object
    private hash<ConnectionSchemeInfo> getConnectionSchemeInfoImpl() {
        return ConnectionScheme;
    }

    #! Returns a hash of data provider constructor option info, if applicable
    /** @return a hash of data provider constructor option info for the primary data provider, if applicable
    */
    /*
    private *hash<string, hash<DataProviderOptionInfo>> getDataProviderConstructorOptionsImpl() {
        return KafkaDataProvider::ConstructorOptions;
    }
    */

    #! Override to set child data provider capabilities once per child class
    private setChildCapabilities() {
        children_can_support_observers = True;
        children_can_support_messages = True;
    }

    #! this method must return the connection object corresponding to the object's configuration
    /** @param connect if @ref True "True" then the connection should be returned connected (and if possible a
        round-trip "ping" of the server should be made)
        @param rtopts options to override connection options

        @return the connection object
    */
    private KafkaConnectionWrapper getImpl(bool connect = True, *hash<auto> rtopts) {
        # ConnectionProvider confines the members and runtime options for code that the host lent the connection to,
        # also when a subclass calls this method directly, as in MqttConnection
        KafkaConnection src = cast<KafkaConnection>(getLentTargetSource(rtopts));
        # the options are read once, and the members that select code must be the creator's (qore#8326)
        return new KafkaConnectionWrapper(KafkaConnection::getCheckedKafkaOptions(src));
    }

    #! Called by the constructor to set the real URL
    /** @param url the new URL

        Sets the real Kafka URL in host:port format
    */
    private setRealUrl(*string url) {
        if (exists url) {
            real_url = url;
            if (url =~ /^kafka:\/\//) {
                real_url =~ s/^kafka:\/\///;
            }
        }
    }
}
}

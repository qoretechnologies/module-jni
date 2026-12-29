# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore KafkaDataProvider module definition

/** KafkaDataProviderBase.qc Copyright 2022 - 2026 Qore Technologies, s.r.o.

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
#! Event- and message-based data provider for Kafka client-side events
/** The Kafka connection, with the credentials and key store settings of the provider's creator, is a
    \c private:internal member; code that needs it uses KafkaDataProvider::getClientConfig(), which refuses it to
    restricted code.

    Objects of this class cannot be serialized (\c SERIALIZATION-ERROR), as they hold the connection with the
    credentials of their creator; the members that hold them are \c transient (qore#7944).

    @note The credentials are protected from code that a restricting sandbox governs.  The reflection module lets
    code that is restricted only by parse options (such as \c PO_NO_FILESYSTEM) read the internals of objects, and a
    sandbox that trusts the code with uncontrolled APIs (\c SandboxManager::setUncontrolledApiPolicy()) does so,
    too, so neither of them is a credential boundary
*/
public class KafkaDataProviderBase inherits AbstractDataProvider {
    #! Refuses the serialization of the object (qore#7944)
    /** The object holds a connection or client authenticated with the credentials of its creator, or the options
        with them; the members that hold them are \c transient, so they are never serialized, and an object restored
        without them could not work, so serialization is refused; a data provider is created again instead

        @throw SERIALIZATION-ERROR always
    */
    private:internal *hash<auto> serializeMembers(*hash<auto> members) {
        throw "SERIALIZATION-ERROR", sprintf("a data provider of the %s module (class %y) cannot be serialized, as it "
            "holds a connection or client authenticated with the credentials of its creator; create a new data "
            "provider instead", "kafka", self.className());
    }

    public {
        #! The client options that name a class for the Kafka client to instantiate, with Kafka's own classes, which
        #! every caller may use (the connection sets them as defaults); see checkClassOptions()
        const ClassOptions = {
            "ssl.engine.factory.class": {
                "org.apache.kafka.common.security.ssl.DefaultSslEngineFactory": True,
            },
            "sasl.client.callback.handler.class": {},
            "sasl.login.callback.handler.class": {},
            "sasl.login.class": {},
        };

        #! The client options that name a command for the Kafka client to run, with the values that every caller may
        #! use (the connection sets its default); see checkClassOptions()
        const CommandOptions = {
            "sasl.kerberos.kinit.cmd": {
                "/usr/bin/kinit": True,
            },
        };

        #! The environment variable for each option of @ref CommandOptions that lists the other commands that an
        #! administrator allows; see checkCommandOptions()
        /** The value is a colon-separated list of absolute paths; it is read from the environment that the process
            started with when the module is loaded (see allowCommand()).  A library module loaded from the
            process-wide module path keeps the process's \c ENV even when loaded first by restricted code (so
            restricted code cannot disable an administrator's allowlist for trusted callers, while sandboxed callers
            and callers restricted from \c EXTERNAL_PROCESS are still refused non-default commands); a non-library
            module loaded first by code restricted from external information, or a module loaded in a process started
            with an empty environment, sees an empty \c ENV and fails closed

            @since KafkaDataProvider 2.1
        */
        const CommandOptionEnvVars = {
            "sasl.kerberos.kinit.cmd": "QORE_KAFKA_KINIT_COMMANDS",
        };

        #! The environment variable that lists the classes that an administrator allows for the options that name
        #! classes; see checkAllowedClasses()
        /** The value is a colon-separated list of \c "<option>=<class>" entries (ex:
            \c "sasl.login.class=com.example.Login:interceptor.classes=com.example.Interceptor"); it is read from the
            environment that the process started with when the module is loaded (see allowClass() and
            @ref CommandOptionEnvVars for library vs. non-library \c ENV handling)

            @since KafkaDataProvider 2.1
        */
        const AllowedClassesEnvVar = "QORE_KAFKA_ALLOWED_CLASSES";

        #! A Java binary class name: ASCII identifiers separated by \c "."
        const ClassNameRegex = "^[A-Za-z_$][A-Za-z0-9_$]*(\\.[A-Za-z_$][A-Za-z0-9_$]*)*$";

        #! A Kafka client option name
        const OptionNameRegex = "^[A-Za-z0-9_-]+(\\.[A-Za-z0-9_-]+)*$";

        #! The serializer and deserializer options; see checkClassOptions()
        const SerdeOptions = (
            "key.serializer",
            "value.serializer",
            "key.deserializer",
            "value.deserializer",
        );

        #! The serializer and deserializer options as a set; see checkClientOptions()
        /** @since KafkaDataProvider 2.1
        */
        const SerdeOptionSet = map {$1: True}, SerdeOptions;

        #! The client options that name a class for the Kafka client to load: @ref ClassOptions, @ref SerdeOptions and
        #! \c sasl.jaas.config, which names a login module class
        /** With any client option that is not one of @ref KnownClientOptions or @ref PlainClientOptions, they are the
            members of a connection that are fixed when it is created (see KafkaConnection; qore#8326)

            @since KafkaDataProvider 2.1
        */
        const ClassValuedOptions = keys ClassOptions + SerdeOptions + ("sasl.jaas.config",);

        #! The options of the connection and of the data providers, and the bootstrap servers that the connection
        #! sets; any other client option that is not in @ref PlainClientOptions is checked as an option that names
        #! classes (see checkClientOptions())
        /** @since KafkaDataProvider 2.1
        */
        const KnownClientOptions = map {$1: True}, (keys KafkaConnection::ConnectionScheme.options)
            + (keys KafkaDataProvider::ConstructorOptions) + (keys KafkaConsumerDataProvider::ConstructorOptions)
            + (keys KafkaProducerDataProvider::ConstructorOptions) + ("bootstrap.servers",);

        #! The Kafka client options that take only plain values and never name a class, as a set; see namesClass()
        /** The producer, consumer and admin client options of the Kafka client (4.3) whose values are strings,
            numbers, booleans or lists of plain values that the client never loads as classes, so every caller may
            give them in addition to the options of the connection and of the data providers (ex:
            \c "client.id"); a client option that is in neither set is checked as an option that names classes.
            Options whose values name classes (ex: \c "interceptor.classes", \c "metric.reporters",
            \c "partition.assignment.strategy", \c "partitioner.class", \c "security.providers",
            \c "config.providers") and the options that are not supported (@ref UnsupportedClientOptions) are not
            included.

            @since KafkaDataProvider 2.1
        */
        const PlainClientOptions = map {$1: True}, (
            "acks", "allow.auto.create.topics", "auto.commit.interval.ms", "auto.offset.reset", "batch.size",
            "bootstrap.controllers", "bootstrap.servers", "buffer.memory", "check.crcs", "client.dns.lookup",
            "client.id", "client.rack", "compression.gzip.level",
            "compression.lz4.level", "compression.type", "compression.zstd.level", "connections.max.idle.ms",
            "default.api.timeout.ms", "delivery.timeout.ms", "enable.auto.commit", "enable.idempotence",
            "enable.metrics.push", "exclude.internal.topics", "fetch.max.bytes", "fetch.max.wait.ms",
            "fetch.min.bytes", "group.id", "group.instance.id", "group.protocol", "group.remote.assignor",
            "heartbeat.interval.ms", "isolation.level", "linger.ms", "max.block.ms",
            "max.in.flight.requests.per.connection", "max.partition.fetch.bytes", "max.poll.interval.ms",
            "max.poll.records", "max.request.size", "metadata.max.age.ms", "metadata.max.idle.ms",
            "metadata.recovery.rebootstrap.trigger.ms", "metadata.recovery.strategy", "metrics.num.samples",
            "metrics.recording.level",
            "metrics.sample.window.ms", "partitioner.adaptive.partitioning.enable",
            "partitioner.availability.timeout.ms", "partitioner.ignore.keys", "receive.buffer.bytes",
            "reconnect.backoff.max.ms", "reconnect.backoff.ms", "request.timeout.ms", "retries",
            "retry.backoff.max.ms", "retry.backoff.ms", "sasl.kerberos.min.time.before.relogin",
            "sasl.kerberos.service.name", "sasl.kerberos.ticket.renew.jitter",
            "sasl.kerberos.ticket.renew.window.factor", "sasl.login.connect.timeout.ms", "sasl.login.read.timeout.ms",
            "sasl.login.refresh.buffer.seconds", "sasl.login.refresh.min.period.seconds",
            "sasl.login.refresh.window.factor", "sasl.login.refresh.window.jitter", "sasl.login.retry.backoff.max.ms",
            "sasl.login.retry.backoff.ms", "sasl.mechanism", "sasl.oauthbearer.clock.skew.seconds",
            "sasl.oauthbearer.expected.audience", "sasl.oauthbearer.expected.issuer",
            "sasl.oauthbearer.header.urlencode", "sasl.oauthbearer.jwks.endpoint.refresh.ms",
            "sasl.oauthbearer.jwks.endpoint.retry.backoff.max.ms", "sasl.oauthbearer.jwks.endpoint.retry.backoff.ms",
            "sasl.oauthbearer.scope.claim.name", "sasl.oauthbearer.sub.claim.name", "security.protocol",
            "send.buffer.bytes", "session.timeout.ms", "share.acknowledgement.mode", "share.acquire.mode",
            "socket.connection.setup.timeout.max.ms",
            "socket.connection.setup.timeout.ms", "ssl.cipher.suites", "ssl.enabled.protocols",
            "ssl.endpoint.identification.algorithm", "ssl.key.password", "ssl.keymanager.algorithm",
            "ssl.keystore.certificate.chain", "ssl.keystore.key", "ssl.keystore.location", "ssl.keystore.password",
            "ssl.keystore.type", "ssl.protocol", "ssl.provider", "ssl.secure.random.implementation",
            "ssl.trustmanager.algorithm", "ssl.truststore.certificates", "ssl.truststore.location",
            "ssl.truststore.password", "ssl.truststore.type", "transaction.timeout.ms",
            "transaction.two.phase.commit.enable", "transactional.id"
        );

        #! What to use instead of the options for a login through an OAuth token service; see
        #! @ref UnsupportedClientOptions
        /** @since KafkaDataProvider 2.5
        */
        const LoginAlternatives = "use another login method (the SASL mechanism \"PLAIN\", \"SCRAM-SHA-256\" or "
            "\"SCRAM-SHA-512\", or a client certificate) or a login callback handler of your own that an administrator "
            "allows";

        #! The Kafka client options that this module does not support, with what to use instead; see
        #! checkSupportedOptions()
        /** Login through an OAuth token service is not supported; \c auto.include.jmx.reporter is not an option of the
            Kafka client any more since version 4.0

            @since KafkaDataProvider 2.2
            @since KafkaDataProvider 2.5 the values are the texts for the error; added the options of the Kafka client
            4.3 for a login through an OAuth token service, and \c auto.include.jmx.reporter
        */
        const UnsupportedClientOptions = {
            "auto.include.jmx.reporter": "the Kafka client has a JMX reporter unless the option "
                "\"metric.reporters\" is set to an empty string",
            "sasl.oauthbearer.assertion.algorithm": LoginAlternatives,
            "sasl.oauthbearer.assertion.claim.aud": LoginAlternatives,
            "sasl.oauthbearer.assertion.claim.exp.seconds": LoginAlternatives,
            "sasl.oauthbearer.assertion.claim.iss": LoginAlternatives,
            "sasl.oauthbearer.assertion.claim.jti.include": LoginAlternatives,
            "sasl.oauthbearer.assertion.claim.nbf.seconds": LoginAlternatives,
            "sasl.oauthbearer.assertion.claim.sub": LoginAlternatives,
            "sasl.oauthbearer.assertion.file": LoginAlternatives,
            "sasl.oauthbearer.assertion.private.key.file": LoginAlternatives,
            "sasl.oauthbearer.assertion.private.key.passphrase": LoginAlternatives,
            "sasl.oauthbearer.assertion.template.file": LoginAlternatives,
            "sasl.oauthbearer.client.credentials.client.id": LoginAlternatives,
            "sasl.oauthbearer.client.credentials.client.secret": LoginAlternatives,
            "sasl.oauthbearer.jwks.endpoint.url": LoginAlternatives,
            "sasl.oauthbearer.scope": LoginAlternatives,
            "sasl.oauthbearer.token.endpoint.url": LoginAlternatives,
        };

        #! The values of the \c security.protocol option with TLS
        const TlsProtocols = ("SSL", "SASL_SSL");

        #! The values of the \c security.protocol option with a login
        const LoginProtocols = ("SASL_PLAINTEXT", "SASL_SSL");

        #! The possible values of the \c security.protocol option for messages
        const SecurityProtocolDesc = "\"PLAINTEXT\" (no TLS and no login), \"SSL\" (TLS), \"SASL_PLAINTEXT\" (login) "
            "and \"SASL_SSL\" (TLS and login)";

        #! Kafka's own serializers and deserializers, which every caller may use
        const BuiltinSerdeClasses = map {"org.apache.kafka.common.serialization." + $1: True}, (
            "StringSerializer", "StringDeserializer", "ByteArraySerializer", "ByteArrayDeserializer",
            "ByteBufferSerializer", "ByteBufferDeserializer", "BytesSerializer", "BytesDeserializer",
            "IntegerSerializer", "IntegerDeserializer", "LongSerializer", "LongDeserializer",
            "ShortSerializer", "ShortDeserializer", "FloatSerializer", "FloatDeserializer",
            "DoubleSerializer", "DoubleDeserializer", "UUIDSerializer", "UUIDDeserializer",
            "VoidSerializer", "VoidDeserializer", "BooleanSerializer", "BooleanDeserializer",
        );

        #! Kafka's own login modules, which every caller may name in \c sasl.jaas.config
        const BuiltinLoginModules = {
            "org.apache.kafka.common.security.plain.PlainLoginModule": True,
            "org.apache.kafka.common.security.scram.ScramLoginModule": True,
            "org.apache.kafka.common.security.oauthbearer.OAuthBearerLoginModule": True,
        };

        #! One JAAS entry and nothing else: LoginModuleClass Flag (Name=Value)* ; with optionally quoted values
        const JaasEntryRegex = "^\\s*([A-Za-z_$][A-Za-z0-9_$.]*)\\s+(?:required|requisite|sufficient|optional)"
            "(?:\\s+[A-Za-z_][A-Za-z0-9_.]*\\s*=\\s*(?:\"(?:[^\"\\\\]|\\\\.)*\"|[^\\s;\"=]+))*\\s*;\\s*$";
    }

    private:internal {
        #! The commands that an administrator allows for each option of @ref CommandOptions besides its defaults
        /** Set from the environment that the process started with when the module is initialized, and extended by
            allowCommand(); never set from connection or data provider options (qore#5743)
        */
        static hash<string, hash<string, bool>> allowed_commands = KafkaDataProviderBase::getEnvAllowedCommands();

        #! Why the environment allowed less than an administrator may expect, for each option, for its refusal
        static hash<string, string> env_notes = KafkaDataProviderBase::getEnvNotes();

        #! The classes that an administrator allows for each option that names classes besides Kafka's own defaults
        /** Set from the environment that the process started with when the module is initialized, and extended by
            allowClass(); never set from connection or data provider options (qore#5742)
        */
        static hash<string, hash<string, bool>> allowed_classes = KafkaDataProviderBase::getEnvAllowedClasses();

        #! Why the environment allowed fewer classes than an administrator may expect, for the refusal
        static *string class_env_note = KafkaDataProviderBase::getClassEnvNote();
    }

    private:internal {
        #! The connection: it can hold the host's credentials and key store and trust store settings, so subclasses,
        #! which code restricted from them can declare, read it only with getConnectionIntern() (qore#7866)
        transient KafkaConnection conn;
    }

    private {
        #! Optional AsyncAPI validator
        *AsyncApi::AsyncApi3Schema asyncapi_validator;

        #! AsyncAPI channel name for validation
        *string asyncapi_channel;
    }

    #! Creates the object from a connection object
    constructor(KafkaConnection conn) {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(KafkaDataProvider::AppName);
        self.conn = conn;
    }

    #! Returns the connection for the classes of this module
    /** The token is a class of the module that code outside it cannot name or create, so only the module's own
        classes can read the connection; a subclass that other code declares cannot (qore#7866)
    */
    final private KafkaConnection getConnectionIntern(Priv::CreatorOptions token) {
        # the token is checked by identity: other code can declare a class that the type check accepts (qore#7944)
        Priv::check_token(token);
        return conn;
    }

    #! Sets an AsyncAPI validator for Kafka value validation
    /** @param validator the AsyncAPI schema validator
        @param channel the channel name to use for validation
    */
    setAsyncApiValidator(AsyncApi::AsyncApi3Schema validator, string channel) {
        asyncapi_validator = validator;
        asyncapi_channel = channel;
    }

    #! Returns the current AsyncAPI validator, if any
    /** @return the configured AsyncAPI schema validator or NOTHING
    */
    *AsyncApi::AsyncApi3Schema getAsyncApiValidator() {
        return asyncapi_validator;
    }

    #! Returns the current AsyncAPI channel name, if any
    /** @return the configured AsyncAPI channel name or NOTHING
    */
    *string getAsyncApiChannel() {
        return asyncapi_channel;
    }

    #! Clears the AsyncAPI validator
    clearAsyncApiValidator() {
        delete asyncapi_validator;
        delete asyncapi_channel;
    }

    #! Configures AsyncAPI validation from provider options
    /** @param opts provider options that may contain \c asyncapi, \c validator, and \c asyncapi_channel

        @throw CONSTRUCTOR-ERROR invalid or conflicting AsyncAPI options
        @throw an exception from @ref AsyncApi::AsyncApi3Loader::fromUrl() if loading \c asyncapi fails
        @throw an exception from @ref FileLocationHandler::FileLocationHandler::getTextFileFromLocation() if loading
            a \c validator location fails
    */
    configureAsyncApiOptions(hash<auto> opts) {
        # the locations of a caller that the provider may have been lent to (qore#7811)
        KafkaDataProviderBase::checkAsyncApiLocations(opts);
        KafkaDataProviderBase::configureAsyncApiOptionsIntern(opts, Priv::Token);
    }

    #! Refuses AsyncAPI locations of the file system to code restricted from it that the provider was lent to
    /** @param opts options that may contain \c validator and \c asyncapi

        @throw PERMISSION-DENIED see check_request_location() (qore#7811)
    */
    private static checkAsyncApiLocations(*hash<auto> opts) {
        if (exists opts.validator && opts.validator.typeCode() == NT_STRING
            && !KafkaDataProviderBase::isAsyncApiSchemaData(opts.validator)) {
            Priv::check_request_location("kafka", "validator", opts.validator);
        }
        if (exists opts.asyncapi && opts.asyncapi.typeCode() == NT_STRING) {
            Priv::check_request_location("kafka", "asyncapi", opts.asyncapi);
        }
    }

    #! Configures AsyncAPI validation from the options that the provider was created with, or that were checked
    /** The token of the module's code: a subclass, which code restricted from the file system can declare, cannot
        call it, and it is final and called qualified, so that no override receives the token (qore#7811)
    */
    final private configureAsyncApiOptionsIntern(hash<auto> opts, Priv::CreatorOptions token) {
        # the token is checked by identity: other code can declare a class that the type check accepts (qore#7944)
        Priv::check_token(token);
        *AsyncApi::AsyncApi3Schema new_validator = asyncapi_validator;
        *string new_channel = asyncapi_channel;
        *string asyncapi_url;
        if (exists opts.validator && exists opts.asyncapi) {
            throw "CONSTRUCTOR-ERROR", "options 'validator' and 'asyncapi' cannot be used together";
        }
        if (exists opts.validator) {
            if (opts.validator.typeCode() != NT_STRING || !opts.validator.val()) {
                throw "CONSTRUCTOR-ERROR", sprintf("option 'validator' has type %y and value %y; expecting a "
                    "non-empty string AsyncAPI schema location or schema file data", opts.validator.fullType(),
                    opts.validator);
            }
            new_validator = KafkaDataProviderBase::loadAsyncApiValidator(opts.validator);
        }
        if (exists opts.asyncapi) {
            if (opts.asyncapi.typeCode() != NT_STRING || !opts.asyncapi.val()) {
                throw "CONSTRUCTOR-ERROR", sprintf("option 'asyncapi' has type %y and value %y; expecting a "
                    "non-empty string URL or file path", opts.asyncapi.fullType(), opts.asyncapi);
            }
            asyncapi_url = opts.asyncapi;
        }
        if (exists opts.asyncapi_channel) {
            if (opts.asyncapi_channel.typeCode() != NT_STRING || !opts.asyncapi_channel.val()) {
                throw "CONSTRUCTOR-ERROR", sprintf("option 'asyncapi_channel' has type %y and value %y; expecting "
                    "a non-empty string channel name", opts.asyncapi_channel.fullType(), opts.asyncapi_channel);
            }
            new_channel = opts.asyncapi_channel;
        }
        if (asyncapi_url) {
            new_validator = AsyncApi::AsyncApi3Loader::fromUrl(asyncapi_url);
        }
        if (new_validator && !new_channel) {
            throw "CONSTRUCTOR-ERROR", "option 'asyncapi_channel' is required when 'asyncapi' or 'validator' is "
                "configured";
        }
        if (!new_validator && new_channel) {
            throw "CONSTRUCTOR-ERROR", "option 'asyncapi_channel' requires 'asyncapi' or 'validator'";
        }
        asyncapi_validator = new_validator;
        asyncapi_channel = new_channel;
    }

    #! Validates an incoming Kafka value against the AsyncAPI schema, if configured
    /** @param value Kafka message value to validate; may be modified by schema default handling
        @param headers Kafka message headers used as AsyncAPI message headers

        @throw SCHEMA-VALIDATION-ERROR the message value or headers do not match the configured schema
    */
    validateIncomingMessage(reference<auto> value, hash<auto> headers = {}) {
        if (asyncapi_validator && asyncapi_channel) {
            asyncapi_validator.validateIncomingMessage(asyncapi_channel, \value, headers);
        }
    }

    #! Validates an outgoing Kafka value against the AsyncAPI schema, if configured
    /** @param value Kafka message value to validate; may be modified by schema default handling
        @param headers Kafka message headers used as AsyncAPI message headers; may be modified by validation

        @throw SCHEMA-VALIDATION-ERROR the message value or headers do not match the configured schema
    */
    validateOutgoingMessage(reference<auto> value, reference<hash<auto>> headers) {
        if (asyncapi_validator && asyncapi_channel) {
            asyncapi_validator.validateOutgoingMessage(asyncapi_channel, \value, \headers);
        }
    }

    #! Returns @ref True if the text is a server that the Kafka client accepts
    /** It is the rule that the Java part of the module uses when it creates a client (\c QoreJavaConfig.isServer()),
        so both must be changed together; test/KafkaDataProvider.qtest has one table of forms for both.  No name is
        resolved.

        @param server the server without white space around it

        @return @ref True for <tt>host:port</tt> and <tt>protocol://host:port</tt>, where the host is a name of
        ASCII letters, digits, \c "-", \c "_" and \c ".", which can be empty, an IPv4 address or an
        IPv6 address, which can have a zone; it can be in brackets; the port is a number from 0 to 65535, also with
        zeros before it

        @since KafkaDataProvider 2.2
    */
    static bool isValidServer(string server) {
        *list<*string> m = (server =~ x/^(?:[0-9a-zA-Z\-._]*:\/\/)?\[?(?:([0-9a-zA-Z\-._]*)|([0-9a-fA-F.]*:[0-9a-fA-F:.]*)(?:%[0-9a-zA-Z\-%._:]*)?)\]?:0*(?:[0-9]{1,4}|[1-5][0-9]{4}|6[0-4][0-9]{3}|65[0-4][0-9]{2}|655[0-2][0-9]|6553[0-5])\z/);
        return exists m && (!m[1].val() || KafkaDataProviderBase::isIpv6Address(m[1]));
    }

    #! Returns @ref True if the text is an IPv6 address without a zone
    private:internal static bool isIpv6Address(string host) {
        # an IPv4 address at the end stands for two groups
        host =~ s/:(?:(?:25[0-5]|2[0-4][0-9]|[01][0-9][0-9]|[0-9]{1,2})(?:\.(?!\z)|\z)){4}\z/:0:0/;
        if (host !~ /^(?:0*[0-9a-f]{1,4}(?::0*[0-9a-f]{1,4})*)?(?:::(?:0*[0-9a-f]{1,4}(?::0*[0-9a-f]{1,4})*)?)?\z/i) {
            return False;
        }
        # "::" stands for one or more groups of zeros
        int groups = (map $1, host.split(":"), $1 != "").size();
        return host.find("::") >= 0 ? groups < 8 : groups == 8;
    }

    #! Returns the bootstrap servers for the masker of the client's errors (qore#9331)
    /** @param servers the \c bootstrap.servers option: a comma-separated string or a list of servers

        @return each server that is a string, which the masker masks as a server URI (see
        ConnectionUrlMasker::callServer()); an empty list if there are none
    */
    static list<string> getBootstrapServers(auto servers) {
        if (servers.typeCode() == NT_STRING) {
            servers = map trim($1), servers.split(",");
        }
        return (map $1, servers, $1.typeCode() == NT_STRING) ?? ();
    }

    #! Removes AsyncAPI-only options before passing hashes to Java Kafka clients
    /** @param opts option hash to modify in place
    */
    static removeAsyncApiOptions(reference<hash<auto>> opts) {
        remove opts{"asyncapi", "asyncapi_channel", "validator"};
    }

    #! Returns the security protocol that the Kafka client uses with the given options (qore#9812)
    /** @param opts the client options

        @return the value of the \c security.protocol option in upper case, as the client ignores the case, or
        \c "PLAINTEXT", the client's default, if it is not given

        @since KafkaDataProvider 2.2
    */
    static string getSecurityProtocol(*hash<auto> opts) {
        auto protocol = opts."security.protocol";
        return protocol.typeCode() == NT_STRING && protocol.val() ? trim(protocol).upr() : "PLAINTEXT";
    }

    #! Returns the given options that have no effect with the security protocol that the client uses (qore#9812)
    /** The client uses the options whose names start with \c "ssl." only with TLS, and those whose names start with
        \c "sasl." only with a login.

        An option with its default value in @ref KafkaConnection::ConnectionScheme is not returned: the options of a
        connection, also as they are stored, include the default values, so it is not known if it was given.  An empty
        string is not returned either.

        @param opts the client options

        @return the sorted names of the options, or @ref nothing if there are none

        @since KafkaDataProvider 2.2
    */
    static *list<string> getUnusedSecurityOptions(*hash<auto> opts) {
        string protocol = KafkaDataProviderBase::getSecurityProtocol(opts);
        list<string> prefixes = ();
        if (!inlist(protocol, LoginProtocols)) {
            prefixes += "sasl.";
        }
        if (!inlist(protocol, TlsProtocols)) {
            prefixes += "ssl.";
        }
        list<string> rv = ();
        foreach string prefix in (prefixes) {
            rv += map $1.key, opts.pairIterator(), $1.key.equalPartial(prefix)
                && KafkaDataProviderBase::isGivenOption($1.key, $1.value);
        }
        return rv ? sort(rv) : NOTHING;
    }

    #! Returns @ref True if the option has a value that is neither empty nor its default value
    private:internal static bool isGivenOption(string opt, auto value) {
        if (!exists value || value === "") {
            return False;
        }
        auto default_value = KafkaConnection::ConnectionScheme.options{opt}.default_value;
        return value.typeCode() != default_value.typeCode() || value != default_value;
    }

    #! Returns what the security protocol of the client does not have, for messages (qore#9812)
    /** @param opts the client options

        @return \c "no TLS and no login", \c "no TLS", \c "no login", or an empty string

        @since KafkaDataProvider 2.2
    */
    static string getMissingSecurity(*hash<auto> opts) {
        string protocol = KafkaDataProviderBase::getSecurityProtocol(opts);
        list<string> rv = ();
        if (!inlist(protocol, TlsProtocols)) {
            rv += "no TLS";
        }
        if (!inlist(protocol, LoginProtocols)) {
            rv += "no login";
        }
        return rv.join(" and ");
    }

    #! Returns @ref True if a server is given with another security protocol than the one that the client uses
    /** The client ignores what is before the host of a server, as in <tt>SASL_SSL://host:9093</tt> (qore#9812).  One of
        its security protocols must be the one that the client uses.  Another name, as in <tt>tls://host:9093</tt>, can
        stand for TLS, so it is only accepted if the client uses TLS; \c kafka stands for no protocol.

        @param opts the client options

        @since KafkaDataProvider 2.2
    */
    static bool hasOtherServerProtocol(*hash<auto> opts) {
        string protocol = KafkaDataProviderBase::getSecurityProtocol(opts);
        foreach string server in (KafkaDataProviderBase::getBootstrapServers(opts."bootstrap.servers")) {
            if (KafkaDataProviderBase::isOtherServerProtocol(server, protocol)) {
                return True;
            }
        }
        return False;
    }

    #! Returns @ref True if a server starts with another security protocol than the given one
    private:internal static bool isOtherServerProtocol(string server, string protocol) {
        string rest = server;
        while (*string scheme = (rest =~ x/^\s*([^\s:\/@]+):\/\//)[0]) {
            scheme = scheme.upr();
            if (scheme != "KAFKA" && scheme != protocol) {
                return !inlist(protocol, TlsProtocols) || inlist(scheme, KafkaServerSchemes);
            }
            # another one can follow, as in kafka://SSL://host:9093
            rest = rest.substr(rest.find("://") + 3);
        }
        return False;
    }

    #! Checks that the module supports the client options (see @ref UnsupportedClientOptions)
    /** An option with a prefix that ends with \c "." is the same option, as the Kafka client also reads an option with
        the name of a SASL mechanism as its prefix.

        Called for the options of a connection when it is created, deserialized and used, for the options of the data
        providers, and by checkClientOptions() for the final options that a Kafka client is created from.

        @param opts the client options

        @throw KAFKA-OPTION-ERROR an option is not supported

        @since KafkaDataProvider 2.2
    */
    static checkSupportedOptions(*hash<auto> opts) {
        foreach string opt in (keys opts) {
            if (*string alternative = KafkaDataProviderBase::getUnsupportedAlternative(opt)) {
                throw "KAFKA-OPTION-ERROR", sprintf("the kafka option %y is not supported; %s", opt, alternative);
            }
        }
    }

    #! Refuses the client options that make the Kafka client load a class to calling code that may not load classes
    /** Checks the options as checkClientOptions() does without a connection: every option that names a class that is
        not built in is the calling code's choice.

        @param opts the client options
        @param caller_only if @ref True, run only \c Jni::org::qore::jni::check_class_option() for the calling code
        and skip the administrator class allowlist and command checks (used when recording creator options in
        KafkaConnection::recordCreatorMembers() — which runs checkCommandOptions() separately — and in the
        KafkaDataProvider constructors; the allowlist and command checks run in checkClientOptions() when a client is
        created; qore#8326).  When @ref False (default), delegates to checkClientOptions(opts).

        @throw KAFKA-OPTION-ERROR an option is not supported (see checkSupportedOptions())
        @throw JNI-SANDBOX-ERROR the caller is sandboxed, and an option names a class that is not built in, or (when
        @p caller_only is @ref False) a command (see checkCommandOptions())
        @throw PERMISSION-DENIED the calling code is restricted from the \c UNCONTROLLED_API functional domain, and an
        option names a class that is not built in; when @p caller_only is @ref False, see also checkAllowedClasses()
        and checkCommandOptions()
    */
    static checkClassOptions(hash<auto> opts, bool caller_only = False) {
        if (caller_only) {
            KafkaDataProviderBase::checkSupportedOptions(opts);
            foreach hash<auto> i in (opts.pairIterator()) {
                *string what;
                if (!KafkaDataProviderBase::namesClass(i.key, i.value, \what)) {
                    continue;
                }
                Jni::org::qore::jni::check_class_option("kafka", i.key, what);
            }
            return;
        }
        KafkaDataProviderBase::checkClientOptions(opts);
    }

    #! Refuses the client options that make the Kafka client load a class to code that may not load arbitrary classes
    /** Called with the final options that the Kafka client is created from, before anything else is done with them
        (qore#5742).  These options make the Kafka client load and instantiate classes:
        - the options that name a class (@ref ClassOptions), unless they name the built-in default
        - a serializer or deserializer that is not one of Kafka's own (@ref BuiltinSerdeClasses)
        - \c sasl.jaas.config, unless it is a single entry for one of Kafka's own login modules
          (@ref BuiltinLoginModules), as it names the login module class to instantiate
        - any option that is neither an option of the connection (KafkaConnection::ConnectionScheme) nor of the
          consumer or producer data providers, nor a Kafka client option that never names a class
          (@ref PlainClientOptions, ex: \c client.id): the Kafka client accepts many other options that name
          classes (for example interceptors, metrics reporters and configuration providers), and such an option can
          reach the options only through the public \c opts member of a connection, which any code can change, or a
          deserialized connection

        Each such option is checked with \c Jni::org::qore::jni::check_class_option(), which refuses it to code that a
        sandbox governs unless the sandbox trusts it with uncontrolled APIs (\c JNI-SANDBOX-ERROR), and to calling code
        restricted from the \c UNCONTROLLED_API functional domain by parse options (ex: \c PO_NO_UNCONTROLLED_APIS,
        \c PO_LOCKDOWN), also to the code that a provider was lent to (\c PERMISSION-DENIED), unless the value is the
        choice of a creator that may load classes:
        - the value of the connection's option as the connection's creator gave it
          (KafkaConnection::isCreatorClassValue()), or
        - the value that the creator of a parent KafkaDataProvider gave it, if that creator may load classes

        So restricted code can use the classes that the host chose for a connection or a parent provider that it lent
        to it, but cannot choose classes itself: it is refused a value that it gives in its own options, a changed
        option of a lent connection, and the options of a connection that it created, copied and changed, or
        deserialized.

        Each such option is then checked with checkAllowedClasses(), which refuses a class that an administrator did
        not allow to every caller, trusted code included (qore#5742).  The options that name a command are then
        checked with checkCommandOptions().

        @param opts the final client options
        @param src the connection that the options were taken from, if any; the module's data providers give the
        genuine connection that they were created with
        @param creator_opts the options that the creator of a parent KafkaDataProvider gave it, if the options are
        those of a parent's creator
        @param creator_may_load_classes if the creator of the parent KafkaDataProvider may load classes

        @throw KAFKA-OPTION-ERROR an option is not supported (see checkSupportedOptions())
        @throw JNI-SANDBOX-ERROR the caller is sandboxed, and an option names a class that is not built in, or a
        command (see checkCommandOptions())
        @throw PERMISSION-DENIED the calling code is restricted from the \c UNCONTROLLED_API functional domain, and an
        option names a class that is not built in and is not the choice of a creator that may load classes; an
        option names a class that is neither built in nor allowed by an administrator (see checkAllowedClasses());
        see also checkCommandOptions()

        @since KafkaDataProvider 2.1
    */
    static checkClientOptions(hash<auto> opts, *KafkaConnection src, *hash<auto> creator_opts,
            bool creator_may_load_classes = False) {
        KafkaDataProviderBase::checkSupportedOptions(opts);
        foreach hash<auto> i in (opts.pairIterator()) {
            *string what;
            if (!KafkaDataProviderBase::namesClass(i.key, i.value, \what)) {
                continue;
            }
            bool creator_set = KafkaConnection::isCreatorClassValue(src, i.key, i.value)
                || (creator_may_load_classes && creator_opts.hasKey(i.key) && creator_opts{i.key} === i.value);
            Jni::org::qore::jni::check_class_option("kafka", i.key, what, creator_set);
            # the administrator's allowlist, for every caller (qore#5742)
            KafkaDataProviderBase::checkAllowedClass(i.key, i.value);
        }
        KafkaDataProviderBase::checkCommandOptions(opts);
    }

    #! Refuses the client options that name a class that is neither built in nor allowed by an administrator
    /** The Kafka client loads and instantiates the classes that these options name (see checkClientOptions()):
        - the options that name a class (@ref ClassOptions), unless they name the built-in default
        - a serializer or deserializer that is not one of Kafka's own (@ref BuiltinSerdeClasses)
        - \c sasl.jaas.config, unless it is a single entry for one of Kafka's own login modules
          (@ref BuiltinLoginModules); otherwise its login module class is checked
        - any option that is neither an option of the connection nor of the data providers, nor in
          @ref PlainClientOptions (ex: \c interceptor.classes): each class of a list of classes (a list of
          strings, or a string with comma-separated names, as the Kafka client reads it) is checked; a value that is
          a number or a boolean names no class; other values are refused

        A class that is not built in is refused to every caller, trusted code included, unless an administrator allowed
        it for the option outside of the connection and data provider options: in the @ref AllowedClassesEnvVar
        environment variable (\c QORE_KAFKA_ALLOWED_CLASSES) when the process started, or with allowClass().  The
        value must name an allowed class exactly.  Connection options can come from less trusted sources (ex:
        connection settings that users edit), so the classes that they may name are the administrator's choice.

        Called by checkClientOptions() with the final options of the producer and consumer data providers, before the
        Kafka client is created, after the checks of the sandbox and of the parse options of the calling code.

        @param opts the client options

        @throw KAFKA-OPTION-ERROR an option is not supported (see checkSupportedOptions())
        @throw PERMISSION-DENIED an option names a class that is neither built in nor allowed by an administrator

        @since KafkaDataProvider 2.1
    */
    static checkAllowedClasses(*hash<auto> opts) {
        KafkaDataProviderBase::checkSupportedOptions(opts);
        foreach hash<auto> i in (opts.pairIterator()) {
            *string what;
            if (KafkaDataProviderBase::namesClass(i.key, i.value, \what)) {
                KafkaDataProviderBase::checkAllowedClass(i.key, i.value);
            }
        }
    }

    #! Allows a class for an option that names classes to every caller that may use classes (qore#5742)
    /** An administrator's configuration that is kept outside of the connection and data provider options: after this
        call, checkAllowedClasses() accepts \a class_name as a class of \a opt, as it accepts the entries of the
        @ref AllowedClassesEnvVar environment variable.  The other checks of checkClientOptions() still apply, so
        code that may not load classes is still refused a class that it chose.  An allowed class cannot be disallowed
        again.

        Only code that may load arbitrary code itself may call it: code that any sandbox governs, or that is
        restricted from the \c EXTERNAL_PROCESS, \c PROCESS_CONTROL or \c UNCONTROLLED_API functional domain (also
        the code that a lent object was lent to; see \c SandboxManager::isLentToRestricted()), is refused.  The
        host's own code that such code calls answers for itself, so a host must not offer it to such code.

        @param opt the option: a key of @ref ClassOptions, a serializer or deserializer option, \c sasl.jaas.config
        (for its login module class) or a client option that is neither an option of the connection nor of the data
        providers, nor in @ref PlainClientOptions (ex: \c interceptor.classes)
        @param class_name the binary name of the class (ex: \c "com.example.LoginHandler"): ASCII Java identifiers
        separated by \c "."

        @throw PERMISSION-DENIED the calling code is sandboxed, or is restricted from the \c EXTERNAL_PROCESS,
        \c PROCESS_CONTROL or \c UNCONTROLLED_API functional domain
        @throw KAFKA-OPTION-ERROR \a opt is not an option that names classes or is not supported (see
        checkSupportedOptions()), or \a class_name is not a valid class name

        @par Example:
        @code{.py}
# in the host's unrestricted startup code
KafkaDataProviderBase::allowClass("sasl.login.callback.handler.class", "com.example.LoginHandler");
        @endcode

        @since KafkaDataProvider 2.1
    */
    static allowClass(string opt, string class_name) {
        if (SandboxManager::isSandboxed()
            || SandboxManager::isLentToRestricted(DOM_EXTERNAL_PROCESS | DOM_PROCESS_CONTROL | DOM_UNCONTROLLED_API)) {
            throw "PERMISSION-DENIED", sprintf("the calling code may not allow a class for the kafka option %y: only "
                "code that no sandbox governs and that is not restricted from the EXTERNAL_PROCESS, PROCESS_CONTROL "
                "or UNCONTROLLED_API functional domain may do so", opt);
        }
        if (!KafkaDataProviderBase::isClassOption(opt)) {
            throw "KAFKA-OPTION-ERROR", sprintf("%y is not a kafka option that names classes", opt);
        }
        if (!regex(class_name, ClassNameRegex)) {
            throw "KAFKA-OPTION-ERROR", sprintf("the class for the kafka option %y must be a Java binary class name "
                "(ASCII identifiers separated by \".\"); got %y", opt, class_name);
        }
        allowed_classes{opt}{class_name} = True;
    }

    #! Returns @ref True if the option's value makes the Kafka client load a class that is not built in
    /** @param key the option
        @param value the value
        @param what set to the description of the option for the error of the check, for an option that is not an
        option of the connection or of the data providers
    */
    private:internal static bool namesClass(string key, auto value, reference<*string> what) {
        # the value of a class option is the hash of its built-in classes, which can be empty
        if (ClassOptions.hasKey(key)) {
            return value.val() && !(value.typeCode() == NT_STRING && ClassOptions{key}{value});
        }
        if (SerdeOptionSet{key}) {
            return value.val() && !(value.typeCode() == NT_STRING && BuiltinSerdeClasses{value});
        }
        if (key == "sasl.jaas.config") {
            return value.val() && !(value.typeCode() == NT_STRING
                && KafkaDataProviderBase::isBuiltinJaasConfig(value));
        }
        if (KnownClientOptions{key} || PlainClientOptions{key} || CommandOptions.hasKey(key)) {
            return False;
        }
        what = "is not an option of the connection or of the data provider, and the Kafka client can load "
            "classes that such an option names";
        return True;
    }

    #! Returns what to use instead of an option of @ref UnsupportedClientOptions, also with a prefix before a \c "."
    /** @param key the name of an option

        @return the text for the error, or @ref nothing if the option is not one of these
    */
    private:internal static *string getUnsupportedAlternative(string key) {
        if (*string rv = UnsupportedClientOptions{key}) {
            return rv;
        }
        foreach string opt in (keys UnsupportedClientOptions) {
            string suffix = "." + opt;
            if (key.length() >= suffix.length() && key.substr(-suffix.length()) == suffix) {
                return UnsupportedClientOptions{opt};
            }
        }
        return NOTHING;
    }

    #! Returns @ref True if the option can name classes: a class, serializer or JAAS option, or an unknown option
    private:internal static bool isClassOption(string key) {
        return ClassOptions.hasKey(key) || SerdeOptionSet{key} || key == "sasl.jaas.config"
            || (!KnownClientOptions{key} && !PlainClientOptions{key} && !CommandOptions.hasKey(key)
                && !KafkaDataProviderBase::getUnsupportedAlternative(key) && regex(key, OptionNameRegex));
    }

    #! Returns the classes that the value of the option names, or @ref nothing if it cannot be checked
    /** @param key an option for which namesClass() returned @ref True
        @param value its value
    */
    private:internal static *list<string> getClassNames(string key, auto value) {
        if (ClassOptions.hasKey(key) || SerdeOptionSet{key}) {
            # the Kafka client trims the name of a class; an exact match with an allowed name is required
            return value.typeCode() == NT_STRING ? (value,) : NOTHING;
        }
        if (key == "sasl.jaas.config") {
            if (value.typeCode() != NT_STRING) {
                return;
            }
            *list<*string> m = regex_extract(value, JaasEntryRegex);
            return m ? (m[0],) : NOTHING;
        }
        switch (value.typeCode()) {
            # a number or a boolean names no class
            case NT_NOTHING:
            case NT_NULL:
            case NT_INT:
            case NT_FLOAT:
            case NT_NUMBER:
            case NT_BOOLEAN:
                return ();
            case NT_STRING: {
                # as the Kafka client reads a list of classes: trimmed, separated by commas with any whitespace
                string str = trim(value);
                list<string> rv = ();
                if (!str.empty()) {
                    foreach string name in (str.split(",")) {
                        rv += trim(name);
                    }
                }
                return rv;
            }
            case NT_LIST: {
                list<string> rv = ();
                foreach auto v in (value) {
                    if (v.typeCode() != NT_STRING) {
                        return;
                    }
                    rv += v;
                }
                return rv;
            }
        }
    }

    #! Refuses the value of an option that names classes unless each class is allowed for the option
    private:internal static checkAllowedClass(string key, auto value) {
        *list<string> names = KafkaDataProviderBase::getClassNames(key, value);
        if (exists names) {
            bool ok = True;
            foreach string name in (names) {
                if (!allowed_classes{key}{name}) {
                    ok = False;
                    break;
                }
            }
            if (ok) {
                return;
            }
        }
        throw "PERMISSION-DENIED", sprintf("the kafka option %y may only name Kafka's own default classes or classes "
            "that an administrator allowed for it, as the Kafka client loads and instantiates them; an administrator "
            "allows a class by listing \"<option>=<class>\" in the %s environment variable (colon-separated) before "
            "the process starts, or with KafkaDataProviderBase::allowClass() from unrestricted code%s", key,
            AllowedClassesEnvVar,
            # the note is derived from the environment: not for code restricted from external information
            class_env_note && !SandboxManager::isLentToRestricted(DOM_EXTERNAL_INFO) ? "; " + class_env_note : "");
    }

    #! Returns the classes allowed in the environment that the process started with
    /** The \c ENV hash of the module's %Program is the copy of the environment that %Qore made when it started, so a
        change of the environment made later (ex: with \c setenv()) does not allow a class; invalid entries are
        ignored
    */
    private:internal static hash<string, hash<string, bool>> getEnvAllowedClasses() {
        hash<string, hash<string, bool>> rv = {};
        auto val = ENV{AllowedClassesEnvVar};
        if (val.typeCode() != NT_STRING) {
            return rv;
        }
        foreach string entry in (val.split(":")) {
            *list<*string> m = (entry =~ x/^([^=]+)=(.*)$/);
            if (m && KafkaDataProviderBase::isClassOption(m[0]) && regex(m[1], ClassNameRegex)) {
                rv{m[0]}{m[1]} = True;
            }
        }
        return rv;
    }

    #! Returns why the environment variable allowed fewer classes than an administrator may expect, if it did
    /** The module's %Program has an empty \c ENV hash if the process started with an empty environment or if a
        non-library module (loaded outside the process-wide module path) was loaded first by code restricted from
        external information (a library module in the process-wide module path keeps its own options and the process's
        \c ENV); when \c ENV is empty, the variable is not read at all, which fails closed, and the refusal says so,
        as it does for invalid entries, which are ignored (their values are not given)
    */
    private:internal static *string getClassEnvNote() {
        if (!ENV) {
            return sprintf("the %s environment variable could not be read, as the environment was empty or withheld "
                "when the module was loaded (ex: the module was first loaded by code restricted from external "
                "information); load the module from unrestricted code first, or use allowClass()",
                AllowedClassesEnvVar);
        }
        auto val = ENV{AllowedClassesEnvVar};
        if (val.typeCode() != NT_STRING) {
            return;
        }
        int invalid = 0;
        foreach string entry in (val.split(":")) {
            if (!entry.val()) {
                continue;
            }
            *list<*string> m = (entry =~ x/^([^=]+)=(.*)$/);
            if (!m || !KafkaDataProviderBase::isClassOption(m[0]) || !regex(m[1], ClassNameRegex)) {
                ++invalid;
            }
        }
        if (invalid) {
            return sprintf("%d entr%s of the %s environment variable %s ignored, as an entry must be "
                "\"<option>=<class>\" with an option that names classes and a Java binary class name", invalid, invalid == 1 ? "y" : "ies",
                AllowedClassesEnvVar, invalid == 1 ? "was" : "were");
        }
    }

    #! Refuses the client options that make the Kafka client run a command other than an allowed one (qore#5743)
    /** The Kafka client runs the command of an option of @ref CommandOptions in Java, outside of the process controls
        of Qore.  A value other than the option's default (@ref CommandOptions) is refused:
        - to code that a sandbox governs, unless the sandbox trusts it with uncontrolled APIs (see
          \c Jni::org::qore::jni::check_class_option())
        - to calling code that is restricted from the \c EXTERNAL_PROCESS functional domain (for example with
          \c PO_NO_EXTERNAL_PROCESS or \c PO_LOCKDOWN), also to the code that a lent object was lent to
          (\c SandboxManager::isLentToRestricted()): the module's code runs with its own %Program's options, so the
          restrictions of the calling code are checked here.  The domain is not lent with an object: a connection
          or data provider that trusted code configured with such a command is refused to such code too.  The
          host's own code that such code calls (a closure or capability of the host's %Program) answers for
          itself, as for every caller check of %Qore.  A command that an administrator allowed is refused to such
          code as well
        - to all other code, trusted code included, unless an administrator allowed the command outside of the
          connection and data provider options: in the option's environment variable (@ref CommandOptionEnvVars,
          ex: \c QORE_KAFKA_KINIT_COMMANDS) when the process started, or with allowCommand().  The value must be
          one of the allowed paths exactly, as the Kafka client runs the path that it is given

        Called by checkClassOptions(), so when a connection is created or deserialized, and by the data providers with
        the connection's options each time they create a Kafka client, before they create it: unlike the options that
        name a class (see KafkaConnection), the command of a connection is judged for the calling code at each use,
        as the \c EXTERNAL_PROCESS domain is not lent with an object, and it is not fixed when the connection is
        created.

        @param opts the client options

        @throw JNI-SANDBOX-ERROR the caller is sandboxed, and an option names a command other than its default
        @throw PERMISSION-DENIED the calling code is restricted from the \c EXTERNAL_PROCESS or \c UNCONTROLLED_API
        functional domain, and an option names a command other than its default, or an option names a command that is
        neither its default nor allowed by an administrator

        @since KafkaDataProvider 2.1 a command other than the default is refused to all callers unless an
        administrator allowed it
    */
    static checkCommandOptions(*hash<auto> opts) {
        foreach hash<auto> i in (CommandOptions.pairIterator()) {
            auto val = opts{i.key};
            if (!val.val() || (val.typeCode() == NT_STRING && i.value{val})) {
                continue;
            }
            string what = "names a command for the Kafka client to run";
            # check order: sandbox (JNI-SANDBOX-ERROR), then EXTERNAL_PROCESS domain (PERMISSION-DENIED), then
            # UNCONTROLLED_API parse options (PERMISSION-DENIED), then the admin allowlist (qore#5742, qore#8315)
            Jni::org::qore::jni::check_class_option("kafka", i.key, what, True);
            if (SandboxManager::isLentToRestricted(DOM_EXTERNAL_PROCESS)) {
                throw "PERMISSION-DENIED", sprintf("the calling code may not use the kafka option %y with a value "
                    "other than %s: it names a command that the Kafka client runs outside of the process controls "
                    "of Qore, and the calling code is restricted from the EXTERNAL_PROCESS functional domain",
                    i.key, (map sprintf("%y", $1), keys i.value).join(", "));
            }
            Jni::org::qore::jni::check_class_option("kafka", i.key, what);
            if (val.typeCode() != NT_STRING || !allowed_commands{i.key}{val}) {
                throw "PERMISSION-DENIED", sprintf("the kafka option %y may only name its default command (%s) or a "
                    "command that an administrator allowed, as the Kafka client runs it outside of the process "
                    "controls of Qore; an administrator allows a command by listing its absolute path in the %s "
                    "environment variable (colon-separated) before the process starts, or with "
                    "KafkaDataProviderBase::allowCommand() from unrestricted code%s", i.key,
                    (map sprintf("%y", $1), keys i.value).join(", "), CommandOptionEnvVars{i.key},
                    # the notes are derived from the environment: not for code restricted from external information
                    env_notes{i.key} && !SandboxManager::isLentToRestricted(DOM_EXTERNAL_INFO)
                        ? "; " + env_notes{i.key} : "");
            }
        }
    }

    #! Allows a command for an option of @ref CommandOptions to every caller that may run one (qore#5743)
    /** An administrator's configuration that is kept outside of the connection and data provider options: after this
        call, checkCommandOptions() accepts \a path as the value of \a opt from code that is neither sandboxed nor
        restricted from the \c EXTERNAL_PROCESS functional domain, as it accepts the paths in the option's
        environment variable (@ref CommandOptionEnvVars).  An allowed command cannot be disallowed again.

        Only code that may run external processes itself may call it: code that any sandbox governs, or that is
        restricted from the \c EXTERNAL_PROCESS, \c PROCESS_CONTROL or \c UNCONTROLLED_API functional domain (also
        the code that a lent object was lent to; see \c SandboxManager::isLentToRestricted()), is refused.  The
        host's own code that such code calls answers for itself, so a host must not offer it to such code.

        @param opt the option, a key of @ref CommandOptions (ex: \c "sasl.kerberos.kinit.cmd")
        @param path the absolute path of the command, exactly as the option gives it: it must start with \c "/" and
        contain no empty, \c "." or \c ".." path components, no whitespace, no control characters and no \c ":"

        @throw PERMISSION-DENIED the calling code is sandboxed, or is restricted from the \c EXTERNAL_PROCESS,
        \c PROCESS_CONTROL or \c UNCONTROLLED_API functional domain
        @throw KAFKA-OPTION-ERROR \a opt is not an option that names a command, or \a path is not a valid absolute
        path

        @par Example:
        @code{.py}
# in the host's unrestricted startup code
KafkaDataProviderBase::allowCommand("sasl.kerberos.kinit.cmd", "/usr/local/bin/kinit");
        @endcode

        @since KafkaDataProvider 2.1
    */
    static allowCommand(string opt, string path) {
        if (SandboxManager::isSandboxed()
            || SandboxManager::isLentToRestricted(DOM_EXTERNAL_PROCESS | DOM_PROCESS_CONTROL | DOM_UNCONTROLLED_API)) {
            throw "PERMISSION-DENIED", sprintf("the calling code may not allow a command for the kafka option %y: "
                "only code that no sandbox governs and that is not restricted from the EXTERNAL_PROCESS, "
                "PROCESS_CONTROL or UNCONTROLLED_API functional domain may do so", opt);
        }
        if (!CommandOptions{opt}) {
            throw "KAFKA-OPTION-ERROR", sprintf("%y is not a kafka option that names a command; known options: %y",
                opt, keys CommandOptions);
        }
        if (!KafkaDataProviderBase::isValidCommandPath(path)) {
            throw "KAFKA-OPTION-ERROR", sprintf("the command for the kafka option %y must be an absolute path without "
                "empty, \".\" or \"..\" components, whitespace, control characters or \":\"; got %y", opt, path);
        }
        allowed_commands{opt}{path} = True;
    }

    #! Returns @ref True if the path can be an allowed command: an absolute path in normal form without separators
    private:internal static bool isValidCommandPath(string path) {
        return path =~ /^(\/[^\/\s[:cntrl:]:]+)+$/ && path !~ /\/\.\.?(\/|$)/;
    }

    #! Returns the commands allowed in the environment that the process started with
    /** The \c ENV hash of the module's %Program is the copy of the environment that %Qore made when it started, so a
        change of the environment made later (ex: with \c setenv()) does not allow a command; invalid entries are
        ignored
    */
    private:internal static hash<string, hash<string, bool>> getEnvAllowedCommands() {
        hash<string, hash<string, bool>> rv = {};
        foreach hash<auto> i in (CommandOptionEnvVars.pairIterator()) {
            rv{i.key} = {};
            auto val = ENV{i.value};
            if (val.typeCode() != NT_STRING) {
                continue;
            }
            foreach string path in (val.split(":")) {
                if (KafkaDataProviderBase::isValidCommandPath(path)) {
                    rv{i.key}{path} = True;
                }
            }
        }
        return rv;
    }

    #! Returns, for each option, why its environment variable allowed less than an administrator may expect
    /** The module's %Program has an empty \c ENV hash if the process started with an empty environment or if a
        non-library module (loaded outside the process-wide module path) was loaded first by code restricted from
        external information (a library module in the process-wide module path keeps its own options and the process's
        \c ENV); when \c ENV is empty, the variable is not read at all, which fails closed, and the refusal says so,
        as it does for invalid entries, which are ignored (their values are not given)
    */
    private:internal static hash<string, string> getEnvNotes() {
        hash<string, string> rv = {};
        if (!ENV) {
            map rv{$1.key} = sprintf("the %s environment variable could not be read, as the environment was empty "
                "or withheld when the module was loaded (ex: the module was first loaded by code restricted from "
                "external information); load the module from unrestricted code first, or use allowCommand()",
                $1.value), CommandOptionEnvVars.pairIterator();
            return rv;
        }
        foreach hash<auto> i in (CommandOptionEnvVars.pairIterator()) {
            auto val = ENV{i.value};
            if (val.typeCode() != NT_STRING) {
                continue;
            }
            int invalid = 0;
            foreach string path in (val.split(":")) {
                if (path.val() && !KafkaDataProviderBase::isValidCommandPath(path)) {
                    ++invalid;
                }
            }
            if (invalid) {
                rv{i.key} = sprintf("%d entr%s of the %s environment variable %s ignored, as an entry must be an "
                    "absolute path without empty, \".\" or \"..\" components, whitespace, control characters or \":\"",
                    invalid, invalid == 1 ? "y" : "ies", i.value, invalid == 1 ? "was" : "were");
            }
        }
        return rv;
    }

    #! Returns @ref True if the JAAS configuration is a single entry for one of Kafka's own login modules
    private static bool isBuiltinJaasConfig(string config) {
        *list<*string> m = regex_extract(config, JaasEntryRegex);
        return m && BuiltinLoginModules{m[0]};
    }

    private static AsyncApi::AsyncApi3Schema loadAsyncApiValidator(string validator) {
        if (KafkaDataProviderBase::isAsyncApiSchemaData(validator)) {
            return AsyncApi::AsyncApi3Loader::fromString(validator);
        }
        return AsyncApi::AsyncApi3Loader::fromString(
            FileLocationHandler::FileLocationHandler::getTextFileFromLocation(validator));
    }

    private static bool isAsyncApiSchemaData(string validator) {
        return validator =~ /[\r\n]/ || validator =~ /^\s*asyncapi:/ || validator =~ /^\s*{/
            || validator =~ /^\s*"asyncapi":/;
    }
}
}

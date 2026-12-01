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

    @note The credentials are protected from code restricted by parse options (such as \c PO_NO_FILESYSTEM or
    \c PO_NO_NETWORK) and from code that a restricting sandbox governs.  A sandbox that trusts the code with
    uncontrolled APIs (\c SandboxManager::setUncontrolledApiPolicy()) lets it read the internals of objects with the
    reflection module, so it is not a credential boundary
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
            started with when the module is loaded (see allowCommand()); if code restricted from external
            information loads the module first, it is not read

            @since KafkaDataProvider 2.1
        */
        const CommandOptionEnvVars = {
            "sasl.kerberos.kinit.cmd": "QORE_KAFKA_KINIT_COMMANDS",
        };

        #! The serializer and deserializer options; see checkClassOptions()
        const SerdeOptions = (
            "key.serializer",
            "value.serializer",
            "key.deserializer",
            "value.deserializer",
        );

        #! The serializer and deserializer options as a set; see checkClientOptions()
        const SerdeOptionSet = map {$1: True}, SerdeOptions;

        #! The options of the connection and of the data providers, and the bootstrap servers that the connection
        #! sets; any other client option is checked as an option that names classes (see checkClientOptions())
        const KnownClientOptions = map {$1: True}, (keys KafkaConnection::ConnectionScheme.options)
            + (keys KafkaConsumerDataProvider::ConstructorOptions)
            + (keys KafkaProducerDataProvider::ConstructorOptions) + ("bootstrap.servers",);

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

    #! Removes AsyncAPI-only options before passing hashes to Java Kafka clients
    /** @param opts option hash to modify in place
    */
    static removeAsyncApiOptions(reference<hash<auto>> opts) {
        remove opts{"asyncapi", "asyncapi_channel", "validator"};
    }

    #! Refuses the client options that make the Kafka client load a class to calling code that may not load classes
    /** Checks the options as checkClientOptions() does without a connection: every option that names a class that is
        not built in is the calling code's choice.

        @param opts the client options

        @throw JNI-SANDBOX-ERROR the caller is sandboxed, and an option names a class that is not built in, or a
        command (see checkCommandOptions())
        @throw PERMISSION-DENIED the calling code is restricted from the \c UNCONTROLLED_API functional domain, and an
        option names a class that is not built in; see also checkCommandOptions()
    */
    static checkClassOptions(hash<auto> opts) {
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
          consumer or producer data providers: the Kafka client accepts many other options that name classes (for
          example interceptors, metrics reporters and configuration providers), and such an option can reach the
          options only through the public \c opts member of a connection, which any code can change, or a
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
        deserialized.  Trusted code is not restricted.  The options that name a command are then checked with
        checkCommandOptions().

        @param opts the final client options
        @param src the connection that the options were taken from, if any; the module's data providers give the
        genuine connection that they were created with
        @param creator_opts the options that the creator of a parent KafkaDataProvider gave it, if the options are
        those of a parent's creator
        @param creator_may_load_classes if the creator of the parent KafkaDataProvider may load classes

        @throw JNI-SANDBOX-ERROR the caller is sandboxed, and an option names a class that is not built in, or a
        command (see checkCommandOptions())
        @throw PERMISSION-DENIED the calling code is restricted from the \c UNCONTROLLED_API functional domain, and an
        option names a class that is not built in and is not the choice of a creator that may load classes; see also
        checkCommandOptions()

        @since KafkaDataProvider 2.1
    */
    static checkClientOptions(hash<auto> opts, *KafkaConnection src, *hash<auto> creator_opts,
            bool creator_may_load_classes = False) {
        foreach hash<auto> i in (opts.pairIterator()) {
            *string what;
            # the value of a class option is the hash of its built-in classes, which can be empty
            if (ClassOptions.hasKey(i.key)) {
                if (!i.value.val() || (i.value.typeCode() == NT_STRING && ClassOptions{i.key}{i.value})) {
                    continue;
                }
            } else if (SerdeOptionSet{i.key}) {
                if (!i.value.val() || (i.value.typeCode() == NT_STRING && BuiltinSerdeClasses{i.value})) {
                    continue;
                }
            } else if (i.key == "sasl.jaas.config") {
                if (!i.value.val() || (i.value.typeCode() == NT_STRING
                    && KafkaDataProviderBase::isBuiltinJaasConfig(i.value))) {
                    continue;
                }
            } else if (KnownClientOptions{i.key} || CommandOptions.hasKey(i.key)) {
                continue;
            } else {
                what = "is not an option of the connection or of the data provider, and the Kafka client can load "
                    "classes that such an option names";
            }
            bool creator_set = KafkaConnection::isCreatorClassValue(src, i.key, i.value)
                || (creator_may_load_classes && creator_opts.hasKey(i.key) && creator_opts{i.key} === i.value);
            Jni::org::qore::jni::check_class_option("kafka", i.key, what, creator_set);
        }
        KafkaDataProviderBase::checkCommandOptions(opts);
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

        Called by the connection's constructors and by checkClassOptions(), before the Kafka client is created.

        @param opts the client options

        @throw JNI-SANDBOX-ERROR the caller is sandboxed, and an option names a command other than its default
        @throw PERMISSION-DENIED the calling code is restricted from the \c EXTERNAL_PROCESS functional domain, and an
        option names a command other than its default, or an option names a command that is neither its default nor
        allowed by an administrator

        @since KafkaDataProvider 2.1 a command other than the default is refused to all callers unless an
        administrator allowed it
    */
    static checkCommandOptions(*hash<auto> opts) {
        foreach hash<auto> i in (CommandOptions.pairIterator()) {
            auto val = opts{i.key};
            if (!val.val() || (val.typeCode() == NT_STRING && i.value{val})) {
                continue;
            }
            # only the sandbox part of the check: the parse options of the calling code are checked for the
            # EXTERNAL_PROCESS domain below (qore#5742)
            Jni::org::qore::jni::check_class_option("kafka", i.key, "names a command for the Kafka client to run",
                True);
            if (SandboxManager::isLentToRestricted(DOM_EXTERNAL_PROCESS)) {
                throw "PERMISSION-DENIED", sprintf("the calling code may not use the kafka option %y with a value "
                    "other than %s: it names a command that the Kafka client runs outside of the process controls "
                    "of Qore, and the calling code is restricted from the EXTERNAL_PROCESS functional domain",
                    i.key, (map sprintf("%y", $1), keys i.value).join(", "));
            }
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
    /** The module's %Program has an empty \c ENV hash if the code that loaded the module first was restricted from
        external information; the variable is then not read at all, which fails closed, and the refusal says so, as
        it does for invalid entries, which are ignored (their values are not given)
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

# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore KafkaDataProvider module definition

/** KafkaDataProvider.qc Copyright 2022 - 2026 Qore Technologies, s.r.o.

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
#! Event- and message-based data provider for KAFKA client-side events
/** @note getClientConfig() returns a copy of the connection and the creator's options of a provider, and refuses them
    to code restricted from a functional domain of the connection's clients (\c NETWORK, \c FILESYSTEM) and to
    sandboxed code, also when the host lent the provider to such code, as they can hold the host's credentials and
    key store and trust store settings.  The creator's options are a \c private:internal member (qore#7811).  A change
    to the copy does not reach the provider's connection (qore#8326).

    Objects of this class cannot be serialized (\c SERIALIZATION-ERROR), as they hold the connection and the options
    with the credentials of their creator; the members that hold them are \c transient (qore#7944).

    @note The credentials are protected from code that a restricting sandbox governs.  The reflection module lets
    code that is restricted only by parse options (such as \c PO_NO_FILESYSTEM) read the internals of objects, and a
    sandbox that trusts the code with uncontrolled APIs (\c SandboxManager::setUncontrolledApiPolicy()) does so,
    too, so neither of them is a credential boundary
*/
public class KafkaDataProvider inherits KafkaDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "kafka",
            "desc": "Parent data provider for KAFKA messaging functionality",
            "supports_children": True,
            "children_can_support_apis": True,
            "children_can_support_observers": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options used to create the shared Kafka connection
        const ConnectionConstructorOptions = {
            "asyncapi": <DataProviderOptionInfo>{
                "display_name": "AsyncAPI Schema",
                "short_desc": "AsyncAPI schema URL or file path",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "AsyncAPI schema URL or file path used by child producer and consumer providers to "
                    "validate Kafka message values. This option conflicts with `validator`",
            },
            "asyncapi_channel": <DataProviderOptionInfo>{
                "display_name": "AsyncAPI Channel",
                "short_desc": "AsyncAPI channel for validation",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "AsyncAPI channel name to use when `asyncapi` or `validator` is configured",
            },
            "server": <DataProviderOptionInfo>{
                "display_name": "Server",
                "short_desc": "The server in host:port form to connect to",
                "desc": "The server in `host:port` form to connect to",
                "type": AbstractDataProviderTypeMap."string",
                "required": True,
            },
            "bootstrap.servers": <DataProviderOptionInfo>{
                "display_name": "Bootstrap Servers",
                "short_desc": "One or more additional servers to use to connect to the Kafka cluster",
                "desc": "A list of `host:port` pair strings to use for establishing the initial "
                    "connection to the Kafka cluster. The client will make use of all servers irrespective of which "
                    "servers are specified here for bootstrapping; this list only impacts the initial "
                    "hosts used to discover the full set of servers.\n\nThis list should be in the form "
                    "`host1:port1,host2:port2,...`\n\nSince these servers are just used for the initial "
                    "connection to discover the full cluster membership (which may change dynamically), this "
                    "list need not contain the full set of servers (you may want more than one, though, in case "
                    "a server is down).",
                "type": AbstractDataProviderTypeMap."list",
            },
            "validator": <DataProviderOptionInfo>{
                "display_name": "AsyncAPI Validator",
                "short_desc": "AsyncAPI schema location or file data",
                "type": AbstractDataProviderType::get(StringType, NOTHING, {
                    DTT_FromFile: True,
                    DTT_FromLocation: True,
                }),
                "desc": "An AsyncAPI schema location or schema file data used by child producer and consumer "
                    "providers to validate Kafka message values. This option conflicts with `asyncapi` and "
                    "requires `asyncapi_channel`",
            },
        };

        #! Child provider options accepted at the root factory boundary for forwarding to children
        const ChildConstructorOptions =
            KafkaConsumerDataProvider::ConstructorOptions - ("asyncapi", "asyncapi_channel", "validator",
                "topics") + {
                    "topics": KafkaConsumerDataProvider::ConstructorOptions.topics - "required",
                }
            + KafkaProducerDataProvider::ConstructorOptions - ("asyncapi", "asyncapi_channel", "validator");

        #! Constructor options accepted by the factory
        const ConstructorOptions = ConnectionConstructorOptions + ChildConstructorOptions;

        #! Child data provider map
        const ChildMap = {
            "consumer": Class::forName("KafkaConsumerDataProvider"),
            "producer": Class::forName("KafkaProducerDataProvider"),
        };
    }

    private:internal {
        #! the options of the creator, which a subclass cannot change (qore#7811)
        /** They can hold credentials (such as key store passwords), so they are not serialized (qore#7944)
        */
        transient *hash<auto> opts;

        #! If the code that created the object may load classes (qore#5742)
        /** The options of the creator can name classes for the Kafka client of a child provider to load; they are
            not refused to the code that the object is lent to if its creator may load classes
            (see KafkaDataProviderBase::checkClientOptions())
        */
        transient bool creator_may_load_classes = Priv::caller_may_load_classes();
    }

    private static hash<auto> makeConnectionConfig(*hash<auto> opts) {
        hash<auto> conn_opts = opts ? opts{keys ConnectionConstructorOptions} : {};
        return {
            "name": "kafka-connection",
            "url": remove conn_opts.server,
            "opts": conn_opts,
        };
    }

    #! Creates the object and its connection from the options
    /** @param opts the options of the connection (@ref ConnectionConstructorOptions) and of the child providers

        @throw JNI-SANDBOX-ERROR an option names a class that is not one of Kafka's own, and the calling code may not
        load arbitrary classes (see KafkaDataProviderBase::checkClassOptions())
        @throw KAFKA-OPTION-ERROR an option is not supported (see KafkaDataProviderBase::checkSupportedOptions())
    */
    constructor(*hash<auto> opts) : KafkaDataProviderBase(
            new KafkaConnection(KafkaDataProvider::makeConnectionConfig(opts))) {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(KafkaDataProvider::AppName);
        self.opts = opts ? opts - keys ConnectionConstructorOptions : NOTHING;
        # the child providers use the options of the creator for any code that the object is lent to, so they are
        # checked for the creator (qore#8326)
        KafkaDataProviderBase::checkClassOptions(self.opts ?? {}, True);
        @debug {
            # the values of sensitive options and the credentials of URLs are masked (qore#9331)
            LoggerWrapper::debug("KafkaDataProvider::constructor() opts: %y",
                KafkaConnection::maskDebugOptions(self.opts, KafkaConnection::ConnectionScheme.options));
        }
    }

    #! Creates the object from a connection object
    /** @param conn the connection
        @param opts the options of the child providers

        @throw JNI-SANDBOX-ERROR an option names a class that is not one of Kafka's own, and the calling code may not
        load arbitrary classes (see KafkaDataProviderBase::checkClassOptions())
        @throw KAFKA-OPTION-ERROR an option is not supported (see KafkaDataProviderBase::checkSupportedOptions())
    */
    constructor(KafkaConnection conn, *hash<auto> opts)
            # a static method of the connection proves the connection is genuine and confines it (qore#7944)
            : KafkaDataProviderBase(KafkaConnection::getConfiguredSource(conn, opts)) {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(KafkaDataProvider::AppName);
        # the child providers use the options of the creator for any code that the object is lent to, so they are
        # checked for the creator (qore#8326)
        KafkaDataProviderBase::checkClassOptions(opts ?? {}, True);
        self.opts = opts;
    }

    #! Returns the connection and the creator's options of the provider, to make a client of the same cluster
    /** The connection is a copy of the one that the provider's child providers are created with, and the options are
        the ones that the provider's creator gave it, without the options of the connection.

        The copy keeps the members that the connection's creator set (see KafkaConnection), so a client that is
        created from it unchanged uses the creator's classes, and a client that is created from it after its members
        that select code were changed is refused (\c CONNECTION-OPTION-ERROR).  A change to the copy does not reach
        the provider's connection, which the host and the provider's child providers use (qore#8326).

        @return a hash with the following keys:
        - \c connection: a copy of the provider's @ref KafkaConnection
        - \c options: the options that the provider's creator gave it without the connection options
          (@ref ConnectionConstructorOptions), or @ref nothing if none were given

        @throw PERMISSION-DENIED the calling code, or the code that the provider was lent to, is restricted from the
        \c NETWORK or \c FILESYSTEM functional domain (see
        @ref Qore::SandboxManager::isLentToRestricted() "SandboxManager::isLentToRestricted()"), or is sandboxed (see
        @ref Qore::SandboxManager::callerMayReceiveHostSecrets() "SandboxManager::callerMayReceiveHostSecrets()")

        @par Example:
        @code{.py}
hash<auto> config = provider.getClientConfig();
KafkaProducerDataProvider producer(config.connection, config.options);
        @endcode

        @note a sandbox that trusts the code with uncontrolled APIs can read the internals of objects with the
        reflection module, so it is not a credential boundary (qore#7944)

        @since KafkaDataProvider 2.1 (the connection is a copy since qore#8326)
    */
    final hash<auto> getClientConfig() {
        # the connection and options can hold the host's credentials and key stores (qore#7811)
        if (SandboxManager::isLentToRestricted(DOM_NETWORK | DOM_FILESYSTEM)) {
            throw "PERMISSION-DENIED", "the calling code may not read the connection and options of a kafka data "
                "provider, as it is restricted from the NETWORK or FILESYSTEM functional domain";
        }
        # sandboxed code receives no host credentials either
        if (!SandboxManager::callerMayReceiveHostSecrets()) {
            throw "PERMISSION-DENIED", "the calling code may not read the connection and options of a kafka data "
                "provider, as sandboxed code receives no host credentials";
        }
        return {
            # a copy: a caller that changes it changes neither the host's connection nor the provider's (qore#8326)
            "connection": getConnectionIntern(Priv::Token).copy(),
            "options": opts,
        };
    }

    string getName() {
        return "kafka";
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
    /** @return a list of child data provider names, if any
    */
    private *list<string> getChildProviderNamesImpl() {
        return keys ChildMap;
    }

    #! Returns the given child provider or @ref nothing if the given child is unknown
    /** @return the given child provider or @ref nothing if the given child is unknown

        @see getChildProviderEx()
    */
    private *DataProvider::AbstractDataProvider getChildProviderImpl(string name) {
        if (*Class cls = ChildMap{name}) {
            # the options of this object's creator (qore#7811)
            Priv::CreatorOptions token = Priv::Token;
            return cls.newObject(getConnectionIntern(token), opts, token, creator_may_load_classes);
        }
    }
}
}

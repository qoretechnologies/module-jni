# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore KafkaDataProvider module definition

/** KafkaProducerDataProvider.qc Copyright 2022 - 2026 Qore Technologies, s.r.o.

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


%module-cmd(jni) import org.qore.dataprovider.kafka.QoreKafkaProducer

namespace Priv {
#! Holds the Java producer of a KafkaProducerDataProvider and closes it when it is no longer used
/** A copy of a provider has the same producer, so the producer is closed with the last one of them.  The object is in use
    while a message is sent, and sendMessage() returns when the server has answered, so there is nothing to wait for
    when the producer is closed: a record of a call that ended with an error can be discarded.
*/
class KafkaProducerHolder {
    private:internal {
        #! The producer
        transient QoreKafkaProducer prod;
    }

    #! Creates the object; it closes the producer
    constructor(QoreKafkaProducer prod) {
        self.prod = prod;
    }

    #! Closes the producer, which ends its thread and its connections
    destructor() {
        # an error is ignored: this object has no logger, and there is no caller to give the error to
        KafkaClientCloser::close(prod);
    }

    #! Sends a message and returns the information about the record
    auto sendMessage(hash<auto> req) {
        return prod.sendMessage(req);
    }
}
}

#! contains all public definitions in the KafkaDataProvider module
public namespace KafkaDataProvider {
#! Message-based data provider for Kafka messages
/** Objects of this class cannot be serialized (\c SERIALIZATION-ERROR), as they hold the Kafka producer client,
    authenticated with the credentials of their creator, and its connection; the members that hold them are \c transient
    (qore#7944).

    @note The credentials are protected from code that a restricting sandbox governs.  The reflection module lets
    code that is restricted only by parse options (such as \c PO_NO_FILESYSTEM) read the internals of objects, and a
    sandbox that trusts the code with uncontrolled APIs (\c SandboxManager::setUncontrolledApiPolicy()) does so,
    too, so neither of them is a credential boundary
*/
public class KafkaProducerDataProvider inherits KafkaDataProviderBase {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "producer",
            "desc": "Data provider for sending KAFKA messages",
            "supports_request": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = {
            "acks": <DataProviderOptionInfo>{
                "display_name": "Acknowledgement Handling",
                "short_desc": "Determines how the client handles acknowledgements from the server",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "Determines how the client handles acknowledgements from the server:\n\n"
                    "- `0`: The producer will not wait for any acknowledgment from the server at all. The record "
                    "will be immediately added to the socket buffer and considered sent. No guarantee can be made "
                    "that the server has received the record in this case, and the `retries` configuration will not "
                    "take effect (as the client won't generally know of any failures). The offset given back for "
                    "each record will always be set to `-1`\n\n"
                    "- `1`: The leader will write the record to its local log but will respond without awaiting full "
                    "acknowledgement from all followers. In this case should the leader fail immediately after "
                    "acknowledging the record but before the followers have replicated it then the record will be "
                    "lost\n\n"
                    "- `all`: This means the leader will wait for the full set of in-sync replicas to acknowledge "
                    "the record. This guarantees that the record will not be lost as long as at least one in-sync "
                    "replica remains alive. This is the strongest available guarantee. This is equivalent to the "
                    "`acks=-1` setting.",
                "default_value": "1",
            },
            "asyncapi": <DataProviderOptionInfo>{
                "display_name": "AsyncAPI Schema",
                "short_desc": "AsyncAPI schema URL or file path",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "AsyncAPI schema URL or file path used to validate outgoing Kafka message values. "
                    "This option conflicts with `validator`",
            },
            "asyncapi_channel": <DataProviderOptionInfo>{
                "display_name": "AsyncAPI Channel",
                "short_desc": "AsyncAPI channel for validation",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "AsyncAPI channel name to use when `asyncapi` or `validator` is configured",
            },
            "key.serializer": <DataProviderOptionInfo>{
                "display_name": "Key Serializer",
                "short_desc": "Serializer / deserializer class for Kafka messages",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "Serializer class for key that implements the "
                    "`org.apache.kafka.common.serialization.Serializer` interface",
                "default_value": "org.apache.kafka.common.serialization.StringSerializer",
            },
            "value.serializer": <DataProviderOptionInfo>{
                "display_name": "Value Serializer",
                "short_desc": "Serializer / deserializer class for Kafka messages",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "Serializer class for key that implements the "
                    "`org.apache.kafka.common.serialization.Serializer` interface",
                "default_value": "org.apache.kafka.common.serialization.StringSerializer",
            },
            "buffer.memory": <DataProviderOptionInfo>{
                "display_name": "Buffer Memory",
                "short_desc": "The total bytes of memory the producer can use to buffer records waiting to be sent",
                "type": AbstractDataProviderTypeMap."int",
                "desc": "The total bytes of memory the producer can use to buffer records waiting to be sent to the "
                    "server. If records are sent faster than they can be delivered to the server the producer will "
                    "block for `max.block.ms` after which it will throw an exception.\n\n"
                    "This setting should correspond roughly to the total memory the producer will use, but is not a "
                    "hard bound since not all memory the producer uses is used for buffering. Some additional memory "
                    "will be used for compression (if compression is enabled) as well as for maintaining in-flight "
                    "requests",
            },
            "compression.type": <DataProviderOptionInfo>{
                "display_name": "Compression",
                "short_desc": "The compression type for all data generated by the producer",
                "type": AbstractDataProviderTypeMap."string",
                "desc": "The compression type for all data generated by the producer. The default is `none` (i.e. no "
                    "compression). Compression is of full batches of data, so the efficacy of batching will also "
                    "impact the compression ratio (more batching means better compression)",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "value": "none",
                    },
                    <AllowedValueInfo>{
                        "value": "gzip",
                    },
                    <AllowedValueInfo>{
                        "value": "snappy",
                    },
                    <AllowedValueInfo>{
                        "value": "lz4",
                    },
                    <AllowedValueInfo>{
                        "value": "zstd",
                    },
                ),
                "default_value": "none",
            },
            "retries": <DataProviderOptionInfo>{
                "display_name": "Retries",
                "short_desc": "The number of retry attempts for failed sends",
                "type": AbstractDataProviderTypeMap."int",
                "desc": "Setting a value greater than zero will cause the client to resend any record whose send "
                    "fails with a potentially transient error. Note that this retry is no different than if the "
                    "client resent the record upon receiving the error.\n\n"
                    "Allowing retries without setting `max.in.flight.requests.per.connection` to `1` will "
                    "potentially change the ordering of records because if two batches are sent to a single "
                    "partition, and the first fails and is retried but the second succeeds, then the records in the "
                    "second batch may appear first.\n\n"
                    "Note additionally that produce requests will be failed before the number of retries has been "
                    "exhausted if the timeout configured by `delivery.timeout.ms` expires first before successful "
                    "acknowledgement. Users should generally prefer to leave this config unset and instead use "
                    "`delivery.timeout.ms` to control retry behavior",
            },
            "validator": <DataProviderOptionInfo>{
                "display_name": "AsyncAPI Validator",
                "short_desc": "AsyncAPI schema location or file data",
                "type": AbstractDataProviderType::get(StringType, NOTHING, {
                    DTT_FromFile: True,
                    DTT_FromLocation: True,
                }),
                "desc": "An AsyncAPI schema location or schema file data used to validate outgoing Kafka message "
                    "values. This option conflicts with `asyncapi` and requires `asyncapi_channel`",
            },
        };
    }

    private:internal {
        #! The producer: QoreKafkaProducer.getProducer() gives the Kafka client, authenticated with the host's
        #! credentials, so subclasses, which restricted code can declare, cannot read it (qore#7866)
        transient Priv::KafkaProducerHolder prod;
    }

    private:internal {
        #! The number of requests in flight that the Kafka client allows for an idempotent producer
        const MaxIdempotentRequests = 5;
    }

    private:internal {
        #! If the creator of the parent provider whose options the object was created with may load classes
        #! (qore#5742)
        transient bool creator_may_load_classes;
    }

    #! Creates the object from constructor options
    constructor(KafkaConnection conn, *hash<auto> options)
            # a static method of the connection proves the connection is genuine and confines it (qore#7944)
            : KafkaDataProviderBase(KafkaConnection::getConfiguredSource(conn, options)) {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(KafkaDataProvider::AppName);
        init(options, False);
    }

    #! Creates the object for a KafkaDataProvider with the options of its creator (qore#7811)
    /** The parent's connection is confined to the members that its creator set for code that it was lent to, and
        the options are those that the parent's creator gave it
    */
    constructor(KafkaConnection conn, *hash<auto> options, Priv::CreatorOptions token,
            bool creator_may_load_classes = False)
            # a static method of the connection proves the connection is genuine (qore#7944)
            : KafkaDataProviderBase(KafkaConnection::getConfiguredSource(conn)) {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(KafkaDataProvider::AppName);
        # the token is checked by identity: other code can declare a class that the type check accepts (qore#7944)
        Priv::check_token(token);
        self.creator_may_load_classes = creator_may_load_classes;
        init(options, True);
    }

    #! Creates the producer from the options
    /** @param options the options of the calling code, or of the parent's creator
        @param creator_options if the options are those of the parent's creator
    */
    private:internal init(*hash<auto> options, bool creator_options) {
        # private:internal: a subclass, which code restricted from the file system can declare, cannot call it
        # (qore#7811)
        # before the options are checked against the provider's own, so that the error says that the option is not
        # supported
        KafkaDataProviderBase::checkSupportedOptions(options);
        # the AsyncAPI locations of the code that the provider may have been lent to, also those of the data context
        # of the thread, which any code can set (qore#7811)
        *hash<auto> ctx = DataProviderDataContextHelper::getHash(){keys ConstructorOptions};
        KafkaDataProviderBase::checkAsyncApiLocations(creator_options ? ctx : ctx + options);
        @debug {
            # the values of sensitive options and the credentials of URLs are masked (qore#9331)
            LoggerWrapper::debug("KafkaProducerDataProvider::constructor() options: %y",
                KafkaConnection::maskDebugOptions(options, ConstructorOptions));
        }
        KafkaConnection src = getConnectionIntern(Priv::Token);
        # the connection's client options, read once: its members that select code must be the ones that its creator
        # set, which were checked for the creator when the connection was created (qore#8326)
        hash<auto> kopts = KafkaConnection::getCheckedKafkaOptions(src);
        *hash<auto> popts = checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, ctx + options);
        hash<auto> copts = popts + kopts;
        # before anything else is done with the options: they can name classes for the client to instantiate; a
        # class that the creator of the connection or of the parent provider chose, if it may load classes, is not
        # refused to the code that it was lent to, and the administrator's allowlist applies to every caller
        # (qore#5742, qore#8326)
        KafkaDataProviderBase::checkClientOptions(copts ?? {}, src, creator_options ? options : NOTHING,
            creator_options && creator_may_load_classes);
        KafkaDataProviderBase::configureAsyncApiOptionsIntern(copts, Priv::Token);
        removeAsyncApiOptions(\copts);
        # add default values automatically
        map copts{$1.key} = $1.value.default_value, ConstructorOptions.pairIterator(),
            exists $1.value.default_value && !copts.hasKey($1.key);
        # no client connects without the TLS or the login that its options are for (qore#9812)
        KafkaConnection::checkUnusedOptions(src, copts ?? {});
        KafkaProducerDataProvider::checkIdempotence(copts ?? {});
        # the client's errors can give the servers with their credentials, also in the Java exception; the masker
        # masks them as server URIs (qore#9331)
        prod = new Priv::KafkaProducerHolder(Priv::create_client(src, QoreKafkaProducer sub () {
            return new QoreKafkaProducer(copts ?? {});
        }, copts."bootstrap.servers"));
    }

    #! Refuses more requests in flight than the Kafka client allows for an idempotent producer
    /** A producer is idempotent unless its options say that it is not; up to version 3.9, the Kafka client made a
        producer with more requests in flight one that is not idempotent, and since version 4 it refuses it.  A value
        that is not a number is left to the client, which gives its own error.
    */
    private:internal static checkIdempotence(hash<auto> opts) {
        auto max = opts."max.in.flight.requests.per.connection";
        auto idempotent = opts."enable.idempotence";
        # the client accepts a boolean value or its name
        if (idempotent.typeCode() == NT_STRING) {
            idempotent = trim(idempotent).lwr() != "false";
        }
        if (max.toInt() > MaxIdempotentRequests && idempotent !== False) {
            throw "KAFKA-OPTION-ERROR", sprintf("the kafka option \"max.in.flight.requests.per.connection\" is %d, "
                "and an idempotent producer can have at most %d requests in flight; set the option "
                "\"enable.idempotence\" to false, or use at most %d", max.toInt(), MaxIdempotentRequests,
                MaxIdempotentRequests);
        }
    }

    string getName() {
        return "producer";
    }

    #! Returns data provider static info
    hash<DataProvider::DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Makes a request and returns the response
    /** @param req the request to serialize and make according to the request type
        @param request_options the request options; will be processed by validateRequestOptions()

        @return the response to the request
    */
    private auto doRequestImpl(auto req, *hash<auto> request_options) {
        @debug {
            LoggerWrapper::debug("KafkaProducerDataProvider::doRequestImpl() req: %y", req);
        }
        auto value = req.value;
        hash<auto> headers = req.headers ?? {};
        validateOutgoingMessage(\value, \headers);
        req.value = value;
        # the record's headers: a string value is sent as its UTF-8 bytes, a binary value as it is
        if (headers) {
            req.headers = headers;
        } else {
            remove req.headers;
        }
        return prod.sendMessage(req);
    }

    #! Returns the description of a successful request message, if any
    /** @return the request type for this provider

        @note only called if the provider supports the request / response API
    */
    private *AbstractDataProviderType getRequestTypeImpl() {
        return KafkaEventDataType;
    }

    #! Returns the description of a response message, if this object represents a response message
    /** @return the response type for this response message

        @note only called if the provider supports the request / response API
    */
    private *AbstractDataProviderType getResponseTypeImpl() {
        return KafkaMessageResponseType;
    }
}
}

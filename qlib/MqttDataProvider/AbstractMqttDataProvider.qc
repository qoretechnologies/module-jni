# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore MqttDataProvider module definition

/** AbstractMqttDataProvider.qc Copyright 2022 - 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the MqttDataProvider module
public namespace MqttDataProvider {
#! Abstract base class for MQTT data provider classes
/** The MQTT client and the connection options, with the credentials and key store passwords of the provider's creator,
    are \c private:internal members, which a subclass cannot read.

    Objects of this class cannot be serialized (\c SERIALIZATION-ERROR), as they hold the MQTT client and the connection
    options with the credentials of their creator; the members that hold them are \c transient (qore#7944).

    @note The credentials are protected from code restricted by parse options (such as \c PO_NO_FILESYSTEM or
    \c PO_NO_NETWORK) and from code that a restricting sandbox governs.  A sandbox that trusts the code with
    uncontrolled APIs (\c SandboxManager::setUncontrolledApiPolicy()) lets it read the internals of objects with the
    reflection module, so it is not a credential boundary
*/
public class AbstractMqttDataProvider inherits DataProvider::AbstractDataProvider {
    #! Refuses the serialization of the object (qore#7944)
    /** The object holds a connection or client authenticated with the credentials of its creator, or the options
        with them; the members that hold them are \c transient, so they are never serialized, and an object restored
        without them could not work, so serialization is refused; a data provider is created again instead

        @throw SERIALIZATION-ERROR always
    */
    private:internal *hash<auto> serializeMembers(*hash<auto> members) {
        throw "SERIALIZATION-ERROR", sprintf("a data provider of the %s module (class %y) cannot be serialized, as it "
            "holds a connection or client authenticated with the credentials of its creator; create a new data "
            "provider instead", "mqtt", self.className());
    }

    public {
        #! SSL option name mapping from Qore options to Paho Java client properties
        const SslOptionMap = {
            "ssl.keystore.location": "com.ibm.ssl.keyStore",
            "ssl.keystore.password": "com.ibm.ssl.keyStorePassword",
            "ssl.keystore.type": "com.ibm.ssl.keyStoreType",
            "ssl.truststore.location": "com.ibm.ssl.trustStore",
            "ssl.truststore.password": "com.ibm.ssl.trustStorePassword",
            "ssl.truststore.type": "com.ibm.ssl.trustStoreType",
            "ssl.protocol": "com.ibm.ssl.protocol",
            "ssl.cipher.suites": "com.ibm.ssl.enabledCipherSuites",
        };
    }

    private:internal {
        #! The MQTT client and its connection options, which the provider shares with its children and copies
        /** The client and the connection options hold the host's credentials and key store and trust store
            passwords, so subclasses, which restricted code can declare, use them only through the token-gated
            methods of this class (qore#7866); the client is disconnected when the last provider that shares it
            releases it (qore#7967)
        */
        transient *Priv::MqttSharedClient client;

        #! The registration of the provider's MQTT callback handler with the shared client, if its events are started
        /** private:internal: a subclass, which restricted code can declare, cannot remove the handler of another
            provider that shares the client, such as the host's (qore#7967)
        */
        transient *Priv::MqttHandlerRegistration mqtt_callback;

        # the subscription and the routing filter of the provider's events are private:internal: a subclass, which
        # code that the provider was lent to can declare, cannot subscribe the host's connection to a topic filter of
        # its choosing with the host's credentials, or change the subscription options (qore#7979)

        #! Subscription topic filter
        string topic;

        #! Subscription QoS
        int qos;

        #! No local subscription option (MQTT 5)
        bool no_local = False;

        #! Retain as published subscription option (MQTT 5)
        bool retain_as_published = False;

        #! Retain handling subscription option (MQTT 5)
        int retain_handling = 0;
    }

    private {
        #! Message payload format
        string message_format;

        #! Encoding for message_format "string"
        string encoding;
    }

    #! Creates the object without any arguments for child classes
    private constructor() {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(MqttDataProvider::AppName);
    }

    #! Creates the object from another object of the same class for child classes
    private constructor(AbstractMqttDataProvider prev) {
        # Java I/O that the sandbox does not control: sandboxed code is refused (qore#5632)
        DataProviderActionCatalog::checkSandboxAccess(MqttDataProvider::AppName);
        # the child shares the parent's client, which stays the parent's as well: a child that took it left the
        # parent without a client, so that it could not be used, and no further child could be created (qore#7967)
        client = prev.client;
        topic = prev.topic;
        qos = prev.qos;
        message_format = prev.message_format;
        encoding = prev.encoding;
        no_local = prev.no_local;
        retain_as_published = prev.retain_as_published;
        retain_handling = prev.retain_handling;
        if (prev.logger) {
            setLogger(prev.logger);
        }
    }

    #! Releases the client; it is disconnected when the last provider that shares it releases it (qore#7967)
    destructor() {
        releaseClient();
    }

    #! A copy shares the client of the original, but not its callback handler, which delivers the original's events
    /** Before, the copy's destructor disconnected and deleted the client that it shared with the original, so that
        the original could not be used any more (qore#7967)
    */
    copy() {
        remove mqtt_callback;
    }

    #! Releases this provider's share of the client, and removes the provider's callback handler from it (qore#7967)
    private:internal releaseClient() {
        # private:internal: a subclass, which restricted code can declare, cannot release the host's client
        if (!client) {
            return;
        }
        if (mqtt_callback) {
            client.unregisterHandler(remove mqtt_callback);
        }
        client.setReleaseLogger(logger);
        # not delete, which would destroy the client for the other providers that share it
        remove client;
    }

    #! Returns how the payload of a received message is decoded
    /** @return the \c message_format option: \c "json" or \c "yaml" (the payload is parsed; a payload that cannot
        be parsed is delivered as the binary it was received as), \c "string" (the payload is converted to a
        string in the \c encoding option) or \c "none" (the payload is delivered as binary)

        @since MqttDataProvider 3.0
    */
    string getMessageFormat() {
        return message_format;
    }

    #! Returns the MQTT client for the classes of this module (qore#7866)
    /** The token is a class of the module that code outside it cannot name or create, so only the module's own
        classes can call it; a subclass that other code declares cannot
    */
    final private *MqttClient getMqttClientIntern(Priv::CreatorOptions token) {
        # the token is checked by identity: other code can declare a class that the type check accepts (qore#7944)
        Priv::check_token(token);
        return client ? client.getClient() : NOTHING;
    }

    #! Returns the connection options of the MQTT client for the classes of this module (qore#7866)
    /** @see getMqttClientIntern()
    */
    final private *MqttConnectionOptions getMqttOptionsIntern(Priv::CreatorOptions token) {
        # the token is checked by identity: other code can declare a class that the type check accepts (qore#7944)
        Priv::check_token(token);
        return client ? client.getOptions() : NOTHING;
    }

    #! Connects the MQTT client unless it is connected, for the classes of this module (qore#7967)
    /** The providers that share the client can connect it at the same time; it is connected once

        @return @ref True if the client was connected by this call, @ref False if it was connected already

        @throw MQTT-CLIENT-ERROR the provider has released its client

        @see getMqttClientIntern()
    */
    final private bool connectMqttClientIntern(Priv::CreatorOptions token) {
        # the token is checked by identity: other code can declare a class that the type check accepts (qore#7944)
        Priv::check_token(token);
        return getSharedClient().connect();
    }

    #! Registers the provider's MQTT callback handler with the shared client, for the classes of this module
    /** The handlers of all providers that share the client are called: with the messages that match the provider's
        subscription topic filter, and with the other callbacks of the client (connected, disconnected) (qore#7967)

        @param handler the handler, called with the Java method and its arguments
        @param token a token of the module's code

        @throw MQTT-CLIENT-ERROR the provider has released its client

        @see getMqttClientIntern()
    */
    final private setMqttCallbackIntern(code handler, Priv::CreatorOptions token) {
        # the token is checked by identity: other code can declare a class that the type check accepts (qore#7944)
        Priv::check_token(token);
        Priv::MqttSharedClient c = getSharedClient();
        # the provider's earlier handler is not left on the client
        if (mqtt_callback) {
            c.unregisterHandler(remove mqtt_callback);
        }
        Priv::MqttHandlerRegistration reg(topic, handler);
        c.registerHandler(reg);
        mqtt_callback = reg;
    }

    #! Sets the subscription of the provider's events from its checked options, for the classes of this module
    /** @param copts the checked constructor options: \c subscription_topic, \c subscription_qos, \c no_local,
        \c retain_as_published and \c retain_handling
        @param token a token of the module's code

        The subscription is \c private:internal: a subclass, which code that the provider was lent to can declare,
        cannot change it (qore#7979)
    */
    final private setMqttSubscriptionIntern(hash<auto> copts, Priv::CreatorOptions token) {
        # the token is checked by identity: other code can declare a class that the type check accepts (qore#7944)
        Priv::check_token(token);
        topic = copts.subscription_topic;
        qos = copts.subscription_qos;
        no_local = copts.no_local ?? False;
        retain_as_published = copts.retain_as_published ?? False;
        retain_handling = copts.retain_handling ?? 0;
    }

    #! Subscribes the shared client to the provider's topic filter, for the classes of this module (qore#7979)
    /** @throw MQTT-CLIENT-ERROR the provider has released its client
    */
    final private subscribeMqttIntern(Priv::CreatorOptions token) {
        # the token is checked by identity: other code can declare a class that the type check accepts (qore#7944)
        Priv::check_token(token);
        MqttSubscription mqtt_sub(topic, qos);
        mqtt_sub.setNoLocal(no_local);
        mqtt_sub.setRetainAsPublished(retain_as_published);
        mqtt_sub.setRetainHandling(retain_handling);
        getSharedClient().getClient().subscribe((mqtt_sub,));
        debug("MQTT: Listening on topic: %y (no_local: %y, retain_as_published: %y, retain_handling: %d)",
            topic, no_local, retain_as_published, retain_handling);
    }

    #! Returns the shared client, or throws an exception if the provider has released it
    private:internal Priv::MqttSharedClient getSharedClient() {
        if (!client) {
            throw "MQTT-CLIENT-ERROR", sprintf("the %y data provider has no MQTT client: it was released when the "
                "provider stopped its events", getName());
        }
        return client;
    }

    #! Sets the MQTT client and its connection options for the classes of this module (qore#7866)
    /** @param cinfo the hash that getClient() returns
        @param token a token of the module's code

        @see getMqttClientIntern()
    */
    final private setMqttClientIntern(hash<auto> cinfo, Priv::CreatorOptions token) {
        # the token is checked by identity: other code can declare a class that the type check accepts (qore#7944)
        Priv::check_token(token);
        # an earlier client of the provider is released, not deleted, as other providers can share it (qore#7967)
        releaseClient();
        client = new Priv::MqttSharedClient(cinfo.client, cinfo.opts);
    }

    #! Releases the provider's share of the MQTT client for the classes of this module (qore#7866)
    /** The provider's callback is removed from the client, and the client is disconnected if no other provider
        shares it (qore#7967)

        @see getMqttClientIntern()
    */
    final private clearMqttClientIntern(Priv::CreatorOptions token) {
        # the token is checked by identity: other code can declare a class that the type check accepts (qore#7944)
        Priv::check_token(token);
        releaseClient();
    }

    #! The options that name local files that the client reads
    const FileOptions = ("ssl.keystore.location", "ssl.truststore.location");

    #! Refuses options that name local files to calling code that is restricted from the file system (qore#7811)
    /** The Java client reads the keystore and truststore files, and the module's code runs with its own %Program's
        options, so the restrictions of the calling code are checked here, also those of the code that a lent
        object was lent to (@ref Qore::SandboxManager::isLentToRestricted() "SandboxManager::isLentToRestricted()");
        the data providers and clients of a connection take the options of its creator without the check

        @throw PERMISSION-DENIED the calling code is restricted from the \c FILESYSTEM functional domain, and the
        options name a keystore or truststore file
    */
    static checkFileOptions(*hash<auto> copts) {
        *list<string> names = map $1, FileOptions, exists copts{$1};
        if (names && SandboxManager::isLentToRestricted(DOM_FILESYSTEM)) {
            throw "PERMISSION-DENIED", sprintf("the calling code may not use the mqtt option(s) %y, which name local "
                "files, as it is restricted from the FILESYSTEM functional domain", names);
        }
    }

    #! Returns a client for the given options
    /** @throw PERMISSION-DENIED the calling code is restricted from the \c FILESYSTEM functional domain, and the
        options name a keystore or truststore file
    */
    static hash<auto> getClient(hash<auto> copts, *LoggerInterface logger) {
        # the options of the calling code (qore#7811)
        AbstractMqttDataProvider::checkFileOptions(copts);
        return AbstractMqttDataProvider::getClientIntern(copts, logger);
    }

    #! Returns a client for the options of a connection's creator (qore#7811)
    /** For the module's connections: the members and runtime options of a connection are confined for code that the
        host lent it to (ConnectionProvider's getLentTargetSource())
    */
    static hash<auto> getClient(hash<auto> copts, *LoggerInterface logger, Priv::CreatorOptions token) {
        # the token is checked by identity: other code can declare a class that the type check accepts (qore#7944)
        Priv::check_token(token);
        return AbstractMqttDataProvider::getClientIntern(copts, logger);
    }

    #! Returns a client for the given options, which are checked or are the options of a connection's creator
    static private:internal hash<auto> getClientIntern(hash<auto> copts, *LoggerInterface logger) {
        # private:internal: a subclass, which code restricted from the file system can declare, cannot call it
        # (qore#7811)
        @debug {
            if (logger) {
                logger.debug("AbstractMqttDataProvider::getClient() url: %y client_id: %y", copts.url,
                    copts.client_id);
            }
        }
        # create the client object
        MemoryPersistence persistence();
        MqttClient client = new MqttClient(copts.url, copts.client_id, persistence);

        # set connection options
        MqttConnectionOptions opts();
        opts.setConnectionTimeout(copts.connect_timeout);
        opts.setKeepAliveInterval(copts.keep_alive_interval);
        opts.setCleanStart(copts.clean_start);

        if (exists copts.receive_maximum) {
            opts.setReceiveMaximum(copts.receive_maximum);
        }
        if (exists copts.session_expiry_interval) {
            opts.setSessionExpiryInterval(int(copts.session_expiry_interval));
        }
        if (exists copts.auto_reconnect) {
            opts.setAutomaticReconnect(copts.auto_reconnect);
        }
        if (exists copts.max_reconnect_delay) {
            opts.setMaxReconnectDelay(copts.max_reconnect_delay);
        }
        if (exists copts.username) {
            opts.setUserName(copts.username);
        }
        if (exists copts.password) {
            opts.setPassword(binary(copts.password));
        }

        if (exists copts.maximum_packet_size) {
            opts.setMaximumPacketSize(int(copts.maximum_packet_size));
        }
        if (exists copts.topic_alias_maximum) {
            opts.setTopicAliasMaximum(int(copts.topic_alias_maximum));
        }
        if (exists copts.server_uris) {
            opts.setServerURIs(copts.server_uris);
        }
        if (exists copts.request_response_info) {
            opts.setRequestResponseInfo(boolean(copts.request_response_info));
        }
        if (exists copts.request_problem_info) {
            opts.setRequestProblemInfo(boolean(copts.request_problem_info));
        }
        if (copts.connect_user_properties) {
            ArrayList up_list();
            map up_list.add(new UserProperty($1.key, $1.value)),
                copts.connect_user_properties.pairIterator();
            opts.setUserProperties(up_list);
        }
        if (exists copts.auth_method) {
            opts.setAuthMethod(copts.auth_method);
        }
        if (exists copts.auth_data) {
            opts.setAuthData(binary(copts.auth_data));
        }

        # Will message (Last Will and Testament)
        if (exists copts.will_topic) {
            # serialize non-string/binary payloads as JSON
            auto will_payload = copts.will_payload;
            if (exists will_payload) {
                int pt = will_payload.typeCode();
                if (pt != NT_STRING && pt != NT_BINARY) {
%ifndef NoJson
                    will_payload = make_json(will_payload);
%else
                    throw "WILL-SERIALIZATION-ERROR", sprintf("cannot serialize will payload of type %y to "
                        "JSON without the json module", will_payload.fullType());
%endif
                }
            }
            MqttMessage will_msg(binary(will_payload ?? ""));
            will_msg.setQos(copts.will_qos ?? 0);
            will_msg.setRetained(copts.will_retained ?? False);

            # set MQTT 5 will properties if any are provided
            if (copts.will_content_type || exists copts.will_message_expiry_interval
                    || exists copts.will_delay_interval || copts.will_user_properties) {
                MqttProperties will_props();
                if (copts.will_content_type) {
                    will_props.setContentType(copts.will_content_type);
                }
                if (exists copts.will_message_expiry_interval) {
                    will_props.setMessageExpiryInterval(int(copts.will_message_expiry_interval));
                }
                if (exists copts.will_delay_interval) {
                    will_props.setWillDelayInterval(int(copts.will_delay_interval));
                }
                if (copts.will_user_properties) {
                    ArrayList up_list();
                    map up_list.add(new UserProperty($1.key, $1.value)),
                        copts.will_user_properties.pairIterator();
                    will_props.setUserProperties(up_list);
                }
                will_msg.setProperties(will_props);
            }
            opts.setWill(copts.will_topic, will_msg);
        }

        # SSL/TLS configuration
        {
            bool has_ssl;
            foreach hash<auto> entry in (SslOptionMap.pairIterator()) {
                if (exists copts{entry.key}) {
                    has_ssl = True;
                    break;
                }
            }
            if (has_ssl) {
                Properties ssl_props();
                foreach hash<auto> entry in (SslOptionMap.pairIterator()) {
                    if (exists copts{entry.key}) {
                        ssl_props.setProperty(entry.value, string(copts{entry.key}));
                    }
                }
                opts.setSSLProperties(ssl_props);
            }
        }

        return {
            "client": client,
            "opts": opts,
        };
    }
}
}

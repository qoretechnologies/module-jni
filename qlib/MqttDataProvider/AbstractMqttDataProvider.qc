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

    @note The credentials are protected from code that a restricting sandbox governs.  The reflection module lets
    code that is restricted only by parse options (such as \c PO_NO_FILESYSTEM) read the internals of objects, and a
    sandbox that trusts the code with uncontrolled APIs (\c SandboxManager::setUncontrolledApiPolicy()) does so,
    too, so neither of them is a credential boundary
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

        #! Serializes the changes of the provider's client share and handler registration; taken before the locks of
        #! the shared client
        transient Mutex cb_lck();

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
        # the child inherits the parent's logger as it is: assigned directly, as setLogger() refuses code that acts for
        # sandboxed code to change the logger of an object that its sandbox did not create, and a child that host code
        # creates in a call that sandboxed code makes on a lent provider is the host's; the shared client already has
        # the parent's logger for its release (qore#7967)
        logger = prev.logger;
    }

    private:internal {
        #! The unique hash of the object that holds the share of the client and the callback handler
        /** Copied with the other members, and set for a deserialized object: a copy, also one whose copy() was refused
            or ended by a limit before it started, is not this object, and its destructor leaves what the original holds
        */
        transient string owner = self.uniqueHash();
    }

    #! Releases the client; it is disconnected when the last provider that shares it releases it (qore#7967)
    destructor() {
        if (owner != self.uniqueHash()) {
            return;
        }
        releaseClient();
    }

    #! A copy shares the client of the original, but not its callback handler, which delivers the original's events
    /** Before, the copy's destructor disconnected and deleted the client that it shared with the original, so that
        the original could not be used any more (qore#7967)
    */
    copy() {
        remove mqtt_callback;
        # the copy has a lock of its own
        cb_lck = new Mutex();
        # last: from here on, the destructor releases what the copy holds itself
        owner = self.uniqueHash();
    }

    #! Sets the logger; it also logs the disconnect of the shared client, if this provider releases it last
    setLogger(*LoggerInterface logger) {
        LoggerWrapper::setLogger(logger);
        *Priv::MqttSharedClient c = client;
        if (c) {
            c.setReleaseLogger(logger);
        }
    }

    #! Returns @ref True if the topic matches the MQTT subscription topic filter
    /** The topic filter rules of MQTT 5 (4.7): \c + matches one level, also an empty one, \c # matches the remaining
        levels and the parent level, and neither matches a topic that starts with \c $ at the first level; a malformed
        filter matches no topic.  A shared subscription filter (<tt>$share/</tt><em>group</em><tt>/</tt><em>filter</em>,
        and the <tt>$queue/</tt> and <tt>$exclusive/</tt> prefixes of some brokers) matches the topics of its
        filter.  Paho's \c MqttTopicValidator.isMatched() does not match an empty level with \c +, so it is not used

        @param filter the subscription topic filter
        @param msg_topic the topic of a message

        @return @ref True if the topic matches the filter

        @since MqttDataProvider 3.0
    */
    static bool topicFilterMatches(string filter, string msg_topic) {
        if (filter.equalPartial("$share/")) {
            *string f = (filter =~ x/^\$share\/[^\/]+\/(.*)$/)[0];
            if (!exists f) {
                return False;
            }
            filter = f;
        } else if (filter.equalPartial("$queue/")) {
            filter = filter.substr(7);
        } else if (filter.equalPartial("$exclusive/")) {
            filter = filter.substr(11);
        }
        list<string> f = AbstractMqttDataProvider::getTopicLevels(filter);
        # a malformed filter, which the broker refuses, matches no topic: "#" only as the last level, and a wildcard
        # only as a whole level (4.7.1)
        foreach string level in (f) {
            if ((level == "#" && $# != (f.size() - 1))
                    || (level != "#" && level != "+" && (level.find("#") >= 0 || level.find("+") >= 0))) {
                return False;
            }
        }
        if (!filter.val()) {
            return False;
        }
        list<string> t = AbstractMqttDataProvider::getTopicLevels(msg_topic);
        # wildcards at the first level do not match topics that start with $ (4.7.2)
        if (msg_topic.equalPartial("$") && (f[0] == "+" || f[0] == "#")) {
            return False;
        }
        for (int i = 0; i < f.size(); ++i) {
            if (f[i] == "#") {
                return True;
            }
            if (i >= t.size()) {
                return False;
            }
            if (f[i] != "+" && f[i] != t[i]) {
                return False;
            }
        }
        return f.size() == t.size();
    }

    #! Returns the levels of a topic or topic filter, also the empty ones
    private static list<string> getTopicLevels(string str) {
        list<string> levels = ();
        int start = 0;
        while (True) {
            int i = str.find("/", start);
            if (i < 0) {
                levels += str.substr(start) ?? "";
                break;
            }
            levels += str.substr(start, i - start) ?? "";
            start = i + 1;
        }
        return levels;
    }

    #! Releases this provider's share of the client, and removes the provider's callback handler from it (qore#7967)
    private:internal releaseClient() {
        # private:internal: a subclass, which restricted code can declare, cannot release the host's client
        *Priv::MqttSharedClient c;
        # the share is also released if the thread was cancelled or a limit of its sandbox has expired, when a lock
        # cannot be taken otherwise: that is delivered afterwards.  The share itself ends at the end of this method
        # and not here, as the client's destructor calls the logger, which is code from outside this module
        defer_thread_cancel(sub () {
            *Priv::MqttHandlerRegistration reg;
            {
                cb_lck.lock();
                on_exit cb_lck.unlock();
                # not delete, which would destroy the client for the other providers that share it
                c = remove client;
                reg = remove mqtt_callback;
            }
            if (!c) {
                return;
            }
            # without the lock: the release of the last share disconnects the client, which waits for the broker, and
            # a handler on the client's callback thread can stop the provider's events (qore#7967)
            if (reg) {
                c.unregisterHandler(reg);
            }
            c.setReleaseLogger(logger);
        });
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

        The caller does not hold a share of the client: if the provider's events are stopped meanwhile, which
        releases the provider's share, the client can be disconnected and deleted while the caller uses it; the
        module's own classes connect and publish with connectMqttClientIntern() and publishMqttIntern() instead, which
        hold the share (qore#8306)
    */
    final private *MqttClient getMqttClientIntern(Priv::CreatorOptions token) {
        # the token is checked by identity: other code can declare a class that the type check accepts (qore#7944)
        Priv::check_token(token);
        # the member is read once: a stop of the provider's events on another thread can clear it (qore#8306)
        *Priv::MqttSharedClient c = client;
        return c ? c.getClient() : NOTHING;
    }

    #! Returns @ref True if the provider has its MQTT client, for the classes of this module (qore#8306)
    /** @param token a token of the module's code

        @return @ref False if the provider released its client: it stopped its events
    */
    final private bool hasMqttClientIntern(Priv::CreatorOptions token) {
        # the token is checked by identity: other code can declare a class that the type check accepts (qore#7944)
        Priv::check_token(token);
        return exists client;
    }

    #! Returns the connection options of the MQTT client for the classes of this module (qore#7866)
    /** @see getMqttClientIntern()
    */
    final private *MqttConnectionOptions getMqttOptionsIntern(Priv::CreatorOptions token) {
        # the token is checked by identity: other code can declare a class that the type check accepts (qore#7944)
        Priv::check_token(token);
        # the member is read once: a stop of the provider's events on another thread can clear it (qore#8306)
        *Priv::MqttSharedClient c = client;
        return c ? c.getOptions() : NOTHING;
    }

    #! Connects the MQTT client unless it is connected, for the classes of this module (qore#7967)
    /** The providers that share the client can connect it at the same time; it is connected once

        @return @ref True if the client was connected by this call, @ref False if it was connected already

        @throw MQTT-CLIENT-ERROR the provider has released its client
        @throw MQTT-CONNECT-REFUSED the connect cannot start now, and can be made again later: with
        \c auto_reconnect, the reconnect aborts a connect or Paho's connect thread of an aborted connect is still
        alive (see @ref mqttdataprovider_connect_refused)

        @see getMqttClientIntern()
    */
    final private bool connectMqttClientIntern(Priv::CreatorOptions token) {
        # the token is checked by identity: other code can declare a class that the type check accepts (qore#7944)
        Priv::check_token(token);
        # the provider's share of the client is held until the connect is logged: the provider's events can be
        # stopped meanwhile (ex: by an observer of the connected event, on the client's callback thread), which
        # releases the provider's share; the client is disconnected when the share held here is released, if it is
        # the last one (qore#8306)
        *Priv::MqttSharedClient c = getSharedClient();
        on_exit releaseSendShare(\c);
        if (!c.connect()) {
            return False;
        }
        debug("MQTT: Connected to server %y", Priv::ConnectionUrlMasker::maskUrl(c.getClient().getServerURI()));
        return True;
    }

    #! Publishes a message with the provider's MQTT client, for the classes of this module (qore#8306)
    /** @param topic the topic
        @param msg the message
        @param token a token of the module's code

        The provider's share of the client is held during the publish: if the provider's events are stopped
        meanwhile, the publish is completed, and the client is disconnected when the publish is done, if no other
        provider shares it; an error of that disconnect is logged, not raised

        @throw MQTT-CLIENT-ERROR the provider has released its client: it stopped its events
    */
    final private publishMqttIntern(string topic, MqttMessage msg, Priv::CreatorOptions token) {
        # the token is checked by identity: other code can declare a class that the type check accepts (qore#7944)
        Priv::check_token(token);
        *Priv::MqttSharedClient c = getSharedClient();
        on_exit releaseSendShare(\c);
        c.getClient().publish(topic, msg);
    }

    #! Publishes a message with the provider's MQTT client, for the classes of this module (qore#8306)
    /** @param topic the topic
        @param payload the payload
        @param qos the MQTT quality of service
        @param retained if the broker retains the message
        @param token a token of the module's code

        The provider's share of the client is held during the publish: if the provider's events are stopped
        meanwhile, the publish is completed, and the client is disconnected when the publish is done, if no other
        provider shares it; an error of that disconnect is logged, not raised

        @throw MQTT-CLIENT-ERROR the provider has released its client: it stopped its events
    */
    final private publishMqttIntern(string topic, binary payload, int qos, bool retained,
            Priv::CreatorOptions token) {
        # the token is checked by identity: other code can declare a class that the type check accepts (qore#7944)
        Priv::check_token(token);
        *Priv::MqttSharedClient c = getSharedClient();
        on_exit releaseSendShare(\c);
        c.getClient().publish(topic, payload, qos, retained);
    }

    #! Registers the provider's MQTT callback handler with the shared client, for the classes of this module
    /** The handlers of all providers that share the client are called: with the messages that match the provider's
        subscription topic filter, and with the other callbacks of the client (connected, disconnected) (qore#7967)

        @param handler the handler, called with the Java method and its arguments
        @param token a token of the module's code
        @param error_handler reports an error of the client's callback that the handler did not raise, such as an
        error of the acknowledgment of a message with the \c manual_acks option (qore#6398); called with the error
        message

        @throw MQTT-CLIENT-ERROR the provider has released its client

        @see getMqttClientIntern()
    */
    final private setMqttCallbackIntern(code handler, Priv::CreatorOptions token, *code error_handler) {
        # the token is checked by identity: other code can declare a class that the type check accepts (qore#7944)
        Priv::check_token(token);
        Priv::MqttHandlerRegistration reg(topic, handler, error_handler);
        # concurrent starts of the provider leave one registration
        cb_lck.lock();
        on_exit cb_lck.unlock();
        Priv::MqttSharedClient c = getSharedClient();
        # the provider's earlier handler is replaced in one step of the dispatcher, so that an event is given to one
        # of them, never both; no network call is made
        # the provider holds the new registration before it is registered, so that an exception after the
        # dispatcher registered it does not leave a registration that the provider cannot remove
        *Priv::MqttHandlerRegistration old = remove mqtt_callback;
        mqtt_callback = reg;
        c.registerHandler(reg, old);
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
    /** The connection is subscribed to a topic filter once for the providers that share it, so that the broker sends
        the filter's retained messages once: a provider that starts its events when another one that shares the
        connection has subscribed the filter already receives the messages that arrive from then on (qore#7967)

        @throw MQTT-CLIENT-ERROR the provider has released its client, or its callback handler is not registered
    */
    final private subscribeMqttIntern(Priv::CreatorOptions token) {
        # the token is checked by identity: other code can declare a class that the type check accepts (qore#7944)
        Priv::check_token(token);
        Priv::MqttSharedClient c;
        Priv::MqttHandlerRegistration reg;
        {
            cb_lck.lock();
            on_exit cb_lck.unlock();
            # the provider's events were stopped while they were started (ex: an observer on the client's callback
            # thread stopped them when it received a message of the connection's subscription): nothing to subscribe
            if (!client || !mqtt_callback) {
                debug("MQTT: the events were stopped before the subscription to topic %y", topic);
                return;
            }
            c = client;
            reg = mqtt_callback;
        }
        MqttSubscription mqtt_sub(topic, qos);
        mqtt_sub.setNoLocal(no_local);
        mqtt_sub.setRetainAsPublished(retain_as_published);
        mqtt_sub.setRetainHandling(retain_handling);
        # without the lock: the subscribe waits for the broker, whose acknowledgement the client's receiver thread
        # reads only while the callback thread takes the messages, and a handler there can stop the provider's events
        switch (c.subscribe(reg, mqtt_sub)) {
            case "subscribe":
                debug("MQTT: Listening on topic: %y (no_local: %y, retain_as_published: %y, retain_handling: %d)",
                    topic, no_local, retain_as_published, retain_handling);
                break;
            case "subscribed":
                debug("MQTT: Listening on topic: %y, which the shared connection has subscribed already", topic);
                break;
            case "pending":
                debug("MQTT: Listening on topic: %y, which another provider that shares the connection is "
                    "subscribing", topic);
                break;
        }
    }

    #! Releases the share of the client that a connect or a publish held (qore#8306)
    /** If the provider's events were stopped meanwhile, the share is the last one, and the client is disconnected
        here: an error of the disconnect is logged, not raised, as the connect or the publish was done
    */
    private:internal releaseSendShare(reference<*Priv::MqttSharedClient> c) {
        try {
            remove c;
        } catch (hash<ExceptionInfo> ex) {
            LoggerWrapper::error("MQTT: Error disconnecting the client, whose last share a send released after the "
                "provider's events were stopped: %s: %s", ex.err, ex.desc);
        }
    }

    #! Returns the shared client, or throws an exception if the provider has released it
    private:internal Priv::MqttSharedClient getSharedClient() {
        # the member is read once: a stop of the provider's events on another thread can clear it (qore#8306)
        *Priv::MqttSharedClient c = client;
        if (!c) {
            throw "MQTT-CLIENT-ERROR", sprintf("the %y data provider has no MQTT client: it was released when the "
                "provider stopped its events", getName());
        }
        return c;
    }

    #! Sets the MQTT client and its connection options for the classes of this module (qore#7866)
    /** @param cinfo the hash that getClient() returns
        @param token a token of the module's code
        @param manual_acks if the client acknowledges a QoS 1 message when the handlers that were given it accepted
        it (the \c manual_acks option, qore#6398)

        @see getMqttClientIntern()
    */
    final private setMqttClientIntern(hash<auto> cinfo, Priv::CreatorOptions token, bool manual_acks = False) {
        # the token is checked by identity: other code can declare a class that the type check accepts (qore#7944)
        Priv::check_token(token);
        # an earlier client of the provider is released, not deleted, as other providers can share it (qore#7967)
        releaseClient();
        Priv::MqttSharedClient c(cinfo.client, cinfo.opts, manual_acks);
        # the provider's logger logs the errors of the client's automatic reconnect that no error handler receives
        c.setReleaseLogger(logger);
        client = c;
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
    /** @throw APP-SANDBOX-ACCESS-DENIED the calling code is sandboxed
        @throw PERMISSION-DENIED the calling code is restricted from the \c FILESYSTEM functional domain, and the
        options name a keystore or truststore file
    */
    static hash<auto> getClient(hash<auto> copts, *LoggerInterface logger) {
        # Java I/O that the sandbox does not control: sandboxed code is refused
        DataProviderActionCatalog::checkSandboxAccess(MqttDataProvider::AppName);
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
                # the credentials of the URL are masked, also of one without a scheme (qore#9331)
                logger.debug("AbstractMqttDataProvider::getClient() url: %y client_id: %y",
                    exists copts.url ? Priv::ConnectionUrlMasker::maskServerUri(copts.url, MqttClientSchemes) : NOTHING,
                    copts.client_id);
            }
        }
        # create the client object
        MemoryPersistence persistence();
        # the client's errors give the URL with its credentials (as when it refuses the URL, also one without a scheme)
        # (qore#9331)
        MqttClient client = Priv::ConnectionUrlMasker::callServer(MqttClient sub () {
            return new MqttClient(copts.url, copts.client_id, persistence);
        }, copts.url, MqttClientSchemes);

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
            # the client's errors give the URI that it refuses with its credentials, so the URIs are masked in them
            # (qore#9331)
            Priv::ConnectionUrlMasker::callServer(sub () { opts.setServerURIs(copts.server_uris); },
                copts.server_uris, MqttClientSchemes);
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

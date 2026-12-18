# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore MqttDataProvider module definition

/** MqttSharedClient.qc Copyright 2026 Qore Technologies, s.r.o.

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

# the namespace is not exported: code outside the module cannot name the classes
namespace Priv {
#! The registration of a provider's callback handler with a shared MQTT client (qore#7967)
/** The object identifies the registration: only the provider that holds it, in a \c private:internal member, can
    remove the handler
*/
class MqttHandlerRegistration {
    private:internal {
        #! The subscription topic filter of the provider
        string topic;

        #! The handler, called with the Java method of the callback and its arguments
        code handler;

        #! Reports an error of the client's callback that the handler did not raise; called with the error message
        *code error_handler;

        #! If the handler is registered; cleared when it is removed, so that a dispatch that began before that does
        #! not call it any more
        bool active = True;

        #! If the provider's subscription is counted in the connection's subscriptions
        bool subscribed = False;
    }

    #! Creates the registration
    /** @param topic the subscription topic filter of the provider
        @param handler the handler, called with the Java method of the callback and its arguments
        @param error_handler reports an error of the client's callback that the handler did not raise, such as an
        error of the acknowledgment of a message that the handler accepted; called with the error message
    */
    constructor(string topic, code handler, *code error_handler) {
        self.topic = topic;
        self.handler = handler;
        self.error_handler = error_handler;
    }

    #! Returns the subscription topic filter of the provider
    string getTopic() {
        return topic;
    }

    #! Calls the handler unless it was removed
    /** @return @ref True if the handler was called, @ref False if it was removed
    */
    bool call(Method method, *list<auto> args) {
        if (!active) {
            return False;
        }
        handler(method, args);
        return True;
    }

    #! Reports an error of the client's callback that the handler did not raise, if the provider gave a handler for
    #! it
    reportError(string msg) {
        if (error_handler) {
            error_handler(msg);
        }
    }

    #! Marks the handler removed
    deactivate() {
        active = False;
    }

    #! Returns @ref True if the provider's subscription is counted in the connection's subscriptions
    bool isSubscribed() {
        return subscribed;
    }

    #! Sets if the provider's subscription is counted in the connection's subscriptions
    setSubscribed(bool subscribed) {
        self.subscribed = subscribed;
    }

    #! Returns @ref True if a message on the given topic matches the provider's subscription topic filter
    bool matches(string msg_topic) {
        return AbstractMqttDataProvider::topicFilterMatches(topic, msg_topic);
    }
}

#! Calls the callback handlers of the providers that share an MQTT client, and counts their subscriptions (qore#7967)
/** The Paho client has one callback, which calls this object: each message is given to the handlers whose
    subscription topic filter it matches, and the client's other callbacks (connected, disconnected) to all handlers,
    so that the providers that share a client receive the events of the connection, and one that is released does
    not take the events of the others with it.

    The connection is subscribed to a topic filter once for all the providers that share it: a subscribe that
    another provider repeated would make the broker send the retained messages of the filter again, which all the
    providers would receive.  A subscription is recorded for the connection that made it: when the client connects
    again with a session that starts clean, the next provider that starts its events subscribes the filter again,
    for all of them.  A subscription is not removed when a provider stops its events: the providers that share a
    connection have the same topic filter (qore#7979), and it ends with the connection, or as a disconnect leaves
    it in a session that does not start clean.

    No lock is held during a network round trip (a subscribe or connect): its acknowledgement is read by the
    client's receiver thread, which waits for the callback thread when the callback's queue is full, and a handler on
    the callback thread can stop or start the events of a provider.

    It is a separate object from the shared client, so that the client's callback does not keep the shared client
    alive.
*/
class MqttCallbackDispatcher {
    #! Creates the dispatcher
    /** @param manual_client the client, if it acknowledges messages manually (the \c manual_acks option): the
        dispatcher acknowledges a QoS 1 message when all the handlers that were given it accepted it (qore#6398)
    */
    constructor(*MqttClient manual_client) {
        if (manual_client) {
            ack_client = new WeakReference(manual_client);
        }
    }

    private:internal {
        #! The client whose messages the dispatcher acknowledges, with the \c manual_acks option (qore#6398)
        /** A weak reference: the client owns the Java callback that calls this dispatcher, so a strong reference
            would make a cycle of global references that keeps the client alive
        */
        *WeakReference ack_client;

        #! The registered handlers: the registration's unique hash -> the registration
        hash<string, MqttHandlerRegistration> handlers;

        #! The subscriptions of the topic filters: filter -> {gen, epoch, pending, claim}
        /** - \c gen: the session generation that the subscription was made in
            - \c epoch: the connection epoch of the claim
            - \c pending: @ref True while a provider subscribes the connection to the filter
            - \c claim: the number of the claim of a pending subscribe
        */
        hash<string, hash<auto>> filters;

        #! The session generation; increased when the client connects with a session that has no subscriptions
        int gen = 0;

        #! The connection epoch; increased when the connection can have changed: before a connect, when the
        #! connection is lost (the disconnected callback), and on an automatic reconnect
        int epoch = 0;

        #! The epoch in which the connection was last known to be live: a connect, an automatic reconnect, or a
        #! subscribe that succeeded with no change of the epoch since its claim
        /** While it differs from \c epoch, the subscription of a filter is made again: the client can have
            reconnected automatically before the connected callback is dispatched, and a late disconnected callback is
            cleared by the next subscribe that succeeds
        */
        int live_epoch = 0;

        #! The number of subscribe claims, which identifies the claim of a pending subscribe
        int claims = 0;

        #! A test hook, called when a handler registration is done, without the dispatcher's lock
        /** Not an API: only trusted code can set it, with the reflection module (test/MqttDataProvider.qtest uses it
            to send an event while a handler is replaced).  The registering provider's lock is held, so the hook must
            not start or stop that provider's events
        */
        *code registration_hook;

        #! Serializes the changes of the handlers and the subscriptions; held for no call out of this object
        Mutex lck();
    }

    #! Registers a handler, and removes the provider's earlier handler in the same step
    /** @param reg the handler
        @param old the provider's earlier handler, if any: it is removed under the same lock, so that a dispatch
        calls one of them, never both (qore#7967)
    */
    register(MqttHandlerRegistration reg, *MqttHandlerRegistration old) {
        {
            lck.lock();
            on_exit lck.unlock();
            if (old) {
                old.deactivate();
                remove handlers{old.uniqueHash()};
                old.setSubscribed(False);
            }
            handlers{reg.uniqueHash()} = reg;
        }
        if (registration_hook) {
            registration_hook();
        }
    }

    #! Records that a provider connects the client: the connection changes
    /** @return the new connection epoch, for connected()
    */
    int connecting() {
        lck.lock();
        on_exit lck.unlock();
        return ++epoch;
    }

    #! Records a connect of the client
    /** @param session_present if the broker resumed a session, which keeps its subscriptions; if not, the session
        generation is increased, so that the next provider that starts its events subscribes again
        @param conn_epoch the epoch that connecting() returned: the connection is recorded as live only if the epoch
        has not changed since, as a loss or an automatic reconnect of the new connection can have been dispatched
        before this call
    */
    connected(bool session_present, int conn_epoch) {
        lck.lock();
        on_exit lck.unlock();
        if (!session_present) {
            ++gen;
        }
        if (epoch == conn_epoch) {
            live_epoch = epoch;
        }
    }

    #! Claims the subscription of a registered handler's filter
    /** @return a hash with the following keys:
        - \c action: \c "subscribe": the caller subscribes the connection to the filter, and then calls subscribed();
          \c "subscribed": the connection has the subscription; \c "pending": another provider is subscribing the
          connection to it in the same connection epoch; \c "none": the handler was removed, or has claimed already
        - \c gen, \c epoch and \c claim: for subscribed()
    */
    hash<auto> claimSubscription(MqttHandlerRegistration reg) {
        lck.lock();
        on_exit lck.unlock();
        hash<auto> rv = {"gen": gen, "epoch": epoch};
        if (!handlers{reg.uniqueHash()} || reg.isSubscribed()) {
            return rv + {"action": "none"};
        }
        reg.setSubscribed(True);
        string topic = reg.getTopic();
        *hash<auto> f = filters{topic};
        # a pending subscribe counts for a claim in the same connection epoch, also while the connection is not known
        # to be live, so that the providers that start their events then subscribe once
        if (f.pending && f.epoch == epoch) {
            return rv + {"action": "pending"};
        }
        # a made subscription counts for the same session on a connection that is known to be live
        if (f && !f.pending && f.gen == gen && live_epoch == epoch) {
            return rv + {"action": "subscribed"};
        }
        # the caller takes over the subscription; the result of a pending subscribe of an earlier connection epoch is
        # ignored
        filters{topic} = {
            "gen": gen,
            "epoch": epoch,
            "pending": True,
            "claim": ++claims,
        };
        return rv + {"action": "subscribe", "claim": claims};
    }

    #! Records the result of a subscribe that claimSubscription() gave to the caller
    /** @param reg the registration
        @param claim the hash that claimSubscription() returned
        @param ok @ref True if the subscribe succeeded; if not, the claims of the filter's handlers, also of those
        that joined the pending subscribe, are removed, so that the next provider that starts its events subscribes
        the filter again

        @return a hash with the following keys:
        - \c joined: the number of other handlers that joined the failed subscribe, which have no subscription now
        - \c taken_over: @ref True if another provider took the subscription over in the meantime, in a newer
          connection epoch: the result is ignored, and the handler is covered by that provider's subscribe
    */
    hash<auto> subscribed(MqttHandlerRegistration reg, hash<auto> claim, bool ok) {
        lck.lock();
        on_exit lck.unlock();
        string topic = reg.getTopic();
        if (filters{topic}.claim != claim.claim) {
            # taken over, or failed after it was taken over: the handler stays claimed, as the taker's subscribe
            # covers it (and clears it if it fails)
            return {"joined": 0, "taken_over": exists filters{topic}};
        }
        if (ok) {
            filters{topic} = {
                "gen": claim.gen,
                "epoch": claim.epoch,
                "pending": False,
            };
            # no change of the connection since the claim: it was live when the subscribe succeeded
            if (epoch == claim.epoch) {
                live_epoch = epoch;
            }
            return {"joined": 0, "taken_over": False};
        }
        remove filters{topic};
        reg.setSubscribed(False);
        int joined = 0;
        foreach MqttHandlerRegistration other in (handlers.iterator()) {
            if (other !== reg && other.getTopic() == topic && other.isSubscribed()) {
                other.setSubscribed(False);
                ++joined;
            }
        }
        return {"joined": joined, "taken_over": False};
    }

    #! Removes a handler; the subscription of its filter stays on the connection
    unregister(MqttHandlerRegistration reg) {
        lck.lock();
        on_exit lck.unlock();
        reg.deactivate();
        remove handlers{reg.uniqueHash()};
        reg.setSubscribed(False);
    }

    #! The callback of the Paho client: calls the handlers
    /** A handler that is removed while a dispatch runs is not called any more; one that a dispatch is calling when
        it is removed completes that call

        With the \c manual_acks option, a QoS 1 message is acknowledged when at least one active handler was given it
        and none raised an error (qore#6398): a message that a handler refused, or that no active handler matched, is
        not acknowledged, and the broker sends it again when the client reconnects with the session.  A QoS 2
        message is acknowledged by Paho itself: it sends PUBREC when the message arrives, before the handlers are
        called, and PUBCOMP when the broker sends PUBREL; Paho's messageArrivedComplete() would send another PUBCOMP
        for it, without a PUBREL.
    */
    dispatch(Method method, *list<auto> args) {
        string name = method.getName();
        list<MqttHandlerRegistration> regs;
        {
            lck.lock();
            on_exit lck.unlock();
            # the connection was lost: a provider that starts its events before the client connects again through a
            # provider subscribes again, as an automatic reconnect can have been made before its callback is
            # dispatched; an automatic reconnect can have a session without subscriptions (the callback does not
            # tell), so the next provider that starts its events subscribes again
            if (name == "disconnected") {
                ++epoch;
            } else if (name == "connectComplete" && args[0]) {
                ++gen;
                live_epoch = ++epoch;
            }
            regs = handlers.values() ?? ();
        }
        # a message is given only to the handlers whose filter it matches: messages of a session's earlier
        # subscriptions can arrive
        if (name == "messageArrived") {
            string msg_topic = args[0];
            regs = (select regs, $1.matches(msg_topic)) ?? ();
        }
        # the handlers that were given the event
        list<MqttHandlerRegistration> called = ();
        bool failed = False;
        foreach MqttHandlerRegistration reg in (regs) {
            try {
                if (reg.call(method, args)) {
                    called += reg;
                }
            } catch (hash<ExceptionInfo> ex) {
                # a handler reports its own errors, also the refusal of a message with the manual_acks option; one
                # handler's error does not keep the others from their events
                called += reg;
                failed = True;
            }
        }
        if (ack_client && name == "messageArrived" && called && !failed) {
            acknowledge(args[0], args[1], called);
        }
    }

    #! Acknowledges a QoS 1 message that all the handlers that were given it accepted (qore#6398)
    /** An error is reported to the handlers and not raised: Paho ignores an error that its message callback raises,
        and logs it only at its \c FINE level, so the error would be lost
    */
    private:internal acknowledge(string topic, MqttMessage message, list<MqttHandlerRegistration> called) {
        # Paho acknowledged a QoS 2 message when it arrived; a QoS 0 message has no acknowledgment
        if (message.getQos() != 1) {
            return;
        }
        int id = message.getId();
        try {
            # the reference is cleared when Java has collected the client after its release
            *MqttClient client = ack_client.get();
            if (client) {
                client.messageArrivedComplete(id, 1);
            }
        } catch (hash<ExceptionInfo> ex) {
            string msg = sprintf("MQTT: Error acknowledging message %d on topic %y; the broker sends it again when "
                "the client reconnects with the session: %s", id, topic, get_exception_string(ex));
            foreach MqttHandlerRegistration reg in (called) {
                try {
                    reg.reportError(msg);
                } catch (hash<ExceptionInfo> ex1) {
                    # the error cannot be reported; Paho would ignore it on the client's callback thread
                }
            }
        }
    }
}

#! An MQTT client and its connection options, which a data provider shares with its children and copies (qore#7967)
/** A data provider makes its client when it is created; the child providers that it creates and its copies share
    the client, which is one connection with the provider's client ID: a client of their own with the same client ID
    would take over the provider's session on the broker.  The providers that share the client hold this object,
    and the client is disconnected once, when the last of them releases it, whichever order they are released in.

    Only the module's providers hold an object of this class, in a \c private:internal member, so other code cannot
    reach the client or the options with the creator's credentials through it.

    No lock of this object or of the dispatcher is held during a subscribe; \c connect_lck is held during a connect,
    which a handler on the client's callback thread can wait for: the connect completes while the callback thread
    runs the handler of the connected event (test/MqttDataProvider.qtest: connectedEventPublishTest())
*/
class MqttSharedClient {
    private:internal {
        #! The MQTT client
        MqttClient client;

        #! The connection options
        MqttConnectionOptions opts;

        #! Calls the callback handlers of the providers
        MqttCallbackDispatcher dispatcher;

        #! The callback set on the client, which calls the dispatcher; set when the first handler is registered
        auto callback;

        #! The logger of the provider that released the client or set its logger last, for the disconnect message
        *LoggerInterface logger;

        #! A test hook, called when the client is taken from this object, before it is returned
        /** Not an API: only trusted code can set it, with the reflection module (test/MqttDataProvider.qtest uses it
            to stop a provider's events, which releases the provider's share of this object, while a send uses the
            client)
        */
        *code client_hook;

        #! Serializes the connects of the providers that share the client
        Mutex connect_lck();

        #! Serializes setting the callback and the logger
        Mutex lck();
    }

    #! Creates the object with the client and its connection options
    constructor(MqttClient client, MqttConnectionOptions opts, bool manual_acks) {
        if (manual_acks) {
            client.setManualAcks(True);
        }
        dispatcher = new MqttCallbackDispatcher(manual_acks ? client : NOTHING);
        self.client = client;
        self.opts = opts;
    }

    #! Disconnects the client if it is connected; called when the last provider that shares it releases it
    /** When the last provider is released on the client's callback thread (an observer stops its events), Paho
        refuses the disconnect there (32107: "Disconnecting is not allowed from a callback method"), so the client is
        disconnected and released by a background thread
    */
    destructor() {
        *LoggerInterface l;
        {
            lck.lock();
            on_exit lck.unlock();
            l = logger;
        }
        # the client does not reconnect after the release, and no reconnect timer thread is left behind
        MqttSharedClient::stopReconnectAndLog(client, opts, l);
        if (!client.isConnected()) {
            # not connected: a reconnect attempt that is being made, if any, is stopped
            on_exit delete client;
            try {
                client.disconnectForcibly(0, 0, False);
            } catch (hash<ExceptionInfo> ex) {
                # the client is not connecting
            }
            try {
                client.close();
            } catch (hash<ExceptionInfo> ex) {
                # the client could not be closed; it is released
            }
            # again, after the client is closed: a reconnect attempt that had started before the first call installs
            # Paho's reconnect callback again, and a loss that Paho was handling on another thread can have started
            # a cycle in the meantime
            MqttSharedClient::stopReconnectAndLog(client, opts, l);
            return;
        }
        try {
            MqttSharedClient::disconnectClient(client, l);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.arg instanceof MqttException && cast<MqttException>(ex.arg).getReasonCode() == 32107) {
                # on the callback thread: a Java thread disconnects the client and releases it (not a Qore background
                # thread: the module loads in Programs that may not start threads, PO_NO_THREAD_CONTROL)
                try {
                    MqttSharedClient::disconnectInThread(client, l);
                    return;
                } catch (hash<ExceptionInfo> ex1) {
                    # the client is left connected: its threads run until the process ends
                    if (l) {
                        l.error("MQTT: Error disconnecting from %y: the client cannot be disconnected on its callback "
                            "thread, and no thread could be started to disconnect it: %s: %s",
                            Priv::ConnectionUrlMasker::maskUrl(client.getServerURI()),
                            ex1.err, ex1.desc);
                    }
                }
            }
            delete client;
            rethrow;
        }
        delete client;
    }

    #! Stops the automatic reconnect cycle of a client that is released, also one that Paho would start later
    /** Paho has no API that stops the cycle: \c disconnectForcibly() and \c close() do not stop it, and the
        \c "MQTT Reconnect: <client ID>" timer thread of a closed client, which is not a daemon thread, waits forever
        and keeps the process from exiting.  Paho starts the cycle when the connection is lost, after the client's
        disconnected callback returns, so for a client released in the handler of its disconnected event, Paho starts
        it after the release.  So:
        - the connection options no longer reconnect automatically, so that a reconnect attempt that fails does not
          schedule another one
        - Paho's internal reconnect callback, which starts the cycle after the disconnected callback, is removed
        - the timer of a cycle that was started before is cancelled, which ends its thread once a reconnect attempt
          that it is making, if any, returns

        Paho's private members are reached with Java reflection (Paho 1.2.5: \c MqttClient.aClient,
        \c MqttAsyncClient.comms and \c MqttAsyncClient.reconnectTimer).  Paho does not synchronize them with a
        lock that this code can take, so a loss of the connection that Paho handles on another thread at the same
        time as the release can still start a cycle after the destructor stops it; the release in the handler of
        the disconnected event runs on the thread that handles the loss, and is not affected

        @param c the client
        @param opts the client's connection options, which Paho uses for its reconnect attempts
    */
    private:internal static stopReconnect(MqttClient c, MqttConnectionOptions opts) {
        opts.setAutomaticReconnect(False);
        object ac = MqttSharedClient::getPrivateField("org/eclipse/paho/mqttv5/client/MqttClient", "aClient", c);
        object comms = MqttSharedClient::getPrivateField("org/eclipse/paho/mqttv5/client/MqttAsyncClient", "comms",
            ac);
        # the callback object of a closed client is released, and with it the reconnect callback
        if (!comms.isClosed()) {
            comms.setReconnectCallback(NOTHING);
        }
        *object timer = MqttSharedClient::getPrivateField("org/eclipse/paho/mqttv5/client/MqttAsyncClient",
            "reconnectTimer", ac);
        if (timer) {
            timer.cancel();
        }
    }

    #! Stops the automatic reconnect cycle of a client that is released; an error is logged, not raised
    private:internal static stopReconnectAndLog(MqttClient c, MqttConnectionOptions opts, *LoggerInterface l) {
        try {
            MqttSharedClient::stopReconnect(c, opts);
        } catch (hash<ExceptionInfo> ex) {
            if (l) {
                try {
                    l.error("MQTT: Error stopping the automatic reconnect of the client of %y: %s: %s",
                        Priv::ConnectionUrlMasker::maskUrl(c.getServerURI()), ex.err, ex.desc);
                } catch (hash<ExceptionInfo> ex1) {
                    # the error cannot be logged; the client is released
                }
            }
        }
    }

    #! Returns the value of a private field of a Java object
    private:internal static auto getPrivateField(string cls, string field, object obj) {
        auto f = load_class(cls).getDeclaredField(field);
        f.setAccessible(True);
        return f.get(obj);
    }

    #! Disconnects and releases the client in a Java thread
    private:internal static disconnectInThread(MqttClient client, *LoggerInterface logger) {
        MqttClient c = client;
        *LoggerInterface bl = logger;
        Runnable r = cast<Runnable>(implement_interface(new QoreInvocationHandler(
            sub (Method m, *list<auto> args) {
                if (m.getName() != "run") {
                    return;
                }
                # the logger is released when the thread is done, not when Java collects the thread
                on_exit remove bl;
                try {
                    MqttSharedClient::disconnectClient(c, bl, True);
                } catch (hash<ExceptionInfo> ex) {
                    # the thread has no caller: an error of the logger is not raised
                }
            }), load_class("java/lang/Runnable")));
        auto t = new Jni::java::lang::Thread(r, "qore-mqtt-disconnect");
        t.start();
    }

    #! Disconnects the client and logs it
    /** @param c the client
        @param l the logger for the disconnect message
        @param release if the client is released when it is disconnected, in a thread of its own, where an error is
        logged
    */
    private:internal static disconnectClient(MqttClient c, *LoggerInterface l, *bool release) {
        if (release) {
            on_exit delete c;
            *string uri;
            try {
                uri = Priv::ConnectionUrlMasker::maskUrl(c.getServerURI());
                c.disconnect();
            } catch (hash<ExceptionInfo> ex) {
                if (l) {
                    l.error("MQTT: Error disconnecting from %y: %s: %s", uri, ex.err, ex.desc);
                }
                return;
            }
            if (l) {
                l.debug("MQTT: Disconnected from %y", uri);
            }
            return;
        }
        string uri = Priv::ConnectionUrlMasker::maskUrl(c.getServerURI());
        c.disconnect();
        if (l) {
            l.debug("MQTT: Disconnected from %y", uri);
        }
    }

    #! Returns the client
    MqttClient getClient() {
        if (client_hook) {
            client_hook();
        }
        return client;
    }

    #! Returns the connection options
    MqttConnectionOptions getOptions() {
        return opts;
    }

    #! Connects the client unless it is connected; the providers that share it can connect it at the same time
    /** @return @ref True if the client was connected by this call, @ref False if it was connected already
    */
    bool connect() {
        connect_lck.lock();
        on_exit connect_lck.unlock();
        if (client.isConnected()) {
            return False;
        }
        # the connection changes: a claim made from now on is not covered by a subscription of the earlier one
        int conn_epoch = dispatcher.connecting();
        IMqttToken token = client.connectWithResult(opts);
        # a new connection without a session has no subscriptions; a resumed session keeps them
        dispatcher.connected(token.getSessionPresent(), conn_epoch);
        return True;
    }

    #! Registers the callback handler of a provider
    /** @param reg the handler
        @param old the provider's earlier handler, which is replaced atomically
    */
    registerHandler(MqttHandlerRegistration reg, *MqttHandlerRegistration old) {
        {
            lck.lock();
            on_exit lck.unlock();
            if (!exists callback) {
                lang::Class cb_cls = load_class("org/eclipse/paho/mqttv5/client/MqttCallback");
                callback = cast<MqttCallback>(implement_interface(new QoreInvocationHandler(
                    \dispatcher.dispatch()), cb_cls));
                client.setCallback(callback);
            }
        }
        dispatcher.register(reg, old);
    }

    #! Subscribes the connection to a provider's topic filter, unless it is subscribed already
    /** The subscription of a topic filter is made once for the providers that share the connection, so that the
        broker sends its retained messages once (qore#7967); it is made again on a new connection without a session

        @return \c "subscribe" if the connection was subscribed by this call, \c "subscribed" if it had the
        subscription, \c "pending" if another provider is subscribing it (if that subscribe fails, the next provider
        that starts its events subscribes again; also if this call's subscribe failed after another provider took it
        over on a newer connection), or \c "none" if the handler was removed or had claimed already

        @throw MQTT-SUBSCRIBE-ERROR the subscribe failed; also the providers that joined it have no subscription then
    */
    string subscribe(MqttHandlerRegistration reg, MqttSubscription msub) {
        hash<auto> claim = dispatcher.claimSubscription(reg);
        if (claim.action != "subscribe") {
            return claim.action;
        }
        try {
            IMqttToken token = client.subscribe((msub,));
            # Paho does not raise an error for a subscription that the broker refused: a reason code of 0x80 or more
            # in the SUBACK
            foreach int code in (token.getReasonCodes()) {
                if (code >= 0x80) {
                    throw "MQTT-SUBSCRIBE-ERROR", sprintf("the broker refused the subscription of %y with reason "
                        "code 0x%x", reg.getTopic(), code);
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            hash<auto> res = dispatcher.subscribed(reg, claim, False);
            # taken over on a newer connection: the other provider's subscribe covers this one
            if (res.taken_over) {
                return "pending";
            }
            int joined = res.joined;
            if (joined) {
                string desc = ex.err == "MQTT-SUBSCRIBE-ERROR" ? ex.desc : sprintf("%s: %s", ex.err, ex.desc);
                rethrow "MQTT-SUBSCRIBE-ERROR", sprintf("%s (%d other provider(s) that share the connection have no "
                    "subscription of %y until a provider starts its events again)", desc, joined, reg.getTopic()),
                    ex.arg;
            }
            rethrow;
        }
        dispatcher.subscribed(reg, claim, True);
        return "subscribe";
    }

    #! Removes the callback handler of a provider
    /** The subscription of its topic filter stays on the connection: the providers that share it have the same
        filter (qore#7979), and an unsubscribe waited for the broker, also on the client's callback thread, where a
        handler can stop a provider's events, and could remove the subscription that another provider had just made;
        the subscription ends with the connection, or as a disconnect leaves it in a session that does not start clean
    */
    unregisterHandler(MqttHandlerRegistration reg) {
        dispatcher.unregister(reg);
    }

    #! Records the logger of a provider, for the disconnect message
    setReleaseLogger(*LoggerInterface logger) {
        lck.lock();
        on_exit lck.unlock();
        self.logger = logger;
    }
}
}

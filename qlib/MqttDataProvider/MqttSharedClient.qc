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

        #! If the handler is registered; cleared when it is removed, so that a dispatch that began before that does
        #! not call it any more
        bool active = True;

        #! If the provider's subscription is counted in the connection's subscriptions
        bool subscribed = False;
    }

    #! Creates the registration
    constructor(string topic, code handler) {
        self.topic = topic;
        self.handler = handler;
    }

    #! Returns the subscription topic filter of the provider
    string getTopic() {
        return topic;
    }

    #! Calls the handler unless it was removed
    call(Method method, *list<auto> args) {
        if (active) {
            handler(method, args);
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
    providers would receive.  A subscription is counted for the connection that made it: when the client connects
    again, the next provider that starts its events subscribes the filter again, as a session that starts clean has
    no subscription.

    No lock is held during a network round trip (a subscribe, unsubscribe or connect): its acknowledgement is read
    by the client's receiver thread, which waits for the callback thread when the callback's queue is full, and a
    handler on the callback thread can stop or start the events of a provider.

    It is a separate object from the shared client, so that the client's callback does not keep the shared client
    alive.
*/
class MqttCallbackDispatcher {
    private:internal {
        #! The registered handlers: the registration's unique hash -> the registration
        hash<string, MqttHandlerRegistration> handlers;

        #! The subscriptions of the topic filters: filter -> {count, gen, pending}
        /** - \c count: the number of subscribed registrations of the filter
            - \c gen: the connection generation that the subscription was made on, or -1 if it failed
            - \c pending: @ref True while a provider subscribes the connection to the filter
        */
        hash<string, hash<auto>> filters;

        #! The connection generation; increased when the client connects
        int gen = 0;

        #! Serializes the changes of the handlers and the subscriptions; held for no call out of this object
        Mutex lck();
    }

    #! Registers a handler
    register(MqttHandlerRegistration reg) {
        lck.lock();
        on_exit lck.unlock();
        handlers{reg.uniqueHash()} = reg;
    }

    #! Increases the connection generation: the client connected, with a session that can have no subscriptions
    newConnection() {
        lck.lock();
        on_exit lck.unlock();
        ++gen;
    }

    #! Counts the subscription of a registered handler
    /** @return the connection generation if the connection is to be subscribed to the handler's filter by the caller
        (no other provider has subscribed it on the current connection, and none is subscribing it), or @ref nothing
        if not (it is subscribed or being subscribed, or the handler was removed or counted already)
    */
    *int claimSubscription(MqttHandlerRegistration reg) {
        lck.lock();
        on_exit lck.unlock();
        if (!handlers{reg.uniqueHash()} || reg.isSubscribed()) {
            return;
        }
        reg.setSubscribed(True);
        string topic = reg.getTopic();
        *hash<auto> f = filters{topic};
        if (f && (f.pending || f.gen == gen)) {
            ++filters{topic}.count;
            return;
        }
        filters{topic} = {
            "count": (f.count ?? 0) + 1,
            "gen": gen,
            "pending": True,
        };
        return gen;
    }

    #! Records the result of a subscribe that claimSubscription() gave to the caller
    /** @param reg the registration
        @param sub_gen the connection generation that claimSubscription() returned
        @param ok @ref True if the subscribe succeeded; if not, the registration's claim is removed, and the filter
        is subscribed again by the next provider that starts its events
    */
    subscribed(MqttHandlerRegistration reg, int sub_gen, bool ok) {
        lck.lock();
        on_exit lck.unlock();
        string topic = reg.getTopic();
        if (filters{topic}) {
            filters{topic}.pending = False;
            filters{topic}.gen = ok ? sub_gen : -1;
        }
        if (!ok) {
            releaseClaimIntern(reg);
        }
    }

    #! Removes a handler
    /** @return a hash with the following keys:
        - \c unsubscribe: @ref True if the connection is to be unsubscribed from the handler's filter: other handlers
          remain registered, none of them has a subscription of the filter, and none is subscribing it
    */
    hash<auto> unregister(MqttHandlerRegistration reg) {
        lck.lock();
        on_exit lck.unlock();
        reg.deactivate();
        remove handlers{reg.uniqueHash()};
        bool was_subscribed = reg.isSubscribed();
        releaseClaimIntern(reg);
        return {
            "unsubscribe": was_subscribed && handlers.size() > 0 && !filters{reg.getTopic()},
        };
    }

    #! The callback of the Paho client: calls the handlers
    /** A handler that is removed while a dispatch runs is not called any more; one that a dispatch is calling when
        it is removed completes that call
    */
    dispatch(Method method, *list<auto> args) {
        string name = method.getName();
        list<MqttHandlerRegistration> regs;
        {
            lck.lock();
            on_exit lck.unlock();
            # an automatic reconnect: the session can have no subscriptions
            if (name == "connectComplete" && args[0]) {
                ++gen;
            }
            regs = handlers.values() ?? ();
        }
        # a message is given only to the handlers whose filter it matches: messages of a filter whose handler was
        # removed can still arrive (in flight before the unsubscribe, or of a session that does not start clean)
        if (name == "messageArrived") {
            string msg_topic = args[0];
            regs = (select regs, $1.matches(msg_topic)) ?? ();
        }
        foreach MqttHandlerRegistration reg in (regs) {
            try {
                reg.call(method, args);
            } catch (hash<ExceptionInfo> ex) {
                # a handler reports its own errors; one handler's error does not keep the others from their events
            }
        }
    }

    #! Removes the count of a handler's subscription; the lock is held
    private:internal releaseClaimIntern(MqttHandlerRegistration reg) {
        if (!reg.isSubscribed()) {
            return;
        }
        reg.setSubscribed(False);
        string topic = reg.getTopic();
        if (filters{topic} && --filters{topic}.count <= 0 && !filters{topic}.pending) {
            remove filters{topic};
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

    No lock of this object or of the dispatcher is held during a subscribe or unsubscribe; \c connect_lck is held
    during a connect, which a handler on the client's callback thread can wait for, as before (the connect does not
    need the callback thread)
*/
class MqttSharedClient {
    private:internal {
        #! The MQTT client
        MqttClient client;

        #! The connection options
        MqttConnectionOptions opts;

        #! Calls the callback handlers of the providers
        MqttCallbackDispatcher dispatcher();

        #! The callback set on the client, which calls the dispatcher; set when the first handler is registered
        auto callback;

        #! The logger of the provider that released the client or set its logger last, for the disconnect message
        *LoggerInterface logger;

        #! Serializes the connects of the providers that share the client
        Mutex connect_lck();

        #! Serializes setting the callback and the logger
        Mutex lck();
    }

    #! Creates the object with the client and its connection options
    constructor(MqttClient client, MqttConnectionOptions opts) {
        self.client = client;
        self.opts = opts;
    }

    #! Disconnects the client if it is connected; called when the last provider that shares it releases it
    destructor() {
        # the client is released also if the disconnect fails
        on_exit delete client;
        if (client.isConnected()) {
            client.disconnect();
            *LoggerInterface l;
            {
                lck.lock();
                on_exit lck.unlock();
                l = logger;
            }
            if (l) {
                l.debug("MQTT: Disconnected from %y", client.getServerURI());
            }
        }
    }

    #! Returns the client
    MqttClient getClient() {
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
        client.connect(opts);
        # a new connection: a session that starts clean has no subscriptions
        dispatcher.newConnection();
        return True;
    }

    #! Registers the callback handler of a provider
    registerHandler(MqttHandlerRegistration reg) {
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
        dispatcher.register(reg);
    }

    #! Subscribes the connection to a provider's topic filter, unless it is subscribed already
    /** The subscription of a topic filter is made once for the providers that share the connection, so that the
        broker sends its retained messages once (qore#7967); it is made again on a new connection

        @return @ref True if the connection was subscribed by this call
    */
    bool subscribe(MqttHandlerRegistration reg, MqttSubscription msub) {
        *int sub_gen = dispatcher.claimSubscription(reg);
        if (!exists sub_gen) {
            return False;
        }
        try {
            client.subscribe((msub,));
        } catch (hash<ExceptionInfo> ex) {
            dispatcher.subscribed(reg, sub_gen, False);
            rethrow;
        }
        dispatcher.subscribed(reg, sub_gen, True);
        return True;
    }

    #! Removes the callback handler of a provider
    /** If other providers that share the client still receive events, the provider's subscription is removed from
        the connection, unless another of them has subscribed the same topic filter; otherwise the subscription is
        left as a disconnect leaves it, in the session of a client that does not start clean
    */
    unregisterHandler(MqttHandlerRegistration reg) {
        hash<auto> h = dispatcher.unregister(reg);
        if (h.unsubscribe && client.isConnected()) {
            try {
                client.unsubscribe(reg.getTopic());
            } catch (hash<ExceptionInfo> ex) {
                # the connection can be lost; the subscription ends with the session then
            }
        }
    }

    #! Records the logger of a provider, for the disconnect message
    setReleaseLogger(*LoggerInterface logger) {
        lck.lock();
        on_exit lck.unlock();
        self.logger = logger;
    }
}
}

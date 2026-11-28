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
    providers would receive.

    It is a separate object from the shared client, so that the client's callback does not keep the shared client
    alive.
*/
class MqttCallbackDispatcher {
    private:internal {
        #! The registered handlers: the registration's unique hash -> the registration
        hash<string, MqttHandlerRegistration> handlers;

        #! The number of subscribed registrations of each topic filter
        hash<string, int> subscriptions;

        #! Serializes the changes of the handlers and the subscriptions; the handlers are called without it
        Mutex lck();
    }

    #! Registers a handler
    register(MqttHandlerRegistration reg) {
        lck.lock();
        on_exit lck.unlock();
        handlers{reg.uniqueHash()} = reg;
    }

    #! Counts the subscription of a registered handler
    /** @return @ref True if the connection is to be subscribed to the handler's filter: no other registration has
        subscribed it; @ref False if it is subscribed already, or the handler was removed or counted already
    */
    bool claimSubscription(MqttHandlerRegistration reg) {
        lck.lock();
        on_exit lck.unlock();
        if (!handlers{reg.uniqueHash()} || reg.isSubscribed()) {
            return False;
        }
        reg.setSubscribed(True);
        string topic = reg.getTopic();
        return ++subscriptions{topic} == 1;
    }

    #! Removes the count of a handler's subscription, whose subscribe failed
    releaseClaim(MqttHandlerRegistration reg) {
        lck.lock();
        on_exit lck.unlock();
        releaseClaimIntern(reg);
    }

    #! Removes a handler
    /** @return a hash with the following keys:
        - \c others: @ref True if other handlers remain registered
        - \c topic_in_use: @ref True if another registration still has the subscription of the same topic filter
    */
    hash<auto> unregister(MqttHandlerRegistration reg) {
        lck.lock();
        on_exit lck.unlock();
        reg.deactivate();
        remove handlers{reg.uniqueHash()};
        releaseClaimIntern(reg);
        return {
            "others": handlers.size() > 0,
            "topic_in_use": subscriptions{reg.getTopic()} > 0,
        };
    }

    #! The callback of the Paho client: calls the handlers
    /** A handler that is removed while a dispatch runs is not called any more; one that a dispatch is calling when
        it is removed completes that call
    */
    dispatch(Method method, *list<auto> args) {
        list<MqttHandlerRegistration> regs;
        {
            lck.lock();
            on_exit lck.unlock();
            regs = handlers.values() ?? ();
        }
        # a message is given only to the handlers whose filter it matches: messages of a filter whose handler was
        # removed can still arrive (in flight before the unsubscribe, or of a session that does not start clean)
        if (method.getName() == "messageArrived") {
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
        if (--subscriptions{topic} <= 0) {
            remove subscriptions{topic};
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

    Lock order: a provider's lock, then \c sub_lck, then the dispatcher's lock; \c lck and \c connect_lck are taken
    alone or under the provider's lock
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

        #! Serializes the subscribes and unsubscribes of the providers that share the client
        Mutex sub_lck();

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

    #! Subscribes the connection to a provider's topic filter, unless another provider has subscribed it already
    /** The subscription of a topic filter is made once for the providers that share the connection, so that the
        broker sends its retained messages once (qore#7967)

        @return @ref True if the connection was subscribed by this call
    */
    bool subscribe(MqttHandlerRegistration reg, MqttSubscription msub) {
        sub_lck.lock();
        on_exit sub_lck.unlock();
        if (!dispatcher.claimSubscription(reg)) {
            return False;
        }
        try {
            client.subscribe((msub,));
        } catch (hash<ExceptionInfo> ex) {
            dispatcher.releaseClaim(reg);
            rethrow;
        }
        return True;
    }

    #! Removes the callback handler of a provider
    /** If other providers that share the client still receive events, the provider's subscription is removed from
        the connection, unless another of them has subscribed the same topic filter; otherwise the subscription is
        left as a disconnect leaves it, in the session of a client that does not start clean
    */
    unregisterHandler(MqttHandlerRegistration reg) {
        sub_lck.lock();
        on_exit sub_lck.unlock();
        hash<auto> h = dispatcher.unregister(reg);
        if (h.others && !h.topic_in_use && client.isConnected()) {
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

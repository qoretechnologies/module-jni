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

    #! Calls the handler
    call(Method method, *list<auto> args) {
        handler(method, args);
    }

    #! Returns @ref True if a message on the given topic matches the provider's subscription topic filter
    /** The topic filter rules of MQTT 5 (4.7): \c + matches one level, also an empty one, \c # matches the remaining
        levels and the parent level, and neither matches a topic that starts with \c $ at the first level; Paho's
        \c MqttTopicValidator.isMatched() does not match empty levels with \c +, so it is not used
    */
    bool matches(string msg_topic) {
        string filter = topic;
        # a shared subscription ($share/<group>/<filter>) receives the messages of its filter
        if (filter.equalPartial("$share/")) {
            *string f = (filter =~ x/^\$share\/[^\/]+\/(.*)$/)[0];
            if (!exists f) {
                return False;
            }
            filter = f;
        } else if (filter.equalPartial("$queue/")) {
            # the shared-subscription prefixes of some brokers (ex: EMQX), which receive the messages of their filter
            filter = filter.substr(7);
        } else if (filter.equalPartial("$exclusive/")) {
            filter = filter.substr(11);
        }
        return MqttHandlerRegistration::topicMatches(filter, msg_topic);
    }

    #! Returns @ref True if the topic matches the topic filter (MQTT 5, 4.7)
    static bool topicMatches(string filter, string msg_topic) {
        list<string> f = MqttHandlerRegistration::getLevels(filter);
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
        list<string> t = MqttHandlerRegistration::getLevels(msg_topic);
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
    static list<string> getLevels(string str) {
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
}

#! Calls the callback handlers of the providers that share an MQTT client (qore#7967)
/** The Paho client has one callback, which calls this object: each message is given to the handlers whose
    subscription topic filter it matches, and the client's other callbacks (connected, disconnected) to all handlers,
    so that the providers that share a client receive their own events, and one that is released does not take the
    events of the others with it.

    It is a separate object from the shared client, so that the client's callback does not keep the shared client
    alive.
*/
class MqttCallbackDispatcher {
    private:internal {
        #! The registered handlers: the registration's unique hash -> the registration
        hash<string, MqttHandlerRegistration> handlers;

        #! Serializes the changes of the handlers; the handlers are called without it
        Mutex lck();
    }

    #! Registers a handler
    register(MqttHandlerRegistration reg) {
        lck.lock();
        on_exit lck.unlock();
        handlers{reg.uniqueHash()} = reg;
    }

    #! Removes a handler
    /** @return a hash with the following keys:
        - \c others: @ref True if other handlers remain registered
        - \c topic_in_use: @ref True if a remaining handler has the same subscription topic filter
    */
    hash<auto> unregister(MqttHandlerRegistration reg) {
        lck.lock();
        on_exit lck.unlock();
        remove handlers{reg.uniqueHash()};
        string topic = reg.getTopic();
        bool topic_in_use = False;
        foreach MqttHandlerRegistration other in (handlers.iterator()) {
            if (other.getTopic() == topic) {
                topic_in_use = True;
                break;
            }
        }
        return {
            "others": handlers.size() > 0,
            "topic_in_use": topic_in_use,
        };
    }

    #! The callback of the Paho client: calls the handlers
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
}

#! An MQTT client and its connection options, which a data provider shares with its children and copies (qore#7967)
/** A data provider makes its client when it is created; the child providers that it creates and its copies share
    the client, which is one connection with the provider's client ID: a client of their own with the same client ID
    would take over the provider's session on the broker.  The providers that share the client hold this object,
    and the client is disconnected once, when the last of them releases it, whichever order they are released in.

    Only the module's providers hold an object of this class, in a \c private:internal member, so other code cannot
    reach the client or the options with the creator's credentials through it.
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

        #! The logger of the provider that released the client last, for the disconnect message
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

    #! Removes the callback handler of a provider
    /** If other providers that share the client still receive events, the provider's subscription is removed from
        the connection, unless another of them has the same topic filter; otherwise the subscription is left as a
        disconnect leaves it, in the session of a client that does not start clean

        @note the providers that share a client have the same topic filter, as the children and copies of a provider
        take its filter, which a subclass cannot change (qore#7979); the unsubscribe is kept for providers of the
        module with filters of their own
    */
    unregisterHandler(MqttHandlerRegistration reg) {
        hash<auto> h = dispatcher.unregister(reg);
        if (h.others && !h.topic_in_use && client.isConnected()) {
            try {
                client.unsubscribe(reg.getTopic());
            } catch (hash<ExceptionInfo> ex) {
                # the connection can be lost; the subscription ends with the session then
            }
        }
    }

    #! Records the logger of a provider that releases the client, for the disconnect message
    setReleaseLogger(*LoggerInterface logger) {
        lck.lock();
        on_exit lck.unlock();
        self.logger = logger;
    }
}
}

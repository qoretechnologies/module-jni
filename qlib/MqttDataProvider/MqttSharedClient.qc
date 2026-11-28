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

# the namespace is not exported: code outside the module cannot name the class
namespace Priv {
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

        #! The callback that is set on the client, if any; only one of the providers that share the client receives
        #! its events
        auto callback;

        #! The logger of the provider that released the client last, for the disconnect message
        *LoggerInterface logger;

        #! Serializes the connect and the callback changes of the providers that share the client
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
            if (logger) {
                logger.debug("MQTT: Disconnected from %y", client.getServerURI());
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
        lck.lock();
        on_exit lck.unlock();
        if (client.isConnected()) {
            return False;
        }
        client.connect(opts);
        return True;
    }

    #! Sets the callback of the client; it replaces the callback of another provider that shares the client
    setCallback(auto cb) {
        lck.lock();
        on_exit lck.unlock();
        client.setCallback(cb);
        callback = cb;
    }

    #! Removes the callback from the client if it is the given callback, which another provider can have replaced
    clearCallback(auto cb) {
        lck.lock();
        on_exit lck.unlock();
        if (exists callback && callback === cb) {
            client.setCallback(NOTHING);
            remove callback;
        }
    }

    #! Records the logger of a provider that releases the client, for the disconnect message
    setReleaseLogger(*LoggerInterface logger) {
        self.logger = logger;
    }
}
}

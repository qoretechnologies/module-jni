# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore OpcUaDataProvider module definition

/** OpcUaConnectionWrapper.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the OpcUaDataProvider module
public namespace OpcUaDataProvider {
#! Class that encapsulates the OPC UA client
/** The wrapper owns its client: when it is destroyed, it disconnects the client, so that a connection that its user
    drops (as after a ping) does not keep its session open.

    The client that OpcUaConnection made for the wrapper is also disconnected if the last reference to the wrapper ends
    in code that the host lent it to and whose sandbox refuses uncontrolled APIs.  Any other client, one that was given
    to the constructor or assigned to the \c client member, is disconnected under the sandbox of the code that destroys
    the wrapper, so code that may not disconnect a client cannot do it with a wrapper either
*/
public class OpcUaConnectionWrapper {
    public {
        OpcUaClient client;
    }

    private:internal {
        # private:internal: subclasses, which restricted code can declare, cannot set it
        #! the client that the module made for this object, if any: the only one that is disconnected as trusted code
        transient *OpcUaClient own_client;

        #! the deadline in milliseconds of the disconnect when the object is destroyed
        int disconnect_timeout;
    }

    #! Creates the object from the arguments
    /** @param client the client, which the object owns
        @param disconnect_timeout the deadline in milliseconds of the disconnect of the client when the object is
        destroyed
    */
    constructor(OpcUaClient client, int disconnect_timeout = 10000) {
        self.client = client;
        self.disconnect_timeout = disconnect_timeout;
    }

    #! Creates the object for a client that the module made
    /** @param client the client, which the object owns
        @param disconnect_timeout the deadline in milliseconds of the disconnect of the client when the object is
        destroyed
        @param token the module's token
    */
    constructor(OpcUaClient client, int disconnect_timeout, Priv::ModuleToken token) {
        # the token is checked by identity: other code can declare a class that the type check accepts (qore#7944)
        Priv::check_token(token);
        self.client = client;
        own_client = client;
        self.disconnect_timeout = disconnect_timeout;
    }

    private:internal {
        #! The unique hash of the object that disconnects the client
        /** Copied with the other members, and set for a deserialized object: a copy, also one whose copy() was refused
            or ended by a limit before it started, is not this object, and its destructor leaves what the original holds
        */
        transient string owner = self.uniqueHash();
    }

    #! Disconnects the client; bounded by the disconnect deadline, so that a dead server cannot hang the destructor
    /** Errors are ignored, also for a client that never connected
    */
    destructor() {
        if (owner != self.uniqueHash()) {
            return;
        }
        # a client that other code gave or assigned is disconnected under the sandbox of the calling code
        if (client && client != own_client) {
            try {
                Priv::close_opcua_object(client, disconnect_timeout);
            } catch (hash<ExceptionInfo> ex) {
                # the client is released in any case
            }
        }
        if (own_client) {
            try {
                Priv::JavaObjectCloser::close(own_client, disconnect_timeout);
            } catch (hash<ExceptionInfo> ex) {
                # the client is released in any case
            }
        }
    }

    #! Refused: its client has a single owner
    /** @throw OPCUA-COPY-ERROR the wrapper cannot be copied
    */
    copy() {
        throw "OPCUA-COPY-ERROR", sprintf("a %s cannot be copied: its client has a single owner", self.className());
    }

    #! Redirects method calls to the client
    auto methodGate(string method, ...) {
        return call_object_method_args(client, method, argv);
    }
}
}

namespace Priv {
#! Stops a server or disconnects a client; the operation of JavaObjectCloser in this module
/** @param obj the server or client
    @param timeout_ms the deadline in milliseconds of the disconnect of a client
*/
nothing sub close_opcua_object(object obj, *int timeout_ms) {
    if (obj instanceof GenericServer) {
        obj.stop();
        return;
    }
    AbstractOpcUaDataProvider::awaitFutureWithDeadline(obj.disconnectAsync(), timeout_ms ?? 10000,
        "OPC UA disconnect");
}
}

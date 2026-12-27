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
    drops (as after a ping) does not keep its session open
*/
public class OpcUaConnectionWrapper {
    public {
        OpcUaClient client;
    }

    private:internal {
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

    #! Disconnects the client; bounded by the disconnect deadline, so that a dead server cannot hang the destructor
    /** Errors are ignored, also for a client that never connected
    */
    destructor() {
        try {
            Priv::JavaObjectCloser::close(client, disconnect_timeout);
        } catch (hash<ExceptionInfo> ex) {
            # the client is released in any case
        }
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

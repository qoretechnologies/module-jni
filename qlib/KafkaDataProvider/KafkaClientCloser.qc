# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore KafkaDataProvider module definition

/** KafkaClientCloser.qc Copyright 2026 Qore Technologies, s.r.o.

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

%module-cmd(jni) import java.time.Duration
%module-cmd(jni) import org.qore.dataprovider.kafka.QoreKafkaConsumer
%module-cmd(jni) import org.qore.dataprovider.kafka.QoreKafkaProducer

namespace Priv {
#! Closes the Java clients of the data providers of this module when the providers are deleted
/** The last reference to a provider can end in code that the host lent the provider to.  If a sandbox that refuses
    uncontrolled APIs governs that code, it governs the destructor of the provider as well, which could then not close
    the Java client.  So the client is closed in a capability that the module's initialization registers with
    Qore::SandboxManager::createSystemPolicyCall(), as trusted code, before any caller's code runs.  What a caller can
    make it do is fixed:
    - the capability is held in a private static member of this class, which the module does not export
    - only the destructors of the data providers use it, each with the Java client that its provider created
    - it relieves only the code of this module, and only of the refusal of uncontrolled APIs and of external processes,
      which the runtime of the Java classes does not enforce; closing a client starts no process
    - it stops or closes a client and does nothing else; no code and no value of a caller is given to it.  Kafka
      also closes the serializers and interceptors of the client, whose classes were checked when the client was
      created, for the code that chose them

    If it cannot be registered, as code under such a sandbox loads the module from outside the module path, or once the
    static members of the module are destroyed at shutdown, a client is closed under the sandbox of the calling code.
*/
class KafkaClientCloser {
    private:internal {
        #! The capability
        static *code close_cap;

        #! The clients that are being closed, by the ID that the capability gets, as it takes plain data only
        static hash<string, object> clients();
        static int last_id = 0;
        static Mutex client_m();
    }

    #! Registers the capability; called by the module's initialization
    static init() {
        if (close_cap) {
            return;
        }
        try {
            close_cap = SandboxManager::createSystemPolicyCall(\KafkaClientCloser::closeById(),
                DOM_UNCONTROLLED_API | DOM_EXTERNAL_PROCESS);
        } catch (hash<ExceptionInfo> ex) {
            # not an error of the module: clients are then closed under the sandbox of the calling code
        }
    }

    #! Closes a client; raises no exception, as it is called by destructors
    /** A pending cancellation of the thread is delivered after the client has been closed.  It is deferred although
        closing a consumer talks to the server: that ends with Kafka's own time limit, a producer does not wait for the
        server, and a wait in Java could not be cancelled anyway; a client left open would keep its threads.

        @param client the client to close
        @param stop if @ref True, the client is a consumer that a thread uses: it is stopped, and that thread closes it

        @return a description of the error, if there was one
    */
    static *string close(object client, bool stop = False) {
        try {
            defer_thread_cancel(sub () {
                *code cap = close_cap;
                if (cap) {
                    string id;
                    {
                        AutoLock al(client_m);
                        id = string(++last_id);
                        clients{id} = client;
                    }
                    on_exit {
                        AutoLock al(client_m);
                        remove clients{id};
                    }
                    call_function(cap, id, stop);
                } else {
                    KafkaClientCloser::closeIntern(client, stop);
                }
            });
        } catch (hash<ExceptionInfo> ex) {
            return sprintf("%s: %s", ex.err, ex.desc);
        }
    }

    #! The operation of the capability
    private:internal static closeById(string id, bool stop) {
        object client;
        {
            AutoLock al(client_m);
            client = clients{id};
        }
        KafkaClientCloser::closeIntern(client, stop);
    }

    #! Stops or closes a client of this module
    /** A producer is closed without waiting for the server: a record of a call that has not returned a result can be
        discarded.  A lookup of a server's name that the client has started is waited for.
    */
    private:internal static closeIntern(object client, bool stop) {
        if (client instanceof QoreKafkaProducer) {
            cast<QoreKafkaProducer>(client).close(Duration::ZERO);
        } else if (stop) {
            cast<QoreKafkaConsumer>(client).stop();
        } else {
            cast<QoreKafkaConsumer>(client).done();
        }
    }
}

#! The state of a consumer that a data provider and its polling thread share
/** The thread can end after the provider: a time limit can end the wait of the provider's destructor.  So the thread
    closes the consumer and reports its end with this object, not with the provider
*/
class KafkaConsumerState {
    private:internal {
        QoreKafkaConsumer consumer;
        Mutex m();
        #! True from before the polling thread is started until it has closed the consumer
        bool started = False;
        #! True if the provider is being deleted
        bool stopping = False;
        bool closed = False;
        #! True while a call that can still be refused closes the consumer; see close()
        bool closing = False;
    }

    constructor(QoreKafkaConsumer consumer) {
        self.consumer = consumer;
    }

    #! Returns True if the calling code is to start the polling thread
    bool begin() {
        AutoLock al(m);
        if (started || closed) {
            return False;
        }
        return started = True;
    }

    #! The polling thread has ended or could not be started
    end() {
        AutoLock al(m);
        started = False;
    }

    bool isStarted() {
        AutoLock al(m);
        return started;
    }

    #! The provider is being deleted; returns True if there is a polling thread, which closes the consumer
    bool stop() {
        AutoLock al(m);
        stopping = True;
        return started;
    }

    bool isStopping() {
        AutoLock al(m);
        return stopping;
    }

    #! Closes the consumer whatever the calling code may do; the caller defers the cancellation of the thread
    /** The consumer is closed once, but also if a call in another thread, which can still be refused, is closing it:
        Kafka accepts a second close

        @return a description of the error, if there was one
    */
    *string closeForGood() {
        {
            AutoLock al(m);
            if (closed && !closing) {
                return;
            }
            closed = True;
            closing = False;
        }
        return KafkaClientCloser::close(consumer);
    }

    #! Closes the consumer once
    /** If the calling code may not close the consumer, the error is raised, and the consumer can still be closed
    */
    close() {
        {
            AutoLock al(m);
            if (closed) {
                return;
            }
            closed = True;
            closing = True;
        }
        # for example refused by the sandbox of the calling code: the consumer is still to be closed
        on_error defer_thread_cancel(sub () {
            AutoLock al(m);
            # not if the consumer was closed for good meanwhile
            if (closing) {
                closing = False;
                closed = False;
            }
        });
        consumer.done();
        on_success defer_thread_cancel(sub () {
            AutoLock al(m);
            closing = False;
        });
    }
}
}

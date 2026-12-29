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
    /** @return @ref True if the provider gave a handler for it
    */
    bool reportError(string msg) {
        if (error_handler) {
            error_handler(msg);
            return True;
        }
        return False;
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

#! Reads the state of the connection of a Paho client with Java reflection (Paho 1.2.5); holds no client
/** Paho 1.2.5 does not publish the states that the automatic reconnect needs:
    - whether a client is connecting (the private \c MqttClient.aClient and \c MqttAsyncClient.comms fields, and
      \c ClientComms.isConnecting()), which the watchdog of a reconnect attempt and the adoption of Paho's connect to
      the next server URI check
    - which of Paho's connect threads (\c ConnectBG) of the client are alive (found by their thread name; no Paho
      internals are read): a forced disconnect does not stop one that has not sent its CONNECT yet; it goes on later,
      and takes over or tears down a connect that started in the meantime, whose result Paho then never reports

    Each client with \c auto_reconnect has an object of its own, which is made with its MqttReconnector and used for
    all its reconnect cycles, as an object belongs to the sandbox of the code that it is made for: one for the whole
    process would belong to the first client's.  This class isolates the module's use of Paho's internals.

    The bundled Paho client jar (\c org.eclipse.paho.mqttv5.client-1.2.5-qore1.jar) is patched (see
    \c third-party/paho-mqttv5-client in the module's source): a connect that starts while the client's callback
    thread of the earlier connection still runs a handler starts a new callback thread (Paho 1.2.5 waited forever
    then), a message is acknowledged only on the connection that it came from (an acknowledgment made on the
    callback thread of an earlier connection is not sent), a manual acknowledgment is not queued while the client
    is disconnected (Paho 1.2.5 queued it, and the next connect then never completed), and a connect thread is
    named when it is created (Paho
    1.2.5 named it when it ran, so a thread that did not run yet could not be found by its name)
*/
class MqttPahoComms {
    private:internal {
        object a_client_f;
        object comms_f;
    }

    #! Makes the reflection objects
    /** @throw an error of the reflection
    */
    constructor() {
        a_client_f = field("org/eclipse/paho/mqttv5/client/MqttClient", "aClient");
        comms_f = field("org/eclipse/paho/mqttv5/client/MqttAsyncClient", "comms");
    }

    #! Returns the asynchronous client of a client
    object getAsyncClient(MqttClient client) {
        return a_client_f.get(client);
    }

    #! Returns @ref True if the asynchronous client is connecting
    bool isConnecting(object ac) {
        return comms_f.get(ac).isConnecting();
    }

    #! Returns Paho's connect threads of the client that are alive
    /** The bundled Paho client names each of them \c "MQTT Con: " and the client ID when it creates it (Paho 1.2.5
        named it only when it ran).  The threads are found by their name, so a connect thread of another client of
        the process with the same client ID is returned as well (another connection with the same client ID would
        take over the session at the broker anyway): it only keeps this client from connecting until it ended
    */
    list<object> getConnectThreads(object ac) {
        string name = "MQTT Con: " + ac.getClientId();
        list<object> rv = ();
        foreach object t in (load_class("java/lang/Thread").getMethod("getAllStackTraces").invoke(NOTHING).keySet()
            .toArray()) {
            if (t.getName() == name && t.isAlive()) {
                rv += t;
            }
        }
        return rv;
    }

    #! Returns an accessible field
    private:internal static object field(string cls, string name) {
        object f = load_class(cls).getDeclaredField(name);
        f.setAccessible(True);
        return f;
    }
}

#! The automatic reconnect cycle of a shared MQTT client with the \c auto_reconnect option (qore#9471)
/** The module reconnects the client itself; Paho's own automatic reconnect is never enabled.  Paho 1.2.5 starts its
    reconnect cycle on the thread that handles the loss of the connection, after the client's disconnected callback,
    with a reconnect callback that captured the option when the client connected: a release on another thread can
    run completely in between (it cannot retract the callback once Paho called it), and the cycle then creates a
    non-daemon \c "MQTT Reconnect" timer thread after the release, which waits forever and keeps the process from
    exiting.  Paho has no lock that serializes the start of its cycle with a shutdown.

    Here the start of a cycle (lost()), the start of each reconnect attempt, and the release (close()) are
    serialized by this object's lock and its \c closed flag, so that the release always wins:
    - lost() starts no cycle after the release
    - an attempt checks the flag and starts the connect under the lock, so none starts after the release; an
      attempt started before it is connecting when the release aborts the client's connect
      (\c disconnectForcibly() and \c close(), after close()); if Paho's connect thread had not opened its network
      connection yet, it can still open it, but Paho does not send the CONNECT packet then (the aborted client's
      token store refuses it), and the socket and Paho's threads of that connect, which are daemon threads, are
      left behind
    - the result of an attempt after the release is ignored: the release is the only code that disconnects or closes
      the client (one that the attempt connected before the release is disconnected by it; closing it here too
      would race the release's disconnect, which Paho can then leave waiting forever)
    - the release shuts down the executor of the cycle, which removes its scheduled attempt and watchdog, so its
      thread ends

    Each loss of the connection (re)starts the cycle with the initial delay (Paho also starts its cycle on each loss,
    but with the delay that its last cycle reached, when a connect outside of its cycle connected the client), and
    supersedes an attempt that is in progress (an attempt generation): a loss proves that the attempt is over, but Paho
    can drop its result (the token of a CONNACK that was queued for the callback thread when the connection was lost
    again is not reported), so the cycle does not wait for it; a result of a superseded attempt is ignored.  An error of
    the cycle (in its task, or in the handling of a result) ends the cycle, and is reported to the error handlers of the
    providers that started their events, or, if there are none, logged with the client's logger; a later loss of the
    connection starts a new cycle.  A connect that Paho refuses to start (for example, while a provider connects the
    client) is retried with the next delay, and logged as a warning once after each loss of the connection.

    Paho has no timeout for the CONNACK of a connect (its connection timeout covers only the network connection,
    and its pings start after the CONNACK), so a connect to a server that accepts the network connection but never
    answers waits forever, also with Paho's own reconnect.  Each attempt therefore has a watchdog after the client's
    connection timeout (\c connect_timeout, 30 seconds by default; none if it is 0), which bounds the whole connect
    of an attempt: the network connection, the TLS handshake and the CONNACK (Paho applies the connection timeout
    to the network connection, and again as the read timeout of each step of the TLS handshake, so no margin would
    bound a slow handshake either).  If the attempt's connect is still in progress then, the watchdog aborts it as
    the release does (forced disconnect without a DISCONNECT packet, without closing the client), and schedules the
    next attempt with the next delay.  An abort during the CONNACK wait (the common case) neither makes Paho go on
    with the next server URI nor reports a result (Paho drops the connect's token).  An abort before the CONNECT was
    sent (while Paho's connect thread opens the network connection or makes the TLS handshake) does not stop Paho's
    connect thread: it goes on, fails, and ends (Paho then goes on with the next server URI or reports the failure,
    unless the abort's shutdown of the connection still runs, which makes Paho drop the failure).  The connect
    threads of the client that are alive after an abort are kept, and while one of them is alive, no connect is
    started (a provider's connect is refused with \c MQTT-CONNECT-REFUSED, and an attempt is made again with the
    next delay), as the thread would tear down or take over a connect started in the meantime, whose result Paho
    would then never report.  The threads are read after the abort, so a connect to the next server URI that Paho
    started between the watchdog's check and the abort is kept as well (the bundled Paho client names a connect
    thread when it creates it, so a thread that did not run yet is found too); one that Paho starts after the
    abort, after a failure, is a connect in progress that was not aborted.  With several server
    URIs (\c server_uris), Paho goes on with the next URI itself when a connect fails; the failure of each URI's
    connect reaches only Paho's own connect listener, and the attempt's listener hears only the result of the last
    connect of the URI list.  Paho's connect to the next URI after an aborted connect is not the attempt's any more,
    and it refuses the next attempt (connect in progress): an attempt that is refused so while the client is still
    connecting and no provider connects it adopts that connect, so that its watchdog bounds it, and the result that
    Paho reports to the listener of the attempt that started the first connect is the adopting attempt's result (a
    success ends the cycle, and a failure schedules the next attempt with the next delay).  An attempt that is
    refused while a provider connects the client is made again with the next delay.

    The watchdog never aborts a provider's connect: it checks that no provider connects the client and that the
    client is connecting, and flags the abort, with the lock of the providers' connects held; the abort itself
    runs without any lock.  A provider's connect that starts while the abort is flagged is refused at once with
    \c MQTT-CONNECT-REFUSED (in that window Paho itself refuses a connect as in progress or disconnecting), and
    can be made again; a connect that is refused so never waits.  The lock of the providers' connects is the
    innermost lock: while it is held, no other lock is taken, no user code runs, and Paho and Java are only asked
    whether the client is connecting, which takes only Paho's own state monitor (never held while Paho calls out or
    waits), and whether a thread is alive.  Paho
    1.2.5's abort does not wait for its threads (it only flags its callback, receiver and sender threads to stop),
    and it reports no loss for a forced disconnect, so no handler of the providers' events runs on the watchdog's
    thread during the abort.

    A release at the same time as an abort either closes the client after the abort (Paho defers the close of a
    client that is disconnecting), or closes it before the abort, which then fails or returns early: either way the
    client is released, its threads are stopped, and nothing refers to it any more, so this is harmless.  If the
    CONNACK of the attempt arrives between the watchdog's check that the client is connecting and the abort, the
    abort closes the connection that just came up without a DISCONNECT packet (the broker publishes the client's Will
    message); Paho reports no loss for it, so the providers see the connected event, and then the connected event of
    the next attempt, which the watchdog schedules with the next delay.

    The result of an attempt that Paho reports on the thread that starts the connect (when it fails to start the
    connect in a way that it reports to the listener) is handled after the lock is released, so that the result's
    handling, and the report of an error, run without the lock.

    An attempt uses Paho's asynchronous connect, as Paho's own reconnect does, so no thread waits for it: Paho can
    leave the token of a connect that a forced disconnect aborted without a result (\c ClientComms.handleOldTokens()
    keeps only one connect or disconnect token to notify), and a thread that waited for it would wait forever.

    The cycle waits 1 second before its first attempt, and doubles the delay after each failed attempt, up to the
    client's \c max_reconnect_delay; unlike Paho, whose doubling can exceed \c max_reconnect_delay, the delay is
    capped at it (see getNextDelay()).  A successful attempt ends the cycle.  The thread of the cycle, named
    \c "MQTT Reconnect: <client ID>" as Paho's, is a daemon thread, which does not keep the process from exiting;
    Paho's receiver, sender and callback threads of a connection that the cycle made are created from it, and are
    daemon threads as well; Paho's \c "MQTT Ping" timer thread, which it creates on the CONNACK of each connection,
    is not, but Paho cancels it when the connection is shut down (also by the release), so it ends.  A Java thread
    is used, as the module loads in Programs that may not start threads (\c PO_NO_THREAD_CONTROL).

    The release checks if the client is connected before it disconnects it: a CONNACK of an attempt that arrives
    in between makes it close a connection that is established without a DISCONNECT packet, so the broker publishes
    the client's Will message.

    A connect after the first loss that started a cycle is reported as a reconnect in the connected event, as Paho
    did with its automatic reconnect.  As with Paho's automatic reconnect, the subscriptions are not made again by
    the reconnect: the next provider that starts its events subscribes again (see MqttCallbackDispatcher).

    Paho's asynchronous client is reached with Java reflection (Paho 1.2.5: \c MqttClient.aClient), and held with a
    Java weak reference: the client's callback calls the dispatcher, which holds this object, so a strong reference
    would make a cycle of global references that keeps the client alive.  While an attempt is in progress, Paho
    holds its listener, which holds this object strongly, until it reports the result (or until Java collects the
    client with a token that Paho never completes).
*/
class MqttReconnector {
    #! The delay before the first reconnect attempt of a cycle, in milliseconds
    const InitialDelay = 1000;

    #! The reason code of Paho's error for a connect while a connect is in progress
    const ConnectInProgress = 32110;

    private:internal {
        #! Paho's asynchronous client of the client, held weakly
        WeakReference async_ref;

        #! The connection options of the client, with Paho's automatic reconnect disabled
        MqttConnectionOptions opts;

        #! The name of the thread of the cycle
        string thread_name;

        #! The maximum delay between the reconnect attempts, in milliseconds
        int max_delay;

        #! The delay before the next reconnect attempt, in milliseconds
        int delay = InitialDelay;

        #! Set when the client is released: no cycle and no attempt is started after that
        bool closed = False;

        #! Set by the first loss of the connection that starts a cycle: the connects after it are reconnects
        bool reconnecting = False;

        #! The attempt generation: increased by each loss of the connection and by the end of a cycle, so that the
        #! result of an attempt of an earlier generation is ignored
        int generation = 0;

        #! The number of the attempt that is scheduled last; an attempt that was scheduled before does not run
        int sched_id = 0;

        #! The executor of the running cycle, if any
        *object executor;

        #! The scheduled attempt, which a new schedule cancels
        *object pending;

        #! The dispatcher of the client's callbacks while a cycle runs, which reports an error of the cycle
        *MqttCallbackDispatcher reporter;

        #! The client's logger: logs an error of the cycle that no provider's error handler receives
        *LoggerInterface logger;

        #! If a refused connect was logged since the last loss of the connection
        bool refused_logged = False;

        #! The number of the attempt whose connect is in progress, which its watchdog aborts; 0 if none
        int attempt_id = 0;

        #! The number of the last attempt whose connect was started
        int attempt_seq = 0;

        #! The timeout of an attempt's connect, in milliseconds: the client's connection timeout; 0: none
        int timeout_ms;

        #! The thread that starts a connect, while it starts it: a result that Paho reports on it is deferred
        int sync_tid = 0;

        #! The result of an attempt that Paho reported on the thread that starts its connect
        *bool sync_result;

        #! The \c comms field of Paho's asynchronous client, which tells if a connect is in progress
        MqttPahoComms paho();

        #! The number of connects of providers in progress
        int provider_connects = 0;

        #! The number of the last attempt of the cycle that started a connect: Paho reports the result of the
        #! connects to the next server URIs that it starts itself after it to that attempt's listener
        int last_started_aid = 0;

        #! The number of the attempt whose listener reports the result of the connect that the current attempt
        #! adopted; 0 if none
        int chain_aid = 0;

        #! Set while the watchdog aborts a connect: a provider's connect is refused meanwhile
        bool aborting = False;

        #! Paho's connect threads that were alive after an abort: a connect is refused until they ended
        /** A forced disconnect does not stop a connect thread that has not sent its CONNECT yet; it goes on later,
            and takes over or tears down a connect that started in the meantime, whose result Paho then never reports
        */
        list<object> stale_threads = ();

        #! Serializes \c provider_connects, \c aborting and \c stale_threads
        /** The innermost lock of the object: while it is held, no other lock of the module is taken, no user code
            runs, and Paho and Java are only read: whether the client is connecting, which takes only Paho's
            connection-state monitor, which Paho never holds while it calls out or waits, and whether a thread is
            alive, which takes no lock.  So it can be taken with any other lock held, on any thread, and no lock
            order depends on the thread that takes it (the attempts take it with the object's lock held)
        */
        Mutex pc_lck();

        #! A test hook, called with a step and an optional value
        /** The steps:
            - \c "schedule": with the lock held, when an attempt is scheduled; the value is its delay in milliseconds
            - \c "attempt": by the thread of the cycle, before an attempt takes the lock and checks if the client was
              released
            - \c "connect": with the lock held, after an attempt checked if the client was released, before it
              connects (the test of a release before an attempt checks that no attempt reaches it after the
              release)
            - \c "result": without the lock, before the result of an attempt is handled; the value is @ref True if
              the attempt connected the client.  Called by the thread that reports the result (Paho's callback
              thread or connect thread), or by the thread of the cycle when Paho refused to start the connect, or
              reported its result on the thread that starts it
            - \c "done": without the lock, when the result of an attempt was handled
            - \c "timeout": without the lock, by the thread of the cycle, when an armed watchdog of an attempt runs,
              before it takes the lock again and checks if the attempt's connect is still in progress
            - \c "adopt": with the lock held, when an attempt that a connect in progress refused adopts that connect
              (Paho's connect to the next server URI), and arms its watchdog for it

            Not an API: only trusted code can set it, with the reflection module (test/MqttDataProvider.qtest uses it
            to release the client while an attempt starts or reports its result); it must not wait for a release when
            it is called with the lock held
        */
        *code reconnect_hook;

        #! Serializes the start of a cycle, the start of the attempts and the release; recursive, as Paho can report
        #! the failure of a connect on the thread that starts it
        Gate lck();
    }

    #! Creates the object for the given client and its options; Paho's automatic reconnect is disabled in the options
    /** @throw an error of the reflection that reaches Paho's asynchronous client
    */
    constructor(MqttClient client, MqttConnectionOptions opts) {
        async_ref = new WeakReference(paho.getAsyncClient(client));
        self.opts = opts;
        max_delay = opts.getMaxReconnectDelay();
        timeout_ms = opts.getConnectionTimeout() * 1000;
        thread_name = "MQTT Reconnect: " + client.getClientId();
        opts.setAutomaticReconnect(False);
    }

    #! Sets the client's logger, which logs an error of the cycle that no provider's error handler receives
    setLogger(*LoggerInterface logger) {
        lck.enter();
        on_exit lck.exit();
        self.logger = logger;
    }

    #! Returns @ref True if a loss of the connection started a cycle: a connect after it is a reconnect
    bool isReconnecting() {
        lck.enter();
        on_exit lck.exit();
        return reconnecting;
    }

    #! Returns the delay after a failed reconnect attempt: doubled, up to the maximum delay
    /** As Paho, a delay that reached the maximum delay is not increased, and a maximum delay below the initial delay
        keeps the initial delay; unlike Paho, a doubled delay does not exceed the maximum delay
    */
    static int getNextDelay(int delay, int max_delay) {
        return delay < max_delay ? min(delay * 2, max_delay) : delay;
    }

    #! Starts the reconnect cycle after the connection was lost, or starts it again; called after the client's
    #! disconnected callback
    /** No cycle is started after the release.  A running cycle is started again with the initial delay, and an
        attempt that is in progress is superseded; an error ends the cycle, and is reported; no error is raised

        @param reporter the dispatcher of the client's callbacks, which reports an error of the cycle
    */
    lost(MqttCallbackDispatcher reporter) {
        *hash<ExceptionInfo> err;
        *MqttCallbackDispatcher r;
        *LoggerInterface l;
        {
            lck.enter();
            on_exit lck.exit();
            if (closed) {
                return;
            }
            reconnecting = True;
            ++generation;
            attempt_id = 0;
            chain_aid = last_started_aid = 0;
            # a refused attempt is logged once after each loss
            refused_logged = False;
            try {
                if (!executor) {
                    string name = thread_name;
                    object tf = implement_interface(new QoreInvocationHandler(
                        auto sub (Method m, *list<auto> args) {
                            if (m.getName() != "newThread") {
                                return;
                            }
                            auto t = new Jni::java::lang::Thread(args[0], name);
                            t.setDaemon(True);
                            return t;
                        }), load_class("java/util/concurrent/ThreadFactory"));
                    ScheduledThreadPoolExecutor ex(1, tf);
                    # the release removes the scheduled attempt
                    ex.setExecuteExistingDelayedTasksAfterShutdownPolicy(False);
                    ex.setRemoveOnCancelPolicy(True);
                    executor = ex;
                }
                self.reporter = reporter;
                delay = InitialDelay;
                scheduleAttempt(InitialDelay);
            } catch (hash<ExceptionInfo> ex) {
                err = ex;
                r = endCycle(reporter);
                l = logger;
            }
        }
        if (err) {
            MqttReconnector::report(r, l, MqttReconnector::getCycleErrorMessage(err));
        }
    }

    #! Stops the cycle when the client is released; no cycle and no attempt is started after this call
    /** An attempt that was started before is connecting the client then, and the release aborts it.  The client's
        logger is dropped, so that the client's callback, which Java holds, does not keep it
    */
    close() {
        lck.enter();
        on_exit lck.exit();
        closed = True;
        remove logger;
        endCycle();
    }

    #! Schedules an attempt of the cycle after the given delay; called with the lock held and a running cycle
    /** The attempt that was scheduled before, if any, is cancelled, and does not run if it has started already
    */
    private:internal scheduleAttempt(int d) {
        int id = ++sched_id;
        int gen = generation;
        MqttReconnector rc = self;
        # an error of the task, which the executor would ignore, ends the cycle and is reported
        Runnable t = cast<Runnable>(implement_interface(new QoreInvocationHandler(
            sub (Method m, *list<auto> args) {
                if (m.getName() == "run") {
                    try {
                        rc.attempt(id);
                    } catch (hash<ExceptionInfo> ex) {
                        rc.cycleFailed(ex, gen);
                    }
                }
            }), load_class("java/lang/Runnable")));
        *object p = remove pending;
        if (p) {
            p.cancel(False);
        }
        pending = executor.schedule(t, d, TimeUnit::MILLISECONDS);
        if (reconnect_hook) {
            reconnect_hook("schedule", d);
        }
    }

    #! Arms the watchdog of the attempt in progress; called with the lock held and a running cycle
    /** Paho has no timeout for the CONNACK of a connect: its connection timeout covers only the network connection,
        so that a connect to a server that accepts the connection but never answers waits forever
    */
    private:internal scheduleWatchdog() {
        int aid = attempt_id;
        int gen = generation;
        MqttReconnector rc = self;
        # an error of the task, which the executor would ignore, ends the cycle and is reported
        Runnable t = cast<Runnable>(implement_interface(new QoreInvocationHandler(
            sub (Method m, *list<auto> args) {
                if (m.getName() == "run") {
                    try {
                        rc.attemptTimedOut(aid);
                    } catch (hash<ExceptionInfo> ex) {
                        rc.cycleFailed(ex, gen);
                    }
                }
            }), load_class("java/lang/Runnable")));
        executor.schedule(t, timeout_ms, TimeUnit::MILLISECONDS);
    }

    #! Returns @ref True if Paho's asynchronous client is connecting
    private:internal bool isConnecting(object ac) {
        return paho.isConnecting(ac);
    }

    #! Ends the cycle; called with the lock held
    /** A result of an attempt of the cycle is ignored after this

        @param r the dispatcher that reports an error of the cycle, if the cycle has none yet

        @return the dispatcher that reports an error of the cycle, if any
    */
    private:internal *MqttCallbackDispatcher endCycle(*MqttCallbackDispatcher r) {
        ++generation;
        attempt_id = 0;
        chain_aid = last_started_aid = 0;
        r = (remove reporter) ?? r;
        remove pending;
        *object ex = remove executor;
        if (ex) {
            # the scheduled attempt and watchdog are removed, and the thread ends when it is idle
            ex.shutdown();
        }
        return r;
    }

    #! Starts a reconnect attempt; runs in the thread of the cycle
    /** An error ends the cycle (see cycleFailed())

        @param id the number of the scheduled attempt: an attempt that a later schedule superseded does not run
    */
    private:internal attempt(int id) {
        if (reconnect_hook) {
            reconnect_hook("attempt");
        }
        int gen;
        int aid;
        *hash<ExceptionInfo> refused;
        *bool sync_ok;
        bool log_refused;
        *LoggerInterface l;
        {
            lck.enter();
            on_exit lck.exit();
            if (closed || id != sched_id) {
                return;
            }
            remove pending;
            *object ac = async_ref.get();
            # a client that is connected (by a provider) or that Java collected ends the cycle
            if (!ac || ac.isConnected()) {
                endCycle();
                return;
            }
            gen = generation;
            aid = attempt_id = ++attempt_seq;
            if (reconnect_hook) {
                reconnect_hook("connect");
            }
            # the listener holds this object until Paho reports the result; an error of the handling of the result,
            # which Paho would ignore, ends the cycle and is reported
            MqttReconnector rc = self;
            object listener = implement_interface(new QoreInvocationHandler(
                sub (Method m, *list<auto> args) {
                    string name = m.getName();
                    if (name != "onSuccess" && name != "onFailure") {
                        return;
                    }
                    # a result that Paho reports on the thread that starts the connect is handled after the lock is
                    # released
                    if (rc.deferSyncResult(name == "onSuccess")) {
                        return;
                    }
                    try {
                        rc.attemptDone(name == "onSuccess", gen, aid);
                    } catch (hash<ExceptionInfo> ex) {
                        rc.cycleFailed(ex, gen);
                    }
                }), load_class("org/eclipse/paho/mqttv5/client/MqttActionListener"));
            # the connect is started with the lock held, so that a release after this point finds the client
            # connecting, and aborts the connect
            sync_tid = gettid();
            remove sync_result;
            try {
                # a connect that Paho would never complete is not started
                *string why = connectBlocker();
                if (why) {
                    throw "MQTT-CONNECT-REFUSED", why;
                }
                ac.connect(opts, NOTHING, listener);
            } catch (hash<ExceptionInfo> ex) {
                # the connect was refused; Paho calls no listener then
                refused = ex;
            }
            sync_tid = 0;
            sync_ok = remove sync_result;
            if (!refused && !exists sync_ok) {
                # the connect is in progress
                last_started_aid = aid;
                if (timeout_ms > 0) {
                    scheduleWatchdog();
                }
                return;
            }
            if (refused && reconnect_hook) {
                reconnect_hook("refused");
            }
            # a connect in progress that no provider makes is Paho's connect to the next server URI after a connect
            # of an earlier attempt failed or was aborted: the attempt adopts it, so that its watchdog bounds it, and
            # its result, which Paho reports to the listener of the attempt that started the first connect, is the
            # attempt's result.  The client is still connecting when the attempt adopts the connect: a connect that
            # ended since it refused the attempt reported its result already, so the attempt is made again
            if (refused && timeout_ms > 0 && !providerConnects() && refused.arg instanceof MqttException
                && cast<MqttException>(refused.arg).getReasonCode() == ConnectInProgress && isConnecting(ac)) {
                # the connect is attributed to the chain of the last attempt of the cycle that started a connect,
                # which is the only source of a connect in progress that no provider makes; a result that does not
                # come from that chain (or no such attempt: chain_aid 0) is not routed, and the attempt's watchdog
                # bounds the attempt then
                chain_aid = last_started_aid;
                if (reconnect_hook) {
                    reconnect_hook("adopt");
                }
                scheduleWatchdog();
                return;
            }
            if (refused) {
                log_refused = !refused_logged;
                refused_logged = True;
                l = logger;
            }
        }
        if (log_refused && l) {
            try {
                l.warn("MQTT: A reconnect attempt of the client could not be started; it is made again: %s: %s",
                    refused.err, refused.desc);
            } catch (hash<ExceptionInfo> ex) {
                # the warning cannot be logged; the attempt is made again
            }
        }
        attemptDone(sync_ok ?? False, gen, aid);
    }

    #! Records the result of an attempt that Paho reports on the thread that starts its connect
    /** @return @ref True if the result was recorded: the attempt handles it after it released the lock
    */
    private:internal bool deferSyncResult(bool ok) {
        lck.enter();
        on_exit lck.exit();
        if (!sync_tid || sync_tid != gettid()) {
            return False;
        }
        sync_result = ok;
        return True;
    }

    #! Records the result of a reconnect attempt; called by Paho, or after a connect that Paho refused
    /** The result of an attempt after the release is ignored: the release disconnects a client that the attempt
        connected before it; so is the result of an attempt that a loss of the connection, its watchdog or the end of
        the cycle superseded.  Called without the lock

        @param ok @ref True if the attempt connected the client
        @param gen the attempt generation when the attempt started
        @param aid the number of the attempt
    */
    private:internal attemptDone(bool ok, int gen, int aid) {
        if (reconnect_hook) {
            reconnect_hook("result", ok);
        }
        on_exit if (reconnect_hook) {
            reconnect_hook("done", ok);
        }
        lck.enter();
        on_exit lck.exit();
        if (closed || gen != generation) {
            return;
        }
        # the result of the current attempt, or of the connect that it adopted
        if (!attempt_id || (aid != attempt_id && aid != chain_aid)) {
            return;
        }
        # the attempt is over, so its watchdog does nothing
        attempt_id = 0;
        chain_aid = 0;
        # a successful attempt ends the cycle
        if (ok) {
            endCycle();
            return;
        }
        delay = getNextDelay(delay, max_delay);
        scheduleAttempt(delay);
    }

    #! Aborts an attempt whose connect did not complete within the connection timeout, and schedules the next one;
    #! runs in the thread of the cycle
    /** The attempt is over first, so that the result that Paho reports for the aborted connect is ignored.  A
        connect is aborted only if the client is connecting and no provider connects it: the check flags the abort
        with the lock of the providers' connects held, so that a provider's connect that starts until the abort is
        done is refused (Paho never reports the result of a connect that a forced disconnect aborted, and the
        provider would wait for it forever); the abort runs without any lock.  Paho's connect threads of the client
        that are alive after the abort are kept: a connect thread outlives an abort before it sent its CONNECT, and
        no connect is started until it ended.  An attempt that connected the client in the meantime ends the
        cycle.  If the CONNACK arrives between the check and the abort, the abort closes that connection without a
        DISCONNECT packet (the broker publishes the client's Will message); Paho reports no loss for it, and the
        next attempt reconnects the client

        @param aid the number of the attempt
    */
    private:internal attemptTimedOut(int aid) {
        {
            lck.enter();
            on_exit lck.exit();
            if (closed || aid != attempt_id) {
                return;
            }
        }
        if (reconnect_hook) {
            reconnect_hook("timeout");
        }
        object ac;
        int gen;
        {
            lck.enter();
            on_exit lck.exit();
            if (closed || aid != attempt_id) {
                return;
            }
            *object a = async_ref.get();
            if (!a || a.isConnected()) {
                endCycle();
                return;
            }
            attempt_id = 0;
            chain_aid = 0;
            ac = a;
            gen = generation;
        }
        # the check and the start of the abort are atomic for the providers' connects: one that starts after the
        # check is refused until the abort is done; no lock is held during the abort (Paho's abort waits for none of
        # its threads, but it is a call out of the module)
        bool abort;
        {
            pc_lck.lock();
            on_exit pc_lck.unlock();
            # the flag is set after the last read that can fail
            if (!provider_connects && isConnecting(ac)) {
                abort = aborting = True;
            }
        }
        if (abort) {
            # Paho's connect threads that are alive after the abort
            list<object> alive = ();
            on_exit {
                pc_lck.lock();
                aborting = False;
                stale_threads += alive;
                pc_lck.unlock();
            }
            if (reconnect_hook) {
                reconnect_hook("abort");
            }
            try {
                ac.disconnectForcibly(0, 0, False);
            } catch (hash<ExceptionInfo> ex) {
                # the client was released and closed in the meantime, or the connect ended
            }
            # a connect thread that is alive now outlived the abort (it had not sent its CONNECT, or Paho started it
            # for the next server URI between the check and the abort); a thread that Paho starts after this is the
            # connect to the next URI after a failure, which is not aborted
            try {
                alive = paho.getConnectThreads(ac);
            } catch (hash<ExceptionInfo> ex) {
                # no thread can be read (the client was released and closed in the meantime)
            }
        }
        lck.enter();
        on_exit lck.exit();
        # nothing is done after the release, a loss of the connection or the end of the cycle
        if (closed || gen != generation) {
            return;
        }
        if (ac.isConnected()) {
            endCycle();
            return;
        }
        delay = getNextDelay(delay, max_delay);
        scheduleAttempt(delay);
    }

    #! Returns why a connect cannot be started now, if it cannot
    private:internal *string connectBlocker() {
        pc_lck.lock();
        on_exit pc_lck.unlock();
        return connectBlockerIntern();
    }

    #! Returns why a connect cannot be started now because of an abort, if it cannot; called with pc_lck held
    private:internal *string connectBlockerIntern() {
        if (aborting) {
            return "the automatic reconnect is aborting a reconnect attempt's connect that did not complete within "
                "the connection timeout";
        }
        if (stale_threads) {
            stale_threads = (select stale_threads, $1.isAlive()) ?? ();
            if (stale_threads) {
                return "Paho's connect thread of an aborted reconnect attempt is still opening its network connection";
            }
        }
    }

    #! Returns the number of connects of providers in progress
    private:internal int providerConnects() {
        pc_lck.lock();
        on_exit pc_lck.unlock();
        return provider_connects;
    }

    #! Records that a provider connects the client, or that its connect ended
    /** A connect in progress that refuses an attempt is adopted by the attempt only if no provider connects the
        client, and the watchdog aborts a connect only if no provider connects the client

        @throw MQTT-CONNECT-REFUSED the watchdog is aborting a reconnect attempt's connect; the connect can be made
        again
    */
    providerConnecting(bool connecting) {
        # not the object's lock, which an attempt holds while it starts its connect in Paho
        pc_lck.lock();
        on_exit pc_lck.unlock();
        if (connecting) {
            # Paho refuses a connect in this window as well (connect in progress, or disconnecting); a provider's
            # connect that started now would be aborted, and Paho would never report its result
            *string why = connectBlockerIntern();
            if (why) {
                throw "MQTT-CONNECT-REFUSED", "the client cannot connect now: " + why + "; the connect can be made "
                    "again";
            }
            ++provider_connects;
        } else {
            --provider_connects;
        }
    }

    #! Ends the cycle after an error, which is reported; no error is raised
    /** A later loss of the connection starts a new cycle.  Called without the lock

        @param ex the error
        @param gen the attempt generation of the task or the attempt that raised the error: an error of a superseded
        one does not end the cycle; if not given, the error ends the running cycle
    */
    private:internal cycleFailed(hash<ExceptionInfo> ex, *int gen) {
        *MqttCallbackDispatcher r;
        *LoggerInterface l;
        try {
            lck.enter();
            on_exit lck.exit();
            if (closed || (exists gen && gen != generation)) {
                return;
            }
            r = endCycle();
            l = logger;
        } catch (hash<ExceptionInfo> ex1) {
            # the cycle cannot be ended; the error is reported
        }
        MqttReconnector::report(r, l, MqttReconnector::getCycleErrorMessage(ex));
    }

    #! Returns the message of an error that ended the cycle
    private:internal static string getCycleErrorMessage(hash<ExceptionInfo> ex) {
        return sprintf("MQTT: Error in the automatic reconnect of the client; it does not reconnect until it is "
            "connected again and its connection is lost: %s: %s", ex.err, ex.desc);
    }

    #! Reports an error of the cycle to the providers' error handlers, or logs it if no handler received it; called
    #! without the lock; no error is raised
    private:internal static report(*MqttCallbackDispatcher r, *LoggerInterface l, string msg) {
        int n = 0;
        if (r) {
            try {
                n = r.reportError(msg);
            } catch (hash<ExceptionInfo> ex) {
                # the error is logged below
            }
        }
        if (!n && l) {
            try {
                l.error("%s", msg);
            } catch (hash<ExceptionInfo> ex) {
                # the error cannot be reported; the thread of the cycle has no caller
            }
        }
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
        @param reconnector the automatic reconnect cycle of the client, if it has the \c auto_reconnect option
        (qore#9471)
    */
    constructor(*MqttClient manual_client, *MqttReconnector reconnector) {
        if (manual_client) {
            ack_client = new WeakReference(manual_client);
        }
        self.reconnector = reconnector;
    }

    private:internal {
        #! The client whose messages the dispatcher acknowledges, with the \c manual_acks option (qore#6398)
        /** A weak reference: the client owns the Java callback that calls this dispatcher, so a strong reference
            would make a cycle of global references that keeps the client alive
        */
        *WeakReference ack_client;

        #! The automatic reconnect cycle of the client, with the \c auto_reconnect option (qore#9471)
        *MqttReconnector reconnector;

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

        The handlers of a message can return after the connection was lost.  While the client is disconnected, the
        bundled Paho client does not queue the acknowledgment (in Paho 1.2.5, a queued acknowledgment made the next
        connect wait forever).  The handlers can also return after the client connected again (the
        bundled Paho client starts a new callback thread for the new connection while the earlier one still runs a
        handler).  The bundled Paho client does not acknowledge such a message on the new connection, where its
        packet identifier can name another message: an acknowledgment made on the callback thread of an earlier
        connection is dropped (see \c third-party/paho-mqttv5-client in the module's source).  This depends only on
        the thread that dispatched the message, not on the module's connection epoch, which changes also when a late
        loss of the earlier connection is dispatched after the next connection started.  The broker sends a message
        that is not acknowledged again when the client reconnects with the session.
    */
    dispatch(Method method, *list<auto> args) {
        string name = method.getName();
        # a connect after a loss that started the automatic reconnect cycle is a reconnect, as with Paho's own
        # automatic reconnect, which the module does not use (qore#9471)
        if (name == "connectComplete" && !args[0] && reconnector && reconnector.isReconnecting()) {
            args[0] = True;
        }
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
        # the automatic reconnect cycle starts after the handlers of the disconnected event, as with Paho's own
        # automatic reconnect; it does not start if a handler released the client (qore#9471)
        if (reconnector && name == "disconnected") {
            try {
                reconnector.lost(self);
            } catch (hash<ExceptionInfo> ex) {
                reportError(sprintf("MQTT: Error starting the automatic reconnect of the client; it does not "
                    "reconnect until it is connected again and its connection is lost: %s: %s", ex.err, ex.desc));
            }
        }
    }

    #! Reports an error of the client to the registered handlers
    /** @return the number of handlers that the error was reported to
    */
    int reportError(string msg) {
        list<MqttHandlerRegistration> regs;
        {
            lck.lock();
            on_exit lck.unlock();
            regs = handlers.values() ?? ();
        }
        int n = 0;
        foreach MqttHandlerRegistration reg in (regs) {
            try {
                if (reg.reportError(msg)) {
                    ++n;
                }
            } catch (hash<ExceptionInfo> ex) {
                # the error cannot be reported to this handler; the others receive it
            }
        }
        return n;
    }

    #! Acknowledges a QoS 1 message that all the handlers that were given it accepted (qore#6398)
    /** An error is reported to the handlers and not raised: Paho ignores an error that its message callback raises,
        and logs it only at its \c FINE level, so the error would be lost

        Called on the client's callback thread that dispatched the message: the bundled Paho client does not send the
        acknowledgment if that thread belongs to an earlier connection, or while the client is disconnected (see
        dispatch())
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

        #! The automatic reconnect cycle of the client, with the \c auto_reconnect option (qore#9471)
        *MqttReconnector reconnector;

        #! The callback set on the client, which calls the dispatcher; set when the first handler is registered, or
        #! when the client is made with \c auto_reconnect (the cycle starts from its disconnected callback)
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
    /** With the \c auto_reconnect option, the module reconnects the client itself (MqttReconnector), and Paho's own
        automatic reconnect is disabled in the options, as a release cannot stop it reliably (qore#9471); the client's
        callback is set at once then, as the reconnect cycle starts from its disconnected callback, also for a client
        whose providers do not start their events
    */
    constructor(MqttClient client, MqttConnectionOptions opts, bool manual_acks) {
        if (manual_acks) {
            client.setManualAcks(True);
        }
        if (opts.isAutomaticReconnect()) {
            reconnector = new MqttReconnector(client, opts);
        }
        dispatcher = new MqttCallbackDispatcher(manual_acks ? client : NOTHING, reconnector);
        self.client = client;
        self.opts = opts;
        if (reconnector) {
            setCallback();
        }
    }

    #! Disconnects the client if it is connected; called when the last provider that shares it releases it
    /** When the last provider is released on the client's callback thread (an observer stops its events), Paho
        refuses the disconnect there (32107: "Disconnecting is not allowed from a callback method"), so the client is
        disconnected and released by a background thread
    */
    destructor() {
        *LoggerInterface l;
        hash<auto> result;
        on_exit if (!result.handed_over) {
            # a thread that disconnects the client releases it
            delete client;
        }
        *hash<ExceptionInfo> reconnect_err;
        # the client is also closed if the thread was cancelled or a limit of its sandbox has expired, when a lock
        # cannot be taken otherwise: that is delivered afterwards
        defer_thread_cancel(sub () {
            {
                lck.lock();
                on_exit lck.unlock();
                l = logger;
            }
            # no reconnect cycle and no reconnect attempt is started after this, and the thread of a cycle ends
            # (qore#9471)
            if (reconnector) {
                try {
                    Priv::JavaObjectCloser::close(reconnector);
                } catch (hash<ExceptionInfo> ex) {
                    reconnect_err = ex;
                }
            }
            try {
                result = Priv::JavaObjectCloser::close(client, l);
            } catch (hash<ExceptionInfo> ex) {
                result = {"err": ex};
            }
        });
        # the logger is code from outside this module: it is called here, not where the client is closed, and a
        # cancellation or an expired limit ends it as usual
        if (reconnect_err) {
            MqttSharedClient::logReleaseError(client, l, "stopping the automatic reconnect of the client",
                reconnect_err);
        }
        if (result.thread_err && l) {
            l.error("MQTT: Error disconnecting from %y: the client cannot be disconnected on its callback thread, and "
                "no thread could be started to disconnect it: %s: %s", result.uri, result.thread_err.err,
                result.thread_err.desc);
        }
        if (result.err) {
            throw result.err.err, result.err.desc, result.err.arg;
        }
        if (result.disconnected && l) {
            l.debug("MQTT: Disconnected from %y", result.uri);
        }
    }

    #! Disconnects a client that is connected, and closes it otherwise
    /** The operation of Priv::JavaObjectCloser, which calls it also when sandboxed code that a provider was lent to
        releases the client; the logger is not called here

        @param c the client
        @param l the logger for the thread that disconnects the client if this thread cannot

        @return a hash with the following keys:
        - \c uri: the URI of the server with its credentials masked, if the client was connected
        - \c disconnected: @ref True if the client was disconnected
        - \c handed_over: @ref True if a thread of its own disconnects and releases the client
        - \c err: the error of the disconnect, if any
        - \c thread_err: the error of the start of the thread, if any
    */
    static hash<auto> closeClient(MqttClient c, *LoggerInterface l) {
        bool connected;
        try {
            connected = c.isConnected();
        } catch (hash<ExceptionInfo> ex) {
            # the client is closed below
        }
        if (!connected) {
            # not connected: a reconnect attempt that is being made, if any, is aborted; each step is made also if
            # another one failed
            try {
                c.disconnectForcibly(0, 0, False);
            } catch (hash<ExceptionInfo> ex) {
                # the client is not connecting
            }
            try {
                c.close();
            } catch (hash<ExceptionInfo> ex) {
                # the client could not be closed; it is released
            }
            return {};
        }
        hash<auto> rv = {};
        try {
            rv.uri = Priv::ConnectionUrlMasker::maskUrl(c.getServerURI());
            c.disconnect();
            rv.disconnected = True;
        } catch (hash<ExceptionInfo> ex) {
            if (ex.arg instanceof MqttException && cast<MqttException>(ex.arg).getReasonCode() == 32107) {
                # on the callback thread: a Java thread disconnects the client and releases it (not a Qore background
                # thread: the module loads in Programs that may not start threads, PO_NO_THREAD_CONTROL)
                try {
                    MqttSharedClient::disconnectInThread(c, l);
                    rv.handed_over = True;
                    return rv;
                } catch (hash<ExceptionInfo> ex1) {
                    rv.thread_err = ex1;
                }
            }
            MqttSharedClient::abortClient(c);
            rv.err = ex;
        }
        return rv;
    }

    #! Ends the connection of a client that could not be disconnected, and closes the client
    /** Paho's threads of a client that is left connected are not daemon threads of the JVM, so the process could not end.
        This can also be called on the callback thread of the client.  Each step is made also if the other one failed
    */
    private:internal static abortClient(MqttClient c) {
        try {
            # no wait for messages in progress, and at most one second to send the DISCONNECT packet
            c.disconnectForcibly(0, 1000, True);
        } catch (hash<ExceptionInfo> ex) {
            # the client is not connected
        }
        try {
            c.close();
        } catch (hash<ExceptionInfo> ex) {
            # the client could not be closed; it is released
        }
    }

    #! Logs an error of the release of the client; an error of the logger is not raised
    private:internal static logReleaseError(MqttClient c, *LoggerInterface l, string what, hash<ExceptionInfo> ex) {
        if (!l) {
            return;
        }
        try {
            l.error("MQTT: Error %s of %y: %s: %s", what, Priv::ConnectionUrlMasker::maskUrl(c.getServerURI()),
                ex.err, ex.desc);
        } catch (hash<ExceptionInfo> ex1) {
            # the error cannot be logged; the client is released
        }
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
                    MqttSharedClient::disconnectClient(c, bl);
                } catch (hash<ExceptionInfo> ex) {
                    # the thread has no caller: an error of the logger is not raised
                }
            }), load_class("java/lang/Runnable")));
        auto t = new Jni::java::lang::Thread(r, "qore-mqtt-disconnect");
        t.start();
    }

    #! Disconnects the client, logs the result and releases the client; called in a thread of its own
    /** @param c the client
        @param l the logger for the disconnect message
    */
    private:internal static disconnectClient(MqttClient c, *LoggerInterface l) {
        on_exit delete c;
        *string uri;
        try {
            uri = Priv::ConnectionUrlMasker::maskUrl(c.getServerURI());
            c.disconnect();
        } catch (hash<ExceptionInfo> ex) {
            # before the logger is called, which can raise an error
            MqttSharedClient::abortClient(c);
            if (l) {
                l.error("MQTT: Error disconnecting from %y: %s: %s", uri, ex.err, ex.desc);
            }
            return;
        }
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
        # a reconnect attempt that this connect refuses does not adopt it
        if (reconnector) {
            reconnector.providerConnecting(True);
        }
        on_exit if (reconnector) {
            reconnector.providerConnecting(False);
        }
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
        setCallback();
        dispatcher.register(reg, old);
    }

    #! Sets the client's callback, which calls the dispatcher, unless it is set
    private:internal setCallback() {
        lck.lock();
        on_exit lck.unlock();
        if (!exists callback) {
            lang::Class cb_cls = load_class("org/eclipse/paho/mqttv5/client/MqttCallback");
            callback = cast<MqttCallback>(implement_interface(new QoreInvocationHandler(
                \dispatcher.dispatch()), cb_cls));
            client.setCallback(callback);
        }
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

    #! Records the logger of a provider, for the disconnect message and the errors of the automatic reconnect
    setReleaseLogger(*LoggerInterface logger) {
        lck.lock();
        on_exit lck.unlock();
        self.logger = logger;
        if (reconnector) {
            reconnector.setLogger(logger);
        }
    }
}
}

namespace Priv {
#! Closes a client or the automatic reconnect of a client; the operation of JavaObjectCloser in this module
/** @param obj the client or its MqttReconnector
    @param arg the logger for the close of a client, if any

    @return the result of MqttSharedClient::closeClient() for a client
*/
auto sub close_mqtt_object(object obj, auto arg) {
    if (obj instanceof MqttClient) {
        return MqttSharedClient::closeClient(obj, arg);
    }
    obj.close();
}
}

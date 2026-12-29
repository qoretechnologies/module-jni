# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore JakartaJmsDataProvider module definition

/** JmsSessionPool.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! contains all public definitions in the JakartaJmsDataProvider module
public namespace JakartaJmsDataProvider {
#! Thread-safe pool of JMS sessions
/** Provides lazy creation of sessions up to a configurable maximum, with blocking acquire and release.
*/
public class JmsSessionPool {
    private:internal {
        # private:internal: the connection and its sessions are authenticated with the credentials of the provider's
        # creator, so subclasses, which restricted code can declare, cannot read them (qore#7944)

        #! The JMS Connection used to create sessions
        transient Connection jms_conn;

        #! Available sessions
        transient list<Session> available = ();

        #! The sessions that the pool created and has not closed, by their unique hash
        /** Only these are closed as trusted code: release() takes any session, and anyone can create a pool.
            A session that is never released stays here until the pool is closed or deleted
        */
        transient hash<string, Session> own_sessions();

        #! The URL of the connection, by which the credentials in the errors of the broker client are masked
        transient *string url;
    }

    private {
        #! Session acknowledgment mode
        int ack_mode;

        #! Maximum number of sessions
        int max_sessions;

        #! Number of sessions currently created (available + checked out)
        int created_count = 0;

        #! Mutex for thread safety
        Mutex m();

        #! Condition for waiting on session availability
        Condition cond();

        #! Whether the pool has been closed
        bool closed = False;
    }

    #! Creates the session pool
    /** @param jms_conn the JMS Connection to use for creating sessions
        @param ack_mode the session acknowledgment mode
        @param max_sessions the maximum number of sessions in the pool
        @param url the URL of the connection, by which the credentials in the errors of the broker client are masked
        (qore#9296)
    */
    constructor(Connection jms_conn, int ack_mode, int max_sessions = 4, *string url) {
        self.jms_conn = jms_conn;
        self.url = url;
        self.ack_mode = ack_mode;
        self.max_sessions = max_sessions;
    }

    #! Refused: its sessions have a single owner
    /** @throw JMS-COPY-ERROR the pool cannot be copied
    */
    copy() {
        throw "JMS-COPY-ERROR", sprintf("a %s cannot be copied: its sessions have a single owner", self.className());
    }

    #! Acquires a session from the pool, blocking if necessary
    /** @param timeout_ms maximum time to wait in milliseconds; -1 for infinite

        @return the acquired session

        @throw JMS-SESSION-POOL-ERROR if the pool is closed or timeout expires
    */
    Session acquire(int timeout_ms = 5000) {
        AutoLock al(m);
        if (closed) {
            throw "JMS-SESSION-POOL-ERROR", "session pool is closed";
        }

        # try to get from available pool first
        if (available.size()) {
            return shift available;
        }

        # create a new session if under the limit
        if (created_count < max_sessions) {
            ++created_count;
            # unlock while creating the session since it may block
            al.unlock();
            try {
                # a client can connect when a session is created: its error is given with the URL masked (qore#9296)
                Session session = Priv::ConnectionUrlMasker::call(auto sub () {
                    return jms_conn.createSession(ack_mode);
                }, url);
                defer_thread_cancel(sub () {
                    AutoLock own_al(m);
                    own_sessions{session.uniqueHash()} = session;
                });
                return session;
            } catch (hash<ExceptionInfo> ex) {
                al.lock();
                --created_count;
                rethrow;
            }
        }

        # wait for a session to become available; poll with 500ms intervals
        # for cooperative cancellation support
        *date deadline = timeout_ms >= 0 ? now_us() + milliseconds(timeout_ms) : NOTHING;
        while (!available.size()) {
            if (closed) {
                throw "JMS-SESSION-POOL-ERROR", "session pool is closed";
            }
            if (deadline) {
                int remaining_ms = (deadline - now_us()).durationMilliseconds();
                if (remaining_ms <= 0) {
                    throw "JMS-SESSION-POOL-ERROR",
                        sprintf("timeout waiting for a session after %d ms", timeout_ms);
                }
            }
            # use bounded wait for cancellation responsiveness
            cond.wait(m, 500);
            # cancellation point — allows program interrupt / thread cancel to take effect
            al.unlock();
            sleep(0);
            al.lock();
        }
        return shift available;
    }

    #! Releases a session back to the pool
    /** The session is also released if the thread was cancelled or a limit of its sandbox has expired; that is
        delivered afterwards.  If the pool has been closed, the session is closed: one that the pool did not create
        under the sandbox of the calling code

        @param session the session to release
    */
    release(Session session) {
        defer_thread_cancel(sub () {
            AutoLock al(m);
            if (closed) {
                closeSession(session);
                return;
            }
            push available, session;
            cond.signal();
        });
    }

    #! Closes all sessions in the pool
    /** The sessions are also closed if the thread was cancelled or a limit of its sandbox has expired; that is
        delivered afterwards
    */
    close() {
        defer_thread_cancel(sub () {
            AutoLock al(m);
            closed = True;
            foreach Session session in (available) {
                closeSession(session);
            }
            available = ();
            created_count = 0;
            cond.broadcast();
        });
    }

    #! Closes a session; errors are ignored
    /** Must be called with the lock held
    */
    private:internal closeSession(Session session) {
        try {
            if (remove own_sessions{session.uniqueHash()}) {
                Priv::JavaObjectCloser::close(session);
            } else {
                session.close();
            }
        } catch () {
            # ignore
        }
    }

    #! Returns the number of available sessions
    int getAvailableCount() {
        AutoLock al(m);
        return available.size();
    }

    #! Returns the total number of created sessions
    int getCreatedCount() {
        AutoLock al(m);
        return created_count;
    }

    #! Returns True if the pool is closed
    bool isClosed() {
        AutoLock al(m);
        return closed;
    }
}
}

# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore JdbcDataProvider module definition

/** JdbcConnectionCloser.qc Copyright 2026 Qore Technologies, s.r.o.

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


namespace Priv {
#! Closes the JDBC connections of the data providers of this module when the providers are deleted
/** The last reference to a provider can end in code that the host lent the provider to.  If a sandbox that refuses
    uncontrolled APIs governs that code, it governs the destructor of the provider as well, which could then neither roll
    back an open transaction nor close the connection.  So the connection is closed in a capability that the module's
    initialization registers with Qore::SandboxManager::createSystemPolicyCall(), as trusted code, before any caller's
    code runs.  What a caller can make it do is fixed:
    - the capability is held in a private static member of this class, which the module does not export
    - only the destructor of the data provider uses it, with the connection that the provider made
    - it relieves only the code of this module, and only of the refusal of uncontrolled APIs and of external processes,
      which the runtime of the Java classes does not enforce; closing a connection starts no process
    - it ends an open transaction without storing its work, closes the connection and does nothing else; no code and no
      value of a caller is given to it.  The class of the JDBC driver was checked when the connection was made, for the
      code that chose it

    If it cannot be registered, as code under such a sandbox loads the module from outside the module path, or once the
    static members of the module are destroyed at shutdown, a connection is closed under the sandbox of the calling
    code.
*/
class JdbcConnectionCloser {
    private:internal {
        #! The capability
        static *code close_cap;

        #! The connections that are being closed, by the ID that the capability gets, as it takes plain data only
        static hash<string, object> connections();
        static int last_id = 0;
        static Mutex connection_m();
    }

    #! Registers the capability; called by the module's initialization
    static init() {
        if (close_cap) {
            return;
        }
        try {
            close_cap = SandboxManager::createSystemPolicyCall(\JdbcConnectionCloser::closeById(),
                DOM_UNCONTROLLED_API | DOM_EXTERNAL_PROCESS);
        } catch (hash<ExceptionInfo> ex) {
            # not an error of the module: connections are then closed under the sandbox of the calling code
        }
    }

    #! Closes a connection; the work of an open transaction is not stored
    /** A pending cancellation of the thread is delivered after the connection has been closed

        @param connection the \c java.sql.Connection to close

        @throw JNI-ERROR the connection cannot be closed
    */
    static close(object connection) {
        defer_thread_cancel(sub () {
            *code cap = close_cap;
            if (!cap) {
                JdbcQueryExecutor::closeConnection(connection);
                return;
            }
            string id;
            {
                AutoLock al(connection_m);
                id = string(++last_id);
                connections{id} = connection;
            }
            on_exit {
                AutoLock al(connection_m);
                remove connections{id};
            }
            call_function(cap, id);
        });
    }

    #! The operation of the capability
    private:internal static closeById(string id) {
        object connection;
        {
            AutoLock al(connection_m);
            connection = connections{id};
        }
        JdbcQueryExecutor::closeConnection(connection);
    }
}
}

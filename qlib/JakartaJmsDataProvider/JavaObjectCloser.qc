# -*- mode: qore; indent-tabs-mode: nil -*-
#! Closes the Java objects of data providers; the same file is used by several modules

/** JavaObjectCloser.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! Closes the Java objects of this module's data providers when the providers are deleted
/** The last reference to a provider can end in code that the host lent the provider to.  If a sandbox that refuses
    uncontrolled APIs governs that code, it governs the destructor of the provider as well, which could then not close
    the Java object: a connection, a session or a temporary file would stay.  So the object is closed in a capability
    that the module's initialization registers with Qore::SandboxManager::createSystemPolicyCall(), as trusted code,
    before any caller's code runs.  What a caller can make it do is fixed:
    - the capability and its operation are held in private static members of this class, which the module does not
      export, and the operation is set once, by the module's initialization
    - only the module's own classes use it, each with a Java object that it created or holds a share of; an object that
      other code gives the module is closed under the sandbox of the calling code
    - it relieves only the code of this module, and only of the refusal of uncontrolled APIs and of external processes,
      which the runtime of the Java classes does not enforce; closing an object starts no process
    - it closes an object and does nothing else; it calls no code of a caller, so what a module logs about the result
      is logged after it has returned

    If it cannot be registered, as code under such a sandbox loads the module from outside the module path, an object is
    closed under the sandbox of the calling code.  Once the static members of the module are destroyed at shutdown,
    there is no operation any more, and close() does nothing.

    The operation must do its work in static functions of the module: a method of an object that was created while a
    sandbox governed the calling code is governed by that sandbox also here.

    This file is the same in each module that has it, as each module needs a capability of its own.
*/
class JavaObjectCloser {
    private:internal {
        #! The capability
        static *code close_cap;

        #! Closes an object of this module: called with the object and the argument of close(), if any
        static *code operation;

        #! The objects that are being closed and their arguments, by the ID that the capability gets, as it takes plain data only
        static hash<string, hash<auto>> objects();
        static int last_id = 0;
        static Mutex object_m();
    }

    #! Registers the capability; called by the module's initialization
    /** @param op the operation that closes an object of the module; only the first call sets it.  It must be a reference
        to a function or static method: a closure that is made while the module is initialized keeps the restrictions of
        the initialization, and could not call Java without the capability
    */
    static init(code op = \JavaObjectCloser::closeObject()) {
        if (operation) {
            return;
        }
        operation = op;
        try {
            close_cap = SandboxManager::createSystemPolicyCall(\JavaObjectCloser::closeById(),
                DOM_UNCONTROLLED_API | DOM_EXTERNAL_PROCESS);
        } catch (hash<ExceptionInfo> ex) {
            # not an error of the module: objects are then closed under the sandbox of the calling code
        }
    }

    #! Closes an object
    /** A pending cancellation of the thread is delivered after the object has been closed: an object left open would
        keep its connection, its threads or its file

        @param obj the Java object to close
        @param arg an argument for the operations that take one

        @return the result of the operation, if any

        @throw JNI-ERROR the object cannot be closed
    */
    static auto close(object obj, auto arg) {
        return defer_thread_cancel(auto sub () {
            *code cap = close_cap;
            if (!cap) {
                return JavaObjectCloser::closeIntern(obj, arg);
            }
            string id;
            {
                AutoLock al(object_m);
                id = string(++last_id);
                objects{id} = {"obj": obj, "arg": arg};
            }
            on_exit {
                AutoLock al(object_m);
                remove objects{id};
            }
            return call_function(cap, id);
        });
    }

    #! The operation of a module whose objects only have to be closed
    private:internal static closeObject(object obj, auto arg) {
        obj.close();
    }

    #! The operation of the capability
    private:internal static auto closeById(string id) {
        hash<auto> call;
        {
            AutoLock al(object_m);
            call = objects{id};
        }
        return JavaObjectCloser::closeIntern(call.obj, call.arg);
    }

    #! Closes the object with the module's operation; does nothing once the operation is destroyed at shutdown
    private:internal static auto closeIntern(object obj, auto arg) {
        *code op = operation;
        return op ? call_function(op, obj, arg) : NOTHING;
    }
}
}

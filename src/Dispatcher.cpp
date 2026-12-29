//--------------------------------------------------------------------*- C++ -*-
//
//  Qore Programming Language
//
//  Copyright (C) 2016 - 2026 Qore Technologies, s.r.o.
//
//  Permission is hereby granted, free of charge, to any person obtaining a
//  copy of this software and associated documentation files (the "Software"),
//  to deal in the Software without restriction, including without limitation
//  the rights to use, copy, modify, merge, publish, distribute, sublicense,
//  and/or sell copies of the Software, and to permit persons to whom the
//  Software is furnished to do so, subject to the following conditions:
//
//  The above copyright notice and this permission notice shall be included in
//  all copies or substantial portions of the Software.
//
//  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
//  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
//  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
//  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
//  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
//  FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
//  DEALINGS IN THE SOFTWARE.
//
//------------------------------------------------------------------------------
#include "Dispatcher.h"
#include "Array.h"
#include "Globals.h"
#include "Method.h"
#include "QoreToJava.h"
#include "QoreJniClassMap.h"
#include "ql_jni_debug.h"

#include <optional>
#include <utility>

namespace jni {

QoreCodeDispatcher::QoreCodeDispatcher(const ResolvedCallReferenceNode *callback) : callback(callback->refRefSelf()) {
    // Bind to the Program that owns the callback, not the thread-current Program.
    //
    // The callback is executed later on a Java thread, and the Program established for that call
    // determines which Program's JNI class map is used to wrap Java objects passed as arguments.  It
    // must therefore be the Program that imported the Java classes the callback's code was compiled
    // against; binding to any other Program makes the class map build a second QoreClass for the same
    // Java class - and, because that Program's classloader normally cannot see the caller's dynamically
    // added JARs, a class whose dependent types silently degrade to "auto".  Such a class does not
    // compare equal to the one the callback's declared types refer to, so passing an argument to a
    // typed variable fails with a RUNTIME-TYPE-ERROR naming the same class on both sides.
    //
    // getProgram() is not usable here: the thread-current Program during construction is not
    // guaranteed to be the callback's Program (it is the JNI global Java-context Program in some
    // contexts). The Program dependency reference is taken while the callback is known to be alive;
    // callback->getProgram() must not be called later from dispatch(), where it can dangle if the
    // owning Program has been destroyed.
    pgm = this->callback->getProgram();
    if (!pgm) {
        // call references with no owning Program (ex: builtin function references) fall back to the
        // thread-current Program
        pgm = getProgram();
    }
    assert(pgm);
    // A closure can outlive a Program that has already been cleared. Taking a
    // strong reference then would resurrect its zero reference count without
    // restoring the dependency reference released by clear(). Pin the Program's
    // metadata with a dependency reference instead; execution context validation
    // still rejects callbacks into a closed Program.
    pgm->depRef();
    printd(LogLevel, "QoreCodeDispatcher::QoreCodeDispatcher(), this: %p pgm: %p\n", this, pgm);
}

namespace {
thread_local const Dispatcher* release_dispatcher = nullptr;
thread_local ExceptionSink* release_sink = nullptr;
}

DispatcherReleaseScope::DispatcherReleaseScope(const Dispatcher* dispatcher, ExceptionSink& xsink) noexcept
        : prev_dispatcher(release_dispatcher), prev_sink(release_sink) {
    release_dispatcher = dispatcher;
    release_sink = &xsink;
}

DispatcherReleaseScope::~DispatcherReleaseScope() {
    release_dispatcher = prev_dispatcher;
    release_sink = prev_sink;
}

ExceptionSink* DispatcherReleaseScope::sinkFor(const Dispatcher* dispatcher) noexcept {
    return dispatcher == release_dispatcher ? release_sink : nullptr;
}

QoreCodeDispatcher::~QoreCodeDispatcher() {
    ExceptionSink xsink;
    ExceptionSink* report = DispatcherReleaseScope::sinkFor(this);
    destroy(report ? *report : xsink);
    xsink.clear();
}

void QoreCodeDispatcher::destroy(ExceptionSink& xsink) {
    if (!callback) {
        return;
    }
    QoreThreadAttachHelper attach_helper;
    try {
        attach_helper.attach();
    } catch (Exception &e) {
        e.convert(&xsink);
        return;
    }

    printd(LogLevel, "QoreCodeDispatcher::destroy(), this: %p\n", this);
    {
        // the callback is released under the sandbox of the code that created the dispatcher, like its calls
        QoreSandboxCaptureHelper sch(sandbox);
        callback->deref(&xsink);
    }
    callback = nullptr;
    pgm->depDeref();
    pgm = nullptr;
}

//! Returns the boxed class of a primitive return type, or the given class (qore#8253)
static jclass jni_boxed_return_class(Env& env, jclass rtype) {
    static const std::pair<GlobalReference<jclass>*, GlobalReference<jclass>*> boxes[] = {
        {&Globals::classPrimitiveInt, &Globals::classInteger},
        {&Globals::classPrimitiveLong, &Globals::classLong},
        {&Globals::classPrimitiveShort, &Globals::classShort},
        {&Globals::classPrimitiveByte, &Globals::classByte},
        {&Globals::classPrimitiveChar, &Globals::classCharacter},
        {&Globals::classPrimitiveBoolean, &Globals::classBoolean},
        {&Globals::classPrimitiveFloat, &Globals::classFloat},
        {&Globals::classPrimitiveDouble, &Globals::classDouble},
    };
    for (const auto& i : boxes) {
        if (env.isSameObject(rtype, *i.first)) {
            return *i.second;
        }
    }
    return rtype;
}

jobject QoreCodeDispatcher::dispatch(Env& env, jobject proxy, jobject method, jobjectArray jargs) {
    // declared first: a Java exception is raised after everything below has been released
    JniJavaExceptionHolder java_ex(*env);
    // attaches a Java thread to Qore for the call, and detaches it at the end only if it was attached here: a
    // callback on a Java thread can make a Java call that calls back into Qore on the same thread, and the inner
    // callback must leave the thread attached for the outer one.  Hold the shutdown gate across the attach so that
    // qore_cleanup() does not start tearing down Qore between the shutdown check and attaching the thread (qore#9368);
    // the gate is released before entering a Program or running Qore code.
    QoreThreadAttachHelper attach_helper;
    {
        std::shared_lock<std::shared_mutex> gate;
        if (!Globals::enterShutdownGate(gate)) {
            jni_throw_runtime_exception(*env, "could not execute Qore callback; the "
                "Qore library or JNI module has been shut down");
            return nullptr;
        }
        try {
            attach_helper.attach();
        } catch (Exception& e) {
            jni_throw_runtime_exception(*env, "Unable to attach thread to Qore");
            return nullptr;
        }
    }

    QoreJniStackLocationHelper slh;

    // the callback runs under the sandbox of the code that created the dispatcher, whatever thread Java calls it on
    QoreSandboxCaptureHelper sch(sandbox);

    printd(LogLevel, "QoreCodeDispatcher::dispatch(), this: %p pgm: %p\n", this, pgm);

    ExceptionSink xsink;
    JniJavaExceptionTaker java_ex_context(java_ex);
    try {
        // raised before the handlers below run
        JniJavaExceptionHolder call_ex(*env);
        // Our dependency reference keeps the Program metadata alive. The context
        // helper below checks whether the Program still permits execution.
        // callback->getProgram() is unsafe: it can return a dangling pointer
        // when the callback's owning program has been destroyed.
        QoreProgram* pgm = this->pgm;
        // Set up full program context including tlpd for thread pool threads; the Program is entered before its jni
        // data is looked up, as the Program's teardown can destroy the data of a Program that the thread is not in
        // holds the global context Program, if the callback is made in it (qore#6829); declared before the entry,
        // so that the entry is left first
        JniContextProgramHolder ctx_holder;
        std::optional<JniProgramEntryHelper> pctx;
        JniJavaExceptionTaker java_ex_entry(call_ex);
        JniExternalProgramData* jpc = nullptr;
        // a Program with no jni data, also one that has been deleted, whose jni data has been destroyed: the callback
        // is made in the Program that the context falls back to, and the Program is not entered; the registry is
        // read, not the Program's own data, which its teardown can be destroying
        if (!JniExternalProgramData::hasProgramData(pgm)) {
            pgm = nullptr;
        } else {
#ifdef DEBUG
            // a test gate that runs code between the check above and the entry
            if (dbg_jni_context_gate_set.load(std::memory_order_acquire)) {
                dbg_jni_run_context_gate(DbgJniGatePoint::Entry);
            }
#endif
            pctx.emplace(&xsink, pgm);
            if (xsink) {
                // qore#6485: the Program was deleted after the check above, and its teardown destroyed its jni data:
                // the entry was refused for that reason, so the callback is made in the Program that the context
                // falls back to, as for a Program deleted before the call; the data is checked before the entry is
                // released, as a Program that this thread has entered, even in part, keeps its data until then, so
                // another reason (a teardown still in progress, another thread parsing the Program, its entry
                // handler) keeps the exception
                bool deleted = !JniExternalProgramData::hasProgramData(pgm);
                pctx.reset();
                if (!deleted) {
                    QoreToJava::wrapException(env, xsink);
                    return nullptr;
                }
                xsink.clear();
                pgm = nullptr;
            } else {
                // the data exists for the whole callback: the teardown destroys it only after it has refused new
                // entries (an entry made after the check above, once the teardown had started, has failed) and no
                // thread is in the Program
                jpc = jni_get_context_unconditional(pgm, ctx_holder);
            }
        }
        if (!pgm) {
            // the current Program or the Program of the calling code, which do not go away while the thread is in
            // them, or the global Java context Program, which ctx_holder holds (qore#6829)
            jpc = jni_get_context_unconditional(pgm, ctx_holder);
            pctx.emplace(&xsink, pgm);
            if (xsink) {
                QoreToJava::wrapException(env, xsink);
                return nullptr;
            }
        }

        ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), &xsink);
        JniJavaExceptionTaker java_ex_args(call_ex);
        args->push(new QoreObject(QC_METHOD, pgm, new QoreJniPrivateData(method)), &xsink);
        if (jargs) {
            ReferenceHolder<> val(&xsink);
            JniJavaExceptionTaker java_ex_val(call_ex);
            Array::getList(val, env, jargs, env.getObjectClass(jargs), pgm);
            args->push(val.release(), &xsink);
        }

        // Narrow the window between releasing the shutdown gate above and invoking the callback (cleanup can start
        // right after this check).
        if (q_libqore_shutdown() || Globals::isShuttingDown()) {
            jni_throw_runtime_exception(*env, "could not execute Qore callback; the "
                "Qore library or JNI module has been shut down");
            return nullptr;
        }

        ValueHolder qv(callback->execValue(*args, &xsink), &xsink);
        JniJavaExceptionTaker java_ex_rv(call_ex);
        if (xsink) {
            QoreToJava::wrapException(env, xsink);
            return nullptr;
        }
        // the result is converted to the return type of the method, as the proxy casts it to that type (the boxed
        // type of a primitive type): converted as for java.lang.Object, a Qore int would be a java.lang.Long, also
        // for a method returning int (qore#8253); the result for a void method is ignored, as Java ignores it
        LocalReference<jclass> rtype = env.callObjectMethod(method, Globals::methodMethodGetReturnType,
            nullptr).as<jclass>();
        if (env.isSameObject(rtype, Globals::classPrimitiveVoid)) {
            return nullptr;
        }
        // an int or a number for a method returning a floating-point type is converted to a float, as Java widens
        // an integer return value: a handler can return 0 for a method returning double
        qore_type_t t = qv->getType();
        // the proxy unboxes the result for a primitive return type, so the result is converted to the boxed type:
        // a Java object given for it (ex: a java.lang.Integer for a method returning int) is then accepted, as it is
        // an instance of the boxed type, not of the primitive type
        jclass target = jni_boxed_return_class(env, rtype);
        if ((t == NT_INT || t == NT_NUMBER)
            && (env.isSameObject(target, Globals::classDouble) || env.isSameObject(target, Globals::classFloat))) {
            return QoreToJava::toObject(env, QoreValue(qv->getAsFloat()), target, jpc);
        }
        return QoreToJava::toObject(env, *qv, target, jpc);
    } catch (jni::Exception& e) {
        e.convert(&xsink);
        QoreToJava::wrapException(env, xsink);
        return nullptr;
    } catch (QoreStandardException& e) {
        ExceptionSink xsink;
        e.convert(&xsink);
        // the code and the description can be in any encoding
        QoreString errstr(QCS_UTF8);
        errstr.concat("failed to execute Qore callback: ");
        jni_append_utf8(errstr, xsink.getExceptionErr());
        errstr.concat(": ");
        jni_append_utf8(errstr, xsink.getExceptionDesc());
        xsink.clear();
        jni_throw_runtime_exception(*env, errstr);
        return nullptr;
    }
}

} // namespace jni

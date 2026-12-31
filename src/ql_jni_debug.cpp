/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    ql_jni_debug.cpp

    Qore Programming Language JNI Module

    Copyright (C) 2016 - 2026 Qore Technologies, s.r.o.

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

#include "ql_jni_debug.h"

#ifdef DEBUG

#include "Globals.h"
#include "defs.h"
#include "Env.h"
#include "QoreToJava.h"
#include "QoreJniClassMap.h"
#include "JniHandleRegistry.h"
#include "Method.h"
#include "Jvm.h"
#include "jni-module.h"

#include <sys/types.h>
#include <sys/wait.h>
#include <cerrno>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <map>
#include <set>
#include <string>
#include <vector>
#include <mutex>
#include <new>
#include <stdexcept>
#include <string>
#include <thread>
#include <cstring>
#include <cstdio>
#include <cassert>
#include <cstdlib>

//! A string argument of a debug function; no string if the argument is missing or has another type
/** A string of up to six bytes can be stored in the value itself, without a node
*/
class DbgJniStringArg {
public:
    DLLLOCAL DbgJniStringArg(const QoreValue v) : str(v), is_string(v.getType() == NT_STRING) {
    }

    DLLLOCAL const QoreStringNode* operator->() {
        assert(is_string);
        return *str;
    }

    //! returns nullptr if there is no string
    DLLLOCAL operator const QoreStringNode*() {
        return is_string ? *str : nullptr;
    }

private:
    QoreStringNodeValueHelper str;
    bool is_string;
};

//! Returns the number of Programs holding entries in the module root namespace cache
/** The cache is keyed by the raw QoreProgram pointer, so an entry that outlives its Program is a
    dangling-pointer hazard: the address can be reused by a new Program, which would then be
    handed the dead Program's namespaces.  Nothing about that is observable from Qore code until
    it crashes, so this exposes the one number a regression test needs - see
    test/JniModuleRootNsCache.qtest.
*/
static QoreValue f_dbg_jni_module_root_ns_cache_size(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    return (int64)jni::get_module_root_ns_cache_program_count();
}

//! Returns true if the name of a compound type names an unbound pending class type, as a whole name, as the comparison
//! of the types of the methods of a class does (qore#7703)
/** The pending class types of the global class map and of the Program in context are checked.  DEBUG builds only.
*/
static QoreValue f_dbg_jni_type_name_names_unbound_pending(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
    DbgJniStringArg name(get_param_value(args, 0));
    TempEncodingHelper str(name, QCS_UTF8, xsink);
    if (*xsink) {
        return QoreValue();
    }
    jni::JniExternalProgramData* ctx = jni::jni_get_context();
    jni::JniClassMapLocker al;
    return jni::qjcm.typeNameNamesUnboundPending(str->c_str(), ctx);
#else
    xsink->raiseException("DBG-JNI-ERROR", "the module was built without pending class types");
    return QoreValue();
#endif
}

//! Returns the numbers of the warnings of the class map: \c after_unlock (made with the class map lock held, and
//! printed once the thread released it) and \c locked (printed with the lock held) (qore#7703)
/** DEBUG builds only.
*/
static QoreValue f_dbg_jni_class_map_warning_counts(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(bigIntTypeInfo), xsink);
    h->setKeyValue("after_unlock", jni::QoreJniClassMap::dbg_warnings_after_unlock.load(), xsink);
    h->setKeyValue("locked", jni::QoreJniClassMap::dbg_warnings_locked.load(), xsink);
    return h.release();
}

//! Returns the number of classes whose members were added after they were published in a namespace (qore#7702)
/** The members of a class are added before it is published, also for the classes created when the module is
    initialized.  DEBUG builds only.
*/
static QoreValue f_dbg_jni_populated_after_publish(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    return jni::QoreJniClassMap::dbg_populated_after_publish.load();
}

//! Returns how many Programs have had module root namespace cache entries purged
static QoreValue f_dbg_jni_module_root_ns_cache_purge_count(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    return (int64)jni::get_module_root_ns_cache_purge_count();
}

//! Returns how many module root namespace searches were made
static QoreValue f_dbg_jni_module_root_ns_search_count(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    return (int64)jni::get_module_root_ns_search_count(false);
}

//! Returns how many module root namespace searches were made while the searching thread held the cache lock
/** The search calls the module manager, whose mutex libqore holds while the cache lock is taken to purge the entries
    of a destroyed module Program; a search made with the cache lock held is a lock-order inversion that can deadlock
    - see test/JniModuleRootNsCache.qtest.
*/
static QoreValue f_dbg_jni_module_root_ns_locked_search_count(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    return (int64)jni::get_module_root_ns_search_count(true);
}

// the one-shot gate run at one point of a call made in another Program (see DbgJniGatePoint); set, run and
// cleared under the lock, and run only on the thread that set it, at the point it was set for
static std::mutex context_gate_lock;
static ResolvedCallReferenceNode* context_gate = nullptr;
static int context_gate_tid = 0;
static DbgJniGatePoint context_gate_point = DbgJniGatePoint::Lookup;
// set while a gate is set, so that a lookup made with no gate set costs only this load
std::atomic<bool> dbg_jni_context_gate_set{false};

//! Sets or clears a one-shot gate that runs the given code on this thread at one point of a call
/** \a point \c "lookup" (the default): between the lookup of a Program's jni context and its use (see
    JniExternalProgramData::setContext()); \c "entry": between the check that a Program has jni data and the entry
    into it for a call made in another Program (see jni_enter_call_program()); \c "create": between the check that a
    Program has no jni data and taking its parse lock to create it (see
    JniExternalProgramData::getCreateJniProgramData()); so that a test can delete the Program exactly in that window -
    see test/jni-cross-program-call.qtest - or create the jni data in another thread first - see
    test/jni-no-program-data.qtest; \c "issued-class": in the byte code generator, once it has accepted a class
    pointer that the module's own code gave, while it is issued on the thread - see test/jni-class-ptr.qtest;
    \c "code-gen-save": while the code generation lock is held, before a generated class is stored in the
    compilation cache - see test/jni-compilation-cache-clear.qtest; \c "creator-classpath": at the end of
    CreatorClasspath::equals() when it returns true, between the check of a connection's classpath and its use - see
    test/jni-provider-path-restricted.qtest; \c "class-option": at the end of check_class_option() when the option
    passes, between the check of a connection's options and their use - see test/jni-kafka-creator-rule.qtest;
    \c "generate": before the byte code of a class that Java loads by its name is generated, while no lock is held -
    see test/jni-class-loading-locks.qtest; \c "owner" and \c "owner-held": in the check of the owner of a Java
    closure, before the owner is held against its deletion and while it is held - see
    test/jni-sandbox-callback-owner.qtest; with no code, a gate that has not run is cleared
*/
static QoreValue f_dbg_jni_set_context_gate(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    QoreValue arg = get_param_value(args, 0);
    const ResolvedCallReferenceNode* code = arg.getType() == NT_NOTHING
        ? nullptr
        : arg.get<const ResolvedCallReferenceNode>();
    QoreValue point_arg = get_param_value(args, 1);
    DbgJniGatePoint point = DbgJniGatePoint::Lookup;
    if (point_arg.getType() == NT_STRING) {
        DbgJniStringArg point_str(point_arg);
        const char* p = point_str->c_str();
        if (!strcmp(p, "entry")) {
            point = DbgJniGatePoint::Entry;
        } else if (!strcmp(p, "create")) {
            point = DbgJniGatePoint::Create;
        } else if (!strcmp(p, "issued-class")) {
            point = DbgJniGatePoint::IssuedClass;
        } else if (!strcmp(p, "code-gen-save")) {
            point = DbgJniGatePoint::CodeGenSave;
        } else if (!strcmp(p, "creator-classpath")) {
            point = DbgJniGatePoint::CreatorClasspath;
        } else if (!strcmp(p, "class-option")) {
            point = DbgJniGatePoint::ClassOption;
        } else if (!strcmp(p, "generate")) {
            point = DbgJniGatePoint::Generate;
        } else if (!strcmp(p, "owner")) {
            point = DbgJniGatePoint::Owner;
        } else if (!strcmp(p, "owner-held")) {
            point = DbgJniGatePoint::OwnerHeld;
        } else if (strcmp(p, "lookup")) {
            xsink->raiseException("DBG-JNI-GATE-ERROR", "unknown gate point '%s'; expecting \"lookup\", "
                "\"entry\", \"create\", \"issued-class\", \"code-gen-save\", \"creator-classpath\", "
                "\"class-option\", \"generate\", \"owner\" or \"owner-held\"", p);
            return QoreValue();
        }
    }
    ResolvedCallReferenceNode* old;
    {
        std::lock_guard<std::mutex> guard(context_gate_lock);
        old = context_gate;
        context_gate = code ? code->refRefSelf() : nullptr;
        context_gate_tid = code ? q_gettid() : 0;
        context_gate_point = point;
        dbg_jni_context_gate_set.store(code != nullptr, std::memory_order_release);
    }
    if (old) {
        old->deref(xsink);
    }
    return QoreValue();
}

void dbg_jni_run_context_gate(DbgJniGatePoint point) {
    ResolvedCallReferenceNode* code;
    {
        std::lock_guard<std::mutex> guard(context_gate_lock);
        if (!context_gate || context_gate_tid != q_gettid() || context_gate_point != point) {
            return;
        }
        code = context_gate;
        context_gate = nullptr;
        context_gate_tid = 0;
        dbg_jni_context_gate_set.store(false, std::memory_order_release);
    }
    ExceptionSink xsink;
    {
        ReferenceHolder<ResolvedCallReferenceNode> holder(code, &xsink);
        ValueHolder rv(code->execValue(nullptr, &xsink), &xsink);
    }
    if (xsink) {
        throw jni::XsinkException(xsink);
    }
}

//! Imports a Java class into the given Program as jni_module_import() does, without making the Program current
/** jni_module_import(), the entry point of other modules (module-python's Java loader), takes the target Program as
    an argument; its callers make it current first, as a module command is run, so the class is added to it without an
    entry.  This calls it from the calling code's Program, so that the class is added to a Program that is not
    current, which enters it, as for a class that a thread that Java started loads - see
    test/jni-import-pending-program.qtest.  DEBUG builds only.
*/
static QoreValue f_dbg_jni_import_into_program(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    const QoreObject* obj = get_param_value(args, 0).get<const QoreObject>();
    ReferenceHolder<QoreProgram> pgm(static_cast<QoreProgram*>(obj->getReferencedPrivateData(CID_PROGRAM,
        xsink)), xsink);
    if (!pgm) {
        return QoreValue();
    }
    DbgJniStringArg import(get_param_value(args, 1));
    TempEncodingHelper str(import, QCS_UTF8, xsink);
    if (*xsink) {
        return QoreValue();
    }
    jni_module_import(xsink, *pgm, str->c_str());
    return QoreValue();
}

//! Returns the pointer of a class of the given Program, as an integer (qore#6854)
/** A real class pointer of another Program, which Java code is given in test/jni-class-ptr.qtest to show that the
    class loader does not accept a class pointer from Java code.  DEBUG builds only.
*/
static QoreValue f_dbg_jni_get_class_ptr(const QoreListNode* args, RuntimeConfig& rtcfg, ExceptionSink* xsink) {
    const QoreObject* obj = get_param_value(args, 0).get<const QoreObject>();
    ReferenceHolder<QoreProgram> pgm(static_cast<QoreProgram*>(obj->getReferencedPrivateData(CID_PROGRAM,
        xsink)), xsink);
    if (!pgm) {
        return QoreValue();
    }
    DbgJniStringArg path(get_param_value(args, 1));
    TempEncodingHelper str(path, QCS_UTF8, xsink);
    if (*xsink) {
        return QoreValue();
    }
    const QoreClass* cls = pgm->findClass(str->c_str(), xsink);
    if (!cls) {
        if (!*xsink) {
            xsink->raiseException("DBG-JNI-ERROR", "class '%s' not found", str->c_str());
        }
        return QoreValue();
    }
    return static_cast<int64>(reinterpret_cast<intptr_t>(cls));
}

//! Returns the flags of a class of the given Program (qore#7984)
/** A hash with the keys \c lang (the language of the class), \c relaxed_abstract_match (if the abstract variants
    are matched with relaxed rules), \c member_gate (if the class has a \c memberGate() method; the flag for member
    gate access has no getter) and \c public_members (if the class or a parent class declares public members).
    DEBUG builds only.
*/
static QoreValue f_dbg_jni_get_class_flags(const QoreListNode* args, RuntimeConfig& rtcfg, ExceptionSink* xsink) {
    const QoreObject* obj = get_param_value(args, 0).get<const QoreObject>();
    ReferenceHolder<QoreProgram> pgm(static_cast<QoreProgram*>(obj->getReferencedPrivateData(CID_PROGRAM,
        xsink)), xsink);
    if (!pgm) {
        return QoreValue();
    }
    DbgJniStringArg path(get_param_value(args, 1));
    TempEncodingHelper str(path, QCS_UTF8, xsink);
    if (*xsink) {
        return QoreValue();
    }
    const QoreClass* cls = pgm->findClass(str->c_str(), xsink);
    if (!cls) {
        if (!*xsink) {
            xsink->raiseException("DBG-JNI-ERROR", "class '%s' not found", str->c_str());
        }
        return QoreValue();
    }
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
    h->setKeyValue("lang", new QoreStringNode(cls->getLanguage()), xsink);
    h->setKeyValue("relaxed_abstract_match", cls->getRelaxedAbstractMatch(), xsink);
    h->setKeyValue("member_gate", cls->hasMemberGate(), xsink);
    h->setKeyValue("public_members", cls->hasPublicMembersInHierarchy(), xsink);
    return h.release();
}

//! Clears the compilation cache of the given Program as a Java compiler does when it ends (qore#6855)
/** Returns False if the Program has no jni data.  DEBUG builds only.
*/
static QoreValue f_dbg_jni_clear_compilation_cache(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    const QoreObject* obj = get_param_value(args, 0).get<const QoreObject>();
    ReferenceHolder<QoreProgram> pgm(static_cast<QoreProgram*>(obj->getReferencedPrivateData(CID_PROGRAM,
        xsink)), xsink);
    if (!pgm) {
        return QoreValue();
    }
    return jni::JniExternalProgramData::clearCompilationCache(*pgm);
}

namespace {
//! the state of the hold of dbg_jni_hold_in_compilation_cache_clear()
struct CacheClearHold {
    std::mutex m;
    std::condition_variable cv;
    //! true once the armed thread is held
    bool held = false;
};
CacheClearHold cache_clear_hold;
//! the number of releases of global references on the thread that dbg_jni_hold_in_compilation_cache_clear() armed before
//! the thread is held (it is held in the third, so that the entries released before it are freed); 0 if it is not armed
thread_local unsigned cache_clear_hold_countdown = 0;
}

namespace jni {
void dbg_global_reference_released() noexcept {
    if (!cache_clear_hold_countdown || --cache_clear_hold_countdown) {
        return;
    }
    {
        std::lock_guard<std::mutex> l(cache_clear_hold.m);
        cache_clear_hold.held = true;
    }
    cache_clear_hold.cv.notify_all();
    // the thread stays here while the process is copied by fork(); it ends with the process.  The entries of the cache that
    // were released before this one are freed and still linked, and the rest are not yet released
    for (;;) {
        ::pause();
    }
}
}

//! Clears the compilation cache of the given Program and holds the calling thread in the release of its first entry (qore#7287)
/** The cache is cleared with the code generation lock of the Program held; the entries released so far are freed
    but still linked in the cache's container when the thread is held, as when a Java compiler ends while another thread
    forks.  A test calls it in a thread of its own and waits for dbg_jni_wait_for_cache_clear_hold(); the thread ends with
    the process.  DEBUG builds only.
*/
static QoreValue f_dbg_jni_hold_in_compilation_cache_clear(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    const QoreObject* obj = get_param_value(args, 0).get<const QoreObject>();
    ReferenceHolder<QoreProgram> pgm(static_cast<QoreProgram*>(obj->getReferencedPrivateData(CID_PROGRAM,
        xsink)), xsink);
    if (!pgm) {
        return QoreValue();
    }
    cache_clear_hold_countdown = 3;
    QoreValue rv = jni::JniExternalProgramData::clearCompilationCache(*pgm);
    // the cache had no entry to release
    cache_clear_hold_countdown = 0;
    return rv;
}

//! Waits until a thread is held by dbg_jni_hold_in_compilation_cache_clear(); returns True if it is held (qore#7287)
static QoreValue f_dbg_jni_wait_for_cache_clear_hold(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    int64 timeout_ms = get_param_value(args, 0).getAsBigInt();
    std::unique_lock<std::mutex> l(cache_clear_hold.m);
    return cache_clear_hold.cv.wait_for(l, std::chrono::milliseconds(timeout_ms), [] { return cache_clear_hold.held; });
}

//! Returns the number of entries in the compilation cache of the given Program, -1 if it has no jni data (qore#6855)
/** Waits for the code generation lock of the Program; a test calls it while no thread generates code for it.  DEBUG
    builds only.
*/
static QoreValue f_dbg_jni_compilation_cache_size(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    const QoreObject* obj = get_param_value(args, 0).get<const QoreObject>();
    ReferenceHolder<QoreProgram> pgm(static_cast<QoreProgram*>(obj->getReferencedPrivateData(CID_PROGRAM,
        xsink)), xsink);
    if (!pgm) {
        return QoreValue();
    }
    return jni::JniExternalProgramData::getCompilationCacheSizeForTest(*pgm);
}

// the class name for which jni::Env::findClass() fails (see f_dbg_jni_fail_find_class()); set and read under the lock
static std::mutex find_class_fail_lock;
static std::string find_class_fail_name;
std::atomic<bool> dbg_jni_find_class_fail_set{false};

//! Makes jni::Env::findClass() of the given class fail on every thread, or with no name, no longer fail
/** A lookup of the class then fails as JNI's \c FindClass() fails, with a \c NoClassDefFoundError pending, so that a
    test can make the lookup of the class of an error that a native method raises fail (qore#6739) - see
    test/jni-native-exception.qtest.  DEBUG builds only.
*/
static QoreValue f_dbg_jni_fail_find_class(const QoreListNode* args, RuntimeConfig& rtcfg, ExceptionSink* xsink) {
    DbgJniStringArg name(get_param_value(args, 0));
    std::lock_guard<std::mutex> guard(find_class_fail_lock);
    if (name) {
        find_class_fail_name.assign(name->c_str(), name->size());
    } else {
        find_class_fail_name.clear();
    }
    dbg_jni_find_class_fail_set.store(name != nullptr, std::memory_order_release);
    return QoreValue();
}

bool dbg_jni_find_class_fails(JNIEnv* jenv, const char* name) {
    {
        std::lock_guard<std::mutex> guard(find_class_fail_lock);
        if (find_class_fail_name != name) {
            return false;
        }
    }
    // the lookup of a class that does not exist leaves the Java exception of a failed lookup pending
    jclass cls = jenv->FindClass("org/qore/jni/dbg/NoSuchClassForFailedLookup");
    if (cls) {
        jenv->DeleteLocalRef(cls);
    }
    return jenv->ExceptionCheck() == JNI_TRUE;
}

//! the kinds of C++ exceptions that Jni::dbg_jni_native_throw() can set
enum class DbgJniNativeThrow {
    None,
    BadAlloc,
    StdException,
    Unknown,
    QoreJni,
    Xsink,
    JavaNotPending,
};

// the C++ exception that the next native method that calls Qore code on this thread throws
static thread_local DbgJniNativeThrow native_throw = DbgJniNativeThrow::None;

//! Makes the next native method that calls %Qore code from Java on this thread throw a C++ exception, once
/** \a kind: \c "bad_alloc" (\c std::bad_alloc), \c "std" (a \c std::runtime_error), \c "unknown" (an \c int),
    \c "qore" (a jni::QoreJniException with \c DBG-JNI-NATIVE-ERROR), \c "xsink" (a jni::XsinkException with
    \c DBG-JNI-NATIVE-ERROR; only on a thread attached to %Qore, as QoreJavaApi.callFunction() throws it before it
    attaches the thread), \c "java" (a jni::JavaException with no Java exception pending); with no kind, a
    C++ exception that has not been thrown is cleared.  The natives are QoreJavaApi.callFunction() and the calls of
    QoreObject methods and QoreClosure objects (see dbg_jni_native_throw_point()), so that a test can prove that the
    C++ exception does not leave the native method (qore#6739) - see test/jni-native-exception.qtest.  DEBUG builds
    only.
*/
static QoreValue f_dbg_jni_native_throw(const QoreListNode* args, RuntimeConfig& rtcfg, ExceptionSink* xsink) {
    DbgJniStringArg kind(get_param_value(args, 0));
    if (!kind) {
        native_throw = DbgJniNativeThrow::None;
        return QoreValue();
    }
    static const std::map<std::string, DbgJniNativeThrow> kinds = {
        {"bad_alloc", DbgJniNativeThrow::BadAlloc},
        {"std", DbgJniNativeThrow::StdException},
        {"unknown", DbgJniNativeThrow::Unknown},
        {"qore", DbgJniNativeThrow::QoreJni},
        {"xsink", DbgJniNativeThrow::Xsink},
        {"java", DbgJniNativeThrow::JavaNotPending},
    };
    auto i = kinds.find(kind->c_str());
    if (i == kinds.end()) {
        xsink->raiseException("DBG-JNI-NATIVE-THROW-ERROR", "unknown kind '%s'; expecting \"bad_alloc\", \"std\", "
            "\"unknown\", \"qore\", \"xsink\" or \"java\"", kind->c_str());
        return QoreValue();
    }
    native_throw = i->second;
    return QoreValue();
}

void dbg_jni_native_throw_point() {
    DbgJniNativeThrow kind = native_throw;
    native_throw = DbgJniNativeThrow::None;
    switch (kind) {
        case DbgJniNativeThrow::None:
            return;
        case DbgJniNativeThrow::BadAlloc:
            throw std::bad_alloc();
        case DbgJniNativeThrow::StdException:
            throw std::runtime_error("dbg_jni_native_throw() std::runtime_error");
        case DbgJniNativeThrow::Unknown:
            throw 1;
        case DbgJniNativeThrow::QoreJni:
            throw jni::QoreJniException("DBG-JNI-NATIVE-ERROR", "dbg_jni_native_throw() QoreJniException");
        case DbgJniNativeThrow::Xsink: {
            ExceptionSink xsink;
            xsink.raiseException("DBG-JNI-NATIVE-ERROR", "dbg_jni_native_throw() XsinkException");
            throw jni::XsinkException(xsink);
        }
        case DbgJniNativeThrow::JavaNotPending:
            throw jni::JavaException();
    }
}

// the fail point set with Jni::dbg_jni_fail_point() and the thread that set it; set, read and cleared under the lock
static std::mutex fail_point_lock;
static DbgJniFailPoint fail_point = DbgJniFailPoint::Attach;
static std::thread::id fail_point_thread;
// the number of times that the point is still to be reached before it fails
static int64 fail_point_skip = 0;
// the point that is set once the point fails, if fail_point_then_set (qore#8872)
static DbgJniFailPoint fail_point_then = DbgJniFailPoint::Attach;
static bool fail_point_then_set = false;
std::atomic<bool> dbg_jni_fail_point_set{false};

// the names of the fail points
static const std::map<std::string, DbgJniFailPoint> fail_points = {
    {"attach", DbgJniFailPoint::Attach},
    {"program-data", DbgJniFailPoint::ProgramData},
    {"program-copy", DbgJniFailPoint::ProgramCopy},
    {"native-cleanup-start", DbgJniFailPoint::NativeCleanupStart},
    {"native-cleanup-start-oom", DbgJniFailPoint::NativeCleanupStartOom},
    {"native-cleanup-stop", DbgJniFailPoint::NativeCleanupStop},
    {"classpath", DbgJniFailPoint::Classpath},
    {"program-release", DbgJniFailPoint::ProgramRelease},
#ifdef QORE_JNI_PROGRAM_DATA_SINK
    {"program-copy-result", DbgJniFailPoint::ProgramCopyResult},
#endif
    {"governed-stack", DbgJniFailPoint::GovernedStack},
    {"class-populate", DbgJniFailPoint::ClassPopulate},
    {"class-constructors", DbgJniFailPoint::ClassConstructors},
    {"inherited-methods", DbgJniFailPoint::InheritedMethods},
    {"init-tail", DbgJniFailPoint::InitTail},
    {"class-wake", DbgJniFailPoint::ClassWake},
    {"package-access-check", DbgJniFailPoint::PackageAccessCheck},
    {"convert-map-entry", DbgJniFailPoint::ConvertMapEntry},
    {"convert-list-element", DbgJniFailPoint::ConvertListElement},
    {"jdbc-column-list", DbgJniFailPoint::JdbcColumnList},
    {"jdbc-column-key", DbgJniFailPoint::JdbcColumnKey},
    {"class-track-method", DbgJniFailPoint::ClassTrackMethod},
    {"class-map-add", DbgJniFailPoint::ClassMapAdd},
    {"class-create-marker", DbgJniFailPoint::ClassCreateMarker},
    {"class-internal-name", DbgJniFailPoint::ClassInternalName},
    {"canonical-loader-cache", DbgJniFailPoint::CanonicalLoaderCache},
    {"pending-bind", DbgJniFailPoint::PendingBind},
    {"class-resolve-abstract", DbgJniFailPoint::ClassResolveAbstract},
    {"class-publish-incomplete", DbgJniFailPoint::ClassPublishIncomplete},
    {"class-save", DbgJniFailPoint::ClassSave},
    {"version-string", DbgJniFailPoint::VersionString},
    {"class-copy-import", DbgJniFailPoint::ClassCopyImport},
    {"module-info", DbgJniFailPoint::ModuleInfo},
    {"wait-child-status", DbgJniFailPoint::WaitChildStatus},
    {"init-namespace", DbgJniFailPoint::InitNamespace},
    {"program-data-attach", DbgJniFailPoint::ProgramDataAttach},
    {"class-unusable-error", DbgJniFailPoint::ClassUnusableError},
    {"object-set-private", DbgJniFailPoint::ObjectSetPrivate},
    {"class-namespace-add", DbgJniFailPoint::ClassNamespaceAdd},
    {"dropped-error-sink", DbgJniFailPoint::DroppedErrorSink},
    {"binary-array", DbgJniFailPoint::BinaryArray},
    {"cached-class", DbgJniFailPoint::CachedClass},
    {"native-state-attach", DbgJniFailPoint::NativeStateAttach},
};

int dbg_jni_set_fail_point(const char* name, int64 skip, const char* then) {
    assert(skip >= 0);
    auto i = fail_points.find(name);
    if (i == fail_points.end()) {
        return -1;
    }
    auto ti = fail_points.end();
    if (then) {
        ti = fail_points.find(then);
        if (ti == fail_points.end()) {
            return -2;
        }
    }
    std::lock_guard<std::mutex> guard(fail_point_lock);
    fail_point_then_set = ti != fail_points.end();
    if (fail_point_then_set) {
        fail_point_then = ti->second;
    }
    fail_point = i->second;
    fail_point_thread = std::this_thread::get_id();
    fail_point_skip = skip;
    dbg_jni_fail_point_set.store(true, std::memory_order_release);
    return 0;
}

QoreStringNode* dbg_jni_set_env_fail_point() {
    TempString value(SystemEnvironment::get("QORE_JNI_DBG_FAIL_POINT"));
    if (!value || value->empty()) {
        return nullptr;
    }
    // "<point>" or "<point>:<skip>" (qore#7985)
    std::string name(value->c_str());
    int64 skip = 0;
    std::string::size_type colon = name.find(':');
    if (colon != std::string::npos) {
        std::string count = name.substr(colon + 1);
        name.erase(colon);
        if (count.empty() || count.size() > 9 || count.find_first_not_of("0123456789") != std::string::npos) {
            return new QoreStringNodeMaker("QORE_JNI_DBG_FAIL_POINT: invalid skip count '%s' in '%s'; expecting a "
                "non-negative integer", count.c_str(), value->c_str());
        }
        skip = std::stoll(count);
    }
    if (dbg_jni_set_fail_point(name.c_str(), skip)) {
        return new QoreStringNodeMaker("QORE_JNI_DBG_FAIL_POINT: unknown fail point '%s'", name.c_str());
    }
    return nullptr;
}

//! Makes the code at the given point fail once with the C++ exception that it throws when it fails, or with no point,
//! clears a fail point that has not been reached
/** \a point: \c "attach" (the next jni::Env on the calling thread fails to attach the thread to the JVM),
    \c "program-data" (JniExternalProgramData::getCreateJniProgramData() fails, as for a Program that is being
    deleted), \c "program-copy" (the copy of the jni data of a Program for a child Program fails to attach the thread
    to the JVM), \c "native-cleanup-start" and \c "native-cleanup-start-oom" (starting the NativeCleanup thread
    during module initialization raises a system error or an allocation failure, respectively, with
    \c QORE_JNI_DBG_FAIL_POINT), \c "native-cleanup-stop" (stopping the NativeCleanup thread in the module's teardown
    fails to attach the thread to the JVM), \c "classpath" (the class loader raises a Java exception while the next classpath is
    added on the calling thread, as for an entry that cannot be added: qore#6779, see test/jni-classpath-error.qtest),
    \c "program-release" (the release of the jni data of a Program raises an error once it has cleared the class
    loader's pointer to the Program: qore#6917; the error is raised to the code that deletes the Program if
    dbg_jni_program_data_sink() returns \c True, and reported as an unhandled exception otherwise),
    \c "program-copy-result" (the copy of the jni data of a Program for a child Program is made, and an exception is
    raised with it, so that libqore releases the copy without calling its init(): qore#6917, see
    test/jni-program-data-sink.qtest; only if dbg_jni_program_data_sink() returns \c True),
    \c "governed-stack" (the Java call of the check that the Java code on the thread's stack reaches a Program fails,
    and leaves its Java exception pending, so that a test can make a call fail while it has entered a Program - see
    test/jni-native-handles.qtest), \c "class-populate" (the build of a class fails once its members are added, so
    that a test can make a build fail after its partial class was used by another class: qore#7985, see
    test/jni-failed-parent-dependents.qtest), \c "class-constructors" (listing the constructors of a class before it
    is built fails with a Java exception), \c "inherited-methods" (listing the inherited methods of a class with
    varargs methods fails with a Java exception), \c "init-tail" (the module's initialization fails once its
    classes are published; all qore#7985), \c "class-wake" (a thread woken from its wait for another thread's
    creation of a class fails with the class map lock released: qore#8135, see
    test/jni-class-creation-cycle.qtest), \c "package-access-check" (the Java call of the check whether the package
    of a member with package access is open to its caller fails, and leaves its Java exception pending: qore#8285,
    see test/jni-conditional-access.qtest), \c "pending-bind" (the binding of a pending class type to its class
    fails with the class map lock held: the check of the binding, then the binding itself, are each reached once per
    binding; the warning is printed once the lock is released: qore#7703, see test/jni-class-pending-type.qtest).
    The allocation points throw std::bad_alloc, as the allocation at the point would (qore#8737, see
    test/jni-release-before-push.qtest): \c "convert-map-entry" and \c "convert-list-element" (the slot of a
    converted entry of a java.util.Map or element of a java.util.List), \c "jdbc-column-list" (the slot of the list
    of a column of a JDBC result in the column format), \c "jdbc-column-key" (adding the list of a column to the
    result hash, before the hash takes it), \c "class-track-method" (the slot of a method that a Java class keeps),
    \c "class-map-add" (the entry of a new class in a class map), \c "class-create-marker" (the entry of the
    in-progress marker of a class being created), \c "class-internal-name" (the binary name of a new class) and
    \c "canonical-loader-cache" (the entry of a class loader in the cache of canonical class loaders); and
    (qore#8872, see test/jni-publish-hand-out.qtest): \c "class-resolve-abstract" (the abstract-method resolution of
    a built class, before it is published), \c "class-publish-incomplete" (the publication of the partial class of a
    failed build that was given to other code, before it is published), \c "class-save" (the entry of a published
    class in the compilation cache of the Program), \c "version-string" (the string of get_version()),
    \c "class-copy-import" (the members of a copy of a class imported into another Program), \c "module-info" (an
    entry of the module's \c "info" hash, see dbg_jni_module_info()), \c "wait-child-status" (the string of
    dbg_jni_wait_child_status()), \c "init-namespace" (the module's initialization fails: skip 0 before
    \c Jni::java::lang is added to its parent namespace, 1 once the namespaces of \c Jni::org::qore::jni have their
    classes and functions; with \c QORE_JNI_DBG_FAIL_POINT) and
    \c "program-data-attach" (attaching the new jni data of a Program to the Program), \c "class-unusable-error"
    (the error of a class that is marked unusable, once it is marked), \c "object-set-private" (giving the private
    data of a new Java object to its Qore object), \c "class-namespace-add" (adding a new class to its namespace,
    once its entry is in the class map) and \c "dropped-error-sink" (the sink that converts the error dropped when
    the partial class of a failed build cannot be published).  The point is passed \a skip times on the thread and
    fails when it is reached the next time, so that a test can make a later check of a call fail; with \a then, the
    point \a then is set once the point fails, and fails the first time that it is reached on the thread, so that a
    test can make a step fail in the handling of the first failure (qore#8872).  The point fails only on the thread that set it (the
    module is torn down on the thread that ends the process), so that a test can prove that the C++ exception thrown
    there does not escape into libqore (qore#6787, qore#6788, qore#6789) - see
    test/jni-cpp-exception-escape.qtest.  DEBUG builds only.
*/
static QoreValue f_dbg_jni_fail_point(const QoreListNode* args, RuntimeConfig& rtcfg, ExceptionSink* xsink) {
    DbgJniStringArg point(get_param_value(args, 0));
    if (!point) {
        std::lock_guard<std::mutex> guard(fail_point_lock);
        dbg_jni_fail_point_set.store(false, std::memory_order_release);
        fail_point_then_set = false;
        return QoreValue();
    }
    int64 skip = get_param_value(args, 1).getAsBigInt();
    if (skip < 0) {
        xsink->raiseException("DBG-JNI-FAIL-POINT-ERROR", "skip %lld is negative", static_cast<long long>(skip));
        return QoreValue();
    }
    DbgJniStringArg then(get_param_value(args, 2));
    if (int rc = dbg_jni_set_fail_point(point->c_str(), skip, then ? then->c_str() : nullptr)) {
        xsink->raiseException("DBG-JNI-FAIL-POINT-ERROR", "unknown point '%s'; expecting \"attach\", "
            "\"program-data\", \"program-copy\", \"native-cleanup-start\", \"native-cleanup-start-oom\", "
            "\"native-cleanup-stop\", \"classpath\", \"governed-stack\", "
            "\"class-populate\", \"class-constructors\", \"inherited-methods\", \"init-tail\", \"class-wake\", "
            "\"package-access-check\", \"pending-bind\", \"convert-map-entry\", \"convert-list-element\", "
            "\"jdbc-column-list\", \"jdbc-column-key\", \"class-track-method\", \"class-map-add\", "
            "\"class-create-marker\", \"class-internal-name\", \"canonical-loader-cache\", "
            "\"class-resolve-abstract\", \"class-publish-incomplete\", \"class-save\", \"version-string\", "
            "\"class-copy-import\", \"module-info\", \"wait-child-status\", \"init-namespace\", "
            "\"program-data-attach\", \"class-unusable-error\", \"object-set-private\", \"class-namespace-add\", "
            "\"dropped-error-sink\", \"binary-array\", \"cached-class\", "
            "\"native-state-attach\""
#ifdef QORE_JNI_PROGRAM_DATA_SINK
            ", \"program-release\" or \"program-copy-result\""
#else
            " or \"program-release\""
#endif
            , rc == -2 ? then->c_str() : point->c_str());
    }
    return QoreValue();
}

//! Returns True if a fail point set with Jni::dbg_jni_fail_point() has not been reached yet (qore#8737)
/** So that a test can check that the code it runs reached the fail point that it set.  DEBUG builds only.
*/
static QoreValue f_dbg_jni_fail_point_pending(const QoreListNode* args, RuntimeConfig& rtcfg, ExceptionSink* xsink) {
    return dbg_jni_fail_point_set.load(std::memory_order_acquire);
}

//! Releases a new native handle of the closure or call reference given as the NativeCleanup thread does
/** So that a test can set the fail point \c "native-state-attach" for the release, on its own thread.  DEBUG builds
    only.
*/
static QoreValue f_dbg_jni_native_cleanup_closure(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    jni::dbg_jni_native_cleanup_closure(get_param_value(args, 0).get<const ResolvedCallReferenceNode>());
    return QoreValue();
}

//! Returns the number of times that a fail point set with Jni::dbg_jni_fail_point() is still to be passed before it
//! fails, or -1 if no fail point is set (qore#8737)
/** So that a test can count the times that the code it runs reaches a point: it sets the point with a large skip
    count, and subtracts the count that this function returns from it.  DEBUG builds only.
*/
static QoreValue f_dbg_jni_fail_point_skip(const QoreListNode* args, RuntimeConfig& rtcfg, ExceptionSink* xsink) {
    std::lock_guard<std::mutex> guard(fail_point_lock);
    return dbg_jni_fail_point_set.load(std::memory_order_relaxed) ? fail_point_skip : static_cast<int64>(-1);
}

bool dbg_jni_fail_point_hit(DbgJniFailPoint point) {
    std::lock_guard<std::mutex> guard(fail_point_lock);
    if (!dbg_jni_fail_point_set.load(std::memory_order_relaxed) || fail_point != point
            || fail_point_thread != std::this_thread::get_id()) {
        return false;
    }
    if (fail_point_skip) {
        --fail_point_skip;
        return false;
    }
    if (fail_point_then_set) {
        // the next point fails the first time that it is reached on the thread (qore#8872)
        fail_point = fail_point_then;
        fail_point_then_set = false;
        return true;
    }
    dbg_jni_fail_point_set.store(false, std::memory_order_release);
    return true;
}

//! Returns True if the jni data of a Program reports its errors in an ExceptionSink (qore#6917)
/** True if the module was built with a %Qore that has AbstractQoreProgramExternalDataEx (qore#6786,
    \c _QORE_HAS_PROGRAM_EXTERNAL_DATA_EX): a failed copy of the data fails the creation of the child Program with the
    module's exception, and the errors of its release are raised to the code that deletes the Program; False if the
    errors are reported on \c stderr (qore#6787, qore#6773)
*/
static QoreValue f_dbg_jni_program_data_sink(const QoreListNode* args, RuntimeConfig& rtcfg, ExceptionSink* xsink) {
#ifdef QORE_JNI_PROGRAM_DATA_SINK
    return true;
#else
    return false;
#endif
}

//! Returns the number of checks of members with package access that called Module.isOpen() at a call (qore#8285)
/** A member of a class of the shared class loader is decided when its Qore class is built, and never checked at a
    call: a test calls its members and expects this number not to change
*/
static QoreValue f_dbg_jni_package_access_live_checks(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    return jni::JavaPackageAccess::dbg_live_checks.load();
}

//! Returns the number of checks of members with package access for the calls of the objects of another Program than
//! the one that created their Java class, against the module of that Program's class loader (qore#8566)
static QoreValue f_dbg_jni_package_access_program_checks(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    return jni::JavaPackageAccess::dbg_program_checks.load();
}

//! Returns the number of global references to class loaders made for the cache of canonical class loaders that are
//! neither in the cache nor deleted: references that are leaked (qore#8737)
static QoreValue f_dbg_jni_canonical_loader_leaked_refs(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    return jni::Globals::dbgCanonicalLoaderLeakedRefs();
}

std::atomic<int64> dbg_jni_jdbc_column_lists{0};

//! Returns the number of live objects of a kind, so that a test can check that they are neither leaked nor released
//! twice without valgrind (qore#8737)
/** \a kind: \c "class" (the %Qore classes of Java classes, also their copies imported into other Programs),
    \c "method" (the Java methods and constructors of the %Qore classes of Java classes), \c "jdbc-column-list"
    (the lists of the columns of a JDBC result in the column format that are being built; a negative value is a list
    released twice), \c "program-data" (the jni data of Programs), \c "private-data" (the private data of the
    %Qore objects of Java objects) or \c "creator-classpath" (the private data of
    Jni::org::qore::jni::CreatorClasspath objects; qore#8872).  DEBUG builds only.
*/
static QoreValue f_dbg_jni_live_count(const QoreListNode* args, RuntimeConfig& rtcfg, ExceptionSink* xsink) {
    DbgJniStringArg kind(get_param_value(args, 0));
    if (!strcmp(kind->c_str(), "class")) {
        return DbgJniLiveCount<jni::JniQoreClass>::get();
    }
    if (!strcmp(kind->c_str(), "method")) {
        return DbgJniLiveCount<jni::BaseMethod>::get();
    }
    if (!strcmp(kind->c_str(), "jdbc-column-list")) {
        return dbg_jni_jdbc_column_lists.load(std::memory_order_relaxed);
    }
    if (!strcmp(kind->c_str(), "program-data")) {
        return DbgJniLiveCount<jni::JniExternalProgramData>::get();
    }
    if (!strcmp(kind->c_str(), "private-data")) {
        return DbgJniLiveCount<jni::QoreJniPrivateData>::get();
    }
    if (!strcmp(kind->c_str(), "creator-classpath")) {
        return DbgJniLiveCount<DbgJniCreatorClasspathData>::get();
    }
    xsink->raiseException("DBG-JNI-LIVE-COUNT-ERROR", "unknown kind '%s'; expecting \"class\", \"method\", "
        "\"jdbc-column-list\", \"program-data\", \"private-data\" or \"creator-classpath\"", kind->c_str());
    return QoreValue();
}

//! Returns the "info" hash of the module as it is made for the module's description (qore#8872)
/** So that a test can make an entry of the hash fail to allocate (the fail point \c "module-info") once the module is
    loaded, and check with valgrind that the hash is not leaked; returns \c NOTHING if the module has no features in
    the hash.  DEBUG builds only.
*/
static QoreValue f_dbg_jni_module_info(const QoreListNode* args, RuntimeConfig& rtcfg, ExceptionSink* xsink) {
    return jni_make_module_info();
}

//! Returns the Java class loader context of the current thread as seen by Java code run with a plain Env (qore#8285)
/** Returns a hash with the keys \c attached (true if the thread was attached to the JVM before the call) and
    \c context (true if \c QoreURLClassLoader.getCurrent() returns a class loader on the thread): the Env made here
    sets the attach context of a thread only when it attaches it, or when the thread was attached without one, as Java
    code that the module runs with a plain Env (ex: the static initializer of a class) does
*/
static QoreValue f_dbg_jni_thread_context(const QoreListNode* args, RuntimeConfig& rtcfg, ExceptionSink* xsink) {
    bool attached = jni::Jvm::getEnvIfAttached() != nullptr;
    try {
        jni::Env env;
        jni::LocalReference<jobject> cl = env.callStaticObjectMethod(jni::Globals::classQoreURLClassLoader,
            jni::Globals::methodQoreURLClassLoaderGetCurrent, nullptr);
        ReferenceHolder<QoreHashNode> rv(new QoreHashNode(boolTypeInfo), xsink);
        rv->setKeyValue("attached", attached, xsink);
        rv->setKeyValue("context", cl != nullptr, xsink);
        return rv.release();
    } catch (jni::Exception& e) {
        e.convert(xsink);
        return QoreValue();
    }
}

//! Returns true if the class loader context of the current thread is the class loader of released jni data (qore#8872)
/** True if \c QoreURLClassLoader.getCurrent() or the thread's context class loader is a \c QoreURLClassLoader whose
    Program pointer is cleared; the Env made here does not set the context of the thread
*/
static QoreValue f_dbg_jni_thread_context_stale(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    try {
        jni::Env env(false);
        jni::LocalReference<jobject> cl = env.callStaticObjectMethod(jni::Globals::classQoreURLClassLoader,
            jni::Globals::methodQoreURLClassLoaderGetCurrent, nullptr);
        if (cl && !env.callLongMethod(cl, jni::Globals::methodQoreURLClassLoaderGetPtr, nullptr)) {
            return true;
        }
        jni::LocalReference<jobject> thread = env.callStaticObjectMethod(jni::Globals::classThread,
            jni::Globals::methodThreadCurrentThread, nullptr);
        jni::LocalReference<jobject> tccl = env.callObjectMethod(thread,
            jni::Globals::methodThreadGetContextClassLoader, nullptr);
        return tccl && env.isInstanceOf(tccl, jni::Globals::classQoreURLClassLoader)
            && !env.callLongMethod(tccl, jni::Globals::methodQoreURLClassLoaderGetPtr, nullptr);
    } catch (jni::Exception& e) {
        e.convert(xsink);
        return QoreValue();
    }
}

//! Clears the Java class loader context of the current thread, with an Env that does not set it (qore#8285)
/** The Env made here does not set the attach context of the thread, as the module's teardown paths do: when this
    call is the thread's first jni use, on a thread that the module attaches, or that runs with a
    KnownThreadContextHelper, the next Env that sets the context sets it again; returns true if the thread had a
    context
*/
static QoreValue f_dbg_jni_clear_thread_context(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    try {
        jni::Env env(false);
        jni::LocalReference<jobject> cl = env.callStaticObjectMethod(jni::Globals::classQoreURLClassLoader,
            jni::Globals::methodQoreURLClassLoaderGetCurrent, nullptr);
        if (!cl) {
            return false;
        }
        env.callVoidMethod(cl, jni::Globals::methodQoreURLClassLoaderClearContext, nullptr);
        return true;
    } catch (jni::Exception& e) {
        e.convert(xsink);
        return QoreValue();
    }
}

//! Returns the number of global context Programs created and deleted in the process (qore#6799)
/** Returns a hash with the keys \c created and \c deleted; see dbg_jni_report_context_programs() for the counts at
    the module's shutdown
*/
static QoreValue f_dbg_jni_context_program_counts(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(bigIntTypeInfo), xsink);
    rv->setKeyValue("created", (int64)jni::Globals::dbg_context_programs_created.load(std::memory_order_relaxed),
        xsink);
    rv->setKeyValue("deleted", (int64)jni::Globals::dbg_context_programs_deleted.load(std::memory_order_relaxed),
        xsink);
    return rv.release();
}

void dbg_jni_report_context_programs() noexcept {
    if (!getenv("QORE_JNI_DBG_CONTEXT_PROGRAM_REPORT")) {
        return;
    }
    fprintf(stderr, "jni-dbg: global context Programs created: %d deleted: %d\n",
        jni::Globals::dbg_context_programs_created.load(std::memory_order_relaxed),
        jni::Globals::dbg_context_programs_deleted.load(std::memory_order_relaxed));
    fflush(stderr);
}

std::atomic<int> dbg_jni_classpath_jdk_feature{0};

//! Makes the sandbox check of manifest Class-Path attributes assume the given JDK feature version as well as the
//! running JDK's, or with no argument, only the running JDK's
/** So that a test can check the refusal of manifest Class-Path attributes on a JDK version whose class loader has
    not been verified (qore#6822) - see test/jni-classpath-manifest-sandbox.qtest; it can only make the check
    stricter.  DEBUG builds only.
*/
static QoreValue f_dbg_jni_set_classpath_jdk_feature(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    QoreValue v = get_param_value(args, 0);
    int64 feature = v.isNothing() ? 0 : v.getAsBigInt();
    if (feature < 0 || feature > 100000) {
        xsink->raiseException("JNI-ERROR", "invalid JDK feature version " QLLD, feature);
        return QoreValue();
    }
    dbg_jni_classpath_jdk_feature.store(static_cast<int>(feature), std::memory_order_release);
    return QoreValue();
}

// the java.lang.Runnable run in the module's shutdown window, as a global reference; see
// dbg_jni_run_shutdown_window_hook()
static std::mutex shutdown_window_hook_lock;
static jobject shutdown_window_hook = nullptr;

// the java.lang.Runnable run once by Globals::clearGlobalContext() before it waits for the threads that hold the global
// context Program, as a global reference; see dbg_jni_run_context_program_wait_hook()
static std::mutex context_program_wait_hook_lock;
static jobject context_program_wait_hook = nullptr;

//! Sets or clears the one-shot java.lang.Runnable hook in \a hook_ref, guarded by \a lock, from the first argument
static void set_runnable_hook(const QoreListNode* args, std::mutex& lock, jobject& hook_ref, ExceptionSink* xsink) {
    QoreValue arg = get_param_value(args, 0);
    try {
        jni::Env env;
        jobject ref = nullptr;
        if (arg.getType() != NT_NOTHING) {
            jni::LocalReference<jobject> obj(jni::QoreToJava::toAnyObject(env, arg));
            jni::LocalReference<jclass> runnable = env.findClass("java/lang/Runnable");
            if (!obj || !env.isInstanceOf(obj, runnable)) {
                xsink->raiseException("DBG-JNI-HOOK-ERROR", "the hook must be a java.lang.Runnable");
                return;
            }
            ref = jni::GlobalReference<jobject>::fromLocal(obj).release();
        }
        jobject old;
        {
            std::lock_guard<std::mutex> guard(lock);
            old = hook_ref;
            hook_ref = ref;
        }
        if (old) {
            (*env)->DeleteGlobalRef(old);
        }
    } catch (jni::Exception& e) {
        e.convert(xsink);
    }
}

//! Runs the one-shot java.lang.Runnable hook in \a hook_ref, guarded by \a lock, if any, and clears it; an error is
//! reported on \c stderr with the hook's \a name
static void run_runnable_hook(std::mutex& lock, jobject& hook_ref, const char* name) noexcept {
    jobject hook;
    {
        std::lock_guard<std::mutex> guard(lock);
        hook = hook_ref;
        hook_ref = nullptr;
    }
    if (!hook) {
        return;
    }
    try {
        // the thread is attached first, as the holder of the reference checks it with the thread's JNI environment
        jni::Env env(false);
        jni::GlobalReference<jobject> holder(hook);
        jni::LocalReference<jclass> runnable = env.findClass("java/lang/Runnable");
        jmethodID run = env.getMethod(runnable, "run", "()V");
        env.callVoidMethod(holder, run, nullptr);
    } catch (jni::JavaException& e) {
        fprintf(stderr, "jni-dbg: the %s hook raised a Java exception\n", name);
        e.ignore();
    } catch (...) {
        fprintf(stderr, "jni-dbg: the %s hook failed\n", name);
    }
    fflush(stderr);
}

//! Sets or clears the java.lang.Runnable run once by the module's delete function between the deletion of the global
//! context Program and the destruction of the JVM (see dbg_jni_run_shutdown_window_hook())
static QoreValue f_dbg_jni_set_shutdown_window_hook(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    set_runnable_hook(args, shutdown_window_hook_lock, shutdown_window_hook, xsink);
    return QoreValue();
}

void dbg_jni_run_shutdown_window_hook() noexcept {
    run_runnable_hook(shutdown_window_hook_lock, shutdown_window_hook, "shutdown window");
}

//! Sets or clears the java.lang.Runnable run once by Globals::clearGlobalContext() before it waits for the threads
//! that hold the global context Program (see dbg_jni_run_context_program_wait_hook())
static QoreValue f_dbg_jni_set_context_program_wait_hook(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    set_runnable_hook(args, context_program_wait_hook_lock, context_program_wait_hook, xsink);
    return QoreValue();
}

void dbg_jni_run_context_program_wait_hook() noexcept {
    run_runnable_hook(context_program_wait_hook_lock, context_program_wait_hook, "context Program wait");
}

// the java.lang.Runnable run once by the code that closes the shutdown gate before it waits for the checks that hold
// it, as a global reference; see dbg_jni_run_shutdown_gate_closing_hook()
static std::mutex shutdown_gate_closing_hook_lock;
static jobject shutdown_gate_closing_hook = nullptr;

//! Sets or clears the java.lang.Runnable run once by the code that closes the shutdown gate, before it waits for the
//! access checks that hold it (see dbg_jni_run_shutdown_gate_closing_hook())
static QoreValue f_dbg_jni_set_shutdown_gate_closing_hook(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    set_runnable_hook(args, shutdown_gate_closing_hook_lock, shutdown_gate_closing_hook, xsink);
    return QoreValue();
}

void dbg_jni_run_shutdown_gate_closing_hook() noexcept {
    run_runnable_hook(shutdown_gate_closing_hook_lock, shutdown_gate_closing_hook, "shutdown gate closing");
}

//! Returns true if the module was built with the process-end callback that closes the shutdown gate when
//! qore_cleanup() starts (QORE_HAS_PROCESS_END_CALLBACKS; qore#7173)
static QoreValue f_dbg_jni_has_process_end_callback(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
#ifdef QORE_HAS_PROCESS_END_CALLBACKS
    return true;
#else
    return false;
#endif
}

//! Runs the callback with the locks of the shared class records and of the handle registry held
/** A test calls fork() while another thread is in the callback: the locks are then held forever in the child, whose
    exit path must not take them.
*/
static QoreValue f_dbg_jni_hold_fork_locks(const QoreListNode* args, RuntimeConfig& rtcfg, ExceptionSink* xsink) {
    const ResolvedCallReferenceNode* callback = get_param_value(args, 0).get<const ResolvedCallReferenceNode>();
    try {
        jni::dbg_jni_with_shared_class_lock([&] () {
            jni::jni_handle_with_all_locks([&] () {
                ValueHolder rv(callback->execValue(nullptr, xsink), xsink);
            });
        });
    } catch (const std::exception& e) {
        xsink->raiseException("DBG-JNI-HOOK-ERROR", "%s", e.what());
    }
    return QoreValue();
}

namespace {
//! A java.util.function.BooleanSupplier hook that a native runs at one point of a call, on any thread: the hook decides
//! from the thread whether it runs, and returns true if it ran, which clears it
struct BooleanSupplierHook {
    //! the hook's name, for the errors reported on \c stderr
    const char* name;
    //! true while a hook is set; checked inline before the hook is run, so that a call made with no hook set costs only
    //! this load
    std::atomic<bool>& set;
    //! guards hook
    std::mutex lock;
    //! the hook, as a global reference, or nullptr
    jobject hook = nullptr;

    BooleanSupplierHook(const char* name, std::atomic<bool>& set) : name(name), set(set) {
    }
};

//! set while the thread runs a BooleanSupplierHook, so that a call that a hook makes does not run a hook again
thread_local bool supplier_hook_running = false;

//! marks the thread as running a BooleanSupplierHook for its lifetime
class SupplierHookRunning {
public:
    SupplierHookRunning() {
        supplier_hook_running = true;
    }
    ~SupplierHookRunning() {
        supplier_hook_running = false;
    }
};
}

//! Sets or clears the hook from the first argument
static void set_supplier_hook(const QoreListNode* args, BooleanSupplierHook& h, ExceptionSink* xsink) {
    QoreValue arg = get_param_value(args, 0);
    try {
        jni::Env env;
        jobject ref = nullptr;
        if (arg.getType() != NT_NOTHING) {
            jni::LocalReference<jobject> obj(jni::QoreToJava::toAnyObject(env, arg));
            jni::LocalReference<jclass> supplier = env.findClass("java/util/function/BooleanSupplier");
            if (!obj || !env.isInstanceOf(obj, supplier)) {
                xsink->raiseException("DBG-JNI-HOOK-ERROR", "the hook must be a java.util.function.BooleanSupplier");
                return;
            }
            ref = jni::GlobalReference<jobject>::fromLocal(obj).release();
        }
        jobject old;
        {
            std::lock_guard<std::mutex> guard(h.lock);
            old = h.hook;
            h.hook = ref;
            h.set.store(ref != nullptr, std::memory_order_release);
        }
        if (old) {
            (*env)->DeleteGlobalRef(old);
        }
    } catch (jni::Exception& e) {
        e.convert(xsink);
    }
}

//! Runs the hook, if set; it is not run while a Java exception is pending or from within a hook; an error running it
//! is reported on \c stderr
static void run_supplier_hook(BooleanSupplierHook& h) noexcept {
    if (supplier_hook_running) {
        return;
    }
    try {
        // the thread's class loader context is not set, as setting it looks up the context Program
        jni::Env env(false);
        // no JNI call may be made while a Java exception is pending (ex: one that is being converted)
        if ((*env)->ExceptionCheck()) {
            return;
        }
        // a reference of its own, so that the hook is not deleted while it runs if it is cleared in the meantime
        jni::LocalReference<jobject> hook;
        {
            std::lock_guard<std::mutex> guard(h.lock);
            if (!h.hook) {
                return;
            }
            hook = (*env)->NewLocalRef(h.hook);
        }
        if (!hook) {
            return;
        }
        SupplierHookRunning running;
        jni::LocalReference<jclass> supplier = env.findClass("java/util/function/BooleanSupplier");
        jmethodID get = env.getMethod(supplier, "getAsBoolean", "()Z");
        if (!env.callBooleanMethod(hook, get, nullptr)) {
            return;
        }
        // the hook ran: it is cleared, unless it was replaced in the meantime
        jobject old = nullptr;
        {
            std::lock_guard<std::mutex> guard(h.lock);
            if (h.hook && env.isSameObject(h.hook, hook)) {
                old = h.hook;
                h.hook = nullptr;
                h.set.store(false, std::memory_order_release);
            }
        }
        if (old) {
            (*env)->DeleteGlobalRef(old);
        }
    } catch (jni::JavaException& e) {
        fprintf(stderr, "jni-dbg: the %s hook raised a Java exception\n", h.name);
        e.ignore();
    } catch (...) {
        fprintf(stderr, "jni-dbg: the %s hook failed\n", h.name);
    }
    fflush(stderr);
}

//! Describes a java.lang.Throwable as the module describes a pending Java exception (JavaException::toString())
/** So that a test can check that describing a QoreExceptionWrapper neither takes nor leaks its Qore exception
    (qore#6864) - see test/jni-exception-wrapper-released.qtest.  DEBUG builds only.
*/
static QoreValue f_dbg_jni_describe_throwable(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    try {
        jni::Env env;
        jni::LocalReference<jobject> obj(jni::QoreToJava::toAnyObject(env, get_param_value(args, 0)));
        if (!obj || !env.isInstanceOf(obj, jni::Globals::classThrowable)) {
            xsink->raiseException("DBG-JNI-ERROR", "the argument must be a java.lang.Throwable");
            return QoreValue();
        }
        if ((*env)->Throw(obj.cast<jthrowable>()) != JNI_OK) {
            xsink->raiseException("DBG-JNI-ERROR", "the Throwable cannot be thrown");
            return QoreValue();
        }
        jni::JavaException e;
        return e.toString(true);
    } catch (jni::Exception& e) {
        e.convert(xsink);
    }
    return QoreValue();
}

// the hook run where a caller has obtained the global context Program; see dbg_jni_run_context_program_hook()
std::atomic<bool> dbg_jni_context_program_hook_set{false};
static BooleanSupplierHook context_program_hook("context Program", dbg_jni_context_program_hook_set);

//! Sets or clears the java.util.function.BooleanSupplier run where a caller has obtained the global context Program
//! (see dbg_jni_run_context_program_hook())
static QoreValue f_dbg_jni_set_context_program_hook(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    set_supplier_hook(args, context_program_hook, xsink);
    return QoreValue();
}

void dbg_jni_run_context_program_hook() noexcept {
    run_supplier_hook(context_program_hook);
}

// the hook run where a native has received a Program pointer from Java; see dbg_jni_run_java_program_ptr_hook()
std::atomic<bool> dbg_jni_java_program_ptr_hook_set{false};
static BooleanSupplierHook java_program_ptr_hook("Java Program pointer", dbg_jni_java_program_ptr_hook_set);

//! Sets or clears the java.util.function.BooleanSupplier run where a native has received a Program pointer from Java
//! (see dbg_jni_run_java_program_ptr_hook())
static QoreValue f_dbg_jni_set_java_program_ptr_hook(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    set_supplier_hook(args, java_program_ptr_hook, xsink);
    return QoreValue();
}

void dbg_jni_run_java_program_ptr_hook() noexcept {
    run_supplier_hook(java_program_ptr_hook);
}

// the hook run where the creation of a class loader is about to attach the thread to Qore under the shutdown gate;
// see dbg_jni_run_class_loader_attach_hook()
std::atomic<bool> dbg_jni_class_loader_attach_hook_set{false};
static BooleanSupplierHook class_loader_attach_hook("class loader attach", dbg_jni_class_loader_attach_hook_set);

//! Sets or clears the java.util.function.BooleanSupplier run where the creation of a class loader is about to attach
//! the thread to Qore (see dbg_jni_run_class_loader_attach_hook())
static QoreValue f_dbg_jni_set_class_loader_attach_hook(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    set_supplier_hook(args, class_loader_attach_hook, xsink);
    return QoreValue();
}

void dbg_jni_run_class_loader_attach_hook() noexcept {
    run_supplier_hook(class_loader_attach_hook);
}

//! Makes a new thread hold \a kind until dbg_jni_release_context_hold()
static QoreValue dbg_hold_context(jni::Globals::DbgContextHoldKind kind, ExceptionSink* xsink) {
    if (!jni::Globals::dbgHoldContext(kind)) {
        xsink->raiseException("DBG-JNI-HOOK-ERROR", "a context hold is already active, or the Program has no jni data");
    }
    return QoreValue();
}

static QoreValue f_dbg_jni_hold_context_lock(const QoreListNode* args, RuntimeConfig& rtcfg, ExceptionSink* xsink) {
    return dbg_hold_context(jni::Globals::DbgContextHoldKind::Lock, xsink);
}

static QoreValue f_dbg_jni_hold_context_program(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    return dbg_hold_context(jni::Globals::DbgContextHoldKind::Program, xsink);
}

static QoreValue f_dbg_jni_hold_program_registry(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    return dbg_hold_context(jni::Globals::DbgContextHoldKind::Registry, xsink);
}

static QoreValue f_dbg_jni_hold_save_object_lock(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    return dbg_hold_context(jni::Globals::DbgContextHoldKind::SaveObject, xsink);
}

static QoreValue f_dbg_jni_hold_shutdown_gate(const QoreListNode* args, RuntimeConfig& rtcfg, ExceptionSink* xsink) {
    return dbg_hold_context(jni::Globals::DbgContextHoldKind::ShutdownGate, xsink);
}

//! Collects a child process that has ended; returns "exited <status>" or "signal <number>"
static QoreValue f_dbg_jni_wait_child_status(const QoreListNode* args, RuntimeConfig& rtcfg, ExceptionSink* xsink) {
    pid_t pid = static_cast<pid_t>(get_param_value(args, 0).getAsBigInt());
    int status = 0;
    pid_t rc;
    do {
        rc = waitpid(pid, &status, 0);
    } while (rc < 0 && errno == EINTR);
    if (rc < 0) {
        xsink->raiseErrnoException("DBG-JNI-HOOK-ERROR", errno, "waitpid() failed");
        return QoreValue();
    }
    // owned until it is returned, so that it is not leaked if it cannot be formatted (qore#8872)
    SimpleRefHolder<QoreStringNode> rv(new QoreStringNode);
    DBG_JNI_ALLOC_FAIL_POINT(WaitChildStatus);
    if (WIFEXITED(status)) {
        rv->sprintf("exited %d", WEXITSTATUS(status));
    } else if (WIFSIGNALED(status)) {
        rv->sprintf("signal %d", WTERMSIG(status));
    } else {
        rv->sprintf("status %d", status);
    }
    return rv.release();
}

//! Counts a hold of the global context Program on the calling thread
static QoreValue f_dbg_jni_hold_own_context_program(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    jni::Globals::dbgHoldContextProgramOnThisThread();
    return QoreValue();
}

//! Releases the hold of dbg_jni_hold_own_context_program()
static QoreValue f_dbg_jni_release_own_context_program(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    jni::Globals::dbgReleaseContextProgramOnThisThread();
    return QoreValue();
}

std::atomic<bool> dbg_jni_save_object_gate_set{false};

std::atomic<bool> dbg_jni_class_build_gate_set{false};

namespace {
//! the state of a class build gate
struct ClassBuildGate {
    //! if a thread reached the gate
    bool entered = false;
    //! if the gate was released
    bool released = false;
};

//! the class build gates by internal class name, guarded by class_build_gate_lock
std::mutex class_build_gate_lock;
//! never destroyed: a test can fork while a thread of the parent waits on it, and the static destructors of the child
//! would wait for that thread, which does not exist there (qore#8229)
std::condition_variable& class_build_gate_cond = *new std::condition_variable;
std::map<std::string, ClassBuildGate> class_build_gates;
}

//! runs the gate with the given key (see dbg_jni_run_class_build_gate() and dbg_jni_run_class_wake_gate())
static void dbg_jni_run_class_gate(const std::string& key);

//! Waits on class_build_gate_cond until \a pred is true; with a timeout of 0 or more milliseconds, returns false if
//! it elapses first (a hang guard for a test that fails; tests synchronize only on the events themselves)
template <typename P>
static bool dbg_jni_class_gate_wait(std::unique_lock<std::mutex>& lock, int64 timeout_ms, P pred) {
    if (timeout_ms < 0) {
        class_build_gate_cond.wait(lock, pred);
        return true;
    }
    return class_build_gate_cond.wait_for(lock, std::chrono::milliseconds(timeout_ms), pred);
}

void dbg_jni_run_class_build_gate(const char* jpath) {
    dbg_jni_run_class_gate(jpath);
}

//! the key of the wake gate of a class in class_build_gates
static std::string dbg_jni_wake_gate_key(const char* jpath) {
    return std::string("wake:") + jpath;
}

void dbg_jni_run_class_wake_gate(const char* jpath) {
    if (dbg_jni_class_build_gate_set.load(std::memory_order_acquire)) {
        dbg_jni_run_class_gate(dbg_jni_wake_gate_key(jpath));
    }
    if (dbg_jni_fail_at(DbgJniFailPoint::ClassWake)) {
        throw jni::BasicException("DBG-JNI-FAIL-POINT: class-wake");
    }
}

static void dbg_jni_run_class_gate(const std::string& key) {
    std::unique_lock<std::mutex> lock(class_build_gate_lock);
    std::string name(key);
    auto i = class_build_gates.find(name);
    // one-shot: only the first thread that builds the class is held
    if (i == class_build_gates.end() || i->second.entered) {
        return;
    }
    i->second.entered = true;
    class_build_gate_cond.notify_all();
    class_build_gate_cond.wait(lock, [&name] () {
        auto j = class_build_gates.find(name);
        return j == class_build_gates.end() || j->second.released;
    });
}

//! Arms a gate that holds the thread that builds the given class (internal name, ex: "a/b/C") before its members
//! are added (qore#7703)
static QoreValue f_dbg_jni_arm_class_build_gate(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    DbgJniStringArg jpath(get_param_value(args, 0));
    std::lock_guard<std::mutex> lock(class_build_gate_lock);
    class_build_gates[jpath->c_str()] = ClassBuildGate();
    dbg_jni_class_build_gate_set.store(true, std::memory_order_release);
    return QoreValue();
}

//! Waits until a thread is held by the gate of the given class; returns False if \a timeout_ms (if not negative)
//! elapses first
static QoreValue f_dbg_jni_wait_class_build_gate(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    DbgJniStringArg jpath(get_param_value(args, 0));
    int64 timeout_ms = get_param_value(args, 1).getAsBigInt();
    std::string name(jpath->c_str());
    std::unique_lock<std::mutex> lock(class_build_gate_lock);
    if (class_build_gates.find(name) == class_build_gates.end()) {
        return xsink->raiseException("DBG-JNI-HOOK-ERROR", "no class build gate is armed for '%s'", name.c_str());
    }
    return dbg_jni_class_gate_wait(lock, timeout_ms, [&name] () {
        auto i = class_build_gates.find(name);
        return i == class_build_gates.end() || i->second.entered;
    });
}

//! Releases the thread held by the gate of the given class
static QoreValue f_dbg_jni_release_class_build_gate(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    DbgJniStringArg jpath(get_param_value(args, 0));
    std::lock_guard<std::mutex> lock(class_build_gate_lock);
    auto i = class_build_gates.find(jpath->c_str());
    if (i != class_build_gates.end()) {
        i->second.released = true;
    }
    class_build_gate_cond.notify_all();
    return QoreValue();
}

namespace {
//! the number of times that a thread waited for the creation of a class by another thread, by internal class name;
//! guarded by class_build_gate_lock
std::map<std::string, int64> class_create_waits;
}

void dbg_jni_class_create_waiting(const char* jpath) {
    std::lock_guard<std::mutex> lock(class_build_gate_lock);
    // the caller saw a gate armed without the lock: the gates may have been cleared since, and an event recorded now
    // would be seen by the test that arms the next gates.  A clear followed by new gates in that window is not
    // detected: tests clear the gates only at their end, and each case runs in its own process
    if (class_build_gates.empty()) {
        return;
    }
    ++class_create_waits[jpath];
    class_build_gate_cond.notify_all();
}

//! Waits until a thread waits for the creation of the given class by another thread, and returns the number of
//! such waits so far; returns 0 if \a timeout_ms (if not negative) elapses first
static QoreValue f_dbg_jni_wait_class_create_waiter(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    DbgJniStringArg jpath(get_param_value(args, 0));
    int64 timeout_ms = get_param_value(args, 1).getAsBigInt();
    std::string name(jpath->c_str());
    std::unique_lock<std::mutex> lock(class_build_gate_lock);
    if (!dbg_jni_class_gate_wait(lock, timeout_ms, [&name] () {
            auto i = class_create_waits.find(name);
            return i != class_create_waits.end() && i->second > 0;
        })) {
        return 0;
    }
    return class_create_waits[name];
}

//! Takes the class map lock and releases it at once
/** A thread that dbg_jni_wait_class_create_waiter() has seen waiting holds the lock until it is in its wait on
    QoreJniClassMap::class_create_cond, which releases it: once this returns, the thread is blocked in the wait
    (qore#8229)
*/
static QoreValue f_dbg_jni_sync_class_map_lock(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    AutoLocker al(jni::QoreJniClassMap::m);
    return QoreValue();
}

//! Arms a gate that holds the thread that is woken from its wait for the creation of the given class by another
//! thread, with no lock held (qore#8135)
static QoreValue f_dbg_jni_arm_class_wake_gate(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    DbgJniStringArg jpath(get_param_value(args, 0));
    std::lock_guard<std::mutex> lock(class_build_gate_lock);
    class_build_gates[dbg_jni_wake_gate_key(jpath->c_str())] = ClassBuildGate();
    dbg_jni_class_build_gate_set.store(true, std::memory_order_release);
    return QoreValue();
}

//! Waits until a thread is held by the wake gate of the given class; returns False if \a timeout_ms (if not
//! negative) elapses first
static QoreValue f_dbg_jni_wait_class_wake_gate(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    DbgJniStringArg jpath(get_param_value(args, 0));
    int64 timeout_ms = get_param_value(args, 1).getAsBigInt();
    std::string name = dbg_jni_wake_gate_key(jpath->c_str());
    std::unique_lock<std::mutex> lock(class_build_gate_lock);
    if (class_build_gates.find(name) == class_build_gates.end()) {
        return xsink->raiseException("DBG-JNI-HOOK-ERROR", "no class wake gate is armed for '%s'", jpath->c_str());
    }
    return dbg_jni_class_gate_wait(lock, timeout_ms, [&name] () {
        auto i = class_build_gates.find(name);
        return i == class_build_gates.end() || i->second.entered;
    });
}

//! Releases the thread held by the wake gate of the given class
static QoreValue f_dbg_jni_release_class_wake_gate(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    DbgJniStringArg jpath(get_param_value(args, 0));
    std::lock_guard<std::mutex> lock(class_build_gate_lock);
    auto i = class_build_gates.find(dbg_jni_wake_gate_key(jpath->c_str()));
    if (i != class_build_gates.end()) {
        i->second.released = true;
    }
    class_build_gate_cond.notify_all();
    return QoreValue();
}

//! Removes every class build gate, releasing the threads that they hold
static QoreValue f_dbg_jni_clear_class_build_gates(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    std::lock_guard<std::mutex> lock(class_build_gate_lock);
    class_build_gates.clear();
    class_create_waits.clear();
    dbg_jni_class_build_gate_set.store(false, std::memory_order_release);
    class_build_gate_cond.notify_all();
    return QoreValue();
}

namespace {
//! the class creation events counted for the tests of qore#7703, guarded by class_build_gate_lock
struct ClassCreateEvents {
    //! the waits of a thread for the creation of a class by another thread
    int64 waits = 0;
    //! the pokes of tests (see dbg_jni_class_create_poke())
    int64 pokes = 0;
    //! the waits refused because they would close a cycle of waits (qore#8135)
    int64 refusals = 0;
};
ClassCreateEvents class_create_events;
}

void dbg_jni_note_class_create_wait() {
    std::lock_guard<std::mutex> lock(class_build_gate_lock);
    ++class_create_events.waits;
    class_build_gate_cond.notify_all();
}

void dbg_jni_note_class_cycle_refusal() {
    std::lock_guard<std::mutex> lock(class_build_gate_lock);
    ++class_create_events.refusals;
    class_build_gate_cond.notify_all();
}

//! Returns the class creation events once their sum reaches \a count, or when \a timeout_ms has elapsed
/** The timeout is a hang guard for a test that fails: tests synchronize only on the events themselves
*/
static QoreValue f_dbg_jni_class_create_events(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    int64 count = get_param_value(args, 0).getAsBigInt();
    int64 timeout_ms = get_param_value(args, 1).getAsBigInt();
    ClassCreateEvents ev;
    bool ok;
    {
        std::unique_lock<std::mutex> lock(class_build_gate_lock);
        ok = class_build_gate_cond.wait_for(lock, std::chrono::milliseconds(timeout_ms), [count] () {
            return class_create_events.waits + class_create_events.pokes + class_create_events.refusals >= count;
        });
        ev = class_create_events;
    }
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
    h->setKeyValue("waits", ev.waits, xsink);
    h->setKeyValue("pokes", ev.pokes, xsink);
    h->setKeyValue("refusals", ev.refusals, xsink);
    h->setKeyValue("timeout", !ok, xsink);
    return h.release();
}

//! Counts a poke: a test thread reports that it went past a point where it could have waited
static QoreValue f_dbg_jni_class_create_poke(const QoreListNode* args, RuntimeConfig& rtcfg, ExceptionSink* xsink) {
    std::lock_guard<std::mutex> lock(class_build_gate_lock);
    ++class_create_events.pokes;
    class_build_gate_cond.notify_all();
    return QoreValue();
}

//! the key of the publication gate of a class in class_build_gates
static std::string dbg_jni_publish_gate_key(const char* jpath) {
    return std::string("publish:") + jpath;
}

void dbg_jni_run_class_publish_gate(const char* jpath) {
    if (dbg_jni_class_build_gate_set.load(std::memory_order_acquire)) {
        dbg_jni_run_class_gate(dbg_jni_publish_gate_key(jpath));
    }
}

//! Arms a gate that holds the thread that builds the given class once its members are added, before it is
//! published (qore#7703)
static QoreValue f_dbg_jni_arm_class_publish_gate(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    DbgJniStringArg jpath(get_param_value(args, 0));
    std::lock_guard<std::mutex> lock(class_build_gate_lock);
    class_build_gates[dbg_jni_publish_gate_key(jpath->c_str())] = ClassBuildGate();
    dbg_jni_class_build_gate_set.store(true, std::memory_order_release);
    return QoreValue();
}

//! Waits until a thread is held by the publication gate of the given class; returns False if \a timeout_ms elapses
//! first (a hang guard: the test fails)
static QoreValue f_dbg_jni_wait_class_publish_gate(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    DbgJniStringArg jpath(get_param_value(args, 0));
    int64 timeout_ms = get_param_value(args, 1).getAsBigInt();
    std::string name = dbg_jni_publish_gate_key(jpath->c_str());
    std::unique_lock<std::mutex> lock(class_build_gate_lock);
    if (class_build_gates.find(name) == class_build_gates.end()) {
        return xsink->raiseException("DBG-JNI-HOOK-ERROR", "no class publication gate is armed for '%s'",
            jpath->c_str());
    }
    return dbg_jni_class_gate_wait(lock, timeout_ms, [&name] () {
        auto i = class_build_gates.find(name);
        return i == class_build_gates.end() || i->second.entered;
    });
}

//! Releases the thread held by the publication gate of the given class
static QoreValue f_dbg_jni_release_class_publish_gate(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    DbgJniStringArg jpath(get_param_value(args, 0));
    std::lock_guard<std::mutex> lock(class_build_gate_lock);
    auto i = class_build_gates.find(dbg_jni_publish_gate_key(jpath->c_str()));
    if (i != class_build_gates.end()) {
        i->second.released = true;
    }
    class_build_gate_cond.notify_all();
    return QoreValue();
}

//! Returns the state of the class with the given internal name in the global class map, or in the current
//! Program's if \a program is True: "none", "in-progress", "unusable" (qore#8872) or "created" (qore#7703)
static QoreValue f_dbg_jni_class_state(const QoreListNode* args, RuntimeConfig& rtcfg, ExceptionSink* xsink) {
    DbgJniStringArg jpath(get_param_value(args, 0));
    bool program = get_param_value(args, 1).getAsBool();
    return new QoreStringNode(jni::qjcm.dbgClassState(jpath->c_str(), program ? getProgram() : nullptr));
}

//! Returns the state of the pending class type of the class with the given internal name in the global class map,
//! or in the current Program's if \a program is True: "none", "unbound" or "bound" (qore#7703)
static QoreValue f_dbg_jni_pending_class_state(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    DbgJniStringArg jpath(get_param_value(args, 0));
    bool program = get_param_value(args, 1).getAsBool();
    return new QoreStringNode(jni::qjcm.dbgPendingClassState(jpath->c_str(), program ? getProgram() : nullptr));
}

//! Returns the number of the placeholder classes of pending class types that the module keeps, in every class map
static QoreValue f_dbg_jni_pending_placeholder_count(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    return jni::qjcm.dbgPlaceholderCount();
}

//! Returns the class with the given path in the current Program or raises an exception
static const QoreClass* dbg_jni_find_class(const QoreStringNode* path, ExceptionSink* xsink) {
    const QoreClass* cls = getProgram()->findClass(path->c_str(), xsink);
    if (!cls && !*xsink) {
        xsink->raiseException("DBG-JNI-HOOK-ERROR", "class '%s' not found", path->c_str());
    }
    return cls;
}

//! Returns the API hash of the class with the given path in the current Program, as a hex string (qore#7703)
static QoreValue f_dbg_jni_get_class_hash(const QoreListNode* args, RuntimeConfig& rtcfg, ExceptionSink* xsink) {
    const QoreClass* cls = dbg_jni_find_class(DbgJniStringArg(get_param_value(args, 0)), xsink);
    if (!cls) {
        return QoreValue();
    }
    SimpleRefHolder<BinaryNode> b(cls->getBinaryHash());
    SimpleRefHolder<QoreStringNode> rv(new QoreStringNode);
    rv->concatHex(*b);
    return rv.release();
}

//! Returns "constant" if the class with the given path in the current Program has a constant with the given name,
//! otherwise "other" (qore#7703)
static QoreValue f_dbg_jni_class_member_kind(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    const QoreClass* cls = dbg_jni_find_class(DbgJniStringArg(get_param_value(args, 0)), xsink);
    if (!cls) {
        return QoreValue();
    }
    DbgJniStringArg name(get_param_value(args, 1));
    return new QoreStringNode(cls->findConstant(name->c_str()) ? "constant" : "other");
}

namespace {
//! the state of the gate of dbg_jni_run_save_object_gate()
std::mutex save_object_gate_lock;
std::condition_variable save_object_gate_cond;
bool save_object_gate_entered = false;
bool save_object_gate_released = false;
}

void dbg_jni_run_save_object_gate() {
    std::unique_lock<std::mutex> lock(save_object_gate_lock);
    if (!dbg_jni_save_object_gate_set.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    save_object_gate_entered = true;
    save_object_gate_cond.notify_all();
    save_object_gate_cond.wait(lock, [] () { return save_object_gate_released; });
}

//! Arms the gate for the next change of a save object callback
static QoreValue f_dbg_jni_arm_save_object_gate(const QoreListNode* args, RuntimeConfig& rtcfg, ExceptionSink* xsink) {
    std::lock_guard<std::mutex> lock(save_object_gate_lock);
    save_object_gate_entered = false;
    save_object_gate_released = false;
    dbg_jni_save_object_gate_set.store(true, std::memory_order_release);
    return QoreValue();
}

//! Waits until a thread is held by the gate
static QoreValue f_dbg_jni_wait_save_object_gate(const QoreListNode* args, RuntimeConfig& rtcfg, ExceptionSink* xsink) {
    std::unique_lock<std::mutex> lock(save_object_gate_lock);
    save_object_gate_cond.wait(lock, [] () { return save_object_gate_entered; });
    return QoreValue();
}

//! Releases the thread held by the gate
static QoreValue f_dbg_jni_release_save_object_gate(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    std::lock_guard<std::mutex> lock(save_object_gate_lock);
    save_object_gate_released = true;
    save_object_gate_cond.notify_all();
    return QoreValue();
}

//! Returns True if the save object callback lock of the calling Program's jni data is held
static QoreValue f_dbg_jni_save_object_lock_held(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    jni::JniExternalProgramData* jpc = jni::jni_get_context();
    if (!jpc) {
        return xsink->raiseException("DBG-JNI-HOOK-ERROR", "the Program has no jni data");
    }
    QoreThreadLock& lock = jpc->dbgSaveObjectLock();
    if (lock.trylock()) {
        return true;
    }
    lock.unlock();
    return false;
}

//! Returns the reference count of a call reference
static QoreValue f_dbg_jni_code_reference_count(const QoreListNode* args, RuntimeConfig& rtcfg, ExceptionSink* xsink) {
    const ResolvedCallReferenceNode* code = get_param_value(args, 0).get<const ResolvedCallReferenceNode>();
    return static_cast<int64>(code->reference_count());
}

//! Returns the ID of the Program that owns an object, or -1 if it has none (qore#7394)
static QoreValue f_dbg_jni_object_program_id(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    const QoreProgram* pgm = get_param_value(args, 0).get<const QoreObject>()->getProgram();
    return pgm ? static_cast<int64>(pgm->getProgramId()) : static_cast<int64>(-1);
}

// the Program that dbg_jni_record_program() recorded, with a dependency reference, which keeps its memory only
static std::mutex recorded_program_lock;
static QoreProgram* recorded_program = nullptr;

//! Records a Program as the record of a call does, with its memory kept but not the Program itself, or, with nothing,
//! releases the recorded one
static QoreValue f_dbg_jni_record_program(const QoreListNode* args, RuntimeConfig& rtcfg, ExceptionSink* xsink) {
    QoreProgram* pgm = nullptr;
    if (const QoreObject* obj = get_param_value(args, 0).get<const QoreObject>()) {
        ReferenceHolder<QoreProgram> p(static_cast<QoreProgram*>(obj->getReferencedPrivateData(CID_PROGRAM, xsink)),
            xsink);
        if (!p) {
            return QoreValue();
        }
        p->depRef();
        pgm = *p;
    }
    {
        std::lock_guard<std::mutex> guard(recorded_program_lock);
        std::swap(pgm, recorded_program);
    }
    if (pgm) {
        pgm->depDeref();
    }
    return QoreValue();
}

//! Returns true if the Program of dbg_jni_record_program() is taken for a sandboxed one, as the Program of a record of
//! code that runs, of the owner of a Java closure, or of another record
static QoreValue f_dbg_jni_recorded_program_sandboxed(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    std::lock_guard<std::mutex> guard(recorded_program_lock);
    if (!recorded_program) {
        xsink->raiseException("JNI-TEST-ERROR", "no Program has been recorded");
        return QoreValue();
    }
    return jni::dbg_jni_check_recorded_program(recorded_program, get_param_value(args, 0).getAsBool(),
        get_param_value(args, 1).getAsBool());
}

//! Removes the sandbox of its own from a Program, as a host can with the C++ API
static QoreValue f_dbg_jni_remove_program_sandbox(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    ReferenceHolder<QoreProgram> p(static_cast<QoreProgram*>(const_cast<QoreObject*>(get_param_value(args, 0)
        .get<const QoreObject>())->getReferencedPrivateData(CID_PROGRAM, xsink)), xsink);
    if (p) {
        p->setSandboxManager(nullptr);
    }
    return QoreValue();
}

//! Returns true if the owner that a Java closure would get in a call of the current Program is recorded as code that
//! runs; the owner is used after the call has ended
static QoreValue f_dbg_jni_owner_runs(const QoreListNode* args, RuntimeConfig& rtcfg, ExceptionSink* xsink) {
    QoreProgram* pgm = ::getProgram();
    jni::JniJavaCallerScope caller(pgm, false, true);
    jni::JniJavaCallerRecord owner = jni::jni_java_caller_owner();
    if (!pgm || owner.pgm != pgm) {
        xsink->raiseException("JNI-TEST-ERROR", "the owner is not the current Program");
        return QoreValue();
    }
    return owner.running;
}

//! Returns true if the Program has jni data
static QoreValue f_dbg_jni_has_program_data(const QoreListNode* args, RuntimeConfig& rtcfg, ExceptionSink* xsink) {
    const QoreObject* obj = get_param_value(args, 0).get<const QoreObject>();
    ReferenceHolder<QoreProgram> pgm(static_cast<QoreProgram*>(obj->getReferencedPrivateData(CID_PROGRAM, xsink)),
        xsink);
    return pgm ? QoreValue(jni::JniExternalProgramData::hasProgramData(*pgm)) : QoreValue();
}

//! Returns true once code that a sandbox governs has called Java in the process, or with the strict policy of Java
//! threads (qore#7081)
static QoreValue f_dbg_jni_java_thread_policy_strict(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    return jni::jni_java_thread_policy_strict();
}

//! Ends the hold of dbg_jni_hold_context_lock() or dbg_jni_hold_context_program()
static QoreValue f_dbg_jni_release_context_hold(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    jni::Globals::dbgReleaseContextHold();
    return QoreValue();
}

namespace {
//! the number of times that the teardown of a Program marked the state of its jdbc connections deleted, and the
//! number of them that waited for the jdbc operations of other threads (qore#7665)
std::mutex jdbc_deleted_wait_lock;
std::condition_variable jdbc_deleted_wait_cond;
int64 jdbc_deleted_marks = 0;
int64 jdbc_deleted_waits = 0;
}

void dbg_jni_jdbc_deleted_wait_entered(bool waits) {
    std::lock_guard<std::mutex> lock(jdbc_deleted_wait_lock);
    ++jdbc_deleted_marks;
    if (waits) {
        ++jdbc_deleted_waits;
    }
    jdbc_deleted_wait_cond.notify_all();
}

//! Waits until the teardown of Programs has marked the state of their jdbc connections deleted \a count times in
//! all, or for \a timeout_ms milliseconds, and returns {"marks": <count>, "waits": <the marks that waited for
//! operations of other threads>, "timeout": <true if the count was not reached>}; with 0, returns the numbers at once
static QoreValue f_dbg_jni_jdbc_deleted_wait(const QoreListNode* args, RuntimeConfig& rtcfg, ExceptionSink* xsink) {
    int64 count = get_param_value(args, 0).getAsBigInt();
    int64 timeout_ms = get_param_value(args, 1).getAsBigInt();
    int64 marks;
    int64 waits;
    bool reached;
    {
        std::unique_lock<std::mutex> lock(jdbc_deleted_wait_lock);
        // the bound is a guard against a test that would never end, not a synchronization
        reached = jdbc_deleted_wait_cond.wait_for(lock, std::chrono::milliseconds(timeout_ms),
            [count] () { return jdbc_deleted_marks >= count; });
        marks = jdbc_deleted_marks;
        waits = jdbc_deleted_waits;
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    rv->setKeyValue("marks", marks, xsink);
    rv->setKeyValue("waits", waits, xsink);
    rv->setKeyValue("timeout", !reached, xsink);
    return rv.release();
}

namespace {
//! the state of the instrumentation of the abstract-method resolution of the classes (qore#7993)
struct AbstractResolveEntry {
    //! the ID of the class resolved, shared by its copies
    qore_classid_t id;
    //! true for a Program's copy, false for a class that is created
    bool copy;
};
std::mutex ar_lock;
std::condition_variable ar_cond;
//! the resolutions in progress
std::vector<AbstractResolveEntry> ar_inside;
//! the number of threads waiting for the lock of the resolution
int64 ar_waiting = 0;
//! the most resolutions in progress at once since the gate was last armed
int64 ar_max_inside = 0;
//! the resolutions of a created class: the first of the class, and again
int64 ar_create_first = 0;
int64 ar_create_again = 0;
//! the resolutions of a Program's copy: the first of the class, and again
int64 ar_copy_first = 0;
int64 ar_copy_again = 0;
//! the resolutions started while another one of the same class was in progress
int64 ar_overlap_same_class = 0;
//! the resolutions started while another one of a different class was in progress
int64 ar_overlap_other_class = 0;
//! the resolutions started while another one was in progress, where either one is that of a created class
int64 ar_overlap_with_create = 0;
//! the resolutions started while another one of the same class was in progress, where either one is that of a
//! created class
int64 ar_overlap_same_class_with_create = 0;
//! the classes resolved at least once
std::set<qore_classid_t> ar_resolved;
//! the gate
std::string ar_gate_jpath;
bool ar_gate_armed = false;
bool ar_gate_entered = false;
bool ar_gate_released = false;
}

void dbg_jni_abstract_resolve_contended() {
    std::lock_guard<std::mutex> lock(ar_lock);
    ++ar_waiting;
    ar_cond.notify_all();
}

void dbg_jni_abstract_resolve_enter(const QoreClass& qc, const char* jpath, bool copy, bool contended) {
    std::unique_lock<std::mutex> lock(ar_lock);
    if (contended) {
        assert(ar_waiting > 0);
        --ar_waiting;
    }
    qore_classid_t id = qc.getID();
    for (const AbstractResolveEntry& e : ar_inside) {
        if (e.id == id) {
            ++ar_overlap_same_class;
            if (!e.copy || !copy) {
                ++ar_overlap_same_class_with_create;
            }
        } else {
            ++ar_overlap_other_class;
        }
        if (!e.copy || !copy) {
            ++ar_overlap_with_create;
        }
    }
    // the operations that can throw come first, and the entry is added last: if the constructor of the scope throws,
    // no entry is left for its destructor, which then does not run, to remove
    bool first = ar_resolved.insert(id).second;
    ar_inside.push_back({id, copy});
    if (static_cast<int64>(ar_inside.size()) > ar_max_inside) {
        ar_max_inside = ar_inside.size();
    }
    if (copy) {
        ++(first ? ar_copy_first : ar_copy_again);
    } else {
        ++(first ? ar_create_first : ar_create_again);
    }
    ar_cond.notify_all();
    if (ar_gate_armed && jpath && ar_gate_jpath == jpath) {
        ar_gate_armed = false;
        ar_gate_entered = true;
        ar_cond.notify_all();
        ar_cond.wait(lock, [] () { return ar_gate_released; });
    }
}

void dbg_jni_abstract_resolve_leave(const QoreClass& qc, bool copy) noexcept {
    std::lock_guard<std::mutex> lock(ar_lock);
    qore_classid_t id = qc.getID();
    for (std::vector<AbstractResolveEntry>::iterator i = ar_inside.begin(), e = ar_inside.end(); i != e; ++i) {
        if (i->id == id && i->copy == copy) {
            ar_inside.erase(i);
            break;
        }
    }
    ar_cond.notify_all();
}

//! Arms the gate of the abstract-method resolution for the next resolution of the class \a jpath, and resets the
//! most resolutions in progress at once (qore#7993)
static QoreValue f_dbg_jni_arm_abstract_resolve_gate(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    DbgJniStringArg jpath(get_param_value(args, 0));
    std::lock_guard<std::mutex> lock(ar_lock);
    if (ar_gate_entered && !ar_gate_released) {
        return xsink->raiseException("DBG-JNI-HOOK-ERROR", "the gate holds a thread");
    }
    ar_gate_jpath = jpath->c_str();
    ar_gate_armed = true;
    ar_gate_entered = false;
    ar_gate_released = false;
    ar_max_inside = ar_inside.size();
    return QoreValue();
}

//! Waits until a thread is held by the gate, or for \a timeout_ms milliseconds; returns true if a thread is held
static QoreValue f_dbg_jni_wait_abstract_resolve_gate(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    int64 timeout_ms = get_param_value(args, 0).getAsBigInt();
    std::unique_lock<std::mutex> lock(ar_lock);
    // the bound is a guard against a test that would never end, not a synchronization
    return ar_cond.wait_for(lock, std::chrono::milliseconds(timeout_ms), [] () { return ar_gate_entered; });
}

//! Waits while a thread is held by the gate until another thread is in an abstract-method resolution too or waits
//! for its lock, or for \a timeout_ms milliseconds; returns {"inside": <resolutions in progress>, "waiting": <threads
//! waiting for the lock>, "timeout": <true if neither happened>}
static QoreValue f_dbg_jni_wait_abstract_resolve_contender(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    int64 timeout_ms = get_param_value(args, 0).getAsBigInt();
    int64 inside;
    int64 waiting;
    bool reached;
    {
        std::unique_lock<std::mutex> lock(ar_lock);
        // the bound is a guard against a test that would never end, not a synchronization
        reached = ar_cond.wait_for(lock, std::chrono::milliseconds(timeout_ms),
            [] () { return ar_inside.size() > 1 || ar_waiting > 0; });
        inside = ar_inside.size();
        waiting = ar_waiting;
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    rv->setKeyValue("inside", inside, xsink);
    rv->setKeyValue("waiting", waiting, xsink);
    rv->setKeyValue("timeout", !reached, xsink);
    return rv.release();
}

//! Releases the thread held by the gate
static QoreValue f_dbg_jni_release_abstract_resolve_gate(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    std::lock_guard<std::mutex> lock(ar_lock);
    ar_gate_armed = false;
    ar_gate_released = true;
    ar_cond.notify_all();
    return QoreValue();
}

//! Returns the counts of the abstract-method resolutions of the classes in the process (qore#7993)
static QoreValue f_dbg_jni_abstract_resolve_stats(const QoreListNode* args, RuntimeConfig& rtcfg,
        ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(bigIntTypeInfo), xsink);
    std::lock_guard<std::mutex> lock(ar_lock);
    rv->setKeyValue("max_inside", ar_max_inside, xsink);
    rv->setKeyValue("create_first", ar_create_first, xsink);
    rv->setKeyValue("create_again", ar_create_again, xsink);
    rv->setKeyValue("copy_first", ar_copy_first, xsink);
    rv->setKeyValue("copy_again", ar_copy_again, xsink);
    rv->setKeyValue("overlap_same_class", ar_overlap_same_class, xsink);
    rv->setKeyValue("overlap_other_class", ar_overlap_other_class, xsink);
    rv->setKeyValue("overlap_with_create", ar_overlap_with_create, xsink);
    rv->setKeyValue("overlap_same_class_with_create", ar_overlap_same_class_with_create, xsink);
    return rv.release();
}

void init_jni_debug_functions(QoreNamespace& ns) {
    ns.addBuiltinVariant("dbg_jni_arm_abstract_resolve_gate", f_dbg_jni_arm_abstract_resolve_gate, QCF_NO_FLAGS,
        QDOM_DEFAULT, nothingTypeInfo, 1, stringTypeInfo, QoreValue(), "jpath");
    ns.addBuiltinVariant("dbg_jni_wait_abstract_resolve_gate", f_dbg_jni_wait_abstract_resolve_gate, QCF_NO_FLAGS,
        QDOM_DEFAULT, boolTypeInfo, 1, softBigIntTypeInfo, QoreValue((int64)60000), "timeout_ms");
    ns.addBuiltinVariant("dbg_jni_wait_abstract_resolve_contender", f_dbg_jni_wait_abstract_resolve_contender,
        QCF_NO_FLAGS, QDOM_DEFAULT, hashTypeInfo, 1, softBigIntTypeInfo, QoreValue((int64)60000), "timeout_ms");
    ns.addBuiltinVariant("dbg_jni_release_abstract_resolve_gate", f_dbg_jni_release_abstract_resolve_gate,
        QCF_NO_FLAGS, QDOM_DEFAULT, nothingTypeInfo);
    ns.addBuiltinVariant("dbg_jni_abstract_resolve_stats", f_dbg_jni_abstract_resolve_stats, QCF_NO_FLAGS,
        QDOM_DEFAULT, hashTypeInfo);
    ns.addBuiltinVariant("dbg_jni_jdbc_deleted_wait", f_dbg_jni_jdbc_deleted_wait, QCF_NO_FLAGS, QDOM_DEFAULT,
        hashTypeInfo, 2, bigIntTypeInfo, QoreValue(), "count", softBigIntTypeInfo, QoreValue((int64)60000),
        "timeout_ms");
    ns.addBuiltinVariant("dbg_jni_hold_context_lock", f_dbg_jni_hold_context_lock, QCF_NO_FLAGS, QDOM_DEFAULT,
        nothingTypeInfo);
    ns.addBuiltinVariant("dbg_jni_hold_context_program", f_dbg_jni_hold_context_program, QCF_NO_FLAGS, QDOM_DEFAULT,
        nothingTypeInfo);
    ns.addBuiltinVariant("dbg_jni_hold_program_registry", f_dbg_jni_hold_program_registry, QCF_NO_FLAGS, QDOM_DEFAULT,
        nothingTypeInfo);
    ns.addBuiltinVariant("dbg_jni_hold_shutdown_gate", f_dbg_jni_hold_shutdown_gate, QCF_NO_FLAGS, QDOM_DEFAULT,
        nothingTypeInfo);
    ns.addBuiltinVariant("dbg_jni_hold_save_object_lock", f_dbg_jni_hold_save_object_lock, QCF_NO_FLAGS, QDOM_DEFAULT,
        nothingTypeInfo);
    ns.addBuiltinVariant("dbg_jni_release_context_hold", f_dbg_jni_release_context_hold, QCF_NO_FLAGS, QDOM_DEFAULT,
        nothingTypeInfo);
    ns.addBuiltinVariant("dbg_jni_hold_own_context_program", f_dbg_jni_hold_own_context_program, QCF_NO_FLAGS,
        QDOM_DEFAULT, nothingTypeInfo);
    ns.addBuiltinVariant("dbg_jni_release_own_context_program", f_dbg_jni_release_own_context_program, QCF_NO_FLAGS,
        QDOM_DEFAULT, nothingTypeInfo);
    ns.addBuiltinVariant("dbg_jni_arm_save_object_gate", f_dbg_jni_arm_save_object_gate, QCF_NO_FLAGS, QDOM_DEFAULT,
        nothingTypeInfo);
    ns.addBuiltinVariant("dbg_jni_arm_class_build_gate", f_dbg_jni_arm_class_build_gate, QCF_NO_FLAGS, QDOM_DEFAULT,
        nothingTypeInfo, 1, stringTypeInfo, QoreValue(), "jpath");
    ns.addBuiltinVariant("dbg_jni_wait_class_build_gate", f_dbg_jni_wait_class_build_gate, QCF_NO_FLAGS, QDOM_DEFAULT,
        boolTypeInfo, 2, stringTypeInfo, QoreValue(), "jpath", softBigIntTypeInfo, QoreValue((int64)-1),
        "timeout_ms");
    ns.addBuiltinVariant("dbg_jni_release_class_build_gate", f_dbg_jni_release_class_build_gate, QCF_NO_FLAGS,
        QDOM_DEFAULT, nothingTypeInfo, 1, stringTypeInfo, QoreValue(), "jpath");
    ns.addBuiltinVariant("dbg_jni_clear_class_build_gates", f_dbg_jni_clear_class_build_gates, QCF_NO_FLAGS,
        QDOM_DEFAULT, nothingTypeInfo);
    ns.addBuiltinVariant("dbg_jni_class_create_events", f_dbg_jni_class_create_events, QCF_NO_FLAGS, QDOM_DEFAULT,
        hashTypeInfo, 2, softBigIntTypeInfo, QoreValue(), "count", softBigIntTypeInfo, QoreValue((int64)60000),
        "timeout_ms");
    ns.addBuiltinVariant("dbg_jni_class_create_poke", f_dbg_jni_class_create_poke, QCF_NO_FLAGS, QDOM_DEFAULT,
        nothingTypeInfo);
    ns.addBuiltinVariant("dbg_jni_arm_class_publish_gate", f_dbg_jni_arm_class_publish_gate, QCF_NO_FLAGS,
        QDOM_DEFAULT, nothingTypeInfo, 1, stringTypeInfo, QoreValue(), "jpath");
    ns.addBuiltinVariant("dbg_jni_wait_class_publish_gate", f_dbg_jni_wait_class_publish_gate, QCF_NO_FLAGS,
        QDOM_DEFAULT, boolTypeInfo, 2, stringTypeInfo, QoreValue(), "jpath", softBigIntTypeInfo,
        QoreValue((int64)60000), "timeout_ms");
    ns.addBuiltinVariant("dbg_jni_release_class_publish_gate", f_dbg_jni_release_class_publish_gate, QCF_NO_FLAGS,
        QDOM_DEFAULT, nothingTypeInfo, 1, stringTypeInfo, QoreValue(), "jpath");
    ns.addBuiltinVariant("dbg_jni_class_state", f_dbg_jni_class_state, QCF_NO_FLAGS, QDOM_DEFAULT, stringTypeInfo, 2,
        stringTypeInfo, QoreValue(), "jpath", softBoolTypeInfo, QoreValue(false), "program");
    ns.addBuiltinVariant("dbg_jni_pending_class_state", f_dbg_jni_pending_class_state, QCF_NO_FLAGS, QDOM_DEFAULT,
        stringTypeInfo, 2, stringTypeInfo, QoreValue(), "jpath", softBoolTypeInfo, QoreValue(false), "program");
    ns.addBuiltinVariant("dbg_jni_pending_placeholder_count", f_dbg_jni_pending_placeholder_count, QCF_NO_FLAGS,
        QDOM_DEFAULT, bigIntTypeInfo);
    ns.addBuiltinVariant("dbg_jni_get_class_hash", f_dbg_jni_get_class_hash, QCF_NO_FLAGS, QDOM_DEFAULT,
        stringTypeInfo, 1, stringTypeInfo, QoreValue(), "path");
    ns.addBuiltinVariant("dbg_jni_class_member_kind", f_dbg_jni_class_member_kind, QCF_NO_FLAGS, QDOM_DEFAULT,
        stringTypeInfo, 2, stringTypeInfo, QoreValue(), "path", stringTypeInfo, QoreValue(), "name");
    ns.addBuiltinVariant("dbg_jni_sync_class_map_lock", f_dbg_jni_sync_class_map_lock, QCF_NO_FLAGS, QDOM_DEFAULT,
        nothingTypeInfo);
    ns.addBuiltinVariant("dbg_jni_wait_class_create_waiter", f_dbg_jni_wait_class_create_waiter, QCF_NO_FLAGS,
        QDOM_DEFAULT, bigIntTypeInfo, 2, stringTypeInfo, QoreValue(), "jpath", softBigIntTypeInfo,
        QoreValue((int64)-1), "timeout_ms");
    ns.addBuiltinVariant("dbg_jni_arm_class_wake_gate", f_dbg_jni_arm_class_wake_gate, QCF_NO_FLAGS, QDOM_DEFAULT,
        nothingTypeInfo, 1, stringTypeInfo, QoreValue(), "jpath");
    ns.addBuiltinVariant("dbg_jni_wait_class_wake_gate", f_dbg_jni_wait_class_wake_gate, QCF_NO_FLAGS, QDOM_DEFAULT,
        boolTypeInfo, 2, stringTypeInfo, QoreValue(), "jpath", softBigIntTypeInfo, QoreValue((int64)-1),
        "timeout_ms");
    ns.addBuiltinVariant("dbg_jni_release_class_wake_gate", f_dbg_jni_release_class_wake_gate, QCF_NO_FLAGS,
        QDOM_DEFAULT, nothingTypeInfo, 1, stringTypeInfo, QoreValue(), "jpath");
    ns.addBuiltinVariant("dbg_jni_wait_save_object_gate", f_dbg_jni_wait_save_object_gate, QCF_NO_FLAGS, QDOM_DEFAULT,
        nothingTypeInfo);
    ns.addBuiltinVariant("dbg_jni_release_save_object_gate", f_dbg_jni_release_save_object_gate, QCF_NO_FLAGS,
        QDOM_DEFAULT, nothingTypeInfo);
    ns.addBuiltinVariant("dbg_jni_save_object_lock_held", f_dbg_jni_save_object_lock_held, QCF_NO_FLAGS, QDOM_DEFAULT,
        boolTypeInfo);
    ns.addBuiltinVariant("dbg_jni_code_reference_count", f_dbg_jni_code_reference_count, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo, 1, codeTypeInfo, QoreValue(), "code");
    ns.addBuiltinVariant("dbg_jni_object_program_id", f_dbg_jni_object_program_id, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo, 1, objectTypeInfo, QoreValue(), "obj");
    ns.addBuiltinVariant("dbg_jni_record_program", f_dbg_jni_record_program, QCF_NO_FLAGS, QDOM_DEFAULT,
        nothingTypeInfo, 1, QC_PROGRAM->getOrNothingTypeInfo(), QoreValue(), "pgm");
    ns.addBuiltinVariant("dbg_jni_remove_program_sandbox", f_dbg_jni_remove_program_sandbox, QCF_NO_FLAGS,
        QDOM_DEFAULT, nothingTypeInfo, 1, objectTypeInfo, QORE_PARAM_NO_ARG, "p");
    ns.addBuiltinVariant("dbg_jni_recorded_program_sandboxed", f_dbg_jni_recorded_program_sandboxed, QCF_NO_FLAGS,
        QDOM_DEFAULT, boolTypeInfo, 2, boolTypeInfo, QoreValue(), "running", boolTypeInfo, QoreValue(false), "owner");
    ns.addBuiltinVariant("dbg_jni_owner_runs", f_dbg_jni_owner_runs, QCF_NO_FLAGS, QDOM_DEFAULT, boolTypeInfo);
    ns.addBuiltinVariant("dbg_jni_has_program_data", f_dbg_jni_has_program_data, QCF_NO_FLAGS, QDOM_DEFAULT,
        boolTypeInfo, 1, QC_PROGRAM->getTypeInfo(), QoreValue(), "pgm");
    ns.addBuiltinVariant("dbg_jni_java_thread_policy_strict", f_dbg_jni_java_thread_policy_strict, QCF_NO_FLAGS,
        QDOM_DEFAULT, boolTypeInfo);
    ns.addBuiltinVariant("dbg_jni_wait_child_status", f_dbg_jni_wait_child_status, QCF_NO_FLAGS, QDOM_DEFAULT,
        stringTypeInfo, 1, bigIntTypeInfo, QoreValue(), "pid");
    ns.addBuiltinVariant("dbg_jni_describe_throwable", f_dbg_jni_describe_throwable, QCF_NO_FLAGS, QDOM_DEFAULT,
        stringTypeInfo, 1, objectTypeInfo, QoreValue(), "throwable");
    ns.addBuiltinVariant("dbg_jni_set_classpath_jdk_feature", f_dbg_jni_set_classpath_jdk_feature, QCF_NO_FLAGS,
        QDOM_DEFAULT, nothingTypeInfo, 1, bigIntOrNothingTypeInfo, QoreValue(), "feature");
    ns.addBuiltinVariant("dbg_jni_import_into_program", f_dbg_jni_import_into_program, QCF_NO_FLAGS, QDOM_DEFAULT,
        nothingTypeInfo, 2, QC_PROGRAM->getTypeInfo(), QoreValue(), "pgm", stringTypeInfo, QoreValue(), "import");
    ns.addBuiltinVariant("dbg_jni_get_class_ptr", f_dbg_jni_get_class_ptr, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo, 2, QC_PROGRAM->getTypeInfo(), QoreValue(), "pgm", stringTypeInfo, QoreValue(), "path");
    ns.addBuiltinVariant("dbg_jni_get_class_flags", f_dbg_jni_get_class_flags, QCF_NO_FLAGS, QDOM_DEFAULT,
        hashTypeInfo, 2, QC_PROGRAM->getTypeInfo(), QoreValue(), "pgm", stringTypeInfo, QoreValue(), "path");
    ns.addBuiltinVariant("dbg_jni_clear_compilation_cache", f_dbg_jni_clear_compilation_cache, QCF_NO_FLAGS,
        QDOM_DEFAULT, boolTypeInfo, 1, QC_PROGRAM->getTypeInfo(), QoreValue(), "pgm");
    ns.addBuiltinVariant("dbg_jni_hold_in_compilation_cache_clear", f_dbg_jni_hold_in_compilation_cache_clear,
        QCF_NO_FLAGS, QDOM_DEFAULT, boolTypeInfo, 1, QC_PROGRAM->getTypeInfo(), QoreValue(), "pgm");
    ns.addBuiltinVariant("dbg_jni_wait_for_cache_clear_hold", f_dbg_jni_wait_for_cache_clear_hold, QCF_NO_FLAGS,
        QDOM_DEFAULT, boolTypeInfo, 1, bigIntTypeInfo, QoreValue(), "timeout_ms");
    ns.addBuiltinVariant("dbg_jni_compilation_cache_size", f_dbg_jni_compilation_cache_size, QCF_NO_FLAGS,
        QDOM_DEFAULT, bigIntTypeInfo, 1, QC_PROGRAM->getTypeInfo(), QoreValue(), "pgm");
    ns.addBuiltinVariant("dbg_jni_set_context_gate", f_dbg_jni_set_context_gate, QCF_NO_FLAGS, QDOM_DEFAULT,
        nothingTypeInfo, 2, codeOrNothingTypeInfo, QoreValue(), "code", stringOrNothingTypeInfo, QoreValue(),
        "point");
    ns.addBuiltinVariant("dbg_jni_module_root_ns_search_count", f_dbg_jni_module_root_ns_search_count,
        QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
    ns.addBuiltinVariant("dbg_jni_module_root_ns_locked_search_count",
        f_dbg_jni_module_root_ns_locked_search_count, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
    ns.addBuiltinVariant("dbg_jni_module_root_ns_cache_size", f_dbg_jni_module_root_ns_cache_size,
        QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
    ns.addBuiltinVariant("dbg_jni_populated_after_publish", f_dbg_jni_populated_after_publish, QCF_NO_FLAGS,
        QDOM_DEFAULT, bigIntTypeInfo);
    ns.addBuiltinVariant("dbg_jni_type_name_names_unbound_pending", f_dbg_jni_type_name_names_unbound_pending,
        QCF_NO_FLAGS, QDOM_DEFAULT, boolTypeInfo, 1, stringTypeInfo, QoreValue(), "name");
    ns.addBuiltinVariant("dbg_jni_class_map_warning_counts", f_dbg_jni_class_map_warning_counts, QCF_NO_FLAGS,
        QDOM_DEFAULT, hashTypeInfo);
    ns.addBuiltinVariant("dbg_jni_module_root_ns_cache_purge_count",
        f_dbg_jni_module_root_ns_cache_purge_count, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
    ns.addBuiltinVariant("dbg_jni_fail_find_class", f_dbg_jni_fail_find_class, QCF_NO_FLAGS, QDOM_DEFAULT,
        nothingTypeInfo, 1, stringOrNothingTypeInfo, QoreValue(), "name");
    ns.addBuiltinVariant("dbg_jni_native_throw", f_dbg_jni_native_throw, QCF_NO_FLAGS, QDOM_DEFAULT,
        nothingTypeInfo, 1, stringOrNothingTypeInfo, QoreValue(), "kind");
    ns.addBuiltinVariant("dbg_jni_fail_point", f_dbg_jni_fail_point, QCF_NO_FLAGS, QDOM_DEFAULT, nothingTypeInfo, 3,
        stringOrNothingTypeInfo, QoreValue(), "point", softBigIntTypeInfo, QoreValue((int64)0), "skip",
        stringOrNothingTypeInfo, QoreValue(), "then");
    ns.addBuiltinVariant("dbg_jni_fail_point_pending", f_dbg_jni_fail_point_pending, QCF_NO_FLAGS, QDOM_DEFAULT,
        boolTypeInfo);
    ns.addBuiltinVariant("dbg_jni_fail_point_skip", f_dbg_jni_fail_point_skip, QCF_NO_FLAGS, QDOM_DEFAULT,
        bigIntTypeInfo);
    ns.addBuiltinVariant("dbg_jni_native_cleanup_closure", f_dbg_jni_native_cleanup_closure, QCF_NO_FLAGS,
        QDOM_DEFAULT, nothingTypeInfo, 1, codeTypeInfo, QoreValue(), "call");
    ns.addBuiltinVariant("dbg_jni_program_data_sink", f_dbg_jni_program_data_sink, QCF_NO_FLAGS, QDOM_DEFAULT,
        boolTypeInfo);
    ns.addBuiltinVariant("dbg_jni_package_access_live_checks", f_dbg_jni_package_access_live_checks, QCF_NO_FLAGS,
        QDOM_DEFAULT, bigIntTypeInfo);
    ns.addBuiltinVariant("dbg_jni_package_access_program_checks", f_dbg_jni_package_access_program_checks,
        QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo);
    ns.addBuiltinVariant("dbg_jni_canonical_loader_leaked_refs", f_dbg_jni_canonical_loader_leaked_refs, QCF_NO_FLAGS,
        QDOM_DEFAULT, bigIntTypeInfo);
    ns.addBuiltinVariant("dbg_jni_live_count", f_dbg_jni_live_count, QCF_NO_FLAGS, QDOM_DEFAULT, bigIntTypeInfo, 1,
        stringTypeInfo, QoreValue(), "kind");
    ns.addBuiltinVariant("dbg_jni_module_info", f_dbg_jni_module_info, QCF_NO_FLAGS, QDOM_DEFAULT,
        hashOrNothingTypeInfo);
    ns.addBuiltinVariant("dbg_jni_thread_context", f_dbg_jni_thread_context, QCF_NO_FLAGS, QDOM_DEFAULT,
        hashTypeInfo);
    ns.addBuiltinVariant("dbg_jni_thread_context_stale", f_dbg_jni_thread_context_stale, QCF_NO_FLAGS, QDOM_DEFAULT,
        boolTypeInfo);
    ns.addBuiltinVariant("dbg_jni_clear_thread_context", f_dbg_jni_clear_thread_context, QCF_NO_FLAGS, QDOM_DEFAULT,
        boolTypeInfo);
    ns.addBuiltinVariant("dbg_jni_context_program_counts", f_dbg_jni_context_program_counts, QCF_NO_FLAGS,
        QDOM_DEFAULT, hashTypeInfo);
    ns.addBuiltinVariant("dbg_jni_set_shutdown_window_hook", f_dbg_jni_set_shutdown_window_hook, QCF_NO_FLAGS,
        QDOM_DEFAULT, nothingTypeInfo, 1, objectOrNothingTypeInfo, QoreValue(), "hook");
    ns.addBuiltinVariant("dbg_jni_set_context_program_hook", f_dbg_jni_set_context_program_hook, QCF_NO_FLAGS,
        QDOM_DEFAULT, nothingTypeInfo, 1, objectOrNothingTypeInfo, QoreValue(), "hook");
    ns.addBuiltinVariant("dbg_jni_set_java_program_ptr_hook", f_dbg_jni_set_java_program_ptr_hook, QCF_NO_FLAGS,
        QDOM_DEFAULT, nothingTypeInfo, 1, objectOrNothingTypeInfo, QoreValue(), "hook");
    ns.addBuiltinVariant("dbg_jni_set_class_loader_attach_hook", f_dbg_jni_set_class_loader_attach_hook,
        QCF_NO_FLAGS, QDOM_DEFAULT, nothingTypeInfo, 1, objectOrNothingTypeInfo, QoreValue(), "hook");
    ns.addBuiltinVariant("dbg_jni_set_context_program_wait_hook", f_dbg_jni_set_context_program_wait_hook,
        QCF_NO_FLAGS, QDOM_DEFAULT, nothingTypeInfo, 1, objectOrNothingTypeInfo, QoreValue(), "hook");
    ns.addBuiltinVariant("dbg_jni_set_shutdown_gate_closing_hook", f_dbg_jni_set_shutdown_gate_closing_hook,
        QCF_NO_FLAGS, QDOM_DEFAULT, nothingTypeInfo, 1, objectOrNothingTypeInfo, QoreValue(), "hook");
    ns.addBuiltinVariant("dbg_jni_has_process_end_callback", f_dbg_jni_has_process_end_callback, QCF_NO_FLAGS,
        QDOM_DEFAULT, boolTypeInfo);
    ns.addBuiltinVariant("dbg_jni_hold_fork_locks", f_dbg_jni_hold_fork_locks, QCF_NO_FLAGS, QDOM_DEFAULT,
        nothingTypeInfo, 1, codeTypeInfo, QoreValue(), "callback");
}

#endif // DEBUG

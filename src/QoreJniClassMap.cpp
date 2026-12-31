/* -*- indent-tabs-mode: nil -*- */
/*
    QoreJniClassMap.cpp

    Qore Programming Language JNI Module

    Copyright (C) 2016 - 2026 Qore Technologies, s.r.o.

    This library is free software; you can redistribute it and/or
    modify it under the terms of the GNU Lesser General Public
    License as published by the Free Software Foundation; either
    version 2.1 of the License, or (at your option) any later version.

    This library is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
    Lesser General Public License for more details.

    You should have received a copy of the GNU Lesser General Public
    License along with this library; if not, write to the Free Software
    Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA
*/

#include <qore/Qore.h>

#include <jvmti.h>

#include <string.h>

#include <functional>
#include <memory>
#include <optional>
#include <tuple>
#include <algorithm>
#include <set>
#include <atomic>
#include <thread>
#include <stdexcept>
#include <mutex>
#include <unordered_set>
#include <unordered_map>

#include "defs.h"
#include "Jvm.h"
#include "QoreJniClassMap.h"
#include "QoreJdbcConnection.h"
#include "GeneratedBinding.h"
#include "ql_jni_debug.h"
#include "Class.h"
#include "Method.h"
#include "Functions.h"
#include "JavaToQore.h"
#include "Utf8String.h"
#include "Array.h"

#include "JavaClassQoreJavaDynamicApi.inc"
#include "JavaClassQoreJavaDynamicApi_AccessibleMethods.inc"

namespace jni {
static std::string JNI_CK_JAVA_BIN_NAME = "jni_bin_name";

static bool is_dynamic_qore_bin_name(const char* name) {
    return !strncmp(name, "qore.", 5)
        || !strncmp(name, "qoremod.", 8)
        || !strncmp(name, "python.", 7)
        || !strncmp(name, "pythonmod.", 10)
        || !strncmp(name, "kotlin.", 7)
        || !strncmp(name, "kotlinmod.", 10);
}

// the QoreClass for java::lang::Object
JniQoreClass* QC_OBJECT;
// the Qore class ID for java::lang::Object
qore_classid_t CID_OBJECT;
// the QoreClass for java::lang::Class
JniQoreClass* QC_CLASS;
// the Qore class ID for java::lang::Class
qore_classid_t CID_CLASS;
// the QoreClass for java::lang::reflect::Method
JniQoreClass* QC_METHOD;
// the Qore class ID for java::reflect::Method
qore_classid_t CID_METHOD;
// the QoreClass for java::lang::ClassLoader
JniQoreClass* QC_CLASSLOADER;
// the Qore class ID for java::lang::ClassLoader
qore_classid_t CID_CLASSLOADER;
// the QoreClass for java::lang::Throwable
JniQoreClass* QC_THROWABLE;
// the Qore class ID for java::lang::Throwable
qore_classid_t CID_THROWABLE;
// the QoreClass for java::lang::reflect::InvocationHandler
JniQoreClass* QC_INVOCATIONHANDLER;
// the Qore class ID for java::lang::reflect::InvocationHandler
qore_classid_t CID_INVOCATIONHANDLER;
// the QoreClass for java::time::ZonedDateTime
JniQoreClass* QC_ZONEDDATETIME;
// the Qore class ID for java::time::ZonedDateTime
qore_classid_t CID_ZONEDDATETIME;

bool QoreJniClassMap::init_done = false;
#ifdef JNI_INIT_BACKGROUND
std::mutex QoreJniClassMap::init_mutex;
std::condition_variable QoreJniClassMap::init_cond;
#endif

QoreJniClassMap qjcm;
static void exec_java_constructor(const QoreMethod& meth, BaseMethod* m, QoreObject* self, const QoreListNode* args,
    q_rt_flags_t rtflags, ExceptionSink* xsink);
static QoreValue exec_java_static_method(const QoreMethod& meth, BaseMethod* m, const QoreListNode* args,
    q_rt_flags_t rtflags, ExceptionSink* xsink);
static QoreValue exec_java_method(const QoreMethod& meth, BaseMethod* m, QoreObject* self, QoreJniPrivateData* jd,
    const QoreListNode* args, q_rt_flags_t rtflags, ExceptionSink* xsink);

// never destroyed (qore#8229): see the declarations
QoreRecursiveThreadLock& QoreJniClassMap::m = *new QoreRecursiveThreadLock;
QoreCondition& QoreJniClassMap::class_create_cond = *new QoreCondition;

namespace {
//! the number of JniClassMapLocker objects of the thread (m is recursive)
thread_local unsigned jni_class_map_lock_depth = 0;
//! the warnings made with m held by the thread, printed when it releases m
thread_local std::vector<std::string> jni_class_map_warnings;
}

// see the class docs in QoreJniClassMap.h for the lock hierarchy these enforce; the acquisition
// order is encoded in the member declaration order
JniClassMapLocker::JniClassMapLocker() : al_map(QoreJniClassMap::m) {
    ++jni_class_map_lock_depth;
}

JniClassMapLocker::~JniClassMapLocker() {
    assert(jni_class_map_lock_depth);
    --jni_class_map_lock_depth;
}

JniClassMapLocker::Warnings::~Warnings() {
    // m is released here: the warnings are printed by the outermost locker of the thread
    if (jni_class_map_lock_depth || jni_class_map_warnings.empty()) {
        return;
    }
    std::vector<std::string> w;
    w.swap(jni_class_map_warnings);
    for (const std::string& msg : w) {
        printe("%s", msg.c_str());
#ifdef DEBUG
        ++QoreJniClassMap::dbg_warnings_after_unlock;
#endif
    }
}

void jni_class_map_warning(const char* msg) {
    if (jni_class_map_lock_depth) {
        try {
            jni_class_map_warnings.emplace_back(msg);
            return;
        } catch (std::bad_alloc&) {
            // it cannot be kept: it is printed now
        }
#ifdef DEBUG
        ++QoreJniClassMap::dbg_warnings_locked;
#endif
    }
    printe("%s", msg);
}

//! The declared %Qore types of the Java classes whose values are converted to %Qore values other than objects
/** <b>The nullability rule</b>: every Java reference type can hold \c null, which is converted to no value, so the
    type of a value of the class (\c value_type: a return value, a field or a constant) always accepts no value.
    %Qore checks the value read from a field against its declared type at run time, and uses the types of return
    values and constants at parse time, so a type that did not accept no value failed for a \c null field ("expects
    type 'string', but got no value") and narrowed wrongly at parse time.  Only Java primitives (see jpmap) have types
    that do not accept no value.

    The rule applies to parameters as well: a parameter of a reference type takes no value, which is passed as
    \c null.  A parameter of a class listed here also has a variant taking the Java object (\c altType, ex:
    <tt>*object<String></tt>), and a parameter of a class that the classes listed here implement or extend also takes
    the %Qore values converted to them (see jni_get_converted_param_type()).  See design/java-qore-type-mapping.md.

    Java lists and maps are not mapped here; see jni_get_collection_type()
*/
QoreJniClassMap::jtmap_t QoreJniClassMap::jtmap = {
    {"java.lang.Object", autoTypeInfo},
    {"java.lang.String", stringOrNothingTypeInfo},
    {"java.lang.Float", floatOrNothingTypeInfo},
    {"java.lang.Double", floatOrNothingTypeInfo},
    {"java.lang.Boolean", boolOrNothingTypeInfo},
    {"java.lang.Byte", bigIntOrNothingTypeInfo},
    {"java.lang.Short", bigIntOrNothingTypeInfo},
    {"java.lang.Integer", bigIntOrNothingTypeInfo},
    {"java.lang.Long", bigIntOrNothingTypeInfo},
    // a Character is converted to an integer; a Character parameter takes a Character, not an integer, as in Java
    {"java.lang.Character", bigIntOrNothingTypeInfo},
    {"java.lang.Void", nothingTypeInfo},
    // the date and time classes whose values are converted to dates (see JavaToQore::convertToQore()); a date
    // passed for one of them is converted to it (see QoreToJava::toObject()), and the Java object is accepted as well
    {"java.time.ZonedDateTime", dateOrNothingTypeInfo},
    {"java.time.OffsetDateTime", dateOrNothingTypeInfo},
    {"java.time.OffsetTime", dateOrNothingTypeInfo},
    {"java.time.LocalDateTime", dateOrNothingTypeInfo},
    {"java.time.LocalDate", dateOrNothingTypeInfo},
    {"java.time.LocalTime", dateOrNothingTypeInfo},
    {"java.time.Instant", dateOrNothingTypeInfo},
    {"java.sql.Timestamp", dateOrNothingTypeInfo},
    {"java.sql.Date", dateOrNothingTypeInfo},
    {"java.sql.Time", dateOrNothingTypeInfo},
    {"org.qore.jni.QoreRelativeTime", dateOrNothingTypeInfo},
    {"java.math.BigDecimal", numberOrNothingTypeInfo},
    {"org.qore.jni.QoreObject", objectOrNothingTypeInfo},
    {"org.qore.jni.QoreClosureMarker", codeOrNothingTypeInfo},
    {"org.qore.jni.QoreClosure", codeOrNothingTypeInfo},
};

QoreJniClassMap::qt2jmap_t QoreJniClassMap::qt2jmap;

QoreJniClassMap::jpmap_t QoreJniClassMap::jpmap = {
    {"byte", {bigIntTypeInfo, "B"}},
    {"char", {bigIntTypeInfo, "C"}},
    {"int", {bigIntTypeInfo, "I"}},
    {"long", {bigIntTypeInfo, "J"}},
    {"short", {bigIntTypeInfo, "S"}},
    {"double", {floatTypeInfo, "D"}},
    {"float", {floatTypeInfo, "F"}},
    {"void", {nothingTypeInfo, "V"}},
    {"boolean", {boolTypeInfo, "Z"}},
};

static std::string get_class_hash(const QoreClass& qc) {
    std::string rv = qc.getNamespacePath();
    SimpleRefHolder<BinaryNode> b(qc.getBinaryHash());
    rv += std::string(reinterpret_cast<const char*>(b->getPtr()), b->size());

    /*
    QoreString hex;
    hex.concatHex(*b);
    printd(5, "get_class_hash() '%s': <%s>\n", qc.getName(), hex.c_str());
    */

    /*
    std::string name = qc.getNamespacePath();
    rv.insert(0, name);
    */

    return rv;
}

QoreProgram* jni_get_program_context() {
    QoreProgram* pgm = nullptr;
    jni_get_context(pgm);
    return pgm;
}

JniExternalProgramData* jni_get_context() {
    QoreProgram* pgm = nullptr;
    return jni_get_context(pgm);
}

JniExternalProgramData* jni_get_context(QoreProgram*& pgm) {
    JniExternalProgramData* jpc;

    // first try to get any provided context
    if (pgm) {
        jpc = static_cast<JniExternalProgramData*>(pgm->getExternalData("jni"));
        if (jpc) {
            return jpc;
        }
    }

    // next try to get the actual Program context of the current object
    QoreProgram* pgm0 = getProgram();
    if (pgm0 && pgm0 != pgm) {
        jpc = static_cast<JniExternalProgramData*>(pgm0->getExternalData("jni"));
        if (jpc) {
            pgm = pgm0;
            return jpc;
        }
    }

    // then try the Program context of the code; for library code that a sandbox governs, the Program of the code that
    // it serves, or none if that is not known (qore#7394)
    bool known;
    QoreProgram* pgm1 = jni_calling_code_program(qore_get_call_program_context(), known);
    if (pgm1 && pgm1 != pgm0 && pgm1 != pgm) {
        jpc = static_cast<JniExternalProgramData*>(pgm1->getExternalData("jni"));
        if (jpc) {
            pgm = pgm1;
            return jpc;
        }
    }
    pgm = nullptr;
    return nullptr;
}

JniExternalProgramData* jni_get_context_unconditional(JniContextProgramHolder& holder) {
    QoreProgram* pgm = nullptr;
    return jni_get_context_unconditional(pgm, holder);
}

JniExternalProgramData* jni_get_context_or_global(QoreProgram*& pgm, JniContextProgramHolder& holder) {
    JniExternalProgramData* jpc = jni_get_context(pgm);
    if (!jpc) {
        // held, so that the module's shutdown does not delete the Program while the caller uses it (qore#6829)
        pgm = Globals::getJavaContextProgram(holder);
        if (!pgm) {
            // a Java thread can call into Qore during the module's shutdown (ex: an ActiveMQ/JMS listener thread),
            // after the global context Program has been deleted by Globals::clearGlobalContext(), which is not
            // created again then
            return nullptr;
        }
        jpc = static_cast<JniExternalProgramData*>(pgm->getExternalData("jni"));
        assert(jpc);
#ifdef DEBUG
        // a test can hold the thread here, after it has obtained the Program and its jni data and before it uses them
        // (qore#6829)
        if (dbg_jni_context_program_hook_set.load(std::memory_order_acquire)) {
            dbg_jni_run_context_program_hook();
        }
#endif
    }
    return jpc;
}

JniExternalProgramData* jni_get_context_unconditional(QoreProgram*& pgm, JniContextProgramHolder& holder) {
    JniExternalProgramData* jpc = jni_get_context_or_global(pgm, holder);
    if (!jpc) {
        throw BasicException("the jni module is being shut down; no Program context is available");
    }
    return jpc;
}

// returns the jni data of the given Program, creating it if necessary, or, with no Program, the jni data of the
// global Java context Program
static JniExternalProgramData* jni_get_create_program_data(QoreProgram*& pgm, JniContextProgramHolder& holder) {
    if (pgm) {
        JniExternalProgramData* jpc = JniExternalProgramData::getCreateJniProgramData(pgm);
        assert(jpc);
        return jpc;
    }
    return jni_get_context_unconditional(pgm, holder);
}

JniExternalProgramData* jni_get_create_context(QoreProgram*& pgm, JniContextProgramHolder& holder) {
    pgm = nullptr;
    JniExternalProgramData* jpc = jni_get_context(pgm);
    if (jpc) {
        return jpc;
    }
    // no Program in the context has jni data: it is created in the Program of the calling code (qore#6801), never in
    // the shared Program of library code that a sandbox governs (qore#7394)
    pgm = jni_calling_code_program_for_state(qore_get_call_program_context());
    return jni_get_create_program_data(pgm, holder);
}

JniExternalProgramData* jni_get_create_call_context(QoreProgram*& pgm, JniContextProgramHolder& holder) {
    // never the shared Program of library code that a sandbox governs (qore#7394)
    pgm = jni_calling_code_program_for_state(qore_get_call_program_context());
    return jni_get_create_program_data(pgm, holder);
}

static QoreNamespace* jni_find_create_namespace(QoreNamespace& jns, const char* name, const char*& sn) {
    printd(LogLevel, "jni_find_create_namespace() jns: %p '%s'\n", &jns, name);

    sn = rindex(name, '.');

    QoreNamespace* ns;
    // find parent namespace
    if (!sn) {
        ns = &jns;
        sn = name;
        printd(LogLevel, "jni_find_create_namespace() same namespace\n");
    } else {
        QoreString nsp(name);
        nsp.replaceAll(".", "::");
        ++sn;
        ns = jns.findCreateNamespacePath(nsp.c_str());
        printd(LogLevel, "jni_find_create_namespace() jns target: %p '%s' nsp: '%s' ns: %p '%s' new: '%s'\n", &jns,
            jns.getName(), nsp.c_str(), ns, ns->getPath(true).c_str(), sn);
    }

    return ns;
}

namespace {
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
//! Returns the namespace of a class name in a Jni namespace tree, without creating it; the last element of the name
//! is returned in \a sn
QoreNamespace* jni_find_namespace(QoreNamespace& jns, const char* name, const char*& sn) {
    sn = rindex(name, '.');
    if (!sn) {
        sn = name;
        return &jns;
    }
    ++sn;
    QoreNamespace* ns = &jns;
    const char* p = name;
    while (ns && p < sn - 1) {
        const char* e = strchr(p, '.');
        assert(e);
        ns = ns->findLocalNamespace(std::string(p, e - p).c_str());
        p = e + 1;
    }
    return ns;
}

//! Makes the name of the Qore class of an inner Java class (ex: a.B$C -> a.B__C); returns the position of the '$'
int jni_mangle_inner_class_name(QoreString& name) {
    int ic_idx = name.rfind('$');
    if (ic_idx != -1) {
        name.replaceChar(ic_idx, '_');
        name.insertch('_', ic_idx + 1, 1);
    }
    return ic_idx;
}
#endif

//! Makes the Qore path of a class from its Qore name with '.' separators
void jni_make_class_path(const QoreString& name, QoreString& path) {
    path = name;
    path.replaceAll(".", "::");
    path.insert("::Jni::", 0);
}

#ifdef _QORE_HAS_PENDING_CLASS_TYPE
//! Makes the Qore name of a class with '.' separators from its Qore path (see jni_make_class_path())
void jni_name_from_class_path(const char* path, QoreString& name) {
    assert(!strncmp(path, "::Jni::", 7));
    name = path + 7;
    name.replaceAll("::", ".");
}

//! Returns the class created for a Java class in a namespace, by the Java name of the class, or nullptr
JniQoreClass* jni_find_java_class_in_ns(QoreNamespace* ns, const char* sn, const QoreString& name) {
    if (!ns) {
        return nullptr;
    }
    QoreClass* ec = ns->findLocalClass(sn);
    if (!ec || strcmp(ec->getLanguage(), "Java")) {
        return nullptr;
    }
    JniQoreClass* jqc = static_cast<JniQoreClass*>(ec);
    return jqc->getJavaName() == name.c_str() ? jqc : nullptr;
}
#endif
}

#ifdef JNI_INIT_BACKGROUND
void QoreJniClassMap::staticInitBackground(ExceptionSink* xsink, void* pgm_ptr) {
    QoreProgram* pgm = static_cast<QoreProgram*>(pgm_ptr);
    // set program context for initialization
    QoreProgramContextHelper pgm_ctx(pgm);

    // ensure that the parent thread is signaled on exit
    InitSignaler signaler;
    try {
        qjcm.initIntern(pgm);
    } catch (jni::Exception& e) {
        // a Java exception is described as text: converting it would create the Qore class of the exception with the
        // class map whose initialization failed (qore#7985)
        JavaException* je = dynamic_cast<JavaException*>(&e);
        if (je) {
            xsink->raiseException("JNI-ERROR", je->toString());
        } else {
            e.convert(xsink);
        }
    }
}
#endif

#ifdef DEBUG
void QoreJniClassMap::dbgStartupOtherThread(QoreProgram* pgm) {
    // the lookups: a class that is not in the class map yet, a class that is (java.lang.Object), and the latter
    // through findLoadClass() (load_class()); each result is printed on its own line
    std::vector<std::string> results;
    // the thread is joined while this thread initializes the module: it must not wait for this thread
    std::thread t([this, pgm, &results] () {
        QoreForeignThreadHelper qfth;
        for (int i = 0; i < 3; ++i) {
            static const char* labels[] = {"missing", "present", "load"};
            std::string result;
            ExceptionSink xsink;
            try {
                Env env;
                if (i == 2) {
                    LocalReference<jclass> jc(findLoadClass("java/lang/Object", pgm));
                    result = jc ? "found" : "not found";
                } else {
                    // classes of the JDK, which are created in the global class map, with the Program of the
                    // initialization, which has the class loader
                    JniQoreClass* qc = findCreateQoreClass(env, i ? "java.lang.Object" : "java.util.ArrayList", pgm);
                    result = qc ? std::string("created ") + qc->getName() : std::string("no class");
                }
            } catch (jni::Exception& e) {
                e.convert(&xsink);
            }
            if (xsink) {
                QoreStringNodeValueHelper desc(xsink.getExceptionDesc());
                result = std::string("refused: ") + desc->c_str();
                xsink.clear();
            }
            results.push_back(std::string(labels[i]) + ": " + result);
        }
        Jvm::threadCleanup();
    });
    t.join();
    for (auto& i : results) {
        fprintf(stderr, "jni-dbg: startup other thread: %s\n", i.c_str());
    }
    fflush(stderr);
}
#endif

void QoreJniClassMap::init(QoreProgram* pgm, bool already_initialized) {
    assert(pgm);
    if (already_initialized) {
        qjcm.initIntern(pgm);
        return;
    }

    // issue #3199: perform initialization in the background
    ExceptionSink xsink;
#ifdef JNI_INIT_BACKGROUND
    // grab init mutex
    std::unique_lock<std::mutex> init_lock(init_mutex);
    q_start_thread(&xsink, &staticInitBackground, pgm);
    // wait for initialization to complete
    init_cond.wait(init_lock);
#else
    // there should be no reason to initialize in a background thread; an exception is described by the caller
    // (jni_module_init_finalize()), which describes a Java exception as text: converting it here would create the
    // Qore class of the exception with the class map whose initialization failed (qore#7985)
#ifdef DEBUG
    try {
        qjcm.initIntern(pgm);
    } catch (...) {
        // a test hook: another thread tries to create a class once the initialization has failed (qore#7985)
        const char* hook = getenv("QORE_JNI_DBG_STARTUP_OTHER_THREAD");
        if (hook && !strcmp(hook, "failed")) {
            qjcm.dbgStartupOtherThread(pgm);
        }
        throw;
    }
#else
    qjcm.initIntern(pgm);
#endif
#endif

    // if the background thread threw an exception, then rethrow it here
    if (xsink) {
        throw XsinkException(xsink);
    }
}

//! Records a failure of initIntern(), at any point, so that no class is created or used then (qore#7985)
class QoreJniClassMap::InitFailureGuard {
public:
    //! another thread cannot use the class map from now on until the initialization succeeds
    DLLLOCAL InitFailureGuard(QoreJniClassMap& map) : map(map) {
        JniClassMapLocker al;
        assert(!map.init_tid.load(std::memory_order_relaxed));
        map.init_tid.store(q_gettid(), std::memory_order_relaxed);
    }

    DLLLOCAL ~InitFailureGuard() {
        if (!ok) {
            JniClassMapLocker al;
            map.bootstrap_failed = true;
            map.bootstrap_tid.store(0, std::memory_order_relaxed);
            map.init_tid.store(0, std::memory_order_relaxed);
        }
    }

    //! the initialization succeeded: other threads can use the class map
    DLLLOCAL void commit() {
        JniClassMapLocker al;
        ok = true;
        map.init_tid.store(0, std::memory_order_relaxed);
    }

private:
    QoreJniClassMap& map;
    bool ok = false;
};

//! Publishes the classes that initIntern() created, and ends the deferral of their publication (qore#7702)
/** publish() publishes classes that can be used: initIntern() resolves their abstract methods first, and they are
    then saved in the compilation cache and added to the Programs that they were added to while they were not
    published.

    If the initialization fails, the destructor publishes the classes as they are only so that their namespaces own
    them: their abstract methods are not resolved, and they are neither saved in the compilation cache nor added to a
    Program, as the module is not loaded and its rollback destroys the class map with the classes
    (jni_module_init_rollback()); no code can use them.
*/
class QoreJniClassMap::BootstrapPublisher {
public:
    DLLLOCAL BootstrapPublisher(QoreJniClassMap& map) : map(map) {
    }

    DLLLOCAL ~BootstrapPublisher() {
        if (!done) {
            try {
                // the initialization failed: the classes are only given to their namespaces
                publishIntern(false);
            } catch (...) {
                // the initialization fails with its own exception
            }
        }
    }

    //! Publishes the classes in their namespaces, then adds them to the Programs that they were added to while they
    //! were not published
    DLLLOCAL void publish() {
        publishIntern(true);
    }

private:
    QoreJniClassMap& map;
    bool done = false;

    //! Publishes the classes in their namespaces; if \a usable, also saves them in the compilation cache and adds
    //! them to the Programs that they were added to while they were not published
    DLLLOCAL void publishIntern(bool usable) {
        // the classes are published in the order they were built; a class is removed from the list once published,
        // so that the destructor publishes the others if publishing one fails; the classes are created by this
        // thread only while it publishes them
        {
            JniClassMapLocker al;
            std::vector<std::pair<QoreNamespace*, JniQoreClass*>>& v = map.bootstrap_unpublished;
            size_t i = 0;
            try {
                for (size_t e = v.size(); i < e; ++i) {
                    v[i].first->addSystemClass(v[i].second);
                }
            } catch (...) {
                v.erase(v.begin(), v.begin() + i);
                // the initialization fails: no class is created from now on (qore#7985)
                map.bootstrap_failed = true;
                map.bootstrap_tid.store(0, std::memory_order_relaxed);
                throw;
            }
            v.clear();
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
            // the pending class types of the classes are bound now that they are published (qore#7703)
            if (usable) {
                for (auto& b : map.bootstrap_bind) {
                    map.bindPending(map, std::get<2>(b).c_str(), std::get<0>(b), std::get<1>(b));
                }
            }
            map.bootstrap_bind.clear();
#endif
            if (!usable) {
                // the initialization failed: no class is created from now on (qore#7985)
                map.bootstrap_failed = true;
            }
            // another thread finds the classes published from now on
            map.bootstrap_tid.store(0, std::memory_order_relaxed);
        }
        done = true;
        std::vector<std::pair<JniExternalProgramData*, JniQoreClass*>> saves;
        saves.swap(map.bootstrap_save);
        std::vector<std::pair<std::string, QoreProgram*>> adds;
        adds.swap(map.bootstrap_add_to_program);
        if (!usable) {
            // the initialization failed: the classes are destroyed with the class map (see the class description)
            return;
        }
        // the Java references of the published classes are saved outside m (codeGenLock), as for the classes created
        // after the initialization, now that their signature hashes are set
        for (auto& i : saves) {
            i.first->saveClass(*i.second, static_cast<Class*>(i.second->getManagedUserData())->getJavaObjectRef());
        }
        // each class is added once
        std::set<std::pair<std::string, QoreProgram*>> added;
        // the class is looked up again: a class whose build failed is not in the map
        for (auto& i : adds) {
            if (!added.insert(i).second) {
                continue;
            }
            JniQoreClass* qc;
            {
                JniClassMapLocker al;
                qc = map.findInternal(i.first.c_str());
            }
            if (qc && qc->getNamespace()) {
                map.addClassToProgram(qc, i.first.c_str(), i.second);
            }
        }
    }
};

namespace {
// defined with its lock below (qore#7993)
void jni_resolve_abstract_methods(JniQoreClass& qc, const char* jpath, bool copy);
}

#ifdef _QORE_HAS_PENDING_CLASS_TYPE
namespace {
//! A class that is not created when a signature names it while a class is built on the thread (qore#7703)
struct JniDeferredClass {
    //! the Java internal name
    std::string jpath;
    //! the Java binary name
    std::string cname;
    //! the Java class; a reference is held
    Class* jc;
    //! true if the class is loaded by the base class loader
    bool base;
    //! the Program of the build that named the class; only compared with the Program of the drain, never used: the
    //! Program can be deleted before the drain
    const QoreProgram* pgm;
};

//! The class builds in progress on the thread, and the classes queued for creation once they are published
//! (qore#7703)
struct JniThreadBuildState {
    //! the number of class builds in progress on the thread
    int depth = 0;
    //! true while the queue is drained
    bool draining = false;
    //! the classes to create once the outermost build is published, in the order they were named
    std::vector<JniDeferredClass> queue;
    //! the Java internal names of the classes in the queue, with the Program of the build that named them: a class
    //! named by builds for several Programs is queued for each of them, as each drain creates only the classes of its
    //! own Program (see QoreJniClassMap::drainDeferredClasses())
    std::set<std::pair<std::string, const QoreProgram*>> queued;

    //! Drops the queue; the pending class types of the classes stay registered and unbound, and the classes are
    //! created when they are used
    DLLLOCAL void dropQueue() noexcept {
        for (JniDeferredClass& i : queue) {
            // the entries drained have no reference
            if (i.jc) {
                i.jc->deref();
            }
        }
        queue.clear();
        queued.clear();
    }
};

thread_local JniThreadBuildState jni_build_state;

//! Counts a class build in progress on the thread while it exists (qore#7703)
/** When the outermost build ends without being published, the classes queued meanwhile are dropped
*/
class JniClassBuildDepthHelper {
public:
    DLLLOCAL JniClassBuildDepthHelper() {
        ++jni_build_state.depth;
    }

    DLLLOCAL ~JniClassBuildDepthHelper() {
        if (active) {
            end(false);
        }
    }

    //! Ends the build; returns true if the queue is to be drained now: the outermost build is published, and no drain
    //! is in progress
    DLLLOCAL bool end(bool published) noexcept {
        assert(active);
        active = false;
        assert(jni_build_state.depth > 0);
        if (--jni_build_state.depth || jni_build_state.draining) {
            return false;
        }
        if (!published) {
            jni_build_state.dropQueue();
            return false;
        }
        return !jni_build_state.queue.empty();
    }

private:
    bool active = true;
};
}
#endif

void QoreJniClassMap::initIntern(QoreProgram* pgm) {
    // from the start of the initialization until it succeeds, another thread cannot use the class map, and any
    // failure, also after the classes are published, is recorded, so that no class is created or used then
    // (qore#7985); declared first, so that it records a failure after the publisher has published the classes for
    // their namespaces
    InitFailureGuard init_guard(*this);

    // create java.lang namespace with automatic class loader handler; each namespace is owned until its parent takes
    // it, so that it is not leaked if a call before can fail to allocate (qore#8872)
    {
        std::unique_ptr<QoreNamespace> javans(new QoreNamespace("Jni::java"));
        {
            std::unique_ptr<QoreNamespace> langns(new QoreNamespace("Jni::java::lang"));
            langns->setClassHandler(jni_class_handler);
            // a test fail point: the namespaces cannot be added
            DBG_JNI_ALLOC_FAIL_POINT(InitNamespace);
            javans->addInitialNamespace(langns.release());
        }

        // add "java" to "Jni" namespace
        default_jns->addInitialNamespace(javans.release());
    }

    Env env;

    // the variants of varargs methods with typed elements take a JavaArray for the array (see
    // jni_add_loose_varargs_variants()), so its class must exist before any Java class is created
    if (!QC_JAVAARRAY) {
        preinitJavaArrayClass();
    }

    // the classes created from here on by this thread are published at the end, once all of them have their members
    // (qore#7702); if the initialization fails, they are published as they are, so that their namespaces own them
    assert(!bootstrap_tid.load(std::memory_order_relaxed));
    bootstrap_tid.store(q_gettid(), std::memory_order_relaxed);
    BootstrapPublisher publisher(*this);

    // add "Object" class
    // find/create parent namespace in default / master Jni namespace first
    const char* sn;
    QoreNamespace* ns = jni_find_create_namespace(*default_jns, "java.lang.Object", sn);

    {
#ifdef _QORE_HAS_CLASS_OWNER_MODULE_HELPER
        // java.lang.Object, created here and not with findCreateQoreClassInBase(), is owned by this module like the
        // other classes of the shared class loader, also when Java loads Qore (no module context); limited to it, so
        // that the module's other builtin classes keep the module of the context (qore#7858)
        QoreClassOwnerModuleHelper object_owner("jni");
#endif
        // the class and its Java class are held until createClassInNamespace() takes them, so that they are not
        // leaked if a step before fails (qore#8737)
        QoreClassHolder object_holder(new JniQoreClass(pgm, "Object", "Jni::java::lang::Object", "java.lang.Object"));
        JniQoreClass* object_qc = static_cast<JniQoreClass*>(static_cast<QoreClass*>(object_holder));
        DBG_JNI_ALLOC_FAIL_POINT(ClassInternalName);
        object_qc->setJavaInternalName("java/lang/Object");
        SimpleRefHolder<Class> object_jc(Functions::loadClass(env, "java/lang/Object"));
        QC_OBJECT = object_qc;
        CID_OBJECT = QC_OBJECT->getID();
        createClassInNamespace(ns, *default_jns, "java/lang/Object", object_jc.release(),
            static_cast<JniQoreClass*>(object_holder.release()), *this, pgm);
    }

    QC_CLASS = findCreateQoreClass(env, "java.lang.Class", pgm);
    CID_CLASS = QC_CLASS->getID();
    QC_METHOD = findCreateQoreClass(env, "java.lang.reflect.Method", pgm);
    CID_METHOD = QC_METHOD->getID();
    QC_CLASSLOADER = findCreateQoreClass(env, "java.lang.ClassLoader", pgm);
    CID_CLASSLOADER = QC_CLASSLOADER->getID();
    QC_THROWABLE = findCreateQoreClass(env, "java.lang.Throwable", pgm);
    CID_THROWABLE = QC_THROWABLE->getID();
    QC_INVOCATIONHANDLER = findCreateQoreClass(env, "java.lang.reflect.InvocationHandler", pgm);
    CID_INVOCATIONHANDLER = QC_INVOCATIONHANDLER->getID();

    QC_ZONEDDATETIME = findCreateQoreClass(env, "java.time.ZonedDateTime", pgm);
    CID_ZONEDDATETIME = QC_ZONEDDATETIME->getID();

    // populate classes after initial hierarchy done
    init_done = true;

#ifdef DEBUG
    // a test hook: another thread tries to create a class while the classes are not published yet (qore#7985); with
    // "failed", it tries once the initialization has failed instead (see init())
    {
        const char* hook = getenv("QORE_JNI_DBG_STARTUP_OTHER_THREAD");
        if (hook && strcmp(hook, "failed") && strcmp(hook, "published")) {
            dbgStartupOtherThread(pgm);
        }
    }
#endif

    // now populate all classes created up until now
    {
        // copy all classes to a vector
        std::vector<JniQoreClass*> cvec;
        cvec.reserve(jcmap.size());
        for (auto& i : jcmap) {
            cvec.push_back(i.second);
        }
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
        // the classes are built: a class that their signatures name and that is not created is created once all of
        // them have their members, so that no class is built on a parent class without its members (qore#7703)
        JniClassBuildDepthHelper build_depth;
#endif
        // populate all classes in the vector
        for (auto& i : cvec) {
            // the classes of the shared class loader: their members are called by every Program (qore#8285)
            populateQoreClass(*i, static_cast<Class*>(i->getManagedUserData()), pgm,
                JniAccessTarget{Globals::allUnnamedModule, nullptr});
        }
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
        if (build_depth.end(true)) {
            drainDeferredClasses(pgm);
        }
#endif
    }

    // rescan all classes
    for (auto& i : jcmap) {
        i.second->rescanParents();
    }

    // publish the classes created by this function, now that their members have been added: the abstract methods of
    // each class are resolved with the members of the class and of its parent classes, in the order the classes were
    // built, which is the order of the parent classes first, except for a class built while its parent class was
    // populated, as for the classes created after the initialization; a class is published in its namespace with its
    // members (qore#7702)
    for (auto& i : bootstrap_unpublished) {
        // the internal name of the class, as the other resolutions are given (qore#7993)
        std::string jpath = i.second->getJavaBinaryName();
        assert(!jpath.empty());
        std::replace(jpath.begin(), jpath.end(), '.', '/');
        jni_resolve_abstract_methods(*i.second, jpath.c_str(), false);
    }
    publisher.publish();

#ifdef DEBUG
    // a test hook: another thread tries to use the classes once they are published, before the initialization ends
    // (qore#7985)
    {
        const char* hook = getenv("QORE_JNI_DBG_STARTUP_OTHER_THREAD");
        if (hook && !strcmp(hook, "published")) {
            dbgStartupOtherThread(pgm);
        }
    }
    // a test fail point: the initialization fails once its classes are published (qore#7985)
    if (dbg_jni_fail_at(DbgJniFailPoint::InitTail)) {
        throw BasicException("DBG-JNI-FAIL-POINT: init-tail");
    }
#endif

    // add low-level API classes
    {
        // the namespaces are attached to the namespaces of the class map before anything is added to them, and each
        // one is owned until its parent takes it, so that none is leaked if a call can fail to allocate: the class map
        // owns them then, and the rollback of a failed initialization releases them with their classes, as it does
        // the classes of the Java classes (qore#8872)
        {
            std::unique_ptr<QoreNamespace> org(new QoreNamespace("Jni::org"));
            {
                std::unique_ptr<QoreNamespace> qore(new QoreNamespace("Jni::org::qore"));
                qore->addInitialNamespace(new QoreNamespace("Jni::org::qore::jni"));
                org->addInitialNamespace(qore.release());
            }
            default_jns->addInitialNamespace(org.release());
        }
        // found again: a namespace added where one of its name exists is merged into that one
        QoreNamespace* jni = default_jns->findLocalNamespace("org");
        jni = jni ? jni->findLocalNamespace("qore") : nullptr;
        jni = jni ? jni->findLocalNamespace("jni") : nullptr;
        assert(jni);

        jni->addSystemClass(initQoreInvocationHandlerClass(*jni));
        jni->addSystemClass(initJavaArrayClass(*jni));
        jni->addSystemClass(initCreatorClasspathClass(*jni));

        // add low-level API functions
        init_jni_functions(*jni);
#ifdef DEBUG
        // debug-build-only diagnostics for regression tests
        init_jni_debug_functions(*jni);
#endif
        // a test fail point: an allocation fails once the namespaces have their classes and functions
        DBG_JNI_ALLOC_FAIL_POINT(InitNamespace);
    }

    // initialize Qore base type -> java class map
    qt2jmap[NT_INT] = GlobalReference<jclass>((jclass)Globals::classPrimitiveLong);
    qt2jmap[NT_FLOAT] = GlobalReference<jclass>((jclass)Globals::classPrimitiveDouble);
    qt2jmap[NT_BOOLEAN] = GlobalReference<jclass>((jclass)Globals::classPrimitiveBoolean);
    qt2jmap[NT_STRING] = env.findClass("java/lang/String").makeGlobal();

    // NOTE: at runtime Qore values will be converted to either java.time.ZonedDateTime or org.qore.jni.QoreRelativeTime
    qt2jmap[NT_DATE] = env.findClass("java/lang/Object").makeGlobal();

    qt2jmap[NT_NUMBER] = env.findClass("java/math/BigDecimal").makeGlobal();
    qt2jmap[NT_BINARY] = GlobalReference<jclass>((jclass)Globals::arrayClassByte);
    // Use Hash class for method signatures (backward compatibility)
    // Note: JavaToQore.cpp already accepts any Map implementation as input
    qt2jmap[NT_HASH] = GlobalReference<jclass>((jclass)Globals::classHash);
    qt2jmap[NT_LIST] = env.findClass("[Ljava/lang/Object;").makeGlobal();
    qt2jmap[NT_NOTHING] = GlobalReference<jclass>((jclass)Globals::classPrimitiveVoid);

    // issu #4593: https://github.com/qorelanguage/qore/issues/4593
    qt2jmap[NT_RUNTIME_CLOSURE] = GlobalReference<jclass>((jclass)Globals::classQoreClosureMarkerImpl);

    // take the template that new Programs get a copy of: the bootstrap classes only.  Classes that Programs
    // import from now on are added to default_jns, which owns them, but not to the template, so that an import
    // is not visible in Programs created after it
    {
        JniClassMapLocker al;
        assert(!program_jns);
        program_jns = default_jns->copy();
    }

    // the initialization succeeded
    init_guard.commit();
}

void jni_purge_program_pending_classes(QoreProgram* pgm) {
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
    JniExternalProgramData* jpc = static_cast<JniExternalProgramData*>(pgm->getExternalData("jni"));
    if (jpc) {
        qjcm.releaseProgramPending(*jpc);
    }
#endif
}

void QoreJniClassMap::destroy(ExceptionSink& xsink) {
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
    // the global pending class types and their types are kept by the library until its cleanup (qore#7703)
    releaseProgramPending(*this);
#endif
    if (program_jns) {
        program_jns->clear(&xsink);
        delete program_jns;
        program_jns = nullptr;
    }
    default_jns->clear(&xsink);
    delete default_jns;
    default_jns = nullptr;
}

// takes an internal name (ex: java/lang/Class)
LocalReference<jclass> QoreJniClassMap::findLoadClass(const QoreString& name, QoreProgram* pgm) {
   Utf8String nameUtf8(name);
   // the name is a NUL-terminated string from here on, so a name with a NUL character is refused (qore#6738)
   return findLoadClass(nameUtf8.name("class name", "class names"), pgm);
}

// takes an internal name (ex: java/lang/Class)
LocalReference<jclass> QoreJniClassMap::findLoadClass(const char* jpath, QoreProgram* pgm) {
    // attaches the thread to the JVM: the returned local reference is created on it, also when the class is found
    // in the cache, which can be the thread's first call into Java (ex: load_class() in a new thread)
    Env env;

    // must be initialized: if there is no Java context below (jpc is nullptr), qc is never assigned
    // before being tested, which would otherwise read an indeterminate value
    JniQoreClass* qc = nullptr;

    // fast path: the class is already in the global cache.  This path only reads jcmap under a brief
    // m; it cannot reach Java or module loading (see JniClassMapLocker)
    {
        JniClassMapLocker al;
        // before the cache is searched (qore#7985)
        checkUsable(jpath);
        jcmap_t::iterator i = jcmap.find(jpath);
        if (i != jcmap.end()) {
            qc = i->second;
            //printd(LogLevel, "findLoadClass() '%s': %p (cached)\n", jpath, qc);
        }
    }

    if (!qc) {
        // slow path: the class may have to be loaded from Java and a Qore class created for it.
        // loadClass() and findCreateQoreClass() call into Java and can drive classloading that calls
        // back into module loading, so they must run with m NOT held (m is never held
        // across a module load; see JniClassMapLocker)
        JniExternalProgramData* jpc;
        if (!pgm) {
            jpc = jni_get_context();
        } else {
            jpc = static_cast<JniExternalProgramData*>(pgm->getExternalData("jni"));
        }

        {
            // re-check the caches under a brief m: another thread may have created the class after
            // the fast path released m above
            JniClassMapLocker al;
            checkUsable(jpath);
            jcmap_t::iterator i = jcmap.find(jpath);
            if (i != jcmap.end()) {
                qc = i->second;
                //printd(LogLevel, "findLoadClass() '%s': %p (cached 2)\n", jpath, qc);
            } else if (jpc) {
                assert(static_cast<QoreJniClassMapBase*>(jpc) != static_cast<QoreJniClassMapBase*>(this));
                qc = jpc->find(jpath);
            }
        }

        //printd(5, "findLoadClass() '%s': qc: %p pgm: %p jpc: %p\n", jpath, qc, pgm, jpc);
        if (!qc) {
            // create the class with NO global lock held; findCreateQoreClass() coordinates
            // concurrent/recursive creation internally
            bool base;
            SimpleRefHolder<Class> cls(loadClass(env, jpath, base, jpc));

            QoreString cpath(jpath);
            cpath.replaceAll("/", ".");
            //cpath.replaceAll("$", "__");

            // do not create Qore classes for classes imported from Qore
            if (cpath.startsWith("qore.") || cpath.startsWith("qoremod.")
                || cpath.startsWith("python.") || cpath.startsWith("pythonmod.")) {
                return cls->toLocal();
            }
            qc = findCreateQoreClass(env, cpath, jpath, cls.release(), base, pgm);
            assert(qc);
            //printd(5, "findLoadClass() '%s': %p (created) pgm: %p\n", jpath, qc, pgm);
        }
    }

    assert(qc);
    return static_cast<Class*>(qc->getManagedUserData())->toLocal();
}

QoreValue QoreJniClassMap::getValue(LocalReference<jobject>& obj, QoreProgram* pgm, bool compat_types) {
    Env env;

    // see if object is an array
    LocalReference<jclass> jc = env.getObjectClass(obj);

    if (env.callBooleanMethod(jc, Globals::methodClassIsArray, nullptr)) {
        ReferenceHolder<> return_value(nullptr);
        Array::getList(return_value, env, obj.cast<jarray>(), jc, pgm, compat_types);
        return return_value.release();
    }

    if (env.isSameObject(jc, Globals::classInteger)) {
        return env.callIntMethod(obj, Globals::methodIntegerIntValue, nullptr);
    }

    if (env.isSameObject(jc, Globals::classLong))
        return env.callLongMethod(obj, Globals::methodLongLongValue, nullptr);

    if (env.isSameObject(jc, Globals::classShort))
        return env.callShortMethod(obj, Globals::methodShortShortValue, nullptr);

    if (env.isSameObject(jc, Globals::classByte))
        return env.callByteMethod(obj, Globals::methodByteByteValue, nullptr);

    if (env.isSameObject(jc, Globals::classBoolean)) {
        return (bool)env.callBooleanMethod(obj, Globals::methodBooleanBooleanValue, nullptr);
    }

    if (env.isSameObject(jc, Globals::classDouble))
        return (double)env.callDoubleMethod(obj, Globals::methodDoubleDoubleValue, nullptr);

    if (env.isSameObject(jc, Globals::classFloat))
        return (double)env.callFloatMethod(obj, Globals::methodFloatFloatValue, nullptr);

    if (env.isSameObject(jc, Globals::classCharacter))
        return (int64)env.callCharMethod(obj, Globals::methodCharacterCharValue, nullptr);

    // check for microsoft.sql.DateTimeOffset
    {
        LocalReference<jstring> clsName = env.callObjectMethod(jc, Globals::methodClassGetName,
            nullptr).as<jstring>();
        Env::GetStringUtfChars tname(env, clsName);
        // the whole name is compared, as it can have a NUL character (qore#6738)
        if (tname == "microsoft.sql.DateTimeOffset") {
            JniPendingContextHelper::set(env);
            LocalReference<jstring> date_str = env.callObjectMethod(obj,
                Globals::methodObjectToString, nullptr).as<jstring>();
            Env::GetStringUtfChars chars(env, date_str);
            return QoreValue(new DateTimeNode(chars.c_str()));
        }
    }

    assert(pgm);
    QoreClass* qc = qjcm.findCreateQoreClass(env, jc, pgm);
    assert(qc);
    return new QoreObject(qc, pgm, new QoreJniPrivateData(obj));
}

static LocalReference<jstring> get_dot_name(Env& env, const char* name) {
    QoreString nname(name);
    nname.replaceAll("/", ".");
    //printd(LogLevel, "using '%s' -> '%s'\n", name, nname.c_str());
    return env.newString(nname.c_str());
}

namespace {
//! Sets the thread's Java context for the lookup of a class that is not in a cache, and restores the previous one
/** JNI FindClass initializes a class that it loads, which runs its static initializers: Java code that runs in the
    context of the Program that the class is loaded for (qore#6551); the lookup can be made in the middle of another
    operation (ex: a conversion), whose context is restored after it; no context is set while the module bootstraps,
    before a Program has a jni context
*/
class JniClassLookupContextHelper {
public:
    DLLLOCAL JniClassLookupContextHelper(Env& env, JniExternalProgramData* jpc) : env(env) {
        if (!Globals::methodQoreURLClassLoaderSetContext || !Globals::methodQoreURLClassLoaderGetCurrent) {
            return;
        }
        QoreProgram* pgm = nullptr;
        // no context is set during the module's shutdown, when no global context Program exists; the global context
        // Program is held only while its class loader is made the context: the context keeps a reference to the
        // class loader, not to the Program
        JniContextProgramHolder ctx_holder;
        JniExternalProgramData* ctx = jpc ? jpc : jni_get_context_or_global(pgm, ctx_holder);
        if (!ctx || !ctx->getClassLoader()) {
            return;
        }
        LocalReference<jobject> current = env.callStaticObjectMethod(Globals::classQoreURLClassLoader,
            Globals::methodQoreURLClassLoaderGetCurrent, nullptr);
        if (current) {
            saved = current.makeGlobal();
        }
        env.callVoidMethod(ctx->getClassLoader(), Globals::methodQoreURLClassLoaderSetContext, nullptr);
    }

    DLLLOCAL ~JniClassLookupContextHelper() {
        if (!saved) {
            return;
        }
        // the destructor can run while an exception propagates: a pending Java exception is set aside for the call
        // and thrown again afterwards
        JNIEnv* jenv = Jvm::getEnv();
        jthrowable pending = jenv->ExceptionOccurred();
        if (pending) {
            jenv->ExceptionClear();
        }
        jenv->CallVoidMethod(saved, Globals::methodQoreURLClassLoaderSetContext);
        if (jenv->ExceptionCheck()) {
            // a failure to restore the context is not reported in place of the operation's own result
            jenv->ExceptionClear();
        }
        if (pending) {
            jenv->Throw(pending);
            jenv->DeleteLocalRef(pending);
        }
    }

private:
    Env& env;
    GlobalReference<jobject> saved;
};
}  // namespace

Class* QoreJniClassMap::loadClass(Env& env, const char* name, bool& base, JniExternalProgramData* jpc) {
    // this path runs only for a class that is not in a cache
    JniClassLookupContextHelper ctx_helper(env, jpc);
    try {
        base = true;

        // first we try to load with the builtin classloader
        return Functions::loadClass(env, name);
    } catch (jni::JavaException& e) {
        // NOTE: JavaException::toString() ignores the exception
        //SimpleRefHolder<QoreStringNode> desc(e.toString());
        //printd(5, "loadClass() %s failed: %s\n", name, desc->c_str());
        e.ignore();
    }
    base = false;
    if (!jpc) {
        jpc = jni_get_context();
        if (!jpc) {
            printd(5, "failed to load class '%s' with default classloader; no program-specific classloader present",
                name);
            // the Java class name is UTF-8; the text of the error is in the default encoding
            throw QoreJniException("JNI-IMPORT-ERROR", "failed to load class '%s' with default classloader; no "
                "program-specific classloader present", jni_utf8_to_default(name).c_str());
        }
    }
    return loadProgramClass(env, name, jpc);
}

Class* QoreJniClassMap::loadBuiltinClass(Env& env, const char* name, bool& base, JniExternalProgramData* jpc) {
    // as loadClass(), but with no fallback to the class loader of a Program (qore#8887)
    JniClassLookupContextHelper ctx_helper(env, jpc);
    base = true;
    return Functions::loadClass(env, name);
}

Class* QoreJniClassMap::loadProgramClass(Env& env, const char* name, JniExternalProgramData* jpc) {
    LocalReference<jstring> jname = get_dot_name(env, name).release();
    jvalue jarg;
    jarg.l = jname;

    LocalReference<jclass> c = env.callObjectMethod(jpc->getClassLoader(),
        Globals::methodQoreURLClassLoaderLoadClass, &jarg).as<jclass>();

    return new Class(c.release());
}

//! Throws an exception if a name that the Qore class of a Java class is made with has a NUL character (qore#6738)
/** The JVM allows a NUL character in the name of a class, method or field, and a Qore name would be cut at it: the
    names of the parent class and the interfaces, which are looked up by name, and of the methods and fields that
    become Qore methods, members, static variables and constants (not those of synthetic members, which are skipped,
    apart from bridge methods, nor of Kotlin default parameter method variants) are checked, before the Qore class is built.  doMethodsIntern(), doFields() and
    addSuperClass() check them again where they are used.

    @throw XsinkException \c JNI-ERROR: a name has a NUL character
*/
static void jni_check_java_names(Class* jc) {
    Env env;
    auto check_class_name = [&env](jobject cls) {
        LocalReference<jstring> name = env.callObjectMethod(cls, Globals::methodClassGetName, nullptr).as<jstring>();
        Env::GetStringUtfChars str(env, name);
        str.name("Java class name", "Java class names");
    };
    LocalReference<jclass> parent = env.callObjectMethod(jc->getJavaObject(), Globals::methodClassGetSuperClass,
        nullptr).as<jclass>();
    if (parent) {
        check_class_name(parent);
    }
    LocalReference<jobjectArray> interfaces = jc->getInterfaces();
    for (jsize i = 0, e = interfaces ? env.getArrayLength(interfaces) : 0; i < e; ++i) {
        check_class_name(env.getObjectArrayElement(interfaces, i));
    }
    LocalReference<jobjectArray> methods = jc->getDeclaredMethods();
    for (jsize i = 0, e = methods ? env.getArrayLength(methods) : 0; i < e; ++i) {
        LocalReference<jobject> m = env.getObjectArrayElement(methods, i);
        int mods = env.callIntMethod(m, Globals::methodMethodGetModifiers, nullptr);
        if ((mods & ACC_SYNTHETIC) && !(mods & ACC_BRIDGE)) {
            continue;
        }
        LocalReference<jstring> name = env.callObjectMethod(m, Globals::methodMethodGetName, nullptr).as<jstring>();
        Env::GetStringUtfChars str(env, name);
        // a Kotlin default parameter method variant is skipped, as in doMethodsIntern()
        if (strstr(str.c_str(), "$default")) {
            continue;
        }
        str.name("Java method name", "Java method names");
    }
    LocalReference<jobjectArray> fields = jc->getDeclaredFields();
    for (jsize i = 0, e = fields ? env.getArrayLength(fields) : 0; i < e; ++i) {
        LocalReference<jobject> f = env.getObjectArrayElement(fields, i);
        int mods = env.callIntMethod(f, Globals::methodFieldGetModifiers, nullptr);
        if (mods & ACC_SYNTHETIC) {
            continue;
        }
        LocalReference<jstring> name = env.callObjectMethod(f, Globals::methodFieldGetName, nullptr).as<jstring>();
        Env::GetStringUtfChars str(env, name);
        str.name("Java field name", "Java field names");
    }
    // the constructors are listed here too, as the methods and the fields are above: an error listing them (ex: a
    // NoClassDefFoundError for a parameter type) is raised before the partial class of the class can be used by
    // another class, so that the build does not fail after that (qore#7985)
#ifdef DEBUG
    // a test fail point: listing the constructors fails with a Java exception (qore#7985)
    if (dbg_jni_fail_at(DbgJniFailPoint::ClassConstructors)) {
        jni_throw_runtime_exception(*env, "DBG-JNI-FAIL-POINT: class-constructors");
        throw JavaException();
    }
#endif
    LocalReference<jobjectArray> constructors = jc->getDeclaredConstructors();
}

namespace {
//! How the entry of a class map with a key is for a Java class (qore#8072)
enum class JniKeyMatch {
    None,   //!< the map has no entry with the key
    Same,   //!< the entry is for the class
    Other,  //!< the entry is for another class of the same name
};

//! Returns true if the Qore class is for the Java class, or if its Java class is not known (qore#8072)
bool jni_is_class_of(Env& env, const JniQoreClass& qc, jclass jc) {
    const Class* c = static_cast<const Class*>(qc.getManagedUserData());
    return !c || env.isSameObject(c->getJavaObject(), jc);
}

//! Returns how the entry of the map with the key is for the Java class; called with QoreJniClassMap::m held
JniKeyMatch jni_class_key_match(Env& env, const QoreJniClassMapBase& map, const std::string& key, jclass jc) {
    // an entry whose Java class is not known is taken to be for the class
    auto match = [&env, jc] (const Class* c) {
        return !c || env.isSameObject(c->getJavaObject(), jc) ? JniKeyMatch::Same : JniKeyMatch::Other;
    };
    if (const JniQoreClass* qc = map.findInternal(key.c_str())) {
        return jni_is_class_of(env, *qc, jc) ? JniKeyMatch::Same : JniKeyMatch::Other;
    }
    QoreJniClassMapBase::in_progress_class_map_t::const_iterator i = map.jcmap_inprogress.find(key);
    if (i != map.jcmap_inprogress.end()) {
        return match(i->second->jc);
    }
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
    QoreJniClassMapBase::pending_class_map_t::const_iterator pi = map.pending_classes.find(key);
    if (pi != map.pending_classes.end()) {
        return match(pi->second.jc);
    }
#endif
    // the marker of an unusable class does not keep its Java class: the key is the class's, and the class cannot be
    // used (qore#8872)
    if (map.findUnusable(key)) {
        return JniKeyMatch::Same;
    }
    return JniKeyMatch::None;
}
}  // namespace

std::string QoreJniClassMap::getClassKey(Env& env, const QoreJniClassMapBase& map, const char* jpath, jclass jc) {
    assert(jc);
    std::string key(jpath);
    if (jni_class_key_match(env, map, key, jc) != JniKeyMatch::Other) {
        return key;
    }
    // the key of the class among the keys of the other classes of the same name, or the first that is not used
    std::string prefix(jpath);
    prefix += ';';
    std::set<std::string> keys;
    map.getKeys(prefix, keys);
    for (const std::string& k : keys) {
        if (jni_class_key_match(env, map, k, jc) == JniKeyMatch::Same) {
            return k;
        }
    }
    for (size_t n = 1; ; ++n) {
        key = prefix;
        key += std::to_string(n);
        if (keys.find(key) == keys.end()) {
            return key;
        }
    }
}

JniQoreClass* QoreJniClassMap::findCreateQoreClass(Env& env, LocalReference<jclass>& jc, QoreProgram* pgm) {
    LocalReference<jstring> clsName = env.callObjectMethod(jc, Globals::methodClassGetName, nullptr).as<jstring>();
    Env::GetStringUtfChars tname(env, clsName);

    printd(5, "QoreJniClassMap::findCreateQoreClass() looking up: '%s' pgm: %p\n", tname.c_str(), pgm);

    // the Qore class and namespace names are made of the Java name, which the JVM allows to have a NUL character,
    // at which they would be cut (qore#6738)
    QoreString cname(tname.name("Java class name", "Java class names"));
    //cname.replaceAll("$", "__");

    QoreString jpath(tname.c_str());
    jpath.replaceAll(".", "/");

    bool base = isBaseClass(env, jc);
    printd(5, "QoreJniClassMap::findCreateQoreClass() '%s' base: %d\n", jpath.c_str(), base);
    return findCreateQoreClass(env, cname, jpath.c_str(), new Class(jc), base, pgm);
}

bool QoreJniClassMap::isBaseClass(Env& env, jclass jc) const {
    // see if class is a builtin class or loaded by our custom classloader; a class of the JVM's system class loader
    // (the JVM's classpath) is a global class, as it is when it is loaded by name (see loadClass()): it would
    // otherwise get a second class in the Program, whose objects the global class's types do not accept, and which
    // the Program owns (ex: the value of a plain enum constant of a global class, converted while the class is built)
    LocalReference<jobject> cl = env.callObjectMethod(jc, Globals::methodClassGetClassLoader, nullptr);
    return (!baseClassLoader && !cl) || (cl && baseClassLoader && env.isSameObject(baseClassLoader, cl))
        || (cl && systemClassLoader && env.isSameObject(systemClassLoader, cl));
}

namespace {
//! Adds an underscore to the Qore name of a Java class whose name is taken in its namespace
/** @param name the Qore name of the class, with its package
    @param ic_idx the offset of the separator of an inner class name, which is two underscores, or -1 for a class that
    is not an inner class

    An inner class gets the underscore after its separator; another class at the end of its name, so that the name of
    its package is unchanged (qore#8072)
*/
void jni_add_class_name_underscore(QoreString& name, qore_offset_t ic_idx) {
    if (ic_idx == -1) {
        name.concat('_');
    } else {
        name.insertch('_', ic_idx + 2, 1);
    }
}
}  // namespace

JniQoreClass* QoreJniClassMap::findCreateQoreClassInProgram(QoreString& name, const char* jpath, Class* c, QoreProgram* pgm) {
    SimpleRefHolder<Class> cls(c);

#ifdef _QORE_HAS_CLASS_OWNER_MODULE_HELPER
    // a class of a Program's own class loader has the module of the context in which it is created, also when it is
    // created in the scope of the owner of a class of the shared class loader (ex: by Qore code that the static
    // initializer of such a class calls in the same Program) (qore#7858)
    QoreClassOwnerModuleHelper owner(nullptr);
#endif

    // Lock order here is: Program parse lock -> m (m is an inner lock; see JniClassMapLocker).  This
    // function must NOT hold the global class-map lock m across MM.runTimeLoadModule() below or
    // across createClassInNamespace() -> populateQoreClass() (which calls into Java and can drive
    // classloading that calls back into ModuleManager::runTimeLoadModule()): holding a global lock
    // across a module load reintroduces the module-load deadlock.  The per-Program parse lock IS held
    // across the build, which is safe (a per-Program lock cannot form the process-global cycle).
    ExceptionSink xsink;

    // check current Program's namespace
    JniExternalProgramData* jpc;
    if (!pgm) {
        jpc = jni_get_context(pgm);
        if (!jpc) {
            throw BasicException("no Java context to create Qore class");
        }
    } else {
        if (jni_qore_init_done) {
            // ensure that the jni module symbols are loaded into the new Program object; run this
            // before taking any jni lock (it needs no class-map access)
            MM.runTimeLoadModule("jni", pgm, &xsink);
            if (xsink) {
                throw XsinkException(xsink);
            }
        }
        jpc = static_cast<JniExternalProgramData*>(pgm->getExternalData("jni"));
        assert(jpc);
    }

    // the Java internal name of the class
    std::string jname(jpath);
    std::replace(jname.begin(), jname.end(), '.', '/');
    Env env;
    // the key of the class in the Program's map: a class of the same name from another class loader is another class
    // (qore#8072)
    std::string key;
    {
        // brief m for the program-local class-map lookup (never returns a half-built class)
        JniClassMapLocker al;
        // before the map is searched (qore#7985)
        checkUsable(jpath);
        key = getClassKey(env, *jpc, jname.c_str(), cls->getJavaObject());
        if (JniQoreClass* qc = jpc->findInternal(key.c_str())) {
            return qc;
        }
    }

    assert(pgm);
    // no runtime entry when the Program is current: a module command can add the class to a Program that has code
    // pending (see jni_enter_program_for_class_add()); xsink, declared above, outlives the entry, which uses it when it
    // is left
    std::optional<JniProgramEntryHelper> epch;
    jni_enter_program_for_class_add(epch, pgm, xsink);

    // grab current Program's parse lock before manipulating namespaces
    CurrentProgramRuntimeExternalParseContextHelper pch;
    if (!pch) {
        throw BasicException("could not attach to deleted Qore Program when creating class in Qore program");
    }

    // see if we have an inner class
    int ic_idx = name.rfind('$');
    if (ic_idx != -1) {
        name.replaceChar(ic_idx, '_');
        name.insertch('_', ic_idx + 1, 1);
    }

    // find/create parent namespace in default / master Jni namespace first
    const char* sn;
    QoreNamespace* ns = jni_find_create_namespace(*jpc->getJniNamespace(), name.c_str(), sn);
    JniQoreClass* qc = nullptr;
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
    // the path reserved for the class when a signature named it: the class has the path of the pending class type
    // (qore#7703)
    {
        JniClassMapLocker al;
        if (PendingClassEntry* pe = jpc->findPending(key.c_str())) {
            int dot = name.rfind('.');
            jni_name_from_class_path(pe->path.c_str(), name);
            sn = name.c_str() + (dot != -1 ? dot + 1 : 0);
        }
    }
#endif
    // we need to see if a builtin native Java class has already been imported without a lookup entry
    // or there is not already a Qore class in the namespace with the same name
    {
        // get last '.'
        int dot = name.rfind('.');

        // check for name conflict, also with a path reserved for another Java class (qore#7703)
        while (true) {
            QoreClass* ec = ns->findLocalClass(sn);
            if (!ec) {
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
                QoreString rpath;
                jni_make_class_path(name, rpath);
                JniClassMapLocker al;
                if (!jpc->isPathReservedForOther(rpath.c_str(), key.c_str())) {
                    break;
                }
                // add an underscore
                jni_add_class_name_underscore(name, ic_idx);
                sn = name.c_str() + (dot != -1 ? dot + 1 : 0);
                continue;
#else
                break;
#endif
            }
            // a non-"Java" language means a hand-written builtin Qore class (e.g. the qpp-defined
            // QoreInvocationHandler / JavaArray system classes) already occupies this name; those
            // are QoreBuiltinClass, not JniQoreClass, and are already usable directly, so importing
            // the underlying Java class is both impossible and unnecessary
            if (strcmp(ec->getLanguage(), "Java")) {
                // the Java class name is UTF-8; the text of the error is in the default encoding
                throw QoreJniException("JNI-IMPORT-ERROR", "cannot import Java class '%s': a built-in Qore class "
                    "with that name already exists in the Jni namespace", jni_utf8_to_default(name.c_str()).c_str());
            }
            qc = static_cast<JniQoreClass*>(ec);
            // make sure the class is not already a representation of the new class: a class of the same name from
            // another class loader is another class (qore#8072)
            if (qc->getJavaName() == name.c_str() && jni_is_class_of(env, *qc, cls->getJavaObject())) {
                return qc;
            }

            // add an underscore
            jni_add_class_name_underscore(name, ic_idx);
            sn = name.c_str() + (dot != -1 ? dot + 1 : 0);
        }
    }
    assert(!ns->findLocalClass(sn));

    // assert that we are not creating a Qore class for an imported class; match the
    // Qore namespace on a segment boundary so names such as qore.QoreRagUtils.* remain valid
    assert(name != "qore.Qore" && name.find("qore.Qore.") != 0);
    QoreString path;
    jni_make_class_path(name, path);
    {
        // held until createClassInNamespace() takes it, so that it is not leaked if its name cannot be allocated
        // (qore#8737)
        QoreClassHolder new_qc(new JniQoreClass(pgm, sn, path.c_str(), name.c_str()));
        DBG_JNI_ALLOC_FAIL_POINT(ClassInternalName);
        static_cast<JniQoreClass*>(static_cast<QoreClass*>(new_qc))->setJavaInternalName(jpath);
        qc = static_cast<JniQoreClass*>(new_qc.release());
    }
    assert(qc->isSystem());
    // use the return value: createClassInNamespace() may delete qc and return a pre-existing class
    // on a name collision — using the freed qc afterwards would be a use-after-free
    qc = createClassInNamespace(ns, *jpc->getJniNamespace(), key.c_str(), cls.release(), qc, *jpc, pgm);

    return qc;
}

JniQoreClass* QoreJniClassMap::findCreateQoreClass(Env& env, const char* name, QoreProgram* pgm,
        JniExternalProgramData* jpc) {
    QoreString jpath(name);
    jpath.replaceAll(".", "/");
    jpath.replaceAll("__", "$");

    // first try to find class in the global cache; must hold m to avoid a data race with concurrent
    // inserts into jcmap (std::map read+write is UB).  The lookup takes m
    // for a short critical section only.  addClassToProgram() must be called OUTSIDE the m scope
    // because it takes the Program parse lock then m (parseLock -> m); calling it while holding m
    // would invert that order.  The class-creation path below runs after m is released and
    // re-acquires the locks in the correct order via findCreateQoreClass*().
    {
        JniQoreClass* rv;
        bool need_add_to_program = false;
        // the Program's jni data is looked up before m is taken: getExternalData() takes the Program's lock, and m
        // is taken after it (the copy of the data for a child Program takes m, with that lock held in older
        // libraries)
        if (!jpc && pgm) {
            jpc = static_cast<JniExternalProgramData*>(pgm->getExternalData("jni"));
        }
        {
            JniClassMapLocker al;
            // before the cache is searched (qore#7985)
            checkUsable(jpath.c_str());
            rv = findInternal(jpath.c_str());
            if (rv && pgm) {
                // class is in global cache but NOT in our Program - add it below (outside m)
                need_add_to_program = jpc && !jpc->find(jpath.c_str());
            }
        }
        if (rv) {
            if (need_add_to_program) {
                addClassToProgram(rv, jpath.c_str(), pgm);
            }
            return rv;
        }
    }
    //printd(LogLevel, "QoreJniClassMap::findCreateQoreClass() '%s' not cached\n", name);

    if (!jpc) {
        jpc = pgm
            ? static_cast<JniExternalProgramData*>(pgm->getExternalData("jni"))
            : jni_get_context(pgm);
        if (!jpc) {
            return nullptr;
        }
    }

    // first try to load the class if possible
    bool base;
    SimpleRefHolder<Class> cls(loadClass(env, jpath.c_str(), base, jpc));

    QoreString cname(name);

    // do not create Qore classes for classes imported from Qore
    if (cname.startsWith("qore.") || cname.startsWith("qoremod.")
        || cname.startsWith("python.") || cname.startsWith("pythonmod.")) {
        return nullptr;
    }

    // create the class in the correct namespace
    return findCreateQoreClass(env, cname, jpath.c_str(), cls.release(), base, pgm);
}

JniQoreClass* QoreJniClassMap::findCreateQoreClassInBase(Env& env, QoreString& name, const char* jpath, Class* c,
        QoreProgram* pgm) {
    SimpleRefHolder<Class> cls(c);

    printd(LogLevel, "QoreJniClassMap::findCreateQoreClassInBase() looking up: '%s'\n", jpath);

    // Lock order: m is an inner lock guarding the global class map and the global default_jns
    // template namespace; it is never held across a Java call or a module load (see JniClassMapLocker).
    // createClassInNamespace() below releases m across the Java-calling build and re-acquires it to
    // publish; addClassToProgram() takes the Program parse lock then m.

    // if we have the QoreClass already in the global cache, ensure it's also in the calling Program's namespace
    {
        JniQoreClass* qc;
        {
            JniClassMapLocker al;
            // before the cache is searched (qore#7985)
            checkUsable(jpath);
            qc = find(jpath);
        }
        if (qc) {
            addClassToProgram(qc, jpath, pgm);
            return qc;
        }
    }

#ifdef _QORE_HAS_CLASS_OWNER_MODULE_HELPER
    // a class of the shared class loader is created once for every Program that uses it: it is owned by this module,
    // not by the module of the code that happens to use it first in the process, which depends on the order in
    // which modules are loaded, and which compiled (AOT) modules would otherwise refer to it by (qore#7858)
    QoreClassOwnerModuleHelper owner("jni");
#endif

    // workaround for the headless awt toolkit; we cannot initialize sun.awt.dnd.SunDropTargetEvent, because
    // the DataTransferer for the headless awt toolkit is null, and this will cause an initializer exception
    // in this class when initializing the static member "ToolkitThreadBlockedHandler handler"
    if (name == "sun.awt.dnd.SunDropTargetEvent") {
        Globals::ensureGraphicsEnvironment();
        Env env;
        if (env.callStaticBooleanMethod(Globals::classGraphicsEnvironment, Globals::methodGraphicsEnvironmentIsHeadless,
            nullptr)) {
            printd(5, "retuning Object for '%s' when running in a headless environment\n", name.c_str());
            return QC_OBJECT;
        }
    }

#ifdef __APPLE__
    // initializing java.awt.* classes can lead to a deadlock on macOS
    if (name.startsWith("java.awt")) {
        printd(5, "retuning Object for '%s' when running on Darwin\n", name.c_str());
        return QC_OBJECT;
    }
#endif

    // resolve the target namespace and handle name conflicts under a brief m (default_jns is the
    // global template namespace, guarded by m); addClassToProgram() for an already-registered class
    // is deferred until m is released (it takes the parse lock -> m)
    const char* sn;
    QoreNamespace* ns;
    JniQoreClass* jexisting = nullptr;
    JniQoreClass* qc = nullptr;
    {
        JniClassMapLocker al;

        // see if we have an inner class
        int ic_idx = name.rfind('$');
        if (ic_idx != -1) {
            name.replaceChar(ic_idx, '_');
            name.insertch('_', ic_idx + 1, 1);
        }

        // find/create parent namespace in default / master Jni namespace first
        ns = jni_find_create_namespace(*default_jns, name.c_str(), sn);

        // check if the class already exists in the namespace (e.g., same Java class loaded from
        // multiple JARs on the classpath)
        if (QoreClass* existing = ns->findLocalClass(sn)) {
            // reflection-created classes (JniQoreClass) report language "Java"; any other language
            // means a hand-written builtin Qore class already occupies this name — in particular the
            // qpp-defined Jni::org::qore::jni::QoreInvocationHandler and JavaArray system classes,
            // which are QoreBuiltinClass, not JniQoreClass.  We must not treat those as JniQoreClass
            // (that reads JniQoreClass-only members and crashes); they are already usable directly, so
            // importing the underlying Java class is both impossible and unnecessary
            if (strcmp(existing->getLanguage(), "Java")) {
                // the Java class name is UTF-8; the text of the error is in the default encoding
                throw QoreJniException("JNI-IMPORT-ERROR", "cannot import Java class '%s': a built-in Qore class "
                    "with that name already exists in the Jni namespace", jni_utf8_to_default(name.c_str()).c_str());
            }
            JniQoreClass* je = static_cast<JniQoreClass*>(existing);
            if (je->getJavaName() == name.c_str()) {
                // same Java class already registered; return it (and add to the calling Program below)
                jexisting = je;
            }
        }

        if (!jexisting) {
            // get last '.'
            int dot = name.rfind('.');
            QoreString path;
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
            if (PendingClassEntry* pe = findPending(jpath)) {
                // the path reserved for the class when a signature named it: the class has the path of the pending
                // class type (qore#7703)
                jni_name_from_class_path(pe->path.c_str(), name);
                sn = name.c_str() + (dot != -1 ? dot + 1 : 0);
                path = pe->path.c_str();
            } else
#endif
            {
                if (ic_idx != -1) {
                    // check for name conflict with a different Java class, or with a path reserved for one
                    while (true) {
                        jni_make_class_path(name, path);
                        if (!ns->findLocalClass(sn)
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
                                && !isPathReservedForOther(path.c_str(), jpath)
#endif
                                ) {
                            break;
                        }
                        // add an underscore
                        name.insertch('_', ic_idx + 2, 1);
                        sn = name.c_str() + (dot != -1 ? dot + 1 : 0);
                    }
                }
                jni_make_class_path(name, path);
            }

            assert(pgm);
            assert(name.find("qore.Qore") == -1);
            // held until createClassInNamespace() takes it, so that it is not leaked if its name cannot be
            // allocated (qore#8737)
            QoreClassHolder new_qc(new JniQoreClass(pgm, sn, path.c_str(), name.c_str()));
            DBG_JNI_ALLOC_FAIL_POINT(ClassInternalName);
            static_cast<JniQoreClass*>(static_cast<QoreClass*>(new_qc))->setJavaInternalName(jpath);
            qc = static_cast<JniQoreClass*>(new_qc.release());
            assert(qc->isSystem());
        }
    }

    if (jexisting) {
        addClassToProgram(jexisting, jpath, pgm);
        return jexisting;
    }

    // createClassInNamespace() will "save" qc in the namespace; it may delete the passed-in qc and
    // return a pre-existing class on a name collision (e.g. the same Java class loaded recursively
    // via addSuperClasses()), so we must use its return value — using the freed qc here would be a
    // use-after-free.  It builds the class with m released and re-acquires m to publish.
    qc = createClassInNamespace(ns, *default_jns, jpath, cls.release(), qc, *this, pgm);

    // add to the calling Program's namespace
    addClassToProgram(qc, jpath, pgm);
    return qc;
}

namespace {
//! Serializes the abstract-method resolution of all Java classes in the process (qore#7993)
/** QoreClass::runtimeResolveAbstractMethods() rewrites the class's private data with no lock in libqore: its method
    map (a method created for a resolved abstract variant), the inheritance lists of its methods (cleared and built
    again in qore_class_private::runtimeUpdateAbstractAncestors()) and its abstract method map; building the lists
    also reads the method maps and lists of the class's ancestors.  A Program's copy of a class shares the private
    data of the class (QoreClass(const QoreClass&)), and addClassToProgram() resolves each copy, so threads that add
    the same class to their own Programs at the same time wrote the same data at once, and crashed.

    The lock is global rather than one for each class, as a resolution reads the data of the ancestors of the class,
    which the resolution of one of them in another thread writes.

    Lock order: it is a leaf, after the Program parse lock and codeGenLock (parse lock -> codeGenLock ->
    abstract_resolve_lock), and never taken with QoreJniClassMap::m held.  No lock of the module, no Program lock and
    no JVM lock is acquired while it is held: the resolution only changes the data of the class in libqore; it does
    not call Java, load a module, run Qore code or call back into the module.  So it cannot be part of a cycle with
    the Program parse locks, codeGenLock, m or the JVM's class initialization locks.

    It does not protect the threads that only read the data, such as code that uses or is parsed against the class
    in another Program while a copy is resolved; that needs libqore's resolution of a copy to leave the shared data
    unchanged.
*/
std::mutex abstract_resolve_lock;

//! Resolves the abstract methods of a class, with the abstract_resolve_lock held (qore#7993)
/** @param qc the class, or a Program's copy of it
    @param jpath the internal Java name of the class
    @param copy true for a Program's copy of a class, false for a class that is created
*/
void jni_resolve_abstract_methods(JniQoreClass& qc, const char* jpath, bool copy) {
    std::unique_lock<std::mutex> lock(abstract_resolve_lock, std::try_to_lock);
#ifdef DEBUG
    bool contended = false;
#endif
    if (!lock.owns_lock()) {
#ifdef DEBUG
        contended = true;
        dbg_jni_abstract_resolve_contended();
#endif
        lock.lock();
    }
#ifdef DEBUG
    DbgJniAbstractResolveScope dbg_scope(qc, jpath, copy, contended);
#else
    (void)jpath;
    (void)copy;
#endif
    qc.runtimeResolveAbstractMethods();
}
}

void QoreJniClassMap::addClassToProgram(JniQoreClass* qc, const char* jpath, QoreProgram* pgm) {
    // Lock order: Program parse lock -> m.  This method does not call into Java or load a module, so
    // it may hold the parse lock (per-Program) across its work; the jpc class-map accesses take the
    // inner lock m for a short critical section, always inside the parse lock (parseLock -> m).

    // A class that has not yet been published into its declaring namespace must NOT be copied into a
    // Program's namespace here.  QoreClass copies SHARE qore_class_private (QoreClass(const QoreClass&)
    // takes old.priv), and QoreNamespace::addSystemClass() assigns the namespace through
    // setNamespaceConditional(), which claims the class for the FIRST namespace to receive it.  Adding
    // an unpublished class therefore stamps the shared private data with this Program's namespace, and
    // the later publish into the global default_jns tree silently does nothing.  The class stays in the
    // process-global cache while its declaring namespace dies with this Program, so every later Program
    // handed that cached class gets one whose namespace has been purged:
    //
    //   PROGRAM-ERROR: cannot call method 'QoreURLClassLoader::addPath()'; the Program object that owns
    //   class 'QoreURLClassLoader' has already been deleted and therefore cannot be accessed at runtime
    //
    // This is reached through createClassInNamespace()'s same-thread recursion path, which hands the
    // caller the still-unpublished partial class (the frame that owns the in-progress marker publishes
    // it).  That owning frame calls addClassToProgram() again once the class is published, so skipping
    // here loses nothing.
    if (!qc->getNamespace()) {
        printd(LogLevel, "QoreJniClassMap::addClassToProgram() '%s' qc: %p not yet published to its "
            "declaring namespace; deferring to the frame that owns its creation\n", jpath, qc);
        // a class that initIntern() created is added once it is published (qore#7702)
        int btid = bootstrap_tid.load(std::memory_order_relaxed);
        if (btid && btid == q_gettid()) {
            bootstrap_add_to_program.emplace_back(jpath, pgm);
        }
        return;
    }

    JniExternalProgramData* jpc = static_cast<JniExternalProgramData*>(pgm->getExternalData("jni"));
    if (!jpc) {
        return;
    }

    // check if the class is already in the Program's namespace
    {
        JniClassMapLocker al;
        if (jpc->find(jpath)) {
            return;
        }
    }

    assert(pgm);
    // no runtime entry when the Program is current: a module command can add the class to a Program that has code
    // pending (see jni_enter_program_for_class_add()); the sink is declared before the entry, which uses it when it is
    // left
    ExceptionSink xsink;
    std::optional<JniProgramEntryHelper> epch;
    jni_enter_program_for_class_add(epch, pgm, xsink);

    // grab current Program's parse lock before manipulating namespaces
    CurrentProgramRuntimeExternalParseContextHelper pch;
    if (!pch) {
        throw BasicException("could not attach to deleted Qore Program when adding class to program");
    }

#ifdef _QORE_HAS_CLASS_OWNER_MODULE_HELPER
    // a method that the class gets in this Program (the resolution of its abstract methods) has the owner of the
    // class; set in the Program entered above, as the owner applies only in the Program in which it is set (qore#7858)
    QoreClassOwnerModuleHelper owner(qc->getModuleName());
#endif

    // re-check under parse lock
    {
        JniClassMapLocker al;
        if (jpc->find(jpath)) {
            return;
        }
    }

    const char* sn;
    QoreNamespace* ns = jni_find_create_namespace(*jpc->getJniNamespace(), qc->getJavaName().c_str(), sn);

    // check if the class is already in the namespace — must check both the local namespace
    // and the root namespace path, because the class may have been inherited from a loaded
    // module's namespace (e.g., JakartaJmsDataProvider imports jakarta.jms.* classes, and
    // when the test program loads that module, the classes are merged into the program's
    // namespace tree but not directly into the program-local Jni:: namespace)
    if (QoreClass* existing = ns->findLocalClass(sn)) {
        // class already in this namespace - just add the jpc mapping and return
        {
            JniClassMapLocker al;
            jpc->add(jpath, static_cast<JniQoreClass*>(existing));
        }
        printd(LogLevel, "QoreJniClassMap::addClassToProgram() '%s' already in namespace '%s', "
            "added jpc mapping\n", jpath, ns->getName());
        return;
    }
    // also check via the program's root namespace path, which catches classes inherited
    // from loaded modules
    {
        QoreString full_path("Jni::");
        full_path.concat(qc->getJavaName().c_str());
        full_path.replaceAll(".", "::");
        ExceptionSink xsink;
        if (const QoreClass* existing = pgm->findClass(full_path.c_str(), &xsink)) {
            {
                JniClassMapLocker al;
                jpc->add(jpath, const_cast<JniQoreClass*>(static_cast<const JniQoreClass*>(existing)));
            }
            printd(LogLevel, "QoreJniClassMap::addClassToProgram() '%s' found via path '%s', "
                "added jpc mapping\n", jpath, full_path.c_str());
            return;
        }
        // clear any exception from class lookup failure
        xsink.clear();
    }

    // copy class for assignment
    auto* new_qc = new JniQoreClass(*qc);
    QoreClassHolder holder(new_qc);
    assert(new_qc->isSystem());

    printd(LogLevel, "QoreJniClassMap::addClassToProgram() jpc: %p '%s' qc: %p ns: %p '%s::%s'\n", jpc,
        jpath, new_qc, ns, ns->getName(), qc->getName());

    assert(new_qc->getManagedUserData());

    // issue #5056: resolve abstract methods for copied class; this is done while the copy is still owned here and
    // before it is entered in the map, so that an exception leaves neither a leaked copy nor a map entry for it
    jni_resolve_abstract_methods(*new_qc, jpath, true);

    // create entry for class in map
    {
        JniClassMapLocker al;
        jpc->add(jpath, new_qc);
    }

    ns->addSystemClass(holder.release());
}

// ACC opcodes
constexpr int ACC_PUBLIC = 0x0001; // class, field, method
constexpr int ACC_PRIVATE = 0x0002; // class, field, method
constexpr int ACC_PROTECTED = 0x0004; // class, field, method
constexpr int ACC_STATIC = 0x0008; // field, method
constexpr int ACC_FINAL = 0x0010; // class, field, method, parameter
constexpr int ACC_SUPER = 0x0020; // class
constexpr int ACC_SYNCHRONIZED = 0x0020; // method
constexpr int ACC_VOLATILE = 0x0040; // field
// ACC_BRIDGE defined in Globals.h
constexpr int ACC_VARARGS = 0x0080; // method
constexpr int ACC_TRANSIENT = 0x0080; // field
constexpr int ACC_NATIVE = 0x0100; // method
constexpr int ACC_INTERFACE = 0x0200; // class
constexpr int ACC_ABSTRACT = 0x0400; // class, method
constexpr int ACC_STRICT = 0x0800; // method
// ACC_SYNTHETIC defined in Globals.h
constexpr int ACC_ANNOTATION = 0x2000; // class
constexpr int ACC_ENUM = 0x4000; // class(?) field inner
constexpr int ACC_MANDATED = 0x8000; // parameter

namespace {
//! The marker of the innermost class build in progress on the thread, if any (qore#7985)
/** A partial class that a type or parent class lookup of a build in progress finds is handed out to another class
    only when the innermost build is another class's: a class referring to its own type (ex: a method returning it)
    does not hand it out.  The marker is only compared, never dereferenced: it can be deleted before the build
    returns.
*/
thread_local QoreJniClassMapBase::ClassCreateInProgress* jni_current_class_build = nullptr;

//! True if the namespace of the innermost class build in progress on the thread is owned by no Program (see
//! jni_add_new_class_entry(); qore#8737)
thread_local bool jni_current_class_build_unowned = false;

//! Sets the innermost class build in progress on the thread while it exists
class JniCurrentClassBuildHelper {
public:
    //! \a ns is the namespace that the class is published in
    DLLLOCAL JniCurrentClassBuildHelper(QoreJniClassMapBase::ClassCreateInProgress* marker, const QoreNamespace& ns)
            : prev(jni_current_class_build), prev_unowned(jni_current_class_build_unowned) {
        jni_current_class_build = marker;
        jni_current_class_build_unowned = !ns.getProgram();
    }

    DLLLOCAL ~JniCurrentClassBuildHelper() {
        if (active) {
            jni_current_class_build = prev;
            jni_current_class_build_unowned = prev_unowned;
        }
    }

    //! Restores the innermost build before the build returns
    DLLLOCAL void restore() {
        assert(active);
        active = false;
        jni_current_class_build = prev;
        jni_current_class_build_unowned = prev_unowned;
    }

private:
    QoreJniClassMapBase::ClassCreateInProgress* prev;
    bool prev_unowned;
    bool active = true;
};

//! Records that the partial class of the marker, which is built on this thread, is given to the code that looked it up
//! (qore#7985): to the innermost class build in progress on the thread, which can keep it, or to other code if no class
//! is being built; called with m held
/** The partial class is given to a class in a namespace that no Program owns, or to code that is not a class build,
    which can then use it with no reference to it (see jni_add_new_class_entry(); qore#8737)
*/
void jni_mark_handed_out(QoreJniClassMapBase::ClassCreateInProgress& marker) {
    marker.handed_out = true;
    if (!jni_current_class_build || jni_current_class_build_unowned) {
        marker.handed_to_unowned = true;
    }
}

//! Records that the partial class of the marker, which is built on this thread, is given by a type or parent class
//! lookup to the class being built, unless it is the same class; called with m held (qore#7985)
void jni_note_partial_use(QoreJniClassMapBase::ClassCreateInProgress& marker) {
    if (jni_current_class_build != &marker) {
        jni_mark_handed_out(marker);
    }
}

namespace {
//! A wait of a thread for the creation of a class by another thread (qore#8135)
struct JniClassCreateWait {
    //! the thread that creates the class
    int owner_tid;
    //! the serial of the creation (see QoreJniClassMapBase::ClassCreateInProgress::serial)
    uint64_t serial;
};

//! The threads that wait for the creation of a class by another thread, with the creation (qore#8135)
/** A thread has at most one entry: it waits for one class at a time.  An entry is removed when the wait ends, and
    when the creation that it waits for ends, before the waiting thread runs again, so that the graph never shows a wait
    whose creation has ended.  Guarded by QoreJniClassMap::m.
*/
ForkAbandonedContainer<std::map<int, JniClassCreateWait>> jni_class_create_waits_for;

//! The serial of the last class creation; guarded by QoreJniClassMap::m (qore#8135)
uint64_t jni_class_create_serial = 0;

//! Removes the waits for the creation with the given serial, which has ended; called with QoreJniClassMap::m held
void jni_class_create_ended(uint64_t serial) {
    for (std::map<int, JniClassCreateWait>::iterator i = jni_class_create_waits_for.begin();
            i != jni_class_create_waits_for.end();) {
        if (i->second.serial == serial) {
            i = jni_class_create_waits_for.erase(i);
        } else {
            ++i;
        }
    }
}

//! Records that the calling thread waits for the creation of a class by another thread, while it exists
/** Created and destroyed with QoreJniClassMap::m held; it exists across the wait, which releases m while it waits, so
    that the other threads see the wait.  It removes only its own entry: the entry can have been removed already, when
    the creation ended (qore#8135)
*/
class JniClassCreateWaitEdge {
public:
    DLLLOCAL JniClassCreateWaitEdge(int tid, int owner_tid, uint64_t serial) : tid(tid), serial(serial) {
        assert(jni_class_create_waits_for.find(tid) == jni_class_create_waits_for.end());
        jni_class_create_waits_for[tid] = {owner_tid, serial};
    }

    DLLLOCAL ~JniClassCreateWaitEdge() {
        std::map<int, JniClassCreateWait>::iterator i = jni_class_create_waits_for.find(tid);
        if (i != jni_class_create_waits_for.end() && i->second.serial == serial) {
            jni_class_create_waits_for.erase(i);
        }
    }

private:
    int tid;
    uint64_t serial;
};

//! Throws JniClassCreationCycleException if the calling thread waiting for the class that \a owner_tid creates would
//! close a cycle of waits; called with QoreJniClassMap::m held (qore#8135)
/** The thread that would wait last in the cycle is refused: the other threads of the cycle wait for it, and it fails
    instead, which removes the markers of the classes that it creates and wakes them
*/
void jni_check_class_creation_cycle(int tid, int owner_tid, const char* jpath) {
    std::set<int> seen;
    for (int t = owner_tid; ; ) {
        if (t == tid) {
#ifdef DEBUG
            // a test event: the wait is refused (qore#7703)
            dbg_jni_note_class_cycle_refusal();
#endif
            throw JniClassCreationCycleException(QoreStringMaker("cannot create the Qore class of Java class "
                "'%s': it is being created by another thread that waits, directly or through other threads, for a "
                "class that this thread is creating; the creation fails instead of waiting forever (it can succeed "
                "once the other thread's class creation has ended)", jni_utf8_to_default(jpath).c_str()).c_str());
        }
        // the chain ends at a thread that does not wait; a cycle that does not include this thread cannot exist, as
        // the thread that would close it is refused, but the walk ends in any case
        if (!seen.insert(t).second) {
            return;
        }
        std::map<int, JniClassCreateWait>::const_iterator i = jni_class_create_waits_for.find(t);
        if (i == jni_class_create_waits_for.end()) {
            return;
        }
        t = i->second.owner_tid;
    }
}
}

// RAII finalizer for a class-creation-in-progress marker installed by createClassInNamespace().
// On success the owner calls commit() (under m, from the publish critical section); on any early
// exit or exception the destructor removes the marker, wakes waiters (which then re-resolve the
// class through the namespace or retry the build), and frees the marker — all under m.
class ClassCreateMarkerFinalizer {
public:
    DLLLOCAL ClassCreateMarkerFinalizer(QoreJniClassMapBase& map, const std::string& jpath,
            QoreJniClassMapBase::ClassCreateInProgress* marker) : map(map), jpath(jpath), marker(marker) {
    }

    DLLLOCAL ~ClassCreateMarkerFinalizer() {
        if (!marker) {
            return;
        }
        // failure / early exit: remove the marker and wake any waiters so they can retry
        JniClassMapLocker al;
        finish();
    }

    //! Returns the internal name of the Java class
    DLLLOCAL const std::string& getJpath() const {
        return jpath;
    }

    // called under m from the publish critical section on success
    DLLLOCAL void commit() {
        assert(marker);
        finish();
    }

    //! Marks the Java class unusable in the map instead of removing the marker: the build gave its partial class to
    //! other code, and the class could not be published (qore#8872)
    /** Called with m held.  The marker's node is moved to QoreJniClassMapBase::jcmap_unusable, which allocates
        nothing, so that the class is marked whatever happens next; its error is set in the marker that is returned
        afterwards, with m held (an unusable class with no error raises an unknown error).  The waiters are woken: they
        find the class unusable.  The marker no longer refers to the class or to its Java class, which the class owns.

        @return the marker, which the map owns
    */
    DLLLOCAL QoreJniClassMapBase::ClassCreateInProgress* markUnusable() noexcept {
        assert(marker);
        marker_node_t node = map.jcmap_inprogress.extract(jpath);
        assert(node && node.mapped() == marker);
        assert(map.jcmap_unusable.find(jpath) == map.jcmap_unusable.end());
        marker->partial = nullptr;
        marker->jc = nullptr;
        map.jcmap_unusable.insert(std::move(node));
        // the waits for the creation end with it, before the waiting threads run again (qore#8135)
        jni_class_create_ended(marker->serial);
        QoreJniClassMap::class_create_cond.broadcast();
        QoreJniClassMapBase::ClassCreateInProgress* rv = marker;
        marker = nullptr;
        return rv;
    }

private:
    typedef QoreJniClassMapBase::in_progress_class_map_t::node_type marker_node_t;

    QoreJniClassMapBase& map;
    const std::string& jpath;
    QoreJniClassMapBase::ClassCreateInProgress* marker;

    // must be called with m held; erases + broadcasts + frees the marker exactly once
    DLLLOCAL void finish() {
        map.jcmap_inprogress.erase(jpath);
        // the waits for the creation end with it, before the waiting threads run again (qore#8135)
        jni_class_create_ended(marker->serial);
        QoreJniClassMap::class_create_cond.broadcast();
        delete marker;
        marker = nullptr;
    }
};
}

namespace {
//! How jni_convert_current_exception() converted the exception being handled
enum class JniCurrentError {
    //! converted into the sink: the exception must not be raised again (ex: a Java exception, which is no longer
    //! pending)
    Converted,
    //! std::bad_alloc, which was not converted, so that the Qore library reports it as for any builtin code
    BadAlloc,
    //! a C++ exception that is not converted, which can be raised again
    Unknown,
    //! the conversion failed (it could not allocate): the exception, which can have been changed, must not be raised
    //! again
    Failed,
};

//! Converts the exception being handled into \a xsink, unless it is std::bad_alloc or unknown (qore#8872)
/** Must be called in a handler of the exception; the Java exception of a jni::JavaException must be pending
*/
JniCurrentError jni_convert_current_exception(ExceptionSink& xsink) noexcept {
    try {
        try {
            throw;
        } catch (std::bad_alloc&) {
            return JniCurrentError::BadAlloc;
        } catch (AbstractException& e) {
            e.convert(&xsink);
            return JniCurrentError::Converted;
        } catch (...) {
            return JniCurrentError::Unknown;
        }
    } catch (...) {
        return JniCurrentError::Failed;
    }
}

//! Copies the error code and the description of the first exception of \a xsink; nothing is copied if it cannot be
//! allocated
void jni_get_exception_text(ExceptionSink& xsink, std::string& err, std::string& desc) noexcept {
    try {
        QoreValue v = xsink.getExceptionErr();
        if (v.getType() == NT_STRING) {
            QoreStringValueHelper str(v);
            err = str->c_str();
        }
        v = xsink.getExceptionDesc();
        if (v.getType() == NT_STRING) {
            QoreStringValueHelper str(v);
            desc = str->c_str();
        }
    } catch (...) {
        // the text could not be allocated: the error is described as unknown
    }
}

//! Marks the Java class of a build unusable in its class map with the error being handled, which is raised to the
//! caller (qore#8872)
/** Called in a handler of the error of a build that gave its partial class to other code, when the class cannot be
    published; the Java exception of a jni::JavaException must be pending.  A later creation of the class in the map
    raises the error instead of building another Qore class (see QoreJniClassMapBase::jcmap_unusable).  The error is
    converted to read its text: it is raised as converted, except std::bad_alloc and unknown errors, which are raised
    as they are.
*/
[[noreturn]] void jni_raise_unusable(ClassCreateMarkerFinalizer& fin) {
    JniCurrentError rc = JniCurrentError::Unknown;
    // the error of the build, in its own sink, or nullptr if it cannot be allocated
    std::unique_ptr<ExceptionSink> xsink;
    // the text of the error of the class, which stays empty (an unknown error) if it cannot be allocated
    std::string err, desc;
    // true if the error of the class could not be allocated
    bool failed = false;
    try {
        // a test fail point: the error cannot be allocated
        DBG_JNI_ALLOC_FAIL_POINT(ClassUnusableError);
        xsink.reset(new ExceptionSink);
        rc = jni_convert_current_exception(*xsink);
        switch (rc) {
            case JniCurrentError::Converted:
                jni_get_exception_text(*xsink, err, desc);
                break;
            case JniCurrentError::BadAlloc:
            case JniCurrentError::Failed:
                err = "MEMORY-ALLOCATION-ERROR";
                desc = "memory could not be allocated";
                break;
            case JniCurrentError::Unknown:
                break;
        }
    } catch (...) {
        // the error of the class could not be allocated: it raises an unknown error
        failed = true;
        err.clear();
        desc.clear();
    }
    // the class is marked and its error set in one critical section, which allocates nothing, so that the class is
    // marked in every case, and other threads never see it without its error
    {
        JniClassMapLocker al;
        QoreJniClassMapBase::ClassCreateInProgress* u = fin.markUnusable();
        u->unusable_err.swap(err);
        u->unusable_desc.swap(desc);
    }
    if (failed) {
        // the error being handled is raised as std::bad_alloc, with no Java exception left pending, unless it was
        // converted already
        if (!xsink || !*xsink) {
            Jvm::getEnv()->ExceptionClear();
            xsink.reset();
            throw std::bad_alloc();
        }
    }
    switch (rc) {
        case JniCurrentError::Converted:
            throw XsinkException(*xsink);
        case JniCurrentError::Failed:
            // the original exception can have been changed by the failed conversion
            xsink->clear();
            throw std::bad_alloc();
        case JniCurrentError::BadAlloc:
        case JniCurrentError::Unknown:
            break;
    }
    throw;
}

//! Raises the error being handled with the errors of \a after, which were raised after the class of the build was
//! published (qore#8872)
/** Called in a handler of the error of a build whose partial class was published as it is; the Java exception of a
    jni::JavaException must be pending.  An unknown error is raised as it is, and the errors of \a after are then
    reported as unhandled exceptions.
*/
[[noreturn]] void jni_rethrow_with(ExceptionSink& after) {
    ExceptionSink xsink;
    switch (jni_convert_current_exception(xsink)) {
        case JniCurrentError::Converted:
            break;
        case JniCurrentError::BadAlloc:
        case JniCurrentError::Failed:
            xsink.clear();
            xsink.raiseException("MEMORY-ALLOCATION-ERROR", "the build of a Qore class for a Java class could not "
                "allocate the memory that it needed");
            break;
        case JniCurrentError::Unknown:
            throw;
    }
    xsink.assimilate(after);
    throw XsinkException(xsink);
}

//! Adds the error being handled to \a after_xsink, as raised once the partial class of a failed build was published
//! (qore#8872)
/** Called in a handler of an error raised once the class that the build gave to other code was published as it is,
    to be raised with the error of the build (see jni_rethrow_with()); \a what describes the step that failed (ex:
    "saved in the compilation cache of the Program"); the Java exception of a jni::JavaException must be pending.  A
    std::bad_alloc or an error that cannot be converted is added as an error of its own; nothing is added if it cannot
    be allocated.
*/
void jni_add_after_publish_error(ExceptionSink& after_xsink, const char* jpath, const char* what) noexcept {
    try {
        // converted in a sink of its own, so that a failed conversion does not change the errors added before
        ExceptionSink xsink;
        JniCurrentError rc = jni_convert_current_exception(xsink);
        if (rc != JniCurrentError::Converted) {
            try {
                xsink.clear();
                if (rc == JniCurrentError::Unknown) {
                    xsink.raiseException("JNI-ERROR", "the Qore class of Java class '%s' could not be %s once it was "
                        "published", jni_utf8_to_default(jpath).c_str(), what);
                } else {
                    xsink.raiseException("MEMORY-ALLOCATION-ERROR", "the Qore class of Java class '%s' could not be "
                        "%s once it was published: memory could not be allocated", jni_utf8_to_default(jpath).c_str(),
                        what);
                }
            } catch (...) {
                // the error could not be allocated
                xsink.clear();
            }
        }
        after_xsink.assimilate(xsink);
    } catch (...) {
        // the sink could not be allocated: nothing is added; the Java exception of a jni::JavaException being handled
        // is not left pending (the caller raises the Java exception of the build again)
        Jvm::getEnv()->ExceptionClear();
    }
}

//! Logs the error being handled, which is not raised, with printd(), and discards it (qore#8872)
/** Called in a handler of an error that is dropped as the partial class of a failed build could not be published;
    the error of the build is raised instead.  The error is handled the same way in every build: it is converted and
    cleared, so that the Java exception of a jni::JavaException is not left pending, and the exceptions of a
    jni::XsinkException are not reported as unhandled when it is destroyed; printd() logs nothing in a release build.
    If the sink of the conversion cannot be allocated, the error is ignored (jni::Exception::ignore()) and not
    logged.  No Java exception is left pending in any case.
*/
void jni_log_dropped_error(const char* jpath) noexcept {
    // used only by printd(), which is empty in a release build
    (void)jpath;
    std::unique_ptr<ExceptionSink> xsink;
    try {
        // a test fail point: the sink cannot be allocated
        DBG_JNI_ALLOC_FAIL_POINT(DroppedErrorSink);
        xsink.reset(new ExceptionSink);
    } catch (...) {
        // handled below, once this handler has ended, so that the error that a rethrow raises is the caller's again
    }
    if (!xsink) {
        // nothing is logged, and the error being handled by the caller, which is rethrown here, is discarded
        try {
            throw;
        } catch (jni::Exception& e) {
            e.ignore();
        } catch (...) {
        }
    } else {
        // the error is converted and cleared before it is logged, as printd() can fail to allocate in a debug build
        switch (jni_convert_current_exception(*xsink)) {
            case JniCurrentError::Converted: {
                std::string err, desc;
                jni_get_exception_text(*xsink, err, desc);
                xsink->clear();
                try {
                    printd(5, "jni_publish_incomplete_class() '%s': the partial class could not be published: %s: "
                        "%s\n", jpath, err.c_str(), desc.c_str());
                } catch (...) {
                    // not logged
                }
                break;
            }
            case JniCurrentError::BadAlloc:
            case JniCurrentError::Failed:
                xsink->clear();
                try {
                    printd(5, "jni_publish_incomplete_class() '%s': the partial class could not be published: "
                        "memory could not be allocated\n", jpath);
                } catch (...) {
                    // not logged
                }
                break;
            case JniCurrentError::Unknown:
                try {
                    printd(5, "jni_publish_incomplete_class() '%s': the partial class could not be published: "
                        "unknown error\n", jpath);
                } catch (...) {
                    // not logged
                }
                break;
        }
    }
    // a Java exception that the conversion did not take is not left pending (the caller raises the Java exception of
    // the build again)
    Jvm::getEnv()->ExceptionClear();
}

//! Raises the error of a Java class that cannot be used in a class map (see QoreJniClassMapBase::jcmap_unusable;
//! qore#8872)
[[noreturn]] void jni_throw_unusable(const QoreJniClassMapBase::ClassCreateInProgress& u, const char* jpath) {
    throw QoreJniException(u.unusable_err.empty() ? std::string("JNI-ERROR") : u.unusable_err, "cannot use Java "
        "class '%s': its Qore class was given to other code while it was built, and could not be published; no other "
        "Qore class is built for it in this class map: %s",
        jni_utf8_to_default(jpath).c_str(), u.unusable_desc.empty() ? "unknown error" : u.unusable_desc.c_str());
}

//! Adds the class \a qc of the new entry \a jpath to its namespace, then takes the class from \a qc_holder, if the
//! holder still has it, and sets \a published; if it cannot be added, the entry is removed (qore#8872)
/** Called with m held, once the class map entry is added (see jni_add_new_class_entry()).  If the class cannot be
    added, the holder releases its reference to it, which deletes it once the classes built in the meantime that have
    a reference to it release theirs, unless the namespace took the class before the failure (it is then in the class
    list of the namespace, which releases it, and the class is published: \a published is set before the error is
    raised), or a class can use it with no reference to it (it was then taken from its holder before, by
    jni_release_unowned_hand_out(), and is leaked).
*/
void jni_add_class_to_namespace(QoreJniClassMapBase& map, QoreNamespace& ns, const std::string& jpath,
        JniQoreClass* qc, QoreClassHolder& qc_holder, bool& published) {
    assert(!qc_holder || static_cast<QoreClass*>(qc_holder) == qc);
    try {
        // a test fail point: the class cannot be added to its namespace
        DBG_JNI_ALLOC_FAIL_POINT(ClassNamespaceAdd);
        ns.addSystemClass(qc);
    } catch (...) {
        map.remove(jpath);
        if (ns.findLocalClass(qc->getName()) == qc) {
            // the namespace has the class: it releases it.  QoreNamespace::addSystemClass() failed after it added the
            // class to the class list of the namespace (std::bad_alloc in the completion of the marking event, in
            // qore_class_private::systemClassCommitted() or in the update of the class index of the root namespace),
            // and libqore has no API to finish or undo the addition: the class stays in the namespace, and a later
            // build of the Java class in this map takes it as its Qore class through the "already exists" path
            // (findLocalClass() in createClassInNamespace() and jni_publish_incomplete_class()) instead of building
            // another one.  That is safe for its memory: the namespace owns the class, which has its abstract methods
            // resolved before it is added and is complete (populated) or, from jni_publish_incomplete_class(), the
            // partial class of a failed build published as it is, as it would be had the addition succeeded; and the
            // class map entry, added then, refers to the namespace's class.  The steps that did not run leave it in a
            // conservative state: an incomplete marking event is completed by the next one
            // (completePendingRuntimeMarking()); a class that is not marked reachable (systemClassCommitted()) has its
            // members read through the accessor path as not final (runtimeHierarchyMembersFinal()); a class missing
            // from the class index of the root namespace is found through its namespace.  The one exception is a class
            // with a parent class that was a partial class when it was built: its later completion
            // (qore_class_private::completeBuiltinData()) changes its methods in place, as for a class that no other thread can reach, which a thread that took the class from the
            // namespace in the meantime could see half done; this needs an allocation failure in libqore after the
            // class was added to the list, while a parent class of the class is still built (qore#8872).  The class
            // is published: a class given to other code while it was built is not marked unusable, which would make
            // a lookup of its type in the class map fail although the class exists
            qc_holder.release();
            published = true;
        }
        throw;
    }
    qc_holder.release();
    published = true;
}
}

namespace {
//! Adds the class map entry of the new class \a qc, which stays in \a qc_holder, if the holder still has it, until
//! it is published (qore#8737)
/** The caller takes the class from its holder once it is published (see jni_add_class_to_namespace()), or, for a
    class published at the end of initIntern(), right after the entry is added.

    If the entry cannot be allocated, the holder releases its reference to the class, so that it is not leaked: a
    class built in the meantime that was given the partial class (ClassCreateInProgress::handed_out) has its own
    reference to it, which keeps it while that class uses it, if that class has it as its parent class
    (BCSMList::append() references the class), or as a type and that class was published in a namespace that a
    Program owns (libqore references the declarations that the signatures of a class name when the class is added to
    such a namespace: RuntimeMarkingHelper in QoreNamespace::addSystemClass(),
    qore_root_ns_private::takeRuntimeRefs()).  A class added to a namespace that no Program owns, as the classes of
    the module's own class map in default_jns are, takes no reference to the classes that it names as types
    (qore#7680): a class given to such a class (ClassCreateInProgress::handed_to_unowned), or published in such a
    namespace itself, is then taken from its holder by jni_release_unowned_hand_out() before anything can throw while
    it is published, and is leaked if the entry cannot be allocated (qore#8872).

    A class of a Program's namespace is given to a class of default_jns when the type lookup of the latter falls back
    to the Program's class map, ex: a Program that defines its own org.w3c.dom.Document ("define-class"), whose parent
    interface org.w3c.dom.Node, of the JDK, is built in the meantime in the module's own class map and names Document
    as a type (see test/jni-release-before-push-cross.q).  With pending class types (qore#7703), the type lookup of
    Document there gives a pending class type of the module's own class map instead, as the JDK's class loader finds
    the name (see getTypeClass()).

    The namespaces of the module are never module-owned namespaces in libqore's sense (the module does not set
    QoreModuleInfo::ns), so a namespace is owned by a Program exactly if it is attached to the root namespace of a
    Program (qore_ns_private::ownedByProgram()), i.e. if QoreNamespace::getProgram() returns a Program.

    @throw std::bad_alloc the entry cannot be allocated (also at the debug fail point \c "class-map-add")
*/
void jni_add_new_class_entry(QoreJniClassMapBase& map, const char* jpath, JniQoreClass* qc,
        QoreClassHolder& qc_holder) {
    assert(!qc_holder || static_cast<QoreClass*>(qc_holder) == qc);
    DBG_JNI_ALLOC_FAIL_POINT(ClassMapAdd);
    map.add(jpath, qc);
}

//! Takes the new class of \a qc_holder, which is published in \a ns, from its holder if a class built in the meantime
//! can use it with no reference to it (see jni_add_new_class_entry(); qore#8737)
/** Called before anything that can throw while the class is published (ex: the check of the binding of its pending
    class type, which can fail to allocate its warning), so that the class is not deleted under that class

    @param handed_out if the partial class of the class was given to a class built in the meantime; read with the
    class-map lock held
    @param handed_to_unowned if the partial class was given to a class in a namespace that no Program owns, or to code
    that is not a class build (see jni_mark_handed_out()); read with the class-map lock held
*/
void jni_release_unowned_hand_out(const QoreNamespace& ns, QoreClassHolder& qc_holder, bool handed_out,
        bool handed_to_unowned) {
    if (handed_out && (handed_to_unowned || !ns.getProgram())) {
        qc_holder.release();
    }
}

//! The copy method of the Qore class of every Java class that is not an interface (qore#8753, qore#8814)
/** A Java object cannot be copied by Qore, and without a copy method Qore makes a copy of the object with no Java
    object behind it, which raises OBJECT-INCOMPATIBLE in every call of a Java method: the copy fails closed instead;
    the copy is destroyed as any object whose copy failed (the destructors of its classes run), and no object is
    returned.  Qore runs the copy methods of the base classes of a class that are not virtual before its own: for a
    Java class that extends a Qore class, the copy method of the Qore class has run when the exception is raised
    (qore#8753).  Whether the Java class extends a Qore class is read when the copy is made, as the method is given
    to the class before its base classes are added (see jni_set_java_copy())
*/
static void exec_java_copy(const QoreClass& thisclass, const void* ptr, QoreObject* self, QoreObject* old,
        AbstractPrivateData* private_data, RuntimeConfig& rc, ExceptionSink* xsink) {
    // a Java class that extends a Qore class, directly or through other Java classes, has a link to the generated
    // class (see jni_set_java_subclass_link())
    qore_classid_t ctor_cid;
    if (jni_get_java_subclass_ctor_class(thisclass.getID(), ctor_cid)) {
        xsink->raiseException("JNI-ERROR", "cannot copy an object of Java class '%s', which extends a Qore class: its "
            "Java object cannot be copied", thisclass.getName());
        return;
    }
    xsink->raiseException("JNI-ERROR", "cannot copy an object of Java class '%s': its Java object cannot be copied",
        thisclass.getName());
}

//! Gives the new Qore class \a qc of the Java class \a jc the copy method that refuses a copy (qore#8814)
/** Called before the base classes are added, so that an object of the class that a static initializer gives to other
    code while the class is built (ex: the static initializer of a superclass, which runs when the Qore class of the
    superclass is made) cannot be copied either.  The class of a Java interface has none: an object of a Java class
    always has the Qore class of its class, which refuses, and an object of a Qore class that implements the interface
    has no Java object to copy (its Java object is made when it is given to Java)
*/
static void jni_set_java_copy(JniQoreClass& qc, const Class& jc) {
    assert(!qc.hasCopy());
    if (!(jc.getModifiers() & JVM_ACC_INTERFACE)) {
        qc.setCopy(nullptr, exec_java_copy);
    }
}

//! Publishes the partial class of a build that failed after it was given to other code (qore#7985)
/** Called while the error of the build propagates; a pending Java exception is kept for the caller.

    A class that can be used with no reference to it (\a handed_to_unowned, or a namespace that no Program owns) is
    taken from its holder first, before anything here can throw, so that it is never deleted (qore#8872).  The class is
    then completed (initialized, and its abstract methods resolved) and published as the Qore class of the Java class.
    If a step before the publication fails, the class is not published, and false is returned: the caller marks the
    Java class unusable in the map, so that no other Qore class is built for it (see
    QoreJniClassMapBase::jcmap_unusable); the error of that step is not raised, as the error of the build is.  Once
    the class is published, an error of the steps after (the entry of the class in the compilation cache) is raised
    in \a after_xsink, which the caller raises with the error of the build.

    @param handed_to_unowned if the partial class was given to a class in a namespace that no Program owns, or to
    code that is not a class build (see jni_add_new_class_entry())
    @param bootstrap_unpublished when the class is built by QoreJniClassMap::initIntern() (qore#7702), the classes
    that it publishes at its end, once all of them have their members: the class is added to them instead of being
    published here, and its abstract methods are resolved then; otherwise nullptr
    @param bootstrap_save when the class is built by QoreJniClassMap::initIntern(), the classes that are saved in the
    compilation cache once they are published, as the key of the cache is the signature hash of the class, which is
    set then (qore#8111); otherwise nullptr
    @param after_xsink for the errors raised once the class is published

    @return true if the class, or another class of its name, is in the namespace (or, in initIntern(), in the classes
    that it publishes); false if the class could not be published
*/
bool jni_publish_incomplete_class(QoreNamespace* ns, const char* jpath, Class* jc, QoreClassHolder& qc_holder,
        ClassCreateMarkerFinalizer& fin, QoreJniClassMapBase& map, JniExternalProgramData* jpc,
        bool initialized, bool handed_to_unowned,
        std::vector<std::pair<QoreNamespace*, JniQoreClass*>>* bootstrap_unpublished,
        std::vector<std::pair<JniExternalProgramData*, JniQoreClass*>>* bootstrap_save,
        std::vector<std::tuple<QorePendingClassPtr, JniQoreClass*, std::string>>* bootstrap_bind,
        ExceptionSink& after_xsink) noexcept {
    assert(!bootstrap_unpublished == !bootstrap_save);
    JniQoreClass* qc = static_cast<JniQoreClass*>(static_cast<QoreClass*>(qc_holder));
    // a class that code can use with no reference to it is never deleted: taken from its holder before anything can
    // throw (see jni_add_new_class_entry(); qore#8872)
    jni_release_unowned_hand_out(*ns, qc_holder, true, handed_to_unowned);
    printd(LogLevel, "jni_publish_incomplete_class() '%s' qc: %p: the build failed after the partial class "
        "was given to other code; publishing it as it is\n", jpath, qc);
    // a Java exception raised by the failed build is pending: it is kept for the caller while the class is published
    JNIEnv* jenv = Jvm::getEnv();
    jthrowable raw_pending = jenv->ExceptionOccurred();
    if (raw_pending) {
        jenv->ExceptionClear();
    }
    // wrapped once no Java exception is pending: the wrapper makes a JNI call
    LocalReference<jthrowable> pending(raw_pending);
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
    // the key of a binding at the end of initIntern(), made before the map changes
    std::string bind_key;
#endif
    // set once the class, or another class of its name, is in the namespace (or in the classes that initIntern()
    // publishes)
    bool published = false;
    // the class published, once it is
    JniQoreClass* committed = nullptr;
    try {
        // a test fail point: a step before the publication fails, as the initialization of the class can
        DBG_JNI_ALLOC_FAIL_POINT(ClassPublishIncomplete);
        // the class is closed as when it is built: its base classes are those added before the error
        if (!initialized) {
            qc->initializeBuiltin();
        }
        if (!bootstrap_unpublished) {
            // serialized with the resolutions of other threads (qore#7993)
            jni_resolve_abstract_methods(*qc, jpath, false);
        } else {
            // the entries are allocated before the class is taken from its holder, as in createClassInNamespace()
            bootstrap_unpublished->reserve(bootstrap_unpublished->size() + 1);
            bootstrap_save->reserve(bootstrap_save->size() + 1);
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
            bootstrap_bind->reserve(bootstrap_bind->size() + 1);
            bind_key = jpath;
#endif
        }

        // published as in createClassInNamespace(), with the same locks
        JniClassMapLocker al;
        if (JniQoreClass* existing = static_cast<JniQoreClass*>(ns->findLocalClass(qc->getName()))) {
            // abandoned, as in createClassInNamespace() (see there), before the entry is added
            qc_holder.release();
            published = true;
            if (map.findInternal(jpath)) {
                map.replace(jpath, existing);
            } else {
                map.add(jpath, existing);
            }
            committed = existing;
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
            // the pending class type of the Java class is bound as in createClassInNamespace() (qore#7703); an error
            // is raised with the error of the build, and the class is saved
            if (QorePendingClass* pending = qjcm.checkBindPending(map, jpath, committed)) {
                if (!bootstrap_bind) {
                    qjcm.bindPending(map, jpath, pending, committed);
                } else {
                    // allocated above: no exception
                    bootstrap_bind->emplace_back(pending, committed, std::move(bind_key));
                }
            }
#endif
        } else {
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
            QorePendingClass* pending = qjcm.checkBindPending(map, jpath, qc);
#endif
            jni_add_new_class_entry(map, jpath, qc, qc_holder);
            if (!bootstrap_unpublished) {
                jni_add_class_to_namespace(map, *ns, fin.getJpath(), qc, qc_holder, published);
                committed = qc;
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
                if (pending) {
                    // an error is raised with the error of the build, and the class is saved
                    qjcm.bindPending(map, jpath, pending, qc);
                }
#endif
            } else {
                // published with the other classes built by initIntern(), at its end (qore#7702); the entry was
                // allocated above: no exception
                qc_holder.release();
                bootstrap_unpublished->emplace_back(ns, qc);
                published = true;
                committed = qc;
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
                if (pending) {
                    // the entry was allocated above: no exception
                    bootstrap_bind->emplace_back(pending, qc, std::move(bind_key));
                }
#endif
            }
        }
        fin.commit();
    } catch (...) {
        if (published) {
            // the class is published: the error is raised with the error of the build; with no committed class, the
            // namespace took the class before its addition failed, and its class map entry was removed (see
            // jni_add_class_to_namespace())
            jni_add_after_publish_error(after_xsink, jpath, committed ? "entered in the class map"
                : "completely added to its namespace");
        } else {
            // the class could not be published; the error of the build is raised (see above), and this error is
            // logged only
            jni_log_dropped_error(jpath);
        }
    }
    if (committed) {
        // the class is published: an error from here on is raised with the error of the build
        try {
            if (!bootstrap_save) {
                jpc->saveClass(*committed, jc->getJavaObjectRef());
            } else {
                // saved once published (qore#8111); the entry was allocated above: no exception
                bootstrap_save->emplace_back(jpc, committed);
            }
        } catch (...) {
            jni_add_after_publish_error(after_xsink, jpath, "saved in the compilation cache of the Program");
        }
    }
    if (pending) {
        jenv->Throw(pending);
    }
    return published;
}
}

void QoreJniClassMap::checkUsable(const char* jpath) const {
    // the classes of a failed initialization are destroyed by its rollback (qore#7985)
    if (bootstrap_failed) {
        throw BasicException(QoreStringMaker("cannot use Java class '%s': the initialization of the jni module "
            "failed", jni_utf8_to_default(jpath).c_str()).c_str());
    }
    // while the module is initialized, from the start of initIntern() until it succeeds, its classes are not
    // published, or can still be destroyed by the rollback of a failure: another thread is refused instead of
    // waiting, which it would otherwise do with the locks it holds (ex: the parse lock of a Program) and for an
    // initialization that can fail (qore#7985)
    int itid = init_tid.load(std::memory_order_relaxed);
    if (itid && itid != q_gettid()) {
        throw BasicException(QoreStringMaker("cannot use Java class '%s' while the jni module is initialized by "
            "another thread", jni_utf8_to_default(jpath).c_str()).c_str());
    }
}

#ifdef DEBUG
const char* QoreJniClassMap::dbgClassState(const char* jpath, QoreProgram* pgm) {
    QoreJniClassMapBase* map = this;
    if (pgm) {
        map = static_cast<JniExternalProgramData*>(pgm->getExternalData("jni"));
        if (!map) {
            return "none";
        }
    }
    JniClassMapLocker al;
    if (map->jcmap_inprogress.find(jpath) != map->jcmap_inprogress.end()) {
        return "in-progress";
    }
    if (map->findUnusable(jpath)) {
        // the class could not be published after its partial class was given to other code (qore#8872)
        return "unusable";
    }
    return map->findInternal(jpath) ? "created" : "none";
}

const char* QoreJniClassMap::dbgPendingClassState(const char* jpath, QoreProgram* pgm) {
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
    QoreJniClassMapBase* map = this;
    if (pgm) {
        map = static_cast<JniExternalProgramData*>(pgm->getExternalData("jni"));
        if (!map) {
            return "none";
        }
    }
    JniClassMapLocker al;
    PendingClassEntry* e = map->findPending(jpath);
    if (!e) {
        return "none";
    }
    return e->pending->isBound() ? "bound" : "unbound";
#else
    // no pending class types with this library
    return "none";
#endif
}

int64 QoreJniClassMap::dbgPlaceholderCount() {
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
    JniClassMapLocker al;
    return static_cast<int64>(placeholders.size());
#else
    return 0;
#endif
}
#endif

JniQoreClass* QoreJniClassMap::findClassOrSelfPartial(QoreJniClassMapBase& map, const char* jpath) {
    QoreString slash(jpath);
    slash.replaceAll(".", "/");
    JniClassMapLocker al;
    checkUsable(slash.c_str());
    if (JniQoreClass* qc = map.findInternal(slash.c_str())) {
        return qc;
    }
    QoreJniClassMapBase::in_progress_class_map_t::iterator i = map.jcmap_inprogress.find(std::string(slash.c_str()));
    if (i != map.jcmap_inprogress.end() && i->second->tid == q_gettid()) {
        // refused while the value of a constant is converted (qore#7703)
        checkPartialHandOut(*i->second);
        // a class built in the meantime can keep the partial class (qore#7985)
        jni_note_partial_use(*i->second);
        return i->second->partial;
    }
    return nullptr;
}

namespace {
//! The value of the constant whose conversion is in progress on the thread: the marker of the class whose constant it
//! is (qore#7703)
/** While a Java static final field is converted for a constant of a class being built, the partial class of a class
    being built on the thread is given to the conversion only if it is the class of the constant itself, and only
    directly in its own build (see QoreJniClassMap::checkPartialHandOut()).  nullptr outside a conversion, and while
    Java code calls Qore code (see JniConstantScopeSuspend).
*/
thread_local const QoreJniClassMapBase::ClassCreateInProgress* jni_constant_scope = nullptr;

//! Sets the constant whose value is converted on the thread while it exists (qore#7703)
class JniConstantValueScope {
public:
    DLLLOCAL JniConstantValueScope(const QoreJniClassMapBase::ClassCreateInProgress* marker)
            : prev(jni_constant_scope) {
        jni_constant_scope = marker;
    }

    DLLLOCAL ~JniConstantValueScope() {
        jni_constant_scope = prev;
    }

    JniConstantValueScope(const JniConstantValueScope&) = delete;
    JniConstantValueScope& operator=(const JniConstantValueScope&) = delete;

private:
    const QoreJniClassMapBase::ClassCreateInProgress* prev;
};
}

JniConstantScopeSuspend::JniConstantScopeSuspend() : prev(jni_constant_scope) {
    jni_constant_scope = nullptr;
}

JniConstantScopeSuspend::~JniConstantScopeSuspend() {
    jni_constant_scope = static_cast<const QoreJniClassMapBase::ClassCreateInProgress*>(prev);
}

void QoreJniClassMap::checkPartialHandOut(const QoreJniClassMapBase::ClassCreateInProgress& marker) {
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
    // the class of a constant's value can be the class of the constant itself (ex: a plain enum constant), when the
    // value is converted directly in the build of the class; any other partial class would be kept by the value, or by
    // the class of the value, which would be published before the partial class is complete (ex: an enum constant
    // with a body, whose class extends the enum)
    if (jni_constant_scope && (&marker != jni_constant_scope || jni_current_class_build != &marker)) {
        throw JniPartialClassRefused(jni_utf8_to_default(marker.jpath.c_str()).c_str());
    }
#endif
}

#ifdef _QORE_HAS_PENDING_CLASS_TYPE
namespace {
//! The type lookups of the thread do not create classes or pending class types while it exists (qore#7703)
/** Used when Java methods are compared with the methods of a %Qore class while its byte code is generated, with
    codeGenLock held: a class must not be created there, as its creation could wait for another thread
*/
thread_local bool jni_type_no_create = false;
//! set when a type lookup in the no-create mode names a class that has no class and no pending class type: no type of
//! a %Qore method can name it
thread_local bool jni_type_no_match = false;

class JniTypeNoCreateScope {
public:
    DLLLOCAL JniTypeNoCreateScope() : prev(jni_type_no_create) {
        jni_type_no_create = true;
    }

    DLLLOCAL ~JniTypeNoCreateScope() {
        jni_type_no_create = prev;
    }

private:
    bool prev;
};

//! Reports once per class that a pending class type cannot be bound or a queued class cannot be created
/** @param jpath the Java path of the class
    @param what what failed
    @param effect what the failure means for the types that name the class
    @param xsink the exception of the failure
*/
void jni_report_pending_failure(const char* jpath, const char* what, const char* effect, ExceptionSink* xsink) {
    static QoreThreadLock lock;
    static ForkAbandonedContainer<std::set<std::string>> reported;
    {
        AutoLocker al(lock);
        if (!reported.insert(std::string(what) + ":" + jpath).second) {
            return;
        }
    }
    QoreString name(jpath);
    name.replaceAll("/", ".");
    QoreStringValueHelper err(xsink ? xsink->getExceptionErr() : QoreValue());
    QoreStringValueHelper desc(xsink ? xsink->getExceptionDesc() : QoreValue());
    QoreString msg;
    msg.sprintf("WARNING: jni: %s for Java class '%s' (%s: %s); %s\n", what,
        jni_utf8_to_default(name.c_str()).c_str(), err->c_str(), desc->c_str(), effect);
    // printed after m is released when it is held (by checkBindPending() and bindPending())
    jni_class_map_warning(msg.c_str());
}

}

QoreJniClassMapBase::PendingClassEntry* QoreJniClassMap::getCreatePendingClass(QoreJniClassMapBase& map,
        const char* jpath, const char* known_path, Class* jc, QoreProgram* pgm, const char* cname,
        QoreNamespace& jns) {
    if (PendingClassEntry* e = map.findPending(jpath)) {
        return e;
    }
    bool global = &map == this;
    // a class of the global class map never names a class of a Program, whose types die with the Program
    assert(global || !jni_current_class_build || !jni_current_class_build->global);

    QoreString path;
    if (known_path) {
        path = known_path;
    } else {
        // the path that the class gets when it is created (see findCreateQoreClassInBase() and
        // findCreateQoreClassInProgram()), where a path reserved for another class is taken
        QoreString name(cname);
        int ic_idx = jni_mangle_inner_class_name(name);
        const char* sn;
        QoreNamespace* ns = jni_find_create_namespace(jns, name.c_str(), sn);
        int dot = name.rfind('.');
        jni_make_class_path(name, path);
        while (true) {
            QoreClass* ec = ns->findLocalClass(sn);
            if (ec && !strcmp(ec->getLanguage(), "Java")
                    && static_cast<JniQoreClass*>(ec)->getJavaName() == name.c_str()) {
                // the class exists: the caller uses it
                return nullptr;
            }
            if (!(ec && (!global || ic_idx != -1)) && !map.isPathReservedForOther(path.c_str(), jpath)) {
                break;
            }
            if (ec && strcmp(ec->getLanguage(), "Java")) {
                // the class cannot be created (see findCreateQoreClassInProgram())
                throw QoreJniException("JNI-IMPORT-ERROR", "cannot import Java class '%s': a built-in Qore class "
                    "with that name already exists in the Jni namespace", jni_utf8_to_default(name.c_str()).c_str());
            }
            name.insertch('_', ic_idx + 2, 1);
            sn = name.c_str() + (dot != -1 ? dot + 1 : 0);
            jni_make_class_path(name, path);
        }
    }

    ExceptionSink xsink;
    QorePendingClass* pc = global
        ? qore_create_pending_class(path.c_str(), &xsink)
        : qore_create_program_pending_class(pgm, path.c_str(), &xsink);
    if (!pc) {
        throw XsinkException(xsink);
    }
    // the entries are added together, or none is: the pending class is released if one cannot be added, and nothing
    // can throw once they are (the map has no entry for the Java class: see findPending() above)
    pending_class_map_t::iterator ei = map.pending_classes.end();
    bool placeholder_added = false;
    const QoreClass* placeholder = type_info_get_return_class(pc->getTypeInfo());
    try {
        PendingClassEntry ne;
        ne.path = path.c_str();
        ne.placeholder = placeholder;
        ei = map.pending_classes.emplace(jpath, std::move(ne)).first;
        placeholder_added = placeholders.emplace(placeholder, &ei->second).second;
        assert(placeholder_added);
        // the last change: the path's entry is added, or replaced with the strong guarantee
        auto pi = map.pending_paths.find(ei->second.path);
        if (pi == map.pending_paths.end()) {
            map.pending_paths.emplace(ei->second.path, jpath);
        } else {
            pi->second = jpath;
        }
    } catch (...) {
        if (placeholder_added) {
            placeholders.erase(placeholder);
        }
        if (ei != map.pending_classes.end()) {
            map.pending_classes.erase(ei);
        }
        pc->deref();
        throw;
    }
    PendingClassEntry& e = ei->second;
    e.pending = pc;
    e.jc = jc;
    jc->ref();
    ++unbound_pending;
    printd(LogLevel, "QoreJniClassMap::getCreatePendingClass() '%s' path '%s' global: %d\n", jpath, e.path.c_str(),
        global);
    return &e;
}

QorePendingClass* QoreJniClassMap::checkBindPending(QoreJniClassMapBase& map, const char* jpath, JniQoreClass* cls) {
    PendingClassEntry* e = map.findPending(jpath);
    if (!e || e->bound) {
        return nullptr;
    }
    ExceptionSink xsink;
    bool fail = false;
#ifdef DEBUG
    // a test fail point: the check fails with m held, and its warning is printed once m is released
    if (dbg_jni_fail_at(DbgJniFailPoint::PendingBind)) {
        xsink.raiseException("DBG-JNI-FAIL-POINT", "pending-bind: check");
        fail = true;
    }
#endif
    if (fail || e->pending->checkBind(cls, &xsink, &map == this)) {
        if (!e->reported) {
            e->reported = true;
            jni_report_pending_failure(jpath, "the pending class type cannot be bound",
                "types that name the class do not accept its objects", &xsink);
        }
        xsink.clear();
        return nullptr;
    }
    return e->pending;
}

void QoreJniClassMap::bindPending(QoreJniClassMapBase& map, const char* jpath, QorePendingClass* pending,
        JniQoreClass* cls) {
    PendingClassEntry* e = map.findPending(jpath);
    if (!e || e->pending != pending || e->bound) {
        return;
    }
    ExceptionSink xsink;
    bool fail = false;
#ifdef DEBUG
    // a test fail point: the binding fails with m held, and its warning is printed once m is released
    if (dbg_jni_fail_at(DbgJniFailPoint::PendingBind)) {
        xsink.raiseException("DBG-JNI-FAIL-POINT", "pending-bind: bind");
        fail = true;
    }
#endif
    if (fail || pending->bind(cls, &xsink)) {
        if (!e->reported) {
            e->reported = true;
            jni_report_pending_failure(jpath, "the pending class type cannot be bound",
                "types that name the class do not accept its objects", &xsink);
        }
        xsink.clear();
        return;
    }
    e->bound = true;
    --unbound_pending;
}

QoreJniClassMapBase::PendingClassEntry* QoreJniClassMap::findPlaceholder(const QoreClass* cls) {
    auto i = placeholders.find(cls);
    return i == placeholders.end() ? nullptr : i->second;
}

bool QoreJniClassMap::resolvePlaceholder(Env& env, const QoreClass* cls, const QoreClass*& bound,
        LocalReference<jclass>& jcls) {
    SimpleRefHolder<Class> jc;
    {
        JniClassMapLocker al;
        PendingClassEntry* e = findPlaceholder(cls);
        if (!e) {
            return false;
        }
        bound = e->pending->getClass();
        if (bound) {
            return true;
        }
        e->jc->ref();
        jc = e->jc;
    }
    jcls = jc->toLocal();
    return true;
}

void QoreJniClassMap::releaseProgramPending(QoreJniClassMapBase& map) {
    std::vector<std::pair<QorePendingClass*, Class*>> rel;
    {
        JniClassMapLocker al;
        // allocated before anything is changed: if it fails, the map is unchanged, and nothing below can throw
        rel.reserve(map.pending_classes.size());
        for (auto& i : map.pending_classes) {
            // the key that the entry was added with: the class of a bound pending class's types is its class, and an
            // entry left with the address of the freed placeholder class would collide with a placeholder class
            // created later at the same address, and be found for it
            placeholders.erase(i.second.placeholder);
            if (!i.second.bound) {
                --unbound_pending;
            }
            rel.emplace_back(i.second.pending, i.second.jc);
        }
        map.pending_classes.clear();
        map.pending_paths.clear();
    }
    for (auto& i : rel) {
        i.first->deref();
        i.second->deref();
    }
}

namespace {
//! Returns true if a character can be part of a Qore class path; a byte of a multi-byte UTF-8 character (>= 0x80) is
//! one (a Java class name can have non-ASCII letters)
bool jni_is_path_char(char c) {
    unsigned char uc = static_cast<unsigned char>(c);
    return uc >= 0x80 || isalnum(uc) || c == '_' || c == ':';
}

//! Returns true if the name of a type names the class path as a whole name (ex: in <tt>list<path></tt>), not as a
//! part of another name
bool jni_type_name_has_class_path(const char* name, const std::string& path) {
    if (path.empty()) {
        return false;
    }
    for (const char* p = strstr(name, path.c_str()); p; p = strstr(p + 1, path.c_str())) {
        const char* end = p + path.size();
        if ((p == name || !jni_is_path_char(p[-1])) && !jni_is_path_char(*end)) {
            return true;
        }
    }
    return false;
}
}

bool QoreJniClassMap::typeEqual(const QoreTypeInfo* a, const QoreTypeInfo* b) {
    if (qore_type_equal(a, b)) {
        return true;
    }
    if (!a || !b || !unbound_pending.load(std::memory_order_relaxed)) {
        return false;
    }
    // the types are named alike, and one of them names an unbound pending class type of the class that the other
    // names, also in an or-nothing or a compound type (the names and paths of a pending class type are those of its
    // class)
    const char* pa = qore_type_get_path(a);
    const char* pb = qore_type_get_path(b);
    if (!pa || !pb || strcmp(pa, pb)) {
        return false;
    }
    const QoreClass* ca = type_info_get_return_class(a);
    const QoreClass* cb = type_info_get_return_class(b);
    // the jni data of the Program in context, which is current, so that it stays valid
    JniExternalProgramData* ctx = (ca || cb) ? nullptr : jni_get_context();
    JniClassMapLocker al;
    if (ca || cb) {
        // a class type, or its or-nothing type
        PendingClassEntry* ea = ca ? findPlaceholder(ca) : nullptr;
        PendingClassEntry* eb = cb ? findPlaceholder(cb) : nullptr;
        return (ea && !ea->bound && !eb) || (eb && !eb->bound && !ea);
    }
    // a compound type
    return typeNameNamesUnboundPending(pa, ctx);
}

bool QoreJniClassMap::typeNameNamesUnboundPending(const char* name, JniExternalProgramData* ctx) {
    // the global map, and the map of the Program in context, whose classes the types can name
    QoreJniClassMapBase* maps[2] = {this, ctx};
    for (QoreJniClassMapBase* map : maps) {
        if (!map) {
            continue;
        }
        for (auto& i : map->pending_classes) {
            if (!i.second.bound && jni_type_name_has_class_path(name, i.second.path)) {
                return true;
            }
        }
    }
    return false;
}

bool QoreJniClassMap::getTypeClass(Env& env, const char* cname, const char* jname, QoreProgram* pgm,
        JniExternalProgramData* jpc, TypeClass& rv, jclass actual) {
    // the caller has read the jni data of the Program
    assert(pgm);
    JniThreadBuildState& st = jni_build_state;
    const bool no_create = jni_type_no_create;

    // a class of the global map never takes a type from the map of a Program: the global map is owned by no
    // Program, so libqore takes no reference to a class of the Program for it, and the class dies with its Program
    // (qore#8887); a class of the global map is loaded by the builtin class loader, which loads the types that it
    // names, so they are found or created in the global map
    const bool global_build = jni_current_class_build && jni_current_class_build->global;
    JniExternalProgramData* const type_jpc = global_build ? nullptr : jpc;

    // loads the class by its name; if that is another class than the actual class of the type, of the same name from
    // another class loader, the actual class is used (qore#8072); a type of a class of the global map is loaded only
    // by the builtin class loader, and its actual class is taken only if it is a class of the base class loaders: a
    // class of another class loader (of a Program, or another loader that isBaseClass() does not count) is never
    // taken for it (qore#8887); such a type, like one that the builtin class loader cannot load, raises an exception,
    // which the caller reports, and the caller uses "auto" for the type
    auto load = [&] (bool& base) -> Class* {
        SimpleRefHolder<Class> c(global_build ? loadBuiltinClass(env, jname, base, jpc) : loadClass(env, jname, base,
            jpc));
        if (actual && !env.isSameObject(c->getJavaObject(), actual)) {
            bool actual_base = isBaseClass(env, actual);
            if (global_build && !actual_base) {
                throw QoreJniException("JNI-IMPORT-ERROR", "type '%s' of a class of the global class map is a class "
                    "of another class loader than the base class loaders", jname);
            }
            base = actual_base;
            LocalReference<jclass> jc(static_cast<jclass>(env.newLocalRef(actual)));
            return new Class(jc);
        }
        return c.release();
    };

    // rules 1 to 3: the class maps, and the builds in progress
    auto check_maps = [&] (bool& done) -> PendingClassEntry* {
        done = true;
        if ((rv.qc = findInternal(jname)) || (type_jpc && (rv.qc = type_jpc->findInternal(jname)))) {
            rv.or_nothing_type = rv.qc->getOrNothingTypeInfo();
            return nullptr;
        }
        QoreJniClassMapBase* maps[2] = {this, type_jpc};
        for (QoreJniClassMapBase* map : maps) {
            if (!map) {
                continue;
            }
            // the class of a Java class that is unusable in the map is not created (qore#8872)
            if (const ClassCreateInProgress* u = map->findUnusable(jname)) {
                if (no_create) {
                    // as for a class that is not created: no type of a Qore method can name it (see
                    // JniTypeNoCreateScope); done, with no type
                    return nullptr;
                }
                jni_throw_unusable(*u, jname);
            }
            in_progress_class_map_t::iterator i = map->jcmap_inprogress.find(jname);
            if (i == map->jcmap_inprogress.end()) {
                continue;
            }
            ClassCreateInProgress* ip = i->second;
            if (ip == jni_current_class_build) {
                // rule 2: the class's own type; the class is complete when it is published
                rv.qc = ip->partial;
                rv.or_nothing_type = rv.qc->getOrNothingTypeInfo();
                return nullptr;
            }
            // rule 3: a pending class type, without a wait
            if (PendingClassEntry* e = map->findPending(jname)) {
                return e;
            }
            if (no_create) {
                return nullptr;
            }
            // the map of a Program is not searched while a class of the global map is built (see type_jpc)
            assert(map == this || !global_build);
            assert(ip->jc);
            return getCreatePendingClass(*map, jname, ip->partial->getPath(), ip->jc, pgm, cname,
                map == this ? *default_jns : *jpc->getJniNamespace());
        }
        done = false;
        return nullptr;
    };

    {
        JniClassMapLocker al;
        // before the maps are searched (qore#7985)
        checkUsable(jname);
        bool done;
        if (PendingClassEntry* e = check_maps(done)) {
            rv.or_nothing_type = e->pending->getTypeInfo(true);
            return true;
        }
        if (done) {
            if (!rv.or_nothing_type) {
                jni_type_no_match = true;
            }
            return true;
        }
    }

    // rule 4: the class is not created
    if (!no_create && !st.depth) {
        // no class is built on the thread: the class is created
        bool base;
        SimpleRefHolder<Class> cls(load(base));
        QoreString cstr(cname);
        rv.qc = findCreateQoreClass(env, cstr, jname, cls.release(), base, pgm);
        assert(rv.qc);
        rv.or_nothing_type = rv.qc->getOrNothingTypeInfo();
        return true;
    }

    bool base;
    SimpleRefHolder<Class> cls(load(base));

    if (base) {
        // the fixed substitutions of findCreateQoreClassInBase()
        if (!strcmp(cname, "sun.awt.dnd.SunDropTargetEvent")) {
            Globals::ensureGraphicsEnvironment();
            if (env.callStaticBooleanMethod(Globals::classGraphicsEnvironment,
                    Globals::methodGraphicsEnvironmentIsHeadless, nullptr)) {
                rv.qc = QC_OBJECT;
                rv.or_nothing_type = QC_OBJECT->getOrNothingTypeInfo();
                return true;
            }
        }
#ifdef __APPLE__
        if (!strncmp(cname, "java.awt", 8)) {
            rv.qc = QC_OBJECT;
            rv.or_nothing_type = QC_OBJECT->getOrNothingTypeInfo();
            return true;
        }
#endif
    }

    // see above
    assert(base || !global_build);
    QoreString name(cname);
    jni_mangle_inner_class_name(name);
    if (!base) {
        // the jni data of the Program, as findCreateQoreClassInProgram() finds them
        if (!jpc) {
            jpc = static_cast<JniExternalProgramData*>(pgm->getExternalData("jni"));
            if (!jpc) {
                throw BasicException("no Java context to create Qore class");
            }
        }
        // a class of the Program's namespaces, also one inherited from a module, by its path; looked up before m is
        // taken, with the parse lock of the Program, which the thread holds already when it builds a class of the
        // Program or compares the methods of a class of the Program
#if QORE_VERSION_CODE >= 10013
        ProgramRuntimeExternalParseContextHelper pch(pgm);
        if (!pch) {
            throw BasicException("could not attach to deleted Qore Program when resolving a type");
        }
#endif
        QoreString full_path("Jni::");
        full_path.concat(name.c_str());
        full_path.replaceAll(".", "::");
        ExceptionSink xsink;
        const QoreClass* existing = pgm->findClass(full_path.c_str(), &xsink);
        xsink.clear();
        if (existing && !strcmp(existing->getLanguage(), "Java")
                && static_cast<const JniQoreClass*>(existing)->getJavaName() == name.c_str()
                && jni_is_class_of(env, *static_cast<const JniQoreClass*>(existing), cls->getJavaObject())) {
            rv.qc = const_cast<JniQoreClass*>(static_cast<const JniQoreClass*>(existing));
            rv.or_nothing_type = rv.qc->getOrNothingTypeInfo();
            return true;
        }

        JniClassMapLocker al;
        checkUsable(jname);
        bool done;
        if (PendingClassEntry* e = check_maps(done)) {
            rv.or_nothing_type = e->pending->getTypeInfo(true);
            return true;
        }
        if (done) {
            if (!rv.or_nothing_type) {
                jni_type_no_match = true;
            }
            return true;
        }
        if (no_create) {
            jni_type_no_match = true;
            return true;
        }
        PendingClassEntry* e = getCreatePendingClass(*jpc, jname, nullptr, *cls, pgm, cname,
            *jpc->getJniNamespace());
        if (!e) {
            // created in the meantime (ex: by a module loaded by the class loader)
            const char* sn;
            QoreNamespace* ns = jni_find_namespace(*jpc->getJniNamespace(), name.c_str(), sn);
            rv.qc = jni_find_java_class_in_ns(ns, sn, name);
            assert(rv.qc);
            rv.or_nothing_type = rv.qc->getOrNothingTypeInfo();
            return true;
        }
        rv.or_nothing_type = e->pending->getTypeInfo(true);
    } else {
        JniClassMapLocker al;
        checkUsable(jname);
        bool done;
        if (PendingClassEntry* e = check_maps(done)) {
            rv.or_nothing_type = e->pending->getTypeInfo(true);
            return true;
        }
        if (done) {
            if (!rv.or_nothing_type) {
                jni_type_no_match = true;
            }
            return true;
        }
        // a class of default_jns with the Java name, not in the map (ex: the same Java class loaded from several JARs)
        {
            const char* sn;
            QoreNamespace* ns = jni_find_namespace(*default_jns, name.c_str(), sn);
            if ((rv.qc = jni_find_java_class_in_ns(ns, sn, name))) {
                rv.or_nothing_type = rv.qc->getOrNothingTypeInfo();
                return true;
            }
        }
        if (no_create) {
            jni_type_no_match = true;
            return true;
        }
        PendingClassEntry* e = getCreatePendingClass(*this, jname, nullptr, *cls, pgm, cname, *default_jns);
        assert(e);
        rv.or_nothing_type = e->pending->getTypeInfo(true);
    }

    // the class is created once the outermost build on the thread is published, if it is a build for the same
    // Program (see drainDeferredClasses())
    auto qi = st.queued.insert({jname, pgm});
    if (qi.second) {
        try {
            st.queue.push_back({jname, cname, *cls, base, pgm});
        } catch (...) {
            // erased by the iterator, so that nothing is allocated here
            st.queued.erase(qi.first);
            throw;
        }
        cls.release();
    }
    return true;
}

namespace {
//! Returns the Java internal names of the parent classes of a Java class, at any depth, except java.lang.Object
void jni_get_java_ancestor_names(Env& env, jclass cls, std::vector<std::string>& names) {
    std::vector<LocalReference<jclass>> todo;
    auto add = [&env, &todo] (jclass c) {
        LocalReference<jclass> super = env.callObjectMethod(c, Globals::methodClassGetSuperClass,
            nullptr).as<jclass>();
        if (super) {
            todo.push_back(std::move(super));
        }
        LocalReference<jobjectArray> ifs = env.callObjectMethod(c, Globals::methodClassGetInterfaces,
            nullptr).as<jobjectArray>();
        for (jsize i = 0, e = ifs ? env.getArrayLength(ifs) : 0; i < e; ++i) {
            todo.push_back(env.getObjectArrayElement(ifs, i).as<jclass>());
        }
    };
    add(cls);
    std::set<std::string> seen;
    while (!todo.empty()) {
        LocalReference<jclass> c = std::move(todo.back());
        todo.pop_back();
        LocalReference<jstring> jn = env.callObjectMethod(c, Globals::methodClassGetName, nullptr).as<jstring>();
        Env::GetStringUtfChars cn(env, jn);
        std::string n(cn.c_str());
        if (n == "java.lang.Object" || !seen.insert(n).second) {
            continue;
        }
        std::replace(n.begin(), n.end(), '.', '/');
        names.push_back(n);
        add(c);
    }
}
}

void QoreJniClassMap::drainDeferredClasses(QoreProgram* pgm) {
    JniThreadBuildState& st = jni_build_state;
    assert(!st.depth);
    assert(!st.draining);
    st.draining = true;
    // the queue is dropped if the drain ends with an exception that is not a failure to create a class
    ON_BLOCK_EXIT([&st] () {
        st.draining = false;
        st.dropQueue();
    });
    Env env;
    // a class created here can queue other classes: the queue is drained until it is empty
    for (size_t i = 0; i < st.queue.size(); ++i) {
        JniDeferredClass d = st.queue[i];
        st.queue[i].jc = nullptr;
        SimpleRefHolder<Class> jc(d.jc);
        st.queued.erase({d.jpath, d.pgm});
        // a class named by a build for another Program, nested in the outermost build on the thread (ex: a static
        // initializer run in the build calls Qore code that imports a class into another Program), is not created
        // here: it would be created in the namespaces of this Program, with the class loader of the other one, and
        // the other Program can be deleted before this drain; its pending class type stays registered and unbound,
        // and the class is created when it is used, as when its creation fails (qore#7703)
        if (d.pgm != pgm) {
            printd(LogLevel, "QoreJniClassMap::drainDeferredClasses() '%s': named by a build for another Program; "
                "created when used\n", d.jpath.c_str());
            continue;
        }
        // a failure, also to read the parent classes of the class, is reported, and is not raised to the code that
        // imported the class that named it
        try {
            // a class created in the meantime, or in progress on another thread, which binds its pending class type,
            // is skipped; so is a class with a parent class whose creation is in progress on another thread: its
            // creation would wait for it, and the class is created when it is used instead (a creation waits only for
            // a parent class whose creation starts after this check)
            std::vector<std::string> ancestors;
            jni_get_java_ancestor_names(env, static_cast<jclass>(jc->getJavaObject()), ancestors);
            JniExternalProgramData* jpc = static_cast<JniExternalProgramData*>(pgm->getExternalData("jni"));
            {
                JniClassMapLocker al;
                if (findInternal(d.jpath.c_str()) || jcmap_inprogress.find(d.jpath) != jcmap_inprogress.end()) {
                    continue;
                }
                if (jpc && (jpc->findInternal(d.jpath.c_str())
                        || jpc->jcmap_inprogress.find(d.jpath) != jpc->jcmap_inprogress.end())) {
                    continue;
                }
                bool ancestor_in_progress = false;
                for (const std::string& a : ancestors) {
                    if (jcmap_inprogress.find(a) != jcmap_inprogress.end()
                            || (jpc && jpc->jcmap_inprogress.find(a) != jpc->jcmap_inprogress.end())) {
                        ancestor_in_progress = true;
                        break;
                    }
                }
                if (ancestor_in_progress) {
                    printd(LogLevel, "QoreJniClassMap::drainDeferredClasses() '%s': a parent class is in progress "
                        "on another thread; created when used\n", d.jpath.c_str());
                    continue;
                }
            }
            printd(LogLevel, "QoreJniClassMap::drainDeferredClasses() creating '%s'\n", d.jpath.c_str());
            QoreString cname(d.cname.c_str());
            findCreateQoreClass(env, cname, d.jpath.c_str(), jc.release(), d.base, pgm);
        } catch (jni::Exception& e) {
            // the class is created when it is used
            ExceptionSink xsink;
            e.convert(&xsink);
            // a class whose partial class could not be published is never created in its map (qore#8872)
            bool unusable;
            {
                JniExternalProgramData* jpc = static_cast<JniExternalProgramData*>(pgm->getExternalData("jni"));
                JniClassMapLocker al;
                unusable = findUnusable(d.jpath) || (jpc && jpc->findUnusable(d.jpath));
            }
            jni_report_pending_failure(d.jpath.c_str(), "the class could not be created after the class that named "
                "it", unusable
                    ? "types that name the class never accept its objects: the class cannot be used"
                    : "types that name the class do not accept its objects until it is created", &xsink);
            xsink.clear();
        }
    }
}
#endif

JniQoreClass* QoreJniClassMap::createClassInNamespace(QoreNamespace* ns, QoreNamespace& jns, const char* jpath,
        Class* jc, JniQoreClass* qc, QoreJniClassMapBase& map, QoreProgram* pgm) {
    QoreClassHolder qc_holder(qc);
    // Duplicate and same-thread recursive lookups return before the new Qore class
    // takes ownership. Keep the Java wrapper guarded until that transfer occurs.
    SimpleRefHolder<Class> jc_holder(jc);

    JniExternalProgramData* jpc = pgm
        ? static_cast<JniExternalProgramData*>(pgm->getExternalData("jni"))
        : jni_get_context(pgm);
    assert(jpc);

    const std::string jpath_key(jpath);
    const int mytid = q_gettid();

    // Phase 1 (under m): resolve duplicates and coordinate concurrent/recursive creation.  m must
    // NOT be held across the Java-calling population phase below (addSuperClasses() +
    // populateQoreClass()), which can drive module loading; instead of publishing a half-built class
    // into the map under m (the old approach), we install a per-class marker and release m while
    // building.  See JniClassMapLocker and ClassCreateInProgress.
    JniQoreClass* existing_rv = nullptr;
    // if existing_rv is a class created by initIntern() that is not published yet (qore#7702)
    bool existing_unpublished = false;
    bool same_thread_partial = false;
    QoreJniClassMapBase::ClassCreateInProgress* marker = nullptr;
    {
        JniClassMapLocker al;
        while (true) {
            // before any class is found: refused while another thread initializes the module, and once the
            // initialization has failed (qore#7985)
            checkUsable(jpath);
            // duplicate: same Qore class name already fully present in the namespace (e.g. the same
            // Java class loaded from multiple JARs, or committed by a concurrent creator we waited on)
            if (JniQoreClass* dup = static_cast<JniQoreClass*>(ns->findLocalClass(qc->getName()))) {
                existing_rv = dup;
                break;
            }
            // a class whose partial class was given to other code, and that could not be published, is not built
            // again: another Qore class for it would not be the class that the code has (qore#8872)
            if (const QoreJniClassMapBase::ClassCreateInProgress* u = map.findUnusable(jpath_key)) {
                jni_throw_unusable(*u, jpath);
            }
            // while the module is initialized, a class is in the map before it is published (qore#7702); only the
            // thread that initializes the module creates and uses such classes (see checkUsable())
            if (bootstrap_tid.load(std::memory_order_relaxed)) {
                assert(bootstrap_tid.load(std::memory_order_relaxed) == mytid);
                if (JniQoreClass* dup = map.findInternal(jpath)) {
                    existing_rv = dup;
                    existing_unpublished = true;
                    break;
                }
            }
            QoreJniClassMapBase::in_progress_class_map_t::iterator i = map.jcmap_inprogress.find(jpath_key);
            if (i != map.jcmap_inprogress.end()) {
                QoreJniClassMapBase::ClassCreateInProgress* ip = i->second;
                if (ip->tid == mytid) {
                    // same-thread recursion: this class refers back to itself while being populated;
                    // return the partial placeholder (mirrors the old early-publish behavior).  The
                    // outer frame that owns the marker will publish it into the map and saveClass()
                    // it, so we must NOT touch the map here (a map.add() would trip the add()
                    // assertion when the owner later publishes the same jpath)
                    assert(ip->partial);
                    // refused while the value of a constant is converted, unless it is the constant's own class
                    // (qore#7703)
                    checkPartialHandOut(*ip);
                    existing_rv = ip->partial;
                    same_thread_partial = true;
                    // the caller can keep the partial class, also during the build of the class itself (ex: a Qore
                    // object of the class made for a Java object of the class while its static initializer runs)
                    // (qore#7985)
                    jni_mark_handed_out(*ip);
                    break;
                }
                // another thread is creating this class: wait for it to finish, then re-check.  m is
                // held exactly once here (no caller holds m across createClassInNamespace()), so
                // cond.wait() correctly releases and reacquires the single level.  A wait that would close a
                // cycle of waits between threads, which would never end, is refused (qore#8135)
                jni_check_class_creation_cycle(mytid, ip->tid, jpath);
                {
                    // the wait is recorded while it lasts, for the check of the other threads; the record is
                    // removed with m held, when the wait ends or when the creation ends
                    JniClassCreateWaitEdge edge(mytid, ip->tid, ip->serial);
#ifdef DEBUG
                    // a test event: the thread waits for the class (qore#7703)
                    if (dbg_jni_class_build_gate_set.load(std::memory_order_acquire)) {
                        dbg_jni_class_create_waiting(jpath);
                    }
                    dbg_jni_note_class_create_wait();
#endif
                    QoreJniClassMap::class_create_cond.wait(QoreJniClassMap::m);
#ifdef DEBUG
                    // a test gate: the woken thread is held with m released, as if it had not run yet, while the
                    // other threads run (qore#8135); m is reacquired before the hook's scope ends, also when the hook
                    // throws (a test fail point), so that the wait record and the finalizers of the thread's own
                    // creations are removed with m held, and the caller's lock releases it once
                    if (dbg_jni_class_build_gate_set.load(std::memory_order_acquire)
                            || dbg_jni_fail_point_set.load(std::memory_order_acquire)) {
                        AutoUnlocker unlock_map(QoreJniClassMap::m);
                        dbg_jni_run_class_wake_gate(jpath);
                    }
#endif
                }
                continue;
            }
            // we will build it: install the in-progress marker (partial = qc for self-reference)
            // the marker is held until its entry is added, so that it is not leaked if the entry cannot be
            // allocated (qore#8737)
            std::unique_ptr<QoreJniClassMapBase::ClassCreateInProgress> new_marker(
                new QoreJniClassMapBase::ClassCreateInProgress);
            new_marker->tid = mytid;
            new_marker->partial = qc;
            new_marker->serial = ++jni_class_create_serial;
            new_marker->jpath = jpath_key;
            new_marker->global = &map == this;
            new_marker->jc = jc;
            DBG_JNI_ALLOC_FAIL_POINT(ClassCreateMarker);
            map.jcmap_inprogress[jpath_key] = new_marker.get();
            marker = new_marker.release();
            break;
        }
    }

    if (same_thread_partial) {
        // qc_holder deletes the unused new class; the owner frame handles map + saveClass
        return existing_rv;
    }

    if (existing_rv) {
        printd(LogLevel, "QoreJniClassMap::createClassInNamespace() '%s' already exists in namespace "
            "'%s'; returning existing class %p\n", jpath, ns->getName(), existing_rv);
        // register the jpath mapping to the existing class (if not already present) under m, then
        // save the Java reference OUTSIDE m: saveClass() takes codeGenLock, and m
        // must never be held while acquiring codeGenLock
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
        // the entry of a binding at the end of initIntern() is allocated before the map changes, so that nothing
        // can throw once it has
        std::string bind_key;
        if (existing_unpublished) {
            bootstrap_bind.reserve(bootstrap_bind.size() + 1);
            bind_key = jpath_key;
        }
#endif
        {
            JniClassMapLocker al;
            if (!map.findInternal(jpath)) {
                map.add(jpath, existing_rv);
            }
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
            // a pending class type of the Java class is bound to the existing class (qore#7703)
            if (QorePendingClass* pending = checkBindPending(map, jpath, existing_rv)) {
                if (!existing_unpublished) {
                    bindPending(map, jpath, pending, existing_rv);
                } else {
                    // allocated above: no exception
                    bootstrap_bind.emplace_back(pending, existing_rv, std::move(bind_key));
                }
            }
#endif
        }
        if (existing_unpublished) {
            // a class created by initIntern() is saved once it is published, as the key of the cache is its
            // signature hash, which is set then (qore#8111); only this thread uses the list until then
            bootstrap_save.emplace_back(jpc, existing_rv);
        } else {
            jpc->saveClass(*existing_rv, jc->getJavaObjectRef());
        }
        // qc_holder will delete the unused new class
        return existing_rv;
    }

    // we own the marker: guarantee it is finalized (removed + waiters woken) on every exit path,
    // including exceptions from the Java-calling build below
    ClassCreateMarkerFinalizer fin(map, jpath_key, marker);
    // the innermost build on the thread while this class is built (qore#7985); restored when the build returns
    JniCurrentClassBuildHelper current_build(marker, *ns);
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
    // the classes that the signatures of the build name and that are not created are created once the outermost
    // build on the thread is published (qore#7703)
    JniClassBuildDepthHelper build_depth;
#endif

    // save pointer to java class info in JniQoreClass
    qc->setManagedUserData(jc_holder.release());

    int mods = jc->getModifiers();
    if (mods & JVM_ACC_FINAL) {
        qc->setFinal();
    }

    printd(LogLevel, "QoreJniClassMap::createClassInNamespace() qc: %p ns: %p '%s::%s'\n", qc, ns, ns->getName(),
        qc->getName());

    assert(qc->getManagedUserData());

    // a class created by initIntern() is published at its end, once all the classes that it created have their
    // members, and is saved in the compilation cache then (qore#7702, qore#8111); only this thread changes
    // bootstrap_tid while it builds the class
    int btid = bootstrap_tid.load(std::memory_order_relaxed);
    bool bootstrap = btid && btid == q_gettid();

    // a Java name with a NUL character (qore#6738), and an error listing the members of the class, are raised before
    // the class is built, so before a class built in the meantime can keep its partial class (qore#7985)
    jni_check_java_names(jc);

#ifdef _QORE_HAS_PENDING_CLASS_TYPE
    // the key of a binding at the end of initIntern(), made before the class is published
    std::string bind_key;
#endif
    // the class is initialized once its parents are set up
    bool initialized = false;
    try {
        // build the class WITHOUT m held (only the caller's per-Program parse lock, which is safe to
        // hold across a module load).  Same-thread recursion that reaches this jpath resolves to the
        // partial via the marker; cross-thread creators block on class_create_cond.
        // a Java object cannot be copied (qore#8814): the copy method is given before the base classes are added,
        // whose static initializers can give an object of the class to other code
        jni_set_java_copy(*qc, *jc);
        addSuperClasses(qc, jc, jpath, pgm, jpc);

        // initialize now that all parents are set up; this must happen before
        // populateQoreClass() which can trigger recursive class loading via type
        // resolution — without this, a recursively-loaded class that has this class
        // as an ancestor would prematurely initialize it with an incomplete parent list
        qc->initializeBuiltin();
        initialized = true;

        // add methods after parents
        if (init_done) {
            // qore#6551: adding the class's members initializes the Java class (the IDs of its static members),
            // which runs its static initializers: Java code that runs in the context of the Program that the class
            // is created in, which the thread has entered; this path runs only when a class is created
            {
                Env env;
                QoreProgram* ctx_pgm = pgm;
                JniContextProgramHolder ctx_holder;
                JniExternalProgramData::setContext(env, ctx_pgm, ctx_holder);
            }
#ifdef DEBUG
            // a test gate: the thread is held here, with the class's marker installed and no lock held (qore#7703)
            if (dbg_jni_class_build_gate_set.load(std::memory_order_acquire)) {
                dbg_jni_run_class_build_gate(jpath);
            }
#endif
            // the module that the package of a member with package access must be open to (qore#8285): a class
            // created for a Program (in its namespace) has its members called by the class QoreJavaDynamicApi of the
            // Program's class loader, in the unnamed module of that loader; the members of a class of the shared
            // class loader are called by every Program, so its package must be open to every unnamed module
            LocalReference<jobject> pgm_module;
            JniAccessTarget access_target{Globals::allUnnamedModule, nullptr};
#ifdef _QORE_HAS_QCF_CONDITIONAL_ACCESS
            if (&map != static_cast<QoreJniClassMapBase*>(this)) {
                JniExternalProgramData& pgm_map = static_cast<JniExternalProgramData&>(map);
                jobject loader = pgm_map.getClassLoader();
                if (loader) {
                    Env env;
                    pgm_module = env.callObjectMethod(loader, Globals::methodClassLoaderGetUnnamedModule, nullptr);
                    access_target = {pgm_module, pgm_map.getProgram()};
                }
            }
#endif
            populateQoreClass(*qc, jc, pgm, access_target);
        }
#ifdef DEBUG
        // a test gate: the thread is held here, with the class's members added, the class not published yet and no
        // lock held (qore#7703)
        dbg_jni_run_class_publish_gate(jpath);
#endif

        // the steps before the publication are made here, so that an error, after the partial class was given to
        // other code, is handled as an error of the build (qore#8872)

        // issue #5056: resolve abstract methods at runtime for classes created dynamically
        // this is needed for JNI classes imported through Python where abstract method resolution
        // that normally happens at parse time doesn't get called; a class created by initIntern() is published at
        // its end, once all the classes that it created have their members: its abstract methods are resolved then
        // (qore#7702); the resolution is serialized with those of other threads (qore#7993)
        if (!bootstrap) {
            // a test fail point: the resolution fails (qore#8872)
            DBG_JNI_ALLOC_FAIL_POINT(ClassResolveAbstract);
            jni_resolve_abstract_methods(*qc, jpath, false);
        } else {
            // the entries are allocated before the class is taken from its holder, and after the classes built in the
            // meantime have taken theirs
            if (bootstrap_unpublished.size() == bootstrap_unpublished.capacity()) {
                bootstrap_unpublished.reserve(bootstrap_unpublished.empty() ? 64 : bootstrap_unpublished.size() * 2);
            }
            if (bootstrap_save.size() == bootstrap_save.capacity()) {
                bootstrap_save.reserve(bootstrap_save.empty() ? 64 : bootstrap_save.size() * 2);
            }
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
            // the entry of a binding at the end of initIntern(), with its key, is allocated before the class is
            // published
            if (bootstrap_bind.size() == bootstrap_bind.capacity()) {
                bootstrap_bind.reserve(bootstrap_bind.empty() ? 16 : bootstrap_bind.size() * 2);
            }
            bind_key = jpath_key;
#endif
        }
    } catch (...) {
        // a class built in the meantime that was given the partial class keeps it (ex: a subclass made for the type
        // of a member), and so does other code that was given it (ex: an object made by a static initializer): the
        // partial class is then published as it is, as the Qore class of the Java class, so that a later build does
        // not make another Qore class for it, which objects of the class built in the meantime would not be objects
        // of (qore#7985); the class stays incomplete for the life of the process, and the original error is raised to
        // the caller; if it cannot be published, the Java class is marked unusable in the map with the original
        // error, which a later build raises instead of making another Qore class (qore#8872)
        bool handed_out, handed_to_unowned;
        {
            JniClassMapLocker al;
            handed_out = marker->handed_out;
            handed_to_unowned = marker->handed_to_unowned;
        }
        if (handed_out) {
            ExceptionSink after_xsink;
            if (!jni_publish_incomplete_class(ns, jpath, jc, qc_holder, fin, map, jpc, initialized,
                    handed_to_unowned, bootstrap ? &bootstrap_unpublished : nullptr,
                    bootstrap ? &bootstrap_save : nullptr,
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
                    bootstrap ? &bootstrap_bind : nullptr,
#else
                    nullptr,
#endif
                    after_xsink)) {
                jni_raise_unusable(fin);
            }
            if (after_xsink) {
                jni_rethrow_with(after_xsink);
            }
        }
        throw;
    }

    // Phase 2 (publish under m): commit the finished class into the map + namespace.
    // ns->addSystemClass() for a program-attached namespace is serialized by the caller's parse
    // lock; for the global default_jns it is serialized by m.
    JniQoreClass* committed = nullptr;
    // if the partial class was given to other code, which keeps it; read with m held: the build has ended, so it is
    // not given to other code anymore
    bool handed_out = false;
    // set once the class, or another class of its name, is in the namespace (or in the classes that initIntern()
    // publishes)
    bool published = false;
    try {
        JniClassMapLocker al;
        handed_out = marker->handed_out;
        // defensive re-check to handle the same Java class loaded from multiple JARs or inherited
        // from a loaded module's namespace: addSuperClasses()/populateQoreClass() may have triggered
        // recursive creation that added a class with this name under a different jpath
        if (JniQoreClass* existing = static_cast<JniQoreClass*>(ns->findLocalClass(qc->getName()))) {
            printd(LogLevel, "QoreJniClassMap::createClassInNamespace() '%s' already exists in namespace '%s'; "
                "using existing class %p instead of %p\n", jpath, ns->getName(), existing, qc);
            // qc is abandoned, as the prior code did: a same-thread recursion may reference it (it was handed out as
            // the marker's partial class), and does so with no reference to it if it uses it as a type in a
            // namespace that no Program owns (see jni_add_new_class_entry()); abandoned before the entry is added,
            // and leaked (qore#8737, qore#8872)
            qc_holder.release();
            published = true;
            if (map.findInternal(jpath)) {
                map.replace(jpath, existing);
            } else {
                map.add(jpath, existing);
            }
            committed = existing;
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
            // the pending class type of the Java class is bound to the class published (qore#7703)
            if (QorePendingClass* pending = checkBindPending(map, jpath, committed)) {
                if (!bootstrap) {
                    bindPending(map, jpath, pending, committed);
                } else {
                    // the entry was allocated above: no exception
                    bootstrap_bind.emplace_back(pending, committed, std::move(bind_key));
                }
            }
#endif
        } else {
            // the class is taken from its holder once it is published in its namespace, so that it is not leaked if
            // the entry cannot be allocated or the class cannot be added to its namespace, unless a class built in the
            // meantime can use it with no reference to it: it is then taken first, before anything here can throw
            // (see jni_add_new_class_entry() and jni_add_class_to_namespace(); qore#8737, qore#8872)
            jni_release_unowned_hand_out(*ns, qc_holder, handed_out, marker->handed_to_unowned);
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
            // validated before the class is published, so that the binding cannot fail once it is (qore#7703)
            QorePendingClass* pending = checkBindPending(map, jpath, qc);
#endif
            jni_add_new_class_entry(map, jpath, qc, qc_holder);
            if (!bootstrap) {
                jni_add_class_to_namespace(map, *ns, jpath_key, qc, qc_holder, published);
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
                if (pending) {
                    bindPending(map, jpath, pending, qc);
                }
#endif
            } else {
                // the members of the class are added before it is published in its namespace, at the end of
                // initIntern() (qore#7702); the entry was allocated above: no exception
                qc_holder.release();
                bootstrap_unpublished.emplace_back(ns, qc);
                published = true;
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
                if (pending) {
                    // bound once published; the entry was allocated above: no exception
                    bootstrap_bind.emplace_back(pending, qc, std::move(bind_key));
                }
#endif
            }
            committed = qc;
        }
        // remove the marker + wake waiters while still under m
        fin.commit();
    } catch (...) {
        // a class whose partial class was given to other code, which keeps it, and that is not published is not built
        // again: the Java class is marked unusable in the map with the error, which a later build raises (qore#8872)
        if (handed_out && !published) {
            jni_raise_unusable(fin);
        }
        throw;
    }

    // the class is published: an error from here on is raised to the caller, and the class stays published

    // save the Java reference OUTSIDE m (codeGenLock; see the existing_rv path above); a class created by
    // initIntern() is saved once it is published, as the key of the cache is its signature hash, which is set then
    if (bootstrap) {
        // the entry was allocated above: no exception
        bootstrap_save.emplace_back(jpc, committed);
    } else {
        jpc->saveClass(*committed, jc->getJavaObjectRef());
    }

    printd(LogLevel, "QoreJniClassMap::createClassInNamespace() '%s' returning qc: %p ns: %p -> '%s::%s'\n", jpath,
        committed, ns, ns->getName(), committed->getName());

#ifdef _QORE_HAS_PENDING_CLASS_TYPE
    // the build has ended: the classes that the outermost build on the thread queued are created now, as the classes
    // that their creation needs are published (qore#7703)
    current_build.restore();
    if (build_depth.end(true)) {
        if (pgm) {
            drainDeferredClasses(pgm);
        } else {
            jni_build_state.dropQueue();
        }
    }
#endif

    return committed;
}

void QoreJniClassMap::addSuperClasses(JniQoreClass* qc, Class* jc, const char* jpath, QoreProgram* pgm,
        JniExternalProgramData* jpc) {
    Class* parent = jc->getSuperClass();

    printd(LogLevel, "QoreJniClassMap::addSuperClasses() '%s' parent: %p\n", jpath, parent);

    Env env;

    // add superclass
    if (parent) {
        // a Java class that extends a generated class through other Java classes has the Qore class of the generated
        // class as its first base class, which is not virtual: Qore runs the constructor and destructor of a base
        // class only if it is not virtual, and makes the ancestors of a virtual base class virtual, so it is added
        // before the Qore class of the Java superclass, which is a virtual base class; the methods of the Java
        // superclasses are added to the class (see doIntermediateMethods()) (qore#8753)
        SimpleRefHolder<Class> parent_holder(parent);
        addIndirectQoreBaseClass(env, *qc, parent->getJavaObject());
        // addSuperClass() releases the parent
        addSuperClass(env, *qc, parent_holder.release(), false, pgm, jpc);
    } else if (qc == QC_OBJECT) {
        // set base class loader: the return value for Class.getClassLoader() with classes loaded by the bootstrap
        // class loader is implementation-dependent; it's possible that this will be nullptr
        LocalReference<jobject> cl = env.callObjectMethod(jc->getJavaObject(), Globals::methodClassGetClassLoader,
            nullptr);
        if (cl) {
            baseClassLoader = cl.makeGlobal();
        }
        // the JVM's system class loader, which loads the classes of the JVM's classpath, and which JNI FindClass()
        // uses on a thread with no Java frame; when the module's class loader is the JVM's system class loader
        // (bootstrap mode), the module is initialized while the JVM creates it, when
        // ClassLoader.getSystemClassLoader() cannot be called: the class loader is then Globals::syscl
        if (Globals::bootstrap) {
            if (Globals::syscl) {
                // a reference of its own: Globals::syscl owns its reference
                systemClassLoader = GlobalReference<jobject>::fromLocal((jobject)Globals::syscl);
            }
        } else {
            jmethodID get_scl = env.getStaticMethod(Globals::classClassLoader, "getSystemClassLoader",
                "()Ljava/lang/ClassLoader;");
            LocalReference<jobject> scl = env.callStaticObjectMethod(Globals::classClassLoader, get_scl, nullptr);
            if (scl) {
                systemClassLoader = scl.makeGlobal();
            }
        }
    } else { // make interface classes at least inherit Object
        qc->addBuiltinVirtualBaseClass(QC_OBJECT);
    }

    // get and process interfaces
    LocalReference<jobjectArray> interfaceArray = jc->getInterfaces();

    for (jsize i = 0, e = env.getArrayLength(interfaceArray); i < e; ++i) {
        addSuperClass(env, *qc, new Class(env.getObjectArrayElement(interfaceArray, i).as<jclass>()), true, pgm, jpc);
    }
}

namespace {
// the superclass of the Qore class of each Java subclass: a generated class, or the Qore class of a Java superclass
// with no binding of its own; never destroyed, as a Java thread can construct an object while the process exits
struct JniSubclassLink {
    qore_classid_t parent;
    bool generated;
};

struct JniSubclassCtorMap {
    std::mutex lock;
    std::unordered_map<qore_classid_t, JniSubclassLink> links;
};

JniSubclassCtorMap& jni_subclass_ctors() {
    static JniSubclassCtorMap* map = new JniSubclassCtorMap;
    return *map;
}

void jni_set_java_subclass_link(qore_classid_t cid, qore_classid_t parent, bool generated) {
    JniSubclassCtorMap& map = jni_subclass_ctors();
    std::lock_guard<std::mutex> guard(map.lock);
    map.links[cid] = JniSubclassLink{parent, generated};
}
}

bool jni_get_java_subclass_ctor_class(qore_classid_t cid, qore_classid_t& ctor_cid) {
    JniSubclassCtorMap& map = jni_subclass_ctors();
    std::lock_guard<std::mutex> guard(map.lock);
    // the links are followed when the object is constructed, as a superclass can still be in progress when the Qore
    // class of its subclass is made; the number of links bounds the walk
    for (size_t steps = 0, e = map.links.size(); steps < e; ++steps) {
        auto i = map.links.find(cid);
        if (i == map.links.end()) {
            return false;
        }
        if (i->second.generated) {
            ctor_cid = i->second.parent;
            return true;
        }
        cid = i->second.parent;
    }
    return false;
}

thread_local JniQoreConstructionFrame* JniQoreConstructionFrame::current = nullptr;

QoreObject* JniQoreConstructionFrame::bind(qore_classid_t cid, jobject java_obj) {
    JniQoreConstructionFrame* frame = current;
    if (!frame || frame->bound || frame->cid != cid) {
        return nullptr;
    }
    // the reference is made before the frame is marked, so that a failure leaves it unbound
    frame->bound_obj = GlobalReference<jobject>::fromLocal(java_obj);
    frame->bound = true;
    return frame->self;
}

void JniQoreConstructionFrame::attach(QoreObject* self, qore_classid_t cid, jobject java_obj) {
    JniQoreConstructionFrame* frame = current;
    assert(frame && frame->bound && frame->self == self && frame->cid == cid && !frame->attached);
    // the object takes the data, which is released if it cannot be given to it; a unique_ptr would release it a
    // second time if the object stored it before failing (qore#8872)
    jni_set_private_data(*self, cid, new QoreJniPrivateData(java_obj));
    frame->attached = true;
}

namespace {
//! The Programs that registered each shared class name with the module command, by Program ID, which is never reused
struct JniSharedClassMap {
    std::mutex lock;
    std::map<std::string, std::set<qore_program_id_t>> names;
};

// never destroyed, like the other maps used by Java threads that can run while the process exits
JniSharedClassMap& jni_shared_classes() {
    static JniSharedClassMap* map = new JniSharedClassMap;
    return *map;
}

//! Returns true if the class has the path, the module and the signature given
bool jni_same_shared_class(const QoreClass& cls, const std::string& class_hash, const char* mod) {
    const char* cls_mod = cls.getModuleName();
    if (!cls_mod != !mod || (mod && strcmp(cls_mod, mod))) {
        return false;
    }
    return get_class_hash(cls) == class_hash;
}
}

void jni_record_shared_class(const char* bin_name, const QoreProgram& pgm) {
    JniSharedClassMap& map = jni_shared_classes();
    std::lock_guard<std::mutex> guard(map.lock);
    map.names[bin_name].insert(pgm.getProgramId());
}

void jni_purge_shared_classes(const QoreProgram& pgm) {
    if (Jvm::isForkedChild()) {
        // a child process created with fork() after the JVM was started: the records are used only for calls from
        // Java, which cannot be used here, and a thread of the parent can have held their lock when the process was
        // created
        return;
    }
    qore_program_id_t id = pgm.getProgramId();
    JniSharedClassMap& map = jni_shared_classes();
    std::lock_guard<std::mutex> guard(map.lock);
    for (auto i = map.names.begin(); i != map.names.end();) {
        i->second.erase(id);
        if (i->second.empty()) {
            i = map.names.erase(i);
        } else {
            ++i;
        }
    }
}

#ifdef DEBUG
void dbg_jni_with_shared_class_lock(const std::function<void()>& f) {
    JniSharedClassMap& map = jni_shared_classes();
    std::lock_guard<std::mutex> guard(map.lock);
    f();
}
#endif

bool jni_shared_class_registered(Env& env, const QoreProgram* receiver_pgm, const QoreClass& method_class,
        QoreProgram* method_pgm, JniSharedClassMatch& match) {
    // the Program whose namespace holds the method's class; for an imported class, the importing Program, whose host
    // declares with the module command that the class it holds under this name is the shared class.  The method's
    // class is read freely: the binding holds its Program, which the calling thread has entered
    const QoreProgram* method_source = method_class.getProgram();
    if (!method_source || !method_pgm || !receiver_pgm || receiver_pgm == method_source) {
        return false;
    }
    JniExternalProgramData* jpc = static_cast<JniExternalProgramData*>(method_pgm->getExternalData("jni"));
    if (!jpc) {
        return false;
    }
    LocalReference<jstring> jname = jpc->getJavaNameForClass(env, method_class);
    Env::GetStringUtfChars name(env, jname);
    {
        JniSharedClassMap& map = jni_shared_classes();
        std::lock_guard<std::mutex> guard(map.lock);
        auto i = map.names.find(name.c_str());
        if (i == map.names.end() || !i->second.count(method_source->getProgramId())
            || !i->second.count(receiver_pgm->getProgramId())) {
            return false;
        }
    }
    match.path = method_class.getNamespacePath();
    match.class_hash = get_class_hash(method_class);
    const char* mod = method_class.getModuleName();
    match.has_module = mod != nullptr;
    if (mod) {
        match.module = mod;
    }
    return true;
}

bool jni_shared_class_matches(const QoreClass& receiver, QoreProgram* receiver_pgm, const JniSharedClassMatch& match) {
    // the calling thread has entered the receiver's Program, which keeps its namespace until the thread has left it:
    // the class of the path is looked up there, and the receiver's class is compared with it by ID only
    ExceptionSink xsink;
    const QoreClass* shared = receiver_pgm->findClass(match.path.c_str(), &xsink);
    if (xsink) {
        xsink.clear();
        return false;
    }
    return shared && shared->getProgram() == receiver_pgm && receiver.getClass(shared->getID())
        && jni_same_shared_class(*shared, match.class_hash, match.has_module ? match.module.c_str() : nullptr);
}

//! Returns true if the given Java exception, which is not pending, is a ClassNotFoundException
static bool jni_is_class_not_found(Env& env, const LocalReference<jthrowable>& t) {
    jclass cnf = Globals::classClassNotFoundException.load(std::memory_order_acquire);
    return cnf && (*env)->IsInstanceOf(t, cnf);
}

//! Returns the class binding of the nearest generated Java superclass of a Java class that extends it through other
//! Java classes, or nullptr if the class extends it directly or extends none (qore#8753)
/** The Java superclasses are followed until a class that has a class binding of its own (a generated class), or a
    class that is not a subclass of QoreJavaClassBase

    @param parent the Java superclass of the class
    @param intermediates if not nullptr, receives the Java classes between the class and the generated class, from
    the nearest one, if a binding is returned
*/
static std::unique_ptr<GeneratedBindingLease> jni_find_indirect_qore_base(Env& env, jclass parent,
        std::vector<LocalReference<jclass>>* intermediates) {
    std::vector<LocalReference<jclass>> classes;
    LocalReference<jclass> t(static_cast<jclass>(env.newLocalRef(parent)));
    while (t) {
        if (env.isSameObject(Globals::classQoreJavaClassBase, t)) {
            return nullptr;
        }
        jvalue jarg;
        jarg.l = t;
        if (!env.callBooleanMethod(Globals::classQoreJavaClassBase, Globals::methodClassIsAssignableFrom, &jarg)) {
            return nullptr;
        }
        auto binding = JniExternalProgramData::tryGetQoreClass(env, t);
        if (binding) {
            // a generated class that is the direct superclass is added by QoreJniClassMap::addSuperClass()
            if (classes.empty()) {
                return nullptr;
            }
            if (intermediates) {
                *intermediates = std::move(classes);
            }
            return binding;
        }
        LocalReference<jclass> next = env.callObjectMethod(t, Globals::methodClassGetSuperClass,
            nullptr).as<jclass>();
        classes.push_back(std::move(t));
        t = std::move(next);
    }
    return nullptr;
}

// the Java object of an object of a Java class that extends a Qore class stays with the object until the destructors
// of all its classes have run, so that the destructor of the Qore class can call a method that the Java class
// overrides; otherwise the Java class's default destructor (it has no destructor of its own) releases it before the
// destructors of its base classes run, and such a call raises OBJECT-ALREADY-DELETED (qore#8753)
static void jni_keep_java_object_for_base_destructors(JniQoreClass& qc) {
#ifdef _QORE_HAS_RELEASE_PRIVATE_DATA_AFTER_DESTRUCTORS
    qc.setReleasePrivateDataAfterDestructors();
#endif
}

void QoreJniClassMap::addIndirectQoreBaseClass(Env& env, JniQoreClass& qc, jclass parent) {
    auto binding = jni_find_indirect_qore_base(env, parent, nullptr);
    if (!binding) {
        return;
    }
    QoreClass* qore_parent = const_cast<QoreClass*>((*binding)->cls);
    if (qore_parent->isFinal()) {
        throw QoreJniException("FINAL-ERROR", "Java class '%s' cannot inherit final Qore class '%s'",
            qc.getName(), qore_parent->getName());
    }
    printd(5, "QoreJniClassMap::addIndirectQoreBaseClass() Java class '%s' (%d) has Qore parent '%s' (%d) through "
        "Java superclasses\n", qc.getName(), qc.getID(), qore_parent->getName(), qore_parent->getID());
    qc.addBaseClass(qore_parent, false);
    jni_keep_java_object_for_base_destructors(qc);
    // the Java object cannot be copied: the class has the copy method of a Java class (see exec_java_copy())
}

void QoreJniClassMap::addSuperClass(Env& env, JniQoreClass& qc, jni::Class* parent, bool interface, QoreProgram* pgm,
        JniExternalProgramData* jpc) {
    QoreClassUserDataHolder udh(parent);
    //printd(LogLevel, "QoreJniClassMap::addSuperClass() %s parent: %p if: %d pgm: %p jpc: %p qcb: %p jo: %p\n",
    //  qc.getPath(), parent, interface, pgm, jpc, (jclass)Globals::classQoreJavaClassBase, parent->getJavaObject());
    // see if the parent class wraps a Qore class
    if (!interface && !env.isSameObject(Globals::classQoreJavaClassBase, parent->getJavaObject())) {
        jvalue jarg;
        jarg.l = parent->getJavaObject();

        if (env.callBooleanMethod(Globals::classQoreJavaClassBase, Globals::methodClassIsAssignableFrom, &jarg)) {
            // get class field
            bool throw_exception = false;
            auto parent_binding = JniExternalProgramData::tryGetQoreClass(env, parent->getJavaObject());
            QoreClass* qore_parent = parent_binding ? const_cast<QoreClass*>((*parent_binding)->cls) : nullptr;
            if (qore_parent) {
                printd(5, "QoreJniClassMap::addSuperClass() Java class '%s' (%d) has Qore parent '%s' (%d)\n",
                    qc.getName(), qc.getID(), qore_parent->getName(), qore_parent->getID());

                if (qore_parent->isFinal()) {
                    throw_exception = true;
                } else {
                    jni_set_java_subclass_link(qc.getID(), qore_parent->getID(), true);
                    // the Qore class is not a virtual base class: Qore runs the constructor and the destructor of a
                    // base class only if it is not virtual.  For an object that Qore code creates, Qore runs the
                    // constructor of the Qore class before the constructor of the Java class, which binds the Java
                    // object to it (see JniQoreConstructionFrame); for an object that Java code creates, the Java
                    // constructor runs it (qore_object_create()); the destructor runs when the object is destroyed,
                    // whichever created it (qore#8753)
                    qc.addBaseClass(qore_parent, false);
                    jni_keep_java_object_for_base_destructors(qc);
                    // the Java object cannot be copied: the class has the copy method of a Java class (see
                    // exec_java_copy())
                    qc.addBuiltinVirtualBaseClass(QC_OBJECT);
                    return;
                }
            }
            if (throw_exception) {
                throw QoreJniException("FINAL-ERROR", "Java class '%s' cannot inherit final Qore class '%s'",
                    qc.getName(), qore_parent->getName());
            }
        }

        //assert(!env.callBooleanMethod(Globals::classQoreObjectBase, Globals::methodClassIsAssignableFrom, &jarg));
    }

    LocalReference<jstring> clsName = env.callObjectMethod(parent->getJavaObject(), Globals::methodClassGetName,
        nullptr).as<jstring>();
    Env::GetStringUtfChars chars(env, clsName);

    printd(5, "QoreJniClassMap::addSuperClass() qc: '%s' parent: '%s'\n", qc.getName(), chars.c_str());

    // the parent class is looked up by its name, which would be cut at a NUL character (qore#6738)
    QoreString jpath(chars.name("Java class name", "Java class names"));
    jpath.replaceAll(".", "/");
    // use the coordinated lookup: if this parent class is currently being created by this thread
    // (a class referring back to itself through its inheritance/type graph), resolve it to the
    // in-progress partial rather than re-entering creation (which would copy a half-built class)
    JniQoreClass* pc = findClassOrSelfPartial(*this, jpath.c_str());
    if (!pc) {
        // make sure we are not trying to create a Qore class for a dynamic class that already exists in Qore
        assert(!jpath.startsWith("qore"));
        assert(!jpath.startsWith("python"));

        bool base = false;
        SimpleRefHolder<Class> cls;
        try {
            cls = loadClass(env, jpath.c_str(), base, jpc);
        } catch (jni::JavaException& e) {
            // only a class that is not found by name is made from the parent class itself; another error (ex: a
            // refused class) is raised; the exception is cleared before it is checked, as no JNI call can be made
            // while an exception is pending, and is thrown again if it is raised
            LocalReference<jthrowable> t(e.save());
            if (!jni_is_class_not_found(env, t)) {
                e.restore(t);
                throw;
            }
        }

        if (cls && env.isSameObject(cls->getJavaObject(), parent->getJavaObject())) {
            QoreString cstr(chars.c_str());
            pc = findCreateQoreClass(env, cstr, jpath.c_str(), cls.release(), base, pgm);
        } else {
            // the parent is not visible by name to the module's and the Program's class loaders, only to the class
            // loader of the class (ex: an interface loaded by an isolated class loader, implemented by a proxy class
            // made with implement_interface(), qore#7739), or its name loads another class of the same name from
            // another class loader (qore#8072): the Qore class is made from the parent class itself
            LocalReference<jclass> pjc = parent->getJavaObjectRef();
            pc = findCreateQoreClass(env, pjc, pgm);
        }
        assert(pc);
    }

    // only add if no other parent class already inherits the interface
    if (interface) {
        bool priv;
        if (qc.getClass(*pc, priv))
            return;
    } else {
        // a Java superclass with no binding of its own, which can still be in progress
        jni_set_java_subclass_link(qc.getID(), pc->getID(), false);
    }

    qc.addBuiltinVirtualBaseClass(pc);
}

#ifdef DEBUG
std::atomic<int64> QoreJniClassMap::dbg_populated_after_publish{0};
std::atomic<int64> QoreJniClassMap::dbg_warnings_after_unlock{0};
std::atomic<int64> QoreJniClassMap::dbg_warnings_locked{0};
#endif

void QoreJniClassMap::populateQoreClass(JniQoreClass& qc, jni::Class* jc, QoreProgram* pgm,
        const JniAccessTarget& access_target) {
#ifdef _QORE_HAS_CLASS_OWNER_MODULE_HELPER
    // the members of a class have the owner of the class, also when they are added after it was created; a class
    // with no owner (a class of a Program's own class loader created outside of a module) gives its members the module
    // of the context, as without the helper (qore#7858)
    QoreClassOwnerModuleHelper owner(qc.getModuleName());
#endif
#ifdef DEBUG
    // the members of a class are added before it is published in its namespace (qore#7702)
    if (qc.getNamespace()) {
        ++dbg_populated_after_publish;
    }
#endif
    // do constructors
    doConstructors(qc, jc, pgm, access_target);

    // do methods
    doMethods(qc, jc, pgm, access_target);

    // do fields
    doFields(qc, jc, pgm);

#ifdef DEBUG
    // a test fail point: the class's members are added, and its build fails (qore#7985)
    if (dbg_jni_fail_at(DbgJniFailPoint::ClassPopulate)) {
        throw BasicException("DBG-JNI-FAIL-POINT: class-populate");
    }
#endif
}

namespace {
//! A Java method or constructor whose variants are added to a %Qore class
struct JniMethodEntry {
    //! the method, until the Java class tracks it when a variant of it is added
    SimpleRefHolder<BaseMethod> holder;
    //! the method
    BaseMethod* meth;
    //! the name of the %Qore method
    std::string name;
    //! the %Qore parameter types of the variant converting %Qore values, and of the variant taking Java objects
    type_vec_t params, alt_params;
    //! the %Qore return type
    const QoreTypeInfo* return_type = nullptr;
    //! the Java signature, for a deterministic choice between methods with the same %Qore signature
    std::string signature;
    //! the depth of the Java parameter classes in the type hierarchy, for overloaded methods; see getDepth()
    int depth = 0;

    DLLLOCAL JniMethodEntry(BaseMethod* meth) : holder(meth), meth(meth) {
    }

    //! Called before a variant of the method is added to the class: the slot in which the Java class keeps the
    //! method is allocated, so that setUsed() cannot fail once the variant uses the method (qore#8737)
    DLLLOCAL void prepareUse(jni::Class* jc) {
        if (*holder) {
            jc->reserveMethod();
        }
    }

    //! Called when a variant of the method is added to the class: the Java class keeps the method; prepareUse()
    //! was called before the variant was added
    DLLLOCAL void setUsed(jni::Class* jc) noexcept {
        if (*holder) {
            jc->trackMethod(holder.release());
        }
    }
};

//! A variant to add for a Java method or constructor
struct JniVariant {
    JniMethodEntry* entry;
    //! true for the variant taking Java objects for list and map parameters
    bool alt;

    DLLLOCAL const type_vec_t& getParams() const {
        return alt ? entry->alt_params : entry->params;
    }
};
}

//! Returns true if every Java parameter class of \a a is the class, or a subclass, of the parameter of \a b
static bool jni_is_more_specific(Env& env, const BaseMethod& a, const BaseMethod& b) {
    const auto& ap = a.getParamClasses();
    const auto& bp = b.getParamClasses();
    if (ap.size() != bp.size()) {
        return false;
    }
    for (size_t i = 0; i < ap.size(); ++i) {
        jvalue jarg;
        jarg.l = ap[i].second;
        if (!env.callBooleanMethod(bp[i].second, Globals::methodClassIsAssignableFrom, &jarg)) {
            return false;
        }
    }
    return true;
}

//! Returns true if the Java parameter classes of a variant take the Java objects that %Qore lists and hashes are
//! converted to by default: java.util.ArrayList and org.qore.jni.Hash
static bool jni_takes_default_conversions(Env& env, const JniVariant& v) {
    const type_vec_t& params = v.getParams();
    const auto& classes = v.entry->meth->getParamClasses();
    for (size_t i = 0; i < params.size() && i < classes.size(); ++i) {
        jclass target;
        if (params[i] == autoListTypeInfo || params[i] == autoListOrNothingTypeInfo) {
            target = Globals::classArrayList;
        } else if (params[i] == autoHashTypeInfo || params[i] == autoHashOrNothingTypeInfo) {
            target = Globals::classHash;
        } else {
            continue;
        }
        jvalue jarg;
        jarg.l = target;
        if (!env.callBooleanMethod(classes[i].second, Globals::methodClassIsAssignableFrom, &jarg)) {
            return false;
        }
    }
    return true;
}

//! Chooses the Java method or constructor called for a %Qore signature that several of them have
/** Java methods with different Java parameter types can have the same %Qore signature, as every Java list
    parameter is a %Qore list and every Java map parameter a %Qore hash (ex: \c f(List) and \c f(ArrayList)).  The
    method called for a %Qore value is the one Java would call for the Java object that the value is converted to by
    default (a list to a \c java.util.ArrayList, a hash to an \c org.qore.jni.Hash, which is a
    \c java.util.LinkedHashMap):
    - a method that is not a bridge method is preferred
    - then a method whose parameters take those objects (ex: \c f(ArrayList) rather than \c f(LinkedList), and
      \c f(Map) rather than \c f(TreeMap))
    - then the most specific of them, as in Java (ex: \c f(ArrayList) rather than \c f(List))
    - then, if no method is more specific than the others, the first by Java signature

    @return the index of the chosen variant in \a group
*/
static size_t jni_choose_variant(Env& env, const std::vector<JniVariant>& group) {
    std::vector<size_t> pool;
    for (size_t i = 0; i < group.size(); ++i) {
        pool.push_back(i);
    }
    auto filter = [&pool](std::function<bool(size_t)> pred) {
        std::vector<size_t> rv;
        for (size_t i : pool) {
            if (pred(i)) {
                rv.push_back(i);
            }
        }
        if (!rv.empty()) {
            pool.swap(rv);
        }
    };
    if (pool.size() > 1) {
        filter([&group](size_t i) { return !group[i].entry->meth->isBridge(); });
    }
    if (pool.size() > 1) {
        filter([&env, &group](size_t i) { return jni_takes_default_conversions(env, group[i]); });
    }
    if (pool.size() > 1) {
        for (size_t i : pool) {
            bool most_specific = true;
            for (size_t j : pool) {
                if (i != j && !jni_is_more_specific(env, *group[i].entry->meth, *group[j].entry->meth)) {
                    most_specific = false;
                    break;
                }
            }
            if (most_specific) {
                return i;
            }
        }
    }
    size_t rv = pool[0];
    for (size_t i : pool) {
        if (group[i].entry->signature < group[rv].entry->signature) {
            rv = i;
        }
    }
    return rv;
}

//! Returns the number of parameters taking a %Qore list for a Java list
static size_t jni_count_list_params(const type_vec_t& params) {
    size_t rv = 0;
    for (const QoreTypeInfo* ti : params) {
        if (ti == autoListTypeInfo || ti == autoListOrNothingTypeInfo) {
            ++rv;
        }
    }
    return rv;
}

//! Returns the variants to add for Java methods or constructors: for each %Qore name and signature, the variant of
//! the Java method chosen by jni_choose_variant(), in the order in which they are added (see below)
/** @param env the JNI environment
    @param entries the methods or constructors
    @param is_static for each entry: true if it is a static method (static methods and normal methods with the same
    name are added separately)
    @param has_alt for each entry: true if its variant taking Java objects for list and map parameters is added
*/
static std::vector<JniVariant> jni_get_variants(Env& env, std::vector<std::unique_ptr<JniMethodEntry>>& entries,
        std::function<bool(const JniMethodEntry&)> is_static, std::function<bool(const JniMethodEntry&)> has_alt) {
    // the depth of the parameter classes of overloaded methods, so that a Java object argument is passed to the
    // method of its class rather than of a superclass or interface when both variants match it
    std::map<std::string, size_t> name_count;
    for (auto& e : entries) {
        ++name_count[e->name];
    }
    for (auto& e : entries) {
        if (name_count[e->name] > 1) {
            jvalue jarg;
            jarg.l = e->meth->getJavaObject();
            e->depth = env.callStaticIntMethod(Globals::classJavaCollectionTypes,
                Globals::methodJavaCollectionTypesGetDepth, &jarg);
        }
    }

    // the variants for each name and signature, in the order of the methods; a private method, whose types are
    // auto, is never chosen instead of a method that is not private
    typedef std::tuple<std::string, bool, bool, type_vec_t> key_t;
    std::map<key_t, std::vector<JniVariant>> groups;
    for (auto& e : entries) {
        groups[key_t(e->name, is_static(*e), e->meth->isPrivate(), e->params)].push_back(JniVariant{e.get(), false});
        if (!e->alt_params.empty() && has_alt(*e)) {
            groups[key_t(e->name, is_static(*e), e->meth->isPrivate(), e->alt_params)].push_back(
                JniVariant{e.get(), true});
        }
    }
    std::vector<JniVariant> rv;
    for (auto& i : groups) {
        rv.push_back(i.second.size() == 1 ? i.second[0] : i.second[jni_choose_variant(env, i.second)]);
    }
    // the variants are added in an order that does not depend on the addresses of their types; when variants match
    // an argument equally, the first one added is called, so:
    // - a variant converting a list to a Java array is added before a variant converting it to a Java list: a list
    //   argument is passed as an array, as before Java list parameters took Qore lists (ex: f(Object[]) rather than
    //   f(ArrayList))
    // - a variant whose Java parameter classes are subclasses of those of another variant is added before it: a Java
    //   object is passed to the method of its class, as in Java (ex: f(TreeMap) rather than f(Map))
    // - the variants of private methods are added after the others, so that a private variant with the same %Qore
    //   signature as another one (its types are auto) is the one that is not added
    std::stable_sort(rv.begin(), rv.end(), [](const JniVariant& a, const JniVariant& b) {
        if (a.entry->name != b.entry->name) {
            return a.entry->name < b.entry->name;
        }
        if (a.entry->meth->isPrivate() != b.entry->meth->isPrivate()) {
            return !a.entry->meth->isPrivate();
        }
        size_t al = jni_count_list_params(a.getParams());
        size_t bl = jni_count_list_params(b.getParams());
        if (al != bl) {
            return al < bl;
        }
        // a variant whose parameters are subclasses of another's is added first
        if (a.entry->depth != b.entry->depth) {
            return a.entry->depth > b.entry->depth;
        }
        if (a.entry->signature != b.entry->signature) {
            return a.entry->signature < b.entry->signature;
        }
        return !a.alt && b.alt;
    });
    return rv;
}

namespace {
//! A variant taking the variable arguments of a varargs method or constructor as separate arguments
struct JniLooseVariant {
    //! the method or constructor
    BaseMethod* meth;
    //! the name of the %Qore method, owned by its JniMethodEntry; null for a constructor
    const char* name;
    //! the parameter types of the variant; the parameter types of the variant taking the array before
    //! jni_add_loose_varargs_variants() sets them
    type_vec_t params;
    //! the type of the elements of the array of variable arguments
    const QoreTypeInfo* elem_type;
    //! the return type of a method
    const QoreTypeInfo* return_type;
    //! true for an abstract method, which has only the variant for separate arguments, as a concrete variant
    bool abstract_method = false;
};
}

//! Returns true if two lists of parameter types are the same
static bool jni_same_param_types(const type_vec_t& a, const type_vec_t& b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0, e = a.size(); i < e; ++i) {
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
        // a pending class type that is not bound yet is the type of its class (qore#7703)
        if (!qjcm.typeEqual(a[i], b[i])) {
#else
        if (!qore_type_equal(a[i], b[i])) {
#endif
            return false;
        }
    }
    return true;
}

//! The public variants of a method of the parent classes with given parameter types; see
//! jni_get_parent_variants()
struct JniParentVariants {
    //! true if a variant is not abstract, which may be one of a Java method with fixed parameters
    bool concrete = false;
    //! true if a variant is abstract
    bool abstract = false;
};

//! Returns the public variants of a method of the parent classes of \a qc, at any depth, with the given parameter
//! types that do not take extra arguments
/** A variant that is not public (ex: a protected Java method) is not callable from outside the class, so the class's
    own variants are called instead.
*/
static void jni_get_parent_variants(const QoreClass& qc, const char* name, bool is_static, const type_vec_t& params,
        JniParentVariants& rv) {
    QoreParentClassIterator ci(qc);
    while (ci.next()) {
        const QoreClass& pc = ci.getParentClass();
        const QoreMethod* qm = is_static ? pc.findLocalStaticMethod(name) : pc.findLocalMethod(name);
        if (qm) {
            QoreExternalFunctionIterator vi(*qm->getFunction());
            while (vi.next()) {
                const QoreExternalMethodVariant* v =
                    reinterpret_cast<const QoreExternalMethodVariant*>(vi.getVariant());
                if (v->getAccess() != Public || (v->getCodeFlags() & QCF_USES_EXTRA_ARGS)
                    || !jni_same_param_types(v->getParamTypeList(), params)) {
                    continue;
                }
                if (v->isAbstract()) {
                    rv.abstract = true;
                } else {
                    rv.concrete = true;
                }
            }
        }
        jni_get_parent_variants(pc, name, is_static, params, rv);
    }
}

#ifdef _QORE_HAS_QCF_NO_PARTIAL_ARGS
//! Returns the smallest number of arguments, from 1, that a call can give a Java method or constructor
/** A varargs method that can be called takes its fixed parameters, as its array has a default value, and at least
    one argument, as the variant taking the variable arguments as separate arguments does.
*/
static unsigned jni_get_min_call_arity(const BaseMethod* meth) {
    unsigned n = meth->getFullArity();
    return (meth->isVarargs() && !n) ? 1 : n;
}
#endif

//! Sets the smallest number of arguments of the overloads of Java constructors (qore#7990)
/** A parameter of a Java method accepts no value, to pass a Java \c null, so a call that gives some, but not all, of
    the parameters of a method matches its variant, the missing parameters given no value.  When the method has an
    overload that takes fewer arguments, the call could select the method instead of the overload that takes as many
    parameters as the call gives arguments (ex: \c LinkedList.add(1) called \c add(int, E) with a null element instead
    of \c add(E)); a variant with more parameters without a default value than an overload takes arguments has
    \c QCF_NO_PARTIAL_ARGS (see BaseMethod::getPartialArgsFlags()), so it is not a candidate for a call that gives
    some, but not all, of its parameters.

    A method without such an overload keeps matching a call that leaves out its last parameters, which are given
    \c null, as code calling Java methods may do (ex: \c QoreJavaCompiler.compile(Map, DiagnosticCollector) called
    with the map only).  An abstract varargs method keeps matching any call, as its array is a soft list without a
    default value.

    The overloads of a constructor are the public and protected constructors of the class.

    @param entries the constructors of the class
*/
static void jni_set_constructor_min_overload_arities(const std::vector<std::unique_ptr<JniMethodEntry>>& entries) {
#ifdef _QORE_HAS_QCF_NO_PARTIAL_ARGS
    unsigned min_arity = 0;
    for (const auto& entry : entries) {
        BaseMethod* meth = entry->meth;
        // a private Java constructor is private:internal in %Qore
        if (meth->getAccess() == Internal) {
            continue;
        }
        unsigned n = jni_get_min_call_arity(meth);
        if (n && (!min_arity || n < min_arity)) {
            min_arity = n;
        }
    }
    for (const auto& entry : entries) {
        entry->meth->setMinOverloadArity(min_arity);
    }
#endif
}

//! Sets the smallest number of arguments of the overloads of Java methods (qore#7990)
/** See jni_set_constructor_min_overload_arities() for the variants that have \c QCF_NO_PARTIAL_ARGS.

    The overloads of a method are the methods with its name that are not private of the class, its superclasses and
    its interfaces, which are found from the Java classes (see \c JavaCollectionTypes.getMinOverloadArities()), so
    that they do not depend on the %Qore classes created before (ex: a parent class that is still being created
    because one of its methods mentions the class, or the default methods of the interfaces of the class, which are
    added after its methods); the static methods count for normal methods with the same %Qore name as well, as Java
    calls a static overload for a call on an object (a %Qore call on an object does not consider the static variants
    of a method that has normal variants, so such a call fails instead of calling the normal method with \c null).
    A variant that a %Qore class declares, which may implement or override the Java method, has no
    \c QCF_NO_PARTIAL_ARGS, so it still takes a call with partial arguments.

    @param env the JNI environment
    @param jc the Java class
    @param entries the methods of the class

    @throw JavaException if the overloads cannot be found
*/
static void jni_set_method_min_overload_arities(Env& env, jni::Class* jc,
        const std::vector<std::unique_ptr<JniMethodEntry>>& entries) {
#ifdef _QORE_HAS_QCF_NO_PARTIAL_ARGS
    if (entries.empty()) {
        return;
    }
    // the index of the Java name of each method in the array of names
    std::map<std::string, jsize> index;
    std::vector<jsize> entry_index;
    entry_index.reserve(entries.size());
    // the Java name of each method
    std::vector<std::string> java_names;
    java_names.reserve(entries.size());
    for (const auto& entry : entries) {
        QoreString jname;
        entry->meth->getName(jname);
        java_names.emplace_back(jname.c_str());
        entry_index.push_back(index.emplace(java_names.back(), (jsize)index.size()).first->second);
    }
    LocalReference<jobjectArray> names = env.newObjectArray((jsize)index.size(), Globals::classString);
    for (const auto& i : index) {
        LocalReference<jstring> name = env.newString(i.first.c_str(), i.first.size());
        env.setObjectArrayElement(names, i.second, name);
    }
    std::vector<jvalue> jargs(2);
    jargs[0].l = jc->getJavaObject();
    jargs[1].l = names;
    LocalReference<jintArray> arities = env.callStaticObjectMethod(Globals::classJavaCollectionTypes,
        Globals::methodJavaCollectionTypesGetMinOverloadArities, &jargs[0]).as<jintArray>();
    assert(arities);
    for (size_t i = 0, e = entries.size(); i < e; ++i) {
        BaseMethod* meth = entries[i]->meth;
        if (meth->isVarargs() && meth->isAbstract()) {
            continue;
        }
        jsize ix = entry_index[i] * 2;
        // the smallest number of arguments of the static methods
        jint n = env.getIntArrayElement(arities, ix);
        if (!meth->isStatic()) {
            // the static methods count for a normal method with the same %Qore name, which a call on an object
            // reaches; a normal method renamed in %Qore (ex: java_copy for copy()) has only the normal overloads
            jint normal = env.getIntArrayElement(arities, ix + 1);
            if (entries[i]->name != java_names[i] || !n || (normal && normal < n)) {
                n = normal;
            }
        }
        meth->setMinOverloadArity(n > 0 ? (unsigned)n : 0);
    }
#endif
}

//! Returns the default arguments of the variant of a Java method or constructor
/** The variant of a varargs method or constructor that can be called takes the variable arguments as an array (see
    QoreJniClassMap::JavaTypeUse::VarargsArrayParam), which is empty, as Java passes it, when the call gives no value
    for it.  The parameter declares an empty array as its default value, so that a call giving every fixed parameter
    and no variable arguments gives every parameter that has no default value, and is not a call with partial
    arguments, which a Java variant does not match (\c QCF_NO_PARTIAL_ARGS, qore#7990).  The value is the one
    that BaseMethod::getVarargsArray() converts to an empty array for no value, so calls are unchanged.

    The variant taking Java objects for list and map arguments declares the array with the same type (the array has no
    alternative type), so it has the same default value.  An abstract method declares the array as a soft list, which
    a %Qore class implementing it declares as well, without a default value.

    @param meth the Java method or constructor
    @param params the parameter types of the variant
    @param element_type the type of the elements of the array of variable arguments

    @return the default arguments of the variant; empty when the variant has none; the caller owns the values
*/
static arg_vec_t jni_get_variant_default_args(BaseMethod* meth, const type_vec_t& params,
        const QoreTypeInfo* element_type) {
    arg_vec_t rv;
    if (!meth->isVarargs() || meth->isAbstract() || params.empty()) {
        return rv;
    }
    rv.resize(params.size());
    // byte[] is declared as binary (see QoreJniClassMap::getQoreType())
    if (params.back() == binaryOrNothingTypeInfo) {
        rv.back() = new BinaryNode;
    } else {
        rv.back() = new QoreListNode(element_type);
    }
    return rv;
}

//! Returns true if the class or one of its parents is a %Qore class, which is not a Java class
static bool jni_has_qore_parent(const QoreClass& qc) {
    QoreParentClassIterator ci(qc);
    while (ci.next()) {
        const QoreClass& pc = ci.getParentClass();
        if (!dynamic_cast<const JniQoreClass*>(&pc) || jni_has_qore_parent(pc)) {
            return true;
        }
    }
    return false;
}

//! Adds the variants taking the variable arguments of varargs methods or constructors as separate arguments
/** Java packs the arguments given for the variable arguments parameter into an array.  The variant taking the array
    declares it as a list (see QoreJniClassMap::JavaTypeUse::VarargsArrayParam), which does not convert a single
    value, so a value that is not a list is a variable argument given as a separate argument.  This variant takes the
    fixed parameters, followed by the variable arguments as separate arguments: it declares the first variable
    argument with the type of the array's elements and takes the remaining arguments as further variable arguments
    (\c QCF_USES_EXTRA_ARGS), so that %Qore passes the arguments as they are given, and
    BaseMethod::getVarargsArray() packs them into the array.  The array variant must not declare a soft list, which
    would convert the first of several separate variable arguments to a list nested in the array, and match no call
    with further arguments with \c %strict-args.

    If a variant added before has the same parameter types, as a Java method with fixed parameters for the same
    number of arguments does (ex: \c EnumSet.of(E, E) and \c EnumSet.of(E, E...)), that variant is called for that
    number of arguments, as Java prefers the method with fixed parameters, and the variant takes one more variable
    argument with the type of the elements, until no variant added before has its parameter types.  The parameter
    types of all the variants are determined before any of them is added; a variant with the same parameter types as
    one of them added before is not added.

    A varargs method or constructor that can be called whose array has elements of a type other than \c auto also
    has a variant taking a @ref Jni::org::qore::jni::JavaArray "JavaArray" for the array, which neither the list nor
    the elements' type accept.  An abstract method has only the variant taking the variable arguments as separate
    arguments, as a concrete variant calling the Java method, so that a %Qore class implementing the method only
    implements the variant taking the soft list (see QoreJniClassMap::JavaTypeUse::VarargsParam).

    @param variants the varargs variants added to the class
    @param exists returns true if the class has a variant with the given parameter types for the method of the
    variant
    @param add adds the variant to the class with the given parameter types and flags
*/
static void jni_add_loose_varargs_variants(std::vector<JniLooseVariant>& variants,
        std::function<bool(const JniLooseVariant&, const type_vec_t&)> exists,
        std::function<void(const JniLooseVariant&, const type_vec_t&, int64)> add) {
    // the variants taking a JavaArray for the array
    std::vector<std::pair<const JniLooseVariant*, type_vec_t>> array_variants;
    for (JniLooseVariant& lv : variants) {
        assert(!lv.params.empty());
        if (!lv.abstract_method && lv.elem_type != autoTypeInfo) {
            type_vec_t params = lv.params;
            params.back() = QC_JAVAARRAY->getTypeInfo();
            array_variants.emplace_back(&lv, std::move(params));
        }
        // replace the array with the first variable argument
        lv.params.back() = lv.elem_type;
        while (exists(lv, lv.params)) {
            // a Java method has at most 255 parameters
            if (lv.params.size() >= 255) {
                lv.params.clear();
                break;
            }
            lv.params.push_back(lv.elem_type);
        }
    }
    for (const JniLooseVariant& lv : variants) {
        if (!lv.params.empty() && !exists(lv, lv.params)) {
            add(lv, lv.params, QCF_USES_EXTRA_ARGS | lv.meth->getVariantFlags(lv.params.size()));
        }
    }
    for (const auto& i : array_variants) {
        if (!exists(*i.first, i.second)) {
            add(*i.first, i.second, i.first->meth->getVariantFlags(i.second.size()));
        }
    }
}

void QoreJniClassMap::doConstructors(JniQoreClass& qc, jni::Class* jc, QoreProgram* pgm,
        const JniAccessTarget& access_target) {
    Env env;

    // get constructor methods
    LocalReference<jobjectArray> conArray = jc->getDeclaredConstructors();

    std::vector<std::unique_ptr<JniMethodEntry>> entries;
    for (jsize i = 0, e = env.getArrayLength(conArray); i < e; ++i) {
        // get Constructor object
        LocalReference<jobject> c = env.getObjectArrayElement(conArray, i);

        std::unique_ptr<JniMethodEntry> entry(new JniMethodEntry(new BaseMethod(env, c, jc,
            BaseMethod::Kind::Constructor)));
        BaseMethod* meth = entry->meth;

        // get method's parameter types
        if (meth->getParamTypes(env, entry->params, entry->alt_params, *this, pgm)) {
            printd(LogLevel, "+ skipping %s.constructor(); unsupported parameter type for variant %d\n",
                qc.getName(), i + 1);
            continue;
        }
        // a constructor with package access may not be callable (qore#8285)
        meth->initPackageAccess(env, access_target);
        entry->name = "constructor";
        QoreString sig;
        meth->getSignature(sig);
        entry->signature = sig.c_str();
        entries.push_back(std::move(entry));
    }
    jni_set_constructor_min_overload_arities(entries);

    // the varargs constructors added
    std::vector<JniLooseVariant> varargs_variants;
    for (const JniVariant& v : jni_get_variants(env, entries, [](const JniMethodEntry&) { return false; },
            [](const JniMethodEntry&) { return true; })) {
        BaseMethod* meth = v.entry->meth;
        // check for duplicate signature
        const QoreMethod* qm = qc.getConstructor();
        if (qm && qm->existsVariant(v.getParams())) {
            printd(LogLevel, "QoreJniClassMap::doConstructors() skipping already-created variant %s::constructor()\n",
                qc.getName());
            continue;
        }
        // the variant taking Java objects is an alternative for list and map arguments
        const QoreTypeInfo* element_type = meth->isVarargs() ? meth->getVarargsElementTypeInfo(*this, pgm) : nullptr;
        v.entry->prepareUse(jc);
        qc.addConstructor((void*)meth, (q_external_constructor_t)exec_java_constructor, meth->getAccess(),
            meth->getFlags(), QDOM_UNCONTROLLED_API, v.getParams(),
            jni_get_variant_default_args(meth, v.getParams(), element_type));
        v.entry->setUsed(jc);
        if (meth->isVarargs()) {
            varargs_variants.push_back(JniLooseVariant{meth, nullptr, v.getParams(), element_type, nullptr});
        }
    }

    // the variants taking the variable arguments as separate arguments
    jni_add_loose_varargs_variants(varargs_variants,
        [&qc](const JniLooseVariant&, const type_vec_t& params) {
            const QoreMethod* qm = qc.getConstructor();
            return qm && qm->existsVariant(params);
        },
        [&qc](const JniLooseVariant& lv, const type_vec_t& params, int64 flags) {
            qc.addConstructor((void*)lv.meth, (q_external_constructor_t)exec_java_constructor, lv.meth->getAccess(),
                flags, QDOM_UNCONTROLLED_API, params);
        });
}

// guards relaxed_class_types; a strict leaf taken only around the set operation
static QoreThreadLock relaxed_class_type_lock;
// Java classes whose load failure has already been reported by reportClassLoadRelaxation()
static ForkAbandonedContainer<std::set<std::string>> relaxed_class_types;

//! Reports a signature type relaxed to "auto" because the Java class could not be loaded
/** Reported once per Java class for the life of the process: a missing optional JAR can be
    referenced by many signatures, and the consequence is the same for all of them.

    @param jpath the internal (slash-separated) name of the class that could not be loaded
    @param err the error code of the Java exception
    @param desc the description of the Java exception
*/
static void reportClassLoadRelaxation(const char* jpath, const char* err, const char* desc) {
    {
        AutoLocker al(relaxed_class_type_lock);
        if (!relaxed_class_types.insert(jpath).second) {
            return;
        }
    }
    QoreString name(jpath);
    name.replaceAll("/", ".");
    printe("WARNING: jni: Java class '%s' could not be loaded (%s: %s); types referring to it are "
        "relaxed to 'auto' in Qore classes created for Java classes that mention it.  Such classes do not "
        "match classes created where this class does resolve; add the JAR providing it to the classpath to "
        "avoid type errors.\n", name.c_str(), err, desc);
}

//! Adds the parent classes of a Java class in the order its %Qore class has them: the superclass, then the interfaces
//! that the superclass does not implement (see QoreJniClassMap::addSuperClasses())
static void jni_add_parent_classes(Env& env, LocalReference<jclass>& super, LocalReference<jobjectArray>& ifs,
        std::vector<LocalReference<jclass>>& out) {
    for (jsize i = 0, e = ifs ? env.getArrayLength(ifs) : 0; i < e; ++i) {
        LocalReference<jclass> ic = env.getObjectArrayElement(ifs, i).as<jclass>();
        if (super) {
            // an interface that the superclass implements is reached through the superclass
            jvalue jarg;
            jarg.l = super;
            if (env.callBooleanMethod(ic, Globals::methodClassIsAssignableFrom, &jarg)) {
                continue;
            }
        }
        out.push_back(std::move(ic));
    }
    if (super) {
        out.insert(out.begin(), std::move(super));
    }
}

namespace {
//! The results of jni_find_jtmap_ancestor_type() for the classes of the boot and platform class loaders
/** A class of these loaders is the only class with its name in the JVM, and its parent classes are classes of these
    loaders, so its result is kept by its name; the result of a class of another loader is not kept, as classes of
    different loaders can have the same name, nor that of a hidden class, whose name (with a \c '/') can be given to
    another hidden class once it is unloaded.  The results are static types of jtmap (or nullptr), which exist for the
    life of the process, and the cache holds no JVM reference, so it does not depend on the JVM.  It is not used in a
    child process created with fork(), in which a thread of the parent can have held the lock.
*/
class JniJtmapAncestorCache {
public:
    //! Returns true and sets \a ti if the result of the class is kept
    bool find(const char* name, const QoreTypeInfo*& ti) const {
        std::lock_guard<std::mutex> lock(m);
        auto i = results.find(name);
        if (i == results.end()) {
            return false;
        }
        ti = i->second;
        return true;
    }

    //! Keeps the result of the class
    void set(const char* name, const QoreTypeInfo* ti) {
        std::lock_guard<std::mutex> lock(m);
        results.emplace(name, ti);
    }

private:
    mutable std::mutex m;
    //! abandoned in a forked child, where another thread of the parent may have been changing it (qore#7287)
    ForkAbandonedContainer<std::unordered_map<std::string, const QoreTypeInfo*>> results;
};

JniJtmapAncestorCache jni_jtmap_ancestor_cache;
}

static const QoreTypeInfo* jni_find_jtmap_ancestor_type_intern(Env& env, jclass cls,
        const std::map<const std::string, const QoreTypeInfo*>& tmap);

//! Returns the static mapping (see jtmap) of the nearest parent class of a Java class that has one, or nullptr
/** The parent classes are searched in the order the %Qore class of the Java class has them (the superclass, then the
    interfaces that the superclass does not implement), the direct parents first, then their parents; \c
    java.lang.Object is not used.  The search uses the Java classes only, so that the type is the same when the %Qore
    class of the Java class is not created yet (qore#7703); the map is only read.  The result of a class of the boot
    or platform class loader is kept (see JniJtmapAncestorCache).

    @param name the name of the class (ex: \c java.lang.String)
*/
static const QoreTypeInfo* jni_find_jtmap_ancestor_type(Env& env, jclass cls, const char* name,
        const std::map<const std::string, const QoreTypeInfo*>& tmap) {
    bool keep = false;
    if (!Jvm::isForkedChild() && !strchr(name, '/')) {
        LocalReference<jobject> loader = env.callObjectMethod(cls, Globals::methodClassGetClassLoader, nullptr);
        if (!loader || env.isSameObject(loader, Globals::platformClassLoader)) {
            const QoreTypeInfo* ti;
            if (jni_jtmap_ancestor_cache.find(name, ti)) {
                return ti;
            }
            keep = true;
        }
    }
    const QoreTypeInfo* ti = jni_find_jtmap_ancestor_type_intern(env, cls, tmap);
    if (keep) {
        jni_jtmap_ancestor_cache.set(name, ti);
    }
    return ti;
}

static const QoreTypeInfo* jni_find_jtmap_ancestor_type_intern(Env& env, jclass cls,
        const std::map<const std::string, const QoreTypeInfo*>& tmap) {
    std::vector<LocalReference<jclass>> level;
    std::vector<LocalReference<jclass>> next;
    std::set<std::string> seen;
    // the direct parents of the class
    {
        LocalReference<jclass> super = env.callObjectMethod(cls, Globals::methodClassGetSuperClass,
            nullptr).as<jclass>();
        LocalReference<jobjectArray> ifs = env.callObjectMethod(cls, Globals::methodClassGetInterfaces,
            nullptr).as<jobjectArray>();
        jni_add_parent_classes(env, super, ifs, level);
    }
    while (!level.empty()) {
        for (LocalReference<jclass>& c : level) {
            LocalReference<jstring> jn = env.callObjectMethod(c, Globals::methodClassGetName, nullptr).as<jstring>();
            Env::GetStringUtfChars cn(env, jn);
            std::string n(cn.c_str());
            if (n == "java.lang.Object" || !seen.insert(n).second) {
                continue;
            }
            auto i = tmap.find(n);
            if (i != tmap.end()) {
                return i->second;
            }
            LocalReference<jclass> super = env.callObjectMethod(c, Globals::methodClassGetSuperClass,
                nullptr).as<jclass>();
            LocalReference<jobjectArray> ifs = env.callObjectMethod(c, Globals::methodClassGetInterfaces,
                nullptr).as<jobjectArray>();
            jni_add_parent_classes(env, super, ifs, next);
        }
        level.swap(next);
        next.clear();
    }
    return nullptr;
}

//! Returns the declared %Qore type of a Java list or map, or nullptr if the class is neither
/** @see QoreJniClassMap::getQoreType()
*/
static const QoreTypeInfo* jni_get_collection_type(Env& env, jclass cls, const QoreTypeInfo* class_type,
        const QoreTypeInfo*& altType, QoreJniClassMap::JavaTypeUse use, jobject member) {
    jvalue jarg;
    jarg.l = cls;
    if (env.callBooleanMethod(Globals::classList, Globals::methodClassIsAssignableFrom, &jarg)) {
        // every Java list is converted to a Qore list
        altType = class_type;
        return autoListOrNothingTypeInfo;
    }
    if (!env.callBooleanMethod(Globals::classMap, Globals::methodClassIsAssignableFrom, &jarg)) {
        // a value of a class that lists or maps implement or extend (ex: Collection, Iterable, Serializable) is a
        // Qore list or hash when it is a list or a map
        if (use == QoreJniClassMap::JavaTypeUse::Value && env.callStaticBooleanMethod(Globals::classJavaCollectionTypes,
                Globals::methodJavaCollectionTypesMayBeListOrMap, &jarg)) {
            return autoTypeInfo;
        }
        return nullptr;
    }
    if (use == QoreJniClassMap::JavaTypeUse::Value) {
        // a map is converted to a hash when all its keys are strings
        jarg.l = member ? member : cls;
        if (!env.callStaticBooleanMethod(Globals::classJavaCollectionTypes,
                Globals::methodJavaCollectionTypesIsStringKeyMap, &jarg)) {
            return autoTypeInfo;
        }
    }
    altType = class_type;
    return autoHashOrNothingTypeInfo;
}

//! Returns true if a value of a Java class can be a value that is converted to a %Qore value that is not an object,
//! without the class being the class of such values
/** The classes are those whose values JavaToQore::convertToQore() and QoreJniClassMap::getValue() convert to strings,
    numbers, booleans, and dates; this must be kept in sync with those conversions.  A class that one of them
    implements or extends (ex: \c java.lang.Number, \c java.lang.CharSequence, \c java.lang.Comparable,
    \c java.time.temporal.Temporal, \c java.util.Date) returns true.  \c org.qore.jni.QoreRelativeTime, whose values
    are converted to dates as well, extends only \c java.lang.Object, and arrays, lists, and maps are handled by
    jni_get_collection_type().
*/
static bool jni_may_be_converted_value(Env& env, jclass cls) {
    const jclass converted_classes[] = {
        Globals::classString,
        Globals::classInteger,
        Globals::classLong,
        Globals::classShort,
        Globals::classByte,
        Globals::classBoolean,
        Globals::classDouble,
        Globals::classFloat,
        Globals::classCharacter,
        Globals::classBigDecimal,
        Globals::classZonedDateTime,
        Globals::classOffsetDateTime,
        Globals::classOffsetTime,
        Globals::classLocalDateTime,
        Globals::classLocalDate,
        Globals::classLocalTime,
        Globals::classInstant,
        Globals::classTimestamp,
        Globals::classDate,
        Globals::classTime,
    };
    for (jclass converted : converted_classes) {
        assert(converted);
        if (env.isSameObject(cls, converted)) {
            return false;
        }
    }
    for (jclass converted : converted_classes) {
        jvalue jarg;
        jarg.l = converted;
        if (env.callBooleanMethod(cls, Globals::methodClassIsAssignableFrom, &jarg)) {
            return true;
        }
    }
    return false;
}

//! Returns true if a value of the given declared type is a container that is converted to a %Qore container only
//! conditionally, so that it is the Java object otherwise
/** A Java map is converted to a hash only when its keys are strings, and neither a list nor a map is converted when
    compatibility types are in effect (see JavaToQore::convertToQore())
*/
static bool jni_value_conversion_is_conditional(const QoreTypeInfo* ti) {
    return ti == autoHashOrNothingTypeInfo || ti == autoListOrNothingTypeInfo;
}

// The single source of the declared Qore types of Java types (see QoreJniClassMap.h and
// design/java-qore-type-mapping.md).  The nullability rule: the type of a Java reference type accepts no value in
// every use (a parameter, a return value, a field or a constant), as Java null is converted to and from no value and
// Qore checks the value read from a field against its declared type and uses the types of return values and
// constants at parse time; it is applied here last, so no mapping can bypass it.
const QoreTypeInfo* QoreJniClassMap::getQoreType(jclass cls, const QoreTypeInfo*& altType, QoreProgram* pgm,
        JavaTypeUse use, jobject member) {
    assert(!altType);
    Env env;
    if (use == JavaTypeUse::VarargsParam) {
        // the array of variable arguments of an abstract method: a soft list, which converts no value to an empty
        // array, as Java passes when there are no variable arguments; its elements follow the nullability rule
        return getQoreTypeIntern(env, cls, altType, pgm, JavaTypeUse::Param, member);
    }
    if (use == JavaTypeUse::VarargsArrayParam) {
        // the array of variable arguments given as an array: a list, which is not converted from a single value, as
        // a soft list would convert it, so that a single value is a variable argument given as a separate argument;
        // no value is an empty array, as Java passes when there are no variable arguments (see
        // BaseMethod::getVarargsArray())
        LocalReference<jstring> clsName = env.callObjectMethod(cls, Globals::methodClassGetName,
            nullptr).as<jstring>();
        Env::GetStringUtfChars tname(env, clsName);
        if (tname == "[B") {
            return binaryOrNothingTypeInfo;
        }
        return qore_get_complex_list_or_nothing_type(getVarargsElementType(cls, pgm));
    }
    const QoreTypeInfo* ti = getQoreTypeIntern(env, cls, altType, pgm, use, member);
    if (use == JavaTypeUse::Param) {
        // the nullability rule: a parameter of a reference type takes no value, which is passed as null
        return env.callBooleanMethod(cls, Globals::methodClassIsPrimitive, nullptr) ? ti
            : qore_get_or_nothing_type(ti);
    }

    // the type of a value accepts every value the conversion yields: a container that is converted only
    // conditionally is the Java object otherwise, and a byte[] is a list of integers when compatibility types are in
    // effect
    const QoreTypeInfo* java_type = altType;
    altType = nullptr;
    if (java_type && jni_value_conversion_is_conditional(ti)) {
        type_vec_t types = {ti, java_type};
        if (const QoreTypeInfo* union_type = qore_get_union_or_nothing_type(types)) {
            ti = union_type;
        }
    } else if (ti == binaryTypeInfo) {
        type_vec_t types = {binaryOrNothingTypeInfo, autoListOrNothingTypeInfo};
        if (const QoreTypeInfo* union_type = qore_get_union_or_nothing_type(types)) {
            ti = union_type;
        }
    }

    // the nullability rule: a value of a reference type can be null, which is converted to no value
    if (!env.callBooleanMethod(cls, Globals::methodClassIsPrimitive, nullptr)) {
        ti = qore_get_or_nothing_type(ti);
    }
    return ti;
}

//! Returns the declared type of a parameter of a Java class that %Qore values other than objects are converted to,
//! or nullptr if no such value is converted to an object of the class
/** A %Qore argument selects the variant Java would select for the converted value: QoreToJava::toObject() converts
    a string to a \c java.lang.String, an integer to a \c java.lang.Long, a float to a \c java.lang.Double, a
    boolean to a \c java.lang.Boolean, a number to a \c java.math.BigDecimal, a date to a
    \c java.time.ZonedDateTime, a binary to a \c byte[], a list to a \c java.util.ArrayList, and a hash to an
    \c org.qore.jni.Hash for a parameter of a class that the converted value's class implements or extends (ex: a
    string for a \c java.lang.CharSequence, an integer for a \c java.lang.Number, a list for a
    \c java.lang.Iterable), as for \c java.lang.Object, so the parameter takes the %Qore value as well as an object of
    the class, and its declared type ranks above the \c auto of an \c Object parameter, as Java prefers the more
    specific class (ex: <tt>m(CharSequence)</tt> over <tt>m(Object)</tt> for a string).  An integer is not passed
    for a \c java.lang.Character, as Java does not convert an \c int to a \c Character.  The classes of the values
    themselves, lists and maps are handled before (see jtmap and jni_get_collection_type()), and \c java.lang.Object
    is \c auto.
*/
static const QoreTypeInfo* jni_get_converted_param_type(Env& env, jclass cls, const QoreTypeInfo* class_type) {
    LocalReference<jclass> byte_array_class = env.findClass("[B");
    // an integer is listed before a number, so that an integer argument is passed as a Long
    const std::pair<jclass, const QoreTypeInfo*> conversions[] = {
        {Globals::classString, stringOrNothingTypeInfo},
        {Globals::classLong, bigIntOrNothingTypeInfo},
        {Globals::classDouble, floatOrNothingTypeInfo},
        {Globals::classBoolean, boolOrNothingTypeInfo},
        {Globals::classBigDecimal, numberOrNothingTypeInfo},
        {Globals::classZonedDateTime, dateOrNothingTypeInfo},
        {byte_array_class, binaryOrNothingTypeInfo},
        {Globals::classArrayList, autoListOrNothingTypeInfo},
        {Globals::classHash, autoHashOrNothingTypeInfo},
    };
    type_vec_t types;
    for (const auto& i : conversions) {
        assert(i.first);
        jvalue jarg;
        jarg.l = i.first;
        if (env.callBooleanMethod(cls, Globals::methodClassIsAssignableFrom, &jarg)) {
            types.push_back(i.second);
        }
    }
    if (types.empty()) {
        return nullptr;
    }
    types.push_back(class_type);
    return qore_get_union_or_nothing_type(types);
}

const QoreTypeInfo* QoreJniClassMap::getVarargsElementType(jclass array_cls, QoreProgram* pgm) {
    Env env;
    LocalReference<jclass> elem_cls = env.callObjectMethod(array_cls, Globals::methodClassGetComponentType,
        nullptr).as<jclass>();
    assert(elem_cls);
    // the element as a parameter follows the nullability rule, as the elements of an array parameter do (see
    // getQoreTypeIntern())
    const QoreTypeInfo* elemAltType = nullptr;
    const QoreTypeInfo* elem_type = getQoreType(elem_cls, elemAltType, pgm, JavaTypeUse::Param);
    if (elem_type == objectTypeInfo || elem_type == objectOrNothingTypeInfo) {
        return autoTypeInfo;
    }
    if (!env.callBooleanMethod(elem_cls, Globals::methodClassIsPrimitive, nullptr)) {
        return qore_get_or_nothing_type(elem_type);
    }
    return elem_type;
}

const QoreTypeInfo* QoreJniClassMap::getQoreTypeIntern(Env& env, jclass cls, const QoreTypeInfo*& altType,
        QoreProgram* pgm, JavaTypeUse use, jobject member) {

    // get class name
    LocalReference<jstring> clsName = env.callObjectMethod(cls, Globals::methodClassGetName, nullptr).as<jstring>();
    Env::GetStringUtfChars tname(env, clsName);

    // check for byte[]
    if (tname == "[B") {
        return binaryTypeInfo;
    }

     // do primitive types
    if (env.callBooleanMethod(cls, Globals::methodClassIsPrimitive, nullptr)) {
        jpmap_t::const_iterator i = jpmap.find(tname.c_str());
        assert(i != jpmap.end());
        return i->second.typeInfo;
    }

    // process array types
    if (env.callBooleanMethod(cls, Globals::methodClassIsArray, nullptr)) {
        // get vararg arg type
        LocalReference<jclass> elem_cls = env.callObjectMethod(cls, Globals::methodClassGetComponentType,
            nullptr).as<jclass>();
        if (!elem_cls) {
            return softAutoListTypeInfo;
        }
        const QoreTypeInfo* elemAltType = nullptr;
        // an element of a value has the complete type of a value (see getQoreType())
        const QoreTypeInfo* elem_type = getQoreType(elem_cls, elemAltType, pgm, use);

        if (elem_type == objectTypeInfo || elem_type == objectOrNothingTypeInfo) {
            return softAutoListTypeInfo;
        } else {
            // Java object arrays (e.g. Integer[]) can contain null elements, so use or-nothing element type;
            // Java primitive arrays (e.g. int[]) cannot contain null elements
            if (!env.callBooleanMethod(elem_cls, Globals::methodClassIsPrimitive, nullptr)) {
                elem_type = qore_get_or_nothing_type(elem_type);
            }
            printd(5, "QoreJniClassMap::getQoreType() array type: '%s'\n", qore_type_get_name(elem_type));
            return qore_get_complex_softlist_type(elem_type);
        }
    }

    // a class whose name has a NUL character, which the JVM allows, cannot have a Qore class: the class is looked up by
    // its name, which would be cut at the NUL character and name another class (qore#6738); the type is any object,
    // as for an internal class, and an object of the class is refused when it is converted to Qore
    if (tname.hasNul()) {
        return objectTypeInfo;
    }

    // check for class imported from Qore
    JniExternalProgramData* jpc = static_cast<JniExternalProgramData*>(pgm->getExternalData("jni"));
    if (jpc) {
        jvalue jarg;
        jarg.l = cls;
        if (env.callBooleanMethod(Globals::classQoreJavaClassBase, Globals::methodClassIsAssignableFrom, &jarg)) {
            // Use the registered class binding lookup to avoid dangling
            // QoreClass* dereferences when the canonical owner has been
            // destroyed but the cached classloader still surfaces the class.
            // tryGetQoreClass() retains a lease for the complete metadata read and
            // returns nullptr cleanly on dead-owner.
            auto binding = JniExternalProgramData::tryGetQoreClass(env, cls);
            if (binding) {
                const QoreClass* qc = (*binding)->cls;
                return qc->getOrNothingTypeInfo();
            }
            // dead canonical owner — fall through to standard Java type
            // resolution below
        }
    }

    QoreString cname(tname.c_str());
    if (cname.startsWith("jdk.internal.")) {
        return objectTypeInfo;
    }
    QoreString jname(tname.c_str());
    jname.replaceAll(".", "/");

    printd(LogLevel, "QoreJniClassMap::getQoreType() class: '%s' jname: '%s'\n", cname.c_str(), jname.c_str());

    // a class of the global map never takes a type from the map of a Program (qore#8887): see getTypeClass()
    const bool global_build = jni_current_class_build && jni_current_class_build->global;
    // a class of the Program with the name of another class of the Program's map, from another class loader, has a
    // key of its own, and is not found by its name (qore#8072); not for a class of the global map, whose types are
    // classes of the base class loaders, found by their names
    const QoreTypeInfo* class_type = nullptr;
    if (!jpc || global_build || !getOwnKeyClassType(env, cls, cname.c_str(), jname.c_str(), pgm, jpc, class_type)) {
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
        // the class of the type, or its pending class type (qore#7703)
        TypeClass tc;
        try {
            getTypeClass(env, cname.c_str(), jname.c_str(), pgm, jpc, tc, cls);
        } catch (JniClassCreationCycleException&) {
            // the creation of the class fails: its type must not depend on the order in which threads ran
            // (qore#8135)
            throw;
        } catch (JniPartialClassRefused&) {
            // the value of a constant is read when it is used (qore#7703)
            throw;
        } catch (jni::Exception& e) {
            // see below
            printd(5, "QoreJniClassMap::getQoreType() failed to load '%s'; using auto type\n", jname.c_str());
            ExceptionSink xsink;
            e.convert(&xsink);
            {
                QoreStringValueHelper err(xsink.getExceptionErr());
                QoreStringValueHelper desc(xsink.getExceptionDesc());
                reportClassLoadRelaxation(jname.c_str(), err->c_str(), desc->c_str());
            }
            xsink.clear();
            return autoTypeInfo;
        }
        // the or-nothing type of the class, or of its pending class type; a type in the no-create mode that cannot be
        // resolved is not used (see JniTypeNoCreateScope)
        class_type = tc.or_nothing_type ? tc.or_nothing_type : autoTypeInfo;
#else
        // find or create a class for the type; use the coordinated lookup so a type that refers back to
        // the class currently being created on this thread resolves to the in-progress partial instead
        // of re-entering creation (which would copy a half-built class)
        JniQoreClass* qc = findClassOrSelfPartial(*this, jname.c_str());
        if (!qc) {
            // try to find mapping in Program-specific class map, but not for a class of the global map, which must
            // never take a type from the map of a Program (qore#8887)
            if (jpc && !global_build) {
                assert(static_cast<QoreJniClassMapBase*>(jpc) != static_cast<QoreJniClassMapBase*>(this));
                qc = findClassOrSelfPartial(*jpc, jname.c_str());
            }

            if (!qc) {
                printd(LogLevel, "QoreJniClassMap::getQoreType() creating cname: '%s' jname: '%s'\n", cname.c_str(),
                    jname.c_str());
                try {
                    bool base;
                    // a class of the global map loads its types with the builtin class loader only (see
                    // getTypeClass())
                    SimpleRefHolder<Class> cls(global_build ? loadBuiltinClass(env, jname.c_str(), base, jpc)
                        : loadClass(env, jname.c_str(), base, jpc));
                    qc = findCreateQoreClass(env, cname, jname.c_str(), cls.release(), base, pgm);
                    assert(qc);
                } catch (JniClassCreationCycleException&) {
                    // the creation of the class fails: its type must not depend on the order in which threads ran
                    // (qore#8135)
                    throw;
                } catch (jni::Exception& e) {
                    // A type that appears only in a signature and cannot be loaded must not make the
                    // class being built unimportable: Java itself loads and uses such a class as long as
                    // the members mentioning the missing type are not called, and optional dependencies
                    // are common.  The type is therefore relaxed to "auto" and class creation continues.
                    //
                    // This is one of the few places where an exception is deliberately not propagated, so
                    // it is always reported: relaxing the type changes the class signature, which means a
                    // class built here does not compare equal to the same Java class built where the
                    // dependency did resolve, and objects of one will not satisfy declared types of the
                    // other.  Reported once per class so a missing optional JAR cannot flood the output.
                    printd(5, "QoreJniClassMap::getQoreType() failed to load '%s'; using auto type\n",
                        jname.c_str());
                    ExceptionSink xsink;
                    e.convert(&xsink);
                    {
                        QoreStringValueHelper err(xsink.getExceptionErr());
                        QoreStringValueHelper desc(xsink.getExceptionDesc());
                        reportClassLoadRelaxation(jname.c_str(), err->c_str(), desc->c_str());
                    }
                    xsink.clear();
                    return autoTypeInfo;
                }
            }
        }
        class_type = qc->getOrNothingTypeInfo();
#endif
    }
    assert(class_type);

    // Java lists and maps
    if (const QoreTypeInfo* ti = jni_get_collection_type(env, cls, class_type, altType, use, member)) {
        return ti;
    }

    // find static mapping
    jtmap_t::const_iterator i = jtmap.find(tname.c_str());
    if (i != jtmap.end()) {
        if (use == JavaTypeUse::Param) {
            if (!strcmp(tname.c_str(), "java.lang.Character")) {
                // an integer is not converted to a Character parameter, as Java does not convert an int to a
                // Character, so that a call selects the variant Java would select
                return class_type;
            }
            // a parameter takes the Java object as well, with an alternative variant
            altType = class_type;
        }
        return i->second;
    }

    // a static mapping of a parent class (see jni_find_jtmap_ancestor_type())
    if (const QoreTypeInfo* ti = jni_find_jtmap_ancestor_type(env, cls, tname.c_str(), jtmap)) {
        if (use == JavaTypeUse::Param) {
            altType = class_type;
        }
        return ti;
    }

    // a value of a class that the classes of converted values implement or extend (ex: Number, CharSequence,
    // Comparable) is converted to a Qore value that is not an object of the class when it is a converted value (ex: a
    // String returned for a CharSequence is a Qore string)
    if (use == JavaTypeUse::Value) {
        if (jni_may_be_converted_value(env, cls)) {
            return autoTypeInfo;
        }
    } else if (const QoreTypeInfo* ti = jni_get_converted_param_type(env, cls, class_type)) {
        // a parameter of a class that the classes of converted values implement or extend takes the Qore values
        // converted to them (ex: a string for a CharSequence) as well as an object of the class
        return ti;
    }

    return class_type;
}

bool QoreJniClassMap::getOwnKeyClassType(Env& env, jclass cls, const char* cname, const char* jname,
        QoreProgram* pgm, JniExternalProgramData* jpc, const QoreTypeInfo*& class_type) {
    {
        JniClassMapLocker al;
        // before the maps are searched (qore#7985)
        checkUsable(jname);
        std::string key = getClassKey(env, *jpc, jname, cls);
        if (key == jname) {
            return false;
        }
        if (JniQoreClass* qc = jpc->findInternal(key.c_str())) {
            class_type = qc->getOrNothingTypeInfo();
            return true;
        }
        in_progress_class_map_t::const_iterator i = jpc->jcmap_inprogress.find(key);
        if (i != jpc->jcmap_inprogress.end()) {
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
            if (i->second == jni_current_class_build) {
                // the class's own type; the class is complete when it is published
                class_type = i->second->partial->getOrNothingTypeInfo();
                return true;
            }
#else
            if (i->second->tid == q_gettid()) {
                // the class's own type, or that of a class that refers back to it while it is built
                class_type = i->second->partial->getOrNothingTypeInfo();
                return true;
            }
#endif
        }
    }
    // a class of the base class loaders is a global class, which is found by its name
    if (isBaseClass(env, cls)) {
        return false;
    }
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
    if (jni_type_no_create) {
        // no type of a Qore method can name the class (see JniTypeNoCreateScope)
        jni_type_no_match = true;
        class_type = autoTypeInfo;
        return true;
    }
    if (jni_build_state.depth) {
        // a class is built on the thread: the class is not created here, as it could wait for another class, and the
        // pending class types are for the classes found by their names; the type is relaxed
        class_type = autoTypeInfo;
        return true;
    }
#endif
    // the class is created now
    QoreString name(cname);
    LocalReference<jclass> jc(static_cast<jclass>(env.newLocalRef(cls)));
    JniQoreClass* qc = findCreateQoreClassInProgram(name, jname, new Class(jc), pgm);
    assert(qc);
    class_type = qc->getOrNothingTypeInfo();
    return true;
}

void QoreJniClassMap::doMethodsIntern(JniQoreClass& qc, jni::Class* jc, QoreProgram* pgm, Env& env,
        jobjectArray mArray, const JniAccessTarget& access_target, MethodOrigin origin) {
    bool abstract_class = jc->getModifiers() & JVM_ACC_ABSTRACT;

    std::vector<std::unique_ptr<JniMethodEntry>> entries;
    for (jsize i = 0, e = env.getArrayLength(mArray); i < e; ++i) {
        // get Method object
        LocalReference<jobject> m = env.getObjectArrayElement(mArray, i);

        std::unique_ptr<JniMethodEntry> entry(new JniMethodEntry(new BaseMethod(m, jc)));
        BaseMethod* meth = entry->meth;

        QoreString mname;
        meth->getName(mname);

        // Skip synthetic methods that are not bridge methods; bridge methods are typically
        // also marked synthetic but are needed to satisfy interface contracts (e.g.
        // Float.compareTo(Object) implementing Comparable.compareTo); a bridge method is added only for a %Qore
        // signature that no other method has (see jni_choose_variant())
        if (meth->isSynthetic() && !meth->isBridge()) {
            printd(LogLevel, "+ skipping synthetic method %s.%s()\n", qc.getName(), mname.c_str());
            continue;
        }

        // a private method of a Java superclass is not inherited, nor a method with package access of a superclass
        // in another package (see doIntermediateMethods())
        if ((origin != MethodOrigin::Own && meth->isPrivate())
            || (origin == MethodOrigin::SuperOtherPackage && meth->isPackageAccess())) {
            printd(LogLevel, "+ skipping method %s.%s() of a superclass, which is not inherited\n", qc.getName(),
                mname.c_str());
            continue;
        }

        // Skip Kotlin default parameter method variants (e.g., "methodName$default")
        if (mname.find("$default") != -1) {
            printd(LogLevel, "+ skipping Kotlin default param method %s.%s()\n", qc.getName(), mname.c_str());
            continue;
        }

        // the name of the Qore method would be cut at a NUL character, which the JVM allows in a method name
        // (qore#6738)
        jni_check_name(mname.c_str(), mname.size(), "Java method name", "Java method names");

        printd(LogLevel, "+ adding %smethod %s.%s()\n", meth->isBridge() ? "bridge " : "", qc.getName(),
            mname.c_str());

        // get method's parameter types
        if (meth->getParamTypes(env, entry->params, entry->alt_params, *this, pgm)) {
            printd(LogLevel, "+ skipping %s.%s(); unsupported parameter type for variant %d\n", qc.getName(),
                mname.c_str(), i + 1);
            continue;
        }

        // get method's return type
        entry->return_type = meth->getReturnTypeInfo(*this, pgm);

        // a method with package access may not be callable (qore#8285)
        meth->initPackageAccess(env, access_target);

        if (!meth->isStatic() && (mname == "copy" || mname == "constructor" || mname == "destructor"
            || mname == "methodGate" || mname == "memberNotification" || mname == "memberGate")) {
            mname.prepend("java_");
        }
        entry->name = mname.c_str();
        QoreString sig;
        meth->getSignature(sig);
        entry->signature = sig.c_str();
        entries.push_back(std::move(entry));
    }
    jni_set_method_min_overload_arities(env, jc, entries);

    // the varargs methods added
    std::vector<JniLooseVariant> varargs_variants;
    bool qore_parent = jni_has_qore_parent(qc);
    for (const JniVariant& v : jni_get_variants(env, entries,
            [](const JniMethodEntry& e) { return (bool)e.meth->isStatic(); },
            // do not add additional abstract variants for alternate parameter types
            [abstract_class](const JniMethodEntry& e) { return !(abstract_class && e.meth->isAbstract()); })) {
        BaseMethod* meth = v.entry->meth;
        const char* mname = v.entry->name.c_str();
        const type_vec_t& params = v.getParams();
        // the variant taking Java objects for list and map arguments has only the flags that keep a call with partial
        // arguments from matching it, and the access flags of the method (qore#8285)
        int64 flags = v.alt ? meth->getVariantFlags(meth->getFullArity()) : meth->getFlags();
        // a varargs method of a class that is not abstract implements every abstract variant of its name that the
        // class inherits, as Java requires; the array is declared as a list, while an abstract method declares it as
        // a soft list (see QoreJniClassMap::JavaTypeUse), so the signatures differ; not for a class with a %Qore
        // parent, whose abstract variants Java does not know
        if (meth->isVarargs() && !abstract_class && !meth->isStatic() && !qore_parent) {
            flags |= QCF_ABSTRACT_OVERRIDE_ALL;
        }
        const QoreTypeInfo* element_type = meth->isVarargs() ? meth->getVarargsElementTypeInfo(*this, pgm) : nullptr;
        v.entry->prepareUse(jc);

        if (meth->isStatic()) {
            // check for duplicate signature
            const QoreMethod* qm = qc.findLocalStaticMethod(mname);
            if (qm && qm->existsVariant(params)) {
                printd(LogLevel, "QoreJniClassMap::doMethods() skipping already-created static variant %s::%s()\n",
                    qc.getName(), mname);
                continue;
            }
            qc.addStaticMethod((void*)meth, mname, (q_external_static_method_t)exec_java_static_method,
                meth->getAccess(), flags, QDOM_UNCONTROLLED_API, v.entry->return_type, params,
                jni_get_variant_default_args(meth, params, element_type));
        } else {
            // check for duplicate signature
            const QoreMethod* qm = qc.findLocalMethod(mname);
            if (qm && qm->existsVariant(params)) {
                printd(LogLevel, "QoreJniClassMap::doMethods() skipping already-created variant %s::%s()\n",
                    qc.getName(), mname);
                continue;
            }

            if (abstract_class && meth->isAbstract()) {
                // an abstract variant has no Java member to check (qore#8285): it never has QCF_CONDITIONAL_ACCESS,
                // which would make the variant search of the name in every subclass depend on the check
                qc.addAbstractMethod(mname, meth->getAccess(), flags & ~(int64)QORE_JNI_CONDITIONAL_ACCESS_FLAG,
                    v.entry->return_type, params);
            } else {
                qc.addMethod((void*)meth, mname, (q_external_method_t)exec_java_method, meth->getAccess(), flags,
                    QDOM_UNCONTROLLED_API, v.entry->return_type, params,
                    jni_get_variant_default_args(meth, params, element_type));
            }
        }
        v.entry->setUsed(jc);
        if (meth->isVarargs()) {
            JniLooseVariant lv{meth, mname, params, element_type, v.entry->return_type};
            lv.abstract_method = abstract_class && meth->isAbstract();
            varargs_variants.push_back(std::move(lv));
        }
    }

    // the variants taking the variable arguments as separate arguments; the entries owning the names are alive
    // the methods (name, static, parameter types) for which no inherited Java method with fixed parameters was found
    // while adding the variants of this class, so that its Java methods are not listed again for them
    std::vector<std::tuple<std::string, bool, type_vec_t>> no_fixed_arity;
    jni_add_loose_varargs_variants(varargs_variants,
        [this, &qc, jc, pgm, &no_fixed_arity, access_target](const JniLooseVariant& lv, const type_vec_t& params) {
            bool is_static = lv.meth->isStatic();
            const QoreMethod* qm = is_static ? qc.findLocalStaticMethod(lv.name) : qc.findLocalMethod(lv.name);
            if (qm && qm->existsVariant(params)) {
                return true;
            }
            JniParentVariants pv;
            jni_get_parent_variants(qc, lv.name, is_static, params, pv);
            // a variant of a parent class for a Java method with fixed parameters is called for its number of
            // arguments, as in Java, also when an ancestor declares the method as abstract; other variants (ex:
            // of a varargs method) are not
            if (pv.concrete) {
                bool known = false;
                for (const auto& i : no_fixed_arity) {
                    if (std::get<0>(i) == lv.name && std::get<1>(i) == is_static
                        && jni_same_param_types(std::get<2>(i), params)) {
                        known = true;
                        break;
                    }
                }
                if (!known) {
                    if (addInheritedFixedArityVariant(qc, jc, lv.name, is_static, params, pgm,
                            lv.meth->getPartialArgsFlags(params.size()), access_target)) {
                        return true;
                    }
                    no_fixed_arity.emplace_back(lv.name, is_static, params);
                }
            }
            // an abstract variant of a parent with the parameter types (ex: I1.m(String) for I2.m(String...)) must
            // not be implemented by the variant for separate arguments
            return pv.abstract;
        },
        [&qc](const JniLooseVariant& lv, const type_vec_t& params, int64 flags) {
            // the variant of an abstract method calls the Java method of the object, as a concrete variant
            if (lv.meth->isStatic()) {
                qc.addStaticMethod((void*)lv.meth, lv.name, (q_external_static_method_t)exec_java_static_method,
                    lv.meth->getAccess(), flags, QDOM_UNCONTROLLED_API, lv.return_type, params);
            } else {
                qc.addMethod((void*)lv.meth, lv.name, (q_external_method_t)exec_java_method, lv.meth->getAccess(),
                    flags, QDOM_UNCONTROLLED_API, lv.return_type, params);
            }
        });
}

bool QoreJniClassMap::addInheritedFixedArityVariant(JniQoreClass& qc, jni::Class* jc, const char* name,
        bool is_static, const type_vec_t& params, QoreProgram* pgm, int64 partial_flags,
        const JniAccessTarget& access_target) {
    // find the public Java methods with fixed parameters that have the parameter types; Class.getMethods() returns
    // the inherited public methods as well
    std::vector<std::unique_ptr<JniMethodEntry>> entries;
    std::vector<JniVariant> group;
    Env env;
#ifdef DEBUG
    // a test fail point: listing the inherited methods fails with a Java exception (qore#7985)
    if (dbg_jni_fail_at(DbgJniFailPoint::InheritedMethods)) {
        jni_throw_runtime_exception(*env, "DBG-JNI-FAIL-POINT: inherited-methods");
        throw JavaException();
    }
#endif
    // an error listing the inherited methods (ex: a NoClassDefFoundError for a type of an inherited method) makes the
    // build fail: the variants cannot be chosen as Java chooses the methods (qore#7985)
    LocalReference<jobjectArray> methods = env.callObjectMethod(jc->getJavaObject(), Globals::methodClassGetMethods,
        nullptr).as<jobjectArray>();
    for (jsize i = 0, e = methods ? env.getArrayLength(methods) : 0; i < e; ++i) {
        LocalReference<jobject> m = env.getObjectArrayElement(methods, i);
        // check the name before creating the method
        {
            LocalReference<jstring> jmname = env.callObjectMethod(m, Globals::methodMethodGetName,
                nullptr).as<jstring>();
            Env::GetStringUtfChars mn(env, jmname);
            // a name with a NUL character is not the name, which cannot have one (qore#6738)
            if (mn.hasNul()) {
                continue;
            }
            QoreString mname(mn.c_str());
            // see doMethodsIntern()
            if (!is_static && (mname == "copy" || mname == "constructor" || mname == "destructor"
                || mname == "methodGate" || mname == "memberNotification" || mname == "memberGate")) {
                mname.prepend("java_");
            }
            if (strcmp(mname.c_str(), name)) {
                continue;
            }
        }
        std::unique_ptr<JniMethodEntry> entry(new JniMethodEntry(new BaseMethod(m, jc)));
        BaseMethod* meth = entry->meth;
        // bridge methods are synthetic, and the method they bridge to is preferred
        if ((bool)meth->isStatic() != is_static || meth->isAbstract() || meth->isVarargs() || meth->isPrivate()
            || meth->isSynthetic() || meth->getAccess() != Public) {
            continue;
        }
        if (meth->getParamTypes(env, entry->params, entry->alt_params, *this, pgm)) {
            continue;
        }
        bool alt = false;
        if (!jni_same_param_types(entry->params, params)) {
            if (entry->alt_params.empty() || !jni_same_param_types(entry->alt_params, params)) {
                continue;
            }
            alt = true;
        }
        entry->name = name;
        entry->return_type = meth->getReturnTypeInfo(*this, pgm);
        QoreString sig;
        meth->getSignature(sig);
        entry->signature = sig.c_str();
        group.push_back(JniVariant{entry.get(), alt});
        entries.push_back(std::move(entry));
    }
    if (group.empty()) {
        // the parent's variant is not one of a public Java method with fixed parameters
        return false;
    }

    // the method is chosen as for the methods of a class with the same %Qore signature
    const JniVariant& v = group.size() == 1 ? group[0] : group[jni_choose_variant(env, group)];
    BaseMethod* meth = v.entry->meth;
    // Class.getMethods() returns only public methods, which are always callable; the access of the method is set as
    // for every other method, so that its variant has its access flags (qore#8285)
    meth->initPackageAccess(env, access_target);
    printd(LogLevel, "QoreJniClassMap::addInheritedFixedArityVariant() adding inherited variant %s::%s()\n",
        qc.getName(), name);
    // the variant takes the place of a variant taking the variable arguments as separate arguments, and has its flags
    // that keep a call with partial arguments from matching it; the variant taking Java objects for list and map
    // arguments has only those and the access flags of the method
    int64 flags = (v.alt ? meth->getAccessFlags() : meth->getFlags()) | partial_flags;
    v.entry->prepareUse(jc);
    if (is_static) {
        qc.addStaticMethod((void*)meth, name, (q_external_static_method_t)exec_java_static_method,
            meth->getAccess(), flags, QDOM_UNCONTROLLED_API, v.entry->return_type, params);
    } else {
        qc.addMethod((void*)meth, name, (q_external_method_t)exec_java_method, meth->getAccess(), flags,
            QDOM_UNCONTROLLED_API, v.entry->return_type, params);
    }
    // the Java class keeps the method
    v.entry->setUsed(jc);
    return true;
}

void QoreJniClassMap::doMethods(JniQoreClass& qc, jni::Class* jc, QoreProgram* pgm,
        const JniAccessTarget& access_target) {
    Env env;

    LocalReference<jobjectArray> mArray = jc->getDeclaredMethods();
    doMethodsIntern(qc, jc, pgm, env, mArray, access_target);

    // the methods of the Java superclasses between the class and the generated class that it extends through them
    // (qore#8753)
    doIntermediateMethods(qc, jc, pgm, env, access_target);

    // a class has the variants of the default methods that it inherits from its interfaces and that implement an
    // abstract declaration of a supertype (qore#7702): a variant is found in the parent classes in the order they are
    // declared, depth first, so the abstract declaration (ex: of an interface that the superclass implements) could
    // be found before the default method of another interface, making the class abstract; not for a class with a
    // Qore parent class, whose abstract variants are not known to Java
    if (!jni_has_qore_parent(qc)) {
        doInheritedDefaultMethods(qc, jc, pgm, env, access_target);
    }
}

//! Returns the package name of a Java class
static std::string jni_get_package_name(Env& env, jclass cls) {
    LocalReference<jstring> pkg = env.callObjectMethod(cls, Globals::methodClassGetPackageName,
        nullptr).as<jstring>();
    if (!pkg) {
        return std::string();
    }
    Env::GetStringUtfChars chars(env, pkg);
    return std::string(chars.c_str(), chars.size());
}

void QoreJniClassMap::doIntermediateMethods(JniQoreClass& qc, Class* jc, QoreProgram* pgm, Env& env,
        const JniAccessTarget& access_target) {
    LocalReference<jclass> parent = env.callObjectMethod(jc->getJavaObject(), Globals::methodClassGetSuperClass,
        nullptr).as<jclass>();
    if (!parent) {
        return;
    }
    std::vector<LocalReference<jclass>> intermediates;
    if (!jni_find_indirect_qore_base(env, parent, &intermediates)) {
        return;
    }
    std::string pkg = jni_get_package_name(env, jc->getJavaObject());
    // a nearer class's variants are added first
    for (const LocalReference<jclass>& t : intermediates) {
        printd(LogLevel, "QoreJniClassMap::doIntermediateMethods() %s: adding the methods of a Java superclass\n",
            qc.getName());
        LocalReference<jobjectArray> mArray = env.callObjectMethod(t, Globals::methodClassGetDeclaredMethods,
            nullptr).as<jobjectArray>();
        doMethodsIntern(qc, jc, pgm, env, mArray, access_target, jni_get_package_name(env, t) == pkg
            ? MethodOrigin::SuperSamePackage : MethodOrigin::SuperOtherPackage);
    }
}

void QoreJniClassMap::doInheritedDefaultMethods(JniQoreClass& qc, jni::Class* jc, QoreProgram* pgm, Env& env,
        const JniAccessTarget& access_target) {
    jvalue jarg;
    jarg.l = jc->getJavaObject();
    LocalReference<jobjectArray> dArray = env.callStaticObjectMethod(Globals::classJavaCollectionTypes,
        Globals::methodJavaCollectionTypesGetAbstractImplementingDefaults, &jarg).as<jobjectArray>();
    if (!dArray) {
        return;
    }
    printd(LogLevel, "QoreJniClassMap::doInheritedDefaultMethods() %s: %d inherited default method(s)\n",
        qc.getName(), (int)env.getArrayLength(dArray));
    // the variants are added as for the methods of the class; a variant that the class already has is not added
    doMethodsIntern(qc, jc, pgm, env, dArray, access_target);
}

static int qore_jni_get_acc_visibility(ClassAccess access) {
    switch (access) {
        case Internal: return ACC_PRIVATE;
        case Private: return ACC_PROTECTED;
        default:
            break;
    }
    return ACC_PUBLIC;
}

//! Returns the Java class of a Qore class created for a Java class, or no value if the class is not one
/** The class is loaded with the class loader, which finds it through its parent loaders; it must not be generated from
    the Qore class, as is done for classes defined in Qore
*/
static LocalReference<jclass> jni_get_java_class_for_jni_class(Env& env, jobject class_loader, const QoreClass& qc) {
    const JniQoreClass* jqc = dynamic_cast<const JniQoreClass*>(&qc);
    if (!jqc || jqc->getJavaBinaryName().empty()) {
        return LocalReference<jclass>();
    }
    LocalReference<jstring> jname = env.newString(jqc->getJavaBinaryName().c_str());
    jvalue jarg;
    jarg.l = jname;
    return env.callObjectMethod(class_loader, Globals::methodClassLoaderLoadClass, &jarg).as<jclass>();
}

static LocalReference<jobject> get_type_def_from_class(Env& env, jclass jcls) {
    //printd(5, "get_type_def_from_class() jcls: %p\n", jcls);
    jvalue arg;
    arg.l = jcls;
    return env.callStaticObjectMethod(Globals::classJavaClassBuilder,
        Globals::methodJavaClassBuilderGetTypeDescriptionCls, &arg);
}

static LocalReference<jobject> get_reference_type_def_from_base_type(Env& env, qore_type_t t) {
    switch (t) {
        case NT_INT: {
            LocalReference<jclass> jtype = env.findClass("java/lang/Long");
            return get_type_def_from_class(env, static_cast<jclass>(jtype));
        }
        case NT_FLOAT: {
            LocalReference<jclass> jtype = env.findClass("java/lang/Double");
            return get_type_def_from_class(env, static_cast<jclass>(jtype));
        }
        case NT_BOOLEAN: {
            LocalReference<jclass> jtype = env.findClass("java/lang/Boolean");
            return get_type_def_from_class(env, static_cast<jclass>(jtype));
        }
        case NT_NOTHING:
        case NT_NULL:
            return get_type_def_from_class(env, Globals::classObject);
        default:
            break;
    }

    LocalReference<jclass> jtype(QoreJniClassMap::getPrimitiveType(t));
    return get_type_def_from_class(env, static_cast<jclass>(jtype));
}

#ifdef QORE_JNI_HAVE_GENERIC_CLASS_TYPES
static const char* get_type_param_name_for_context(const QoreTypeInfo* ti, const QoreClass* generic_context) {
    if (!generic_context || !qore_type_is_type_parameter(ti)) {
        return nullptr;
    }

    const QoreClass* owner = qore_type_get_type_parameter_owner_class(ti);
    if (!owner) {
        return nullptr;
    }

    const char* name = qore_type_get_type_parameter_name(ti);
    if (!name || !name[0]) {
        return nullptr;
    }

    if (owner == generic_context) {
        return name;
    }

    if (strcmp(owner->getPath(), generic_context->getPath())) {
        return nullptr;
    }

    size_t index = qore_type_get_type_parameter_index(ti);
    if (index == static_cast<size_t>(-1) || index >= generic_context->getTypeParameterCount()) {
        return nullptr;
    }

    const char* context_name = generic_context->getTypeParameterName(index);
    if (!context_name || strcmp(name, context_name)) {
        return nullptr;
    }

    return context_name;
}

static LocalReference<jobject> get_type_variable_def(Env& env, const char* name) {
    jvalue arg;
    LocalReference<jstring> jname = env.newString(name);
    arg.l = jname;
    return env.callStaticObjectMethod(Globals::classJavaClassBuilder,
        Globals::methodJavaClassBuilderGetTypeVariable, &arg);
}

static LocalReference<jobject> get_java_type_param_list(Env& env, const QoreClass& qcls) {
    size_t count = qcls.getTypeParameterCount();
    if (!count) {
        return nullptr;
    }

    LocalReference<jobject> rv = env.newObject(Globals::classArrayList, Globals::ctorArrayList, nullptr);
    for (size_t i = 0; i < count; ++i) {
        const char* param = qcls.getTypeParameterName(i);
        if (!param || !param[0]) {
            continue;
        }

        jvalue arg;
        LocalReference<jstring> jparam = env.newString(param);
        arg.l = jparam;
        env.callBooleanMethod(rv, Globals::methodArrayListAdd, &arg);
    }

    return rv;
}
#endif

// Only declared fields identify generated classes: a user Java subclass must
// get its own Qore wrapper, rather than inheriting the parent's class identity.
// Legacy pointer fields are deliberately never dereferenced.
std::unique_ptr<GeneratedBindingLease> JniExternalProgramData::tryGetQoreClass(Env& env, jclass jcls) {
    try {
        jvalue arg;
        arg.l = Globals::javaQoreClassField;
        LocalReference<jobject> field = env.callObjectMethod(jcls, Globals::methodClassGetDeclaredField, &arg);
        // the field of a generated class is static and final: a value that can change after the Qore class of a
        // Java subclass was made from it would no longer describe that class
        constexpr jint StaticFinal = 0x0008 | 0x0010;  // java.lang.reflect.Modifier.STATIC | FINAL
        if ((env.callIntMethod(field, Globals::methodFieldGetModifiers, nullptr) & StaticFinal) != StaticFinal) {
            return nullptr;
        }
        arg.l = nullptr;
        jlong handle = env.callLongMethod(field, Globals::methodFieldGetLong, &arg);
        return std::make_unique<GeneratedBindingLease>(handle, GeneratedBindingKind::Class);
    } catch (jni::Exception& e) {
        e.ignore();
    } catch (const std::runtime_error&) {
        // A missing or expired binding has no usable native class identity.
    }
    return nullptr;
}

void JniExternalProgramData::clearCompilationCache() {
    // never waits for codeGenLock (see the header): a recursive lock that this thread holds is acquired again
    if (!codeGenLock.trylock()) {
        q2jmap.clear();
        codeGenLock.unlock();
        return;
    }
    // another thread holds it: it clears the cache when it releases its outermost hold; if it released it before it
    // could see the request, the lock is taken now, by this thread or by another holder, which clears the cache
    clearPending.store(true, std::memory_order_release);
    if (!codeGenLock.trylock()) {
        if (clearPending.exchange(false, std::memory_order_acq_rel)) {
            q2jmap.clear();
        }
        codeGenLock.unlock();
    }
}

#ifdef DEBUG
size_t JniExternalProgramData::getCompilationCacheSizeForTest() {
    CodeGenLocker al(*this);
    return q2jmap.size();
}
#endif

void JniExternalProgramData::saveClass(const QoreClass& qc, LocalReference<jclass> jcls) {
    // the key of the cache is the signature hash of the class, which is set when the class is published: a class
    // created by initIntern() is saved once it is published (qore#8111)
    assert(qc.getNamespace());
    // a test fail point: the entry cannot be allocated (qore#8872)
    DBG_JNI_ALLOC_FAIL_POINT(ClassSave);
    CodeGenLocker al(*this);

    std::string cls_hash = get_class_hash(qc);
    q2jmap_t::iterator i = q2jmap.lower_bound(cls_hash);
    if (i == q2jmap.end() || i->first != cls_hash) {
        q2jmap.insert(i, q2jmap_t::value_type(cls_hash, jcls.makeGlobal()));
    }
}

jclass JniExternalProgramData::findJavaClass(const QoreClass& qc) {
    std::string cls_hash = get_class_hash(qc);
    q2jmap_t::iterator i = q2jmap.find(cls_hash);
    return i == q2jmap.end() ? nullptr : (jclass)i->second;
}

jobject JniExternalProgramData::getJavaParamList(Env& env, jobject class_loader, const QoreExternalVariant& v,
        unsigned& len, bool do_varargs, bool is_abstract, const QoreClass* generic_context) {
    const type_vec_t& params = v.getParamTypeList();
    len = params.size();
    if (params.empty() && !do_varargs) {
        return nullptr;
    }
    assert(len || (do_varargs && (v.getCodeFlags() & QCF_USES_EXTRA_ARGS)));

    printd(5, "JniExternalProgramData::getJavaParamList() %s %d param(s)\n", v.getSignatureText(),
        (int)params.size());

    // create parameter list
    LocalReference<jobject> plist = env.newObject(Globals::classArrayList, Globals::ctorArrayList, nullptr);

    for (const QoreTypeInfo* i : params) {
        LocalReference<jobject> ptype = getJavaTypeDefinition(env, class_loader, i, true, generic_context);
        printd(5, "%s: adding %s -> %p\n", v.getSignatureText(), type_get_name(i), static_cast<jobject>(ptype));

        jvalue jarg;
        jarg.l = ptype;
        env.callBooleanMethod(plist, Globals::methodArrayListAdd, &jarg);
    }
    if (do_varargs) {
        assert((v.getCodeFlags() & QCF_USES_EXTRA_ARGS));
        // add Object... as the final parameter
        jvalue jarg;
        LocalReference<jobject> jtype(get_type_def_from_class(env, (jclass)Globals::arrayClassObject));
        jarg.l = jtype;
        env.callBooleanMethod(plist, Globals::methodArrayListAdd, &jarg);
    }

    return plist.release();
}

static void shorten_params(Env& env, LocalReference<jobject>& params, unsigned len) {
    jvalue jarg;
    jarg.i = (int)len;
    env.callObjectMethod(params, Globals::methodArrayListRemove, &jarg);
}

static bool check_optional_last_param(Env& env, const QoreExternalVariant& v, LocalReference<jobject>& params,
        unsigned& len) {
    --len;
    const type_vec_t& qore_params = v.getParamTypeList();
    assert(qore_params.size() > len);
    // if the type accepts NOTHING, then it's optional
    if (qore_type_is_assignable_from(qore_params[len], QoreValue())) {
        shorten_params(env, params, len);
        return true;
    }

    // auto type is effectively optional for Java overloads
    if (qore_type_equal(qore_params[len], autoTypeInfo)) {
        shorten_params(env, params, len);
        return true;
    }

    const arg_vec_t& def_args = v.getDefaultArgList();
    if (def_args.size() > len && def_args[len]) {
        shorten_params(env, params, len);
        return true;
    }
    return false;
}

QoreJavaParamHelper::QoreJavaParamHelper(Env& env, const char* mname, jclass parent_class,
        const QoreClass* qore_parent)
        : env(env), mname(mname),
        parent_class(parent_class), qore_parent(qore_parent),
        plist(env.newObject(Globals::classArrayList, Globals::ctorArrayList, nullptr)) {
}

void QoreJavaParamHelper::add(LocalReference<jobject>& params) {
    jvalue jarg;
    LocalReference<jobject> params_copy;
    if (params) {
        // first we need to clone the object
        params_copy = env.callObjectMethod(params, Globals::methodObjectClone, nullptr);
        jarg.l = params_copy;
    } else {
        jarg.l = nullptr;
    }
    env.callBooleanMethod(plist, Globals::methodArrayListAdd, &jarg);
}

int QoreJavaParamHelper::checkVariant(LocalReference<jobject>& params, qore_method_type_t method_type) {
    int list_size = env.callIntMethod(plist, Globals::methodArrayListSize, nullptr);

    // get size of param list
    int plen = params ? env.callIntMethod(params, Globals::methodArrayListSize, nullptr) : 0;

    for (int i = 0; i < list_size; ++i) {
        // get list element
        jvalue jarg;
        jarg.i = i;
        LocalReference<jobject> params0 = env.callObjectMethod(plist, Globals::methodArrayListGet, &jarg);

        // get size of p0
        int plen0 = params0 ? env.callIntMethod(params0, Globals::methodArrayListSize, nullptr) : 0;

        // skip comparisons if the sizes are different
        if (plen != plen0) {
            printd(5, "QoreJavaParamHelper::checkVariant() IGNORING variant with plen0: %d (plen: %d " \
                "list_size: %d)\n", plen0, plen, list_size);
            continue;
        }
        printd(5, "QoreJavaParamHelper::checkVariant() CHECKING plen: %d plen0: %d (list_size: %d)\n", plen, plen0,
            list_size);

        bool match = true;
        // compare each parameter type in order
        for (int j = 0; j < plen; ++j) {
            jarg.i = j;
            LocalReference<jobject> e = env.callObjectMethod(params, Globals::methodArrayListGet, &jarg);
            LocalReference<jobject> e0 = env.callObjectMethod(params0, Globals::methodArrayListGet, &jarg);

            jarg.l = e0;
            bool equal = env.callBooleanMethod(e, Globals::methodObjectEquals, &jarg);

            /*
            // XXX DEBUG: FIXME add TypeDescription.getCanonicalName()
            LocalReference<jstring> eName = env.callObjectMethod(e, Globals::methodTypeDescriptionGetCanonicalName,
                nullptr).as<jstring>();
            LocalReference<jstring> eName0 = env.callObjectMethod(e0, Globals::methodTypeDescriptionGetCanonicalName,
                nullptr).as<jstring>();
            Env::GetStringUtfChars c(env, eName);
            Env::GetStringUtfChars c0(env, eName0);
            printd(5, "QoreJavaParamHelper::checkVariant() %s == %s (%s)\n", c.c_str(), c0.c_str(),
                equal ? "true" : "false");
            */

            if (!equal) {
                match = false;
                break;
            }
        }
        if (match) {
            printd(5, "QoreJavaParamHelper::checkVariant() SKIPPING method with plen: %d (list_size: %d)\n", plen,
                list_size);
            return -1;
        }
    }

    // if there are no matches in the list, then check base class methods of the opposite type.
    // we cannot skip this check when qore_parent is non-null: even when we inherit from another
    // Qore class, the parent's bytecode is loaded into the JVM, and the JVM rejects same-name +
    // same-descriptor pairs across the static / non-static boundary in the same class file
    // (e.g. child declaring a static method that collides with an inherited instance method).
    if (mname) {
        try {
            // check for a conflict in a base class with a method of the opposite type
            jvalue jargs[4];
            jargs[0].l = parent_class;
            LocalReference<jstring> jname = env.newString(mname);
            jargs[1].l = jname;
            jargs[2].l = params;
            jargs[3].z = method_type == QMT_NORMAL;
            jboolean conflict = env.callStaticBooleanMethod(Globals::classJavaClassBuilder,
                Globals::methodJavaClassBuilderFindBaseClassMethodConflict, &jargs[0]);

            if (conflict) {
                printd(5, "QoreJavaParamHelper::checkVariant() SKIPPING method '%s' with matching base method; " \
                    "plen %d (list_size: %d)\n", mname, plen, list_size);
                return -1;
            }

            /*
            // convert ArrayList to array

            jvalue jargs[2];
            LocalReference<jstring> jname = env.newString(mname);
            jargs[0].l = jname;
            LocalReference<jobject> param_types = env.callObjectMethod(params, Globals::methodArrayListToArray, nullptr);
            jargs[1].l = param_types;
            LocalReference<jobject> method = env.callObjectMethod(parent_class, Globals::methodClassGetMethod, &jargs[0]);

            int mods = env.callIntMethod(method, Globals::methodMethodGetModifiers, nullptr);
            if ((method_type == QMT_NORMAL && (mods & JVM_ACC_STATIC))
                || (method_type == QMT_STATIC && !(mods & JVM_ACC_STATIC))) {
                printd(5, "QoreJavaParamHelper::checkVariant() SKIPPING method with matching base method; " \
                    "plen %d (list_size: %d)\n", plen, list_size);
                return -1;
            }
            */
        } catch (JavaException& e) {
            e.ignore();
        }
    }

    return 0;
}

LocalReference<jobject> QoreJavaParamHelper::findOverriddenMethod(const char* name,
        const QoreExternalMethodVariant& v, QoreProgram* pgm, jobject class_loader, const QoreClass& qcls) {
    // the Java classes and interfaces of the class's parents; the base class of the generated class is not searched,
    // as it is a jni class (ex: QoreJavaClassBase) or a class generated for a Qore parent class, whose methods are not
    // Java methods that a Qore method overrides
    std::vector<LocalReference<jclass>> loaded;
    std::vector<jclass> classes;
    {
        QoreParentClassIterator ci(qcls);
        while (ci.next()) {
            LocalReference<jclass> jcls = jni_get_java_class_for_jni_class(env, class_loader, ci.getParentClass());
            if (jcls) {
                classes.push_back(jcls);
                loaded.push_back(std::move(jcls));
            }
        }
    }

    const type_vec_t& vtypes = v.getParamTypeList();
    LocalReference<jstring> jname = env.newString(name);
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
    // the types are compared without creating a class, which could wait for another thread with codeGenLock held: a
    // class that is not created and has no pending class type cannot be named by a type of the Qore method (qore#7703)
    JniTypeNoCreateScope no_create;
    auto type_equal = [] (const QoreTypeInfo* a, const QoreTypeInfo* b) -> bool {
        return qjcm.typeEqual(a, b);
    };
#else
    auto type_equal = [] (const QoreTypeInfo* a, const QoreTypeInfo* b) -> bool {
        return qore_type_equal(a, b);
    };
#endif
    for (jclass jcls : classes) {
        jvalue jargs[3];
        jargs[0].l = jcls;
        jargs[1].l = jname;
        jargs[2].i = (jint)vtypes.size();
        LocalReference<jobjectArray> methods = env.callStaticObjectMethod(Globals::classJavaClassBuilder,
            Globals::methodJavaClassBuilderGetOverridableMethods, &jargs[0]).as<jobjectArray>();
        for (jsize i = 0, e = methods ? env.getArrayLength(methods) : 0; i < e; ++i) {
            LocalReference<jobject> jm = env.getObjectArrayElement(methods, i);
            LocalReference<jobjectArray> pclasses = env.callObjectMethod(jm, Globals::methodMethodGetParameterTypes,
                nullptr).as<jobjectArray>();
            bool varargs = env.callBooleanMethod(jm, Globals::methodMethodIsVarArgs, nullptr);
            // the variant must have the types of the variant converting Qore values, or of the variant taking Java
            // objects for list and map parameters
            bool primary = true;
            bool alt = true;
            for (size_t j = 0; j < vtypes.size() && (primary || alt); ++j) {
                LocalReference<jclass> pcls = env.getObjectArrayElement(pclasses, (jsize)j).as<jclass>();
                const QoreTypeInfo* alt_type = nullptr;
                // set if the type names a class that no type of the Qore method can name
                bool no_match = false;
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
                auto get_type = [&] (QoreJniClassMap::JavaTypeUse use, const QoreTypeInfo*& at, bool& nm) {
                    jni_type_no_match = false;
                    const QoreTypeInfo* rv = qjcm.getQoreType(pcls, at, pgm, use);
                    nm = jni_type_no_match;
                    return rv;
                };
#else
                auto get_type = [&] (QoreJniClassMap::JavaTypeUse use, const QoreTypeInfo*& at, bool& nm) {
                    nm = false;
                    return qjcm.getQoreType(pcls, at, pgm, use);
                };
#endif
                const QoreTypeInfo* ti = get_type(QoreJniClassMap::JavaTypeUse::Param, alt_type, no_match);
                // the array of variable arguments may also be declared as the module declares it: a list, or a soft
                // list as for an abstract method (see QoreJniClassMap::JavaTypeUse)
                if (varargs && j == vtypes.size() - 1 && (no_match || !type_equal(ti, vtypes[j]))) {
                    for (QoreJniClassMap::JavaTypeUse use : {QoreJniClassMap::JavaTypeUse::VarargsArrayParam,
                            QoreJniClassMap::JavaTypeUse::VarargsParam}) {
                        const QoreTypeInfo* va_alt_type = nullptr;
                        bool va_no_match;
                        const QoreTypeInfo* va_ti = get_type(use, va_alt_type, va_no_match);
                        if (!va_no_match && type_equal(va_ti, vtypes[j])) {
                            ti = vtypes[j];
                            no_match = false;
                            break;
                        }
                    }
                }
                if (no_match || !type_equal(ti, vtypes[j])) {
                    primary = false;
                }
                if (no_match || !type_equal(alt_type ? alt_type : ti, vtypes[j])) {
                    alt = false;
                }
            }
            if (primary || alt) {
                return jm;
            }
        }
    }
    return LocalReference<jobject>();
}

bool QoreJavaParamHelper::isFinalMethod(const char* name, LocalReference<jobject>& params) {
    if (!parent_class) {
        return false;
    }
    try {
        jvalue jargs[3];
        jargs[0].l = parent_class;
        LocalReference<jstring> jname = env.newString(name);
        jargs[1].l = jname;
        jargs[2].l = params;
        return env.callStaticBooleanMethod(Globals::classJavaClassBuilder,
            Globals::methodJavaClassBuilderIsFinalBaseClassMethod, &jargs[0]);
    } catch (JavaException& e) {
        e.ignore();
    }
    return false;
}

int JniExternalProgramData::addConstructorVariant(Env& env, jobject class_loader, const QoreClass& qcls,
        LocalReference<jobject>& bb, const QoreMethod& m, const QoreExternalMethodVariant& v, jclass parent_class,
        QoreJavaParamHelper& jph) {
    printd(5, "JniExternalProgramData::addConstructorVariant() adding Java constructor %s %s::constructor(%s) {}\n",
        v.getAccessString(), qcls.getName(), v.getSignatureText());

    bool varargs = v.getCodeFlags() & QCF_USES_EXTRA_ARGS ? true : false;

    // first get the params
    unsigned len;
    LocalReference<jobject> params = getJavaParamList(env, class_loader, v, len, varargs, false, &qcls);

    while (true) {
        if (!jph.checkVariant(params, QMT_CONSTRUCTOR)) {
            std::vector<jvalue> jargs(7);
            jargs[0].l = bb;
            jargs[1].l = parent_class;
            jargs[2].j = 0;
            jargs[3].j = 0;
            jargs[4].i = qore_jni_get_acc_visibility(v.getAccess());
            jargs[5].l = params;
            jargs[6].z = varargs;

            printd(5, "JniExternalProgramData::addConstructorVariant() %s %s::constructor(%s): adding (len: %d " \
                "params: %p)\n", v.getAccessString(), qcls.getName(), v.getSignatureText(), len, (jobject)params);
            bb = env.callStaticObjectMethod(Globals::classJavaClassBuilder,
                Globals::methodJavaClassBuilderAddConstructor, &jargs[0]);
            printd(5, "JniExternalProgramData::addConstructorVariant() bb: %p\n", (jobject)bb);

            // add to param list
            jph.add(params);
        } else {
            printd(5, "JniExternalProgramData::addConstructorVariant() %s %s::constructor(%s): " \
                "skipping duplicate variant (len: %d)\n",
                v.getAccessString(), qcls.getName(), v.getSignatureText(), len);
        }

        if (varargs) {
            varargs = false;
            params = getJavaParamList(env, class_loader, v, len, false, false, &qcls);
            continue;
        }

        if (!params || !len || !check_optional_last_param(env, v, params, len)) {
            break;
        }
    }

    return 0;
}

int JniExternalProgramData::addNormalMethodVariant(Env& env, jobject class_loader, const QoreClass& qcls,
        LocalReference<jobject>& bb, const QoreMethod& m, const QoreExternalMethodVariant& v,
        QoreJavaParamHelper& jph) {
    printd(5, "JniExternalProgramData::addNormalMethodVariant() adding Java normal method %s %s::%s(%s)\n",
        qore_type_get_name(v.getReturnTypeInfo()), qcls.getName(), m.getName(), v.getSignatureText());

    bool varargs = v.getCodeFlags() & QCF_USES_EXTRA_ARGS ? true : false;
    bool is_abstract = v.isAbstract();

    // first get the params
    unsigned len;
    LocalReference<jobject> params = getJavaParamList(env, class_loader, v, len, varargs, is_abstract, &qcls);

    QoreString jname;
    if (!strcmp(m.getName(), "getClass")) {
        jname = "getQoreClass";
    }

    // skip methods that would override final methods in parent classes (e.g., wait(), notify(),
    // notifyAll() from java.lang.Object)
    if (jname.empty() && jph.isFinalMethod(m.getName(), params)) {
        printd(5, "JniExternalProgramData::addNormalMethodVariant() %s %s::%s(%s): skipping final parent " \
            "method\n", qore_type_get_name(v.getReturnTypeInfo()), qcls.getName(), m.getName(),
            v.getSignatureText());
        return 0;
    }

    // a variant overriding a method of the Java parent class is added with the signature of the overridden method,
    // so that Java calls it: its Qore types do not give the Java classes (ex: a Qore list for java.util.ArrayList)
    if (!is_abstract && jname.empty()) {
        LocalReference<jobject> overridden = jph.findOverriddenMethod(m.getName(), v, getProgram(), class_loader,
            qcls);
        if (overridden) {
            // the overridden method's parameter types, to skip variants with the same Java parameters below
            LocalReference<jobjectArray> pclasses = env.callObjectMethod(overridden,
                Globals::methodMethodGetParameterTypes, nullptr).as<jobjectArray>();
            LocalReference<jobject> oparams = env.newObject(Globals::classArrayList, Globals::ctorArrayList, nullptr);
            for (jsize i = 0, e = env.getArrayLength(pclasses); i < e; ++i) {
                LocalReference<jclass> pcls = env.getObjectArrayElement(pclasses, i).as<jclass>();
                LocalReference<jobject> pdef = get_type_def_from_class(env, pcls);
                jvalue jarg;
                jarg.l = pdef;
                env.callBooleanMethod(oparams, Globals::methodArrayListAdd, &jarg);
            }
            if (!jph.checkVariant(oparams, QMT_NORMAL)) {
                auto binding = std::make_shared<GeneratedBinding>(getProgram(), GeneratedBindingKind::Method,
                    qcls.getProgram());
                binding->cls = &qcls;
                binding->method = &m;
                binding->variant = &v;
                std::vector<jvalue> jargs(5);
                jargs[0].l = bb;
                jargs[1].j = register_generated_binding(std::move(binding));
                jargs[2].j = 0;
                jargs[3].i = qore_jni_get_acc_visibility(v.getAccess());
                jargs[4].l = overridden;
                printd(5, "JniExternalProgramData::addNormalMethodVariant() %s::%s(%s): overriding the Java method\n",
                    qcls.getName(), m.getName(), v.getSignatureText());
                bb = env.callStaticObjectMethod(Globals::classJavaClassBuilder,
                    Globals::methodJavaClassBuilderAddOverridingMethod, &jargs[0]);
                jph.add(oparams);
            }
        }
    }

    while (true) {
        printd(5, "JniExternalProgramData::addNormalMethodVariant() adding Java normal method %s %s::%s(%s) " \
          "len: %d varargs: %d\n", qore_type_get_name(v.getReturnTypeInfo()), qcls.getName(), m.getName(),
          v.getSignatureText(), len, !v.isAbstract() && (v.getCodeFlags() & QCF_USES_EXTRA_ARGS));

        if (!jph.checkVariant(params, QMT_NORMAL)) {
            std::vector<jvalue> jargs(9);
            jargs[0].l = bb;
            // rename methods that are final in java.lang.Object()
            LocalReference<jstring> mname;
            if (!jname.empty()) {
                mname = env.newString(jname.c_str());
            } else {
                mname = env.newString(m.getName());
            }
            jargs[1].l = mname;
            auto binding = std::make_shared<GeneratedBinding>(getProgram(), GeneratedBindingKind::Method,
                qcls.getProgram());
            binding->cls = &qcls;
            binding->method = &m;
            binding->variant = &v;
            jargs[2].j = register_generated_binding(std::move(binding));
            jargs[3].j = 0;
            jargs[4].i = qore_jni_get_acc_visibility(v.getAccess());
            LocalReference<jobject> return_type = getJavaTypeDefinition(env, class_loader, v.getReturnTypeInfo(),
                false, &qcls);
            jargs[5].l = return_type;
            jargs[6].l = params;
            jargs[7].z = v.isAbstract();
            jargs[8].z = !v.isAbstract() && varargs;

            printd(5, "JniExternalProgramData::addNormalMethodVariant() %s %s::%s(%s): adding (len: %d)\n",
                qore_type_get_name(v.getReturnTypeInfo()), qcls.getName(), m.getName(), v.getSignatureText(), len);

            bb = env.callStaticObjectMethod(Globals::classJavaClassBuilder,
                Globals::methodJavaClassBuilderAddNormalMethod, &jargs[0]);
            printd(5, "JniExternalProgramData::addNormalMethodVariant() bb: %p\n", (jobject)bb);

            // add to param list
            jph.add(params);
        } else {
            printd(5, "JniExternalProgramData::addNormalMethodVariant() %s %s::%s(%s): skipping duplicate variant\n",
                qore_type_get_name(v.getReturnTypeInfo()), qcls.getName(), m.getName(), v.getSignatureText());
        }

        if (varargs && !is_abstract) {
            varargs = false;
            params = getJavaParamList(env, class_loader, v, len, false, false, &qcls);
            continue;
        }

        // issue #4570: only add one method per abstract variant
        if (!params || !len || !check_optional_last_param(env, v, params, len) || is_abstract) {
            break;
        }
    }

    return 0;
}

int JniExternalProgramData::addStaticMethodVariant(Env& env, jobject class_loader,
        const QoreClass& qcls, LocalReference<jobject>& bb, const QoreMethod& m, const QoreExternalMethodVariant& v,
        QoreJavaParamHelper& jph) {
    printd(5, "JniExternalProgramData::addStaticMethodVariant() adding Java method static %s %s %s::%s(%s)\n",
        v.getAccessString(), qore_type_get_name(v.getReturnTypeInfo()), qcls.getPath(), m.getName(),
        v.getSignatureText());

    bool varargs = v.getCodeFlags() & QCF_USES_EXTRA_ARGS ? true : false;

    // first get the params
    unsigned len;
    LocalReference<jobject> params = getJavaParamList(env, class_loader, v, len, varargs, false, &qcls);

    while (true) {
        if (!jph.checkVariant(params, QMT_STATIC)) {
            std::vector<jvalue> jargs(9);
            jargs[0].l = bb;
            LocalReference<jstring> mname = env.newString(m.getName());
            jargs[1].l = mname;
            jargs[2].j = getProgram()->getProgramId();
            auto binding = std::make_shared<GeneratedBinding>(getProgram(), GeneratedBindingKind::StaticMethod,
                qcls.getProgram());
            binding->cls = &qcls;
            binding->method = &m;
            binding->variant = &v;
            jargs[3].j = register_generated_binding(std::move(binding));
            jargs[4].j = 0;
            jargs[5].i = qore_jni_get_acc_visibility(v.getAccess());
            LocalReference<jobject> return_type = getJavaTypeDefinition(env, class_loader, v.getReturnTypeInfo(),
                false, &qcls);
            jargs[6].l = return_type;
            jargs[7].l = params;
            jargs[8].z = varargs;

            printd(5, "JniExternalProgramData::addStaticMethodVariant() static %s %s %s::%s(%s): adding (len: %d) " \
                "pgm: %p cpgm: %p varargs: %d\n",
                v.getAccessString(), qore_type_get_name(v.getReturnTypeInfo()), qcls.getName(), m.getName(),
                v.getSignatureText(), len, getProgram(), qore_get_call_program_context(),
                static_cast<bool>(v.getCodeFlags() & QCF_USES_EXTRA_ARGS));
            bb = env.callStaticObjectMethod(Globals::classJavaClassBuilder,
                Globals::methodJavaClassBuilderAddStaticMethod, &jargs[0]);
            printd(5, "JniExternalProgramData::addStaticMethodVariant() bb: %p\n", (jobject)bb);

            // add to param list
            jph.add(params);
        } else {
            printd(5, "JniExternalProgramData::addStaticMethodVariant() static %s %s::%s(%s): skipping duplicate " \
                "variant (len: %d)\n", qore_type_get_name(v.getReturnTypeInfo()), qcls.getName(), m.getName(),
                v.getSignatureText(), len);
        }

        if (varargs) {
            varargs = false;
            params = getJavaParamList(env, class_loader, v, len, false, false, &qcls);
            continue;
        }

        if (!params || !len || !check_optional_last_param(env, v, params, len)) {
            break;
        }
    }

    return 0;
}

int JniExternalProgramData::addStaticMethods(Env& env, jobject class_loader,
        const QoreClass& qcls, const QoreMethod& m, QoreJavaParamHelper& jph, LocalReference<jobject>& bb) {
    QoreExternalFunctionIterator vi(*m.getFunction());
    while (vi.next()) {
        const QoreExternalMethodVariant* v = reinterpret_cast<const QoreExternalMethodVariant*>(vi.getVariant());
        // skip private:internal variants
        if (v->getAccess() > Private) {
            printd(5, "JniExternalProgramData::addStaticMethods() skipping static method: %s::%s(%s)\n",
                qcls.getName(), m.getName(), v->getSignatureText());
            continue;
        }

        printd(5, "JniExternalProgramData::addStaticMethods() %s::%s(%s)\n",
            qcls.getName(), m.getName(), v->getSignatureText());
        assert(m.getMethodType() == MT_Static);
        if (addStaticMethodVariant(env, class_loader, qcls, bb, m, *v, jph)) {
            return -1;
        }
    }
    return 0;
}

int JniExternalProgramData::addMethods(Env& env, jobject class_loader, const QoreClass& qcls,
        LocalReference<jobject>& bb, jclass parent_class, const QoreClass* qore_parent, strset_t& mset,
        const QoreClass* other_base) {
    // map of static methods already provisioned
    strset_t static_methods;

    const QoreClass& source_class = other_base ? *other_base : qcls;
    {
        QoreMethodIterator i(source_class);
        unsigned constructor_count = 0;
        while (i.next()) {
            const QoreMethod* m = i.getMethod();
            switch (m->getMethodType()) {
                case MT_Constructor: {
                    if (other_base) {
                        break;
                    }
                    QoreExternalFunctionIterator vi(*m->getFunction());
                    QoreJavaParamHelper jph(env, nullptr, parent_class, qore_parent);
                    while (vi.next()) {
                        const QoreExternalMethodVariant* v =
                            reinterpret_cast<const QoreExternalMethodVariant*>(vi.getVariant());
                        // skip private:internal variants
                        if (v->getAccess() > Private) {
                            printd(5, "JniExternalProgramData::addMethods() skipping constructor: %s::%s(%s)\n",
                                source_class.getName(), m->getName(), v->getSignatureText());
                            continue;
                        }

                        printd(5, "JniExternalProgramData::addMethods() constructor: %s::%s(%s)\n",
                            source_class.getName(), m->getName(), v->getSignatureText());

                        if (addConstructorVariant(env, class_loader, source_class, bb, *m, *v, parent_class, jph)) {
                            return -1;
                        }
                        ++constructor_count;
                    }
                    break;
                };

                case MT_Normal: {
                    if (other_base && (mset.find(m->getName()) != mset.end())) {
                        //printd(5, "JniExternalProgramData::addMethods() skipping %s qcls: %s\n", m->getName(), qcls.getName());
                        break;
                    }
                    QoreExternalFunctionIterator vi(*m->getFunction());
                    QoreJavaParamHelper jph(env, nullptr, parent_class, qore_parent);
                    bool set_method = true;
                    while (vi.next()) {
                        const QoreExternalMethodVariant* v =
                            reinterpret_cast<const QoreExternalMethodVariant*>(vi.getVariant());
                        // skip private:internal variants
                        if (v->getAccess() > Private) {
                            printd(5, "JniExternalProgramData::addMethods() skipping normal method: %s::%s(%s)\n",
                                source_class.getName(), m->getName(), v->getSignatureText());
                            continue;
                        }

                        printd(5, "JniExternalProgramData::addMethods() normal method: %s::%s(%s)\n",
                            source_class.getName(), m->getName(), v->getSignatureText());

                        if (addNormalMethodVariant(env, class_loader, qcls, bb, *m, *v, jph)) {
                            return -1;
                        }
                        if (set_method) {
                            set_method = false;
                        }
                    }

                    if (!other_base && !set_method) {
                        assert(mset.find(m->getName()) == mset.end());
                        mset.insert(m->getName());
                        set_method = true;
                    }

                    // find any static method with the same name and process here to ensure that no arguments conflict
                    const QoreMethod* sm = source_class.findStaticMethod(m->getName());
                    if (sm) {
                        if (addStaticMethods(env, class_loader, qcls, *sm, jph, bb)) {
                            return -1;
                        }
                        assert(static_methods.find(sm->getName()) == static_methods.end());
                        static_methods.insert(sm->getName());
                        if (!other_base && !set_method) {
                            assert(mset.find(m->getName()) == mset.end());
                            mset.insert(m->getName());
                        }
                    }
                    break;
                }

                default: {
                    printd(5, "JniExternalProgramData::addMethods() ignoring method %s::%s(...) " \
                        "(all variants)\n", source_class.getName(), m->getName());
                    break;
                }
            }
        }

        // add default constructor if necessary
        if (!other_base && !constructor_count) {
            std::vector<jvalue> jargs(7);
            jargs[0].l = bb;
            jargs[1].l = parent_class;
            jargs[2].j = 0;
            jargs[3].j = 0;
            jargs[4].i = ACC_PUBLIC;
            jargs[5].l = nullptr;
            jargs[6].z = false;

            bb = env.callStaticObjectMethod(Globals::classJavaClassBuilder, Globals::methodJavaClassBuilderAddConstructor,
                &jargs[0]);
            printd(5, "JniExternalProgramData::addMethods() %p: %s: bb: %p (default constructor)\n", &qcls,
                qcls.getName(), (jobject)bb);
        }
    }

    QoreStaticMethodIterator i(source_class);
    while (i.next()) {
        const QoreMethod* m = i.getMethod();
        if (static_methods.find(m->getName()) != static_methods.end()) {
            continue;
        }
        if (other_base && (qcls.findMethod(m->getName()) || qcls.findStaticMethod(m->getName()))) {
            continue;
        }

        // pass mname so checkVariant() can detect a conflict with an inherited instance method
        // of the same name+params (Java rejects same name+descriptor regardless of static/non-static)
        QoreJavaParamHelper jph(env, m->getName(), parent_class, qore_parent);
        if (addStaticMethods(env, class_loader, qcls, *m, jph, bb)) {
            return -1;
        }
        if (!other_base) {
            assert(mset.find(m->getName()) == mset.end());
            mset.insert(m->getName());
        }
    }

    return 0;
}

LocalReference<jbyteArray> JniExternalProgramData::generateByteCode(Env& env, jobject class_loader,
        const QoreString& qpath, jstring jname, const char* module, const QoreClass* qcls) {
    printd(5, "JniExternalProgramData::generateByteCode() '%s' pgm: %p qc: %p\n", qpath.c_str(), pgm, qcls);

    // Lock ordering: the total order is "Program parse lock -> codeGenLock -> m" (see JniClassMapLocker).
    //
    // Byte code generation resolves method parameter and return types, which can create Qore classes
    // for referenced Java types (getQoreType() -> findCreateQoreClass*()) while codeGenLock is held;
    // that class-creation path takes the Program parse lock.  The Java->Qore import path takes the
    // parse lock and then codeGenLock (via saveClass()).  To keep a single consistent order and avoid
    // a codeGenLock<->parse-lock ABBA (which the old coarse global lock m used to mask), we acquire
    // this Program's parse lock here, BEFORE codeGenLock.  m is not held across the Java calls below
    // (loadClassWithPtr()/generateByteCodeIntern() call back into module loading via the classloader
    // callback); m is taken only inside the nested type-resolution.  The parse lock is
    // per-Program and is safe to hold across a module load; it is re-entrant, so nested generation on
    // the same thread is fine.
    //
    // pgm is the current Program (the classloader callback set the program context before calling us).
    CurrentProgramRuntimeExternalParseContextHelper parse_lock;
    if (!parse_lock) {
        throw BasicException("could not attach to deleted Qore Program during Java byte code generation");
    }

    ExceptionSink xsink;
    if (!qcls) {
        assert(!qpath.empty());
        // the Program is current: the class loader callback entered it, or found it current already and did not
        // enter it, as for a module command on a Program with code pending, which no runtime entry is allowed into
        // (qore#6785); finding the class reads its definitions under the parse lock taken above and runs none of its
        // code
        assert(pgm == ::getProgram());

        qcls = pgm->findClass(qpath.c_str(), &xsink);
        if (xsink) {
            assert(!qcls);
            throw XsinkException(xsink);
        }
    }
    //printd(5, "JniExternalProgramData::generateByteCode() qpath: '%s': qcls: %p\n", qpath.c_str(), qcls);

    if (!qcls) {
        // check if we are looking for a "$Functions" class
        QoreString cname(qpath.c_str());
        qore_offset_t i = cname.rfind("::");
        if (i >= 0) {
            cname.replace(0, i + 2, (const char*)nullptr);
        }
        if (cname == JniImportedFunctionClassName) {
            // ensure exclusive access while creating java classes
            CodeGenLocker al(*this);

            if (i > 0) {
                QoreString ns_path(qpath.c_str(), i);

                // create function class
                return generateFunctionClassIntern(env, class_loader, pgm, jname, module, ns_path.c_str());
            }

            // create function class
            return generateFunctionClassIntern(env, class_loader, pgm, jname, module);
        }
        if (cname == JniImportedConstantClassName) {
            // ensure exclusive access while creating java classes
            CodeGenLocker al(*this);

            if (i > 0) {
                QoreString ns_path(qpath.c_str(), i);

                // create constant class
                return generateConstantClassIntern(env, class_loader, pgm, jname, module, ns_path.c_str());
            }

            // create constant class
            return generateConstantClassIntern(env, class_loader, pgm, jname, module);
        }

        if (!qcls) {
            // get java name for error message
            Env::GetStringUtfChars java_name(env, jname);
            ReferenceHolder<QoreListNode> feature_list(pgm->getFeatureList(), &xsink);
            // the message in UTF-8: the Java name, and the Qore path made from it, are UTF-8
            QoreString desc(QCS_UTF8);
            desc.sprintf("Java class '%s' cannot be generated, because Qore class '%s' cannot be found (loaded " \
                "modules: ", java_name.c_str(), qpath.c_str());
            bool first = true;
            ConstListIterator fi(*feature_list);
            while (fi.next()) {
                QoreValue feature = fi.getValue();
                if (feature.getType() == NT_STRING) {
                    if (!first) {
                        desc.concat(", ");
                    }
                    first = false;
                    jni_append_utf8(desc, feature);
                }
            }
            desc.concat(')');
            jni_throw_class_not_found(*env, desc);
            return nullptr;
        }
    }

    // Hard-fail legacy qore.<X>.<Y> imports of a class that lives INSIDE its owning
    // module's own namespace.
    //
    // Qore module classes whose qpath is under their module's own namespace are emitted
    // under one canonical Java binary name: qoremod.<mod>.<rest> (see
    // getJavaNameForClass()).  Older module-jni also exposed them via qore.<class-path> —
    // that form is still parsed by ClassModInfo for backward compatibility with truly
    // non-module Qore.* classes (e.g. qore.Qore.File, qore.OMQ.$Constants), but accepting
    // it for in-namespace module classes produces two distinct Java Class objects for the
    // same QoreClass.  At runtime the JVM then fails legitimate casts with
    // ClassCastException or rejects subclass / parent override resolution with
    // "loader constraint violation" once the class is needed across loaders.
    //
    // Shadow / injection modules (e.g. QorusFakeApi* parse-time API stubs) are exempt:
    // their classes have a qpath OUTSIDE the module's own namespace and resolve under
    // the runtime qore.<class-path> form at execution time — there is no module-owned
    // qoremod.<shadow-mod>.<rest> Java Class to alias against, so accepting the legacy
    // form does not produce dual Class objects.  See getJavaNameForClass() for the
    // matching emission rule.
    //
    if (qcls->getModuleName() && jname) {
        Env::GetStringUtfChars jn(env, jname);
        bool is_legacy_module = jn[0] == 'q' && jn[1] == 'o' && jn[2] == 'r' && jn[3] == 'e'
            && jn[4] == '.' && strchr(jn.c_str() + 5, '.');
        if (is_legacy_module) {
            // Determine whether the class lives inside its owning module's own namespace.
            // Only those classes are subject to the qoremod.<mod>.<rest> canonicalization;
            // shadow-module classes (qpath outside module namespace) are runtime-aliased
            // and the legacy form is the correct binary name for them.
            bool class_under_module_ns = false;
            QoreProgram* qpgm = qcls->getProgram();
            if (!qpgm) {
                qpgm = pgm;
            }
            const QoreNamespace* mod_ns = nullptr;
            if (!isInjectedModule(qcls->getModuleName())) {
                if (qpgm) {
                    mod_ns = get_module_root_ns(qcls->getModuleName(), qpgm);
                }
                if (!mod_ns) {
                    // same blind spot as in getJavaNameForClass(): a Program-based search cannot
                    // see a module's private dependencies, and without this fallback the guard
                    // against dual binary names is disabled for exactly those classes
                    mod_ns = get_class_module_root_ns(*qcls, qcls->getModuleName());
                }
            }
            // Skip the canonicalization rule when the module's root namespace
            // has multiple module contributors — no single module is the
            // canonical "owner" so there is no unambiguous qoremod.<mod>.*
            // form to canonicalise to.  In that case the legacy `qore.<X>.<Y>`
            // form is the correct binary name for the class.
            if (mod_ns && mod_ns->getModuleCount() > 1) {
                mod_ns = nullptr;
            }
            if (mod_ns) {
                std::string nspath = mod_ns->getPath(true);
                class_under_module_ns = qpath.size() >= nspath.size()
                    && !memcmp(qpath.c_str(), nspath.c_str(), nspath.size());
            }
            if (class_under_module_ns) {
                const char* rest = strchr(jn.c_str() + 5, '.') + 1;
                // the message in UTF-8: the Java name, and the Qore path made from it, are UTF-8
                QoreString desc(QCS_UTF8);
                desc.sprintf("Java class '%s' refers to module-owned class '%s' (module '%s') " \
                    "via the legacy qore.<X>.<Y> binary name; module classes are exposed only under " \
                    "the canonical qoremod.<mod>.<rest> form.  Re-emit / re-import as " \
                    "'qoremod.%s.%s'.",
                    jn.c_str(), qpath.c_str(), qcls->getModuleName(), qcls->getModuleName(), rest);
                jni_throw_class_not_found(*env, desc);
                return nullptr;
            }
        }
    }

    // ensure exclusive access while creating java classes
    CodeGenLocker al(*this);

    //printd(5, "JniExternalProgramData::generateByteCode() qpath: '%s' (%p)\n", qpath.c_str(), qcls);
    LocalReference<jbyteArray> rv = generateByteCodeIntern(env, class_loader, qcls, jname).as<jbyteArray>();
    return rv;
}

static void convert_qore_ns_to_java_pkg(std::string& str) {
    size_t start_pos = 0;
    while ((start_pos = str.find("::", start_pos)) != std::string::npos) {
        str.replace(start_pos, 2, ".");
        ++start_pos;
    }
}

LocalReference<jobject> JniExternalProgramData::loadServiceLoader(Env& env, jclass jcls) {
    std::vector<jvalue> jargs(2);
    jargs[0].l = jcls;
    jargs[1].l = classLoader;
    return env.callStaticObjectMethod(dynamicApi, methodQoreJavaDynamicApiLoadServiceLoader, &jargs[0])
        .release();
}

#if QORE_VERSION_CODE >= 10013
//! Gets the binary name of the Java class for a class of a Python module: <tt>pythonmod.</tt><i>module</i>.<i>class</i>
/** The python module stores the name of the Python module in the class's namespace.  The module attribution of the class
    says nothing about it: the python module creates the class while Python code runs, when a Python module is imported
    or an object is converted, usually without a Qore module context (qore#10374).

    @return true if \a qc is a class of a Python module, false if not (\a name is not changed then)
*/
static bool get_python_module_java_name(const QoreClass& qc, std::string& name) {
    const QoreNamespace* ns = qc.getNamespace();
    if (!ns) {
        return false;
    }
    ValueHolder pm(ns->getReferencedKeyValue("python_module"), nullptr);
    if (!pm || pm->getType() != NT_STRING) {
        return false;
    }
    QoreStringValueHelper pm_str(*pm);
    std::string rv(pm_str->c_str(), pm_str->size());
    convert_qore_ns_to_java_pkg(rv);
    rv.insert(0, "pythonmod.");
    rv += '.';
    rv += qc.getName();
    name = std::move(rv);
    return true;
}
#endif

LocalReference<jstring> JniExternalProgramData::getJavaNameForClass(Env& env, const QoreClass& qc) {
    const char* mod = qc.getModuleName();
    ValueHolder v(qc.getReferencedKeyValue(JNI_CK_JAVA_BIN_NAME), nullptr);
    if (v) {
        assert(v->getType() == NT_STRING);
        QoreStringValueHelper jname_str(*v);
        const char* jname = jname_str->c_str();
        if (!mod || !is_dynamic_qore_bin_name(jname)) {
            printd(5, "JniExternalProgramData::getJavaNameForClass() cls '%s' -> embedded java '%s'\n",
                qc.getName(), jname);
            return env.newString(jname);
        }
    }

    std::string pname = qc.getNamespacePath(true);
    // if it's already a Java class, then return the original Java binary name
    if (pname.rfind("::Jni::", 0) == 0) {
        pname.erase(0, 7);
        convert_qore_ns_to_java_pkg(pname);
#if QORE_VERSION_CODE >= 10013
    } else if (get_python_module_java_name(qc, pname)) {
        // the class of a Python module
#endif
    } else {
        if (mod) {
            // Module classes that live INSIDE their owning module's own namespace use
            // the canonical qoremod.<mod>.<rest> shape — there is one canonical Java
            // binary name per QoreClass.  Accepting both qoremod.<mod>.<rest> AND
            // legacy qore.<class-path> for the same class produced two distinct Java
            // Class objects (different defining loaders) and surfaced at runtime as
            // ClassCastException between the two forms, plus
            // LinkageError("loader constraint violation") on subclass / parent override
            // resolution.
            //
            // Shadow / injection modules are different.  A shadow module (e.g. the
            // QorusFakeApi* parse-time API stubs in Qorus) declares classes whose
            // Qore qualified path lies OUTSIDE the module's own namespace — those
            // classes' "real" home is a runtime namespace (e.g. ::OMQ::UserApi::*)
            // that is provided by the host program, NOT by any module, at runtime.
            // The shadow module is loaded only into user-interface programs to give
            // user code parse-time API verification; it is never loaded into the host
            // (qorus-core) at runtime, so qoremod.<shadow-mod>.<rest> does not resolve
            // there.  The only form that resolves at runtime IS the legacy
            // qore.<class-path>: the bytecode loader looks up the class under the
            // runtime qore.* namespace where it really lives.  Detect this case
            // structurally — class qpath does not start with the module's own
            // namespace path — and emit the legacy form so the bytecode generated for
            // user code references the runtime class, not a phantom shadow-module
            // class that cannot exist at run time.  There is no dual-name aliasing
            // problem here because the qoremod.<shadow-mod>.<rest> form is never
            // emitted, so only one Java Class object ever exists per shadow-class.
            QoreProgram* pgm = qc.getProgram();
            if (!pgm) {
                pgm = getProgram();
                assert(pgm);
            }
            const QoreNamespace* ns = nullptr;
            if (!isInjectedModule(mod)) {
                ns = get_module_root_ns(mod, pgm);
                if (!ns) {
                    // The Program search sees only modules the consumer imported.  A module's
                    // private (non-reexported) dependencies are not imported into the consumer,
                    // and an AOT-compiled module has no Program of its own to fall back on, so
                    // for those classes the search fails in every Program.  Falling through to
                    // the shadow-module branch here would emit the legacy qore.<class-path>
                    // name for a module-owned class: a second binary name for a class that
                    // already has a canonical one, which no loader resolves in the consumer
                    // (NoClassDefFoundError) and which splits the class's identity wherever it
                    // is generated from a class pointer.  Derive the module's root namespace
                    // from the class's own namespace chain instead - a property of the class,
                    // so the name is the same in every context.
                    ns = get_class_module_root_ns(qc, mod);
                }
            }
            bool class_under_module_ns = false;
            if (ns) {
                std::string nspath = ns->getPath(true);
                if (pname.rfind(nspath, 0) == 0) {
                    printd(5, "pname before '%s' (nspath: '%s')\n", pname.c_str(), nspath.c_str());
                    // class lives inside its module's own namespace
                    pname.erase(0, nspath.size());
                    class_under_module_ns = true;
                    printd(5, "pname after '%s' (pgm: %p jpc: %p mod: %s)\n", pname.c_str(), pgm, this, mod);
                }
            }
            convert_qore_ns_to_java_pkg(pname);

            if (class_under_module_ns) {
                pname.insert(0, mod);
                if (strcmp(mod, "python")) {
                    pname.insert(0, "qoremod.");
                }
            } else {
                // shadow / runtime-aliased class — emit legacy qore.<class-path>
                pname.insert(0, "qore");
            }

            printd(5, "JniExternalProgramData::getJavaNameForClass() cls '%s' -> java '%s'\n", qc.getName(),
                pname.c_str());
        } else {
            convert_qore_ns_to_java_pkg(pname);
            pname.insert(0, "qore");
        }
    }
    printd(5, "JniExternalProgramData::getJavaNameForClass() cls '%s' -> java '%s'\n", qc.getName(), pname.c_str());
    return env.newString(pname.c_str());
}

int JniExternalProgramData::addFunctionVariant(Env& env, jobject class_loader, LocalReference<jobject>& bb,
        const QoreExternalFunction& func, const QoreExternalVariant& v, QoreProgram* pgm, QoreJavaParamHelper& jph) {
    printd(5, "JniExternalProgramData::addFunctionVariant() adding Java method static %s %s::%s(%s) " \
        "pgm: %p\n", qore_type_get_name(v.getReturnTypeInfo()), JniImportedFunctionClassName.c_str(), func.getName(),
        v.getSignatureText(), pgm);

    bool varargs = v.getCodeFlags() & QCF_USES_EXTRA_ARGS ? true : false;

    // first get the params
    unsigned len;
    LocalReference<jobject> params = getJavaParamList(env, class_loader, v, len, varargs);

    while (true) {
        if (!jph.checkVariant(params, QMT_STATIC)) {
            std::vector<jvalue> jargs(8);
            jargs[0].l = bb;
            LocalReference<jstring> fname = env.newString(func.getName());
            jargs[1].l = fname;
            jargs[2].j = pgm->getProgramId();
            auto binding = std::make_shared<GeneratedBinding>(pgm, GeneratedBindingKind::Function);
            binding->function = &func;
            binding->variant = &v;
            jargs[3].j = register_generated_binding(std::move(binding));
            jargs[4].j = 0;
            LocalReference<jobject> return_type = getJavaTypeDefinition(env, class_loader, v.getReturnTypeInfo());
            jargs[5].l = (jobject)return_type;
            jargs[6].l = params;
            jargs[7].z = varargs;

            printd(5, "JniExternalProgramData::addFunctionVariant() static public %s %s::%s(%s): adding (len: %d) " \
                "rt: %p\n", qore_type_get_name(v.getReturnTypeInfo()), JniImportedFunctionClassName.c_str(),
                func.getName(), v.getSignatureText(), len, (jobject)return_type);
            bb = env.callStaticObjectMethod(Globals::classJavaClassBuilder,
                Globals::methodJavaClassBuilderAddFunction, &jargs[0]);
            printd(5, "JniExternalProgramData::addFunctionVariant() bb: %p\n", (jobject)bb);

            // add to param list
            jph.add(params);
        } else {
            printd(5, "JniExternalProgramData::addFunctionVariant() static %s %s::%s(%s): skipping duplicate " \
                "variant (len: %d)\n", qore_type_get_name(v.getReturnTypeInfo()), JniImportedFunctionClassName.c_str(),
                func.getName(), v.getSignatureText(), len);
        }

        if (varargs) {
            varargs = false;
            params = getJavaParamList(env, class_loader, v, len, false);
            continue;
        }

        if (!params || !len || !check_optional_last_param(env, v, params, len)) {
            break;
        }
    }

    return 0;
}

int JniExternalProgramData::addFunctions(Env& env, jobject class_loader, const QoreNamespace& ns,
        LocalReference<jobject>& bb, QoreProgram* pgm) {

    QoreNamespaceFunctionIterator i(ns);
    while (i.next()) {
        const QoreExternalFunction& f = i.get();

        QoreJavaParamHelper jph(env, nullptr, nullptr, nullptr);
        QoreExternalFunctionIterator vi(f);
        while (vi.next()) {
            const QoreExternalVariant* v = vi.getVariant();
            if (addFunctionVariant(env, class_loader, bb, f, *v, pgm, jph)) {
                return -1;
            }
        }
    }

    return 0;
}

LocalReference<jbyteArray> JniExternalProgramData::generateFunctionClassIntern(Env& env, jobject class_loader,
        QoreProgram* pgm, jstring jname, const char* module, const char* ns_path) {
    // first get Qore namespace
    const QoreNamespace* ns = nullptr;
    if (module) {
        ns = get_module_root_ns(module, pgm);
        if (ns && ns_path && ns_path[0]) {
            ns = find_ns_path(ns, ns_path);
        }
    }
    if (!ns) {
        ns = ns_path
            ? pgm->findNamespace(ns_path)
            : pgm->getRootNS();
    }

    if (!ns) {
        assert(ns_path);
        // the message in UTF-8: the namespace path comes from the Java name
        QoreString desc(QCS_UTF8);
        desc.sprintf("cannot find Qore namespace '%s' to generate '%s' class for importing functions to Java",
            ns_path, JniImportedFunctionClassName.c_str());
        jni_throw_class_not_found(*env, desc);
        return nullptr;
    }

    assert(jname);

    // NOTE: arg array reused below; 2 args needed below
    jvalue jargs[2];
    jargs[0].l = jname;
    LocalReference<jobject> bb = env.callStaticObjectMethod(Globals::classJavaClassBuilder,
        Globals::methodJavaClassBuilderGetFunctionConstantClassBuilder, &jargs[0]);
    //printd(5, "JniExternalProgramData::generateFunctionClassIntern() bb: %p ns: '%s'\n", (jobject)bb, ns->getPath(true).c_str());

    // add methods
    if (addFunctions(env, class_loader, *ns, bb, pgm)) {
        //printd(5, "JniExternalProgramData::generateFunctionClassIntern() failed to add members\n");
        return nullptr;
    }

    jargs[0].l = bb;
    jargs[1].l = class_loader;
    LocalReference<jbyteArray> rv = env.callStaticObjectMethod(Globals::classJavaClassBuilder,
        Globals::methodJavaClassBuilderGetByteCodeFromBuilder, &jargs[0]).as<jbyteArray>();

#ifdef DEBUG_1
    {
        Env::GetStringUtfChars jname_str(env, jname);
        printd(5, "JniExternalProgramData::generateFunctionClassIntern() %s\n", jname_str.c_str());
    }
#endif

    printd(5, "JniExternalProgramData::generateFunctionClassIntern() '%s' rv: %p\n", ns->getName(), (jobject)rv);
    return rv;
}

int JniExternalProgramData::addConstants(Env& env, jobject class_loader, jstring jname, const QoreNamespace& ns,
        LocalReference<jobject>& bb, QoreProgram* pgm) {

    // create ArrayList for static class initializer
    LocalReference<jobject> ilist = env.newObject(Globals::classArrayList, Globals::ctorArrayList, nullptr);

#ifdef DEBUG
    JniExternalProgramData* jpc = static_cast<JniExternalProgramData*>(pgm->getExternalData("jni"));
    assert(jpc == this);
#endif

    QoreNamespaceConstantIterator i(ns);
    while (i.next()) {
        const QoreExternalConstant& c = i.get();

        const QoreTypeInfo* typeInfo = c.getTypeInfo();
        // cannot create Java fields with type void
        if (typeInfo == nothingTypeInfo || typeInfo == nullTypeInfo) {
            continue;
        }

        LocalReference<jstring> jcname = env.newString(c.getName());

        printd(5, "JniExternalProgramData::addConstants() '%s' type: %s cl: %x pgm: %p jpc cl: %x\n",
            c.getName(), qore_type_get_name(typeInfo),
            env.callIntMethod(class_loader, jni::Globals::methodObjectHashCode, nullptr), pgm,
            env.callIntMethod(getClassLoader(), jni::Globals::methodObjectHashCode, nullptr));
        jvalue jargs[6];
        jargs[0].l = bb;
        jargs[1].l = jcname;
        jargs[2].i = qore_jni_get_acc_visibility(c.getAccess());
        LocalReference<jobject> const_type = getJavaTypeDefinition(env, class_loader, typeInfo, true);
        jargs[3].l = const_type;
        auto binding = std::make_shared<GeneratedBinding>(pgm, GeneratedBindingKind::Constant);
        binding->constant = &c;
        jargs[4].j = register_generated_binding(std::move(binding));
        jargs[5].l = ilist;
        bb = env.callStaticObjectMethod(Globals::classJavaClassBuilder, Globals::methodJavaClassBuilderAddStaticField,
            &jargs[0]);
    }

    // create static initializer
    jvalue jargs[4];
    jargs[0].l = bb;
    jargs[1].l = jname;
    jargs[2].j = pgm->getProgramId();
    jargs[3].l = ilist;

    bb = env.callStaticObjectMethod(Globals::classJavaClassBuilder, Globals::methodJavaClassBuilderCreateStaticInitializer,
        &jargs[0]);

    return 0;
}

LocalReference<jbyteArray> JniExternalProgramData::generateConstantClassIntern(Env& env, jobject class_loader,
        QoreProgram* pgm, jstring jname, const char* module, const char* ns_path) {
    // first get Qore namespace
    const QoreNamespace* ns = nullptr;
    if (module) {
        ns = get_module_root_ns(module, pgm);
        if (ns && ns_path && ns_path[0]) {
            ns = find_ns_path(ns, ns_path);
        }
    }
    if (!ns) {
        ns = ns_path
            ? pgm->findNamespace(ns_path)
            : pgm->getRootNS();
    }

    if (!ns) {
        assert(ns_path);
        // the message in UTF-8: the namespace path comes from the Java name
        QoreString desc(QCS_UTF8);
        desc.sprintf("cannot find Qore namespace '%s' to generate '%s' class for importing constants to Java",
            ns_path, JniImportedConstantClassName.c_str());
        jni_throw_class_not_found(*env, desc);
        return nullptr;
    }
    assert(jname);

    // NOTE: arg array reused below; 2 args needed below
    jvalue jargs[2];
    jargs[0].l = jname;
    LocalReference<jobject> bb = env.callStaticObjectMethod(Globals::classJavaClassBuilder,
        Globals::methodJavaClassBuilderGetFunctionConstantClassBuilder, &jargs[0]);
    printd(5, "JniExternalProgramData::generateConstantClassIntern() bb: %p\n", (jobject)bb);

    // add static fields
    if (addConstants(env, class_loader, jname, *ns, bb, pgm)) {
        //printd(5, "JniExternalProgramData::generateConstantClassIntern() failed to add members\n");
        return nullptr;
    }

    jargs[0].l = bb;
    jargs[1].l = class_loader;
    LocalReference<jbyteArray> rv = env.callStaticObjectMethod(Globals::classJavaClassBuilder,
        Globals::methodJavaClassBuilderGetByteCodeFromBuilder, &jargs[0]).as<jbyteArray>();

#ifdef DEBUG_1
    {
        Env::GetStringUtfChars jname_str(env, jname);
        printd(5, "JniExternalProgramData::generateConstantClassIntern() %s\n", jname_str.c_str());
    }
#endif

    printd(5, "JniExternalProgramData::generateConstantClassIntern() '%s' rv: %p\n", ns->getName(), (jobject)rv);
    return rv;
}

int JniExternalProgramData::addClassConstants(Env& env, jstring jname, const QoreClass& qcls,
        LocalReference<jobject>& bb, QoreProgram* pgm) {
    // create ArrayList for static class initializer
    LocalReference<jobject> ilist = env.newObject(Globals::classArrayList, Globals::ctorArrayList, nullptr);

    QoreClassConstantIterator i(qcls);
    while (i.next()) {
        const QoreExternalConstant& c = i.get();

        const QoreTypeInfo* typeInfo = c.getTypeInfo();
        // cannot create Java fields with type void
        if (typeInfo == nothingTypeInfo || typeInfo == nullTypeInfo) {
            continue;
        }

        LocalReference<jstring> jcname = env.newString(c.getName());

        printd(5, "JniExternalProgramData::addClassConstants() '%s' type: %s pgm: %p jpc cl: %x\n",
            c.getName(), qore_type_get_name(typeInfo), pgm,
            env.callIntMethod(getClassLoader(), jni::Globals::methodObjectHashCode, nullptr));
        jvalue jargs[6];
        jargs[0].l = bb;
        jargs[1].l = jcname;
        jargs[2].i = qore_jni_get_acc_visibility(c.getAccess());
        LocalReference<jobject> const_type = getJavaTypeDefinition(env, (jobject)classLoader, typeInfo, true);
        jargs[3].l = const_type;
        auto binding = std::make_shared<GeneratedBinding>(pgm, GeneratedBindingKind::Constant, qcls.getProgram());
        binding->constant = &c;
        jargs[4].j = register_generated_binding(std::move(binding));
        jargs[5].l = ilist;
        bb = env.callStaticObjectMethod(Globals::classJavaClassBuilder, Globals::methodJavaClassBuilderAddStaticField,
            &jargs[0]);
    }

    // create static initializer
    jvalue jargs[4];
    jargs[0].l = bb;
    jargs[1].l = jname;
    jargs[2].j = pgm->getProgramId();
    jargs[3].l = ilist;

    bb = env.callStaticObjectMethod(Globals::classJavaClassBuilder, Globals::methodJavaClassBuilderCreateStaticInitializer,
        &jargs[0]);

    return 0;
}

// This is the C++ interface to the JavaClassBuilder class in Java (i.e. the Java ByteBuddy interface) for building
// Java classes in bytecode
LocalReference<jbyteArray> JniExternalProgramData::generateByteCodeIntern(Env& env, jobject class_loader,
        const QoreClass* qcls, jstring jname) {
    //printd(5, "JniExternalProgramData::generateByteCodeIntern() '%s'\n", qcls->getName());

    // Mark this class as creation-in-progress before any method-signature or
    // constant materialization.  Both addMethods() and addClassConstants()
    // resolve Qore-backed Java types through getJavaRawClassTypeDefinition(),
    // which re-enters Java class generation for any referenced class that is
    // not already in progress.  A self/cyclic reference (e.g. a DataProvider
    // class constant whose type is the class itself) would otherwise re-enter
    // generation of the same class and throw "<class> is already being
    // created".  With the marker set up front, such references resolve to a
    // forward TypeDescription instead.  The marker is cleared on every exit
    // path (including the early returns and exceptions below) via RAII.
    std::string qpath = qcls->getNamespacePath();
    setCreateInProgress(qpath);
    ON_BLOCK_EXIT_OBJ(*this, &JniExternalProgramData::clearCreateInProgress, qpath);

    // get parent class
    LocalReference<jclass> parent_class;
    jclass parent_ptr = nullptr;
    // the Qore class corresponding to parent_ptr
    const QoreClass* qore_parent = nullptr;
    LocalReference<jobject> parent_type;
    // issue #4337: get list of parent interfaces
    LocalReference<jobject> parent_interfaces;

    // get single base class - Java and Qore's inheritance models are not compatible
    // we can only set a single class for the Java base class
    {
        QoreParentClassIterator ci(*qcls);
        while (ci.next()) {
            if (ci.getAccess() > Private) {
                continue;
            }

            // a Java class is loaded through the class loader's parents; a class defined in Qore is generated
            parent_class = jni_get_java_class_for_jni_class(env, class_loader, ci.getParentClass());
            if (!parent_class) {
                // get internal name for Qore class
                LocalReference<jstring> jname = getJavaNameForClass(env, ci.getParentClass());

                jvalue jargs[2];
                jargs[0].l = jname;
                jargs[1].j = (jlong)&ci.getParentClass();
                // the byte code generator accepts the class pointer for this call only (qore#6854)
                JniIssuedClassHelper issued(&ci.getParentClass(), pgm);
                parent_class = env.callObjectMethod(class_loader, Globals::methodQoreURLClassLoaderLoadClassWithPtr,
                    &jargs[0]).as<jclass>();
            }

            // java.lang.Object, the parent of the Qore classes of Java interfaces, is not a base class: the class
            // extends QoreJavaClassBase, which has the constructors that the generated class calls
            if (env.isSameObject(parent_class, Globals::classObject)) {
                parent_class = nullptr;
                continue;
            }

            // check if parent class is actually a Java interface
            if (env.callBooleanMethod(parent_class, Globals::methodClassIsInterface, nullptr)) {
                if (!parent_interfaces) {
                    parent_interfaces = env.newObject(Globals::classArrayList, Globals::ctorArrayList, nullptr);
                }
                jvalue jarg;
#ifdef QORE_JNI_HAVE_GENERIC_CLASS_TYPES
                LocalReference<jobject> parent_interface_type = getJavaTypeDefinition(env, class_loader,
                    ci.getTypeInfo(), false, qcls, true);
                jarg.l = parent_interface_type;
#else
                LocalReference<jobject> parent_interface_type = get_type_def_from_class(env,
                    static_cast<jclass>(parent_class));
                jarg.l = parent_interface_type;
#endif
                env.callBooleanMethod(parent_interfaces, Globals::methodArrayListAdd, &jarg);
                parent_class = nullptr;
                printd(5, "JniExternalProgramData::generateByteCodeIntern() cls: '%s' <- interface '%s'\n",
                    qcls->getName(), ci.getParentClass().getName());
            } else {
                parent_ptr = (jclass)parent_class;
                qore_parent = &ci.getParentClass();
#ifdef QORE_JNI_HAVE_GENERIC_CLASS_TYPES
                parent_type = getJavaTypeDefinition(env, class_loader, ci.getTypeInfo(), false, qcls, true);
#endif
                printd(5, "JniExternalProgramData::generateByteCodeIntern() cls: '%s' <- '%s'\n",
                    qcls->getName(), ci.getParentClass().getName());
                break;
            }
        }
    }
    if (!parent_ptr) {
        parent_ptr = (jclass)Globals::classQoreJavaClassBase;
        printd(5, "JniExternalProgramData::generateByteCodeIntern() cls: '%s' parent: QoreBaseClass\n",
            qcls->getName());
    }

    auto class_binding = std::make_shared<GeneratedBinding>(getProgram(), GeneratedBindingKind::Class,
        qcls->getProgram());
    class_binding->cls = qcls;
    jlong cptr = register_generated_binding(std::move(class_binding));

    printd(5, "JniExternalProgramData::generateByteCodeIntern() ns path: '%s': " QLLD " (abstract: %d) " \
        "jparent: %p (jname: %p)\n", qcls->getNamespacePath(true).c_str(), static_cast<int64>(cptr),
        qcls->isAbstract(), parent_ptr, jname);

    bool has_jname = (bool)jname;

    LocalReference<jstring> njname;
    if (!jname) {
        njname = getJavaNameForClass(env, *qcls);
        //printd(5, "JniExternalProgramData::generateByteCodeIntern() cls '%s' -> java '%s' (generated)\n",
        //    qcls->getName(), pname.c_str());
        jname = njname;
    }

    // Retain programId + qpath as descriptive class identity metadata
    // (see JavaClassBuilder.CLASS_PGM_ID_FIELD / CLASS_PATH_FIELD). Use the
    // class's source program (where it was originally declared, preserved
    // across imports) so consumers in other Programs that import this class
    // resolve to the same canonical entry.  Fall back to the namespace's
    // host program when the class has no recorded source program.
    QoreProgram* id_pgm = qcls->getSourceProgram();
    if (!id_pgm) {
        id_pgm = qcls->getProgram();
    }
    jlong cls_pgm_id = id_pgm ? (jlong)id_pgm->getProgramId() : 0;
    std::string id_qpath = qcls->getNamespacePath(true);
    LocalReference<jstring> cls_path_str = env.newString(id_qpath.c_str());

    LocalReference<jobject> type_params;
#ifdef QORE_JNI_HAVE_GENERIC_CLASS_TYPES
    type_params = get_java_type_param_list(env, *qcls);
#endif

    std::vector<jvalue> jargs(10);
    jargs[0].l = jname;
    jargs[1].l = parent_ptr;
    jargs[2].l = parent_type;
    jargs[3].l = parent_interfaces;
    jargs[4].l = type_params;
    jargs[5].z = qcls->isAbstract();
    jargs[6].j = cptr;
    jargs[7].j = cls_pgm_id;
    jargs[8].l = cls_path_str;
    // generating class loader: used to describe the superclass from bytecode via a TypePool
    // (see JavaClassBuilder.getClassBuilder()) so the superclass's method signatures are not
    // eagerly resolved through reflection during subclass generation
    jargs[9].l = class_loader;

    LocalReference<jobject> bb = env.callStaticObjectMethod(Globals::classJavaClassBuilder,
        Globals::methodJavaClassBuilderGetClassBuilder, &jargs[0]);
    printd(5, "JniExternalProgramData::generateByteCodeIntern() bb: %p\n", (jobject)bb);

    strset_t mset;

    // add methods
    if (addMethods(env, class_loader, *qcls, bb, parent_ptr, qore_parent, mset)) {
        //printd(5, "JniExternalProgramData::generateByteCodeIntern() failed to add members\n");
        return nullptr;
    }

    // add methods inherited from other parent classes
    {
        QoreParentClassIterator ci(*qcls);
        bool skipped = false;
        while (ci.next()) {
            if (ci.getAccess() > Private) {
                continue;
            }
            if (!skipped) {
                skipped = true;
                continue;
            }

            //printd(5, "JniExternalProgramData::generateByteCodeIntern() adding other base '%s'\n",
            //  ci.getParentClass().getName());
            if (addMethods(env, class_loader, *qcls, bb, parent_ptr, qore_parent, mset, &ci.getParentClass())) {
                //printd(5, "JniExternalProgramData::generateByteCodeIntern() failed to add members\n");
                return nullptr;
            }
        }
    }

    // Static constant initializers must materialize object constants through the
    // owning Program's class loader.  When bytecode is generated from a
    // transient consumer Program for a module-owned class, using the consumer
    // Program here creates same-name Java classes in two loaders.
    if (addClassConstants(env, jname, *qcls, bb, id_pgm ? id_pgm : pgm)) {
        return nullptr;
    }

    printd(5, "JniExternalProgramData::generateByteCodeIntern() %s methods added bb: %p; building class with " \
        "cl: %x pgm: %p\n", qcls->getPath(), (jobject)bb,
        env.callIntMethod((jobject)class_loader, jni::Globals::methodObjectHashCode, nullptr), pgm);

    jargs[0].l = bb;
    jargs[1].l = class_loader;

    LocalReference<jbyteArray> rv;
#if 0
    try {
        rv = env.callStaticObjectMethod(Globals::classJavaClassBuilder,
            Globals::methodJavaClassBuilderGetByteCodeFromBuilder, &jargs[0]).as<jbyteArray>();
    } catch (...) {
        printd(0, "ERR START: %s (in progress: %d)\n", qcls->getPath(), (int)in_progress_set.size());
        for (auto& i : in_progress_set) {
            printd(0, "+ %s (%u)\n", i.first.c_str(), i.second);
        }
        printd(0, "ERR END: %s\n", qcls->getPath());
        throw;
    }
#else
    rv = env.callStaticObjectMethod(Globals::classJavaClassBuilder,
        Globals::methodJavaClassBuilderGetByteCodeFromBuilder, &jargs[0]).as<jbyteArray>();
#endif

    //LocalReference<jbyteArray> rv = env.callStaticObjectMethod(Globals::classJavaClassBuilder,
    //    Globals::methodJavaClassBuilderGetByteCodeFromBuilder, &jargs[0]).as<jbyteArray>();

    // save Java bin name in Qore class if necessary
    if (has_jname) {
        Env::GetStringUtfChars jname_str(env, jname);
        if (!qcls->getModuleName() || !is_dynamic_qore_bin_name(jname_str.c_str())) {
            printd(5, "JniExternalProgramData::generateByteCodeIntern() saving class name %p %s: %s\n", qcls,
                qcls->getName(), jname_str.c_str());
            const_cast<QoreClass*>(qcls)->setKeyValueIfNotSet(JNI_CK_JAVA_BIN_NAME, jname_str.c_str());
        }
    }

    printd(5, "JniExternalProgramData::generateByteCodeIntern() %s rv: %p cl: %x (this->cl: %x) pgm: %p\n",
        qcls->getPath(), (jobject)rv,
        env.callIntMethod((jobject)class_loader, jni::Globals::methodObjectHashCode, nullptr),
        env.callIntMethod((jobject)classLoader, jni::Globals::methodObjectHashCode, nullptr), pgm
    );
    return rv;
}

LocalReference<jobject> JniExternalProgramData::getJavaRawClassTypeDefinition(Env& env, jobject class_loader,
        const QoreClass* cls) {
    assert(cls);

#ifdef _QORE_HAS_PENDING_CLASS_TYPE
    // the placeholder class of a pending class type: the class bound, or the Java class while it is not bound
    // (qore#7703)
    {
        const QoreClass* bound = nullptr;
        LocalReference<jclass> jcls;
        if (qjcm.resolvePlaceholder(env, cls, bound, jcls)) {
            if (!bound) {
                return get_type_def_from_class(env, jcls);
            }
            cls = bound;
        }
    }
#endif

    // a Java class
    {
        LocalReference<jclass> jcls = jni_get_java_class_for_jni_class(env, class_loader, *cls);
        if (jcls) {
            return get_type_def_from_class(env, jcls);
        }
    }

    // get internal name for Qore class
    LocalReference<jstring> jname = getJavaNameForClass(env, *cls);

    // Only eagerly generate the referenced Java class when neither it nor any of its ancestors
    // is currently being generated.  Eagerly generating a class whose superclass chain leads back
    // to an in-progress class would re-enter that class's generation via parent-class resolution
    // and fail with "<class> is already being created"; in that case fall through and emit a
    // forward (name-based) type reference, deferring generation until the class is actually loaded.
    if (!isAncestorCreateInProgress(*cls)) {
        printd(5, "JniExternalProgramData::getJavaRawClassTypeDefinition() creating Java class for '%s' (%p)\n",
            cls->getPath(), cls);

        try {
            // NOTE: do NOT acquire the global class-map lock QoreJniClassMap::m here.  This code is
            // reached from generateByteCode(), which holds "parse lock -> codeGenLock"; m is the inner
            // lock in the total order "parse lock -> codeGenLock -> m" and is taken only for the short
            // class-map critical sections in the nested type resolution below, never held across this
            // Java call.  The class-import path takes the same order (parse lock, then codeGenLock via
            // saveClass()), so there is no codeGenLock<->m or codeGenLock<->parse-lock inversion.
            jvalue jargs[2];
            jargs[0].l = jname;
            jargs[1].j = (jlong)cls;
            // the byte code generator accepts the class pointer for this call only (qore#6854)
            JniIssuedClassHelper issued(cls, pgm);
            LocalReference<jclass> jcls = env.callObjectMethod(class_loader,
                Globals::methodQoreURLClassLoaderLoadClassWithPtr, &jargs[0]).as<jclass>();
            assert(jcls);
            jargs[0].l = jcls;
            LocalReference<jobject> rv = env.callStaticObjectMethod(Globals::classJavaClassBuilder,
                Globals::methodJavaClassBuilderGetTypeDescriptionCls, &jargs[0]);
            printd(5, "JniExternalProgramData::getJavaRawClassTypeDefinition() got Java class for '%s' (%p): %p\n",
                cls->getPath(), cls, static_cast<jobject>(rv));
            return rv.release();
        } catch (jni::Exception& e) {
            e.ignore();
        }
    }

    /** FIXME: we try to create the Java class here and then create a forward reference if it fails

        The problem comes with circular references; valid forward references created here may not be resolvable to the
        Qore type at runtime, because the Qore class may not be accessible - the solution to this is not currently clear

        Ideally we would annotate the byte code with the ptr to the Qore class and then use it when the JVM resolves
        the Java class
    */

    printd(5, "JniExternalProgramData::getJavaRawClassTypeDefinition() this: %p creating forward ref for Java "
        "class for '%s' (%p)\n", this, cls->getPath(), cls);
    jvalue jargs[2];
    jargs[0].l = jname;
#ifdef QORE_JNI_HAVE_GENERIC_CLASS_TYPES
    LocalReference<jobject> type_params = get_java_type_param_list(env, *cls);
    jargs[1].l = type_params;
    return env.callStaticObjectMethod(Globals::classJavaClassBuilder,
        Globals::methodJavaClassBuilderGetTypeDescriptionGenericStr, &jargs[0]);
#else
    return env.callStaticObjectMethod(Globals::classJavaClassBuilder,
        Globals::methodJavaClassBuilderGetTypeDescriptionStr, &jargs[0]);
#endif
}

LocalReference<jobject> JniExternalProgramData::getJavaTypeDefinition(Env& env, jobject class_loader,
        const QoreTypeInfo* ti, bool no_void, const QoreClass* generic_context, bool generic_position) {
    qore_type_t t = qore_type_get_base_type(ti);
    printd(5, "JniExternalProgramData::getJavaTypeDefinition() looking up type '%s' (%d) cl: %x (no void: %d)\n",
        qore_type_get_name(ti), t, env.callIntMethod(static_cast<jobject>(class_loader),
            jni::Globals::methodObjectHashCode, nullptr), no_void);

#ifdef QORE_JNI_HAVE_GENERIC_CLASS_TYPES
    if (const char* param_name = get_type_param_name_for_context(ti, generic_context)) {
        return get_type_variable_def(env, param_name);
    }

    if (qore_type_is_parameterized(ti)) {
        const QoreClass* cls = type_info_get_return_class(ti);
        if (!cls) {
            printd(5, "JniExternalProgramData::getJavaTypeDefinition() no class mapping for parameterized '%s'\n",
                qore_type_get_name(ti));
            return get_type_def_from_class(env, Globals::classObject);
        }

#ifdef QORE_JNI_TYPE_ARGS_BY_REF
        // the form introduced by qore#6419 copies the type arguments to a caller-owned vector
        type_vec_t type_args_vec;
        const type_vec_t* type_args = qore_type_get_type_arguments(ti, type_args_vec) ? &type_args_vec : nullptr;
#else
        const type_vec_t* type_args = qore_type_get_type_arguments(ti);
#endif
        LocalReference<jobject> jtype_args;
        if (type_args && !type_args->empty()) {
            jtype_args = env.newObject(Globals::classArrayList, Globals::ctorArrayList, nullptr);
            for (const QoreTypeInfo* arg_type : *type_args) {
                LocalReference<jobject> jtype = getJavaTypeDefinition(env, class_loader, arg_type, true,
                    generic_context, true);
                jvalue jarg;
                jarg.l = jtype;
                env.callBooleanMethod(jtype_args, Globals::methodArrayListAdd, &jarg);
            }
        }

        LocalReference<jobject> raw_type = getJavaRawClassTypeDefinition(env, class_loader, cls);
        jvalue jargs[2];
        jargs[0].l = raw_type;
        jargs[1].l = jtype_args;
        return env.callStaticObjectMethod(Globals::classJavaClassBuilder,
            Globals::methodJavaClassBuilderGetParameterizedType, &jargs[0]);
    }
#endif

    if (t != NT_OBJECT) {
        if (no_void && (t == NT_NOTHING || t == NT_NULL)) {
            return get_type_def_from_class(env, Globals::classObject);
        }
        if (generic_position) {
            return get_reference_type_def_from_base_type(env, t);
        }
        LocalReference<jclass> jtype(QoreJniClassMap::getPrimitiveType(t));
        return get_type_def_from_class(env, static_cast<jclass>(jtype));
    }

    const QoreClass* cls = type_info_get_return_class(ti);
    if (!cls) {
        printd(5, "JniExternalProgramData::getJavaTypeDefinition() no mapping for '%s'\n", qore_type_get_name(ti));
        return get_type_def_from_class(env, Globals::classObject);
    }

    return getJavaRawClassTypeDefinition(env, class_loader, cls);
}

jobject QoreJniClassMap::getJavaObject(const QoreObject* o) {
    if (!o->isValid()) {
        return nullptr;
    }
    ExceptionSink xsink;
    TryPrivateDataRefHolder<QoreJniPrivateData> jo(o, CID_OBJECT, &xsink);
    if (jo) {
        return jo->makeLocal().release();
    }

    // return a new Java QoreObject with a weak reference to the actual Qore object; the handle also captures the
    // sandbox of the code that hands the object to Java, which governs the calls that Java makes
    Env env;
    JniHandleGuard<JniObjectHandle> handle(jni_make_native_state(new JniObjectHandle(const_cast<QoreObject*>(o))));
    jvalue arg;
    arg.j = handle.get();
    jobject rv = env.newObject(Globals::classQoreObject, Globals::ctorQoreObject, &arg).release();
    // the Java object owns the handle now; if it could not be created, the handle releases the weak reference
    handle.release();
    return rv;
}

LocalReference<jclass> QoreJniClassMap::getPrimitiveType(qore_type_t t) {
    qt2jmap_t::const_iterator i = qt2jmap.find(t);
    LocalReference<jclass> rv = i != qt2jmap.end() ? i->second.toLocal() : Globals::classObject.toLocal();
    printd(5, "QoreJniClassMap::getPrimitiveType() type %d -> java cls %p\n", t, (jclass)rv);
    return rv;
}

jobject QoreJniClassMap::getJavaClosure(const ResolvedCallReferenceNode* call) {
    // return a new Java QoreClosure; weak references are not needed, as ResolvedCallReferenceNode objects always
    // implement a weak reference to any captured QoreObject*s; the handle references the closure and captures the
    // sandbox of the code that hands it to Java, which governs every call that Java makes and the release
    Env env;
    JniHandleGuard<JniClosureHandle> handle(jni_make_native_state(new JniClosureHandle(call)));
    jvalue arg;
    arg.j = handle.get();
    jobject rv = env.newObject(Globals::classQoreClosure, Globals::ctorQoreClosure, &arg).release();
    // the Java object owns the handle now; if it could not be created, the handle releases the closure
    handle.release();
    return rv;
}

jarray QoreJniClassMap::getJavaArray(const QoreListNode* l, jclass cls, JniExternalProgramData* jpc) {
    Env env;

    if (!cls)
        return getJavaArrayIntern(env, l, Globals::classObject, jpc);

    // get component class for array
    LocalReference<jclass> ccls = env.callObjectMethod(cls, Globals::methodClassGetComponentType,
        nullptr).as<jclass>();
    if (!ccls) {
        LocalReference<jstring> clsName = env.callObjectMethod(cls, Globals::methodClassGetCanonicalName,
            nullptr).as<jstring>();
        Env::GetStringUtfChars cname(env, clsName);
        QoreStringMaker str("cannot instantiate array from '%s'", cname.c_str());

        throw BasicException(str.c_str());
    }

    return getJavaArrayIntern(env, l, ccls, jpc);
}

jarray QoreJniClassMap::getJavaArrayIntern(Env& env, const QoreListNode* l, jclass cls, JniExternalProgramData* jpc) {
    Type elementType = Globals::getType(cls);

    LocalReference<jarray> array = Array::getNew(elementType, cls, l->size());

    // now populate array
    for (jsize i = 0; i < static_cast<jsize>(l->size()); ++i) {
        Array::set(array, elementType, cls, i, l->retrieveEntry(i), jpc);
    }

    return array.release();
}

//! Returns true if the Java constructor of \a qc takes its default class loader from QoreURLClassLoader.getCurrent()
//! and therefore needs the class loader of the calling Program as the thread's context (qore#10386)
static bool jni_constructor_uses_caller_class_loader(const QoreClass& qc, const BaseMethod& m) {
    if (m.getFullArity() >= 2) {
        return false;
    }
    const JniQoreClass* jqc = dynamic_cast<const JniQoreClass*>(&qc);
    if (!jqc) {
        return false;
    }
    const std::string& bin = jqc->getJavaBinaryName();
    return bin == "org.qore.jni.compiler.QoreJavaCompiler"
        || bin == "org.qore.jni.compiler.QoreKotlinCompiler";
}

static bool jni_thread_in_program(const QoreProgram& pgm);
static QoreProgram* jni_compiler_call_program(const JniJavaCallerRecord& site);

static void exec_java_constructor(const QoreMethod& qmeth, BaseMethod* m, QoreObject* self, const QoreListNode* args,
        q_rt_flags_t rtflags, ExceptionSink* xsink) {
    // the Program of the calling code, for Java's calls into Qore during the call (qore#7023)
    JniJavaCallerRecord site = JniJavaCallerScope::callSite();
    JniJavaCallerScope caller(site);
    try {
        // issue #3585: set context for external java threads
        //QoreProgram* pgm = qmeth.getClass()->getProgram();
        QoreProgram* pgm = self->getProgram(); //qmeth.getClass()->getProgram();
        JniContextProgramHolder ctx_holder;
        JniExternalProgramData* jpc = JniExternalProgramData::setContext(pgm, ctx_holder);
        if (jni_constructor_uses_caller_class_loader(*qmeth.getClass(), *m)) {
            // qore#10386: QoreJavaCompiler and QoreKotlinCompiler without an explicit class loader take the thread's
            // current class loader (QoreURLClassLoader.getCurrent()); when the class was imported by a parent Program,
            // self->getProgram(), getProgram() and qore_get_call_program_context() all name that parent, so take the
            // Program of the code at the call site (creating its jni data on demand if it has none yet, as
            // get_class_loader() does).
            QoreProgram* call_pgm = jni_compiler_call_program(site);
            if (call_pgm && call_pgm != jpc->getProgram()) {
                // Keep call_pgm alive while looking up or creating its jni data and reading its class loader: if the
                // current thread is already entered in call_pgm, call_pgm's thread count is already held (and
                // re-entering would run its entry handler again); otherwise (ex: qore#7202 foreign calling code),
                // enter it for this scope (qore#6183).
                std::optional<JniProgramEntryHelper> call_epch;
                if (call_pgm != ::getProgram() && !jni_thread_in_program(*call_pgm)) {
                    call_epch.emplace(xsink, call_pgm);
                    if (*xsink) {
                        return;
                    }
                }
                JniExternalProgramData* call_jpc = JniExternalProgramData::getCreateJniProgramData(call_pgm);
                if (call_jpc != jpc) {
                    Env env;
                    env.callVoidMethod(call_jpc->getClassLoader(), Globals::methodQoreURLClassLoaderSetContext, nullptr);
                }
                call_epch.reset();
                if (*xsink) {
                    return;
                }
            }
        }

        /*
        // issue #xxxx: check if class is abstract, if so we need to create a new class and instantiate it
        if (m->isClassAbstract()) {
            printf("abstract %s::%s()\n", qmeth.getName(), qmeth.getClassName());
        }
        */

        // the constructor of a Java subclass of a Qore class binds its Java object to this object instead of creating
        // another Qore object (qore#8753): the frame is current while the Java constructor runs.  The Java object is
        // kept here: once the Java constructor has returned, the Java code may have deleted this object (ex: with
        // destroy() after super()), which frees the private data attached when the object was bound; that private
        // data is never used again here.  An object deleted during its own construction is returned deleted, as when
        // a Qore constructor deletes self
        LocalReference<jobject> jobj;
        {
            JniQoreConstructionFrame frame(self, *qmeth.getClass());
            jobj = m->newQoreInstance(args, jpc);
            if (frame.isBound()) {
                // the Java constructor can construct another object of the same class before it calls the constructor
                // of its superclass (ex: in an argument of super()), which is then bound to this object instead
                Env env;
                if (!frame.boundTo(env, jobj)) {
                    throw QoreJniException("JNI-ERROR", "cannot create an object of Java class '%s': another object of "
                        "the class was constructed before the constructor of its Qore superclass was called",
                        qmeth.getClass()->getName());
                }
                // the Java object was attached when it was bound
            } else {
                // the Java object of a subclass of a generated class is always bound to this object; another Qore
                // object would have been created for it, with the constructor of the Qore class run again
                qore_classid_t ctor_cid;
                if (jni_get_java_subclass_ctor_class(qmeth.getClass()->getID(), ctor_cid)) {
                    throw QoreJniException("JNI-ERROR", "cannot create an object of Java class '%s': its Java object "
                        "was not bound to the Qore object created", qmeth.getClass()->getName());
                }
                // the object takes the data, which is released if it cannot be given to it (qore#8872)
                jni_set_private_data(*self, qmeth.getClass()->getID(), new QoreJniPrivateData(jobj));
            }
        }
        // an object that sandboxed code creates keeps it as its origin, also when the object belongs to another
        // Program (ex: an object of a class that another Program's class loader defined), so that the module's calls
        // of its methods for other code are governed by it (qore#7081); only once sandboxed code has used Java.  A
        // failure to resolve the sandbox counts as governed code: the object then keeps the record of the call site
        if (jni_java_thread_policy_strict()) {
            bool governed;
            try {
                governed = jni_restricting_sandbox_governs();
            } catch (...) {
                governed = true;
            }
            if (governed) {
                Env env;
                jni_origin_record(env, jobj, site);
            }
        }
    } catch (jni::Exception& e) {
        e.convert(xsink);
    }
}

static QoreValue exec_java_static_method(const QoreMethod& meth, BaseMethod* m, const QoreListNode* args,
        q_rt_flags_t rtflags, ExceptionSink* xsink) {
    // the jni context of the current Program: Qore has entered the class's source Program for the call of a static
    // method of a class that another Program loaded, and the thread is in the current Program, so its jni data cannot
    // be destroyed during the call; the Program of the class's namespace is not necessarily one that the thread is in
    // (ex: a call reference to a static method of a class imported into another Program) (qore#6485)
    QoreProgram* pgm = nullptr;
    // the Program of the calling code, for Java's calls into Qore during the call (qore#7023)
    JniJavaCallerScope caller(JniJavaCallerScope::callSite());
    // holds the global context Program, if it is the Program of the call (qore#6829)
    JniContextProgramHolder ctx_holder;
    try {
        // issue #3585: set context for external java threads; this attaches the thread to the JVM, which raises an
        // exception when the thread is cancelled or cannot be attached
        JniExternalProgramData::setContext(pgm, ctx_holder);
        return m->invokeStatic(args, pgm);
    } catch (jni::Exception& e) {
        e.convert(xsink);
        return QoreValue();
    }
}

static QoreValue exec_java_method(const QoreMethod& meth, BaseMethod* m, QoreObject* self, QoreJniPrivateData* jd,
        const QoreListNode* args, q_rt_flags_t rtflags, ExceptionSink* xsink) {
    // NOTE: Java base classes will have no Qore program context
    // always use the current object's Program, otherwise the wrong ClassLoader will be used
    QoreProgram* pgm = self->getProgram();
    // the Program of the calling code, recorded before the object's Program is entered: Java's calls into Qore
    // during the call are governed by the caller, not by the object's owner (qore#7023); the Java code of an object
    // of another Program that has a sandbox of its own (ex: a tenant's object that a host calls) reaches no Program:
    // it is neither the caller's code nor code that the object's sandbox governs as its caller
    JniJavaCallerRecord site = JniJavaCallerScope::callSite();
    QoreProgram* caller_pgm = site.pgm;
    bool deny = site.deny;
    if (!deny && pgm && pgm != caller_pgm) {
        QoreSandboxManagerHelper own(pgm);
        deny = jni_sandbox_restricts_io(own.get());
#ifdef _QORE_HAS_PROGRAM_LOST_SANDBOX
        // a Program that had a sandbox and lost it is not one that no sandbox restricts; asked after the sandbox was
        // read (see JniProgramSandboxes)
        deny = deny || qore_program_lost_sandbox(pgm);
#endif
    }
    // an object that sandboxed code created keeps it as its origin, which governs the Java code of the call when
    // trusted code calls it; for code that a restricting sandbox governs, an origin other than its own Program
    // reaches no Program, so that the object never gives one sandboxed Program another one's reach (qore#7081); held
    // for the call.  Only once an origin has been recorded
    JniJavaOrigin origin;
    if (!deny && jni_origins_recorded()) {
        try {
            Env env;
            jni_origin_get(env, jd->getObject(), origin);
            if (origin.found) {
                if (origin.deny) {
                    deny = true;
                } else if (origin.pgm != caller_pgm) {
                    // a failure to resolve the sandbox counts as governed code
                    bool governed;
                    try {
                        governed = jni_restricting_sandbox_governs();
                    } catch (...) {
                        governed = true;
                    }
                    if (governed) {
                        deny = true;
                    } else {
                        caller_pgm = origin.pgm;
                    }
                }
            }
        } catch (jni::Exception& e) {
            e.convert(xsink);
            return QoreValue();
        }
    }
    // the Program of the object's origin is not known to run code on the thread
    JniJavaCallerScope caller(caller_pgm, deny, site.running && caller_pgm == site.pgm);
    // holds the global context Program, if it is the Program of the call (qore#6829)
    JniContextProgramHolder ctx_holder;
    try {
        // issue #3585: set context for external java threads; this attaches the thread to the JVM, which raises an
        // exception when the thread is cancelled or cannot be attached; attached before the entry below, so that a
        // thread's first attach sets its Java context to the caller's Program
        Env env;
        // issues qore#6183 and qore#6185: the call runs in the object's Program, which is entered first when it is not
        // the current one (see jni_enter_call_program()); its jni data is looked up only then, as the Program's
        // teardown can destroy the data of a Program that the thread is not in; the entry is left when epch is
        // destroyed, also when an exception propagates; a call within the object's Program costs only the comparison
        std::optional<JniProgramEntryHelper> epch;
        if (pgm && pgm != ::getProgram() && jni_enter_call_program(epch, pgm, xsink)) {
            return QoreValue();
        }
        JniExternalProgramData::setContext(env, pgm, ctx_holder);
        return m->invoke(jd->getObject(), args, pgm);
    } catch (jni::Exception& e) {
        e.convert(xsink);
        return QoreValue();
    }
}

[[maybe_unused]] static const char* access_str(ClassAccess a) {
    switch (a) {
        case Public: return "public";
        case Private: return "private";
        default: return "private:internal";
    }
}

//! Reads a Java static field for the %Qore static variable mirroring it
static QoreValue jni_static_field_get(const QoreClass& cls, const void* ptr, ExceptionSink* xsink) {
    BaseField* field = const_cast<BaseField*>(static_cast<const BaseField*>(ptr));
    // reading a field can initialize its class, which runs Java code (qore#7023)
    JniJavaCallerScope caller(JniJavaCallerScope::current());
    try {
        return field->getStatic(getProgram(), JniExternalProgramData::compatTypes());
    } catch (jni::Exception& e) {
        e.convert(xsink);
        return QoreValue();
    }
}

//! Writes a Java static field for the %Qore static variable mirroring it
static void jni_static_field_set(const QoreClass& cls, const void* ptr, QoreValue val, ExceptionSink* xsink) {
    BaseField* field = const_cast<BaseField*>(static_cast<const BaseField*>(ptr));
    ValueHolder holder(val, xsink);
    // writing a field can initialize its class, which runs Java code (qore#7023)
    JniJavaCallerScope caller(JniJavaCallerScope::current());
    try {
        field->setStatic(*holder, jni_get_context());
    } catch (jni::Exception& e) {
        e.convert(xsink);
    }
}

//! Refuses to write a Java final static field whose value could not be read when its class was created (qore#7985)
static void jni_static_final_field_set(const QoreClass& cls, const void* ptr, QoreValue val, ExceptionSink* xsink) {
    ValueHolder holder(val, xsink);
    QoreString fname;
    const_cast<BaseField*>(static_cast<const BaseField*>(ptr))->getName(fname);
    xsink->raiseException("JNI-ERROR", "cannot assign a value to Java final static field '%s' of class '%s'",
        fname.c_str(), cls.getName());
}

//! Releases the field held for a %Qore static variable mirroring a Java static field
static void jni_static_field_del(const QoreClass& cls, const void* ptr) {
    const_cast<BaseField*>(static_cast<const BaseField*>(ptr))->deref();
}

//! Returns true if the static initializer of a class runs on this thread, once a static field of the class was read
/** A read of a static field initializes the class, or waits for another thread that initializes it, except when the
    static initializer runs on the thread itself: the JVM then returns the value that the field has so far (ex: no
    value for a field that the static initializer sets later).  A class is built while its static initializer runs
    when the static initializer calls %Qore code that gets an object of the class or of a subclass, or that names the
    class.

    The class's status is read with JVMTI, which does not need a capability; if the JVM has no JVMTI (GetEnv()
    fails, which is kept for the life of the process), the class is taken as initialized, as before
*/
static bool jni_class_init_on_thread(jclass cls) {
    // a JVMTI environment lives as long as the JVM; GetEnv() needs no capability and works on any attached thread
    static jvmtiEnv* jvmti = []() -> jvmtiEnv* {
        jvmtiEnv* rv = nullptr;
        JavaVM* vm = Jvm::getVm();
        if (!vm || vm->GetEnv(reinterpret_cast<void**>(&rv), JVMTI_VERSION_1_0) != JNI_OK) {
            return nullptr;
        }
        return rv;
    }();
    if (!jvmti) {
        return false;
    }
    jint status = 0;
    if (jvmti->GetClassStatus(cls, &status) != JVMTI_ERROR_NONE) {
        return false;
    }
    // after a read of a static field, a class that is neither initialized nor failed is being initialized by this
    // thread
    return !(status & (JVMTI_CLASS_STATUS_INITIALIZED | JVMTI_CLASS_STATUS_ERROR | JVMTI_CLASS_STATUS_ARRAY
        | JVMTI_CLASS_STATUS_PRIMITIVE));
}

namespace {
//! The values of the Java static final fields that are read when they are used, by field and Program (qore#7703)
/** A static final field whose value could not be converted when its class was built is declared as a static variable
    that reads the field when it is used; the first value converted in a Program is kept, so that the variable has one
    value, as a constant has (ex: <tt>E::PLUS == E::PLUS</tt> for an enum constant with a body).  The values of a
    Program are released at its teardown, and those of a field when its class is deleted.
*/
QoreThreadLock jni_lazy_field_lock;
ForkAbandonedContainer<std::map<std::pair<const BaseField*, const QoreProgram*>, QoreValue>> jni_lazy_field_values;

//! Releases values taken out of jni_lazy_field_values
void jni_lazy_field_release(std::vector<QoreValue>& values) {
    if (values.empty()) {
        return;
    }
    ExceptionSink xsink;
    for (QoreValue& v : values) {
        v.discard(&xsink);
    }
    // an exception raised by the destructor of an object is reported, as at the end of a thread
    if (xsink) {
        xsink.handleExceptions();
    }
}
}

void jni_purge_lazy_field_values(const QoreProgram* pgm) {
    std::vector<QoreValue> values;
    {
        AutoLocker al(jni_lazy_field_lock);
        for (auto i = jni_lazy_field_values.begin(); i != jni_lazy_field_values.end();) {
            if (i->first.second == pgm) {
                values.push_back(i->second);
                i = jni_lazy_field_values.erase(i);
            } else {
                ++i;
            }
        }
    }
    jni_lazy_field_release(values);
}

//! Reads a Java static final field that could not be read when its class was built, for the %Qore static variable
//! mirroring it; the first value converted in a Program is kept (qore#7703)
/** The value is converted as the value of a constant is: without the compatibility types
*/
static QoreValue jni_static_final_lazy_field_get(const QoreClass& cls, const void* ptr, ExceptionSink* xsink) {
    BaseField* field = const_cast<BaseField*>(static_cast<const BaseField*>(ptr));
    QoreProgram* pgm = getProgram();
    const std::pair<const BaseField*, const QoreProgram*> key(field, pgm);
    {
        AutoLocker al(jni_lazy_field_lock);
        auto i = jni_lazy_field_values.find(key);
        if (i != jni_lazy_field_values.end()) {
            return i->second.refSelf();
        }
    }
    // reading a field can initialize its class, which runs Java code (qore#7023)
    JniJavaCallerScope caller(JniJavaCallerScope::current());
    QoreValue rv;
    try {
        rv = field->getStatic(pgm, false);
    } catch (jni::Exception& e) {
        e.convert(xsink);
        return QoreValue();
    }
    ValueHolder v(rv, xsink);
    {
        // a field read while the static initializer of its class runs on this thread has the value set so far, which
        // is returned and not kept: the field is read again until its class is initialized
        bool init_on_thread;
        try {
            Env env;
            LocalReference<jclass> dcls = env.callObjectMethod(field->getJavaObject(),
                Globals::methodFieldGetDeclaringClass, nullptr).as<jclass>();
            init_on_thread = jni_class_init_on_thread(dcls);
        } catch (jni::Exception& e) {
            e.convert(xsink);
            return QoreValue();
        }
        if (init_on_thread) {
            return v.release();
        }
    }
    std::vector<QoreValue> unused;
    {
        AutoLocker al(jni_lazy_field_lock);
        auto i = jni_lazy_field_values.find(key);
        if (i != jni_lazy_field_values.end()) {
            // another thread converted the value first: its value is the field's; the slot is added before the
            // value is released from its holder, so that the value is not leaked if the slot cannot be added
            unused.emplace_back();
            unused.back() = v.release();
            rv = i->second.refSelf();
        } else {
            // the entry is added in its own statement, before the reference is taken, so that no reference is
            // taken if it cannot be added (in one expression, C++17 evaluates the right operand of = first)
            auto ni = jni_lazy_field_values.emplace(key, QoreValue()).first;
            ni->second = v->refSelf();
            rv = v.release();
        }
    }
    jni_lazy_field_release(unused);
    return rv;
}

//! Releases the field held for a %Qore static variable mirroring a Java static final field read when it is used,
//! with its values (qore#7703)
static void jni_static_final_lazy_field_del(const QoreClass& cls, const void* ptr) {
    const BaseField* field = static_cast<const BaseField*>(ptr);
    std::vector<QoreValue> values;
    {
        AutoLocker al(jni_lazy_field_lock);
        for (auto i = jni_lazy_field_values.begin(); i != jni_lazy_field_values.end();) {
            if (i->first.first == field) {
                values.push_back(i->second);
                i = jni_lazy_field_values.erase(i);
            } else {
                ++i;
            }
        }
    }
    jni_lazy_field_release(values);
    const_cast<BaseField*>(field)->deref();
}

#ifdef _QORE_HAS_BUILTIN_MEMBER_ACCESSORS
//! Reads a Java instance field of the Java object of a %Qore object for the member mirroring it
static QoreValue jni_field_get(QoreObject* self, AbstractPrivateData* data, const char* member, const void* ptr,
        ExceptionSink* xsink) {
    BaseField* field = const_cast<BaseField*>(static_cast<const BaseField*>(ptr));
    // the Program of the calling code, for Java code that the access runs (qore#7023)
    JniJavaCallerScope caller(JniJavaCallerScope::current());
    try {
        return field->get(static_cast<QoreJniPrivateData*>(data)->getObject(), getProgram(),
            JniExternalProgramData::compatTypes());
    } catch (jni::Exception& e) {
        e.convert(xsink);
        return QoreValue();
    }
}

//! Writes a Java instance field of the Java object of a %Qore object for the member mirroring it
static void jni_field_set(QoreObject* self, AbstractPrivateData* data, const char* member, const void* ptr,
        QoreValue val, ExceptionSink* xsink) {
    BaseField* field = const_cast<BaseField*>(static_cast<const BaseField*>(ptr));
    // the Program of the calling code, for Java code that the access runs (qore#7023)
    JniJavaCallerScope caller(JniJavaCallerScope::current());
    try {
        field->set(static_cast<QoreJniPrivateData*>(data)->getObject(), val, jni_get_context());
    } catch (jni::Exception& e) {
        e.convert(xsink);
    }
}

//! Releases the field held for a %Qore member mirroring a Java instance field
static void jni_field_del(const void* ptr) {
    const_cast<BaseField*>(static_cast<const BaseField*>(ptr))->deref();
}
#endif

void QoreJniClassMap::doFields(JniQoreClass& qc, jni::Class* jc, QoreProgram* pgm) {
    Env env;

    printd(LogLevel, "QoreJniClassMap::doFields() %s qc: %p jc: %p\n", qc.getName(), &qc, jc);

    LocalReference<jobjectArray> fArray = jc->getDeclaredFields();
    // set once a static final field was read: if the static initializer of the class runs on this thread, the static
    // final fields have the values set so far and are read when they are used instead (ex: the static initializer
    // calls Qore code that gets an object of the class, whose class is built in it)
    std::optional<bool> init_on_thread;
    for (jsize i = 0, e = env.getArrayLength(fArray); i < e; ++i) {
        // get Field object
        LocalReference<jobject> f = env.getObjectArrayElement(fArray, i);

        SimpleRefHolder<BaseField> field(new BaseField(f, jc));

        QoreString fname;
        field->getName(fname);

        // Skip synthetic fields (Kotlin/compiler-generated)
        if (field->isSynthetic()) {
            printd(LogLevel, "+ skipping synthetic field %s.%s\n", qc.getName(), fname.c_str());
            continue;
        }

        // the name of the Qore member, static variable or constant would be cut at a NUL character, which the JVM
        // allows in a field name (qore#6738)
        jni_check_name(fname.c_str(), fname.size(), "Java field name", "Java field names");

        // the declared type accepts every value read from the field, including no value for a field of a reference
        // type (see getQoreType()), as Qore checks the value read from a field against its declared type
        const QoreTypeInfo* fieldTypeInfo = field->getQoreTypeInfo(*this, pgm);

        if (field->isStatic()) {
            printd(LogLevel, "+ adding static field %s %s %s.%s (%s)\n", access_str(field->getAccess()),
                typeInfoGetName(fieldTypeInfo), qc.getName(), fname.c_str(), field->isFinal() ? "const" : "var");

            if (field->isFinal()) {
                // a final field whose value cannot be read or converted does not make the class fail: the class can
                // already be used by classes built in the meantime (ex: its subclasses, made for the types of its
                // members), which would keep it if it were not published (qore#7985); the field is then read when it
                // is used, which raises the error of the value then
                QoreValue v;
                bool read = !init_on_thread || !*init_on_thread;
                if (read) {
                    try {
                        // the value cannot use the partial class of another class being built on the thread; the
                        // field is then read when it is used, once the classes are published (qore#7703)
                        JniConstantValueScope constant_scope(jni_current_class_build);
                        v = field->getStatic(pgm, false);
                    } catch (jni::Exception& e) {
                        printd(LogLevel, "QoreJniClassMap::doFields() %s.%s: the value cannot be read; the field is "
                            "read when it is used\n", qc.getName(), fname.c_str());
                        e.ignore();
                        read = false;
                    }
                }
                if (read && !init_on_thread) {
                    init_on_thread = jni_class_init_on_thread(jc->getJavaObject());
                    if (*init_on_thread) {
                        printd(LogLevel, "QoreJniClassMap::doFields() %s: the static initializer of the class runs on "
                            "this thread; its static final fields are read when they are used\n", qc.getName());
                        ExceptionSink xsink;
                        v.discard(&xsink);
                        v = QoreValue();
                        // an exception raised by the destructor of an object is reported, as at the end of a thread
                        if (xsink) {
                            xsink.handleExceptions();
                        }
                        read = false;
                    }
                }
                if (read) {
                    // a null field is a constant with no value; as its type cannot be derived from its value, it is
                    // declared with the field's type, which accepts no value for a field of a reference type, while
                    // the type of a constant holding a value is the type of the value
                    qc.addBuiltinConstant(fname.c_str(), v, field->getAccess(),
                        v.isNothing() ? fieldTypeInfo : nullptr);
                } else {
                    // the value is read when the variable is first used in a Program, and kept, as the value of a
                    // constant is (qore#7703)
                    field->ref();
                    qc.addBuiltinStaticVarWithAccessors(fname.c_str(), field->getAccess(), fieldTypeInfo,
                        jni_static_final_lazy_field_get, jni_static_final_field_set, *field,
                        jni_static_final_lazy_field_del);
                }
            } else {
                // a mutable Java field is read and written through accessors: a copy of its value taken here would
                // diverge from the field as soon as either side changed it
                field->ref();
                qc.addBuiltinStaticVarWithAccessors(fname.c_str(), field->getAccess(), fieldTypeInfo,
                    jni_static_field_get, jni_static_field_set, *field, jni_static_field_del);
            }
        } else if (!qc.findLocalMember(fname.c_str())) {
            printd(LogLevel, "+ adding field %s %s %s.%s\n", access_str(field->getAccess()),
                typeInfoGetName(fieldTypeInfo), qc.getName(), fname.c_str());
#ifdef _QORE_HAS_BUILTIN_MEMBER_ACCESSORS
            // the value is held only by the Java object: every read and write of the member goes to the Java field,
            // so the member never holds a copy that diverges from the field
            field->ref();
            qc.addBuiltinMemberWithAccessors(fname.c_str(), field->getAccess(), fieldTypeInfo, jni_field_get,
                jni_field_set, *field, jni_field_del);
#else
            qc.addMember(fname.c_str(), field->getAccess(), fieldTypeInfo);
#endif
        }
    }
}

// the Programs that have jni data: a Program's data is registered when it is created and unregistered when it is
// destroyed, which the Program's teardown does without the Program's lock once no other thread is in the Program;
// hasProgramData() tells a thread that is not in a Program whether its data still exists without reading the
// Program's external data, which the teardown can be destroying at the same time
// a plain mutex: the lock is held only for a hash lookup, and an uncontended mutex costs less than a shared one;
// the registry is created on first use and never destroyed, so that a Program's data destroyed during the process's
// static destruction (after this file's statics) can still unregister
namespace {
struct JniProgramDataRegistry {
    std::mutex lock;
    //! the jni data of each Program; the data is valid while it is registered, as its destructor unregisters it first
    std::unordered_multimap<const QoreProgram*, JniExternalProgramData*> pgms;
};

JniProgramDataRegistry& jni_pgm_data() {
    static JniProgramDataRegistry& reg = *new JniProgramDataRegistry;
    return reg;
}
}  // namespace

#ifdef DEBUG
std::mutex& jni_dbg_program_registry_lock() {
    return jni_pgm_data().lock;
}
#endif

// The registry is not used at all in a child process created with fork(), by any of the child's threads: a thread of the
// parent can have held its lock, or been changing it, at the fork.  No Program can be reached from Java there, so a
// lookup finds no jni data, and the data of a Program is destroyed without being removed from it.
static void jni_pgm_data_register(const QoreProgram* pgm, JniExternalProgramData* jpc) {
    if (Jvm::isForkedChild()) {
        return;
    }
    JniProgramDataRegistry& reg = jni_pgm_data();
    std::lock_guard<std::mutex> guard(reg.lock);
    reg.pgms.emplace(pgm, jpc);
}

static void jni_pgm_data_unregister(const QoreProgram* pgm, JniExternalProgramData* jpc) {
    if (Jvm::isForkedChild()) {
        return;
    }
    JniProgramDataRegistry& reg = jni_pgm_data();
    std::lock_guard<std::mutex> guard(reg.lock);
    auto range = reg.pgms.equal_range(pgm);
    for (auto i = range.first; i != range.second; ++i) {
        if (i->second == jpc) {
            reg.pgms.erase(i);
            break;
        }
    }
}

bool JniExternalProgramData::clearCompilationCache(const QoreProgram* pgm) {
    if (Jvm::isForkedChild()) {
        return false;
    }
    JniProgramDataRegistry& reg = jni_pgm_data();
    // the data is kept alive by the lock, as its destructor, which can run at the same time, unregisters it first
    std::lock_guard<std::mutex> guard(reg.lock);
    auto range = reg.pgms.equal_range(pgm);
    if (range.first == range.second) {
        return false;
    }
    for (auto i = range.first; i != range.second; ++i) {
        i->second->clearCompilationCache();
    }
    return true;
}

#ifdef DEBUG
int64 JniExternalProgramData::getCompilationCacheSizeForTest(const QoreProgram* pgm) {
    if (Jvm::isForkedChild()) {
        return -1;
    }
    JniProgramDataRegistry& reg = jni_pgm_data();
    std::lock_guard<std::mutex> guard(reg.lock);
    auto range = reg.pgms.equal_range(pgm);
    if (range.first == range.second) {
        return -1;
    }
    int64 rv = 0;
    for (auto i = range.first; i != range.second; ++i) {
        rv += (int64)i->second->getCompilationCacheSizeForTest();
    }
    return rv;
}
#endif

jobject JniExternalProgramData::getProgramClassLoader(JNIEnv* e, const QoreProgram* pgm) noexcept {
    if (Jvm::isForkedChild()) {
        return nullptr;
    }
    try {
        JniProgramDataRegistry& reg = jni_pgm_data();
        // the data is kept alive by the lock, as its destructor, which can run at the same time, unregisters it first
        std::lock_guard<std::mutex> guard(reg.lock);
        auto range = reg.pgms.equal_range(pgm);
        for (auto i = range.first; i != range.second; ++i) {
            jobject loader = i->second->getClassLoader();
            if (loader) {
                jobject rv = e->NewLocalRef(loader);
                if (e->ExceptionCheck()) {
                    e->ExceptionClear();
                    return nullptr;
                }
                return rv;
            }
        }
    } catch (...) {
    }
    return nullptr;
}

bool JniExternalProgramData::hasProgramData(const QoreProgram* pgm) {
    if (Jvm::isForkedChild()) {
        return false;
    }
    JniProgramDataRegistry& reg = jni_pgm_data();
    std::lock_guard<std::mutex> guard(reg.lock);
    return reg.pgms.find(pgm) != reg.pgms.end();
}

void jni_enter_program_for_class_add(std::optional<JniProgramEntryHelper>& epch, QoreProgram* pgm,
        ExceptionSink& xsink) {
    assert(pgm);
    assert(!xsink);
    if (pgm == ::getProgram()) {
        return;
    }
    // the entry keeps a pointer to the caller's sink, which it uses when it is left
    epch.emplace(&xsink, pgm);
    if (xsink) {
        // the entry is left by the caller's unwinding, after the exceptions have been taken from the sink, as when
        // the caller held the entry itself
        throw XsinkException(xsink);
    }
}

// the error of a Program pointer received from Java whose Program has been deleted
static constexpr const char* JAVA_PROGRAM_DELETED = "the Qore Program of the Java class loader has been deleted";
// the error of a Program pointer received from Java that names a Program other than the one of the calling code, when
// the calling code is governed by a sandbox (qore#6845)
static constexpr const char* JAVA_PROGRAM_NOT_GOVERNED = "Java code called by code that a sandbox governs cannot call "
    "into a Qore Program other than the one of the calling code";
// the error of a call from Java into Qore made by a Java object or closure whose origin cannot be determined, once
// sandboxed code has used Java in the process (qore#7081)
static constexpr const char* JNI_UNKNOWN_ORIGIN_ERR = "JNI-SANDBOX-ERROR";
static constexpr const char* JNI_UNKNOWN_ORIGIN_DESC = "a Java object or closure whose origin cannot be determined "
    "cannot call into Qore once sandboxed code has used Java; use a Qore closure controlled by the calling Program";

bool jni_sandbox_restricts_io(const QoreSandboxManager* sm) {
    // a sandbox that refuses uncontrolled APIs restricts its code as well: Java code that trusted code put into its
    // Program (ex: with define-class) must not get the host's authority (qore#7041)
    return sm && (sm->filesystemRestricts() || sm->networkRestricts() || !sm->getUncontrolledApiPolicy());
}

bool jni_restricting_sandbox_governs() {
    // a sandbox that restricts nothing (ex: one that a host attaches to trusted code only for its interrupts or its
    // resource limits, and that allows uncontrolled APIs) does not make its code sandboxed (qore#7041); resolved for the
    // governing sandbox, through a policy barrier or a system-policy capability, which do not make sandboxed code
    // trusted
    QoreSandboxManagerHelper governing(QoreSandboxManagerHelper::All);
    return jni_sandbox_restricts_io(governing.get());
}

// returns true if the current thread runs in (has entered) the given Program, which then cannot be deleted while the
// thread's call uses it
static bool jni_thread_in_program(const QoreProgram& pgm) {
    ReferenceHolder<QoreListNode> tids(pgm.getThreadList(), nullptr);
    if (!tids) {
        return false;
    }
    int64 tid = q_gettid();
    for (size_t i = 0, e = tids->size(); i < e; ++i) {
        if (tids->retrieveEntry(i).getAsBigInt() == tid) {
            return true;
        }
    }
    return false;
}

QoreProgram* jni_calling_code_program(QoreProgram* pgm, bool& known) noexcept {
    known = true;
#ifdef QORE_HAVE_CALLER_PROGRAM
    // only the current Program can be library code that the call chain resolves
    if (!pgm || pgm != ::getProgram()) {
        return pgm;
    }
    try {
        // the caller Program is the current Program unless it is a module's (library code), or unless the call chain
        // does not identify the code that the library code serves
        QoreProgram* caller = qore_get_caller_program();
        if (caller == pgm || !jni_restricting_sandbox_governs()) {
            return pgm;
        }
        // only a caller that this thread runs in: a caller that the call chain names for work that was handed to this
        // thread (a thread or a task that the library code started) is not held by the thread, and can be deleted
        // while the module uses it
        if (caller && jni_thread_in_program(*caller)) {
            return caller;
        }
    } catch (...) {
        // the sandbox could not be resolved: fails closed
    }
    known = false;
    return nullptr;
#else
    return pgm;
#endif
}

// the error of state that the module would place for library code that a sandbox governs whose caller is not known
static constexpr const char* JNI_CALLER_NOT_KNOWN = "the Program of library code that a sandbox governs cannot hold "
    "Java state for its caller, which is not known";

QoreProgram* jni_calling_code_program_for_state(QoreProgram* pgm) {
    bool known;
    QoreProgram* rv = jni_calling_code_program(pgm, known);
    if (!known) {
        throw BasicException(JNI_CALLER_NOT_KNOWN);
    }
    return rv;
}

namespace {
//! the record of the %Qore code that made the innermost call from %Qore into Java on the thread (qore#7023)
thread_local JniJavaCallerRecord jni_java_caller;
//! the record that the innermost call from Java into %Qore on the thread cleared: the caller of the Java code that
//! called into %Qore, which supplies the values that the call converts
thread_local JniJavaCallerRecord jni_java_supplier;

//! true once code that a sandbox governs has called Java in the process (qore#7023)
std::atomic<bool> jni_governed_java_used{false};

//! the depth of the attachments of the thread to Qore by the module (the thread is one that Java started)
thread_local int jni_java_thread_depth = 0;
}

JniJavaCallerScope::JniJavaCallerScope(QoreProgram* pgm, bool deny, bool running) : prev(jni_java_caller) {
    jni_java_caller.set = true;
    jni_java_caller.deny = deny;
    jni_java_caller.pgm = deny ? nullptr : pgm;
    jni_java_caller.running = running && jni_java_caller.pgm;
    // the first call into Java by code that a sandbox governs: from then on, a Java thread whose Qore caller is not
    // known can have been handed work by such code (see jni_governed_caller_reaches()); a failure to resolve the
    // sandbox counts as such a call
    if (!jni_governed_java_used.load(std::memory_order_relaxed)) {
        try {
            if (jni_restricting_sandbox_governs()) {
                jni_governed_java_used.store(true, std::memory_order_release);
            }
        } catch (...) {
            jni_governed_java_used.store(true, std::memory_order_release);
        }
    }
}

JniJavaCallerScope::JniJavaCallerScope(ClearTag) : prev(jni_java_caller), prev_supplier(jni_java_supplier),
        clearing(true) {
    jni_java_supplier = jni_java_caller;
    jni_java_caller = JniJavaCallerRecord();
}

JniJavaCallerScope::JniJavaCallerScope(const JniJavaCallerRecord& rec)
        : JniJavaCallerScope(rec.pgm, rec.deny, rec.running) {
    jni_java_caller.owner = rec.owner && jni_java_caller.pgm;
}

JniJavaCallerScope::~JniJavaCallerScope() {
    jni_java_caller = prev;
    if (clearing) {
        jni_java_supplier = prev_supplier;
    }
}

JniJavaCallerRecord jni_java_caller_owner() {
    if (jni_java_caller.set || jni_java_supplier.set) {
        JniJavaCallerRecord rv = jni_java_caller.set ? jni_java_caller : jni_java_supplier;
        // the owner is used after the call has ended; the closure that gets it holds its memory itself
        rv.running = false;
        rv.owner = false;
        return rv;
    }
    // no Qore code is known to have supplied the value (ex: Java code on a thread that Java started)
    JniJavaCallerRecord rv;
    rv.set = true;
    rv.deny = true;
    return rv;
}

void jni_set_java_thread_policy_strict() {
    jni_governed_java_used.store(true, std::memory_order_release);
}

bool jni_java_thread_policy_strict() {
    return jni_governed_java_used.load(std::memory_order_acquire);
}

void jni_java_thread_attached(bool attached) {
    if (attached) {
        ++jni_java_thread_depth;
    } else if (jni_java_thread_depth) {
        --jni_java_thread_depth;
    }
}

namespace {
//! Pushed for a moment to read the innermost frame of the thread's call stack (see JniJavaCallerScope::callSite())
class JniCallSiteProbe : public QoreExternalRuntimeStackLocationHelper {
public:
    //! returns the frame that was innermost when this location was pushed, or nullptr
    DLLLOCAL const QoreStackLocation* previous() const {
        return stack_next;
    }

    DLLLOCAL virtual const std::string& getCallName() const override {
        static const std::string name = "<jni call site>";
        return name;
    }

    DLLLOCAL virtual qore_call_t getCallType() const override {
        return CT_BUILTIN;
    }

    DLLLOCAL virtual const QoreProgramLocation& getLocation() const override {
        static const QoreExternalProgramLocationWrapper loc("<jni call site>", -1, -1);
        return loc.get();
    }
};
}

// the record of the calling code whose Program is \a pgm: for library code that a sandbox governs, the code that the
// library code serves, and a record that reaches no Program if that is not known (qore#7394)
static JniJavaCallerRecord jni_calling_code_record(QoreProgram* pgm) {
    bool known;
    JniJavaCallerRecord rv;
    rv.set = true;
    rv.pgm = jni_calling_code_program(pgm, known);
    rv.deny = !known;
    // the Program that library code serves is not taken for the one whose code runs
    rv.running = known && rv.pgm && rv.pgm == pgm;
    return rv;
}

JniJavaCallerRecord JniJavaCallerScope::callSite() {
    return jni_calling_code_record(callSiteFrame());
}

JniJavaCallerRecord JniJavaCallerScope::current() {
    return jni_calling_code_record(::getProgram());
}

//! Returns the Program whose code creates a compiler without a class loader (qore#10386)
/** @param site the record of the call site

    @return the Program, or nullptr if it is not known for code that no restricting sandbox governs

    @throw BasicException a restricting sandbox governs the call, and the calling code has no Program of its own that is
    known
*/
static QoreProgram* jni_compiler_call_program(const JniJavaCallerRecord& site) {
    if (site.deny) {
        throw BasicException(JNI_CALLER_NOT_KNOWN);
    }
    bool governed;
    try {
        governed = jni_restricting_sandbox_governs();
    } catch (...) {
        // fail closed if the sandbox cannot be resolved
        governed = true;
    }
    if (site.pgm) {
        // qore#7394: never create or use JNI state on a shared module Program for a sandboxed caller; when the
        // compiler class was imported by another Program, ::getProgram() is that Program rather than site.pgm, so
        // jni_calling_code_program() did not resolve a module site.pgm via qore_get_caller_program()
        if (governed && site.pgm->getParseOptions().hasAny(QoreParseOptions(PO_IN_MODULE))) {
            throw BasicException(JNI_CALLER_NOT_KNOWN);
        }
        return site.pgm;
    }
    // no Program is known for the calling code: for code that a restricting sandbox governs, the class loader of the
    // Program that imported the compiler must not be used instead
    if (governed) {
        throw BasicException(JNI_CALLER_NOT_KNOWN);
    }
    // When callSite() returns no Program for trusted code (ex: top-level code run through Program::run(), whose
    // builtin frame records the parent Program), the innermost builtin frame still records the Program of the code
    // that made the constructor call.
    JniCallSiteProbe probe;
    const QoreStackLocation* frame = probe.previous();
    return frame ? frame->getProgram() : nullptr;
}

QoreProgram* JniJavaCallerScope::callSiteFrame() {
#ifdef _QORE_HAS_BUILTIN_CALL_SITE_PROGRAM
    // the Program of the code at the call site of the innermost builtin call, also when that code was called directly
    // by another Program, which the frame of the call does not name (qore#7028)
    return qore_get_builtin_call_site_program();
#endif
    // the frame of the builtin call (the Java method, constructor or function of the module) is innermost: libqore
    // records in it the Program of the code that made the call, also when the call has entered the Program of the
    // class (a Java class of another Program), which neither the current Program nor the Program context of the call
    // then names.  For such a call made by code that another Program called directly (ex: a closure), libqore records
    // the Program that called that code instead, as the Program context of the call names it; without the call-site
    // API above, that case is judged with that Program (qore#7028)
    JniCallSiteProbe probe;
    const QoreStackLocation* frame = probe.previous();
    // without a frame or a Program in it, no Program is recorded, which reaches none when a sandbox governs the call
    return frame ? frame->getProgram() : nullptr;
}

//! The sandboxes that decide if a Program is sandboxed (see jni_program_sandboxed()), with a reference to each
/** They are read when the object is made, and decided on and released later, when the Program can be gone
*/
class JniProgramSandboxes {
public:
    DLLLOCAL explicit JniProgramSandboxes(QoreProgram* p) : own(p) {
#ifdef _QORE_HAS_PROGRAM_CREATOR_SANDBOX
        // the sandbox of the code that created or changed the Program counts with the same rule as its own: a sandbox
        // of its own that restricts nothing does not hide a restricting one of its creator, and a creator's sandbox
        // that restricts nothing (trusted code with a sandbox only for its interrupts or limits) does not make it
        // sandboxed.  Both of the creator's managers are checked, and either can be null: the governing one walks out
        // to a sandboxed caller through a policy barrier or a system-policy capability, where the policy one resolves
        // to the system's policy, so a Program that trusted code created for a sandboxed caller stays sandboxed
        // (qore#7028)
        QoreSandboxManager* policy = nullptr;
        creator = qore_program_get_creator_sandbox(p, &policy);
        creator_policy = policy;
#endif
#ifdef _QORE_HAS_PROGRAM_LOST_SANDBOX
        // asked after the sandboxes were read, so that one that is released meanwhile is found or known to be lost
        lost = qore_program_lost_sandbox(p);
#endif
    }

    //! Returns true if one of the sandboxes restricts its code, or if the Program had a sandbox and has none any more
    /** A Program loses its sandboxes in its deletion, in which code of it can still run, or when the host removes its
        own one: its code was made for a sandbox, and is not taken for that of a Program that never had any
    */
    DLLLOCAL bool restricted() const {
        return lost || jni_sandbox_restricts_io(own.get())
#ifdef _QORE_HAS_PROGRAM_CREATOR_SANDBOX
            || jni_sandbox_restricts_io(*creator) || jni_sandbox_restricts_io(*creator_policy)
#endif
            ;
    }

private:
    QoreSandboxManagerHelper own;
#ifdef _QORE_HAS_PROGRAM_CREATOR_SANDBOX
    SimpleRefHolder<QoreSandboxManager> creator;
    SimpleRefHolder<QoreSandboxManager> creator_policy;
#endif
    //! true if the Program had a sandbox and has none any more; only a Qore library with qore_program_lost_sandbox()
    //! tells it
    bool lost = false;
};

//! Returns true if the Program \a p, whose memory the caller keeps, is sandboxed
/** A Program is sandboxed if its own sandbox restricts (jni_sandbox_restricts_io()), or if the sandbox of the code
    that created or changed it does (a Program that a tenant created), which only a Qore library with
    qore_program_get_creator_sandbox() tells (qore#7023, qore#7028).  One that had a sandbox and has none any more is
    sandboxed as well
*/
static bool jni_program_sandboxed(QoreProgram* p) {
    return JniProgramSandboxes(p).restricted();
}

//! Returns true if the Program pointer \a ptr that Java gave names a sandboxed Program (see jni_program_sandboxed())
/** The pointer can name a Program that has been deleted, so it is used only if it is found among the Programs with jni
    data.  A pointer that is not found counts as sandboxed: the code of its classes is not known to be trusted
*/
static bool jni_program_ptr_sandboxed(jlong ptr) {
    // Java does not run in a child process created with fork(); fails closed
    if (Jvm::isForkedChild()) {
        return true;
    }
    QoreProgram* p = reinterpret_cast<QoreProgram*>(ptr);
    {
        JniProgramDataRegistry& reg = jni_pgm_data();
        std::lock_guard<std::mutex> guard(reg.lock);
        if (reg.pgms.find(p) == reg.pgms.end()) {
            return true;
        }
        p->depRef();
    }
    ON_BLOCK_EXIT([p] () { p->depDeref(); });
    return jni_program_sandboxed(p);
}

#if defined(_QORE_HAS_PROGRAM_CREATOR_SANDBOX) && defined(_QORE_HAS_EXTERNAL_PROGRAM_HOLD) \
    && defined(QORE_HAVE_DECLARATION_VALUES_FOR_CHECK) && defined(_QORE_HAS_PROGRAM_LOST_SANDBOX)
//! defined if libqore can tell whether the owner of a Java closure is sandboxed (see jni_owner_sandboxed())
#define JNI_HAVE_OWNER_SANDBOX_CHECK 1

//! Returns true if the owner of a Java closure is sandboxed or was deleted
/** The closure keeps the memory of the owner.  The hold keeps the sandboxes of the owner against its deletion by
    another thread.  The thread that deletes the owner takes no hold, and runs code in the destructors of the objects
    that the owner releases: an owner whose data is being released counts as deleted, and one that has lost its
    sandboxes counts as sandboxed (see JniProgramSandboxes)
*/
static bool jni_owner_sandboxed(QoreProgram* pgm) {
#ifdef DEBUG
    // a test gate that runs code before the owner is held
    if (dbg_jni_context_gate_set.load(std::memory_order_acquire)) {
        dbg_jni_run_context_gate(DbgJniGatePoint::Owner);
    }
#endif
    // declared before the hold: the sandboxes are decided on and released after it, and it can raise exceptions when it
    // is released
    std::optional<JniProgramSandboxes> sandboxes;
    ExceptionSink xsink;
    // the deletion of the owner by another thread waits for this block: it only reads, waits for nothing itself, and
    // runs no code of Java or Qore
    try {
        QoreExternalProgramHold hold(&xsink, pgm);
        if (xsink) {
            // the deletion of the Program has started
            xsink.clear();
            return true;
        }
#ifdef DEBUG
        // a test gate that runs code while the owner is held
        if (dbg_jni_context_gate_set.load(std::memory_order_acquire)) {
            dbg_jni_run_context_gate(DbgJniGatePoint::OwnerHeld);
        }
#endif
        // the values are not used: only the object tells if the release of the data of a Program has started
        ReferenceHolder<QoreListNode> values(new QoreListNode(autoTypeInfo), nullptr);
        QoreDeclarationValuesForCheck data(**values);
        if (data.holdProgram(pgm)) {
            return true;
        }
        sandboxes.emplace(pgm);
    } catch (std::bad_alloc&) {
        return true;
    }
    return sandboxes->restricted();
}
#endif

//! Returns true if the Program of the record \a rec is sandboxed, or if that is not known (see jni_program_sandboxed())
/** The Program of a record of code that runs (JniJavaCallerRecord::running) does not need jni data: a Program that never
    used the jni module itself can call the methods of the Java objects of other Programs, and is as trusted as its
    sandbox and that of its creator say, which it keeps as long as its code runs.  The owner of a Java closure
    (JniJavaCallerRecord::owner) can be deleted at any time: a deleted one counts as sandboxed, and another one is held
    against its deletion while its sandboxes are read, as its deletion releases them before the Program leaves the
    registry of Programs.  Without jni data, any other Program counts as sandboxed, as it can have been deleted, and so
    does one that has no references any more.  With a Qore library that does not tell the sandbox of the
    creator, every Program without jni data counts as sandboxed; with one that does, no such sandbox means that code
    that no sandbox governed created the Program
*/
static bool jni_recorded_program_sandboxed(const JniJavaCallerRecord& rec) {
#ifdef _QORE_HAS_PROGRAM_CREATOR_SANDBOX
    // Java does not run in a child process created with fork(); fails closed
    if (rec.running && !Jvm::isForkedChild()
        && QoreProgram::resolveProgramId(rec.pgm->getProgramId()) == rec.pgm) {
        return jni_program_sandboxed(rec.pgm);
    }
#ifdef JNI_HAVE_OWNER_SANDBOX_CHECK
    if (rec.owner && !Jvm::isForkedChild()) {
        // the hold needs a thread of Qore; a call of a closure is made on one
        return !is_valid_qore_thread() || jni_owner_sandboxed(rec.pgm);
    }
#endif
#endif
    return jni_program_ptr_sandboxed(reinterpret_cast<jlong>(rec.pgm));
}

#ifdef DEBUG
bool dbg_jni_check_recorded_program(QoreProgram* pgm, bool running, bool owner) {
    JniJavaCallerRecord rec;
    rec.set = true;
    rec.pgm = pgm;
    rec.running = running;
    rec.owner = owner;
    return jni_recorded_program_sandboxed(rec);
}
#endif

//! The pointer that QoreJavaApi.getStackProgramPtrs() adds when the code that made the call is not known (qore#7081)
static constexpr jlong JNI_UNKNOWN_ORIGIN_PTR = -2;
//! The pointer that QoreJavaApi.getStackProgramPtrs() adds when an adapter or a proxy made the call (qore#7081)
static constexpr jlong JNI_ADAPTER_ORIGIN_PTR = -3;

//! Returns how the Java code on the thread's stack reaches \a pgm (qore#7023, qore#7081)
/** Java code that a sandboxed Program defined (its classes, defined by its class loader or one derived from it) runs
    with the authority of the code that called it: a host that calls a method of a tenant's object, Java code of the
    host that calls a tenant's listener, a call reference to a static method of a tenant's class.  Such code reaches
    only its own Program, whatever the record of the call.  A Java object has no Program of its own, and one that is
    made only of the JDK's classes, of adapters or of proxies does the same whatever code made it: when such an object
    made the call (see QoreJavaApi.callOrigin()), the origin of the call is not known, and it reaches no Program.  The
    stack is walked only once code that a sandbox governs has called Java in the process (or with the strict policy
    of Java threads), as no sandboxed Program has Java code of its own, and no such object can have been made by
    sandboxed code, before

    @param pgm the Program that Java names
    @param rule the origin that the call requires (see JniOriginRule)

    @return JniReach::Reaches, JniReach::NotGoverned if Java code of a sandboxed Program other than \a pgm is on the
    stack, or JniReach::UnknownOrigin if the origin of the call is not known as \a rule requires
*/
static JniReach jni_stack_verdict(const QoreProgram* pgm, JniOriginRule rule) {
#ifdef DEBUG
    // a test fail point: the Java call below fails, and leaves its Java exception pending
    if (dbg_jni_fail_at(DbgJniFailPoint::GovernedStack)) {
        Env env(false);
        jni_throw_runtime_exception(*env, "DBG-JNI-FAIL-POINT: governed-stack");
        throw JavaException();
    }
#endif
    if (!jni_governed_java_used.load(std::memory_order_acquire)) {
        return JniReach::Reaches;
    }
    // a native method runs on a thread that is attached to the JVM; no Java context is set for it
    Env env(false);
    LocalReference<jlongArray> ptrs = env.callStaticObjectMethod(Globals::classQoreJavaApi,
        Globals::methodQoreJavaApiGetStackProgramPtrs, nullptr).as<jlongArray>();
    if (!ptrs) {
        // fail closed: the Java stack cannot be attributed
        return JniReach::NotGoverned;
    }
    jsize len = env.getArrayLength(ptrs);
    std::vector<jlong> v(len);
    if (len) {
        (*env)->GetLongArrayRegion(ptrs, 0, len, v.data());
        if ((*env)->ExceptionCheck()) {
            throw JavaException();
        }
    }
    bool unknown = false;
    for (jlong ptr : v) {
        if (ptr == JNI_UNKNOWN_ORIGIN_PTR) {
            unknown = unknown || rule == JniOriginRule::Calls;
            continue;
        }
        if (ptr == JNI_ADAPTER_ORIGIN_PTR) {
            unknown = unknown || rule != JniOriginRule::None;
            continue;
        }
        if (ptr != reinterpret_cast<jlong>(pgm) && jni_program_ptr_sandboxed(ptr)) {
            return JniReach::NotGoverned;
        }
    }
    return unknown ? JniReach::UnknownOrigin : JniReach::Reaches;
}

JniReach jni_governed_caller_verdict(const QoreProgram* pgm, JniOriginRule rule) {
    if (!jni_governed_caller_reaches_intern(pgm)) {
        return JniReach::NotGoverned;
    }
    return jni_stack_verdict(pgm, rule);
}

bool jni_class_loader_reachable(const QoreProgram* pgm) {
    return jni_governed_caller_verdict(pgm, JniOriginRule::None) == JniReach::Reaches;
}

void jni_check_class_loader_reach(const QoreProgram* pgm) {
    if (!jni_class_loader_reachable(pgm)) {
        throw BasicException(JAVA_PROGRAM_NOT_GOVERNED);
    }
}

bool jni_governed_caller_reaches(const QoreProgram* pgm) {
    return jni_governed_caller_verdict(pgm) == JniReach::Reaches;
}

void jni_throw_governed_refusal(JniReach verdict) {
    assert(verdict != JniReach::Reaches);
    if (verdict == JniReach::UnknownOrigin) {
        throw QoreJniException(JNI_UNKNOWN_ORIGIN_ERR, "%s", JNI_UNKNOWN_ORIGIN_DESC);
    }
    throw BasicException(JAVA_PROGRAM_NOT_GOVERNED);
}

bool jni_governed_caller_reaches_intern(const QoreProgram* pgm) {
    // a record that reaches no Program: Java code of a call that must not reach any (qore#7023)
    if (jni_java_caller.set && jni_java_caller.deny) {
        return false;
    }
    if (jni_restricting_sandbox_governs()) {
        // the Program of the code that made the innermost call into Java: a call of a Java method of an object of
        // another Program runs in the object's Program, which libqore also makes the Program context of the call
        // (qore#7023)
        if (jni_java_caller.set) {
            return pgm && pgm == jni_java_caller.pgm;
        }
        // no recorded call: the Program context of the call; the current Program can be the Program of the class of
        // a Java method that the code called; for library code, the Program of the code that it serves, and none if
        // that is not known (qore#7394)
        QoreProgram* code_pgm = qore_get_call_program_context();
        if (!code_pgm) {
            code_pgm = ::getProgram();
        }
        bool known;
        code_pgm = jni_calling_code_program(code_pgm, known);
        return pgm && pgm == code_pgm;
    }
    // a recorded caller that is a sandboxed Program (ex: the owner of a Java closure that runs in a trusted Program, on
    // a thread that no sandbox governs then) reaches only its own Program, once code that a sandbox governs has called
    // Java in the process, before which no such record can have been made
    if (jni_java_caller.set && jni_java_caller.pgm && pgm != jni_java_caller.pgm
        && jni_governed_java_used.load(std::memory_order_acquire)
        && jni_recorded_program_sandboxed(jni_java_caller)) {
        return false;
    }
    // Qore code that no sandbox governs, and a thread of Qore with no recorded call, reach any Program
    if (jni_java_caller.set || !jni_java_thread_depth) {
        return true;
    }
    // a thread that Java started, which no Qore code calls: its Qore caller is not known, and once code that a sandbox
    // governs has called Java in the process, such code can have created the thread or handed work to it (a pool
    // reuses its threads for the work of any caller), so it reaches no Program by a pointer; the callbacks that Qore
    // code hands to Java carry their own Program and sandbox (qore#7023)
    return !jni_governed_java_used.load(std::memory_order_acquire);
}

namespace {
//! true once an origin of a Java object has been recorded in the process (qore#7081)
std::atomic<bool> jni_origin_used{false};

//! the value that QoreJavaApi.setOrigin() records for an origin that reaches no Program
constexpr jlong JNI_ORIGIN_DENY = -1;
}

JniJavaOrigin::~JniJavaOrigin() {
    if (pgm) {
        pgm->depDeref();
    }
}

void jni_origin_record(Env& env, jobject obj, const JniJavaCallerRecord& rec) {
    if (!obj) {
        return;
    }
    // the ID, offset by one so that no origin is 0; a record that reaches no Program, or that names none, is denied
    jvalue jargs[2];
    jargs[0].l = obj;
    jargs[1].j = (rec.deny || !rec.pgm) ? JNI_ORIGIN_DENY : static_cast<jlong>(rec.pgm->getProgramId()) + 1;
    // set before the record, so that a lookup that races with it looks it up
    jni_origin_used.store(true, std::memory_order_release);
    env.callStaticVoidMethod(Globals::classQoreJavaApi, Globals::methodQoreJavaApiSetOrigin, &jargs[0]);
}

void jni_origin_record_handed_over(Env& env, jobject obj, const QoreObject* o) {
    if (!obj || !o || !jni_governed_java_used.load(std::memory_order_acquire)
        || !env.isInstanceOf(obj, Globals::classQoreClosureMarker)) {
        return;
    }
    // a Java closure whose Qore object belongs to a sandboxed Program; the objects of other Programs are not recorded,
    // as code that a host shares with sandboxed code is handed back to the host
    QoreProgram* pgm = o->getProgram();
    if (pgm && jni_program_ptr_sandboxed(reinterpret_cast<jlong>(pgm))) {
        JniJavaCallerRecord rec;
        rec.set = true;
        rec.pgm = pgm;
        jni_origin_record(env, obj, rec);
    }
}

bool jni_origins_recorded() {
    return jni_origin_used.load(std::memory_order_acquire);
}

void jni_origin_get(Env& env, jobject obj, JniJavaOrigin& rv) {
    assert(!rv.found && !rv.pgm);
    if (!obj || !jni_origin_used.load(std::memory_order_acquire)) {
        return;
    }
    jvalue jarg;
    jarg.l = obj;
    jlong origin = env.callStaticLongMethod(Globals::classQoreJavaApi, Globals::methodQoreJavaApiGetOrigin, &jarg);
    if (!origin) {
        return;
    }
    rv.found = true;
    if (origin < 0) {
        rv.deny = true;
        return;
    }
    // the Program is looked up by its ID among the Programs with jni data, and held: a Program that has been deleted
    // (or that has no jni data any more) is not found, and reaches no Program.  Known cost: the lookup scans the
    // registry, linearly in the number of Programs with jni data, under its lock; it is made only for an object that
    // has an origin, which only a process in which sandboxed code has used Java records
    qore_program_id_t id = static_cast<qore_program_id_t>(origin - 1);
    JniProgramDataRegistry& reg = jni_pgm_data();
    std::lock_guard<std::mutex> guard(reg.lock);
    for (auto& i : reg.pgms) {
        if (i.first->getProgramId() == id) {
            QoreProgram* p = const_cast<QoreProgram*>(i.first);
            p->depRef();
            rv.pgm = p;
            return;
        }
    }
    rv.deny = true;
}

void jni_check_governed_caller_reaches(const QoreProgram* pgm) {
    JniReach verdict = jni_governed_caller_verdict(pgm);
    if (verdict != JniReach::Reaches) {
        jni_throw_governed_refusal(verdict);
    }
}

void jni_check_governed_caller_reaches_for_class_loading(const QoreProgram* pgm) {
    JniReach verdict = jni_governed_caller_verdict(pgm, JniOriginRule::ClassLoading);
    if (verdict != JniReach::Reaches) {
        jni_throw_governed_refusal(verdict);
    }
}

QoreProgram* jni_java_api_fallback_program(const QoreProgram* pgm) {
    // for library code that a sandbox governs, the Program of the code that it serves: no fallback if that is not
    // known (qore#7394)
    bool known;
    QoreProgram* call_pgm = jni_calling_code_program(qore_get_call_program_context(), known);
    if (!call_pgm || call_pgm == pgm || !jni_governed_caller_reaches(call_pgm)) {
        return nullptr;
    }
    return call_pgm;
}

JniJavaProgramRef::JniJavaProgramRef(Env& env, ExceptionSink& xsink, jlong ptr, jobject loader,
        JniOriginRule rule) {
    acquire(env, ptr, loader, false, rule);
    if (!pgm) {
        return;
    }
    try {
        jni_enter_program_for_class_add(epch, pgm, xsink);
    } catch (...) {
        release();
        throw;
    }
}

JniJavaProgramRef::JniJavaProgramRef(Env& env, ExceptionSink& xsink, jlong ptr, bool callback) {
    acquire(env, ptr, nullptr, callback);
    if (!pgm) {
        return;
    }
    try {
        jni_enter_program_for_class_add(epch, pgm, xsink);
    } catch (...) {
        release();
        throw;
    }
}

JniJavaProgramRef::JniJavaProgramRef(Env& env, jlong ptr, jobject loader, JniOriginRule rule) {
    acquire(env, ptr, loader, false, rule);
}

void JniJavaProgramRef::acquire(Env& env, jlong ptr, jobject loader, bool callback, JniOriginRule rule) {
#ifdef DEBUG
    // a test can hold the thread here, once it has received the Program pointer from Java and before it uses it
    if (dbg_jni_java_program_ptr_hook_set.load(std::memory_order_acquire)) {
        dbg_jni_run_java_program_ptr_hook();
    }
#endif
    if (!ptr) {
        return;
    }
    // Java does not run in a child process created with fork(), and the registry is not used there
    if (Jvm::isForkedChild()) {
        throw ForkedChildException();
    }
    QoreProgram* p = reinterpret_cast<QoreProgram*>(ptr);
    {
        // a Program is registered while it has jni data, which its teardown destroys before it frees the Program: the
        // reference taken under the lock keeps its memory
        JniProgramDataRegistry& reg = jni_pgm_data();
        std::lock_guard<std::mutex> guard(reg.lock);
        if (reg.pgms.find(p) == reg.pgms.end()) {
            throw JavaProgramDeletedException(JAVA_PROGRAM_DELETED);
        }
        p->depRef();
    }
    pgm = p;
    try {
        // the Program found can have been created at the address of the deleted Program of the class loader, whose
        // pointer was cleared before the deleted Program was freed: the pointer must still be the class loader's
        LocalReference<jobject> current;
        if (!loader) {
            current = env.callStaticObjectMethod(Globals::classQoreURLClassLoader,
                Globals::methodQoreURLClassLoaderGetCurrent, nullptr);
            loader = current;
        }
        if (!loader || env.callLongMethod(loader, Globals::methodQoreURLClassLoaderGetPtr, nullptr) != ptr) {
            throw JavaProgramDeletedException(JAVA_PROGRAM_DELETED);
        }
        // Java code is not governed by a sandbox: for code that a sandbox governs, the Program must be the Program of
        // the calling code, which the sandbox governs; Java code then cannot run Qore code in another Program, such as
        // a Program of another tenant or the global Java context Program (qore#6845; see
        // jni_governed_caller_reaches())
        JniReach verdict = jni_governed_caller_verdict(p, rule);
        if (verdict != JniReach::Reaches) {
            // a callback runs in its own Program: the Program that Java named is not used (see the constructor)
            if (callback) {
                release();
                return;
            }
            jni_throw_governed_refusal(verdict);
        }
    } catch (...) {
        release();
        throw;
    }
}

void JniJavaProgramRef::release() noexcept {
    // the entry is left before the reference is released, which can be the Program's last
    epch.reset();
    if (pgm) {
        pgm->depDeref();
        pgm = nullptr;
    }
}

int jni_enter_call_program(std::optional<JniProgramEntryHelper>& epch, QoreProgram*& pgm,
        ExceptionSink* xsink) {
    assert(!*xsink);
    if (!pgm || pgm == ::getProgram()) {
        return 0;
    }
    // a Program with no jni data, also one that has been deleted, whose jni data has been destroyed: the call is
    // made in the context of the calling code, and the Program is not entered; the registry is read, not the
    // Program's own data, which its teardown can be destroying
    if (!JniExternalProgramData::hasProgramData(pgm)) {
        pgm = nullptr;
        return 0;
    }
#ifdef DEBUG
    // a test gate that runs code between the check above and the entry
    if (dbg_jni_context_gate_set.load(std::memory_order_acquire)) {
        dbg_jni_run_context_gate(DbgJniGatePoint::Entry);
    }
#endif
    // the Program is entered before its jni data is looked up: the entry holds the Program, whose teardown destroys
    // the data only once no thread is in it; an exception means that the Program cannot be entered (it is being torn
    // down, or another thread is parsing it), or one raised by its entry handler or thread initialization code
    epch.emplace(xsink, pgm);
    if (*xsink) {
        // qore#6485: the Program was deleted after the check above, and its teardown destroyed its jni data: the
        // entry was refused for that reason, so the call is made in the context of the calling code, as for a Program
        // deleted before the call; the data is checked before the entry is released, as a Program that this thread
        // has entered, even in part (a parse by another thread, an exception from its entry handler or thread
        // initialization code), keeps its data until then, so another reason, also a teardown still in progress,
        // keeps the exception
        bool deleted = !JniExternalProgramData::hasProgramData(pgm);
        epch.reset();
        if (deleted) {
            xsink->clear();
            pgm = nullptr;
            return 0;
        }
        return -1;
    }
    // the data exists for the whole call: the teardown destroys it only after it has refused new entries (an entry
    // made after the check above, once the teardown had started, has failed) and no thread is in the Program
    return 0;
}

JniExternalProgramData::JniExternalProgramData(QoreNamespace* jni, QoreProgram* pgm) : pgm(pgm), jni(jni) {
    assert(jni);
    Env env(false);

    assert(pgm);

    printd(5, "JniExternalProgramData::JniExternalProgramData() new root Qore pgm, bootstrap: %d\n",
        Globals::bootstrap);

    static bool once = false;

    if (!once && Globals::bootstrap) {
        once = true;
        borrowedClassLoader = true;
        classLoader = GlobalReference<jobject>((jobject)Globals::syscl);
    } else {
        // set up QoreURLClassLoader constructor args
        std::vector<jvalue> jargs(2);
        jargs[0].j = reinterpret_cast<long>(pgm);
        jargs[1].l = Globals::syscl;

        // create our custom classloader
        classLoader = env.newObject(Globals::classQoreURLClassLoader, Globals::ctorQoreURLClassLoader,
            &jargs[0]).makeGlobal();
    }

    // the constructor can fail once the class loader exists: then the destructor does not run, so the class loader
    // is released here (qore#6779)
    try {
        initDynamicApi(env);

        // setup classpath
        TempString classpath(SystemEnvironment::get("QORE_JNI_CLASSPATH"));
        if (classpath) {
            // the variable is in the default encoding; an error is thrown to the code that creates the data, which
            // fails (qore#6778, qore#6779)
            addClasspath(env, env.newPathString(QoreString(classpath->c_str(), QCS_DEFAULT)), "QORE_JNI_CLASSPATH",
                nullptr);
        }
        jni_pgm_data_register(pgm, this);
    } catch (JavaException& e) {
        // the Java exception stays pending for the caller; no JNI call may be made while it is pending
        LocalReference<jthrowable> je(e.save());
        releaseFailedClassLoader(env);
        e.restore(je);
        throw;
    } catch (...) {
        releaseFailedClassLoader(env);
        throw;
    }
}

void JniExternalProgramData::releaseFailedClassLoader(Env& env) noexcept {
    if (borrowedClassLoader) {
        // Globals::syscl keeps its reference; the system class loader is not taken again for the jni data of another
        // root Program, as the classes of the dynamic API may already be defined in it
        classLoader.release();
        return;
    }
    // the class loader refers to the Program, which has no jni data, and its constructor made it the context class
    // loader of the thread: neither may be used any more
    try {
        env.callVoidMethod(classLoader, Globals::methodQoreURLClassLoaderClearProgramPtr, nullptr);
        env.callVoidMethod(classLoader, Globals::methodQoreURLClassLoaderClearContext, nullptr);
    } catch (jni::Exception& e) {
        // nothing more can be done; the error of the constructor is the one reported
        e.ignore();
    }
}

JniExternalProgramData::JniExternalProgramData(const JniExternalProgramData& parent, Env& env, QoreProgram* pgm) :
        pgm(pgm),
        classLoader(nullptr),
        compat_types_override(parent.compat_types_override.load(std::memory_order_relaxed)) {
    // create the classLoader and set the parent
    {
        jvalue jargs[2];
        jargs[0].j = (jlong)pgm;
        jargs[1].l = parent.classLoader;
        classLoader = env.newObject(Globals::classQoreURLClassLoader, Globals::ctorQoreURLClassLoader,
            &jargs[0]).makeGlobal();
    }

    // the class loader has the pointer of the Program, which gets no jni data if this fails: its pointer is cleared,
    // as it would never be cleared otherwise, and would name the Program once it has been deleted
    try {
        initDynamicApi(env);

        // copy the parent's class map to this one; another thread can add a class to the parent's map at the same
        // time (the writers hold the class-map lock), and the copy for a child Program can run concurrently with them
        {
            JniClassMapLocker al;
            jcmap = parent.jcmap;
        }

#if QORE_VERSION_CODE >= 10013
        ProgramRuntimeExternalParseContextHelper pch(pgm);
#endif

        // find Jni namespace in new Program if present
        jni = pgm->findNamespace("Jni");
        if (!jni) {
            jni = qjcm.copyProgramJniNs();
            pgm->getRootNS()->addNamespace(jni);
        }
        jni_pgm_data_register(pgm, this);
    } catch (JavaException& e) {
        // the Java exception stays pending for the caller; no JNI call may be made while it is pending
        LocalReference<jthrowable> je(e.save());
        releaseFailedClassLoader(env);
        e.restore(je);
        throw;
    } catch (...) {
        releaseFailedClassLoader(env);
        throw;
    }
}

#ifdef QORE_JNI_PROGRAM_DATA_SINK
AbstractQoreProgramExternalData* JniExternalProgramData::copy(QoreProgram* pgm, ExceptionSink* xsink) const
        noexcept {
    // qore#6917: an error fails the creation of the child Program with the module's exception
    try {
#ifdef DEBUG
        // a test fail point: the thread cannot be attached to the JVM
        if (dbg_jni_fail_at(DbgJniFailPoint::ProgramCopy)) {
            throw UnableToAttachException(JNI_ERR);
        }
#endif
        // issue #3862: ensure that the thread is registered for this call
        Env env;
        JniExternalProgramData* rv = new JniExternalProgramData(*this, env, pgm);
#ifdef DEBUG
        // a test fail point: the copy is made, and an exception is raised with it, so libqore releases the copy
        // without calling its init(), as when the copy of another module's data fails after this one
        if (dbg_jni_fail_at(DbgJniFailPoint::ProgramCopyResult)) {
            xsink->raiseException("JNI-ERROR", "dbg_jni_fail_point(): an error is raised with the copy of the jni "
                "data of the Program");
        }
#endif
        return rv;
    } catch (AbstractException& e) {
        try {
            e.convert(xsink);
        } catch (...) {
            xsink->raiseException("JNI-ERROR", "the jni data of a Program cannot be copied for a child Program, and "
                "the error cannot be described");
        }
    } catch (std::exception& e) {
        xsink->raiseException("JNI-ERROR", "the jni data of a Program cannot be copied for a child Program: %s",
            e.what());
    } catch (...) {
        xsink->raiseException("JNI-ERROR", "the jni data of a Program cannot be copied for a child Program: unknown "
            "error");
    }
    return nullptr;
}
#else
AbstractQoreProgramExternalData* JniExternalProgramData::copy(QoreProgram* pgm) const noexcept {
    // qore#6787: libqore offers no way to report an error here, and the constructor of the child Program, from which
    // this is called, does not catch C++ exceptions; until it does (qoretechnologies/qore#6786), a failure is
    // reported, and the child Program gets no jni data
    try {
#ifdef DEBUG
        // a test fail point: the thread cannot be attached to the JVM
        if (dbg_jni_fail_at(DbgJniFailPoint::ProgramCopy)) {
            throw UnableToAttachException(JNI_ERR);
        }
#endif
        // issue #3862: ensure that the thread is registered for this call
        Env env;
        return new JniExternalProgramData(*this, env, pgm);
    } catch (...) {
        jni_report_current_exception("copying the jni data of a Program for a child Program");
    }
    return nullptr;
}
#endif

JniExternalProgramData::~JniExternalProgramData() {
#ifdef DEBUG
    Globals::dbgContextMarker("jni-dbg: the jni data of a Program is destroyed\n");
#endif
    jni_pgm_data_unregister(pgm, this);
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
    // released at the Program's teardown already, unless the data is destroyed without it (qore#7703)
    try {
        qjcm.releaseProgramPending(*this);
    } catch (...) {
        // the list of the entries to release could not be allocated: the entries are left as they are
    }
#endif
    // the state of the Program's jdbc connections is marked deleted, and the uses of other threads are waited for,
    // before the data is destroyed (qore#7665).  The data is unregistered first: the teardown has released the
    // Program's sandbox managers already, and a registered Program without them would count as not sandboxed for
    // the Java code of those operations (see jni_program_ptr_sandboxed()).  A callback of that code into the Program
    // during the wait cannot enter it, as its teardown refuses other threads now: it fails with
    // JavaProgramDeletedException when its Java pointer names the unregistered Program (JniJavaProgramRef), or else
    // it runs in the caller's context (jni_enter_call_program())
    if (!unattached) {
        QoreJdbcProgramState::programDataDestroyed(pgm);
    }
    // NOTE: the module root namespace cache is NOT purged here.  It is keyed by the Program that
    // owns each class (qc.getProgram()), which for a module class is the module's own Program and
    // need not have a JniExternalProgramData at all, so this destructor cannot see every entry.
    // It is purged from the program cleanup callback registered in jni_module_init() instead,
    // which libqore calls for every Program before its namespace data is cleared.

    // NOTE: canonical loader cache invalidation is intentionally NOT performed here.  With the
    // cross-program-import strong-ref activation in qore_class_private (imported
    // classes hold a strong ref on their source Program via spgm + programRefSelf),
    // a JEPD destructor only fires once nothing references its program's classes.
    // The canonical_loader_cache holds an independent NewGlobalRef on the
    // classloader (see cacheCanonicalLoader), which keeps the Java classloader
    // object alive even after the JEPD is destroyed; future lookups for the same
    // class name return that loader and load classes from it without ever calling
    // back into the dead program (the classes' bytecode stops being usable, but
    // the JVM won't observe that until something tries to access an spgm-resolved
    // entry — which requires the program to still be alive, contradicted by our
    // strong-ref invariant).  Cache entries thus leak harmlessly until process
    // exit; they would only be reachable from new consumer Programs, which would
    // re-resolve through getCanonicalLoader and create fresh entries.

    // NOTE: an exception raised here is printed out to stderr, unless doDeref(ExceptionSink*) gave the sink of the
    // code that deletes the Program (qore#6917)
    ExceptionSink local_xsink;
#ifdef QORE_JNI_PROGRAM_DATA_SINK
    ExceptionSink& xsink = deref_xsink ? *deref_xsink : local_xsink;
#else
    ExceptionSink& xsink = local_xsink;
#endif
    // the class loader's pointer to the Program is cleared on a cancelled thread too: Env's constructor raised the
    // pending cancellation, so the loader kept a pointer to the destroyed Program
    QoreCancelDeferralHelper cancel_deferral;
    try {
        // clearing the pointer needs no Java context: it is not set, as setting it in a Program's teardown could look
        // up or create the global Java context Program (qore#8285)
        Env env(false);
        if (unattached) {
            // the data could not be attached to the Program, which is alive: the class loader is also cleared as
            // the context class loader of the thread, which its constructor set (qore#8872)
            releaseFailedClassLoader(env);
        } else {
            // the child Programs check their Java classes, also if the call raises an error, which it does only when
            // the pointer has been cleared
            ON_BLOCK_EXIT([] () { deleted_pgm_count.fetch_add(1, std::memory_order_release); });
            env.callVoidMethod(classLoader, Globals::methodQoreURLClassLoaderClearProgramPtr, nullptr);
        }
#ifdef DEBUG
        // a test fail point: the release of the class loader raises an error (once the class loader's pointer to the
        // Program has been cleared, so that it does not stay set to the deleted Program)
        if (dbg_jni_fail_at(DbgJniFailPoint::ProgramRelease)) {
            throw BasicException("dbg_jni_fail_point(): an error is raised when the class loader of the Program is "
                "released");
        }
#endif
    } catch (UnableToAttachException& e) {
        // ignore error - raised when destructions is run after the JVM has shut down
    } catch (AbstractException& e) {
        e.convert(&xsink);
    } catch (std::exception& e) {
        // the destructor is implicitly noexcept: no exception may leave it (qore#6773)
        xsink.raiseException("JNI-ERROR", "error releasing the class loader of a Program: %s", e.what());
    } catch (...) {
        xsink.raiseException("JNI-ERROR", "unknown error releasing the class loader of a Program");
    }

    if (borrowedClassLoader) {
        // Globals::syscl owns the reference
        classLoader.release();
    } else {
        classLoader = nullptr;
    }
}

// defines a class built in to the module with the given class loader and returns it
static LocalReference<jclass> define_built_in_class(Env& env, jobject class_loader, const char* name,
        const unsigned char* byte_code, unsigned len) {
    LocalReference<jstring> jname = env.newString(name);

    // make byte array
    LocalReference<jbyteArray> jbyte_code = env.newByteArray(len).as<jbyteArray>();
    for (jsize i = 0; (unsigned)i < len; ++i) {
        env.setByteArrayElement(jbyte_code, i, byte_code[i]);
    }

    std::vector<jvalue> jargs(4);
    jargs[0].l = jname;
    jargs[1].l = jbyte_code;
    jargs[2].i = 0;
    jargs[3].i = len;

    printd(5, "define_built_in_class() name: %s bc: %p len: %d\n", name, (jobject)jbyte_code, len);
    return env.callObjectMethod(class_loader, Globals::methodQoreURLClassLoaderDefineResolveClass, &jargs[0])
        .as<jclass>();
}

void JniExternalProgramData::initDynamicApi(Env& env) {
    // define the QoreJavaDynamicApi class using our new classloader
    dynamicApi = define_built_in_class(env, classLoader, "org.qore.jni.QoreJavaDynamicApi",
        java_org_qore_jni_QoreJavaDynamicApi_class, java_org_qore_jni_QoreJavaDynamicApi_class_len).makeGlobal();
    // its nested class must be defined by the same loader: a class loader delegates to its parent first, which
    // would define the class from the module's built-in classes in another runtime package, where the private
    // nested class is not accessible to QoreJavaDynamicApi, which then fails to initialize
    define_built_in_class(env, classLoader, "org.qore.jni.QoreJavaDynamicApi$AccessibleMethods",
        java_org_qore_jni_QoreJavaDynamicApi_AccessibleMethods_class,
        java_org_qore_jni_QoreJavaDynamicApi_AccessibleMethods_class_len);
    methodQoreJavaDynamicApiNewInstance = env.getStaticMethod(dynamicApi, "newInstance",
        "(Ljava/lang/reflect/Constructor;[Ljava/lang/Object;)Ljava/lang/Object;");
    methodQoreJavaDynamicApiInvokeMethod = env.getStaticMethod(dynamicApi, "invokeMethod",
        "(Ljava/lang/reflect/Method;Ljava/lang/Object;[Ljava/lang/Object;)Ljava/lang/Object;");
    methodQoreJavaDynamicApiInvokeMethodNonvirtual = env.getStaticMethod(dynamicApi, "invokeMethodNonvirtual",
        "(Ljava/lang/reflect/Method;Ljava/lang/Object;[Ljava/lang/Object;)Ljava/lang/Object;");
    methodQoreJavaDynamicApiGetField = env.getStaticMethod(dynamicApi, "getField",
        "(Ljava/lang/reflect/Field;Ljava/lang/Object;)Ljava/lang/Object;");
    methodQoreJavaDynamicApiLoadServiceLoader = env.getStaticMethod(dynamicApi, "loadServiceLoader",
        "(Ljava/lang/Class;Ljava/lang/ClassLoader;)Ljava/util/ServiceLoader;");
    methodQoreJavaDynamicApiGetConnection = env.getStaticMethod(dynamicApi, "getConnection",
        "(Ljava/lang/String;Ljava/util/Properties;)Ljava/sql/Connection;");
    methodQoreJavaDynamicApiGetRestrictedConnection = env.getStaticMethod(dynamicApi, "getRestrictedConnection",
        "(Ljava/lang/String;Ljava/util/Properties;[Ljava/lang/String;)Ljava/sql/Connection;");

    printd(LogLevel, "JniExternalProgramData::JniExternalProgramData(): this: %p: dynamic API created: %p " \
        "classloader: %p QoreJavaClassBase: %p\n", this, getDynamicApi(), getClassLoader(),
        (jclass)Globals::classQoreJavaClassBase);
}

//! Throws the error of a classpath that a Java exception kept from being added (qore#6779)
/** The pending Java exception is described as text, with no Program context: the classpath of the
    \c QORE_JNI_CLASSPATH environment variable is added while the jni data of a Program is created, before it can
    be found, so the Java exception cannot be converted to a %Qore exception with its Java object there (qore#6778)

    @param env the JNI environment
    @param path the classpath
    @param source the input that the classpath comes from, for the error
    @param e the Java exception, which is cleared

    @throw JNI-CLASSPATH-ERROR always
*/
static void jni_throw_classpath_error(Env& env, jstring path, const char* source, JavaException& e) {
    SimpleRefHolder<QoreStringNode> jdesc(e.toString());
    // the classpath as Java has it, which is the string that was checked and used
    Env::GetStringUtfChars cp(env, path);
    std::string desc(cp.c_str(), cp.size());
    throw QoreJniException("JNI-CLASSPATH-ERROR", "%s: cannot add classpath '%s': %s", source,
        jni_utf8_to_default(desc.c_str()).c_str(), jni_utf8_to_default(jdesc->c_str()).c_str());
}

void JniExternalProgramData::addClasspath(Env& env, jstring path, const char* source, jobject checked) {
    jvalue jarg;
    // a checked classpath is added as it was checked, with no second resolution of the string (qore#6818)
    jarg.l = checked ? checked : path;
#ifdef DEBUG
    // a test fail point: the class loader raises a Java exception (an IllegalArgumentException for a null classpath)
    if (dbg_jni_fail_at(DbgJniFailPoint::Classpath)) {
        jarg.l = nullptr;
    }
#endif
    try {
        env.callVoidMethod(classLoader, checked ? Globals::methodQoreURLClassLoaderAddResolvedPath
            : Globals::methodQoreURLClassLoaderAddPath, &jarg);
    } catch (JavaException& e) {
        jni_throw_classpath_error(env, path, source, e);
    }
}

void JniExternalProgramData::addGlobalClasspath(Env& env, jstring path, const char* source) {
    jvalue jarg;
    jarg.l = path;
#ifdef DEBUG
    // a test fail point: the class loader raises a Java exception (an IllegalArgumentException for a null classpath)
    if (dbg_jni_fail_at(DbgJniFailPoint::Classpath)) {
        jarg.l = nullptr;
    }
#endif
    // with no parent QoreURLClassLoader (ex: the bootstrap Program), the classpath is added to this class loader
    try {
        env.callVoidMethod(classLoader, Globals::methodQoreURLClassLoaderAddGlobalPath, &jarg);
    } catch (JavaException& e) {
        jni_throw_classpath_error(env, path, source, e);
    }
}

thread_local bool JniPendingContextHelper::pending = false;

void JniExternalProgramData::setContext(Env& env) {
    QoreProgram* pgm = nullptr;
    // the context keeps a reference to the class loader, not to the Program, which is held only while it is set
    JniContextProgramHolder ctx_holder;
    setContext(env, pgm, ctx_holder);
}

void JniExternalProgramData::setAttachContext(Env& env) {
    // qore#6799: the global Java context Program is deleted when the module is shut down
    // (Globals::clearGlobalContext()), and the deletion of its jni data attaches the thread to the JVM to release the
    // class loader; on a thread that was never attached (ex: the main thread, when all jni work ran in other
    // threads), the context of the new attachment was the global context Program, which no longer existed and was
    // created again, and never deleted; during the shutdown, a thread in no Program with jni data gets no Java context
    // jni_get_context_or_global() creates no global context Program once the shutdown has started, and returns
    // nullptr instead, also if the shutdown starts while the context is looked up
    QoreProgram* pgm = nullptr;
    // holds the global context Program until its class loader is set as the context (qore#6829)
    JniContextProgramHolder ctx_holder;
    if (!jni_get_context_or_global(pgm, ctx_holder)) {
        return;
    }
    // the Program found here is passed on, so that setContext() takes it directly
    setContext(env, pgm, ctx_holder);
}

JniExternalProgramData* JniExternalProgramData::setContext(Env& env, QoreProgram*& pgm,
        JniContextProgramHolder& holder) {
    // issue #3199: no program is available when initializing the jni module from the command line
    // issue #3153: no context is available when called from a static method
    JniExternalProgramData* jpc = jni_get_context_unconditional(pgm, holder);
#ifdef DEBUG
    // a test gate that runs code between the lookup of the context and its use
    if (dbg_jni_context_gate_set.load(std::memory_order_acquire)) {
        dbg_jni_run_context_gate(DbgJniGatePoint::Lookup);
    }
#endif
    // set classloader context in new thread
    env.callVoidMethod(jpc->classLoader, Globals::methodQoreURLClassLoaderSetContext, nullptr);
    return jpc;
}

bool JniExternalProgramData::compatTypes() {
    // issue #3199: no program is available when initializing the jni module from the command line
    // issue #3153: no context is available when called from a static method
    JniContextProgramHolder ctx_holder;
    JniExternalProgramData* jpc = jni_get_context_unconditional(ctx_holder);
    return jpc->getCompatTypes();
}

JniExternalProgramData* JniExternalProgramData::getCreateJniProgramData(QoreProgram* pgm) {
#ifdef DEBUG
    // a test fail point: the jni data cannot be created, as for a Program that is being deleted (below)
    if (dbg_jni_fail_at(DbgJniFailPoint::ProgramData)) {
        throw BasicException("dbg_jni_fail_point(): the jni context of the Program cannot be created");
    }
#endif
    JniExternalProgramData* jpc = static_cast<JniExternalProgramData*>(pgm->getExternalData("jni"));
    //printd(5, "parse-cmd '%s' jpc: %p jnins: %p\n", arg.c_str(), jpc, jpc ? jpc->getJniNamespace() : nullptr);
    if (!jpc) {
#ifdef DEBUG
        // a test gate that runs code between the check above and taking the parse lock below
        if (dbg_jni_context_gate_set.load(std::memory_order_acquire)) {
            dbg_jni_run_context_gate(DbgJniGatePoint::Create);
        }
#endif
#if QORE_VERSION_CODE >= 10013
        ProgramRuntimeExternalParseContextHelper pch(pgm);
        // the Program is being deleted: its parse lock could not be taken, so nothing may be added to it
        if (!pch) {
            throw BasicException("the Program is being deleted; its jni context cannot be created");
        }
        // another thread can have created the data after the check above, while this thread waited for the parse
        // lock: the jni APIs create it on demand, so two threads of a Program without jni data can try to create it
        // at the same time (qore#6801)
        jpc = static_cast<JniExternalProgramData*>(pgm->getExternalData("jni"));
        if (jpc) {
            return jpc;
        }
#endif
        QoreNamespace* jnins = pgm->findNamespace("::Jni");
        if (!jnins) {
            jnins = qjcm.copyProgramJniNs();
            pgm->getRootNS()->addNamespace(jnins);
        }
        jpc = attach(pgm, new JniExternalProgramData(jnins, pgm));
        pgm->addFeature(QORE_JNI_MODULE_NAME);
    }

    return jpc;
}

JniExternalProgramData* JniExternalProgramData::attach(QoreProgram* pgm, JniExternalProgramData* jpc) {
    try {
        // a test fail point: the entry of the data in the Program cannot be allocated
        DBG_JNI_ALLOC_FAIL_POINT(ProgramDataAttach);
        pgm->setExternalData("jni", jpc);
    } catch (...) {
        // the data that the Program does not have is released, so that it is not leaked; the Program is alive, so its
        // jdbc state is left, and the class loader is released as when the constructor fails, ignoring the errors of
        // its Java calls (see markUnattached()); the other errors of the release are reported as unhandled
        // exceptions, and the error of the attachment is raised (qore#8872)
        jpc->markUnattached();
#ifdef QORE_JNI_PROGRAM_DATA_SINK
        ExceptionSink release_xsink;
        jpc->doDeref(&release_xsink);
#else
        jpc->doDeref();
#endif
        throw;
    }
    return jpc;
}

LocalReference<jclass> JniExternalProgramData::getClassForValue(const QoreObject* o) {
    if (!o->isValid()) {
        return nullptr;
    }

    Env env;

    ExceptionSink xsink;
    TryPrivateDataRefHolder<QoreJniPrivateData> jo(o, CID_OBJECT, &xsink);
    if (jo) {
        return env.getObjectClass(jo->getObject()).release();
    }

    return getJavaClassForQoreClass(env, o->getClass());
}

std::atomic<uint64_t> JniExternalProgramData::deleted_pgm_count{0};

void JniExternalProgramData::removeDeletedClasses(Env& env, uint64_t pgm_count) {
    // another thread can have checked the map for a later deletion already
    if (pgm_count <= checked_pgm_count) {
        return;
    }
    jint parent_count = env.callIntMethod(classLoader, Globals::methodQoreURLClassLoaderGetDeletedParentCount, nullptr);
    if (parent_count != deleted_parent_count) {
        for (q2jmap_t::iterator i = q2jmap.begin(); i != q2jmap.end();) {
            jvalue arg;
            arg.l = (jclass)i->second;
            if (env.callStaticBooleanMethod(Globals::classQoreURLClassLoader,
                Globals::methodQoreURLClassLoaderIsClassOfDeletedProgram, &arg)) {
                i = q2jmap.erase(i);
            } else {
                ++i;
            }
        }
        deleted_parent_count = parent_count;
    }
    // only set when the check was complete: it is repeated after an error
    checked_pgm_count = pgm_count;
}

LocalReference<jclass> JniExternalProgramData::getJavaClassForQoreClass(Env& env, const QoreClass* qc) {
    // Lock ordering: "Program parse lock -> codeGenLock -> m" (see generateByteCode()/JniClassMapLocker).
    // loadClassWithPtr() below drives byte code generation, which resolves referenced types (taking
    // the parse lock and the inner lock m) and can call back into module loading via the classloader
    // callback.  Holding codeGenLock across that Java call would create a codeGenLock->parse-lock /
    // codeGenLock->module-load edge that the old coarse global lock m used to mask, reintroducing an
    // ABBA.  So codeGenLock is taken only for the q2jmap read and the store; the Java call runs with
    // NO jni lock held.  A double-checked insert handles a concurrent generation of the same class
    // (the JVM serializes class definition per name, so both threads produce the same class).
    std::string cls_hash = get_class_hash(*qc);
    // read before the map is used and before the class is loaded, so that a later deletion is noticed below or by the
    // next call; the class loader of a Program is cleared before the number is increased
    uint64_t pgm_count = deleted_pgm_count.load(std::memory_order_acquire);
    {
        CodeGenLocker al(*this);
        removeDeletedClasses(env, pgm_count);
        q2jmap_t::iterator i = q2jmap.find(cls_hash);
        if (i != q2jmap.end()) {
            return i->second.toLocal();
        }
    }

    // generate the Java class with no jni lock held
    LocalReference<jstring> jname = getJavaNameForClass(env, *qc);
    jvalue jargs[2];
    jargs[0].l = jname;
    jargs[1].j = (long)qc;
    // the byte code generator accepts the class pointer for this call only (qore#6854)
    JniIssuedClassHelper issued(qc, pgm);
    LocalReference<jclass> jcls = env.callObjectMethod(classLoader,
        Globals::methodQoreURLClassLoaderLoadClassWithPtr, &jargs[0]).as<jclass>();
    assert(jcls);

    // store the generated class, double-checking for a concurrent insert
    CodeGenLocker al(*this);
#ifdef DEBUG
    // a test gate that runs code while code generation holds its lock, before the class is stored (qore#6855)
    if (dbg_jni_context_gate_set.load(std::memory_order_acquire)) {
        dbg_jni_run_context_gate(DbgJniGatePoint::CodeGenSave);
    }
#endif
    q2jmap_t::iterator i = q2jmap.lower_bound(cls_hash);
    if (i == q2jmap.end() || i->first != cls_hash) {
        // a Program was deleted while the class was loaded, so the class can be one of that Program: another thread can
        // have checked the map for this deletion already, so the class is not stored
        if (deleted_pgm_count.load(std::memory_order_acquire) != pgm_count) {
            return jcls;
        }
        i = q2jmap.insert(i, q2jmap_t::value_type(cls_hash, jcls.makeGlobal()));
        //printd(5, "JniExternalProgramData::getJavaClassForQoreClass() generated class for '%s': %p\n",
        //  qc->getName(), (jclass)i->second);
    }

    return i->second.toLocal();
}

LocalReference<jobject> JniExternalProgramData::getJavaObject(const QoreObject* o) {
    if (!o->isValid()) {
        return nullptr;
    }
    ExceptionSink xsink;
    TryPrivateDataRefHolder<QoreJniPrivateData> jo(o, CID_OBJECT, &xsink);
    if (jo) {
        return jo->makeLocal();
    }

    Env env;
    LocalReference<jclass> jcls = getJavaClassForQoreClass(env, o->getSurfaceClass());
    // return a new Java object with a weak reference to the actual Qore object
    jmethodID ctor = env.getMethod(jcls, "<init>", "(Lorg/qore/jni/QoreJavaObjectPtr;)V");
    // the handle makes the weak reference to the object and captures the sandbox of the code that hands the object to
    // Java, which governs the calls that Java makes
    JniHandleGuard<JniObjectHandle> handle(jni_make_native_state(new JniObjectHandle(const_cast<QoreObject*>(o))));
    jvalue arg;
    arg.j = handle.get();
    LocalReference<jobject> jarg = env.newObject(Globals::classQoreJavaObjectPtr, Globals::ctorQoreJavaObjectPtr,
        &arg);

    arg.l = jarg;
    LocalReference<jobject> rv = env.newObject(jcls, ctor, &arg);
    // the Java object owns the handle now; if it could not be created, the handle releases the weak reference
    handle.release();
    return rv;
}

bool JniExternalProgramData::addInjectedModule(const char* modstr) {
    std::string mod(modstr);
    AutoLocker al(injected_module_lock);

    strset_t::iterator i = injected_module_set.lower_bound(mod);
    if (i == injected_module_set.end() || (*i) != mod) {
        injected_module_set.insert(i, mod);
        printd(5, "JniExternalProgramData::addInjectedModule() this: %p mod: '%s'\n", this, modstr);
        return true;
    }
    return false;
}

bool JniExternalProgramData::isInjectedModule(const char* mod) const {
    AutoLocker al(injected_module_lock);
    bool rv = injected_module_set.find(mod) != injected_module_set.end();
    printd(5, "JniExternalProgramData::isInjectedModule() this: %p find '%s': %d (size: %d)\n", this, mod, rv,
        (int)injected_module_set.size());
    return rv;
}

// count of JniExternalProgramData destructions since last GC hint
static std::atomic<int> jni_pgm_deref_count{0};

QoreThreadLock& JniExternalProgramData::saveObjectCallbackLock() {
    static QoreThreadLock* lock = new QoreThreadLock;
    return *lock;
}

#ifdef QORE_JNI_PROGRAM_DATA_SINK
void JniExternalProgramData::doDeref(ExceptionSink* deref_sink) noexcept {
    // no C++ exception may leave this function: every exception raised here is caught and converted to a Qore
    // exception in the sink of the code that deletes the Program (qore#6917); libqore always gives one, but should it
    // not, the exceptions are reported as unhandled when the function returns
    assert(deref_sink);
    ExceptionSink local_xsink;
    ExceptionSink& xsink = deref_sink ? *deref_sink : local_xsink;
#else
void JniExternalProgramData::doDeref() {
    // no C++ exception may leave this function (qore#6773): AbstractQoreProgramExternalData::doDeref() has no
    // exception sink and does not document that it may throw; the teardown of the Program catches an
    // AbstractException thrown as an object, not as a pointer (qore_program_private::del()), but other callers of
    // doDeref() do not, so
    // every exception raised here is caught and converted to a Qore exception in this local sink, whose destructor
    // reports it as an unhandled exception on stderr when the function returns
    ExceptionSink xsink;
#endif
    // the callback is released before the object is deleted, as it is a member; releasing it can run Qore code, for
    // example the destructor of an object that only the callback holds, which can raise a Qore exception; should that
    // code set a new callback for this Program, which can still find its jni data, that one is released in turn
    // the member is taken under its lock, which is released before the callback is, as for swapSaveObjectCallback()
    // (qore#6790)
    while (true) {
        ResolvedCallReferenceNode* callback;
        {
            AutoLocker al(saveObjectCallbackLock());
            callback = save_object_callback;
            save_object_callback = nullptr;
        }
        if (!callback) {
            break;
        }
        try {
            callback->deref(&xsink);
        } catch (AbstractException& e) {
            e.convert(&xsink);
        } catch (std::exception& e) {
            xsink.raiseException("JNI-ERROR", "error releasing the save object callback of a Program: %s",
                e.what());
        } catch (...) {
            xsink.raiseException("JNI-ERROR", "unknown error releasing the save object callback of a Program");
        }
    }
    // the destructor is implicitly noexcept and catches and reports every exception itself; nothing after this
    // statement may use a member of the object
#ifdef QORE_JNI_PROGRAM_DATA_SINK
    // the destructor raises its errors in the same sink
    deref_xsink = &xsink;
#endif
    delete this;
    // hint the JVM to collect orphaned classloaders periodically; the destructor above
    // released GlobalReferences, making Java objects eligible for GC.  Without this,
    // the JVM never runs GC because only native memory is under pressure, causing
    // classloaders and their associated native memory to accumulate indefinitely.
    //
    // Uses pre-cached method IDs (Globals::classSystem / methodSystemGC) — dynamic
    // lookups via findClass/getStaticMethod crash during the Qore destruction chain.
    // Batched (every 20 destructions) to avoid overhead.
    if (++jni_pgm_deref_count % 20 == 0) {
        // a pending cancellation of the thread is deferred, so that the hint is not skipped and the cancellation is not
        // reported here as an unhandled exception, as Env's constructor would raise it otherwise; it stays pending for
        // the code that follows (libqore itself defers it in the destructor of a Program object, but the Program can
        // also be released elsewhere)
        QoreCancelDeferralHelper cancel_deferral;
        try {
            // the hint needs no Java context: it is not set, as setting it in a Program's teardown could look up or
            // create the global Java context Program (qore#8285)
            Env env(false);
            env.callStaticVoidMethod(Globals::classSystem, Globals::methodSystemGC, nullptr);
        } catch (UnableToAttachException&) {
        } catch (AbstractException& e) {
            e.convert(&xsink);
        } catch (std::exception& e) {
            xsink.raiseException("JNI-ERROR", "error running the JVM garbage collector: %s", e.what());
        } catch (...) {
            xsink.raiseException("JNI-ERROR", "unknown error running the JVM garbage collector");
        }
    }
}
}

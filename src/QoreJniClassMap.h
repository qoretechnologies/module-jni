/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreJniClassMap.h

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

#ifndef _QORE_JNI_QOREJAVACLASSMAP_H

#define _QORE_JNI_QOREJAVACLASSMAP_H

#include "QoreJniPrivateData.h"
#include "Env.h"
#include "Class.h"
#include "Method.h"
#include "JniQoreClass.h"
#include "ql_jni_debug.h"
#include "ForkAbandonedContainer.h"

#include <atomic>
#include <string>
#include <utility>
#include <vector>
#include <set>
#include <map>
#include <mutex>
#include <optional>
#include <condition_variable>
#include <tuple>

typedef std::set<std::string> strset_t;


DLLLOCAL QoreClass* initJavaArrayClass(QoreNamespace& ns);
//! creates the JavaArray class before its methods are added, as Java classes created before it use its type
DLLLOCAL void preinitJavaArrayClass();
DLLLOCAL QoreClass* initQoreInvocationHandlerClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initCreatorClasspathClass(QoreNamespace& ns);

DLLLOCAL void init_jni_functions(QoreNamespace& ns);
DLLLOCAL QoreClass* jni_class_handler(QoreNamespace* ns, const char* cname);

DLLLOCAL extern bool jni_compat_types;

namespace jni {

// the JniQoreClass for java::lang::Object
extern JniQoreClass* QC_OBJECT;
// the Qore class ID for java::lang::Object
extern qore_classid_t CID_OBJECT;
// the JniQoreClass for java::lang::Class
extern JniQoreClass* QC_CLASS;
// the Qore class ID for java::lang::Class
extern qore_classid_t CID_CLASS;
// the JniQoreClass for java::lang::reflect::Method
extern JniQoreClass* QC_METHOD;
// the Qore class ID for java::reflect::Method
extern qore_classid_t CID_METHOD;
// the JniQoreClass for java::lang::ClassLoader
extern JniQoreClass* QC_CLASSLOADER;
// the Qore class ID for java::lang::ClassLoader
extern qore_classid_t CID_CLASSLOADER;
// the JniQoreClass for java::lang::Throwable
extern JniQoreClass* QC_THROWABLE;
// the Qore class ID for java::lang::Throwable
extern qore_classid_t CID_THROWABLE;
// the JniQoreClass for java::lang::reflect::InvocationHandler
extern JniQoreClass* QC_INVOCATIONHANDLER;
// the Qore class ID for java::lang::reflect::InvocationHandler
extern qore_classid_t CID_INVOCATIONHANDLER;

// forward references
class Class;
class JniExternalProgramData;
class GeneratedBindingLease;
class JniContextProgramHolder;

#ifdef _QORE_HAS_PENDING_CLASS_TYPE
//! a pending class type (qore#7703)
typedef QorePendingClass* QorePendingClassPtr;
#else
//! no pending class types with this library
typedef void* QorePendingClassPtr;
#endif

class QoreJniClassMapBase {
protected:
    // map of java class names (ex 'java/lang/Object') to JniQoreClass ptrs
    typedef ForkAbandonedContainer<std::map<std::string, JniQoreClass*>> jcmap_t;
    // map of java class names (ex 'java/lang/Object') to JniQoreClass ptrs
    jcmap_t jcmap;

public:
    //! Per-class "creation in progress" marker (see createClassInNamespace()).
    /** A Qore class is built from its Java class in two Java-calling steps (addSuperClasses() +
        populateQoreClass()) that can drive classloading and therefore module loading.  The global
        class-map lock QoreJniClassMap::m must NOT be held across those steps (holding a global lock
        across a module load reintroduces the module-load deadlock).  This marker replaces the old
        "publish the half-built class into the map early, under m" approach: the builder installs a
        marker (under m), releases m, builds the class, then re-acquires m to publish.  Concurrent
        creators of the same class wait on QoreJniClassMap::class_create_cond and, on wake, re-resolve
        the finished class through the namespace (so no result/exception needs to be stored on the
        marker); if the owner failed, the marker is simply gone and the waiter retries the build
        itself.  Same-thread recursion (a class that refers back to itself while it is being
        populated) resolves to \a partial without waiting.
    */
    struct ClassCreateInProgress {
        int tid;                            //!< the thread building the class
        JniQoreClass* partial;              //!< the not-yet-populated class (same-thread self-reference)
        //! if \a partial was given to a class built in the meantime, which can keep it (qore#7985)
        bool handed_out = false;
        //! if \a partial was given to a class built in the meantime in a namespace that no Program owns, or with no
        //! class build in progress, which can then use it with no reference to it (qore#8737)
        bool handed_to_unowned = false;
        //! the serial of the creation, unique in the process: the waits for the creation are recorded with it, and
        //! removed with it when the creation ends (qore#8135)
        uint64_t serial = 0;
        //! the Java internal name of the class
        std::string jpath;
        //! true if the class is created in the global class map, false for a class of a Program
        bool global = false;
        //! the Java class, while the marker exists (the class's managed user data once the class takes it)
        Class* jc = nullptr;
        //! the error code of the failure that made the Java class unusable, once the marker is in
        //! QoreJniClassMapBase::jcmap_unusable (qore#8872); empty if it could not be allocated
        std::string unusable_err;
        //! the description of that failure; empty if it could not be allocated
        std::string unusable_desc;
    };
    // markers keyed by java path (ex 'java/lang/Object'); guarded by QoreJniClassMap::m
    typedef ForkAbandonedContainer<std::map<std::string, ClassCreateInProgress*>> in_progress_class_map_t;
    in_progress_class_map_t jcmap_inprogress;

    //! The markers of the Java classes that cannot be used in this map, keyed by Java internal name (qore#8872)
    /** A build whose partial class was given to other code (ClassCreateInProgress::handed_out) and whose class then
        could not be published moves its marker here from jcmap_inprogress, with the error of the failure: the code
        that has the partial class keeps it, so another Qore class for the Java class would not be the class of the
        objects or the parent class of the subclasses that use the partial class.
        QoreJniClassMap::createClassInNamespace() raises the error for every later creation of the class instead.
        The marker's node is moved from jcmap_inprogress, so that nothing is allocated when the class is marked.  The
        markers are owned by this map; guarded by QoreJniClassMap::m.
    */
    in_progress_class_map_t jcmap_unusable;

    DLLLOCAL QoreJniClassMapBase() = default;

    //! Deletes the markers of the unusable classes; in a child process created with fork(), they are abandoned with
    //! their container (see ForkAbandonedContainer)
    DLLLOCAL ~QoreJniClassMapBase() {
        if (!Jvm::isForkedChild()) {
            for (auto& i : jcmap_unusable) {
                delete i.second;
            }
        }
    }

    QoreJniClassMapBase(const QoreJniClassMapBase&) = delete;
    QoreJniClassMapBase& operator=(const QoreJniClassMapBase&) = delete;

    //! Returns the marker of the Java class if it cannot be used in this map, or nullptr; called with
    //! QoreJniClassMap::m held (qore#8872)
    DLLLOCAL const ClassCreateInProgress* findUnusable(const std::string& jpath) const {
        in_progress_class_map_t::const_iterator i = jcmap_unusable.find(jpath);
        return i == jcmap_unusable.end() ? nullptr : i->second;
    }

#ifdef _QORE_HAS_PENDING_CLASS_TYPE
    //! The pending class type of a Java class whose Qore class cannot be created when a signature names it
    //! (qore#7703)
    /** Created by QoreJniClassMap::getQoreType() for a class whose creation is in progress, or that is not created yet
        while a class is built on the thread; bound to the class when the class is published in this map.  Guarded by
        QoreJniClassMap::m.
    */
    struct PendingClassEntry {
        //! the pending class; a reference is held
        QorePendingClass* pending = nullptr;
        //! the Java class; a reference is held (for the byte code of a type that names the class while unbound)
        Class* jc = nullptr;
        //! the placeholder class of the pending class type: its key in QoreJniClassMap::placeholders
        /** Kept, as the class of the pending class's types is the class that it is bound to once it is bound; valid
            while the pending class is held (a key that is compared, never dereferenced, once it is released)
        */
        const QoreClass* placeholder = nullptr;
        //! the Qore path of the class, reserved for it: the class is created with exactly this path
        std::string path;
        //! true once bound to the class
        bool bound = false;
        //! true once a failure to bind it was reported
        bool reported = false;
    };
    //! the pending class types by Java internal name; guarded by QoreJniClassMap::m
    typedef ForkAbandonedContainer<std::map<std::string, PendingClassEntry>> pending_class_map_t;
    pending_class_map_t pending_classes;
    //! the Java internal names of the pending class types by their reserved Qore paths; guarded by QoreJniClassMap::m
    ForkAbandonedContainer<std::map<std::string, std::string>> pending_paths;

    //! Returns the pending class entry of the Java class, or nullptr; called with QoreJniClassMap::m held
    DLLLOCAL PendingClassEntry* findPending(const char* jpath) {
        pending_class_map_t::iterator i = pending_classes.find(jpath);
        return i == pending_classes.end() ? nullptr : &i->second;
    }

    //! Returns true if the Qore path is reserved for another Java class; called with QoreJniClassMap::m held
    DLLLOCAL bool isPathReservedForOther(const char* path, const char* jpath) const {
        auto i = pending_paths.find(path);
        return i != pending_paths.end() && i->second != jpath;
    }
#endif

    DLLLOCAL void add(const char* name, JniQoreClass* qc) {
        printd(LogLevel, "QoreJniClassMapBase::add() this: %p name: %s qc: %p (%s)\n", this, name, qc, qc->getName());

#ifdef DEBUG
        if (jcmap.find(name) != jcmap.end())
            printd(0, "QoreJniClassMapBase::add() name: %s qc: %p (%s)\n", name, qc, qc->getName());
#endif

        assert(jcmap.find(name) == jcmap.end());
        jcmap[name] = qc;
    }

    //! Removes the entry of a class that could not be published (qore#8872); allocates nothing
    DLLLOCAL void remove(const std::string& name) noexcept {
        jcmap_t::iterator i = jcmap.find(name);
        if (i != jcmap.end()) {
            jcmap.erase(i);
        }
    }

    //! Replaces an existing mapping (used when a duplicate class is detected after the initial add)
    DLLLOCAL void replace(const char* name, JniQoreClass* qc) {
        printd(LogLevel, "QoreJniClassMapBase::replace() this: %p name: %s qc: %p (%s)\n", this, name, qc,
            qc->getName());
        jcmap[name] = qc;
    }

    // accepts either a dotted name (ex: "java.lang.Object)") or an internal name ("java/lang/Object") as argument
    DLLLOCAL JniQoreClass* find(const char* jpath) const {
        if (strchr(jpath, '.')) {
            QoreString str(jpath);
            str.replaceAll(".", "/");
            jcmap_t::const_iterator i = jcmap.find(str.c_str());
            return i == jcmap.end() ? nullptr : i->second;
        }
        jcmap_t::const_iterator i = jcmap.find(jpath);
        return i == jcmap.end() ? nullptr : i->second;
    }

    // accepts an internal name as argument (ex: "java/lang/Object")
    DLLLOCAL JniQoreClass* findInternal(const char* jpath) const {
        jcmap_t::const_iterator i = jcmap.find(jpath);
        return i == jcmap.end() ? nullptr : i->second;
    }

    //! Adds the keys of the map that start with \a prefix to \a keys: the keys of the classes, of the creations in
    //! progress, of the unusable classes and of the pending class types; called with QoreJniClassMap::m held
    //! (qore#8072)
    DLLLOCAL void getKeys(const std::string& prefix, std::set<std::string>& keys) const {
        auto add = [&prefix, &keys] (const auto& m) {
            for (auto i = m.lower_bound(prefix), e = m.end(); i != e && !i->first.compare(0, prefix.size(), prefix);
                    ++i) {
                keys.insert(i->first);
            }
        };
        add(jcmap);
        add(jcmap_inprogress);
        add(jcmap_unusable);
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
        add(pending_classes);
#endif
    }
};

//! Acquires the global class-map lock \c m alone, for a short critical section over the class maps.
/** Global lock order (total order, enforced at every site):

        Program parse lock (parseLock) -> codeGenLock -> QoreJniClassMap::m

    \c m is an <b>inner</b> lock: it guards the class maps (the global \c jcmap, every
    program-local \c jpc->jcmap, and \c default_jns) and is held only for short critical sections.
    It is <b>never</b> held across a Java call, a module load, or the acquisition of codeGenLock or a
    Program parse lock.  This is what keeps \c m off the module-load path: holding a global lock
    across a nested module load (reachable whenever Java is called, via the JVM classloader callback
    qore_url_classloader_generate_byte_code() -> ModuleManager::runTimeLoadModule()) reintroduces the
    process-global module-load deadlock.  Class building therefore releases \c m across the
    Java-calling population phase and coordinates concurrent/recursive builders with a per-class
    marker (see QoreJniClassMapBase::ClassCreateInProgress and createClassInNamespace()).

    \c m is not a leaf: the locks of %Qore namespaces, taken when a class is looked up in or added to a
    namespace, and the leaf locks of this module are taken under it; none of them is held when \c m is taken.
    Warnings made with \c m held are printed once the thread releases it (see jni_class_map_warning()).

    The per-Program locks (parseLock, codeGenLock) may be held across a module load: they are
    per-Program, so they cannot form the process-global module-load cycle, and the classloader
    callback re-enters on the same thread (recursive).

    The QoreModuleInnerLockHelper member makes the leaf invariant checkable rather than a comment: it
    marks \c m as held, so if any path ever holds \c m across a module load again, libqore asserts on
    the lock-order inversion in debug builds instead of deadlocking in the field.
*/
class JniClassMapLocker {
public:
    DLLLOCAL JniClassMapLocker();
    DLLLOCAL ~JniClassMapLocker();

    JniClassMapLocker(const JniClassMapLocker&) = delete;
    JniClassMapLocker& operator=(const JniClassMapLocker&) = delete;

private:
    //! Prints the warnings made with \c m held once the thread has released it; destroyed after \c al_map
    class Warnings {
    public:
        DLLLOCAL Warnings() = default;
        DLLLOCAL ~Warnings();
    };
    Warnings warnings;
    AutoLocker al_map;
    QoreModuleInnerLockHelper inner_marker;
};

//! Prints a warning, or keeps it to be printed when the thread releases QoreJniClassMap::m if it holds it
DLLLOCAL void jni_class_map_warning(const char* msg);

//! Suspends the protection of the conversion of the values of constants while Java code calls %Qore code (qore#7703)
/** While the value of a Java static final field is converted for a constant of a class being built, the partial class
    of another class being built on the thread is not given to the conversion (see JniPartialClassRefused).  %Qore code
    called by Java code meanwhile (ex: by a static initializer) is not part of the conversion: it runs as it does
    outside the conversion.  Created at the entry points of the calls of Java code into %Qore code.
*/
class JniConstantScopeSuspend {
public:
    DLLLOCAL JniConstantScopeSuspend();
    DLLLOCAL ~JniConstantScopeSuspend();

    JniConstantScopeSuspend(const JniConstantScopeSuspend&) = delete;
    JniConstantScopeSuspend& operator=(const JniConstantScopeSuspend&) = delete;

private:
    const void* prev;
};

//! Returns the Qore class whose constructor the Java subclass with the Qore class \a cid runs
/** Each Qore class of a Java class records its superclass when it is made, and the links are followed to the generated
    class, so that the result always describes the class's hierarchy; a field of a Java class is not read again.

    @param cid the ID of the Qore class of the Java subclass
    @param ctor_cid set to the ID of the Qore class of its nearest generated superclass

    @return true if the class has one
*/
DLLLOCAL bool jni_get_java_subclass_ctor_class(qore_classid_t cid, qore_classid_t& ctor_cid);

//! The %Qore object whose Java object the constructor of its %Qore class is creating, on the current thread
/** When %Qore code creates an object of a Java subclass of a %Qore class (ex: <tt>new JavaChild()</tt>, or
    <tt>Class::newObject()</tt>), the %Qore object exists before its Java object: the Java constructor's call of the
    constructor of \c org.qore.jni.QoreObjectBase (\c create0()) binds the Java object to this %Qore object instead of
    creating another one, so that there is one %Qore object for the Java object, whose lifetime is the %Qore references
    to it; Java holds a weak reference to it, as to any %Qore object (qoretechnologies/qore#8753).

    A frame is current while the Java constructor runs; frames nest, as the Java constructor can run %Qore code that
    creates other objects.  Only the first construction of an object of the frame's %Qore class binds to it.
*/
class JniQoreConstructionFrame {
public:
    //! Makes the frame for \a self, whose Java object the constructor of \a cls creates, current on this thread
    DLLLOCAL JniQoreConstructionFrame(QoreObject* self, const QoreClass& cls) : self(self), cid(cls.getID()),
            prev(current) {
        current = this;
    }

    //! Restores the frame that was current before this one
    DLLLOCAL ~JniQoreConstructionFrame() {
        current = prev;
    }

    //! Returns the %Qore object to bind the Java object of the %Qore class \a cid to, or nullptr if there is none
    /** Marks the frame as bound: the object is returned once
    */
    DLLLOCAL static QoreObject* bind(qore_classid_t cid, jobject java_obj);

    //! Attaches the Java object bound to the frame's %Qore object to it as its private data
    /** The Java object is attached when the Java constructor calls the constructor of its superclass, so that the code
        of the Java constructor that follows can call the Java methods of the object through %Qore, as for an object
        that Java code creates
    */
    DLLLOCAL static void attach(QoreObject* self, qore_classid_t cid, jobject java_obj);

    //! Returns true if the Java object of the frame's %Qore object is \a java_obj
    DLLLOCAL bool boundTo(Env& env, jobject java_obj) const {
        return bound && env.isSameObject(bound_obj, java_obj);
    }

    //! Returns true if a Java object was bound to the frame's %Qore object
    DLLLOCAL bool isBound() const {
        return bound;
    }

private:
    //! the %Qore object
    QoreObject* self;
    //! the ID of the %Qore class whose constructor creates the Java object
    qore_classid_t cid;
    //! the frame that was current before this one
    JniQoreConstructionFrame* prev;
    //! true once a Java object has been bound to the %Qore object
    bool bound = false;
    //! the Java object bound to the %Qore object
    GlobalReference<jobject> bound_obj;
    //! true once the Java object has been attached to the %Qore object; the object owns the private data, which is
    //! freed if the object is deleted during its construction, so the frame does not keep it
    bool attached = false;

    //! the current frame of the thread
    static thread_local JniQoreConstructionFrame* current;

    // non-copyable
    JniQoreConstructionFrame(const JniQoreConstructionFrame&) = delete;
    JniQoreConstructionFrame& operator=(const JniQoreConstructionFrame&) = delete;
};

//! Records that the Program registered the Java class name as shared with the \c register-shared-class module command
/** This native record, and not the class loader's registry, which Java code can reach, decides whether an object of
    one Program can receive a generated method of the same class of another Program
*/
DLLLOCAL void jni_record_shared_class(const char* bin_name, const QoreProgram& pgm);

//! Removes the shared class records of a Program that is being torn down; does nothing in a forked child
DLLLOCAL void jni_purge_shared_classes(const QoreProgram& pgm);

//! Releases the values of the Java static final fields read when they are used in a Program that is being torn down
//! (qore#7703)
DLLLOCAL void jni_purge_lazy_field_values(const QoreProgram* pgm);

//! Releases the pending class types of a Program that is being torn down (qore#7703)
DLLLOCAL void jni_purge_program_pending_classes(QoreProgram* pgm);

#ifdef DEBUG
//! Runs the function with the lock of the shared class records held, for tests of a child process created with fork()
DLLLOCAL void dbg_jni_with_shared_class_lock(const std::function<void()>& f);
#endif

//! What the class of a receiver is compared with, for a registered shared class
struct JniSharedClassMatch {
    //! the namespace path of the method's class
    std::string path;
    //! the path and the signature of the method's class (see get_class_hash())
    std::string class_hash;
    //! the module of the method's class, if it has one
    std::string module;
    bool has_module = false;
};

//! Returns true if the Program of the receiver and the Program that holds the class of a generated method both
//! registered the Java name of that class with the module command
/** Reads nothing of the receiver's Program but its ID, and enters no Program, so that a refused call runs no code of the
    receiver's Program; sets \a match for jni_shared_class_matches()

    @param env the JNI environment of the thread
    @param receiver_pgm the Program of the receiver, which the object keeps allocated, or nullptr
    @param method_class the class of the method
    @param method_pgm the Program of the method's binding, which the calling thread has entered
    @param match set to what the receiver's class is compared with
*/
DLLLOCAL bool jni_shared_class_registered(Env& env, const QoreProgram* receiver_pgm, const QoreClass& method_class,
    QoreProgram* method_pgm, JniSharedClassMatch& match);

//! Returns true if the class of \a match's path in the receiver's Program is the receiver's class or one of its parents,
//! with the module and the signature of the method's class
/** The calling thread must have entered the receiver's Program, which keeps its namespace, and the classes in it, until
    the thread has left it; nothing is read from the namespace of the receiver's class itself, which the teardown of the
    Program that holds it can delete while the object still exists.

    @param receiver the class of the receiver
    @param receiver_pgm the Program of the receiver, which the calling thread has entered
    @param match set by jni_shared_class_registered()
*/
DLLLOCAL bool jni_shared_class_matches(const QoreClass& receiver, QoreProgram* receiver_pgm,
    const JniSharedClassMatch& match);

class QoreJniClassMap : public QoreJniClassMapBase {
public:
    // the global class-map lock; see JniClassMapLocker for the lock hierarchy it participates in.  Never destroyed,
    // like class_create_cond: in a child process created with fork(), a thread of the parent that held it or waited
    // on the condition does not exist, and the static destructors of the child would destroy them under it
    // (glibc's pthread_cond_destroy() waits for the waiters of the condition forever; qore#8229)
    static QoreRecursiveThreadLock& m;

    // signalled when a class-creation-in-progress marker completes (guarded by m); see
    // createClassInNamespace() and QoreJniClassMapBase::ClassCreateInProgress.  Threads that wait on
    // this condition must hold m exactly once (m is recursive, and QoreCondition::wait() releases a
    // single level), which the createClassInNamespace() phase-1 critical section guarantees.  Never
    // destroyed (see m)
    static QoreCondition& class_create_cond;

    DLLLOCAL void init(QoreProgram* pgm, bool already_initialized);

#ifdef DEBUG
    //! Returns the state of the class with the given internal name in the global class map, or in the class map of
    //! \a pgm if not null: "none", "in-progress", "unusable" (qore#8872) or "created" (a test hook; qore#7703)
    DLLLOCAL const char* dbgClassState(const char* jpath, QoreProgram* pgm);

    //! Returns the state of the pending class type of the class with the given internal name in the global class
    //! map, or in the class map of \a pgm if not null: "none", "unbound" or "bound" (a test hook; qore#7703)
    DLLLOCAL const char* dbgPendingClassState(const char* jpath, QoreProgram* pgm);

    //! Returns the number of the placeholder classes of pending class types that the module keeps, in every class map
    //! (a test hook)
    DLLLOCAL int64 dbgPlaceholderCount();
#endif

    DLLLOCAL void destroy(ExceptionSink& xsink);

    DLLLOCAL QoreValue getValue(LocalReference<jobject>& jobj, QoreProgram* pgm, bool compat_types);

    //! How a Java type is used, which decides its declared %Qore type; see getQoreType()
    enum class JavaTypeUse {
        //! the type of a parameter: a %Qore value is converted to the Java type
        Param,
        //! the type of the variable arguments parameter of an abstract varargs method: as for \c Param, except that
        //! no value is an empty array, as Java passes when there are no variable arguments, not null; a soft list,
        //! as a %Qore class implementing the method declares it
        VarargsParam,
        //! the type of the variable arguments parameter of a varargs method that can be called, given as an array:
        //! a list (or a binary for \c byte[]) or no value, which is an empty array; a single value is not converted
        //! to a list, as it is a variable argument given as a separate argument, which the variant taking the
        //! variable arguments as separate arguments takes (see jni_add_loose_varargs_variants() in
        //! QoreJniClassMap.cpp)
        VarargsArrayParam,
        //! the type of a value converted to %Qore: a return value, a field, or a constant
        Value,
    };

    //! Returns the %Qore type declared for a Java type
    /** <b>The nullability rule</b>: a Java value of a reference type (an object, including a \c String or a boxed
        value, or an array) can be \c null, which is converted to and from no value, so the type declared for a
        parameter, a return value, a field or a constant of a reference type always accepts no value (ex:
        \c *string for \c java.lang.String, <tt>*softlist<int></tt> for \c int[]); only a primitive type (ex: \c int,
        \c boolean) has a type that does not.  %Qore checks the value read from a
        field against the field's declared type at run time, and uses the declared types of return values and
        constants at parse time, so a type that does not accept no value raised \c RUNTIME-TYPE-ERROR for a
        \c null field and narrows wrongly at parse time.  The declared type of a value also accepts every value the
        conversion yields (ex: \c *int for \c java.lang.Character, \c auto for \c java.lang.Number, a byte array
        is a binary or a list of integers when compatibility types are in effect).

        <b>Parameters: a %Qore argument selects the variant Java would select for the converted value.</b>  A
        parameter takes every %Qore value that QoreToJava converts to an object of its class (ex: a string for a
        \c java.lang.CharSequence, an integer, converted to a \c java.lang.Long, for a \c java.lang.Number; see
        jni_get_converted_param_type() in QoreJniClassMap.cpp), and its declared type ranks above the \c auto of an
        \c Object parameter, as Java prefers the more specific class; an integer is not taken for a
        \c java.lang.Character, as Java does not convert an \c int to a \c Character.  A parameter of a class with a
        mapped %Qore type also has an alternative variant taking the Java object (\a altType).  A call passing no
        value for overloads that all accept it selects the first variant added (see jni_get_variants()), which is the
        variant of the most specific class, as in Java (ex: <tt>m(String)</tt> before <tt>m(Object)</tt>).  The
        variable arguments array of a varargs method takes no value as an empty array, as
        Java passes when there are no variable arguments; a varargs method that can be called also has a variant
        taking the variable arguments as separate arguments (see jni_add_loose_varargs_variants() in
        QoreJniClassMap.cpp).  See design/java-qore-type-mapping.md.

        A Java list (a class implementing \c java.util.List) is declared as a %Qore list, as every Java list is
        converted to one.  A Java map (a class implementing \c java.util.Map) is converted to a %Qore hash when all its
        keys are strings, so a parameter that takes a map is declared as a hash, and a return value or field is
        declared as a hash only if its declared key type is \c String (see org.qore.jni.JavaCollectionTypes),
        otherwise as \c auto, as it is a hash or a Java object depending on its keys.  A return value or field of a
        class that lists or maps implement or extend (ex: \c java.util.Collection, \c java.io.Serializable) is
        declared as \c auto, as it is a %Qore list or hash when it is a list or a map.  For a list or a map parameter,
        \a altType is set to the type of the Java class, so that a Java object is accepted as well.

        A value of a class that the classes of values converted to %Qore values that are not objects implement or
        extend (ex: \c java.lang.Number, \c java.lang.CharSequence, \c java.lang.Comparable,
        \c java.time.temporal.Temporal, \c java.util.Date) is declared as \c auto (see jni_may_be_converted_value()
        in QoreJniClassMap.cpp).

        @param cls the Java class
        @param altType for a parameter: set to the type of the Java class when a variant taking the Java object is
        needed; not set for a value, whose declared type accepts the Java object if it can be one
        @param pgm the program the type is resolved in
        @param use how the type is used
        @param member for a value: the java.lang.reflect.Method returning it or the java.lang.reflect.Field holding
        it, whose generic type gives the key type of a map; if null, the class gives it
    */
    DLLLOCAL const QoreTypeInfo* getQoreType(jclass cls, const QoreTypeInfo*& altType,
            QoreProgram* pgm = nullptr, JavaTypeUse use = JavaTypeUse::Param, jobject member = nullptr);

    //! Returns the %Qore type declared for a Java value; see getQoreType(jclass, const QoreTypeInfo*&, ...)
    DLLLOCAL const QoreTypeInfo* getQoreType(jclass cls, QoreProgram* pgm = nullptr,
            JavaTypeUse use = JavaTypeUse::Value, jobject member = nullptr) {
        const QoreTypeInfo* altType = nullptr;
        return getQoreType(cls, altType, pgm, use, member);
    }

    //! Returns the %Qore type of an element of the variable arguments array of a varargs method
    /** This is the type of the elements of the array as a parameter (ex: \c *string for \c String..., \c int for
        \c long..., \c auto for \c Object...), which a variable argument given as a separate argument has.

        @param array_cls the Java array class of the variable arguments parameter
        @param pgm the program the type is resolved in
    */
    DLLLOCAL const QoreTypeInfo* getVarargsElementType(jclass array_cls, QoreProgram* pgm = nullptr);

    //! Returns a new copy of the \c Jni namespace that a Program gets when the module is loaded into it
    /** The copy holds only the classes the module creates when it is initialized (\c java.lang.Object,
        \c java.lang.Class, the other bootstrap classes and the \c org::qore::jni API), and none of the classes that
        any Program imported afterwards: an import is visible only in the Program that made it (and in the
        child Programs that inherit that Program's classes).

        The classes that Programs import are created in \c default_jns, which owns them for every Program that
        imports them; it is therefore never copied into a Program after initialization.  Before initialization is
        complete, the copy is made from \c default_jns, which then only holds the bootstrap classes.

        @return a new namespace owned by the caller
    */
    DLLLOCAL QoreNamespace* copyProgramJniNs() {
        // the template is immutable once it is set, so it can be copied without the class-map lock
        if (program_jns) {
            return program_jns->copy();
        }
        // before initialization is complete, the classes are created by the initializing thread only
        return default_jns->copy();
    }

    DLLLOCAL jobject getJavaObject(const QoreObject* o);
    DLLLOCAL jobject getJavaClosure(const ResolvedCallReferenceNode* call);

    DLLLOCAL jarray getJavaArray(const QoreListNode* l, jclass cls, JniExternalProgramData* jpc = nullptr);

    // takes an internal name (ex: java/lang/Class)
    DLLLOCAL LocalReference<jclass> findLoadClass(const char* name, QoreProgram* pgm = nullptr);
    // takes an internal name (ex: java/lang/Class)
    DLLLOCAL LocalReference<jclass> findLoadClass(const QoreString& name, QoreProgram* pgm = nullptr);

    DLLLOCAL JniQoreClass* findCreateQoreClass(Env& env, LocalReference<jclass>& jc, QoreProgram* pgm);

    // create the Qore class from the Java binary name (ex: java.lang.Object)
    DLLLOCAL JniQoreClass* findCreateQoreClass(Env& env, const char* name, QoreProgram* pgm,
            JniExternalProgramData* jpc = nullptr);

    DLLLOCAL JniQoreClass* findCreateQoreClass(Env& env, QoreString& name, const char* jpath, Class* c, bool base,
            QoreProgram* pgm) {
        //printd(5, "QoreJniClassMap::findCreateQoreClass() '%s' base: %d pgm: %p\n", jpath, base, pgm);
        return base
            ? findCreateQoreClassInBase(env, name, jpath, c, pgm)
            : findCreateQoreClassInProgram(name, jpath, c, pgm);
    }

    /** @param name an input/output variable, on input it is the java name for the class, which could
        be an inner class (ex: MyClass$1), on output it is the Qore name for the class (ex: MyClass_1)
        @param jpath the java path to the class
        @param c the Java class object

        @return the new builtin Qore class object wrapping the Java class
    */
    DLLLOCAL JniQoreClass* findCreateQoreClassInProgram(QoreString& name, const char* jpath, Class* c,
        QoreProgram* pgm = nullptr);

    //! Ensures a base class is available in the calling Program's namespace
    /** When a base class is already in the global cache, it may not yet be in the calling
        Program's namespace. This method checks and adds it if needed.
        @note Must be called with the global lock held.
    */
    DLLLOCAL void addClassToProgram(JniQoreClass* qc, const char* jpath, QoreProgram* pgm);

    DLLLOCAL static LocalReference<jclass> getPrimitiveType(qore_type_t t);

    //! Returns the key of a Java class in a class map; called with m held (qore#8072)
    /** A Java class is identified by its name and its class loader, so classes of the same name from different class
        loaders are different classes.  The key of a class is its Java internal name if the map has no class of that
        name, or has this class under it (a class in the map, a class whose creation is in progress, or a class that a
        pending class type is for).  Otherwise the class has a key of its own made of the name and a suffix,
        <tt>&lt;name&gt;;&lt;n&gt;</tt>, which no Java class name can have, as \c ';' cannot be in the name of a Java
        class: the key under which the map has this class, or the first such key that the map does not use.

        The map of a child Program starts with a copy of its parent's map, keys included, so a class of the parent
        has the same key, and the same Qore class, in the child.

        @param env the JNI environment; no Java code is called
        @param map the class map
        @param jpath the Java internal name of the class
        @param jc the Java class
    */
    DLLLOCAL static std::string getClassKey(Env& env, const QoreJniClassMapBase& map, const char* jpath, jclass jc);

    //! Returns true if the Java class is a class of the base class loaders, which has a class in the global map
    /** The classes of the bootstrap class loader (when the module's class loader is not known), of the module's class
        loader and of the JVM's system class loader
    */
    DLLLOCAL bool isBaseClass(Env& env, jclass jc) const;

protected:
    //! returns the declared %Qore type of a Java class; called by getQoreType(), which completes a value's type
    DLLLOCAL const QoreTypeInfo* getQoreTypeIntern(Env& env, jclass cls, const QoreTypeInfo*& altType,
            QoreProgram* pgm, JavaTypeUse use, jobject member);

    //! Gets the type of a Java class of a Program that has a key of its own in the Program's class map (qore#8072)
    /** A class with the name of another class of the Program's map, from another class loader, has a key of its own
        (see getClassKey()) and cannot be found by its name: its class is used if it is created, or is the class built
        on the thread; otherwise it is created now if no class is built on the thread, and its type is \c auto if one
        is (a type in the no-create mode names no class then).

        @param class_type set to the or-nothing type of the class, if the class has a key of its own

        @return true if the class has a key of its own, false if it has its name as its key, and its type is found by
        its name
    */
    DLLLOCAL bool getOwnKeyClassType(Env& env, jclass cls, const char* cname, const char* jname, QoreProgram* pgm,
            JniExternalProgramData* jpc, const QoreTypeInfo*& class_type);

    // map of java class names to their declared Qore types; see jtmap in QoreJniClassMap.cpp
    typedef std::map<const std::string, const QoreTypeInfo*> jtmap_t;
    // map for Qore types from Java classes
    static jtmap_t jtmap;

    // struct of type info and primitive type descriptor strings
    struct qore_java_primitive_info_t {
        const QoreTypeInfo* typeInfo;
        const char* descriptor;
    };
    // map of java primitive type names to type and descriptor info
    typedef std::map<const char*, struct qore_java_primitive_info_t, ltstr> jpmap_t;
    static jpmap_t jpmap;

    // map of Qore base types to java classes
    typedef std::map<qore_type_t, GlobalReference<jclass>> qt2jmap_t;
    static qt2jmap_t qt2jmap;

    // parent namespace for jni module functionality; the global owner of every class loaded by the base class
    // loader, which every Program that imports such a class gets a copy of; never copied into a Program after
    // initialization (see program_jns)
    QoreNamespace* default_jns = new QoreNamespace("Jni");

    // the Jni namespace as it is after initialization, which every new Program gets a copy of; set once at the
    // end of initIntern() and never changed afterwards, so that a class imported by one Program is not visible in
    // Programs created afterwards
    QoreNamespace* program_jns = nullptr;

    // class loader
    GlobalReference<jobject> baseClassLoader;
    //! the JVM's system class loader: its classes are global classes, as when they are loaded by name
    GlobalReference<jobject> systemClassLoader;

    //! Adds the variants of the methods of a Java class
    /** @param access_target the code that the package of a method with package access must be open to (see
        BaseMethod::initPackageAccess())
    */
    DLLLOCAL void doMethods(JniQoreClass& qc, Class* jc, QoreProgram* pgm, const JniAccessTarget& access_target);
    //! How the methods given to doMethodsIntern() are related to the class
    enum class MethodOrigin : unsigned char {
        //! methods of the class
        Own,
        //! methods of a Java superclass in the package of the class (see doIntermediateMethods())
        SuperSamePackage,
        //! methods of a Java superclass in another package (see doIntermediateMethods())
        SuperOtherPackage,
    };

    DLLLOCAL void doMethodsIntern(JniQoreClass& qc, Class* jc, QoreProgram* pgm, Env& env,
        jobjectArray mArray, const JniAccessTarget& access_target, MethodOrigin origin = MethodOrigin::Own);

    //! Adds the variants of the methods of the Java superclasses between a Java class and the nearest generated class
    //! that it extends through them (qore#8753)
    /** The Qore class of the generated class is the first base class of the class, and is not virtual, so that Qore
        runs its constructor and destructor (see QoreJniClassMap::addSuperClasses()); the Qore classes of the Java
        superclasses are virtual base classes after it.  As Qore finds a method in the base classes in their order,
        the methods of the Java superclasses (ex: an override of a method of the Qore class) are added to the class,
        so that they take precedence over the methods of the Qore class, as in Java.  The variants that the class
        already has are not added, so its own methods and the methods of a nearer superclass are used; the methods
        that Java does not inherit (private methods, and methods with package access of a class of another package)
        are not added.  The Java superclasses are found with reflection, as their %Qore classes can still be in
        progress; the variants added are methods of the class, which call the Java method of the object
    */
    DLLLOCAL void doIntermediateMethods(JniQoreClass& qc, Class* jc, QoreProgram* pgm, Env& env,
        const JniAccessTarget& access_target);

    //! Adds the variants of the default methods that a class inherits from its interfaces and that implement an
    //! abstract declaration of a supertype
    /** A variant is found in the parent classes in the order they are declared, depth first: the abstract
        declaration of the method in a parent class (ex: an interface that the superclass implements) could be found
        before the default method of another interface, which would make the class abstract (qore#7702).  The
        variant of the class calls the method of the object, as Java does.
    */
    DLLLOCAL void doInheritedDefaultMethods(JniQoreClass& qc, Class* jc, QoreProgram* pgm, Env& env,
        const JniAccessTarget& access_target);

    //! Adds a variant for an inherited public Java method with fixed parameters and the given parameter types
    /** A variant that a parent class has for a public Java method with fixed parameters (ex: \c A.m(String)) is added
        to the class, calling the Java method, when the class has a varargs method with the same name (ex:
        \c B.m(String...)) whose variant taking the variable arguments as separate arguments would have its
        parameter types: %Qore calls a variant of the class before one of its parents, so that variant would be
        called instead of the parent's, while Java calls the method with fixed parameters.  Bridge methods are not
        used, and if several methods have the parameter types, the method is chosen as for the methods of a class
        (see jni_choose_variant() in QoreJniClassMap.cpp).

        @param qc the class
        @param jc the Java class
        @param name the name of the %Qore method
        @param is_static true for a static method
        @param params the parameter types
        @param pgm the program the types are resolved in

        @return true if the variant was added; false if no public Java method with fixed parameters has the
        parameter types (ex: the parent's variant is one of a varargs method)
        @param partial_flags the flags that keep a call with partial arguments from matching the variant (see
        BaseMethod::getPartialArgsFlags())
        @param access_target the code that the package of a method with package access must be open to (see
        BaseMethod::initPackageAccess())
    */
    DLLLOCAL bool addInheritedFixedArityVariant(JniQoreClass& qc, Class* jc, const char* name, bool is_static,
            const type_vec_t& params, QoreProgram* pgm, int64 partial_flags, const JniAccessTarget& access_target);

    DLLLOCAL void doFields(JniQoreClass& qc, Class* jc, QoreProgram* pgm = nullptr);

    //! Adds the variants of the constructors of a Java class
    /** @param access_target the code that the package of a constructor with package access must be open to (see
        BaseMethod::initPackageAccess())
    */
    DLLLOCAL void doConstructors(JniQoreClass& qc, Class* jc, QoreProgram* pgm,
        const JniAccessTarget& access_target);

    // add Java parent classes and interfaces as Qore parent classes
    DLLLOCAL void addSuperClasses(JniQoreClass* qc, Class* jc, const char* jpath, QoreProgram* pgm = nullptr,
        JniExternalProgramData* jpc = nullptr);

    //! Populates the %Qore class with the constructors, methods and fields of the Java class
    /** @param access_target the code that the package of a constructor or method with package access must be open
        to for the member to be called: the unnamed module of the class loader of the %Program that the class is
        created for, whose class \c QoreJavaDynamicApi calls the members, with that %Program, or
        Globals::allUnnamedModule for a class of the shared class loader, whose members the code of every %Program
        calls (qore#8285, qore#8566, see BaseMethod::initPackageAccess())
    */
    DLLLOCAL void populateQoreClass(JniQoreClass& qc, Class* jc, QoreProgram* pgm,
        const JniAccessTarget& access_target);

    DLLLOCAL void addSuperClass(Env& env, JniQoreClass& qc, Class* parent, bool interface,
        QoreProgram* pgm = nullptr, JniExternalProgramData* jpc = nullptr);

    //! Adds the Qore class of the nearest generated Java superclass of a class as its first base class, if the class
    //! extends the generated class through other Java classes (qore#8753)
    /** @param parent the Java superclass of the class
    */
    DLLLOCAL void addIndirectQoreBaseClass(Env& env, JniQoreClass& qc, jclass parent);

    DLLLOCAL JniQoreClass* createClassInNamespace(QoreNamespace* ns, QoreNamespace& jns, const char* jpath,
        Class* jc, JniQoreClass* qc, QoreJniClassMapBase& map, QoreProgram* pgm);

    //! Build-time lookup that resolves a same-thread in-progress class to its partial placeholder.
    /** Returns the fully-created class for \a jpath in \a map, or the not-yet-populated partial if
        \a jpath is currently being created by the calling thread (same-thread self-reference), or
        nullptr otherwise.  Must be called with \c m NOT held (it takes \c m briefly).

        Half-built classes are never published to the class map (only recorded in the in-progress
        marker), so a plain find() never returns a partial.  This helper restores, for the build-time
        lookups that must short-circuit a self-reference (addSuperClass(), getQoreType()), the
        behavior the old code got by publishing the half-built class into the map under a
        globally-held \c m: without it, a self-reference would re-enter class creation and copy a
        partial class into a Program via addClassToProgram().  Other-thread in-progress classes
        return nullptr here; the caller then re-enters createClassInNamespace(), which waits for the
        concurrent build to complete.
    */
    DLLLOCAL JniQoreClass* findClassOrSelfPartial(QoreJniClassMapBase& map, const char* jpath);
    DLLLOCAL JniQoreClass* findCreateQoreClassInBase(Env& env, QoreString& name, const char* jpath, Class* c, QoreProgram* pgm);
    DLLLOCAL Class* loadClass(Env& env, const char* name, bool& base, JniExternalProgramData* jpc = nullptr);

    //! Loads a class with the builtin class loader only, with no fallback to the class loader of a Program
    /** used for the types of a class of the global class map (qore#8887); sets \a base to true

        @throw jni::JavaException the class cannot be loaded by the builtin class loader
    */
    DLLLOCAL Class* loadBuiltinClass(Env& env, const char* name, bool& base, JniExternalProgramData* jpc);

public:
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
    //! The class of a Java type in a signature: a class, or the pending class type of a class that cannot be created
    //! now (qore#7703)
    struct TypeClass {
        //! the class, if it can be used
        JniQoreClass* qc = nullptr;
        //! the or-nothing type of the class or of its pending class type; nullptr if the class cannot be resolved in
        //! the no-create mode (see JniTypeNoCreateScope)
        const QoreTypeInfo* or_nothing_type = nullptr;
    };

    //! Returns the class of a Java type in a signature, following the type rules of qore#7703
    /** 1. a class that is created (in the class maps or in the namespaces) is used;
        2. the class that is built on the thread as the innermost build is used (its partial class);
        3. a class whose creation is in progress, on any thread, gets a pending class type (no wait);
        4. a class that is not created gets a pending class type and is queued for creation if a class is built on the
           thread; otherwise it is created

        In the no-create mode, a class is never created and no pending class type is created.

        @param actual the Java class of the type, if known: if the class that its name loads is another class of the
        same name, from another class loader, this class is used (qore#8072)

        @return false if the type is relaxed to \c auto (the class cannot be loaded)
    */
    DLLLOCAL bool getTypeClass(Env& env, const char* cname, const char* jname, QoreProgram* pgm,
            JniExternalProgramData* jpc, TypeClass& rv, jclass actual = nullptr);

    //! Returns the pending class type of a Java class in the given map, creating it if necessary; called with m held
    /** @param map the class map of the scope of the class: this one for a global class, the Program's for a class of
        a Program
        @param jpath the Java internal name of the class
        @param path the Qore path of the class, if known (a class in progress), otherwise nullptr: it is reserved with
        the naming rules of the class's scope
        @param jc the Java class, which gets a new reference
        @param pgm the Program, for a Program-scoped class
        @param cname the Java binary name of the class
        @param jns the root of the Jni namespace of the class's scope

        @return the entry, or nullptr if the class exists in the namespace with the Java name
    */
    DLLLOCAL QoreJniClassMapBase::PendingClassEntry* getCreatePendingClass(QoreJniClassMapBase& map, const char* jpath,
            const char* path, Class* jc, QoreProgram* pgm, const char* cname, QoreNamespace& jns);

    //! Validates the binding of the pending class type of a Java class that is being published; called with m held
    /** @return the pending class type to bind once the class is published, or nullptr
    */
    DLLLOCAL QorePendingClass* checkBindPending(QoreJniClassMapBase& map, const char* jpath, JniQoreClass* cls);

    //! Binds a pending class type once its class is published; called with m held
    DLLLOCAL void bindPending(QoreJniClassMapBase& map, const char* jpath, QorePendingClass* pending,
            JniQoreClass* cls);

    //! Returns the entry of a placeholder class of a pending class type, or nullptr; called with m held
    DLLLOCAL QoreJniClassMapBase::PendingClassEntry* findPlaceholder(const QoreClass* cls);

    //! Creates the classes queued while classes were built on the thread, once the outermost build is published
    DLLLOCAL void drainDeferredClasses(QoreProgram* pgm);

    //! the pending class types by their placeholder classes, in every class map; guarded by m
    ForkAbandonedContainer<std::map<const QoreClass*, QoreJniClassMapBase::PendingClassEntry*>> placeholders;

    //! the pending class types to bind once the classes created by initIntern() are published
    std::vector<std::tuple<QorePendingClassPtr, JniQoreClass*, std::string>> bootstrap_bind;
#endif

    //! Throws JniPartialClassRefused if the partial class of a build in progress on the thread cannot be given to
    //! the caller: while a constant value is converted (qore#7703); called with m held
    DLLLOCAL static void checkPartialHandOut(const QoreJniClassMapBase::ClassCreateInProgress& marker);

public:
#ifdef _QORE_HAS_PENDING_CLASS_TYPE
    //! Returns true if the two types are the same, also when one names the class of the other with an unbound pending
    //! class type (qore#7703)
    DLLLOCAL bool typeEqual(const QoreTypeInfo* a, const QoreTypeInfo* b);

    //! Returns true if the name of a compound type names an unbound pending class type of the global class map or of
    //! \a ctx, as a whole name (ex: \c "list<Jni::a::Foo>" names \c Jni::a::Foo, but not \c Jni::a::Fo); called
    //! with m held
    DLLLOCAL bool typeNameNamesUnboundPending(const char* name, JniExternalProgramData* ctx);

    //! Returns the Java class of a placeholder class of an unbound pending class type, or the class it is bound to
    /** @return true if \a cls is a placeholder class; \a bound is then set to the class bound, or nullptr, in which
        case \a jcls is set to the Java class
    */
    DLLLOCAL bool resolvePlaceholder(Env& env, const QoreClass* cls, const QoreClass*& bound,
            LocalReference<jclass>& jcls);

    //! Releases the pending class types of a Program's class map, at the Program's teardown or when its jni data is
    //! destroyed
    DLLLOCAL void releaseProgramPending(QoreJniClassMapBase& map);

    //! the number of pending class types that are not bound; a fast check for typeEqual()
    std::atomic<int> unbound_pending{0};
#endif

#ifdef DEBUG
    //! the number of classes whose members were added after they were published in a namespace (qore#7702)
    static std::atomic<int64> dbg_populated_after_publish;
    //! the number of warnings made with m held that were printed once the thread released it
    static std::atomic<int64> dbg_warnings_after_unlock;
    //! the number of warnings printed with m held (a warning that could not be kept)
    static std::atomic<int64> dbg_warnings_locked;
#endif

private:
    // initialization flag
    static bool init_done;

    //! the thread that runs initIntern(), while it runs; the classes that it creates meanwhile are published at its end
    std::atomic<int> bootstrap_tid{0};

    //! if initIntern() failed, at any point: no class can be created or used then, as the rollback of the
    //! initialization destroys the class map; guarded by m (qore#7985)
    bool bootstrap_failed = false;

    //! the thread that runs initIntern(), from its start until it succeeds; another thread cannot use the class map
    //! meanwhile (see checkUsable()), also once the classes are published, as the initialization can still fail and
    //! its rollback destroy them; set and cleared under m (qore#7985)
    std::atomic<int> init_tid{0};

    //! Throws an exception if the calling thread cannot use the class map: while another thread initializes the
    //! module, as the classes of the initialization are not published yet, or once the initialization has failed, as
    //! its rollback destroys the class map (qore#7985); called with m held before the map or a namespace is searched
    DLLLOCAL void checkUsable(const char* jpath) const;

    //! the classes created by initIntern(), in the order they were built, with their namespaces
    /** They are published in their namespaces at the end of initIntern(), once the members of all of them have been
        added: the members of a class are added before it is published (qore#7702)
    */
    std::vector<std::pair<QoreNamespace*, JniQoreClass*>> bootstrap_unpublished;

    //! the Java paths of the classes created by initIntern() that are added to a Program once they are published (see
    //! addClassToProgram())
    std::vector<std::pair<std::string, QoreProgram*>> bootstrap_add_to_program;

    //! the classes created by initIntern() whose Java references are saved once they are published (see saveClass())
    /** The key of the compilation cache is the class's signature hash, which is set when the class is published:
        saving a class before that read an unset hash (an assertion in a debug libqore)
    */
    std::vector<std::pair<JniExternalProgramData*, JniQoreClass*>> bootstrap_save;

    class BootstrapPublisher;
    friend class BootstrapPublisher;
    class InitFailureGuard;
    friend class InitFailureGuard;

    DLLLOCAL void initIntern(QoreProgram* pgm);

#ifdef DEBUG
    //! test hook: another thread tries to create a class while the module is initialized, and the result is printed
    //! to stderr (qore#7985, see test/jni-startup-failure.qtest)
    DLLLOCAL void dbgStartupOtherThread(QoreProgram* pgm);
#endif

    DLLLOCAL jarray getJavaArrayIntern(Env& env, const QoreListNode* l, jclass cls, JniExternalProgramData* jpc);

    DLLLOCAL Class* loadProgramClass(Env& env, const char* name, JniExternalProgramData* jpc);

#ifdef JNI_INIT_BACKGROUND
    static std::mutex init_mutex;
    static std::condition_variable init_cond;

    DLLLOCAL static void staticInitBackground(ExceptionSink* xsink, void* pgm);

    class InitSignaler {
    public:
        DLLLOCAL ~InitSignaler() {
            init_cond.notify_one();
        }

        std::lock_guard<std::mutex> init_guard();
    };
#endif
};

extern QoreJniClassMap qjcm;

//! access code modifiers
enum qore_method_type_t {
    QMT_CONSTRUCTOR = (1 << 0),
    QMT_NORMAL = (1 << 1),
    QMT_STATIC = (1 << 2),
};

class QoreJavaParamHelper {
public:
    DLLLOCAL QoreJavaParamHelper(Env& env, const char* mname, jclass parent_class, const QoreClass* qore_parent);

    DLLLOCAL void add(LocalReference<jobject>& params);

    // returns 0 if the types are not equal, -1 (skip) if they are equal
    DLLLOCAL int checkVariant(LocalReference<jobject>& params, qore_method_type_t method_type);

    // returns true if the parent class has a final method with matching name and params
    DLLLOCAL bool isFinalMethod(const char* name, LocalReference<jobject>& params);

    //! Returns the method of a Java parent class or interface that a %Qore method variant overrides, if any
    /** A %Qore variant overrides a Java method with the same name, declared in a Java class or interface that the
        %Qore class inherits, other than \c java.lang.Object, if its parameter types are those of a variant that the jni
        module declares for the Java method (see QoreJniClassMap::getQoreType())

        @param name the name of the method
        @param v the variant
        @param pgm the program
        @param class_loader the class loader of the class being generated
        @param qcls the %Qore class being generated, whose Java parent classes and interfaces are searched

        @return the java.lang.reflect.Method object, or no value
    */
    DLLLOCAL LocalReference<jobject> findOverriddenMethod(const char* name, const QoreExternalMethodVariant& v,
            QoreProgram* pgm, jobject class_loader, const QoreClass& qcls);

private:
    Env& env;
    const char* mname;
    jclass parent_class;
    const QoreClass* qore_parent;
    LocalReference<jobject> plist;
};

/* With QORE_JNI_PROGRAM_DATA_SINK (Qore with qore#6786, see defs.h), the jni data of a Program derives from
   AbstractQoreProgramExternalDataEx, whose callbacks report errors in an ExceptionSink: a failed copy fails the
   creation of the child Program with the module's exception, and the errors of the release reach the code that
   deletes the Program (qore#6917); with an older Qore, from AbstractQoreProgramExternalData, whose callbacks cannot
   report errors.  libqore finds the class with dynamic_cast, so the multiple inheritance is supported.
*/
#ifdef QORE_JNI_PROGRAM_DATA_SINK
typedef AbstractQoreProgramExternalDataEx JniExternalProgramDataBase;
#else
typedef AbstractQoreProgramExternalData JniExternalProgramDataBase;
#endif

class JniExternalProgramData : public JniExternalProgramDataBase, public QoreJniClassMapBase {
public:
    DLLLOCAL JniExternalProgramData(QoreNamespace* n_jni, QoreProgram* pgm);

    DLLLOCAL JniExternalProgramData(const JniExternalProgramData& parent, Env& env, QoreProgram* pgm);

    // delete the copy constructor
    JniExternalProgramData(const JniExternalProgramData& parent) = delete;

    DLLLOCAL virtual ~JniExternalProgramData();

    DLLLOCAL jobject getClassLoader() const {
        return classLoader;
    }

    DLLLOCAL void setClassLoader(jobject classLoader) {
        this->classLoader = classLoader;
    }

    DLLLOCAL jclass getDynamicApi() const {
        assert(dynamicApi);
        return dynamicApi;
    }

    DLLLOCAL jmethodID getNewInstanceId() const {
        assert(methodQoreJavaDynamicApiNewInstance);
        return methodQoreJavaDynamicApiNewInstance;
    }

    DLLLOCAL jmethodID getInvokeMethodId() const {
        assert(methodQoreJavaDynamicApiInvokeMethod);
        return methodQoreJavaDynamicApiInvokeMethod;
    }

    DLLLOCAL jmethodID getInvokeMethodNonvirtualId() const {
        assert(methodQoreJavaDynamicApiInvokeMethodNonvirtual);
        return methodQoreJavaDynamicApiInvokeMethodNonvirtual;
    }

    DLLLOCAL jmethodID getGetConnectionMethodId() const {
        assert(methodQoreJavaDynamicApiGetConnection);
        return methodQoreJavaDynamicApiGetConnection;
    }

    //! QoreJavaDynamicApi.getRestrictedConnection(): connects with a driver of the given classes (qore#7867)
    DLLLOCAL jmethodID getGetRestrictedConnectionMethodId() const {
        assert(methodQoreJavaDynamicApiGetRestrictedConnection);
        return methodQoreJavaDynamicApiGetRestrictedConnection;
    }

    DLLLOCAL jmethodID getFieldId() const {
        assert(methodQoreJavaDynamicApiGetField);
        return methodQoreJavaDynamicApiGetField;
    }

    DLLLOCAL QoreNamespace* getJniNamespace() const {
        return jni;
    }

    //! Adds a classpath to the class loader
    /** @param env the JNI environment
        @param path the classpath
        @param source the input that the classpath comes from (ex: the module command), for the error
        @param checked the classpath as a filesystem policy checked it (the result of jni_check_classpath_policy()):
        if not null, exactly its files are added, and \a path is not resolved again (qore#6818); if null (no policy
        governs the classpath), \a path is added

        @throw JNI-CLASSPATH-ERROR the class loader raised a Java exception while the classpath was added (qore#6779)
    */
    DLLLOCAL void addClasspath(Env& env, jstring path, const char* source, jobject checked);
    //! Adds a classpath (the Java string that was checked) to the classpath that every Program shares
    /** The classpath of the topmost QoreURLClassLoader of the chain of parents of this Program's class loader, which
        every Program's class loader delegates to, also that of a library module's Program (qore#8288); with no parent
        class loader that is a QoreURLClassLoader, the classpath is added to this class loader; see addClasspath()
        for the parameters and the error
    */
    DLLLOCAL void addGlobalClasspath(Env& env, jstring path, const char* source);

    //! Marks the data as not attached to its Program, which is alive, before it is dereferenced (qore#8872)
    /** The destructor then leaves the state of the Program's jdbc connections, which only the teardown of the Program
        may mark deleted, and releases the class loader as when the constructor fails (see
        releaseFailedClassLoader()), so that the thread does not keep it as its context class loader
    */
    DLLLOCAL void markUnattached() noexcept {
        unattached = true;
    }

    //! Attaches \a jpc to \a pgm, which is alive, as its jni data, and returns it
    /** The caller gives its reference to \a jpc in any case: if the Program cannot take it (ex: its entry cannot be
        allocated), the data is marked unattached and released, and the error of the attachment is raised; the errors
        of the release are reported as unhandled exceptions (qore#8872)
    */
    DLLLOCAL static JniExternalProgramData* attach(QoreProgram* pgm, JniExternalProgramData* jpc);

private:
    //! Releases the class loader of a root Program's jni data whose constructor failed
    DLLLOCAL void releaseFailedClassLoader(Env& env) noexcept;

public:

    // returns Java byte code (byte[]) for a Qore class
    DLLLOCAL LocalReference<jbyteArray> generateByteCode(Env& env, jobject class_loader,
            const QoreString& qpath, jstring jname, const char* module, const QoreClass* qc);

    // returns a raw class type description for Java bytecode generation
    DLLLOCAL LocalReference<jobject> getJavaRawClassTypeDefinition(Env& env, jobject class_loader,
        const QoreClass* cls);

    // returns a type description for a concrete type or a future type for Java bytecode generation
    DLLLOCAL LocalReference<jobject> getJavaTypeDefinition(Env& env, jobject class_loader,
        const QoreTypeInfo* ti, bool no_void = false, const QoreClass* generic_context = nullptr,
        bool generic_position = false);

    DLLLOCAL void overrideCompatTypes(bool compat_types) {
        compat_types_override.store(compat_types ? 1 : 0, std::memory_order_relaxed);
        //printd(5, "JniExternalProgramData::overrideCompatTypes(%d) this: %p\n", compat_types, this);
    }

    DLLLOCAL bool getCompatTypes() const {
        int setting = compat_types_override.load(std::memory_order_relaxed);
        return setting < 0 ? jni_compat_types : setting != 0;
    }

    //! Returns the lock of the save object callbacks of all Programs
    /** Held only to swap a callback or take a reference to it.  One process-wide lock, so that the module's fork handler
        can initialize it again in a child process created with fork(): a thread of the parent can have held it, while
        the threads that the child starts must still exclude each other.  Never destroyed, as a Program's data can be
        destroyed during the process's static destruction; created by Jvm::registerForkHandler(), as the fork handler
        cannot allocate memory
    */
    DLLLOCAL static QoreThreadLock& saveObjectCallbackLock();

    //! Sets the save object callback, and returns the one that it replaces
    /** The callbacks are swapped atomically under the lock (qore#6790), so that each call gets the callback that it
        replaced, also when several threads set callbacks at once: a callback that forwards to the one returned (that
        chains it) never loses one set by another thread (qoretechnologies/qore#8753).

        @return the callback replaced, or nullptr if there was none; the caller owns the reference and must release it
        with deref(), with no lock held, as releasing the last reference to the callback can run Qore code, for example
        the destructor of an object that only the callback holds; if the old callback is running (see
        getSaveObjectCallbackRef()), save_object() holds its own reference to it until it returns
    */
    DLLLOCAL ResolvedCallReferenceNode* swapSaveObjectCallback(const ResolvedCallReferenceNode* save_object_callback) {
        ResolvedCallReferenceNode* new_callback = save_object_callback ? save_object_callback->refRefSelf()
            : nullptr;
        // the member is swapped under the lock (qore#6790); the old callback is released by the caller after the lock
        // is released, as its release can run Qore code, which could set the callback again
        AutoLocker al(saveObjectCallbackLock());
        ResolvedCallReferenceNode* old = this->save_object_callback;
#ifdef DEBUG
        if (dbg_jni_save_object_gate_set.load(std::memory_order_acquire)) {
            dbg_jni_run_save_object_gate();
        }
#endif
        this->save_object_callback = new_callback;
        return old;
    }

    //! Returns a new reference to the save object callback, or nullptr if there is none
    /** The caller owns the reference and must release it with deref(), with no lock held, as releasing the last
        reference to the callback can run Qore code; the reference keeps the callback valid while it runs, also if the
        callback is replaced or removed meanwhile by swapSaveObjectCallback(), by another thread or by the callback
        itself (qore#6790)
    */
    DLLLOCAL ResolvedCallReferenceNode* getSaveObjectCallbackRef() const {
        AutoLocker al(saveObjectCallbackLock());
        return save_object_callback ? save_object_callback->refRefSelf() : nullptr;
    }

#ifdef QORE_JNI_PROGRAM_DATA_SINK
    // the legacy (final) callbacks stay visible through this type
    using AbstractQoreProgramExternalDataEx::copy;
    using AbstractQoreProgramExternalDataEx::doDeref;

    //! Returns the jni data of a child Program created from the Program of this object
    /** Never throws: an error is raised in \a xsink, which fails the creation of the child Program with the module's
        exception (qore#6917), and nullptr is returned
    */
    DLLLOCAL AbstractQoreProgramExternalData* copy(QoreProgram* pgm, ExceptionSink* xsink) const noexcept override;

    //! Releases the data and deletes the object
    /** Never throws: the errors of the release (of the save object callback, which can run %Qore code, of the class
        loader and of the JVM garbage collection hint) are raised in \a xsink, the sink of the code that deletes the
        Program (qore#6917).  The data needs no init(), so a copy whose init() never ran (when the copy of the data of
        another module fails) is released in the same way.
    */
    DLLLOCAL void doDeref(ExceptionSink* xsink) noexcept override;
#else
    //! Returns the jni data of a child Program created from the Program of this object
    /** Never throws: libqore calls it from the constructor of the child Program, where a C++ exception ends the
        process in std::terminate(), and it cannot report an error, so if the data cannot be copied, the error is
        reported on stderr, and nullptr is returned: the child Program is created without the jni data of its parent
        (qore#6787)
    */
    DLLLOCAL virtual AbstractQoreProgramExternalData* copy(QoreProgram* pgm) const noexcept;

    DLLLOCAL virtual void doDeref();
#endif

    //! Clears the compilation cache (the map of Qore classes to Java classes)
    /** The cache is guarded by codeGenLock, which this never waits for (qore#6855): it is taken by the thread that
        generates code, which can wait for a Java compiler running on another thread, and that compiler clears the
        cache when it ends.  So the cache is cleared at once if codeGenLock is free or held by this thread; otherwise
        the clear is left to the thread that holds it, which clears the cache when it releases its outermost hold
        (see CodeGenLocker), after the code it generates, as if the clear had come after it.
    */
    DLLLOCAL void clearCompilationCache();

#ifdef DEBUG
    //! Returns the number of entries in the compilation cache (DEBUG builds only, for tests)
    DLLLOCAL size_t getCompilationCacheSizeForTest();

    //! Returns the save object callback lock, for a debug hold (see Globals::dbgHoldContext())
    DLLLOCAL QoreThreadLock& dbgSaveObjectLock() {
        return saveObjectCallbackLock();
    }
#endif

    DLLLOCAL void saveClass(const QoreClass& qc, LocalReference<jclass> jcls);

    DLLLOCAL jclass findJavaClass(const QoreClass& qc);

    DLLLOCAL LocalReference<jclass> getClassForValue(const QoreObject* o);

    DLLLOCAL LocalReference<jclass> getJavaClassForQoreClass(Env& env, const QoreClass* qc);

    // Returns a Java object corresponding to the given Qore object
    /** A Java class for the given Qore class is created dynamically if necessary
     */
    DLLLOCAL LocalReference<jobject> getJavaObject(const QoreObject* o);

    DLLLOCAL LocalReference<jstring> getJavaNameForClass(Env& env, const QoreClass& qc);

    DLLLOCAL bool addInjectedModule(const char* mod);

    DLLLOCAL bool isInjectedModule(const char* mod) const;

    //! Sets the thread's Java context to the class loader of the Program context, and returns its jni data
    /** As jni_get_context_unconditional(), \a pgm is set to the Program, which can be the global Java context
        Program, held by \a holder then, which the caller keeps for as long as it uses the Program or its jni data
        (qore#6829)
    */
    DLLLOCAL static JniExternalProgramData* setContext(QoreProgram*& pgm, JniContextProgramHolder& holder) {
        Env env;
        return setContext(env, pgm, holder);
    }

    //! Sets the thread's Java context to the class loader of the Program context
    DLLLOCAL static void setContext(Env& env);

    DLLLOCAL static JniExternalProgramData* setContext(Env& env, QoreProgram*& pgm, JniContextProgramHolder& holder);

    //! Sets the Java context of a thread that has just been attached to the JVM (see jni::Env's constructor)
    /** As setContext(), but once the module's shutdown has started (see Globals::isShuttingDown()), a thread with no
        Program context gets no Java context: the global Java context Program, which is being deleted or has been
        deleted, is not created again; a Program created then would never be deleted (qore#6799).  The shutdown starts
        just before the global context Program is deleted, so a thread newly attached to the JVM between the start of
        the shutdown and the deletion gets no Java context either, which matters little, as Java calls of %Qore code
        through proxies are refused then (see QoreCodeDispatcher::dispatch()).
    */
    DLLLOCAL static void setAttachContext(Env& env);

    DLLLOCAL static bool compatTypes();

    //! Returns true if the given Program's jni data exists (it has been created and not yet destroyed)
    /** Reads no data of the Program, so it can be called by a thread that is not in the Program while the Program's
        teardown destroys its jni data
    */
    DLLLOCAL static bool hasProgramData(const QoreProgram* pgm);

    //! Returns a new local reference to the class loader of the given Program's jni data, or nullptr if the Program
    //! has no jni data or no class loader (qore#8566)
    /** Reads no data of the Program, so it can be called by a thread that is not in the Program while the Program's
        teardown destroys its jni data: the data is kept alive by the lock of the registry of the Programs with jni
        data while the reference is made; the caller deletes the reference.  Raises nothing (a Java exception that
        making the reference raises is cleared)
    */
    DLLLOCAL static jobject getProgramClassLoader(JNIEnv* e, const QoreProgram* pgm) noexcept;

    //! Returns the Program of the jni data
    DLLLOCAL QoreProgram* getProgram() const {
        return pgm;
    }

    //! Clears the compilation cache of the jni data of the Program, if it has jni data; returns false if not
    /** For a thread that is not in the Program: the data is kept alive by the lock of the registry of the Programs
        with jni data, which the data's destructor takes to unregister it before it is destroyed; as
        clearCompilationCache(), the cache is cleared without the code generation lock, so a concurrent code
        generation for the Program is not serialized with it
    */
    DLLLOCAL static bool clearCompilationCache(const QoreProgram* pgm);

#ifdef DEBUG
    //! Returns the number of entries in the compilation cache of the Program, -1 if it has no jni data (DEBUG builds
    //! only, for tests; waits for its code generation lock, so it must be called while no thread generates code)
    DLLLOCAL static int64 getCompilationCacheSizeForTest(const QoreProgram* pgm);
#endif

    // get / create JNI program data in the given Qore program
    DLLLOCAL static JniExternalProgramData* getCreateJniProgramData(QoreProgram* pgm);

    // try to get the QoreClass for a dynamically-created JavaClass
    DLLLOCAL static std::unique_ptr<GeneratedBindingLease> tryGetQoreClass(Env& env, jclass obj);

    // load service loader
    DLLLOCAL LocalReference<jobject> loadServiceLoader(Env& env, jclass jcls);

protected:
    // owning QoreProgram object
    QoreProgram* pgm;
    // Jni namespace pointer for the current Program
    QoreNamespace* jni;
    // class loader
    GlobalReference<jobject> classLoader;
    //! true if \c classLoader is the system class loader, whose reference \c Globals::syscl owns (bootstrap mode)
    bool borrowedClassLoader = false;
    //! true if the data could not be attached to its Program, which is alive (see markUnattached())
    bool unattached = false;
#ifdef QORE_JNI_PROGRAM_DATA_SINK
    //! the sink for the errors of the destructor, set by doDeref(ExceptionSink*) just before it deletes the object;
    //! if null, the destructor reports them as unhandled exceptions
    ExceptionSink* deref_xsink = nullptr;
#endif
    // dynamic API class
    GlobalReference<jclass> dynamicApi;
    // call reference for saving object references; saveObjectCallbackLock() must be held when accessing it, and is held
    // only to read, reference, or swap the pointer, never while Qore code runs
    ResolvedCallReferenceNode* save_object_callback = nullptr;

    // QoreJavaDynamicApi.newInstance()
    jmethodID methodQoreJavaDynamicApiNewInstance = 0;
    // QoreJavaDynamicApi.invokeNethod()
    jmethodID methodQoreJavaDynamicApiInvokeMethod = 0;
    // QoreJavaDynamicApi.invokeNethodNonvirtual()
    jmethodID methodQoreJavaDynamicApiInvokeMethodNonvirtual = 0;
    // QoreJavaDynamicApi.getField()
    jmethodID methodQoreJavaDynamicApiGetField = 0;
    // QoreJavaDynamicApi.loadServiceLoader()
    jmethodID methodQoreJavaDynamicApiLoadServiceLoader = 0;
    // QoreJavaDynamicApi.getConnection()
    jmethodID methodQoreJavaDynamicApiGetConnection = 0;
    jmethodID methodQoreJavaDynamicApiGetRestrictedConnection = 0;

    // code generation mutex
    QoreRecursiveThreadLock codeGenLock;
    //! the number of holds of codeGenLock by the thread that holds it; codeGenLock must be held to access it
    unsigned codeGenDepth = 0;
    //! set by clearCompilationCache() when another thread held codeGenLock: that thread clears the compilation cache
    //! when it releases its outermost hold (qore#6855)
    std::atomic<bool> clearPending{false};

    //! Holds codeGenLock for its scope; the outermost hold of a thread runs a pending clear of the compilation cache
    //! when it is taken and when it is released (see clearCompilationCache())
    class CodeGenLocker {
    public:
        DLLLOCAL CodeGenLocker(JniExternalProgramData& data) : data(data) {
            data.codeGenLock.lock();
            // a clear requested while the previous holder was releasing its hold, after it checked for one, is run
            // before the cache is used
            if (!data.codeGenDepth++ && data.clearPending.exchange(false, std::memory_order_acq_rel)) {
                data.q2jmap.clear();
            }
        }

        DLLLOCAL ~CodeGenLocker() {
            if (!--data.codeGenDepth && data.clearPending.exchange(false, std::memory_order_acq_rel)) {
                data.q2jmap.clear();
            }
            data.codeGenLock.unlock();
        }

        CodeGenLocker(const CodeGenLocker&) = delete;
        CodeGenLocker& operator=(const CodeGenLocker&) = delete;

    private:
        JniExternalProgramData& data;
    };

    // map of Qore class hashes to Java classes; class signature hash -> jclass
    /** codeGenLock must be held when accessing this data
     */
    typedef ForkAbandonedContainer<std::map<std::string, GlobalReference<jclass>>> q2jmap_t;
    q2jmap_t q2jmap;

    //! the number of Programs with jni data that have been deleted in the process
    /** Increased when the class loader of the Program has been cleared.  q2jmap can have Java classes of a parent
        Program, which cannot be used any more when that Program is deleted: the map is checked for them when this number
        has changed since the last check, so that a lookup costs one atomic read more while no Program is deleted
    */
    DLLLOCAL static std::atomic<uint64_t> deleted_pgm_count;
    //! the value of deleted_pgm_count for which q2jmap was checked last; codeGenLock must be held
    uint64_t checked_pgm_count = 0;
    //! the number of deleted parent Programs when q2jmap was checked last; codeGenLock must be held
    jint deleted_parent_count = 0;

    //! Removes the Java classes of deleted parent Programs from q2jmap, if any was deleted since the last check
    /** codeGenLock must be held; takes no other lock and loads no Java class

        @param env the JNI environment
        @param pgm_count the value of deleted_pgm_count that the caller read
    */
    DLLLOCAL void removeDeletedClasses(Env& env, uint64_t pgm_count);

    // map of Qore class paths currently being created -> nesting refcount
    /** Refcounted (not a plain set) because the same class path can legitimately be entered
        nested during a single generation pass (e.g. two QoreClass instances that share a
        namespace path, reached through different generation entry points).  A plain set would
        let the inner scope's clear remove the marker the outer scope still needs, both
        dropping the in-progress guard early and tripping the clear assertion.
    */
    typedef ForkAbandonedContainer<std::map<std::string, unsigned>> in_progress_map_t;
    in_progress_map_t in_progress_set;

    //! the compat-types setting of the Program: -1 if it is not set (the module's setting applies), else 0 or 1
    /** Set by the set-compat-types module command at any time, and read without a lock by every conversion and by
        the copy for a child Program, so the setting and its value are one atomic value
    */
    std::atomic<int> compat_types_override{-1};

    // injected module set
    ForkAbandonedContainer<strset_t> injected_module_set;
    mutable QoreThreadLock injected_module_lock;

    // returns true if Java bytecode class creation is in progress
    /** @param qpath the full Qore classpath to the Qore class
    */
    DLLLOCAL bool isCreateInProgress(const std::string& qpath) const {
        return in_progress_set.find(qpath) != in_progress_set.end();
    }

    // returns true if Java bytecode creation is in progress for the given class or any of its ancestors
    /** Eagerly generating a Java class requires its entire superclass chain to be defined first
        (a Java subclass cannot be defined before its superclass).  If any ancestor is currently
        being generated, eagerly generating @p cls would recurse back into that in-progress
        ancestor through parent-class resolution and fail with "<class> is already being created".
        In that case the caller must emit a forward (name-based) type reference instead and let
        the class be generated on demand once the ancestor's generation has completed.

        @param cls the Qore class whose inheritance closure is checked
    */
    DLLLOCAL bool isAncestorCreateInProgress(const QoreClass& cls) const {
        if (isCreateInProgress(cls.getNamespacePath())) {
            return true;
        }
        QoreParentClassIterator ci(cls);
        while (ci.next()) {
            if (isAncestorCreateInProgress(ci.getParentClass())) {
                return true;
            }
        }
        return false;
    }

    // marks the given class as creation in progress (increments the nesting refcount)
    /** @param qpath the full Qore classpath to the Qore class
    */
    DLLLOCAL void setCreateInProgress(const std::string& qpath) {
        ++in_progress_set[qpath];
    }

    // clears one nesting level of creation-in-progress for the given class
    /** the marker remains in effect until the outermost (balancing) call
        @param qpath the full Qore classpath to the Qore class
    */
    DLLLOCAL void clearCreateInProgress(const std::string& qpath) {
        in_progress_map_t::iterator i = in_progress_set.find(qpath);
        assert(i != in_progress_set.end());
        if (!--i->second) {
            in_progress_set.erase(i);
        }
    }

    // initializes the dynamic API in the constructor
    DLLLOCAL void initDynamicApi(Env& env);

    // returns Java byte code (byte[]) for the given Qore class
    DLLLOCAL LocalReference<jbyteArray> generateByteCodeIntern(Env& env, jobject class_loader,
        const QoreClass* qcls, jstring jname = nullptr);

    // returns Java byte code (byte[]) for a wrapper class for Qore functions implemneted as static methods
    DLLLOCAL LocalReference<jbyteArray> generateFunctionClassIntern(Env& env, jobject class_loader, QoreProgram* pgm,
        jstring jname, const char* module, const char* ns_path = nullptr);

    // returns Java byte code (byte[]) for a wrapper class for Qore constants implemneted as static fields
    DLLLOCAL LocalReference<jbyteArray> generateConstantClassIntern(Env& env, jobject class_loader, QoreProgram* pgm,
        jstring jname, const char* module, const char* ns_path = nullptr);

    // Returns a param list of Java type corresponding to the Qore types
    DLLLOCAL jobject getJavaParamList(Env& env, jobject class_loader, const QoreExternalVariant& v,
        unsigned& len, bool do_varargs, bool is_abstract = false, const QoreClass* generic_context = nullptr);

    DLLLOCAL int addConstructorVariant(Env& env, jobject class_loader, const QoreClass& qcls,
        LocalReference<jobject>& bb, const QoreMethod& m, const QoreExternalMethodVariant& v, jclass parent_class,
        QoreJavaParamHelper& jph);

    DLLLOCAL int addNormalMethodVariant(Env& env, jobject class_loader, const QoreClass& qcls,
        LocalReference<jobject>& bb, const QoreMethod& m, const QoreExternalMethodVariant& v,
        QoreJavaParamHelper& jph);

    DLLLOCAL int addStaticMethodVariant(Env& env, jobject class_loader, const QoreClass& qcls,
        LocalReference<jobject>& bb, const QoreMethod& m, const QoreExternalMethodVariant& v,
        QoreJavaParamHelper& jph);

    DLLLOCAL int addFunctionVariant(Env& env, jobject class_loader, LocalReference<jobject>& bb,
        const QoreExternalFunction& func, const QoreExternalVariant& v, QoreProgram* pgm, QoreJavaParamHelper& jph);

    DLLLOCAL int addStaticMethods(Env& env, jobject class_loader,
        const QoreClass& qcls, const QoreMethod& m, QoreJavaParamHelper& jph, LocalReference<jobject>& bb);

    DLLLOCAL int addMethods(Env& env, jobject class_loader, const QoreClass& qcls, LocalReference<jobject>& bb,
        jclass parent_class, const QoreClass* qore_parent, strset_t& mset, const QoreClass* other_base = nullptr);

    DLLLOCAL int addFunctions(Env& env, jobject class_loader, const QoreNamespace& ns, LocalReference<jobject>& bb,
        QoreProgram* pgm);

    DLLLOCAL int addConstants(Env& env, jobject class_loader, jstring jname, const QoreNamespace& ns,
        LocalReference<jobject>& bb, QoreProgram* pgm);

    DLLLOCAL int addClassConstants(Env& env, jstring jname, const QoreClass& qcls,
        LocalReference<jobject>& bb, QoreProgram* pgm);

#ifdef DEBUG
    //! counts the live jni data of Programs, so that a test can see data that is leaked (qore#8872)
    DbgJniLiveCount<JniExternalProgramData> dbg_live;
#endif
};

//! Sets the thread's Java context for a read of a Java value only if converting the value runs Java code (qore#6551)
/** A read of a Java field or array element runs no Java code of its own, but converting its value to Qore runs Java
    code for some values (ex: \c entrySet() of a \c Map, \c toString() of a \c java.sql.Timestamp, which a subclass
    can override), and that code runs in the context of the calling code: the read marks the context as pending for
    the conversion, and the conversion sets it, once, with set() before it runs such code, so that a read whose value
    runs no Java code makes no call into Java for the context
*/
class JniPendingContextHelper {
public:
    DLLLOCAL JniPendingContextHelper() : prev(pending) {
        pending = true;
    }

    DLLLOCAL ~JniPendingContextHelper() {
        pending = prev;
    }

    //! Sets the thread's Java context to the context of the calling code if a read on the thread has marked it as
    //! pending; called by the conversion of a value before it runs Java code that the value's class can override
    DLLLOCAL static void set(Env& env) {
        if (pending) {
            // cleared first: the context is set once per read, also if setting it raises an exception
            pending = false;
            JniExternalProgramData::setContext(env);
        }
    }

private:
    bool prev;
    DLLLOCAL static thread_local bool pending;
};

DLLLOCAL QoreProgram* jni_get_program_context();
DLLLOCAL JniExternalProgramData* jni_get_context();

#ifdef DEBUG
//! Returns the lock of the registry of the Programs' jni data, for a debug hold (see Globals::dbgHoldContext())
DLLLOCAL std::mutex& jni_dbg_program_registry_lock();
#endif
DLLLOCAL JniExternalProgramData* jni_get_context(QoreProgram*& pgm);

//! Returns the jni data of the Program context as jni_get_context(), or of the global Java context Program
/** Returns nullptr once the module's shutdown has started, as no global context Program exists then
    (Globals::getJavaContextProgram()); \a pgm is set to the Program, or to nullptr.  A child process created with
    fork() while the module was being initialized also has none, but the load of the module fails in that child, so no
    jni API that calls this function can be called there

    The global context Program is held by \a holder, which the caller keeps for as long as it uses the Program or its
    jni data, as the module's shutdown deletes it once no other thread holds it (qore#6829)
*/
DLLLOCAL JniExternalProgramData* jni_get_context_or_global(QoreProgram*& pgm, JniContextProgramHolder& holder);

//! Returns the jni data of the Program context as jni_get_context(), or of the global Java context Program
/** Throws jni::BasicException once the module's shutdown has started, as no global context Program exists then
    (ex: for a Java thread that calls into Qore while the module is shut down); see jni_get_context_or_global(),
    also for \a holder
*/
DLLLOCAL JniExternalProgramData* jni_get_context_unconditional(JniContextProgramHolder& holder);
DLLLOCAL JniExternalProgramData* jni_get_context_unconditional(QoreProgram*& pgm, JniContextProgramHolder& holder);

//! Returns the jni data of the Program context of a call of a jni API from Qore code, creating it if necessary
/** The Program is found as by jni_get_context(); when no Program in the context has jni data, the jni data of the
    Program of the calling code is created (JniExternalProgramData::getCreateJniProgramData()), as by a jni module
    command issued in the Program: a child Program that does not inherit the jni data of its parent
    (\c PO_NO_INHERIT_PROGRAM_DATA, or when the copy of the parent's jni data fails) has the namespaces and the feature
    of the jni module, but no jni data (qore#6801)

    @param pgm set to the Program of the returned jni data: the global Java context Program when there is no Program
    context; never nullptr
    @param holder holds the global Java context Program, if it is the Program returned (see
    jni_get_context_or_global())

    @return the jni data; never nullptr

    @throw jni::Exception the jni data could not be created, or there is no Program context and no global Java
    context Program (the module is being shut down)

    @note to be called only from code that Qore code calls, as it can take the parse lock of the Program
*/
DLLLOCAL JniExternalProgramData* jni_get_create_context(QoreProgram*& pgm, JniContextProgramHolder& holder);

//! Returns the jni data of the Program of the calling Qore code, creating it if necessary
/** For the APIs that must use the caller's Program in all cases (qore_get_call_program_context()); the jni data is
    created as by jni_get_create_context() when the Program has none (qore#6801)

    @param pgm set to the Program of the returned jni data: the global Java context Program when there is no Program
    context; never nullptr

    @return the jni data; never nullptr

    @throw jni::Exception the jni data could not be created, or there is no Program context and no global Java
    context Program (the module is being shut down)

    @note to be called only from code that Qore code calls, as it can take the parse lock of the Program
*/
DLLLOCAL JniExternalProgramData* jni_get_create_call_context(QoreProgram*& pgm, JniContextProgramHolder& holder);

//! Enters the Program of a Java call made in another Program, before its jni data is looked up
/** A call of a Java method of an object that the given Program owns, or of a Java closure that it created, runs in
    that Program: when it is not the current Program, it is entered, so that its jni data cannot be destroyed while the
    call uses it, Qore code that Java calls back during the call uses its thread-local data, and the calling code
    stays visible to the sandbox (qore#6183, qore#6185).  A call within the Program costs only the comparison.

    @param epch holds the entry for the call; it is left empty when no entry is needed
    @param pgm the Program of the call; set to nullptr when the call is made in the context of the calling code: the
    Program has no jni data, or it has been deleted and its jni data has been destroyed
    @param xsink for the exception if the Program cannot be entered (PROGRAM-ERROR if it is being torn down or
    another thread is parsing it), or if its entry handler or thread initialization code raises one

    @return 0 if the call can be made, -1 if an exception has been raised

    @note a C++ exception from the entry leaves \a epch empty
*/
DLLLOCAL int jni_enter_call_program(std::optional<JniProgramEntryHelper>& epch, QoreProgram*& pgm,
        ExceptionSink* xsink);

//! Makes the Program that a Java class is added to current, for its namespaces to be changed under its parse lock
/** Adding a class to a Program changes its definitions, as parsing does, and runs none of its code: when the Program
    is the current one already, it is not entered.  The same holds for generating the byte code of a Java class for a
    Qore class (the superclass of a Java class that extends a Qore class, ex: one defined with \c define-class) and for
    listing the classes of a namespace, which read its definitions and run none of its code (qore#6785).  The
    Program is current for a module command (an \c import, \c define-class or \c define-pending-class, also one
    issued with Program::issueModuleCmd() while the Program has code pending, which no runtime entry is allowed into)
    and for a parse in the Program.  The code that made it current then holds only a reference to it, not its thread count,
    which keeps its memory but not its data: the caller must take the Program's parse lock immediately after this
    call (CurrentProgramRuntimeExternalParseContextHelper), as that is what keeps the Program from being torn down
    while it is changed (the parse lock is refused once the Program's teardown has begun, and the teardown waits for
    the parse lock to be released).  Otherwise (ex: a class loaded in a thread that Java started, or an import into
    another Program with jni_module_import()), the Program is entered, which takes its thread count.

    @param epch holds the entry; it is left empty when the Program is current
    @param pgm the Program that the class is added to
    @param xsink the sink of the entry, which the entry uses also when it is left: it must outlive \a epch (declared
    before it), and an exception that leaving the entry raises is handled by the sink as for any other exception left
    in it

    @throw XsinkException the Program cannot be entered (PROGRAM-ERROR if it is being torn down or parsed), or its
    entry handler or thread initialization code raised an exception; the entry is then left when \a epch is destroyed
*/
DLLLOCAL void jni_enter_program_for_class_add(std::optional<JniProgramEntryHelper>& epch,
        QoreProgram* pgm, ExceptionSink& xsink);

//! Returns true if Java code that the calling code called can call into \a pgm (qore#6845, qore#7023)
/** Java code is not governed by a sandbox: for code that a sandbox governs, Java's calls into Qore are made only in
    the Program of the calling code, which the sandbox governs.  Code that no sandbox governs reaches any Program.

    The Program of the calling code is the Program of the %Qore code that made the innermost call from %Qore into Java
    on the thread, as recorded by JniJavaCallerScope (qore#7023): the Program that a call of a Java method of an object
    of another Program enters, and that libqore makes the Program context of such a call, is the object's, not the
    caller's.  Without a recorded call (ex: a thread that Java started), it is the Program context of the call, or the
    current Program without one, as before.

    The Program is only compared with the Program of the calling code: it is not used otherwise, and can be one that
    has been deleted

    @param pgm the Program that Java names

    @return true if the calling code is not governed by a sandbox or \a pgm is the Program of the calling code
*/
DLLLOCAL bool jni_governed_caller_reaches(const QoreProgram* pgm);

//! How the calling code reaches a Program that Java names (see jni_governed_caller_verdict())
enum class JniReach {
    //! the call is allowed
    Reaches,
    //! the calling code cannot reach the Program (qore#6845, qore#7023): \c JNI-ERROR
    NotGoverned,
    //! the call was made by a Java object whose origin cannot be determined (qore#7081): \c JNI-SANDBOX-ERROR
    UnknownOrigin,
};

//! The origin that a call from Java into a Program that Java names requires (qore#7081)
/** Once sandboxed code has used Java in the process, the stack walk finds the code that made the call: the first frame
    below the entry point of the call that is not passed over (see QoreJavaApi.callOrigin())
*/
enum class JniOriginRule {
    //! a call of Qore code (a function, a static method, a constructor, a constant): refused if that frame is a
    //! class of the JDK, an adapter or a proxy
    Calls,
    //! class generation and listing, which the JDK's class loading code mediates for any code: refused if an adapter
    //! or a proxy made the call, also passing over the JDK's named classes
    ClassLoading,
    //! an operation on a class loader that runs no Qore code (closing it, asking whether a Program is reachable): no
    //! origin is required
    None,
};

//! Returns how the calling code reaches \a pgm: the rules of jni_governed_caller_reaches(), with the reason of a
//! refusal; \a rule is the origin that the call requires
DLLLOCAL JniReach jni_governed_caller_verdict(const QoreProgram* pgm, JniOriginRule rule = JniOriginRule::Calls);

//! Throws the refusal for \a verdict, which must not be JniReach::Reaches
/** @throw BasicException JniReach::NotGoverned (\c JNI-ERROR)
    @throw QoreJniException JniReach::UnknownOrigin (\c JNI-SANDBOX-ERROR)
*/
[[noreturn]] DLLLOCAL void jni_throw_governed_refusal(JniReach verdict);

//! Returns true if the calling code can reach \a pgm for an operation on a class loader that runs no %Qore code
/** As jni_governed_caller_reaches(), except that a call whose origin cannot be determined is not refused (qore#7081):
    for the lookups that only ask whether a Program is reachable, and for closing a class loader, which the JDK's
    code does for the class loaders that it is given (ex: \c javac)
*/
DLLLOCAL bool jni_class_loader_reachable(const QoreProgram* pgm);

//! Throws the refusal for a call from Java into \a pgm with the origin rule of class loading
/** As jni_check_governed_caller_reaches() with JniOriginRule::ClassLoading: for the constants of the generated
    classes, which their static initializers read when the JDK's code initializes them for any code (qore#7081)
*/
DLLLOCAL void jni_check_governed_caller_reaches_for_class_loading(const QoreProgram* pgm);

//! Throws the refusal of jni_class_loader_reachable()
/** @throw BasicException \c JNI-ERROR: the calling code cannot reach \a pgm
*/
DLLLOCAL void jni_check_class_loader_reach(const QoreProgram* pgm);

//! The rules of jni_governed_caller_reaches() without the attribution of the Java code on the stack
DLLLOCAL bool jni_governed_caller_reaches_intern(const QoreProgram* pgm);

#ifdef DEBUG
//! Returns the result of the check that decides if the Program of a record is sandboxed (see
//! jni_recorded_program_sandboxed()), for a record of \a pgm, whose memory the caller keeps, with \a running and
//! \a owner given
DLLLOCAL bool dbg_jni_check_recorded_program(QoreProgram* pgm, bool running, bool owner);
#endif

//! Returns true if a restricting sandbox governs the calling code (QoreSandboxManagerHelper(All))
/** A sandbox that restricts nothing, as one that a host attaches to trusted code only for its interrupts or resource
    limits and that allows uncontrolled APIs, does not make its code sandboxed (jni_sandbox_restricts_io(), qore#7041)
*/
DLLLOCAL bool jni_restricting_sandbox_governs();

//! Returns the Program of the calling code that a restricting sandbox governs, through library code (qore#7394)
/** \a pgm is the Program of the calling code as the Program context of the call, or the frame of a builtin call,
    names it.  The code of a library (a module's Program, which the code of every Program that calls it shares) runs
    with its own Program as both: for code that a restricting sandbox governs (jni_restricting_sandbox_governs()), the
    Program of the calling code is then the Program of the code that the library code serves, the caller Program of
    libqore's call chain (qore_get_caller_program()), never the library's shared Program, for the Java state that the
    module creates or places for the calling code and for the checks of the Program that Java code reaches.  Code that
    no restricting sandbox governs keeps \a pgm.

    Only the current Program is resolved, as the caller walk starts from it: a library's Program is current whenever
    its code runs or a call enters it for an object or a class of the library, and is resolved then; a Program that is
    not current (the Program that the frame of a builtin call names after the call entered another Program, or the
    Program of a callback that the module set as the Program context) is returned as it is.

    @param pgm the Program of the calling code
    @param known set to false if the Program is not known: library code that a restricting sandbox governs serves code
    that the call chain does not identify, or code of a Program that the thread does not run in (work handed to the
    thread, whose caller the thread does not hold), or the sandbox could not be resolved

    @return the Program of the calling code, or nullptr if it is not known (fail closed)
*/
DLLLOCAL QoreProgram* jni_calling_code_program(QoreProgram* pgm, bool& known) noexcept;

//! As jni_calling_code_program(), for the Java state that the module creates or places for the calling code
/** @throw BasicException the Program of the calling code is not known: the state would otherwise be placed in the
    library's shared Program
*/
DLLLOCAL QoreProgram* jni_calling_code_program_for_state(QoreProgram* pgm);

//! Returns true if \a sm restricts its code: filesystem or network access, or uncontrolled APIs
/** Resource limits and interrupts are not isolation; a sandbox that refuses uncontrolled APIs restricts its code
*/
DLLLOCAL bool jni_sandbox_restricts_io(const QoreSandboxManager* sm);

//! Returns the Program context of the call as the fallback Program of a QoreJavaApi function call or class lookup
/** QoreJavaApi falls back to the Program context of the call when the function or class is not found in the Program
    of the class loader (a Qorus Java workflow step, whose class loader is the Program that parsed it).  For code that a
    sandbox governs, the fallback is made only into the Program of the calling code (qore#7023): the Program context of
    a call of a Java method of an object of another Program is the object's.  Must be called before the caller of the
    call into Java is cleared (QoreJniStackLocationHelper).

    @param pgm the Program of the class loader

    @return the fallback Program, or nullptr for no fallback
*/
DLLLOCAL QoreProgram* jni_java_api_fallback_program(const QoreProgram* pgm);

//! A Program named by a Program pointer that Java passed to a native method, validated and held for the native call
/** Java caches the pointers of Programs: each org.qore.jni.QoreURLClassLoader has the pointer of the Program whose
    class loader it is, and the class loaders derived from it (ex: the class loader of a QoreJavaCompiler) share it;
    Java passes it to the native methods that call into the Program or read its definitions (ex:
    QoreJavaApi.callFunction(), or the generation of the byte code of a Java class for a Qore class).  The Program can
    be deleted at any time while Java has the pointer: the pointer of a class loader is cleared when the Program's jni
    data is destroyed, but a native method can have received it just before, and the Program's memory can have been
    freed by the time the method uses it.

    The pointer is therefore not used as it is: the Program is looked up in the registry of the Programs with jni data
    and dependency-referenced under the registry's lock, which keeps its memory for the lifetime of this object; the
    pointer must still be the pointer of the class loader that Java read it from (\a loader), as a Program created at
    the address of a deleted one is registered under the same pointer, while the class loader of the deleted one was
    cleared before its memory was freed; the Program is then entered as jni_enter_program_for_class_add() enters it,
    which fails if the Program is being torn down, and keeps it from being torn down while it is entered.

    A pointer of 0 names no Program: get() then returns nullptr, and the caller uses the Program context of the thread
    or the global Java context Program, as it did before.

    A native that only reads the module's own data for the Program, or that is called while the Program can be parsed
    by another thread (ex: by the class loading of a Java compiler that runs on its own threads while the Program is
    parsed), which no runtime entry is allowed into, validates and holds the Program without entering it (the
    constructor without a sink): the Program's memory is kept, not its data, which the native then reads only in a way
    that is safe while the Program is torn down (ex: JniExternalProgramData::clearCompilationCache(const
    QoreProgram*)) or as the code before it did.

    This relies on the Program's teardown destroying its jni data before the Program is freed, as clearing a Program
    does (QoreProgram::waitForTerminationAndDeref() or QoreProgram::deref(ExceptionSink*)); a Program released with
    QoreProgram::deref() without being cleared first keeps its external data, which libqore does not support for a
    Program with code.

    @note the dependency reference is released when the object is destroyed; it is the last one only if the Program
    was deleted meanwhile by another thread, which cleared it (its data, and its code), so that only the Program
    object itself is destroyed on this thread (which detaches the debugger from it, if any, taking only the locks of
    the Program registry with no other lock held), as when a generated binding releases its reference.  An exception
    raised when the entry is left (ex: by a thread exit handler of the Program) is left in the sink given, which
    reports it when it is destroyed, as for any other exception left in a sink
*/
class JniJavaProgramRef {
public:
    //! Validates the Program pointer \a ptr received from Java, and holds and enters the Program if it is valid
    /** @param env the JNI environment of the thread
        @param xsink the sink of the entry, which the entry uses also when it is left: it must outlive this object
        @param ptr the Program pointer, or 0
        @param loader the class loader that Java read the pointer from, or nullptr for the thread's class loader
        context (QoreURLClassLoader.getCurrent()), which QoreURLClassLoader.getProgramPtr() reads
        @param rule the origin that the call requires (qore#7081)

        @throw BasicException the pointer names no Program with jni data, as its Program has been deleted
        @throw JavaException the class loader's pointer could not be read
        @throw XsinkException the Program cannot be entered (ex: it is being torn down)
    */
    DLLLOCAL JniJavaProgramRef(Env& env, ExceptionSink& xsink, jlong ptr, jobject loader = nullptr,
            JniOriginRule rule = JniOriginRule::Calls);

    //! Validates and holds and enters the Program \a ptr for a call of a method of an existing Qore object or closure
    /** As the constructor above, for a callback (QoreObject.callMethod(), QoreClosure.call()), which runs in its own
        Program: on a thread that Java started, whose Qore caller is not known, the Program is only the context of
        the call (see jni_governed_caller_reaches(), qore#7023)
    */
    DLLLOCAL JniJavaProgramRef(Env& env, ExceptionSink& xsink, jlong ptr, bool callback);

    //! Validates the Program pointer \a ptr received from Java, and holds the Program, without entering it
    /** @param env the JNI environment of the thread
        @param ptr the Program pointer, or 0
        @param loader the class loader that Java read the pointer from, or nullptr for the thread's class loader
        context
        @param rule the origin that the call requires (qore#7081)

        @throw BasicException the pointer names no Program with jni data, as its Program has been deleted
        @throw JavaException the class loader's pointer could not be read
    */
    DLLLOCAL JniJavaProgramRef(Env& env, jlong ptr, jobject loader = nullptr,
            JniOriginRule rule = JniOriginRule::Calls);

    DLLLOCAL ~JniJavaProgramRef() {
        release();
    }

    JniJavaProgramRef(const JniJavaProgramRef&) = delete;
    JniJavaProgramRef& operator=(const JniJavaProgramRef&) = delete;

    //! Returns the Program, or nullptr if the pointer was 0
    DLLLOCAL QoreProgram* get() const {
        return pgm;
    }

private:
    //! the Program, dependency-referenced, or nullptr
    QoreProgram* pgm = nullptr;
    //! the entry into the Program; empty if the Program is current (see jni_enter_program_for_class_add())
    std::optional<JniProgramEntryHelper> epch;

    //! Validates the pointer and dependency-references its Program (see the constructors)
    DLLLOCAL void acquire(Env& env, jlong ptr, jobject loader, bool callback = false,
            JniOriginRule rule = JniOriginRule::Calls);

    //! Leaves the Program, then releases its dependency reference
    DLLLOCAL void release() noexcept;
};
}

#endif

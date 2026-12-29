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
///
/// \file
/// \brief Defines the Method class.
///
//------------------------------------------------------------------------------
#ifndef QORE_JNI_METHOD_H_
#define QORE_JNI_METHOD_H_

#include <qore/Qore.h>
#include "Class.h"
#include "Globals.h"
#include "Env.h"
#include "ql_jni_debug.h"

#include <atomic>
#include <memory>

#include <classfile_constants.h>

namespace jni {

class QoreJniClassMap;
class JniExternalProgramData;

//! The code that calls the members of a class, whose package a member with package access needs open to it
/** (qore#8285, qore#8566)
*/
struct JniAccessTarget {
    //! the module of the code: the unnamed module of the class loader of the %Program of a class created for a
    //! %Program, or Globals::allUnnamedModule for a class of the shared class loader, whose members every %Program
    //! calls
    jobject module;
    //! the %Program whose class loader \c module is the unnamed module of; nullptr for the shared class loader
    const QoreProgram* pgm;
};

//! The access of a Java member with package access whose package may be closed to a caller (qore#8285)
/** Java allows reflective access to a constructor or method with package access only if the module of its class
    opens its package to the module of the code that calls it: here the class \c QoreJavaDynamicApi of a %Program's
    class loader, in that loader's unnamed module.

    For a member of a class created for a %Program, the target is the unnamed module of the %Program's class loader:
    the module of the member's class can open the package to it while the JVM runs (\c Module.addOpens()), so the
    package is checked live, and a package opened stays open, so once it is open, it is not checked again.

    For a member of a class of the shared class loader, the target is Globals::allUnnamedModule, the unnamed module of
    a class loader that no code is given: the package must be open to every unnamed module.  This is decided once,
    when its %Qore class is built, and not checked again: \c Module.addOpens() opens a package to one module, which
    the caller must name, and no code can name that module, so while the JVM runs, only JDK-internal APIs or a Java
    agent
    (\c Instrumentation.redefineModule()) could open a package to every unnamed module; this keeps the variant search
    of the many JDK names with a package-access overload (ex: \c StringBuilder.append(), \c String.getBytes()) from
    calling the JVM at each call.
*/
class JavaPackageAccess {
public:
    //! Creates the state of a member of a class of the shared class loader whose package is not open to every
    //! unnamed module: the member cannot be called, and its package is not checked again
    DLLLOCAL JavaPackageAccess() : live(false) {
    }

    //! Creates the state of a member of a class created for a %Program whose package may be closed to a caller
    /** @param module the module of the member's class
        @param package the name of the package of the member's class
        @param target the module that the package must be open to: the unnamed module of the %Program's class loader;
        the global reference keeps the class loader (and so its classes) alive as long as the member, which the copies
        of its class in child Programs share with it
        @param pgm the %Program whose class loader \a target is the unnamed module of: the %Program that created the
        class, which the copies of the class in other Programs keep alive (qore#8566)
        @param initially_open whether the package is already open to the building Program
    */
    DLLLOCAL JavaPackageAccess(GlobalReference<jobject> module, GlobalReference<jstring> package,
            GlobalReference<jobject> target, const QoreProgram* pgm, bool initially_open)
            : module(std::move(module)), package(std::move(package)), target(std::move(target)), pgm(pgm),
            live(true), open(initially_open) {
    }

    //! Returns true if the package is open now to the module of the code that calls the member
    /** Called by the run-time variant search of any thread, without a %Qore lock held: it calls no %Qore code and
        raises nothing; a member of a class of the shared class loader returns the result recorded when its class was
        built; otherwise a package that is not open yet is checked with \c Module.isOpen() on the calling thread, which
        is attached to the JVM if necessary (without a context: the next Env on the thread that sets the attach context
        sets it; see Jvm::attachAndGetEnv()); a Java exception pending on the thread is set aside for the check and
        raised again after it; if the check is not possible, or Java raises an exception, the member is not callable
        (the variant search then calls it only if no other variant matches, and Java raises its own error)

        @param call_pgm the %Program whose class loader makes the call: the %Program of the object of a call of a
        normal method or constructor (an object of a %Qore class of another %Program that inherits the member's class
        is called through that %Program's class loader); nullptr for the %Program that created the class, whose class
        loader calls the static methods and the members of the objects of its classes (qore#8566)
    */
    DLLLOCAL bool isOpenNow(const QoreProgram* call_pgm = nullptr) const noexcept;

#ifdef DEBUG
    //! the number of checks that called Module.isOpen() at a call (a test counter)
    DLLLOCAL static std::atomic<int64> dbg_live_checks;
    //! the number of checks for the calls of another %Program than the one that created the class (qore#8566)
    DLLLOCAL static std::atomic<int64> dbg_program_checks;
#endif

private:
    //! the module of the member's class; nullptr if not live
    GlobalReference<jobject> module;
    //! the name of the package of the member's class; nullptr if not live
    GlobalReference<jstring> package;
    //! the module that the package must be open to; nullptr if not live
    GlobalReference<jobject> target;
    //! the %Program whose class loader \c target is the unnamed module of; nullptr if not live
    const QoreProgram* pgm = nullptr;
    //! true if the package is checked when a call considers the member; false: it is never open (see above)
    const bool live;
    //! true once the package is open to the target module (a package opened stays open)
    mutable std::atomic<bool> open{false};

    //! Returns true if the package is open now to the unnamed module of the class loader of \a call_pgm, which is
    //! not the %Program of \c target (qore#8566); see isOpenNow()
    /** A %Program that has no class loader yet gets one at its first call, whose unnamed module no package can have
        been opened to by name: the package is then checked against Globals::allUnnamedModule.  Not cached: a package
        opened to a class loader's module stays open, but a %Program's address can be reused by another %Program after
        it is deleted, and keeping a module for a cache would keep its class loader alive; only the objects of a
        %Qore class of another %Program that inherits a Java class make this check (the objects that another %Program
        creates of a copy of the Java class belong to the %Program that created the class)
    */
    DLLLOCAL bool isOpenToProgram(JNIEnv* e, const QoreProgram* call_pgm) const noexcept;
};

/**
 * \brief Represents a Java method.
 */
class BaseMethod : public ObjectBase {
public:
    //! Identifies the type of reflected executable represented by this object.
    enum class Kind {
        Method,
        Constructor,
    };

    /**
     * \brief Constructor.
     * \param cls the class associated with the method id
     * \param id the method id
     * \param isStatic true if the method is static
     */
    BaseMethod(Class* cls, jmethodID id, bool isStatic) : cls(cls), id(id) {
        printd(LogLevel, "BaseMethod::BaseMethod(), this: %p, cls: %p, id: %p\n", this, cls, id);
        Env env;
        method = env.toReflectedMethod(cls->getJavaObject(), id, isStatic).makeGlobal();
        init(env);
        cls->ref();
    }

    /**
     * \brief Constructor.
     * \param method an instance of java.lang.reflect.Method or java.lang.reflect.Constructor
     * \param cls the Class object for the method or constructor
     * \param kind the reflected executable type
     */
    DLLLOCAL BaseMethod(jobject method, Class* cls, Kind kind = Kind::Method) :
            cls(cls), kind(kind) {
        Env env;
        id = env.fromReflectedMethod(method);
        this->method = GlobalReference<jobject>::fromLocal(method);
        printd(LogLevel, "BaseMethod::BaseMethod() this: %p cls: %p id: %p\n", this, cls, id);
        init(env);
    }

    /**
     * \brief Constructor.
     * \param env the JNI environment
     * \param method an instance of java.lang.reflect.Method or java.lang.reflect.Constructor
     * \param cls the Class object for the method or constructor
     * \param kind the reflected executable type
     */
    DLLLOCAL BaseMethod(Env& env, jobject method, Class* cls, Kind kind = Kind::Method) :
            cls(cls), kind(kind) {
        id = env.fromReflectedMethod(method);
        this->method = GlobalReference<jobject>::fromLocal(method);
        printd(LogLevel, "BaseMethod::BaseMethod() this: %p cls: %p id: %p\n", this, cls, id);
        init(env);
    }

    DLLLOCAL ~BaseMethod() {
        printd(LogLevel, "BaseMethod::~BaseMethod() this: %p cls: %p id: %p\n", this, cls, id);

        /*
        Env env;
        LocalReference<jstring> clsName =
            env.callObjectMethod(cls->getJavaObject(), Globals::methodClassGetName, nullptr).as<jstring>();
        LocalReference<jstring> methName =
            env.callObjectMethod(method, Globals::methodMethodGetName, nullptr).as<jstring>();
        Env::GetStringUtfChars cname(env, clsName);
        Env::GetStringUtfChars mname(env, methName);
        printd(LogLevel, "BaseMethod::~BaseMethod() got %s::%s()\n", cname.c_str(), mname.c_str());
        */
    }

    /**
     * \brief throws a BasicException when the passed object's class does not match the expected class
     */
    DLLLOCAL void doObjectException(Env& env, jobject object) const;

    /**
     * \brief Invokes an instance method.
     * \param object the instance
     * \param args the arguments
     * \param offset the offset in args for the arguments
     * \return the return value
     * \throws Exception if the arguments do not match the descriptor or if the method throws
     */
    QoreValue invoke(jobject object, const QoreListNode* args, QoreProgram* pgm, int offset = 0) const;

    /**
     * \brief Invokes an instance method non-virtually.
     * \param object the instance
     * \param args the arguments
     * \param offset the offset in args for the arguments
     * \return the return value
     * \throws Exception if the arguments do not match the descriptor or if the method throws
     */
    QoreValue invokeNonvirtual(jobject object, const QoreListNode* args, QoreProgram* pgm, int offset = 0) const;

    /**
     * \brief Invokes a static method.
     * \param args the arguments
     * \param offset the offset in args for the arguments
     * \return the return value
     * \throws Exception if the arguments do not match the descriptor or if the method throws
     */
    QoreValue invokeStatic(const QoreListNode* args, QoreProgram* pgm, int offset = 0) const;

    /**
     * \brief Creates a new object by invoking a constructor.
     * \param args the arguments
     * \return the return value
     * \throws Exception if the arguments do not match the descriptor or if the method throws
     */
    QoreValue newInstance(const QoreListNode* args, QoreProgram* pgm);

    /**
     * \brief Creates a new Qore object by invoking a constructor.
     * \param args the arguments
     * \return the return value
     * \throws Exception if the arguments do not match the descriptor or if the method throws
     */
    LocalReference<jobject> newQoreInstance(const QoreListNode* args, JniExternalProgramData* jpc);

    void getName(QoreString& str) const;

    //! Checks if any interface implemented by the declaring class has this method declared as varargs
    /** Called when a method's isVarArgs() is false but its last parameter is a non-byte array.
        This handles JVM lambda classes where LambdaMetafactory drops ACC_VARARGS from the
        generated SAM method.
    */
    DLLLOCAL bool checkInterfaceVarArgs(Env& env, jobjectArray paramTypesArray);

    int isStatic() const {
        return mods & JVM_ACC_STATIC;
    }

    bool isClassAbstract() const {
        return cls->isAbstract();
    }

    jobject getJavaObject() const override {
        return method;
    }

    ClassAccess getAccess() const {
        ClassAccess access = Public;

        if (mods & JVM_ACC_PRIVATE) {
            access = Internal;
        } else if (mods & JVM_ACC_PROTECTED) {
            access = Private;
        }

        return access;
    }

    bool isAbstract() const {
        return mods & JVM_ACC_ABSTRACT;
    }

    //! Returns true if the method or constructor is private in Java
    /** Its %Qore parameter and return types are \c auto, so that the classes it mentions are not imported; see
        getParamTypes()
    */
    bool isPrivate() const {
        return mods & JVM_ACC_PRIVATE;
    }

    //! Returns true if the method or constructor has package access (no access modifier) in Java
    bool isPackageAccess() const {
        return !(mods & (JVM_ACC_PUBLIC | JVM_ACC_PROTECTED | JVM_ACC_PRIVATE));
    }

    bool isSynthetic() const {
        return mods & ACC_SYNTHETIC;
    }

    bool isBridge() const {
        return mods & ACC_BRIDGE;
    }

    int64 getFlags() const {
        // NOTE: do not set or return QCF_USES_EXTRA_ARGS when varargs is set; this causes a trailing "softlist auto"
        // param to be created instead; only the variant taking the variable arguments as separate arguments uses
        // extra arguments (see jni_add_loose_varargs_variants() in QoreJniClassMap.cpp)
        return getVariantFlags(getFullArity());
    }

    //! Returns the code flags of a variant of the method with the given arity: getPartialArgsFlags() | getAccessFlags()
    /** Every %Qore variant of the method has the flags of getAccessFlags(), also the variants taking Java objects for
        list and map arguments and the variants taking the variable arguments as separate arguments

        @param arity the number of parameters of the variant that have no default value
    */
    int64 getVariantFlags(unsigned arity) const {
        return getPartialArgsFlags(arity) | getAccessFlags();
    }

    //! Returns \c QCF_CONDITIONAL_ACCESS if the method has package access and its package may be closed to a caller
    /** See initPackageAccess() (qore#8285)
    */
    int64 getAccessFlags() const {
        return package_access ? QORE_JNI_CONDITIONAL_ACCESS_FLAG : QCF_NO_FLAGS;
    }

    //! Records whether a method or constructor with package access can be called by the code that calls it
    /** A Java constructor or method with package access can be called through reflection only if the module of its
        class opens its package to the module of the code that calls it (qore#8285).  The members of a class in an
        unnamed module (ex: a class of a jar on the classpath) can always be called, as all its packages are open; a
        class in a named module (ex: a JDK class in \c java.base, or a class of a module layer) has the packages that
        the module opens.  If the package can be closed to \a target or to a subclass in another
        Program, the method gets the state that
        isCallableNow() checks, and its variants have \c QCF_CONDITIONAL_ACCESS (getAccessFlags()), so that the
        run-time variant search takes another variant that matches the call while it cannot be called.

        Called once, when the %Qore class of the method's class is built, before its variants are added.

        @param env the JNI environment
        @param target the code that calls the method (see JniAccessTarget)

        @throw JavaException if the module or package of the method's class cannot be read
    */
    DLLLOCAL void initPackageAccess(Env& env, const JniAccessTarget& target);

    //! Returns true if the method can be called now by the code that calls it (see initPackageAccess())
    /** Called by the run-time variant search for its variants with \c QCF_CONDITIONAL_ACCESS, from any thread, without
        a %Qore lock held; see JavaPackageAccess::isOpenNow()

        @param call_pgm the %Program whose class loader makes the call, or nullptr for the %Program that created the
        method's class (see JavaPackageAccess::isOpenNow())
    */
    DLLLOCAL bool isCallableNow(const QoreProgram* call_pgm = nullptr) const noexcept {
        return !package_access || package_access->isOpenNow(call_pgm);
    }

    //! Returns the code flags that keep a call with partial arguments from matching a variant of the method
    /** A variant has \c QCF_NO_PARTIAL_ARGS when an overload of the method takes fewer arguments than the variant
        has parameters without a default value (qore#7990), so that a call giving some, but not all, of them calls
        the overload instead of the variant with no value for the missing parameters.

        @param arity the number of parameters of the variant that have no default value

        @see setMinOverloadArity()
    */
    int64 getPartialArgsFlags(unsigned arity) const {
        return (min_overload_arity && min_overload_arity < arity) ? QORE_JNI_VARIANT_FLAGS : QCF_NO_FLAGS;
    }

    //! Sets the smallest number of arguments, from 1, that an overload of the method takes (qore#7990)
    /** @param arity the smallest number of arguments, from 1, that an overload of the method that a call can select
        takes, including the method itself; 0 for none, which makes no variant of the method have
        \c QCF_NO_PARTIAL_ARGS

        @see getPartialArgsFlags(), jni_set_method_min_overload_arities() and
        jni_set_constructor_min_overload_arities() in QoreJniClassMap.cpp
    */
    void setMinOverloadArity(unsigned arity) {
        min_overload_arity = arity;
    }

    //! Returns the number of arguments that give every parameter that has no default value
    /** The array of variable arguments of a varargs method that can be called has an empty array as its default value
        (see jni_get_variant_default_args() in QoreJniClassMap.cpp), so it is not counted
    */
    unsigned getFullArity() const {
        return paramTypes.size() - ((varargs && !isAbstract()) ? 1 : 0);
    }

    //! Returns true if the method or constructor takes variable arguments
    bool isVarargs() const {
        return varargs;
    }

    //! Returns the %Qore type of a variable argument given as a separate argument of a varargs method
    /** The variable arguments of the variant taking the variable arguments as separate arguments have this type (see
        jni_add_loose_varargs_variants() in QoreJniClassMap.cpp); the variable arguments are converted to the type of
        the array's elements when the method is called.
    */
    DLLLOCAL const QoreTypeInfo* getVarargsElementTypeInfo(QoreJniClassMap& clsmap, QoreProgram* pgm = nullptr);

    DLLLOCAL int getParamTypes(Env& env, type_vec_t& paramTypeInfo, type_vec_t& altParamTypeInfo,
            QoreJniClassMap& clsmap, QoreProgram* pgm = nullptr);

    DLLLOCAL const QoreTypeInfo* getReturnTypeInfo(QoreJniClassMap& clsmap, QoreProgram* pgm = nullptr);

    //! Returns the Java signature of the method or constructor, as its toString() method gives it
    DLLLOCAL void getSignature(QoreString& str) const;

    //! Returns the Java types and classes of the parameters
    DLLLOCAL const std::vector<std::pair<Type, GlobalReference<jclass>>>& getParamClasses() const {
        return paramTypes;
    }

protected:
    DLLLOCAL BaseMethod() {
    }

    //! converts Qore args to Java args for a method call
    /** @param env the JNI environment
        @param refs owns the local references of the objects in the return value; it must exist until the call has been
        made, and releases them then: a thread that Java did not start has no Java frame whose end would do that
        @param args the Qore args
        @param arg_offset the offset in args where to start converting arguments
        @param jpc the Java context of the call, if any
     */
    DLLLOCAL std::vector<jvalue> convertArgs(Env& env, std::vector<LocalReference<jobject>>& refs,
            const QoreListNode* args, size_t arg_offset = 0, JniExternalProgramData* jpc = nullptr) const;

    //! converts Qore args to Java args for a method call
    /** @param args the Qore args
        @param arg_offset the offset in args where to start converting arguments
        @param array_offset the offset in the return value where arguments start
     */
    DLLLOCAL LocalReference<jobjectArray> convertArgsToArray(Env& env, const QoreListNode* args,
            size_t arg_offset = 0, size_t array_offset = 0, JniExternalProgramData* jpc = nullptr) const;

    //! Returns the Java array passed for the variable arguments of a varargs method
    /** As in Java, the arguments for the variable arguments parameter are packed into an array of its type, except
        that a single argument that is the array itself is passed as the array: a list, a binary for a \c byte[]
        array, or a Java array object of the array's type.  No argument, or no value as the single argument, is an
        empty array, as Java passes when there are no variable arguments.

        @param env the JNI environment
        @param args the %Qore arguments
        @param arg_offset the offset in \a args where the arguments of the method start
        @param argCount the number of arguments of the method in \a args
        @param jpc the program context for the conversion, if any

        @return a local reference to the array, owned by the caller
    */
    DLLLOCAL jobject getVarargsArray(Env& env, const QoreListNode* args, size_t arg_offset, size_t argCount,
            JniExternalProgramData* jpc) const;

    DLLLOCAL void init(Env &env);

    Class* cls;
    jmethodID id;
    GlobalReference<jobject> method;     // the instance of java.lang.reflect.Method or java.lang.reflect.Constructor
    GlobalReference<jclass> retValClass;
    Type retValType;
    std::vector<std::pair<Type, GlobalReference<jclass>>> paramTypes;
    // method modifiers
    int mods;
    // varargs flag
    bool varargs;
    //! the access of a method with package access whose package may be closed to a caller (qore#8285)
    /** nullptr for every other method; see initPackageAccess()
    */
    std::unique_ptr<JavaPackageAccess> package_access;
    //! the smallest number of arguments, from 1, that an overload takes; 0 for none (qore#7990)
    unsigned min_overload_arity = 0;
    // reflected executable type
    Kind kind = Kind::Method;
#ifdef DEBUG
    //! counts the live methods (qore#8737)
    DbgJniLiveCount<BaseMethod> dbg_live;
#endif
};

class Method : public BaseMethod {
public:
    /**
     * \brief Constructor.
     * \param cls the class associated with the method id
     * \param id the method id
     * \param isStatic true if the method is static
     */
    DLLLOCAL Method(Class* cls, jmethodID id, bool isStatic) : BaseMethod(cls, id, isStatic), cls_holder(cls) {
        cls->ref();
        cls_holder = cls;
    }

    /**
     * \brief Constructor.
     * \param method an instance of java.lang.reflect.Method
     */
    DLLLOCAL Method(jobject method) {
        Env env;
        cls = new Class(env.callObjectMethod(method, Globals::methodMethodGetDeclaringClass, nullptr).as<jclass>());
        cls_holder = cls;
        id = env.fromReflectedMethod(method);
        this->method = GlobalReference<jobject>::fromLocal(method);
        printd(LogLevel, "Method::Method() this: %p, cls: %p, id: %p\n", this, cls, id);

        init(env);
    }

private:
    SimpleRefHolder<Class> cls_holder;
};

} // namespace jni

#endif // QORE_JNI_METHOD_H_

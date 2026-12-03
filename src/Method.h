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

#include <classfile_constants.h>

namespace jni {

class QoreJniClassMap;
class JniExternalProgramData;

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
        return getPartialArgsFlags();
    }

    //! Returns the code flags that keep a call with partial arguments from matching the variants of the method
    /** @see setNoPartialArgs()
    */
    int64 getPartialArgsFlags() const {
        return no_partial_args ? QORE_JNI_VARIANT_FLAGS : QCF_NO_FLAGS;
    }

    //! Makes the variants of the method not match a call that gives some, but not all, of their parameters
    /** Set for a method with an overload that takes fewer arguments (qore#7990); see jni_set_no_partial_args() in
        QoreJniClassMap.cpp
    */
    void setNoPartialArgs() {
        no_partial_args = true;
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
    /** @param args the Qore args
        @param arg_offset the offset in args where to start converting arguments
        @param output_offset the offset in the return value where arguments start
     */
    DLLLOCAL std::vector<jvalue> convertArgs(Env& env, const QoreListNode* args, size_t arg_offset = 0,
            JniExternalProgramData* jpc = nullptr) const;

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
    //! true if a call with partial arguments does not match the variants (qore#7990); see setNoPartialArgs()
    bool no_partial_args = false;
    // reflected executable type
    Kind kind = Kind::Method;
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

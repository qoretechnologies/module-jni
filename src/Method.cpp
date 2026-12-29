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
#include "Method.h"
#include "Env.h"
#include "JavaToQore.h"
#include "QoreToJava.h"
#include "QoreJniClassMap.h"
#include "Array.h"

namespace jni {

#ifdef DEBUG
std::atomic<int64> JavaPackageAccess::dbg_live_checks{0};
std::atomic<int64> JavaPackageAccess::dbg_program_checks{0};
#endif

namespace {
//! Sets aside a Java exception pending on the thread, as JNI cannot be called while it is pending, and raises it
//! again when it goes out of scope
class JniPendingExceptionScope {
public:
    DLLLOCAL JniPendingExceptionScope(JNIEnv* e) : e(e), pending(e->ExceptionOccurred()) {
        if (pending) {
            e->ExceptionClear();
        }
    }

    DLLLOCAL ~JniPendingExceptionScope() {
        if (pending) {
            e->Throw(pending);
            e->DeleteLocalRef(pending);
        }
    }

private:
    JNIEnv* e;
    jthrowable pending;
};
}  // namespace

//! Returns the JNI environment of the calling thread for a check, which attaches it if necessary, or nullptr if the
//! JVM cannot be called (see JavaPackageAccess::isOpenNow())
static JNIEnv* jni_package_check_env() noexcept {
    // the JVM cannot be called in a child process created with fork() or once it ends the process
    if (Jvm::isForkedChild() || Jvm::isExiting()) {
        return nullptr;
    }
    JNIEnv* e = Jvm::getEnvIfAttached();
    if (!e) {
        // a thread attached here has no attach context; the next Env on the thread that sets it sets it
        // (see Jvm::attachAndGetEnv())
        try {
            e = Jvm::attachAndGetEnv();
        } catch (...) {
            return nullptr;
        }
    }
    return e;
}

//! Returns true if \c Module.isOpen(package, target) is true; false if not, or if Java raises an exception, which
//! is cleared; no Java exception may be pending
static bool jni_module_is_open(JNIEnv* e, jobject module, jstring package, jobject target) noexcept {
    jboolean rv = JNI_FALSE;
#ifdef DEBUG
    // a test fail point: the Java call below fails, and leaves its Java exception pending; the check of the point
    // takes a lock, which can throw, and this function raises nothing
    bool dbg_fail = false;
    try {
        dbg_fail = dbg_jni_fail_at(DbgJniFailPoint::PackageAccessCheck);
    } catch (...) {
    }
    if (dbg_fail) {
        jni_throw_runtime_exception(e, "DBG-JNI-FAIL-POINT: package-access-check");
    } else {
        rv = e->CallBooleanMethod(module, Globals::methodModuleIsOpen, package, target);
    }
#else
    rv = e->CallBooleanMethod(module, Globals::methodModuleIsOpen, package, target);
#endif
    if (e->ExceptionCheck()) {
        e->ExceptionClear();
        return false;
    }
    return rv;
}

bool JavaPackageAccess::isOpenNow(const QoreProgram* call_pgm) const noexcept {
    // a member of a class of the shared class loader: decided when its class was built
    if (!live) {
        return false;
    }
    JNIEnv* e;
    // the member of an object of another Program than the one that created the class (an object of a Qore class of
    // the other Program that inherits the class) is called through the class loader of the object's Program
    // (qore#8566)
    if (call_pgm && call_pgm != pgm) {
        e = jni_package_check_env();
        return e && isOpenToProgram(e, call_pgm);
    }
    if (open.load(std::memory_order_acquire)) {
        return true;
    }
    e = jni_package_check_env();
    if (!e) {
        return false;
    }
#ifdef DEBUG
    ++dbg_live_checks;
#endif
    bool rv;
    {
        JniPendingExceptionScope pending(e);
        rv = jni_module_is_open(e, module, (jstring)package, target);
    }
    if (rv) {
        open.store(true, std::memory_order_release);
    }
    return rv;
}

bool JavaPackageAccess::isOpenToProgram(JNIEnv* e, const QoreProgram* call_pgm) const noexcept {
#ifdef DEBUG
    ++dbg_program_checks;
#endif
    JniPendingExceptionScope pending(e);
    // the class loader of the Program; a Program without jni data has none yet: the call creates it (see
    // exec_java_method() and exec_java_constructor() in QoreJniClassMap.cpp), and no code can have opened the package
    // to the unnamed module of a class loader that does not exist yet, so the package is open to it only if it is open
    // to every unnamed module, as it is to Globals::allUnnamedModule, the unnamed module of a class loader that no code
    // is given; not answered as closed, which would let another overload be taken for the first calls of the Program
    jobject loader = JniExternalProgramData::getProgramClassLoader(e, call_pgm);
    if (!loader) {
        return jni_module_is_open(e, module, (jstring)package, Globals::allUnnamedModule);
    }
    jobject mod = e->CallObjectMethod(loader, Globals::methodClassLoaderGetUnnamedModule);
    e->DeleteLocalRef(loader);
    if (e->ExceptionCheck()) {
        e->ExceptionClear();
        return false;
    }
    // not cached: the package is checked for each call of the other Program, which only the objects of a Qore class
    // of a Program that inherits a Java class of another Program make
    bool rv = mod && jni_module_is_open(e, module, (jstring)package, mod);
    if (mod) {
        e->DeleteLocalRef(mod);
    }
    return rv;
}

void BaseMethod::initPackageAccess(Env& env, const JniAccessTarget& access_target) {
    jobject target = access_target.module;
    assert(target);
    assert(!package_access);
    // without QCF_CONDITIONAL_ACCESS, the variants cannot be marked, so the state would never be used
#ifdef _QORE_HAS_QCF_CONDITIONAL_ACCESS
    // only a member with package access (no access modifier) can be in a package that is not open
    if (mods & (JVM_ACC_PUBLIC | JVM_ACC_PROTECTED | JVM_ACC_PRIVATE)) {
        return;
    }
    // the class that declares the member: the class of a constructor, the declaring class of a method
    LocalReference<jclass> decl_ref;
    jclass decl = cls->getJavaObject();
    if (kind != Kind::Constructor) {
        decl_ref = env.callObjectMethod(method, Globals::methodMethodGetDeclaringClass, nullptr).as<jclass>();
        decl = decl_ref;
    }
    LocalReference<jobject> mod = env.callObjectMethod(decl, Globals::methodClassGetModule, nullptr);
    LocalReference<jstring> pkg = env.callObjectMethod(decl, Globals::methodClassGetPackageName,
        nullptr).as<jstring>();
    std::vector<jvalue> jargs(2);
    jargs[0].l = pkg;
    jargs[1].l = target;
    bool open = env.callBooleanMethod(mod, Globals::methodModuleIsOpen, &jargs[0]);
    if (open) {
#ifdef _QORE_HAS_VARIANT_CALLABLE_OBJECT_CHECK
        // A package opened to the building Program before import need not be open to a subclass's
        // Program. Only skip the object check if every unnamed module can call the member (qore#8566).
        if (isStatic() || env.isSameObject(target, Globals::allUnnamedModule)) {
            return;
        }
        jargs[1].l = Globals::allUnnamedModule;
        if (env.callBooleanMethod(mod, Globals::methodModuleIsOpen, &jargs[0])) {
            return;
        }
#else
        return;
#endif
    }
    // a member of a class of the shared class loader is not checked again (see JavaPackageAccess)
    if (env.isSameObject(target, Globals::allUnnamedModule)) {
        package_access.reset(new JavaPackageAccess);
        return;
    }
    package_access.reset(new JavaPackageAccess(mod.makeGlobal(), pkg.makeGlobal(),
        GlobalReference<jobject>::fromLocal(target), access_target.pgm, open));
#endif
}

void BaseMethod::init(Env &env) {
    bool is_constructor = kind == Kind::Constructor;
    if (is_constructor) {
        // Constructors and Methods are sibling subclasses of Executable.  A jmethodID obtained from
        // java.lang.reflect.Method must not be invoked on a Constructor object; checked JNI rejects
        // this and unchecked JNI behavior is undefined.
        retValClass = GlobalReference<jclass>::fromLocal(cls->getJavaObject());
        retValType = Type::Reference;
    } else {
        retValClass = env.callObjectMethod(method,
            Globals::methodMethodGetReturnType, nullptr).as<jclass>().makeGlobal();
        retValType = Globals::getType(retValClass);
    }

    LocalReference<jobjectArray> paramTypesArray = env.callObjectMethod(method,
        is_constructor ? Globals::methodConstructorGetParameterTypes : Globals::methodMethodGetParameterTypes,
        nullptr).as<jobjectArray>();
    jsize paramCount = env.getArrayLength(paramTypesArray);

    mods = env.callIntMethod(method,
        is_constructor ? Globals::methodConstructorGetModifiers : Globals::methodMethodGetModifiers, nullptr);
    varargs = env.callBooleanMethod(method,
        is_constructor ? Globals::methodConstructorIsVarArgs : Globals::methodMethodIsVarArgs, nullptr);

    paramTypes.reserve(paramCount);
    for (jsize p = 0; p < paramCount; ++p) {
        LocalReference<jclass> paramType = env.getObjectArrayElement(paramTypesArray, p).as<jclass>();
        paramTypes.emplace_back(Globals::getType(paramType), paramType.makeGlobal());
    }

    // Lambda classes generated by LambdaMetafactory don't preserve ACC_VARARGS on the generated
    // SAM method, even when the functional interface declares the method as varargs.  If the method
    // isn't already marked varargs and its last parameter is a non-byte array, check whether the
    // declaring class implements a functional interface whose corresponding method IS varargs.
    if (!is_constructor && !varargs && paramCount > 0) {
        LocalReference<jclass> lastParam =
            env.getObjectArrayElement(paramTypesArray, paramCount - 1).as<jclass>();
        if (env.callBooleanMethod(lastParam, Globals::methodClassIsArray, nullptr)) {
            LocalReference<jclass> elementClass =
                env.callObjectMethod(lastParam, Globals::methodClassGetComponentType, nullptr).as<jclass>();
            if (elementClass && (Globals::getType(elementClass) != Type::Byte)) {
                varargs = checkInterfaceVarArgs(env, paramTypesArray);
            }
        }
    }
}

bool BaseMethod::checkInterfaceVarArgs(Env& env, jobjectArray paramTypesArray) {
    // get the declaring class
    LocalReference<jclass> declaringClass =
        env.callObjectMethod(method, Globals::methodMethodGetDeclaringClass, nullptr).as<jclass>();

    // get the method name for comparison
    LocalReference<jstring> methodName =
        env.callObjectMethod(method, Globals::methodMethodGetName, nullptr).as<jstring>();

    // get interfaces implemented by the declaring class
    LocalReference<jobjectArray> interfaces =
        env.callObjectMethod(declaringClass, Globals::methodClassGetInterfaces, nullptr).as<jobjectArray>();
    if (!interfaces) {
        return false;
    }

    jsize ifaceCount = env.getArrayLength(interfaces);
    for (jsize i = 0; i < ifaceCount; ++i) {
        LocalReference<jclass> iface = env.getObjectArrayElement(interfaces, i).as<jclass>();

        // try to find a method with the same name and parameter types on the interface
        try {
            // build args for Class.getMethod(String, Class[])
            jvalue getMethodArgs[2];
            getMethodArgs[0].l = methodName;
            getMethodArgs[1].l = paramTypesArray;
            LocalReference<jobject> ifaceMethod =
                env.callObjectMethod(iface, Globals::methodClassGetMethod, getMethodArgs);

            if (ifaceMethod && env.callBooleanMethod(ifaceMethod, Globals::methodMethodIsVarArgs, nullptr)) {
                return true;
            }
        } catch (jni::Exception& e) {
            // NoSuchMethodException — method not found on this interface, continue
            e.ignore();
        }
    }

    return false;
}

std::vector<jvalue> BaseMethod::convertArgs(Env& env, std::vector<LocalReference<jobject>>& refs,
        const QoreListNode* args, size_t arg_offset, JniExternalProgramData* jpc) const {
    assert(arg_offset == 0 || (args != nullptr && args->size() >= arg_offset));

    size_t paramCount = paramTypes.size();
    // missing arguments are treated as null
    size_t argCount = args == nullptr ? 0 : (args->size() - arg_offset);

    if (paramCount < argCount && !varargs) {
        // get class and method name for exception text
        LocalReference<jstring> mcname = env.callObjectMethod(cls->getJavaObject(), Globals::methodClassGetName,
            nullptr).as<jstring>();
        Env::GetStringUtfChars mcn(env, mcname);

        QoreString mname;
        getName(mname);

        QoreStringMaker err("Too many arguments (%d) in invocation to Java method %s.%s() (takes %d arg%s)",
            static_cast<int>(argCount), mcn.c_str(), mname.c_str(), static_cast<int>(paramCount),
            paramCount == 1 ? "" : "s");
        throw BasicException(err.c_str());
    }

    std::vector<jvalue> jargs(paramCount);
    for (size_t index = 0; index < paramCount; ++index) {
        // the variable arguments are passed as an array
        if (varargs && (index == (paramCount - 1))) {
            refs.reserve(paramCount);
            refs.emplace_back(getVarargsArray(env, args, arg_offset, argCount, jpc));
            jargs[index].l = refs.back();
            break;
        }
        // a call may leave out the last parameters of a method that has no overload taking fewer arguments (see
        // BaseMethod::getPartialArgsFlags()); a missing argument has no value, which is passed as null (qore#7990)
        QoreValue qv = (args && index < argCount) ? args->retrieveEntry(index + arg_offset) : QoreValue();

        switch (paramTypes[index].first) {
            case Type::Boolean:
                jargs[index].z = QoreToJava::toBoolean(qv);
                break;
            case Type::Byte:
                jargs[index].b = QoreToJava::toByte(qv);
                break;
            case Type::Char:
                jargs[index].c = QoreToJava::toChar(qv);
                break;
            case Type::Short:
                jargs[index].s = QoreToJava::toShort(qv);
                break;
            case Type::Int:
                jargs[index].i = QoreToJava::toInt(qv);
                break;
            case Type::Long:
                jargs[index].j = QoreToJava::toLong(qv);
                break;
            case Type::Float:
                jargs[index].f = QoreToJava::toFloat(qv);
                break;
            case Type::Double:
                jargs[index].d = QoreToJava::toDouble(qv);
                break;
            case Type::Reference:
            default:
                assert(paramTypes[index].first == Type::Reference);
                // memory is allocated before the object exists, and only for a call that passes an object
                refs.reserve(paramCount);
                refs.emplace_back(QoreToJava::toObject(env, qv, paramTypes[index].second, jpc));
                jargs[index].l = refs.back();
                break;
        }
    }

    return jargs;
}

LocalReference<jobjectArray> BaseMethod::convertArgsToArray(Env& env, const QoreListNode* args, size_t arg_offset,
        size_t array_offset, JniExternalProgramData* jpc) const {
    //printd(5, "BaseMethod::convertArgsToArray() args: %p (%ld)\n", args, args ? args->size() : 0l);
    assert(arg_offset == 0 || (args && (args->size() >= arg_offset)));

    size_t paramCount = paramTypes.size();
    // missing arguments are treated as null
    size_t argCount;
    if (args && (args->size() >= arg_offset)) {
        argCount = args->size() - arg_offset;
    } else {
        argCount = 0;
    }

    //printd(5, "BaseMethod::convertArgsToArray() args: %p paramCount: %d argCount: %d va: %d\n", args, paramCount,
    //    argCount, varargs);

    if (paramCount < argCount && !varargs) {
        // get class and method name for exception text
        LocalReference<jstring> mcname = env.callObjectMethod(cls->getJavaObject(), Globals::methodClassGetName,
            nullptr).as<jstring>();
        Env::GetStringUtfChars mcn(env, mcname);

        QoreString mname;
        getName(mname);

        QoreStringMaker err("Too many arguments (%d) in invocation to Java method %s.%s() (takes %d arg%s)",
            static_cast<int>(argCount), mcn.c_str(), mname.c_str(), static_cast<int>(paramCount),
            paramCount == 1 ? "" : "s");
        throw BasicException(err.c_str());
    }

    LocalReference<jobjectArray> jargs =
        env.newObjectArray(paramCount + array_offset, Globals::classObject).as<jobjectArray>();
    for (size_t index = 0; index < paramCount; ++index) {
        // the variable arguments are passed as an array
        if (varargs && (index == (paramCount - 1))) {
            LocalReference<jobject> array(getVarargsArray(env, args, arg_offset, argCount, jpc));
            env.setObjectArrayElement(jargs, index + array_offset, array);
            break;
        }
        // a call may leave out the last parameters of a method that has no overload taking fewer arguments (see
        // BaseMethod::getPartialArgsFlags()); a missing argument has no value, which is passed as null (qore#7990)
        QoreValue qv = (args && index < argCount) ? args->retrieveEntry(index + arg_offset) : QoreValue();
        // the array holds the object; the local reference is released here, as a thread that Java did not start has no
        // Java frame whose end would release it
        env.setObjectArrayElement(jargs, index + array_offset,
            LocalReference<jobject>(QoreToJava::toObject(env, qv, paramTypes[index].second, jpc)));
    }

    return jargs;
}

//! Returns true if a single argument given for the variable arguments of a varargs method is the array itself
/** As in Java, where a single argument of the array's type is passed as the array: a list, which is converted to
    the array, a binary for a \c byte[] array, or a Java array object (including a
    @ref Jni::org::qore::jni::JavaArray "JavaArray") that is an instance of the array's class.  Any other argument
    is the first element of the array.
*/
static bool jni_is_varargs_array_arg(Env& env, const QoreValue& v, jclass array_cls) {
    switch (v.getType()) {
        case NT_LIST:
            return true;

        case NT_BINARY: {
            LocalReference<jclass> ccls = env.callObjectMethod(array_cls, Globals::methodClassGetComponentType,
                nullptr).as<jclass>();
            return Globals::getType(ccls) == Type::Byte;
        }

        case NT_OBJECT: {
            const QoreObject* o = v.get<const QoreObject>();
            ExceptionSink xsink;
            LocalReference<jobject> jobj;
            {
                TryPrivateDataRefHolder<QoreJniPrivateData> jo(o, CID_OBJECT, &xsink);
                if (jo) {
                    jobj = jo->makeLocal();
                }
            }
            if (!jobj && !xsink) {
                TryPrivateDataRefHolder<ObjectBase> ja(o, CID_JAVAARRAY, &xsink);
                if (ja) {
                    jobj = ja->makeLocal();
                }
            }
            if (xsink) {
                throw XsinkException(xsink);
            }
            return jobj && env.isInstanceOf(jobj, array_cls);
        }

        default:
            break;
    }
    return false;
}

jobject BaseMethod::getVarargsArray(Env& env, const QoreListNode* args, size_t arg_offset, size_t argCount,
        JniExternalProgramData* jpc) const {
    assert(varargs && !paramTypes.empty());
    size_t index = paramTypes.size() - 1;
    jclass array_cls = paramTypes[index].second;

    if (argCount == paramTypes.size()) {
        assert(args);
        QoreValue v = args->retrieveEntry(index + arg_offset);
        if (jni_is_varargs_array_arg(env, v, array_cls)) {
            return QoreToJava::toObject(env, v, array_cls, jpc);
        }
        // no value is no variable arguments: Java passes an empty array then
        if (v.isNothing()) {
            argCount = index;
        }
    }

    LocalReference<jclass> ccls = env.callObjectMethod(array_cls, Globals::methodClassGetComponentType,
        nullptr).as<jclass>();
    if (argCount <= index) {
        return Array::getNew(Globals::getType(ccls), ccls, 0).release();
    }
    // pack the remaining arguments into the array
    return Array::toObjectArray(args, ccls, index + arg_offset, jpc).release();
}

void BaseMethod::doObjectException(Env& env, jobject object) const {
    LocalReference<jclass> ocls = env.getObjectClass(object);
    LocalReference<jstring> ocname = env.callObjectMethod(ocls, Globals::methodClassGetName, nullptr).as<jstring>();
    Env::GetStringUtfChars ocn(env, ocname);

    LocalReference<jstring> mcname = env.callObjectMethod(cls->getJavaObject(), Globals::methodClassGetName,
        nullptr).as<jstring>();
    Env::GetStringUtfChars mcn(env, mcname);

    QoreString mname;
    getName(mname);

    QoreStringMaker desc("cannot invoke method %s.%s() on an object of class '%s' (%p)", mcn.c_str(), mname.c_str(),
        ocn.c_str(), object);
    throw BasicException(desc.c_str());
}

QoreValue BaseMethod::invoke(jobject object, const QoreListNode* args, QoreProgram* pgm, int offset) const {
    Env env;
    if (!env.isInstanceOf(object, cls->getJavaObject())) {
        doObjectException(env, object);
    }

    // try to make a call through the dynamic API
    JniExternalProgramData* jpc = pgm ? static_cast<JniExternalProgramData*>(pgm->getExternalData("jni")) : nullptr;

    if (!jpc) {
        // make a standard Java call; there will be no Java context for security access though
        try {
            std::vector<LocalReference<jobject>> refs;
            std::vector<jvalue> jargs = convertArgs(env, refs, args, offset, jpc);
            switch (retValType) {
                case Type::Boolean:
                    return JavaToQore::convert(env.callBooleanMethod(object, id, jargs.data()));
                case Type::Byte:
                    return JavaToQore::convert(env.callByteMethod(object, id, jargs.data()));
                case Type::Char:
                    return JavaToQore::convert(env.callCharMethod(object, id, jargs.data()));
                case Type::Short:
                    return JavaToQore::convert(env.callShortMethod(object, id, jargs.data()));
                case Type::Int:
                    return JavaToQore::convert(env.callIntMethod(object, id, jargs.data()));
                case Type::Long:
                    return JavaToQore::convert(env.callLongMethod(object, id, jargs.data()));
                case Type::Float:
                    return JavaToQore::convert(env.callFloatMethod(object, id, jargs.data()));
                case Type::Double:
                    return JavaToQore::convert(env.callDoubleMethod(object, id, jargs.data()));
                case Type::Reference: {
                    LocalReference<jobject> rv = env.callObjectMethod(object, id, jargs.data());
                    // holds the global context Program, if it is the Program of the conversion, for the conversion
                    // only, not for the Java call (qore#6829)
                    JniContextProgramHolder ctx_holder;
                    if (!pgm) {
                        // raises an exception during the module's shutdown, when no global context Program exists
                        jni_get_context_unconditional(pgm, ctx_holder);
                    }
                    return JavaToQore::convertToQore(std::move(rv), pgm, false);
                }
                case Type::Void:
                default:
                    assert(retValType == Type::Void);
                    env.callVoidMethod(object, id, jargs.data());
                    return QoreValue();
            }
        } catch (JavaException& e) {
            // workaround for https://bugs.openjdk.java.net/browse/JDK-8221530
            if (e.checkBug_8221530()) {
                throw;
            }
        }
    }
    assert(jpc);

    // add the object as the first argument
    LocalReference<jobjectArray> vargs = convertArgsToArray(env, args, offset, 0, jpc).release();

    // public static Object invokeMethodNonvirtual(Method m, Object obj, Object... args);
    std::vector<jvalue> jargs(3);
    jargs[0].l = method;
    jargs[1].l = object;
    // process method arguments
    jargs[2].l = vargs;

    //printd(5, "BaseMethod::invoke() args: %d\n", (int)(args ? args->size() : 0));
    return JavaToQore::convertToQore(env.callStaticObjectMethod(jpc->getDynamicApi(), jpc->getInvokeMethodId(),
        &jargs[0]), pgm, jpc->getCompatTypes());
}

QoreValue BaseMethod::invokeNonvirtual(jobject object, const QoreListNode* args, QoreProgram* pgm, int offset) const {
    Env env;
    if (!env.isInstanceOf(object, cls->getJavaObject())) {
        doObjectException(env, object);
    }

    assert(pgm);
    JniContextProgramHolder ctx_holder;
    JniExternalProgramData* jpc = jni_get_context_unconditional(pgm, ctx_holder);
    assert(jpc);

    // add the object as the first argument
    LocalReference<jobjectArray> vargs = convertArgsToArray(env, args, offset, 0, jpc).release();

    // public static Object invokeMethodNonvirtual(Method m, Object obj, Object... args);
    std::vector<jvalue> jargs(3);
    jargs[0].l = method;
    jargs[1].l = object;
    // process method arguments
    jargs[2].l = vargs;

    //printd(5, "BaseMethod::invokeNonvirtual() args: %d\n", (int)(args ? args->size() : 0));
    return JavaToQore::convertToQore(env.callStaticObjectMethod(jpc->getDynamicApi(),
        jpc->getInvokeMethodNonvirtualId(), &jargs[0]), pgm, jpc->getCompatTypes());
}

QoreValue BaseMethod::invokeStatic(const QoreListNode* args, QoreProgram* pgm, int offset) const {
    Env env;

    // make the call through the dynamic API; the global context Program is held, if it is the Program of the call
    // (qore#6829)
    JniContextProgramHolder ctx_holder;
    JniExternalProgramData* jpc = jni_get_context_unconditional(pgm, ctx_holder);
    assert(jpc);

    LocalReference<jarray> vargs = args ? convertArgsToArray(env, args, offset, 0, jpc).release() : nullptr;
    std::vector<jvalue> jargs(3);
    jargs[0].l = method;
    jargs[1].l = nullptr;
    // process method arguments
    jargs[2].l = vargs;

    //printd(5, "BaseMethod::invokeStatic() with jpc context; args: %d\n", (int)(args ? args->size() : 0));
    return JavaToQore::convertToQore(env.callStaticObjectMethod(jpc->getDynamicApi(), jpc->getInvokeMethodId(),
        &jargs[0]), pgm, jpc->getCompatTypes());
}

QoreValue BaseMethod::newInstance(const QoreListNode* args, QoreProgram* pgm) {
    JniContextProgramHolder ctx_holder;
    JniExternalProgramData* jpc = jni_get_context_unconditional(pgm, ctx_holder);
    Env env;
    std::vector<LocalReference<jobject>> refs;
    std::vector<jvalue> jargs = convertArgs(env, refs, args, 0, jpc);
    return JavaToQore::convertToQore(env.newObject(cls->getJavaObject(), id, jargs.data()), pgm, jpc->getCompatTypes());
}

LocalReference<jobject> BaseMethod::newQoreInstance(const QoreListNode* args, JniExternalProgramData* jpc) {
    //printd(5, "BaseMethod::newQoreInstance() this: %p cls: %p id: %p args: %p (%d)\n", this, cls->getJavaObject(), id,
    //    args, args ? (int)args->size() : 0);

    // add the object as the first argument
    Env env;
    LocalReference<jobjectArray> vargs = convertArgsToArray(env, args, 0, 0, jpc).release();
    assert((jobject)method);
    //env.callVoidMethod(jpc->getClassLoader(), Globals::methodQoreURLClassLoaderSetContext, nullptr);

    // public static Object newInstance(Constructor c, Object... args);
    std::vector<jvalue> jargs(2);
    jargs[0].l = method;
    // process method arguments
    jargs[1].l = vargs;

    return env.callStaticObjectMethod(jpc->getDynamicApi(), jpc->getNewInstanceId(), &jargs[0]);
}

void BaseMethod::getName(QoreString& str) const {
    Env env;
    // get Method name
    LocalReference<jstring> jmName = env.callObjectMethod(method, Globals::methodMethodGetName, nullptr).as<jstring>();
    Env::GetStringUtfChars mName(env, jmName);
    // with its length: the JVM allows a NUL character in a method name (qore#6738)
    str.concat(mName.c_str(), mName.size());
}

int BaseMethod::getParamTypes(Env& env, type_vec_t& paramTypeInfo, type_vec_t& altParamTypeInfo,
        QoreJniClassMap& clsmap, QoreProgram* pgm) {
    unsigned len = paramTypes.size();
    if (isPrivate()) {
        // A private Java method or constructor can only be called through reflection, so its parameter types are
        // declared as auto instead of importing the classes they name: building those classes would import every
        // class reachable from them, and fails where one of them needs an optional dependency that is absent.  The
        // arguments are still converted to the Java parameter types when it is called.  Being independent of the
        // classpath, the types also keep the class's signature the same wherever the class is built.
        paramTypeInfo.assign(len, autoTypeInfo);
        return 0;
    }
    if (len) {
        paramTypeInfo.reserve(len);
    }

    for (size_t j = 0, e = paramTypes.size(); j < e; ++j) {
        std::pair<Type, GlobalReference<jclass>>& i = paramTypes[j];
        const QoreTypeInfo* altType = nullptr;

        // the variable arguments of a varargs method are an array that Java passes empty when there are none, so the
        // parameter takes no value as an empty array, not null; a method that can be called takes the array
        // without converting a single value to a list, as a single value is a variable argument given as a separate
        // argument (see jni_add_loose_varargs_variants() in QoreJniClassMap.cpp), and an abstract method keeps the
        // soft list that a %Qore class implementing it declares
        QoreJniClassMap::JavaTypeUse use = QoreJniClassMap::JavaTypeUse::Param;
        if (varargs && j == e - 1) {
            use = isAbstract() ? QoreJniClassMap::JavaTypeUse::VarargsParam
                : QoreJniClassMap::JavaTypeUse::VarargsArrayParam;
        }
        const QoreTypeInfo* ti = clsmap.getQoreType(i.second, altType, pgm, use);
        paramTypeInfo.push_back(ti);

        //paramTypeInfo.push_back(clsmap.getQoreType(i.second, altType, pgm));
        if (altType) {
            if (altParamTypeInfo.empty()) {
                altParamTypeInfo.reserve(len);
            }
            for (size_t k = altParamTypeInfo.size(), e = paramTypeInfo.size() - 1; k < e; ++k) {
                altParamTypeInfo.push_back(paramTypeInfo[k]);
            }
            altParamTypeInfo.push_back(altType);
        }
    }

    if (!altParamTypeInfo.empty()) {
        for (size_t i = altParamTypeInfo.size(), e = paramTypeInfo.size(); i < e; ++i) {
            altParamTypeInfo.push_back(paramTypeInfo[i]);
        }
    }

    return 0;
}

const QoreTypeInfo* BaseMethod::getVarargsElementTypeInfo(QoreJniClassMap& clsmap, QoreProgram* pgm) {
    assert(varargs && !paramTypes.empty());
    if (isPrivate()) {
        // see getParamTypes()
        return autoTypeInfo;
    }
    return clsmap.getVarargsElementType(paramTypes.back().second, pgm);
}

const QoreTypeInfo* BaseMethod::getReturnTypeInfo(QoreJniClassMap& clsmap, QoreProgram* pgm) {
    if (isPrivate()) {
        // see getParamTypes()
        return autoTypeInfo;
    }
    // the generic return type of the method gives the key type of a map
    return clsmap.getQoreType(retValClass, pgm, QoreJniClassMap::JavaTypeUse::Value,
        kind == Kind::Method ? (jobject)method : nullptr);
}

void BaseMethod::getSignature(QoreString& str) const {
    Env env;
    // Object.toString() is valid for both java.lang.reflect.Method and java.lang.reflect.Constructor
    LocalReference<jstring> sig = env.callObjectMethod(method, Globals::methodObjectToString, nullptr).as<jstring>();
    Env::GetStringUtfChars msig(env, sig);
    str.concat(msig.c_str());
}

} // namespace jni

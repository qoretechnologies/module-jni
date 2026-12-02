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

#include "QoreToJava.h"

namespace jni {

static jstring jni_string_to_jstring(const QoreString& qstr) {
    Utf8String str(qstr);
    Env env;
    // the length is given: the string may have NUL characters
    return env.newString(str.c_str(), str.size()).release();
}

static jobject jni_date_to_jobject(const DateTimeNode& qdate) {
    Env env;

    if (qdate.isAbsolute()) {
        QoreString str;
        qdate.format(str, "YYYY-MM-DDTHH:mm:SS.xxZ");

        LocalReference<jstring> date_str = env.newString(str.c_str());
        std::vector<jvalue> jargs(1);
        jargs[0].l = date_str;
        return env.callStaticObjectMethod(Globals::classZonedDateTime, Globals::methodZonedDateTimeParse, &jargs[0]).release();
    }

    // return QoreRelativeTime object
    qore_tm info;
    qdate.getInfo(info);
    std::vector<jvalue> jargs(7);
    jargs[0].i = info.year;
    jargs[1].i = info.month;
    jargs[2].i = info.day;
    jargs[3].i = info.hour;
    jargs[4].i = info.minute;
    jargs[5].i = info.second;
    jargs[6].i = info.us;

    return env.newObject(Globals::classQoreRelativeTime, Globals::ctorQoreRelativeTime, &jargs[0]).release();
}

//! Converts a ZonedDateTime made from an absolute date to the Java date and time class expected, if it is one
/** The classes are those whose values are converted to dates (see JavaToQore::convertToQore()): a date or a time of
    day is taken in the date's own time zone, and an Instant or a java.sql.Timestamp is its point in time.

    @return the converted object, or \a zdt if \a cls is not one of the classes
*/
static LocalReference<jobject> jni_zoned_date_time_to(Env& env, LocalReference<jobject>&& zdt, jclass cls) {
    if (env.isSameObject(cls, Globals::classOffsetDateTime)) {
        return env.callObjectMethod(zdt, Globals::methodZonedDateTimeToOffsetDateTime, nullptr);
    }
    if (env.isSameObject(cls, Globals::classOffsetTime)) {
        LocalReference<jobject> odt = env.callObjectMethod(zdt, Globals::methodZonedDateTimeToOffsetDateTime,
            nullptr);
        return env.callObjectMethod(odt, Globals::methodOffsetDateTimeToOffsetTime, nullptr);
    }
    if (env.isSameObject(cls, Globals::classLocalDateTime)) {
        return env.callObjectMethod(zdt, Globals::methodZonedDateTimeToLocalDateTime, nullptr);
    }
    if (env.isSameObject(cls, Globals::classLocalDate)) {
        return env.callObjectMethod(zdt, Globals::methodZonedDateTimeToLocalDate, nullptr);
    }
    if (env.isSameObject(cls, Globals::classLocalTime)) {
        return env.callObjectMethod(zdt, Globals::methodZonedDateTimeToLocalTime, nullptr);
    }
    if (env.isSameObject(cls, Globals::classInstant)) {
        return env.callObjectMethod(zdt, Globals::methodZonedDateTimeToInstant, nullptr);
    }
    if (env.isSameObject(cls, Globals::classTimestamp)) {
        LocalReference<jobject> instant = env.callObjectMethod(zdt, Globals::methodZonedDateTimeToInstant, nullptr);
        jvalue jarg;
        jarg.l = instant;
        return env.callStaticObjectMethod(Globals::classTimestamp, Globals::methodTimestampFrom, &jarg);
    }
    if (env.isSameObject(cls, Globals::classDate)) {
        LocalReference<jobject> local = env.callObjectMethod(zdt, Globals::methodZonedDateTimeToLocalDate, nullptr);
        jvalue jarg;
        jarg.l = local;
        return env.callStaticObjectMethod(Globals::classDate, Globals::methodDateValueOf, &jarg);
    }
    if (env.isSameObject(cls, Globals::classTime)) {
        LocalReference<jobject> local = env.callObjectMethod(zdt, Globals::methodZonedDateTimeToLocalTime, nullptr);
        jvalue jarg;
        jarg.l = local;
        return env.callStaticObjectMethod(Globals::classTime, Globals::methodTimeValueOf, &jarg);
    }
    return std::move(zdt);
}

jobject QoreToJava::toAnyObject(Env& env, const QoreValue& value_arg, JniExternalProgramData* jpc) {
    // A member assigned with the weak reference operator ":=" or the opaque reference operator
    // "@=" is stored in its container as the reference itself, and converting a hash or a list
    // passes what the container holds back here.  Resolve it, or an ordinary convertible value
    // reaches the default case and is rejected.
    const QoreValue value = value_arg.resolveIndirect();
    switch (value.getType()) {
        case NT_BOOLEAN: {
            jvalue arg;
            arg.z = value.getAsBool();
            return env.newObject(Globals::classBoolean, Globals::ctorBoolean, &arg).release();
        }
        case NT_INT: {
            jvalue arg;
            int64 v = value.getAsBigInt();
            arg.j = v;
            return env.newObject(Globals::classLong, Globals::ctorLong, &arg).release();
        }
        case NT_FLOAT: {
            jvalue arg;
            arg.d = value.getAsFloat();
            return env.newObject(Globals::classDouble, Globals::ctorDouble, &arg).release();
        }
        case NT_STRING: {
            QoreStringValueHelper str(value);
            return jni_string_to_jstring(**str);
        }
        case NT_DATE: {
            return jni_date_to_jobject(*value.get<const DateTimeNode>());
        }
        case NT_NUMBER: {
            return makeBigDecimal(env, *value.get<const QoreNumberNode>());
        }
        case NT_OBJECT: {
            QoreObject* o = const_cast<QoreObject*>(value.get<const QoreObject>());
            LocalReference<jobject> javaObjectRef = jpc ? jpc->getJavaObject(o)
                : LocalReference<jobject>(qjcm.getJavaObject(o));
            // a Java closure that sandboxed code hands over keeps its origin (qore#7081)
            jni_origin_record_handed_over(env, javaObjectRef, o);
            return javaObjectRef.release();
        }
        case NT_RUNTIME_CLOSURE:
        case NT_FUNCREF: {
            const ResolvedCallReferenceNode* call = value.get<const ResolvedCallReferenceNode>();
            return qjcm.getJavaClosure(call);
        }
        case NT_HASH: {
            return makeMap(*value.get<QoreHashNode>(), Globals::classHash, jpc);
        }
        case NT_BINARY: {
            return makeByteArray(env, *value.get<BinaryNode>());
        }

        case NT_NOTHING:
        case NT_NULL:
            return nullptr;
        case NT_LIST:
            return Array::toJava(value.get<QoreListNode>(), 0, jpc).release();
    }
    QoreStringMaker desc("XX(%d) don't know how to convert a value of type '%s' to a Java object (expecting " \
        "'java.lang.Object')", value.getType(), value.getFullTypeName());
    throw BasicException(desc.c_str());
}

//! Returns true if a value of the class \a value_cls can be passed for a parameter of the class \a cls
static bool jni_param_accepts_class(Env& env, jclass cls, jclass value_cls) {
    jvalue jarg;
    jarg.l = value_cls;
    return env.callBooleanMethod(cls, Globals::methodClassIsAssignableFrom, &jarg);
}

jobject QoreToJava::toObject(Env& env, const QoreValue& value, jclass cls, JniExternalProgramData* jpc) {
    if (value.isNullOrNothing())
        return nullptr;

    if (cls) {
        if (env.isSameObject(cls, Globals::classObject)) {
            return toAnyObject(env, value, jpc);
        }

        switch (value.getType()) {
            // check compatible primitive types
            case NT_BOOLEAN: {
                if (env.isSameObject(cls, Globals::classBoolean)
                    || env.isSameObject(cls, Globals::classPrimitiveBoolean)) {
                    return toAnyObject(env, value, jpc);
                }
                // a class that Boolean implements (ex: Serializable, Comparable) takes a Boolean, as in Java
                if (jni_param_accepts_class(env, cls, Globals::classBoolean)) {
                    return toAnyObject(env, value, jpc);
                }
                break;
            }

            case NT_INT: {
                if (env.isSameObject(cls, Globals::classLong) || env.isSameObject(cls, Globals::classPrimitiveLong)) {
                    jvalue arg;
                    int64 v = value.getAsBigInt();
                    arg.j = (jlong)v;
                    return env.newObject(Globals::classLong, Globals::ctorLong, &arg).release();
                }
                if (env.isSameObject(cls, Globals::classInteger) || env.isSameObject(cls, Globals::classPrimitiveInt)) {
                    jvalue arg;
                    int64 v = value.getAsBigInt();
                    arg.i = (jint)v;
                    return env.newObject(Globals::classInteger, Globals::ctorInteger, &arg).release();
                }
                if (env.isSameObject(cls, Globals::classShort) || env.isSameObject(cls, Globals::classPrimitiveShort)) {
                    jvalue arg;
                    int64 v = value.getAsBigInt();
                    arg.s = (jshort)v;
                    return env.newObject(Globals::classShort, Globals::ctorShort, &arg).release();
                }
                if (env.isSameObject(cls, Globals::classCharacter) || env.isSameObject(cls, Globals::classPrimitiveChar)) {
                    jvalue arg;
                    int64 v = value.getAsBigInt();
                    arg.c = (jchar)v;
                    return env.newObject(Globals::classCharacter, Globals::ctorCharacter, &arg).release();
                }
                if (env.isSameObject(cls, Globals::classByte) || env.isSameObject(cls, Globals::classPrimitiveByte)) {
                    jvalue arg;
                    int64 v = value.getAsBigInt();
                    arg.b = (jbyte)v;
                    return env.newObject(Globals::classByte, Globals::ctorByte, &arg).release();
                }
                // a class that Long implements or extends (ex: Number, Serializable, Comparable) takes a Long, as an
                // integer is passed for java.lang.Object
                if (jni_param_accepts_class(env, cls, Globals::classLong)) {
                    return toAnyObject(env, value, jpc);
                }
                break;
            }

            case NT_FLOAT: {
                if (env.isSameObject(cls, Globals::classDouble)
                    || env.isSameObject(cls, Globals::classPrimitiveDouble)) {
                    jvalue arg;
                    double v = value.getAsFloat();
                    arg.d = v;
                    return env.newObject(Globals::classDouble, Globals::ctorDouble, &arg).release();
                }
                if (env.isSameObject(cls, Globals::classFloat)
                    || env.isSameObject(cls, Globals::classPrimitiveFloat)) {
                    jvalue arg;
                    double v = value.getAsFloat();
                    arg.f = (float)v;
                    return env.newObject(Globals::classFloat, Globals::ctorFloat, &arg).release();
                }
                // a class that Double implements or extends (ex: Number, Serializable, Comparable) takes a Double, as a
                // float is passed for java.lang.Object
                if (jni_param_accepts_class(env, cls, Globals::classDouble)) {
                    return toAnyObject(env, value, jpc);
                }
                break;
            }
        }
    }

    LocalReference<jobject> javaObjectRef;
    switch (value.getType()) {
        case NT_STRING: {
            QoreStringValueHelper str(value);
            javaObjectRef = jni_string_to_jstring(**str);
            break;
        }
        case NT_LIST: {
            // an array target takes a Java array; a collection target (such as java.util.List) takes a collection
            // object, as a hash assigned to a map target does
            if (cls && !env.callObjectMethod(cls, Globals::methodClassGetComponentType, nullptr)) {
                return makeList(*value.get<QoreListNode>(), cls, jpc);
            }
            javaObjectRef = static_cast<jobject>(qjcm.getJavaArray(value.get<QoreListNode>(), cls));
            break;
        }
        case NT_DATE: {
            const DateTimeNode* date = value.get<const DateTimeNode>();
            javaObjectRef = jni_date_to_jobject(*date);
            // an absolute date is a ZonedDateTime, converted to another date and time class expected
            if (cls && date->isAbsolute() && !env.isInstanceOf(javaObjectRef, cls)) {
                javaObjectRef = jni_zoned_date_time_to(env, std::move(javaObjectRef), cls);
            }
            break;
        }
        case NT_NUMBER: {
            javaObjectRef = makeBigDecimal(env, *value.get<const QoreNumberNode>());
            break;
        }
        case NT_HASH: {
            return makeMap(*value.get<QoreHashNode>(), cls, jpc);
        }
        case NT_OBJECT: {
            const QoreObject* o = value.get<QoreObject>();

            if (jpc) {
                javaObjectRef = jpc->getJavaObject(o);
            } else {
                javaObjectRef = qjcm.getJavaObject(o);
            }
            if (!javaObjectRef) {
                ExceptionSink xsink;
                TryPrivateDataRefHolder<ObjectBase> jo(o, CID_JAVAARRAY, &xsink);
                if (!jo) {
                    if (xsink)
                        throw XsinkException(xsink);

                    if (cls) {
                        LocalReference<jstring> clsName = env.callObjectMethod(cls,
                            Globals::methodClassGetCanonicalName, nullptr).as<jstring>();
                        Env::GetStringUtfChars cname(env, clsName);
                        QoreStringMaker desc("A Java object argument of class '%s' expected; got object of class " \
                            "'%s' instead", cname.c_str(), o->getClassName());
                        throw BasicException(desc.c_str());
                    }

                    QoreStringMaker desc("A Java object argument expected; got object of class '%s' instead",
                        o->getClassName());
                    throw BasicException(desc.c_str());
                }
                javaObjectRef = jo->makeLocal();
            } else {
                // a Java closure that sandboxed code hands over keeps its origin (qore#7081)
                jni_origin_record_handed_over(env, javaObjectRef, o);
            }
            break;
        }
        case NT_RUNTIME_CLOSURE:
        case NT_FUNCREF: {
            const ResolvedCallReferenceNode* call = value.get<const ResolvedCallReferenceNode>();
            javaObjectRef = qjcm.getJavaClosure(call);
            break;
        }
        case NT_BINARY: {
            return makeByteArray(env, *value.get<BinaryNode>());
        }
        default: {
            if (cls) {
                LocalReference<jstring> clsName = env.callObjectMethod(cls, Globals::methodClassGetCanonicalName,
                    nullptr).as<jstring>();
                Env::GetStringUtfChars cname(env, clsName);
                QoreStringMaker desc("A Java object argument of class '%s' expected; got type '%s' instead",
                    cname.c_str(), value.getTypeName());
                throw BasicException(desc.c_str());
            }

            // convert primitive types to java objects if possible
            return toAnyObject(env, value, jpc);
        }
    }

    if (cls) {
        if (!env.isInstanceOf(javaObjectRef, cls)) {
            LocalReference<jstring> clsName =
                env.callObjectMethod(cls, Globals::methodClassGetCanonicalName, nullptr).as<jstring>();
            Env::GetStringUtfChars cname(env, clsName);

            LocalReference<jclass> ocls = env.getObjectClass(javaObjectRef);

            LocalReference<jstring> oclsName =
                env.callObjectMethod(ocls, Globals::methodClassGetCanonicalName, nullptr).as<jstring>();
            Env::GetStringUtfChars ocname(env, oclsName);

            if (!strcmp(cname.c_str(), ocname.c_str())) {
                QoreStringMaker str("ClassLoader error; expected a Java object of class '%s'; object has same "
                    "class name but a different classloader and is therefore incompatible",
                    cname.c_str());
                throw BasicException(str.c_str());
            }

            QoreStringMaker str("expected class '%s'; instead got an object of class '%s'", cname.c_str(),
                ocname.c_str());
            throw BasicException(str.c_str());
        }
    }
    return javaObjectRef.release();
}

//! Throws an exception if a Java collection created for a parameter is not an instance of the parameter's class
/** A list or a hash is converted to an object of the parameter's class when that class has a constructor without
    arguments, otherwise to a java.util.ArrayList or org.qore.jni.Hash; the result must be an instance of the class, as
    a JNI call does not check its arguments
*/
static void jni_check_collection_class(Env& env, jobject obj, jclass cls, const char* what) {
    // no class: any object is accepted
    if (!cls || env.isInstanceOf(obj, cls)) {
        return;
    }
    LocalReference<jstring> clsName = env.callObjectMethod(cls, Globals::methodClassGetName, nullptr).as<jstring>();
    Env::GetStringUtfChars cname(env, clsName);
    QoreStringMaker desc("a Qore %s cannot be converted to Java class '%s', as the class has no public constructor "
        "without arguments; pass an object of the class instead", what, cname.c_str());
    throw BasicException(desc.c_str());
}

jobject QoreToJava::makeMap(const QoreHashNode& h, jclass cls, JniExternalProgramData* jpc) {
    Env env;
    jclass target_cls = cls;

    // get constructor for class
    jmethodID ctor;
    jmethodID put;
    if (!cls) {
        // no target class (ex: the return value of a Java interface method implemented in Qore): use Hash
        cls = Globals::classHash;
        ctor = Globals::ctorHash;
        put = Globals::methodHashPut;
    } else if (env.callIntMethod(cls, Globals::methodClassGetModifiers, nullptr) & JVM_ACC_ABSTRACT) {
        // an interface or an abstract class (ex: java.util.Map, java.util.AbstractMap) cannot be instantiated: use
        // Hash, which is checked against the class below; the constructor of an abstract class would be found, and
        // creating an object with it would raise an InstantiationException (qore#8253)
        cls = Globals::classHash;
        ctor = Globals::ctorHash;
        put = Globals::methodHashPut;
    } else {
        try {
            ctor = env.getMethod(cls, "<init>", "()V");
            put = env.getMethod(cls, "put", "(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;");
        } catch (jni::Exception& e) {
            e.ignore();
            // try Hash
            cls = Globals::classHash;
            ctor = Globals::ctorHash;
            put = Globals::methodHashPut;
        }
    }

    LocalReference<jobject> hm = env.newObject(cls, ctor, nullptr);
    jni_check_collection_class(env, hm, target_cls, "hash");

    // hash keys are in the default encoding
    bool utf8_keys = QCS_DEFAULT == QCS_UTF8;
    ConstHashIterator i(h);
    while (i.next()) {
        LocalReference<jstring> key = utf8_keys
            ? env.newString(i.getKey())
            : env.newString(QoreString(i.getKey(), QCS_DEFAULT));
        QoreValue v(i.get());
        LocalReference<jobject> value = toAnyObject(env, v, jpc);

        std::vector<jvalue> jargs(2);
        jargs[0].l = key;
        jargs[1].l = value;

        env.callObjectMethod(hm, put, &jargs[0]);
    }

    return hm.release();
}

jobject QoreToJava::makeList(const QoreListNode& l, jclass cls, JniExternalProgramData* jpc) {
    Env env;
    jclass target_cls = cls;

    // get constructor for class
    jmethodID ctor;
    jmethodID add;
    if (env.callIntMethod(cls, Globals::methodClassGetModifiers, nullptr) & JVM_ACC_ABSTRACT) {
        // an interface or an abstract class (ex: java.util.List, java.util.AbstractList) takes the standard list
        // implementation, which is checked against the class below; the constructor of an abstract class would be
        // found, and creating an object with it would raise an InstantiationException (qore#8253)
        cls = Globals::classArrayList;
        ctor = Globals::ctorArrayList;
        add = Globals::methodArrayListAdd;
    } else {
        try {
            ctor = env.getMethod(cls, "<init>", "()V");
            add = env.getMethod(cls, "add", "(Ljava/lang/Object;)Z");
        } catch (jni::Exception& e) {
            e.ignore();
            // a class that cannot be created here takes the standard list implementation
            cls = Globals::classArrayList;
            ctor = Globals::ctorArrayList;
            add = Globals::methodArrayListAdd;
        }
    }

    LocalReference<jobject> al = env.newObject(cls, ctor, nullptr);
    jni_check_collection_class(env, al, target_cls, "list");

    ConstListIterator i(l);
    while (i.next()) {
        QoreValue v(i.getValue());
        LocalReference<jobject> value = toAnyObject(env, v, jpc);

        jvalue jarg;
        jarg.l = value;
        env.callBooleanMethod(al, add, &jarg);
    }

    return al.release();
}

jbyteArray QoreToJava::makeByteArray(Env& env, const BinaryNode& b) {
    LocalReference<jbyteArray> array = env.newByteArray(b.size()).as<jbyteArray>();
    for (jsize i = 0; i < static_cast<jsize>(b.size()); ++i) {
        env.setByteArrayElement(array, i, ((const char*)b.getPtr())[i]);
    }

    return array.release();
}

jobject QoreToJava::makeBigDecimal(Env& env, const QoreNumberNode& num) {
    QoreString str;
    num.toString(str);
    LocalReference<jstring> num_str = env.newString(str.c_str());
    std::vector<jvalue> jargs(1);
    jargs[0].l = num_str;
    return env.newObject(Globals::classBigDecimal, Globals::ctorBigDecimal, &jargs[0]).release();
}
}


/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    JniQoreClass.h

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

#ifndef _QORE_JNI_QORECLASS_H

#define _QORE_JNI_QORECLASS_H

#include "ql_jni_debug.h"

#include <string>
#include <type_traits>

namespace jni {

class QoreJniPrivateData;

class JniQoreClass : public QoreBuiltinClass {
public:
    DLLLOCAL JniQoreClass(QoreProgram* pgm, const char* name, const char* path, const char* jname)
            : QoreBuiltinClass(pgm, name, path, QDOM_UNCONTROLLED_API), jname(jname) {
        // the Program's jni data is not checked here: the class is created under the class-map lock, an inner lock, and
        // QoreProgram::getExternalData() takes the Program's lock
        assert(pgm);
        addMethod(nullptr, "memberGate", (q_external_method_t)memberGate, Public, 0, QDOM_UNCONTROLLED_API,
            autoTypeInfo, paramTypeInfo);

        setPublicMemberFlag();
        setGateAccessFlag();
        setLanguage("Java");
        setRelaxedAbstractMatch();
#ifdef _QORE_HAS_QCF_CONDITIONAL_ACCESS
        // the variants of Java members with package access whose package is not open have QCF_CONDITIONAL_ACCESS
        // (qore#8285); a copy of the class (ex: imported into another Program) has the check of the class
#ifdef _QORE_HAS_VARIANT_CALLABLE_OBJECT_CHECK
        // the check gets the object of the call, whose Program's class loader makes the call (qore#8566)
        setVariantCallableObjectCheck(memberCallableForObject);
#else
        setVariantCallableCheck(memberCallableNow);
#endif
#endif
    }

    DLLLOCAL JniQoreClass(const JniQoreClass& old) : QoreBuiltinClass(old), jname(old.jname),
            bin_name(old.bin_name) {
    }

    //! Returns the class object of a copy of the class imported into another Program
    /** libqore gives the class object the copy of the private data after this call: the class object has no private
        data here, so its flags cannot be set on it; the copy of the private data has the flags of the class
        (public member declarations, member gate access, the language and the relaxed matching of abstract variants)
        (qore#7984)
    */
    DLLLOCAL virtual QoreClass* copyImport() {
        return new JniQoreClass(jname, bin_name);
    }

    DLLLOCAL virtual QoreClass* copy() {
        return new JniQoreClass(*this);
    }

    DLLLOCAL const std::string& getJavaName() const {
        return jname;
    }

    //! Returns the binary name of the Java class (ex: "java.util.Map$Entry"), or an empty string if not known
    /** Unlike getJavaName(), the name of a nested class has its '$' separator
    */
    DLLLOCAL const std::string& getJavaBinaryName() const {
        return bin_name;
    }

    //! Sets the binary name of the Java class from its internal name (ex: "java/util/Map$Entry")
    DLLLOCAL void setJavaInternalName(const char* jpath) {
        bin_name = jpath;
        for (char& c : bin_name) {
            if (c == '/') {
                c = '.';
            }
        }
    }

    static QoreValue memberGate(const QoreMethod& meth, void* m, QoreObject* self, QoreJniPrivateData* jd,
        const QoreListNode* args, q_rt_flags_t rtflags, ExceptionSink* xsink);

    //! Returns true if the Java member of a variant with QCF_CONDITIONAL_ACCESS can be called now (qore#8285)
    /** The callable check of every Java class: \a ptr is the BaseMethod of the variant; a Java constructor or method
        with package access can be called only while its package is open to the code calling it (see
        BaseMethod::initPackageAccess()); called by the run-time variant search of any thread: it calls no %Qore code,
        takes no lock and raises nothing

        @param qc the class of the variant
        @param ptr the BaseMethod of the variant; nullptr for a variant with no Java member, which can be called
    */
    DLLLOCAL static bool memberCallableNow(const QoreClass& qc, const void* ptr) noexcept;

#ifdef _QORE_HAS_VARIANT_CALLABLE_OBJECT_CHECK
    //! Returns true if the Java member of a variant with QCF_CONDITIONAL_ACCESS can be called now for an object
    /** As memberCallableNow(), for the class loader that makes the call (qore#8566): that of the %Program of \a self
        for a normal method or a constructor (an object of a %Qore class of another %Program that inherits the Java
        class is called through that %Program's class loader), and that of the %Program that created the class for a
        static method (\a self is nullptr)

        @param qc the class of the variant
        @param ptr the BaseMethod of the variant; nullptr for a variant with no Java member, which can be called
        @param self the object of the call; nullptr for a static method
    */
    DLLLOCAL static bool memberCallableForObject(const QoreClass& qc, const void* ptr, const QoreObject* self) noexcept;
#endif

protected:
    DLLLOCAL ~JniQoreClass() override = default;

private:
    // java dot name for the class; ex: "java.lang.Object"; a nested class has "__" instead of '$'
    std::string jname;
    // the binary name of the Java class; ex: "java.util.Map$Entry"
    std::string bin_name;

    static type_vec_t paramTypeInfo;

#ifdef DEBUG
    //! counts the live classes, also the copies imported into other Programs (qore#8737)
    DbgJniLiveCount<JniQoreClass> dbg_live;
#endif

    // An import has no private data for QoreClassHolder to release yet. If copying a name throws, the
    // new expression frees the unfinished object.
    DLLLOCAL JniQoreClass(const std::string& java_name, const std::string& binary_name) {
        DBG_JNI_ALLOC_FAIL_POINT(ClassCopyImport);
        jname = java_name;
        bin_name = binary_name;
    }
};

static_assert(!std::is_destructible<JniQoreClass>::value, "release JNI classes through QoreClassHolder");
}

#endif

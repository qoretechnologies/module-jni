/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreJniPrivateData.h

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

#ifndef _QORE_JNI_QOREJNIPRIVATEDATA_H

#define _QORE_JNI_QOREJNIPRIVATEDATA_H

#include "GlobalReference.h"
#include "LocalReference.h"
#include "ql_jni_debug.h"

namespace jni {

class QoreJniPrivateData : public AbstractPrivateData {
public:
   DLLLOCAL QoreJniPrivateData(jobject n_jobj) : jobj(GlobalReference<jobject>::fromLocal(n_jobj)) {
   }

   template <typename T>
   DLLLOCAL T cast() const {
      return jobj.cast<T>();
   }

   DLLLOCAL jobject getObject() const {
      return jobj;
   }

   DLLLOCAL LocalReference<jobject> makeLocal() const {
      return jobj.toLocal();
   }

protected:
   GlobalReference<jobject> jobj;

#ifdef DEBUG
   //! counts the live private data, so that a test can see data that is leaked (qore#8872)
   DbgJniLiveCount<QoreJniPrivateData> dbg_live;
#endif

   DLLLOCAL QoreJniPrivateData() = default;
};

//! Gives \a pd to \a self as its private data for the class \a key; \a pd is released if \a self does not take it
/** The caller gives its reference to \a pd in any case.  QoreObject::setPrivate() can fail to allocate once it has
    stored the data (ex: in the entries of the parent classes): the data is then the object's, which releases it, and
    is not released here (qore#8872)
*/
DLLLOCAL inline void jni_set_private_data(QoreObject& self, qore_classid_t key, AbstractPrivateData* pd) {
    try {
        // a test fail point: the data cannot be given to the object
        DBG_JNI_ALLOC_FAIL_POINT(ObjectSetPrivate);
        self.setPrivate(key, pd);
    } catch (...) {
        if (AbstractPrivateData* stored = self.getReferencedPrivateDataIfExists(key)) {
            // the reference taken here; the object keeps its own
            assert(stored == pd);
            stored->deref();
        } else {
            pd->deref();
        }
        throw;
    }
}
}
#endif

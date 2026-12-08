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

    @param xsink for the exceptions raised by the release of \a pd (AbstractPrivateData::deref(ExceptionSink*)), for
    data that releases %Qore values with it; nullptr for data whose release raises none
*/
DLLLOCAL inline void jni_set_private_data(QoreObject& self, qore_classid_t key, AbstractPrivateData* pd,
        ExceptionSink* xsink = nullptr) {
    try {
        // a test fail point: the data cannot be given to the object
        DBG_JNI_ALLOC_FAIL_POINT(ObjectSetPrivate);
        self.setPrivate(key, pd);
    } catch (...) {
#ifdef QORE_JNI_HAVE_PRIVATE_DATA_IF_EXISTS
        if (AbstractPrivateData* stored = self.getReferencedPrivateDataIfExists(key)) {
            // the reference taken here; the object keeps its own
            assert(stored == pd);
            stored->deref(xsink);
        } else {
            pd->deref(xsink);
        }
#else
        // a Qore library without QoreObject::getReferencedPrivateDataIfExists(): the lookup returns nullptr with no
        // exception if the object does not have the data, and raises an exception only if the object was deleted,
        // in a sink of its own; when that sink cannot be allocated, or the object was deleted, whether the object
        // took the data is not known, and the data is leaked rather than released twice
        try {
            ExceptionSink lookup_xsink;
            if (AbstractPrivateData* stored = self.tryGetReferencedPrivateData(key, &lookup_xsink)) {
                // the reference taken here; the object keeps its own
                assert(stored == pd);
                stored->deref(xsink);
            } else if (lookup_xsink) {
                lookup_xsink.clear();
            } else {
                pd->deref(xsink);
            }
        } catch (...) {
        }
#endif
        throw;
    }
}
}
#endif

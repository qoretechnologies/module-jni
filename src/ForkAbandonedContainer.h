//--------------------------------------------------------------------*- C++ -*-
//
//  Qore Programming Language
//
//  Copyright (C) 2016 - 2022 Qore Technologies, s.r.o.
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
/// \brief Defines the GlobalReference helper class template
///
//------------------------------------------------------------------------------
#ifndef QORE_JNI_FORKABANDONEDCONTAINER_H_
#define QORE_JNI_FORKABANDONEDCONTAINER_H_

#include "Jvm.h"

#include <new>

namespace jni {
//! A container that a child process created with fork() abandons, instead of destroying (qore#7287)
/** A thread of the parent that was changing the container when \c fork() was called does not exist in the child, so the
    change is never completed: nodes of the container can be freed while still linked, and destroying the container
    walks them.  The locks that guard the containers of the jni data of a Program are held across Java calls and module
    loads, so the library cannot hold them before \c fork() to have the containers consistent.  A child destroys the
    container as an empty one, and its nodes (which only the child's memory holds) are not released: the child's process
    ends with its script.

    The child makes no use of the containers after \c fork() that it must not make of the Program's Java data; see
    Jvm::isForkedChild().
*/
template <typename Container>
class ForkAbandonedContainer : public Container {
public:
    DLLLOCAL ~ForkAbandonedContainer() {
        if (Jvm::isForkedChild()) {
            // an empty container takes the place of the one that is abandoned: the destructor of the base class that
            // runs next has nothing to walk
            new (static_cast<Container*>(this)) Container();
        }
    }
};
}

#endif // QORE_JNI_FORKABANDONEDCONTAINER_H_

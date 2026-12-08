/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    jni-module.h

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

#ifndef _QORE_JNI_MODULE_H

#define _QORE_JNI_MODULE_H

DLLEXPORT extern "C" void jni_qore_module_desc(QoreModuleInfo& mod_info);

//! Returns the "info" hash of the module (the features of the module that depend on the Qore library it was built
//! with), or nullptr if it has none; the caller owns the hash (qore#8872)
/** @throw std::bad_alloc the hash cannot be allocated: nothing is leaked
*/
DLLLOCAL QoreHashNode* jni_make_module_info();

#endif

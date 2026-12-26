/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreJdbcDriver.h

    Qore Programming Language JNI Module

    Copyright (C) 2016 - 2023 Qore Technologies, s.r.o.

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

#ifndef _QORE_JNI_QOREJDBCDRIVER_H

#define _QORE_JNI_QOREJDBCDRIVER_H

#include <qore/Qore.h>

constexpr const char* JDBC_OPT_CLASSPATH = "classpath";
constexpr const char* JDBC_OPT_URL = "url";
constexpr const char* JDBC_OPT_LOB_MAX_SIZE = "lob-max-size";
constexpr const char* JDBC_OPT_NO_PROCESS_DEFAULTS = "no-process-defaults";
//! the default of the lob-max-size option: 2 GiB
constexpr int64 JDBC_LOB_MAX_SIZE_DEFAULT = 2LL * 1024 * 1024 * 1024;

namespace jni {
DLLLOCAL void setup_jdbc_driver();
}

#endif
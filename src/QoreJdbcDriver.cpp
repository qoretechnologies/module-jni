/* -*- indent-tabs-mode: nil -*- */
/*
    QoreJdbcDriver.cpp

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

#include "QoreJdbcDriver.h"
#include "QoreJdbcConnection.h"
#include "QoreJdbcPreparedStatement.h"

#include <memory>

namespace jni {

// the capability is declared only if every option that chooses the connection target is registered with
// QDBI_OPT_DESTINATION, which for "url" needs the sensitive options too (qore#8343)
#if defined(QORE_HAVE_DBI_DESTINATION_OPTIONS) && !defined(QORE_HAVE_DBI_SENSITIVE_OPTIONS)
#error "a Qore with DBI destination options but without sensitive options is not supported"
#endif

static constexpr int jdbc_caps = DBI_CAP_TRANSACTION_MANAGEMENT
#ifdef QORE_HAVE_DBI_DESTINATION_OPTIONS
   // the driver declares the options that choose the connection target ("url", "classpath"), so the setters of its
   // other options are not counted as code that chose the connection (qore#8343)
   | DBI_CAP_DESTINATION_OPTIONS
#endif
#ifdef DBI_CAP_SERVER_AUTOCOMMIT
   | DBI_CAP_SERVER_AUTOCOMMIT
#endif
   | DBI_CAP_CHARSET_SUPPORT
   | DBI_CAP_STORED_PROCEDURES
   | DBI_CAP_LOB_SUPPORT
   | DBI_CAP_BIND_BY_VALUE
   | DBI_CAP_HAS_EXECRAW
   | DBI_CAP_TIME_ZONE_SUPPORT
   | DBI_CAP_HAS_NUMBER_SUPPORT
   | DBI_CAP_SERVER_TIME_ZONE
   | DBI_CAP_AUTORECONNECT
   // without the url option, the database name is the JDBC URL, which can hold credentials, so it is masked where
   // Qore shows the connection values of a datasource (qore#7275)
#ifdef QORE_HAVE_DBI_SENSITIVE_DBNAME
   | DBI_CAP_SENSITIVE_DBNAME
#else
   // an older Qore library has no such capability and shows the database name
#endif
;

DBIDriver* DBID_JDBC = nullptr;

//! Returns the masker of the secrets of a connection, if any (qore#7344)
static std::shared_ptr<const JavaExceptionTextMasker> jdbc_masker(const QoreJdbcConnection* conn) {
    return conn ? conn->getMasker() : nullptr;
}

//! Checks that the Program that opened the connection can be used for an operation (qore#7665)
/** The connection keeps the Program that opened it (see QoreJdbcConnection::useProgram()): if that Program has been
    deleted, its jni data is gone and the connection cannot be used for the operation; it is aborted, as a lost
    connection that cannot be re-established is, which closes its JDBC connection and ends its transaction

    @return 0 if the operation can proceed, -1 if an exception was raised; the datasource's connection, its
    statements and \a conn are deleted then
*/
static int jdbc_use_program(Datasource* ds, QoreJdbcConnection* conn, QoreJdbcProgramUse& use,
        ExceptionSink* xsink) {
    if (!conn) {
        return 0;
    }
    try {
        if (conn->useProgram(use)) {
            return 0;
        }
    } catch (std::exception& e) {
        // no C++ exception may reach libqore, which calls the driver; the connection is not aborted
        xsink->raiseException("JDBC-CONNECTION-ERROR", "error taking the Program of the jdbc connection: %s",
            e.what());
        return -1;
    }
    xsink->raiseException("JDBC-CONNECTION-ERROR", "the Program that opened the jdbc connection has been deleted; "
        "the connection cannot be used for this operation and has been aborted");
    // closes the datasource's statements and the connection, which deletes conn: it is not used after this call
    ds->connectionAborted(xsink);
    return -1;
}

//! Checks that the Program that opened the connection of the statement's datasource can be used; see
//! jdbc_use_program()
static int jdbc_stmt_use_program(SQLStatement* stmt, QoreJdbcProgramUse& use, ExceptionSink* xsink) {
    Datasource* ds = stmt->getDatasource();
    return jdbc_use_program(ds, ds->getPrivateData<QoreJdbcConnection>(), use, xsink);
}

static int jdbc_open(Datasource* ds, ExceptionSink* xsink) {
    // no C++ exception may reach libqore, which calls the driver (ex: std::bad_alloc)
    try {
        // the secrets of the connection are masked in the text of the Java exceptions of the operation, also of those
        // converted here (qore#7344); the helper stays in scope while a Java exception is converted below
        std::shared_ptr<QoreJdbcSecretMasker> masker = std::make_shared<QoreJdbcSecretMasker>(ds);
        JavaExceptionMaskHelper mask_helper(masker);
        try {
            std::unique_ptr<QoreJdbcConnection> conn(new QoreJdbcConnection(ds, masker, xsink));
            if (*xsink) {
                return -1;
            }
            ds->setPrivateData(static_cast<void*>(conn.release()));
            return 0;
        } catch (jni::Exception& e) {
            e.convert(xsink);
        }
    } catch (std::exception& e) {
        xsink->raiseException("JDBC-CONNECTION-ERROR", "error opening the jdbc connection: %s", e.what());
    }
    return -1;
}

static int jdbc_close(Datasource* ds) {
    std::unique_ptr<QoreJdbcConnection> conn(ds->getPrivateData<QoreJdbcConnection>());
    // the secrets of the connection are masked in the text of the Java exceptions of the operation (qore#7344)
    JavaExceptionMaskHelper mask_helper(jdbc_masker(conn.get()));
    ExceptionSink xsink;
    // the connection is closed on a cancelled thread too
    QoreCancelDeferralHelper cancel_deferral;
    try {
        Env env;
        conn->close(env);
    } catch (jni::Exception& e) {
        e.convert(&xsink);
    }
    int rc = xsink ? -1 : 0;
    xsink.clear();
    ds->setPrivateData(nullptr);
    return rc;
}

static int jdbc_commit(Datasource* ds, ExceptionSink* xsink) {
    QoreJdbcConnection* conn = ds->getPrivateData<QoreJdbcConnection>();
    // the secrets of the connection are masked in the text of the Java exceptions of the operation (qore#7344)
    JavaExceptionMaskHelper mask_helper(jdbc_masker(conn));
    assert(conn);
    int rc = conn->commit(xsink);
    if (rc) {
        // A failed transaction boundary must never return an indeterminate connection to a pool.
        ds->connectionAborted(xsink);
    }
    return rc;
}

static int jdbc_rollback(Datasource* ds, ExceptionSink* xsink) {
    QoreJdbcConnection* conn = ds->getPrivateData<QoreJdbcConnection>();
    // the secrets of the connection are masked in the text of the Java exceptions of the operation (qore#7344)
    JavaExceptionMaskHelper mask_helper(jdbc_masker(conn));
    assert(conn);
    int rc = conn->rollback(xsink);
    if (rc) {
        // A failed transaction boundary must never return an indeterminate connection to a pool.
        ds->connectionAborted(xsink);
    }
    return rc;
}

static int jdbc_begin_transaction(Datasource* ds, ExceptionSink* xsink) {
    QoreJdbcConnection* conn = ds->getPrivateData<QoreJdbcConnection>();
    // the secrets of the connection are masked in the text of the Java exceptions of the operation (qore#7344)
    JavaExceptionMaskHelper mask_helper(jdbc_masker(conn));
    assert(conn);
    // the operation can use the Program that opened the connection (qore#7665)
    QoreJdbcProgramUse use;
    if (jdbc_use_program(ds, conn, use, xsink)) {
        return -1;
    }
    int rc = conn->beginTransaction(xsink);
    if (rc) {
        ds->connectionAborted(xsink);
    }
    return rc;
}

static QoreValue jdbc_select(Datasource* ds, const QoreString* qstr, const QoreListNode* args, ExceptionSink* xsink) {
    QoreJdbcConnection* conn = ds->getPrivateData<QoreJdbcConnection>();
    // the secrets of the connection are masked in the text of the Java exceptions of the operation (qore#7344)
    JavaExceptionMaskHelper mask_helper(jdbc_masker(conn));
    assert(conn);
    // the operation can use the Program that opened the connection (qore#7665)
    QoreJdbcProgramUse use;
    if (jdbc_use_program(ds, conn, use, xsink)) {
        return QoreValue();
    }
    return conn->select(qstr, args, xsink);
}

#ifdef QORE_JNI_HAVE_COLUMNAR_RESULT_V2
static QoreColumnarResult* jdbc_select_columnar(Datasource* ds, const QoreString* qstr, const QoreListNode* args,
        ExceptionSink* xsink) {
    QoreJdbcConnection* conn = ds->getPrivateData<QoreJdbcConnection>();
    // the secrets of the connection are masked in the text of the Java exceptions of the operation (qore#7344)
    JavaExceptionMaskHelper mask_helper(jdbc_masker(conn));
    assert(conn);
    // the operation can use the Program that opened the connection (qore#7665)
    QoreJdbcProgramUse use;
    if (jdbc_use_program(ds, conn, use, xsink)) {
        return nullptr;
    }
    return conn->selectColumnar(qstr, args, xsink);
}
#endif

static QoreHashNode* jdbc_select_row(Datasource* ds, const QoreString* qstr, const QoreListNode* args,
        ExceptionSink* xsink) {
    QoreJdbcConnection* conn = ds->getPrivateData<QoreJdbcConnection>();
    // the secrets of the connection are masked in the text of the Java exceptions of the operation (qore#7344)
    JavaExceptionMaskHelper mask_helper(jdbc_masker(conn));
    assert(conn);
    // the operation can use the Program that opened the connection (qore#7665)
    QoreJdbcProgramUse use;
    if (jdbc_use_program(ds, conn, use, xsink)) {
        return nullptr;
    }
    return conn->selectRow(qstr, args, xsink);
}

static QoreValue jdbc_select_rows(Datasource* ds, const QoreString* qstr, const QoreListNode* args,
        ExceptionSink* xsink) {
    QoreJdbcConnection* conn = ds->getPrivateData<QoreJdbcConnection>();
    // the secrets of the connection are masked in the text of the Java exceptions of the operation (qore#7344)
    JavaExceptionMaskHelper mask_helper(jdbc_masker(conn));
    assert(conn);
    // the operation can use the Program that opened the connection (qore#7665)
    QoreJdbcProgramUse use;
    if (jdbc_use_program(ds, conn, use, xsink)) {
        return QoreValue();
    }
    return conn->selectRows(qstr, args, xsink);
}

static QoreValue jdbc_exec(Datasource* ds, const QoreString* qstr, const QoreListNode* args, ExceptionSink* xsink) {
    QoreJdbcConnection* conn = ds->getPrivateData<QoreJdbcConnection>();
    // the secrets of the connection are masked in the text of the Java exceptions of the operation (qore#7344)
    JavaExceptionMaskHelper mask_helper(jdbc_masker(conn));
    assert(conn);
    // the operation can use the Program that opened the connection (qore#7665)
    QoreJdbcProgramUse use;
    if (jdbc_use_program(ds, conn, use, xsink)) {
        return QoreValue();
    }
    return conn->exec(qstr, args, xsink);
}

static QoreValue jdbc_exec_raw(Datasource* ds, const QoreString* qstr, ExceptionSink* xsink) {
    QoreJdbcConnection* conn = ds->getPrivateData<QoreJdbcConnection>();
    // the secrets of the connection are masked in the text of the Java exceptions of the operation (qore#7344)
    JavaExceptionMaskHelper mask_helper(jdbc_masker(conn));
    assert(conn);
    // the operation can use the Program that opened the connection (qore#7665)
    QoreJdbcProgramUse use;
    if (jdbc_use_program(ds, conn, use, xsink)) {
        return QoreValue();
    }
    return conn->execRaw(qstr, xsink);
}

static QoreValue jdbc_get_server_version(Datasource* ds, ExceptionSink* xsink) {
    QoreJdbcConnection* conn = ds->getPrivateData<QoreJdbcConnection>();
    // the secrets of the connection are masked in the text of the Java exceptions of the operation (qore#7344)
    JavaExceptionMaskHelper mask_helper(jdbc_masker(conn));
    assert(conn);
    return conn->getServerVersion(xsink);
}

static QoreValue jdbc_get_client_version(const Datasource* ds, ExceptionSink* xsink) {
    QoreJdbcConnection* conn = ds->getPrivateData<QoreJdbcConnection>();
    // the secrets of the connection are masked in the text of the Java exceptions of the operation (qore#7344)
    JavaExceptionMaskHelper mask_helper(jdbc_masker(conn));
    if (!conn) {
        xsink->raiseException("JDBC-CONNECTION-ERROR", "there is no open connection; client info is provided by the "
            "Java jdbc driver used for the DB connection by this Qore driver; please open a connection to the server "
            "before calling this method");
        return QoreValue();
    }
    return conn->getClientVersion(xsink);
}

static QoreStringNode* jdbc_get_driver_real_name(Datasource* ds, ExceptionSink* xsink) {
    QoreJdbcConnection* conn = ds->getPrivateData<QoreJdbcConnection>();
    // the secrets of the connection are masked in the text of the Java exceptions of the operation (qore#7344)
    JavaExceptionMaskHelper mask_helper(jdbc_masker(conn));
    assert(conn);
    return conn->getDriverRealName(xsink);
}

static int jdbc_stmt_prepare(SQLStatement* stmt, const QoreString& str, const QoreListNode* args,
        ExceptionSink* xsink) {
    // the secrets of the connection are masked in the text of the Java exceptions of the operation (qore#7344)
    JavaExceptionMaskHelper mask_helper(jdbc_masker(stmt->getDatasource()->getPrivateData<QoreJdbcConnection>()));
    // the operation can use the Program that opened the connection (qore#7665)
    QoreJdbcProgramUse use;
    if (jdbc_stmt_use_program(stmt, use, xsink)) {
        return -1;
    }
    assert(!stmt->getPrivateData());

    QoreJdbcPreparedStatement* ps = new QoreJdbcPreparedStatement(
        stmt->getDatasource()->getPrivateData<QoreJdbcConnection>());
    stmt->setPrivateData(ps);

    return ps->prepare(str, args, xsink);
}

static int jdbc_stmt_prepare_raw(SQLStatement* stmt, const QoreString& str, ExceptionSink* xsink) {
    // the secrets of the connection are masked in the text of the Java exceptions of the operation (qore#7344)
    JavaExceptionMaskHelper mask_helper(jdbc_masker(stmt->getDatasource()->getPrivateData<QoreJdbcConnection>()));
    // the operation can use the Program that opened the connection (qore#7665)
    QoreJdbcProgramUse use;
    if (jdbc_stmt_use_program(stmt, use, xsink)) {
        return -1;
    }
    assert(!stmt->getPrivateData());

    QoreJdbcPreparedStatement* ps = new QoreJdbcPreparedStatement(
        stmt->getDatasource()->getPrivateData<QoreJdbcConnection>());
    stmt->setPrivateData(ps);

    return ps->prepare(str, nullptr, xsink);
}

static int jdbc_stmt_bind(SQLStatement* stmt, const QoreListNode& args, ExceptionSink* xsink) {
    // the secrets of the connection are masked in the text of the Java exceptions of the operation (qore#7344)
    JavaExceptionMaskHelper mask_helper(jdbc_masker(stmt->getDatasource()->getPrivateData<QoreJdbcConnection>()));
    // the operation can use the Program that opened the connection (qore#7665)
    QoreJdbcProgramUse use;
    if (jdbc_stmt_use_program(stmt, use, xsink)) {
        return -1;
    }
    QoreJdbcPreparedStatement* ps = stmt->getPrivateData<QoreJdbcPreparedStatement>();
    assert(ps);

    return ps->bind(args, xsink);
}

static int jdbc_stmt_bind_placeholders(SQLStatement* stmt, const QoreListNode& args, ExceptionSink* xsink) {
    xsink->raiseException("JDBC-BIND-PLACEHHODERS-ERROR", "binding placeholders is not necessary or supported with "
        "the jdbc driver");
    return -1;
}

static int jdbc_stmt_bind_values(SQLStatement* stmt, const QoreListNode& args, ExceptionSink* xsink) {
    // the secrets of the connection are masked in the text of the Java exceptions of the operation (qore#7344)
    JavaExceptionMaskHelper mask_helper(jdbc_masker(stmt->getDatasource()->getPrivateData<QoreJdbcConnection>()));
    // the operation can use the Program that opened the connection (qore#7665)
    QoreJdbcProgramUse use;
    if (jdbc_stmt_use_program(stmt, use, xsink)) {
        return -1;
    }
    QoreJdbcPreparedStatement* ps = stmt->getPrivateData<QoreJdbcPreparedStatement>();
    assert(ps);

    return ps->bind(args, xsink);
}

static int jdbc_stmt_exec(SQLStatement* stmt, ExceptionSink* xsink) {
    // the secrets of the connection are masked in the text of the Java exceptions of the operation (qore#7344)
    JavaExceptionMaskHelper mask_helper(jdbc_masker(stmt->getDatasource()->getPrivateData<QoreJdbcConnection>()));
    // the operation can use the Program that opened the connection (qore#7665)
    QoreJdbcProgramUse use;
    if (jdbc_stmt_use_program(stmt, use, xsink)) {
        return -1;
    }
    // SQLStatement retains the connection until commit/rollback, but the core does not call
    // the begin callback on this path. Preserve implicit transactions for prepared writes.
    Datasource* ds = stmt->getDatasource();
    if (!ds->getAutoCommit() && jdbc_begin_transaction(ds, xsink)) {
        return -1;
    }
    QoreJdbcPreparedStatement* ps = stmt->getPrivateData<QoreJdbcPreparedStatement>();
    assert(ps);

    return ps->QoreJdbcPreparedStatement::exec(xsink);
}

static int jdbc_stmt_exec_describe(SQLStatement* stmt, ExceptionSink* xsink) {
    JavaExceptionMaskHelper mask_helper(jdbc_masker(stmt->getDatasource()->getPrivateData<QoreJdbcConnection>()));
    QoreJdbcProgramUse use;
    if (jdbc_stmt_use_program(stmt, use, xsink)) {
        return -1;
    }
    return stmt->getPrivateData<QoreJdbcPreparedStatement>()->execDescribe(xsink);
}

static int jdbc_stmt_define(SQLStatement* stmt, ExceptionSink* xsink) {
    // define is a noop in the jdbc driver
    return 0;
}

static int jdbc_stmt_affected_rows(SQLStatement* stmt, ExceptionSink* xsink) {
    QoreJdbcPreparedStatement* ps = stmt->getPrivateData<QoreJdbcPreparedStatement>();
    assert(ps);

    return ps->rowsAffected();
}

static QoreHashNode* jdbc_stmt_get_output(SQLStatement* stmt, ExceptionSink* xsink) {
    // the secrets of the connection are masked in the text of the Java exceptions of the operation (qore#7344)
    JavaExceptionMaskHelper mask_helper(jdbc_masker(stmt->getDatasource()->getPrivateData<QoreJdbcConnection>()));
    // the operation can use the Program that opened the connection (qore#7665)
    QoreJdbcProgramUse use;
    if (jdbc_stmt_use_program(stmt, use, xsink)) {
        return nullptr;
    }
    QoreJdbcPreparedStatement* ps = stmt->getPrivateData<QoreJdbcPreparedStatement>();
    assert(ps);

    return ps->getOutputHash(xsink, false);
}

static QoreHashNode* jdbc_stmt_get_output_rows(SQLStatement* stmt, ExceptionSink* xsink) {
    // the secrets of the connection are masked in the text of the Java exceptions of the operation (qore#7344)
    JavaExceptionMaskHelper mask_helper(jdbc_masker(stmt->getDatasource()->getPrivateData<QoreJdbcConnection>()));
    // the operation can use the Program that opened the connection (qore#7665)
    QoreJdbcProgramUse use;
    if (jdbc_stmt_use_program(stmt, use, xsink)) {
        return nullptr;
    }
    QoreJdbcPreparedStatement* ps = stmt->getPrivateData<QoreJdbcPreparedStatement>();
    assert(ps);

    return ps->getOutputHash(xsink, false);
}

static QoreHashNode* jdbc_stmt_fetch_row(SQLStatement* stmt, ExceptionSink* xsink) {
    // the secrets of the connection are masked in the text of the Java exceptions of the operation (qore#7344)
    JavaExceptionMaskHelper mask_helper(jdbc_masker(stmt->getDatasource()->getPrivateData<QoreJdbcConnection>()));
    // the operation can use the Program that opened the connection (qore#7665)
    QoreJdbcProgramUse use;
    if (jdbc_stmt_use_program(stmt, use, xsink)) {
        return nullptr;
    }
    QoreJdbcPreparedStatement* ps = stmt->getPrivateData<QoreJdbcPreparedStatement>();
    assert(ps);

    return ps->fetchRow(xsink);
}

static QoreListNode* jdbc_stmt_fetch_rows(SQLStatement* stmt, int maxRows, ExceptionSink* xsink) {
    // the secrets of the connection are masked in the text of the Java exceptions of the operation (qore#7344)
    JavaExceptionMaskHelper mask_helper(jdbc_masker(stmt->getDatasource()->getPrivateData<QoreJdbcConnection>()));
    // the operation can use the Program that opened the connection (qore#7665)
    QoreJdbcProgramUse use;
    if (jdbc_stmt_use_program(stmt, use, xsink)) {
        return nullptr;
    }
    QoreJdbcPreparedStatement* ps = stmt->getPrivateData<QoreJdbcPreparedStatement>();
    assert(ps);

    return ps->fetchRows(maxRows, xsink);
}

static QoreHashNode* jdbc_stmt_fetch_columns(SQLStatement* stmt, int maxRows, ExceptionSink* xsink) {
    // the secrets of the connection are masked in the text of the Java exceptions of the operation (qore#7344)
    JavaExceptionMaskHelper mask_helper(jdbc_masker(stmt->getDatasource()->getPrivateData<QoreJdbcConnection>()));
    // the operation can use the Program that opened the connection (qore#7665)
    QoreJdbcProgramUse use;
    if (jdbc_stmt_use_program(stmt, use, xsink)) {
        return nullptr;
    }
    QoreJdbcPreparedStatement* ps = stmt->getPrivateData<QoreJdbcPreparedStatement>();
    assert(ps);

    return ps->fetchColumns(maxRows, xsink);
}

#ifdef QORE_JNI_HAVE_COLUMNAR_RESULT_V2
static QoreColumnarResult* jdbc_stmt_fetch_columnar(SQLStatement* stmt, int maxRows, ExceptionSink* xsink) {
    // the secrets of the connection are masked in the text of the Java exceptions of the operation (qore#7344)
    JavaExceptionMaskHelper mask_helper(jdbc_masker(stmt->getDatasource()->getPrivateData<QoreJdbcConnection>()));
    // the operation can use the Program that opened the connection (qore#7665)
    QoreJdbcProgramUse use;
    if (jdbc_stmt_use_program(stmt, use, xsink)) {
        return nullptr;
    }
    QoreJdbcPreparedStatement* ps = stmt->getPrivateData<QoreJdbcPreparedStatement>();
    assert(ps);

    return ps->fetchColumnar(maxRows, xsink);
}
#endif

static QoreHashNode* jdbc_stmt_describe(SQLStatement* stmt, ExceptionSink* xsink) {
    // the secrets of the connection are masked in the text of the Java exceptions of the operation (qore#7344)
    JavaExceptionMaskHelper mask_helper(jdbc_masker(stmt->getDatasource()->getPrivateData<QoreJdbcConnection>()));
    // the operation can use the Program that opened the connection (qore#7665)
    QoreJdbcProgramUse use;
    if (jdbc_stmt_use_program(stmt, use, xsink)) {
        return nullptr;
    }
    QoreJdbcPreparedStatement* ps = stmt->getPrivateData<QoreJdbcPreparedStatement>();
    assert(ps);

    return ps->describe(xsink);
}

static bool jdbc_stmt_next(SQLStatement* stmt, ExceptionSink* xsink) {
    // the secrets of the connection are masked in the text of the Java exceptions of the operation (qore#7344)
    JavaExceptionMaskHelper mask_helper(jdbc_masker(stmt->getDatasource()->getPrivateData<QoreJdbcConnection>()));
    // the operation can use the Program that opened the connection (qore#7665)
    QoreJdbcProgramUse use;
    if (jdbc_stmt_use_program(stmt, use, xsink)) {
        return false;
    }
    QoreJdbcPreparedStatement* ps = stmt->getPrivateData<QoreJdbcPreparedStatement>();
    assert(ps);

    return ps->QoreJdbcPreparedStatement::next(xsink);
}

static int jdbc_stmt_free(SQLStatement* stmt, ExceptionSink* xsink) {
    // the secrets of the connection are masked in the text of the Java exceptions of the operation (qore#7344)
    JavaExceptionMaskHelper mask_helper(jdbc_masker(stmt->getDatasource()->getPrivateData<QoreJdbcConnection>()));
    QoreJdbcPreparedStatement* ps = stmt->getPrivateData<QoreJdbcPreparedStatement>();
    assert(ps);

    // Free all handles without closing the statement or freeing private data; the statement is prepared again on
    // the new connection when it is next executed
    return ps->clear(xsink);
}

static int jdbc_stmt_close(SQLStatement* stmt, ExceptionSink* xsink) {
    // the secrets of the connection are masked in the text of the Java exceptions of the operation (qore#7344)
    JavaExceptionMaskHelper mask_helper(jdbc_masker(stmt->getDatasource()->getPrivateData<QoreJdbcConnection>()));
    QoreJdbcPreparedStatement* ps = stmt->getPrivateData<QoreJdbcPreparedStatement>();
    assert(ps);

    // the handles are closed and the bind arguments are released into the sink of this call, not of the call that
    // prepared the statement, which can be gone (qore#6807); the statement is closed on a cancelled thread too; the
    // private data is cleared first, so a destructor run by the release that closes the statement again finds it
    // closed
    stmt->setPrivateData(nullptr);
    ps->release(xsink);
    delete ps;
    return *xsink ? -1 : 0;
}

static int jdbc_opt_set(Datasource* ds, const char* opt, const QoreValue val, ExceptionSink* xsink) {
    QoreJdbcConnection* conn = ds->getPrivateData<QoreJdbcConnection>();
    // the secrets of the connection are masked in the text of the Java exceptions of the operation (qore#7344)
    JavaExceptionMaskHelper mask_helper(jdbc_masker(conn));
    assert(conn);
    // the classpath option uses the Program that opened the connection (qore#7665)
    QoreJdbcProgramUse use;
    if (!strcasecmp(opt, JDBC_OPT_CLASSPATH) && jdbc_use_program(ds, conn, use, xsink)) {
        return -1;
    }
    return conn->setOption(opt, val, xsink);
}

static QoreValue jdbc_opt_get(const Datasource* ds, const char* opt) {
    QoreJdbcConnection* conn = ds->getPrivateData<QoreJdbcConnection>();
    // the secrets of the connection are masked in the text of the Java exceptions of the operation (qore#7344)
    JavaExceptionMaskHelper mask_helper(jdbc_masker(conn));
    return conn ? conn->getOption(opt) : QoreValue();
}

void setup_jdbc_driver() {
    qore_dbi_method_list methods;
    methods.add(QDBI_METHOD_OPEN, jdbc_open);
    methods.add(QDBI_METHOD_CLOSE, jdbc_close);
    methods.add(QDBI_METHOD_COMMIT, jdbc_commit);
    methods.add(QDBI_METHOD_ROLLBACK, jdbc_rollback);
    methods.add(QDBI_METHOD_BEGIN_TRANSACTION, jdbc_begin_transaction);
    methods.add(QDBI_METHOD_SELECT, jdbc_select);
#ifdef QORE_JNI_HAVE_COLUMNAR_RESULT_V2
    methods.add(QDBI_METHOD_SELECT_COLUMNAR, jdbc_select_columnar);
#endif
    methods.add(QDBI_METHOD_SELECT_ROWS, jdbc_select_rows);
    methods.add(QDBI_METHOD_SELECT_ROW, jdbc_select_row);
    methods.add(QDBI_METHOD_EXEC, jdbc_exec);
    methods.add(QDBI_METHOD_EXECRAW, jdbc_exec_raw);
    methods.add(QDBI_METHOD_GET_SERVER_VERSION, jdbc_get_server_version);
    methods.add(QDBI_METHOD_GET_CLIENT_VERSION, jdbc_get_client_version);
    methods.add(QDBI_METHOD_GET_DRIVER_REAL_NAME, jdbc_get_driver_real_name);

    methods.add(QDBI_METHOD_STMT_PREPARE, jdbc_stmt_prepare);
    methods.add(QDBI_METHOD_STMT_PREPARE_RAW, jdbc_stmt_prepare_raw);
    methods.add(QDBI_METHOD_STMT_BIND, jdbc_stmt_bind);
    methods.add(QDBI_METHOD_STMT_BIND_PLACEHOLDERS, jdbc_stmt_bind_placeholders);
    methods.add(QDBI_METHOD_STMT_BIND_VALUES, jdbc_stmt_bind_values);
    methods.add(QDBI_METHOD_STMT_EXEC_DESCRIBE, jdbc_stmt_exec_describe);
    methods.add(QDBI_METHOD_STMT_EXEC, jdbc_stmt_exec);
    methods.add(QDBI_METHOD_STMT_DEFINE, jdbc_stmt_define);
    methods.add(QDBI_METHOD_STMT_FETCH_ROW, jdbc_stmt_fetch_row);
    methods.add(QDBI_METHOD_STMT_FETCH_ROWS, jdbc_stmt_fetch_rows);
    methods.add(QDBI_METHOD_STMT_FETCH_COLUMNS, jdbc_stmt_fetch_columns);
#ifdef QORE_JNI_HAVE_COLUMNAR_RESULT_V2
    methods.add(QDBI_METHOD_STMT_FETCH_COLUMNAR, jdbc_stmt_fetch_columnar);
#endif
    methods.add(QDBI_METHOD_STMT_DESCRIBE, jdbc_stmt_describe);
    methods.add(QDBI_METHOD_STMT_NEXT, jdbc_stmt_next);
    methods.add(QDBI_METHOD_STMT_FREE, jdbc_stmt_free);
    methods.add(QDBI_METHOD_STMT_CLOSE, jdbc_stmt_close);
    methods.add(QDBI_METHOD_STMT_AFFECTED_ROWS, jdbc_stmt_affected_rows);
    methods.add(QDBI_METHOD_STMT_GET_OUTPUT, jdbc_stmt_get_output);
    methods.add(QDBI_METHOD_STMT_GET_OUTPUT_ROWS, jdbc_stmt_get_output_rows);

    methods.add(QDBI_METHOD_OPT_SET, jdbc_opt_set);
    methods.add(QDBI_METHOD_OPT_GET, jdbc_opt_get);

    // the options that are not sensitive are registered with option flags, so that their values can be shown where
    // Qore shows the options of a datasource; an option registered without flags counts as undeclared, and its value
    // is masked (qore#7070)
    auto register_plain_option = [&methods](const char* name, const char* desc, const QoreTypeInfo* type = nullptr) {
#ifdef QORE_HAVE_DBI_SENSITIVE_OPTIONS
        methods.registerOption(name, desc, type, 0);
#else
        methods.registerOption(name, desc, type);
#endif
    };

    register_plain_option(DBI_OPT_NUMBER_OPT, "when set, numeric/decimal values are returned as integers if "
        "possible, otherwise as arbitrary-precision number values; the argument is ignored; setting this option "
        "turns it on and turns off 'string-numbers' and 'numeric-numbers'");
    register_plain_option(DBI_OPT_NUMBER_STRING, "when set, numeric/decimal values are returned as strings for "
        "backwards-compatibility; the argument is ignored; setting this option turns it on and turns off "
        "'optimal-numbers' and 'numeric-numbers'");
    register_plain_option(DBI_OPT_NUMBER_NUMERIC, "when set, numeric/decimal values are returned as "
        "arbitrary-precision number values; the argument is ignored; setting this option turns it on and turns off "
        "'string-numbers' and 'optimal-numbers'");
    // the classpath chooses the driver code that is loaded (from files or URLs), so its setter counts as code that
    // chose the connection, as the URL's does (qore#8343)
#ifdef QORE_HAVE_DBI_DESTINATION_OPTIONS
    methods.registerOption(JDBC_OPT_CLASSPATH, "set the classpath before loading the driver", stringTypeInfo,
        QDBI_OPT_DESTINATION);
#else
    register_plain_option(JDBC_OPT_CLASSPATH, "set the classpath before loading the driver", stringTypeInfo);
#endif
    // a JDBC URL can hold credentials (ex: user and password properties, keystore and truststore passwords, or
    // tokens, as for Firebird's Jaybird driver), so its value is masked where Qore shows the options of a datasource
    // (qore#7070)
    // it also chooses the connection target, so its setter counts as code that chose the connection in the sandbox
    // checks of the Qore library (qore#8343)
#if defined(QORE_HAVE_DBI_SENSITIVE_OPTIONS) && defined(QORE_HAVE_DBI_DESTINATION_OPTIONS)
    methods.registerOption(JDBC_OPT_URL, "override the database string with the jdbc driver URL; it can hold "
        "credentials and is sensitive", stringTypeInfo, QDBI_OPT_SENSITIVE | QDBI_OPT_DESTINATION);
#elif defined(QORE_HAVE_DBI_SENSITIVE_OPTIONS)
    methods.registerOption(JDBC_OPT_URL, "override the database string with the jdbc driver URL; it can hold "
        "credentials and is sensitive", stringTypeInfo, QDBI_OPT_SENSITIVE);
#else
    methods.registerOption(JDBC_OPT_URL, "override the database string with the jdbc driver URL; it can hold "
        "credentials and is sensitive", stringTypeInfo);
#endif
    register_plain_option(JDBC_OPT_LOB_MAX_SIZE, "the most bytes or characters read from a large object whose "
        "length the driver does not give (default: 2 GiB); a larger one raises JDBC-LOB-SIZE-ERROR", bigIntTypeInfo);
    // whoever sets it decides which login the connection has, so the setter counts as code that chose the connection
    {
        constexpr const char* desc = "when True, a connection uses only the values given in the datasource, and none "
            "that a JDBC driver takes from the process, such as the password file or the name of the system user, and "
            "only an allow-listed client/server driver and URL (default: False; always the case for a connection that "
            "sandboxed code chose)";
#ifdef QORE_HAVE_DBI_DESTINATION_OPTIONS
        methods.registerOption(JDBC_OPT_NO_PROCESS_DEFAULTS, desc, boolTypeInfo, QDBI_OPT_DESTINATION);
#else
        register_plain_option(JDBC_OPT_NO_PROCESS_DEFAULTS, desc, boolTypeInfo);
#endif
    }

    DBID_JDBC = DBI.registerDriver("jdbc", methods, jdbc_caps);
}
}

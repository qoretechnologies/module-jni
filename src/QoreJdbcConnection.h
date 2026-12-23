/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreJdbcConnection.h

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

#ifndef _QORE_JNI_QOREJDBCCONNECTION_H

#define _QORE_JNI_QOREJDBCCONNECTION_H

#include <qore/Qore.h>
#ifdef QORE_JNI_HAVE_COLUMNAR_RESULT_V2
#include <qore/QoreColumnarResult.h>
#endif

#include "GlobalReference.h"
#include "QoreJniClassMap.h"
#include "JavaToQore.h"
#include "QoreJdbcDriver.h"
#include "defs.h"

#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace jni {

#if 0
//! Known DB types
enum DbType {
    DBT_UNKNOWN = 0,
    DBT_ORACLE,
};
#endif

//! The secrets of a jdbc connection, which are masked in the text of the Java exceptions of its operations (qore#7344)
/** The connection shares it with the JavaExceptionMaskHelper of each operation, as the connection can be deleted
    during an operation (ex: closed by a callback)
*/
class QoreJdbcSecretMasker : public JavaExceptionTextMasker {
public:
    DLLLOCAL QoreJdbcSecretMasker(const Datasource* ds) : ds(ds) {
    }

    //! Masks the secrets of the connection in the text of a Java exception
    /** Replaces the URL of the connection (the \c url option or the database name, and the URLs that the connection
        used, with and without the \c jdbc: prefix) with its \c jdbc:<subprotocol>: prefix followed by \c "****", and
        the password of the datasource and the credentials in the URL (the password of its user info, an Oracle-style
        \c user/password\@ and the values of its password, secret, token and key properties, also percent- and
        form-decoded) with \c "****"; ASCII letters are matched in any case, and a secret of less than 6 bytes only
        where it is not next to an ASCII letter or digit

        @return true if a secret was replaced
    */
    DLLLOCAL bool maskText(QoreString& text) const override;

    //! Records a URL that the connection connects with (in UTF-8), which is masked from then on
    /** the URLs that the connection used are kept, as a Java connection opened with one stays open when the \c url
        option is changed; at most the last 16 are kept
    */
    DLLLOCAL void addUsedUrl(const std::string& used);

    //! the \c url option of the connection, in UTF-8
    std::string url;

private:
    //! the datasource of the connection, which gives the database name and the password
    const Datasource* ds;

    //! the URLs that the connection connected with, in UTF-8
    std::vector<std::string> used_urls;
};

//! Whether a Program that opened jdbc connections has been deleted, and the operations that use it (qore#7665)
/** One state is shared by the connections of a Program; it is registered by the id of the Program, which is never
    reused.  An operation of a connection that uses the Program or its jni data, made by a thread that does not run in
    the Program, holds a use of the state for the operation (acquire()); the module's Program cleanup callback marks
    the state deleted, and waits for the uses held by other threads, before the teardown of the Program destroys its
    jni data (see programDeleted()).  The deleted state stays registered until the Program's jni data is destroyed, so
    that a connection opened by the Program after its cleanup callback (ex: by its own destructors) is refused as
    well.  The operations do not enter the Program, so they run in the context of their caller (ex: its time zone).
*/
class QoreJdbcProgramState {
public:
    //! Returns the state of the Program, which is created and registered if it has none
    /** Called when the Program has jni data, which unregisters the state when it is destroyed (see
        programDataDestroyed())
    */
    DLLLOCAL static std::shared_ptr<QoreJdbcProgramState> get(QoreProgram* pgm);

    //! Marks the state of the Program deleted and waits for the uses held by other threads
    /** Called by the module's Program cleanup callback, before the Program's jni data is destroyed; a Program with jni
        data and no state gets a deleted state
    */
    DLLLOCAL static void programDeleted(QoreProgram* pgm);

    //! Marks the state of the Program, whose jni data is destroyed, deleted, and then unregisters it
    /** Waits for the uses held by other threads, as programDeleted() does: a connection that the Program opened after
        its cleanup callback (by its own destructors) uses a state that the callback did not mark; the state stays
        registered while the uses are waited for, so that a connection opened meanwhile gets the deleted state
    */
    DLLLOCAL static void programDataDestroyed(const QoreProgram* pgm) noexcept;

    //! Releases \a state, and unregisters it if no other connection holds it and the Program has no jni data
    /** Called when a connection could not get the Program's jni data, which would unregister the state
    */
    DLLLOCAL static void discardUnused(const QoreProgram* pgm, std::shared_ptr<QoreJdbcProgramState>& state);

    //! Takes a use of the state for an operation of the calling thread; returns false if the Program has been deleted
    /** Known limitation: a use held by the thread that deletes the Program is not waited for, as that would never end.
        If an operation's own thread deletes the Program while the operation runs (ex: a Java callback into %Qore
        releases the Program's last reference), the operation can use the Program's jni data after it has been
        destroyed; no such case is known in the module's own code

        @throw std::bad_alloc if the use cannot be recorded
    */
    DLLLOCAL bool acquire();

    //! Releases a use taken with acquire() by the calling thread
    DLLLOCAL void release();

private:
    std::mutex m;
    std::condition_variable cv;
    //! true once the Program's cleanup callback, or the destruction of its jni data, has run
    bool deleted = false;
    //! the uses held, by thread
    std::map<int, unsigned> users;

    //! Marks the state deleted and waits for the uses held by other threads
    DLLLOCAL void markDeleted();

    //! The part of programDataDestroyed() that can throw
    DLLLOCAL static void programDataDestroyedIntern(const QoreProgram* pgm);
};

//! A use of the state of a Program for an operation; see QoreJdbcProgramState::acquire()
class QoreJdbcProgramUse {
public:
    DLLLOCAL QoreJdbcProgramUse() = default;

    DLLLOCAL ~QoreJdbcProgramUse() {
        reset();
    }

    //! Releases the use, if any
    DLLLOCAL void reset() {
        if (state) {
            state->release();
            state.reset();
        }
    }

    QoreJdbcProgramUse(const QoreJdbcProgramUse&) = delete;
    QoreJdbcProgramUse& operator=(const QoreJdbcProgramUse&) = delete;

    //! Takes a use of the state; returns false if the Program has been deleted
    DLLLOCAL bool acquire(const std::shared_ptr<QoreJdbcProgramState>& s) {
        assert(!state);
        if (!s->acquire()) {
            return false;
        }
        state = s;
        return true;
    }

private:
    std::shared_ptr<QoreJdbcProgramState> state;
};

//! A dependency reference to the Program that opens a jdbc connection (qore#7665)
/** The reference keeps the Program allocated, so that its address cannot name another Program, but it does not keep
    the Program from being deleted: a datasource that its own Program holds (ex: in a global variable) would otherwise
    keep that Program alive through its connection.  Whether the Program has been deleted is checked before each
    operation that uses it; see QoreJdbcConnection::useProgram().
*/
class QoreJdbcProgramRef {
public:
    //! Takes a dependency reference to the Program of the calling code
    DLLLOCAL QoreJdbcProgramRef() : pgm(qore_get_call_program_context()) {
        if (pgm) {
            pgm->depRef();
        }
    }

    //! Releases the dependency reference
    DLLLOCAL ~QoreJdbcProgramRef() {
        if (pgm) {
            pgm->depDeref();
        }
    }

    QoreJdbcProgramRef(const QoreJdbcProgramRef&) = delete;
    QoreJdbcProgramRef& operator=(const QoreJdbcProgramRef&) = delete;

    //! Returns the Program
    DLLLOCAL QoreProgram* get() const {
        return pgm;
    }

private:
    QoreProgram* pgm;
};

class QoreJdbcConnection {
public:
    //! Opens the connection
    /** @param d the datasource
        @param masker the masker of the secrets of the connection, which the caller can share to mask the text of the
        Java exceptions that it converts (qore#7344)
        @param xsink exception sink
    */
    DLLLOCAL QoreJdbcConnection(Datasource* d, std::shared_ptr<QoreJdbcSecretMasker> masker, ExceptionSink* xsink);
    DLLLOCAL ~QoreJdbcConnection();

    //! Returns the masker of the secrets of the connection (qore#7344)
    DLLLOCAL std::shared_ptr<const JavaExceptionTextMasker> getMasker() const {
        return masker;
    }

    DLLLOCAL int reconnect(Env& env, ExceptionSink* xsink);

    DLLLOCAL jobject getConnectionObject() const {
        assert(connection);
        return connection;
    }

    //! Returns true if the JDBC connection is in a transaction (auto-commit disabled)
    DLLLOCAL bool inTransaction() const {
        return transaction;
    }

    //! Returns true if an error raised by a call on the connection means that the connection to the server was lost
    /** @param env the JNI environment
        @param error the Java exception raised by the call; no Java exception may be pending
        @param check_xsink receives the error of the validity check if the check itself fails; the caller raises it
        after \a error

        @return true if \a error is an \c SQLException and the connection is no longer valid
        (\c Connection.isValid() with a 1 second timeout); false if the validity check itself fails, as the connection
        is then not known to be lost
    */
    DLLLOCAL bool isConnectionLost(Env& env, jthrowable error, ExceptionSink* check_xsink);

    //! Set an option for the connection.
    /** @param opt option name
        @param val option value to use
        @param xsink exception sink

        @return 0 for OK, -1 for error
    */
    DLLLOCAL int setOption(const char* opt, const QoreValue val, ExceptionSink* xsink);

    //! Get the current value of an option of the connection.
    /** @param opt option name

        @return option's value
    */
    DLLLOCAL QoreValue getOption(const char* opt);

    //! Closes the JDBC connection, if there is one
    /** The JDBC API does not define what Connection.close() does with an open transaction, and some drivers commit it,
        so the work of a transaction is discarded before the connection is closed: it is rolled back or, if that
        fails, the session is aborted.  Errors of these calls are ignored: the caller raises the error that made it
        close the connection.  A pending thread cancellation is deferred.

        @param env the JNI environment
        @param lost the connection was found lost: it is aborted first, as a request to the server could wait for an
        answer that never comes, and rolled back only if it cannot be aborted or is not closed afterwards
    */
    DLLLOCAL int close(Env& env, bool lost = false);

    //! Start a JDBC transaction; ordinary reads outside a transaction use auto-commit.
    /** If the connection is found lost when the transaction is started, it is re-established and the transaction is
        started on the new connection; see the implementation for the rule.
    */
    DLLLOCAL int beginTransaction(ExceptionSink* xsink);

    DLLLOCAL int commit(ExceptionSink* xsink);
    DLLLOCAL int rollback(ExceptionSink* xsink);

    DLLLOCAL QoreValue getServerVersion(ExceptionSink* xsink);
    DLLLOCAL QoreValue getClientVersion(ExceptionSink* xsink);
    DLLLOCAL QoreStringNode* getDriverRealName(ExceptionSink* xsink);

    //! Execute a Qore-style SQL statement and return all its results
    /** @param qstr Qore-style SQL statement
        @param args SQL parameters
        @param xsink exception sink

        @return the results; see QoreJdbcStatement::getResults()
    */
    DLLLOCAL QoreValue select(const QoreString* qstr, const QoreListNode* args, ExceptionSink* xsink);

#ifdef QORE_JNI_HAVE_COLUMNAR_RESULT_V2
    //! Select multiple rows from the database as a columnar result.
    /** @param qstr Qore-style SQL statement
        @param args SQL parameters
        @param xsink exception sink

        @return columnar result of the only result set; update counts are skipped
    */
    DLLLOCAL QoreColumnarResult* selectColumnar(const QoreString* qstr, const QoreListNode* args,
        ExceptionSink* xsink);
#endif

    //! Select multiple rows from the database.
    /** @param qstr Qore-style SQL statement
        @param args SQL parameters
        @param xsink exception sink

        @return a list of row hashes of the only result set; update counts are skipped
    */
    DLLLOCAL QoreListNode* selectRows(const QoreString* qstr, const QoreListNode* args, ExceptionSink* xsink);

    //! Select one row from the database.
    /** @param qstr Qore-style SQL statement
        @param args SQL parameters
        @param xsink exception sink

        @return the only row hash of the only result set; update counts are skipped
    */
    DLLLOCAL QoreHashNode* selectRow(const QoreString* qstr, const QoreListNode* args, ExceptionSink* xsink);

    //! Execute a Qore-style SQL statement with arguments.
    /** @param qstr Qore-style SQL statement
        @param args SQL parameters
        @param xsink exception sink

        @return the results; see QoreJdbcStatement::getResults()
    */
    DLLLOCAL QoreValue exec(const QoreString* qstr, const QoreListNode* args, ExceptionSink* xsink);

    //! Execute a raw SQL statement.
    /** @param qstr SQL statement
        @param xsink exception sink

        @return the results; see QoreJdbcStatement::getResults()
    */
    DLLLOCAL QoreValue execRaw(const QoreString* qstr, ExceptionSink* xsink);

    //! Returns the Program that opened the connection
    /** Its jni data, and the Program itself, may be used only in an operation for which useProgram() succeeded
    */
    DLLLOCAL QoreProgram* getProgram() const {
        return pgm.get();
    }

    //! Checks that the Program that opened the connection can be used for an operation (qore#7665)
    /** If the thread runs in the Program, the Program's teardown waits for it before it destroys the Program's jni
        data; otherwise a use of the Program's state is taken for the operation, which the teardown waits for (see
        QoreJdbcProgramState).  The Program is not entered.

        @param use the use, which the caller keeps for the operation

        @return true if the operation can use the Program and its jni data, false if the Program has been deleted
    */
    DLLLOCAL bool useProgram(QoreJdbcProgramUse& use) const;

    DLLLOCAL Datasource* getDatasource() {
        return ds;
    }

    DLLLOCAL const Datasource* getDatasource() const {
        return ds;
    }

    DLLLOCAL JniExternalProgramData* getQoreJniContext() const {
        return jpc;
    }

    //! Returns the most bytes or characters read from a large object of an unknown length
    DLLLOCAL int64 getLobMaxSize() const {
        return lob_max_size;
    }

    DLLLOCAL NumericOption getNumericOption() const {
        return numeric;
    }

#if 0
    DLLLOCAL DbType getDbType() const {
        return dbtype;
    }

    DLLLOCAL bool areArraysSupported(Env& env);

    DLLLOCAL jmethodID getOracleCreateArrayOfMethod() const {
        assert(dbtype == DBT_ORACLE);
        assert(methodOracleConnectionCreateOracleArray);
        return methodOracleConnectionCreateOracleArray;
    }
#endif

private:
    //! Qore Program context
    /** The Program context of the code that opens the connection, which is the library's Program when library code
        opens it: the connection belongs to its datasource, which can outlive the code that opened it and serve other
        code, so it is not placed in the Program of the code that library code serves (qore#7394).  The connection
        holds a dependency reference to it (qore#7665): an operation that uses it, or its jni data, checks that it can
        first (see useProgram())
    */
    QoreJdbcProgramRef pgm;
    //! the state of \a pgm (qore#7665); none in a child process created with fork()
    std::shared_ptr<QoreJdbcProgramState> pgm_state;
    //! JNI program context: the jni data of \a pgm, which its teardown destroys
    JniExternalProgramData* jpc = nullptr;

    //! Qore datasource.
    Datasource* ds = nullptr;

    //! Connection object
    GlobalReference<jobject> connection;

    //! Discards the work of the open transaction of a connection that is about to be closed; see close()
    DLLLOCAL static void discardTransaction(Env& env, jobject closing, bool lost);

    //! JDBC transaction mode; preserved when reconnecting before the first statement.
    bool transaction = false;

    DLLLOCAL int endTransaction(bool commit, ExceptionSink* xsink);

    //! Replaces a connection lost when the transaction was started with a new connection in the transaction
    /** @param env the JNI environment; no Java exception may be pending
        @param xsink exception sink for the errors of releasing the lost connection and of the reconnection

        @return 0 if the new connection is in the transaction, -1 if an error was raised in \a xsink
    */
    DLLLOCAL int reconnectInTransaction(Env& env, ExceptionSink* xsink);

    //! Classpath value
    std::string classpath;

    //! Overridden db URL value
    std::string db;

    //! The masker of the secrets of the connection (qore#7344)
    std::shared_ptr<QoreJdbcSecretMasker> masker;

    //! Option for numeric values
    NumericOption numeric = ENO_OPTIMAL;

    //! the most bytes or characters read from a large object of an unknown length
    int64 lob_max_size = JDBC_LOB_MAX_SIZE_DEFAULT;
    //! the "no-process-defaults" option: every connection is made as one that sandboxed code chose
    bool no_process_defaults = false;

#if 0
    //! DB type
    DbType dbtype = DBT_UNKNOWN;

    //! Array support types
    enum DriverArraySupport {
        DAS_UNKNOWN = 0,
        DAS_SUPPORTED,
        DAS_NOT_SUPPORTED,
    };

    //! JDBC driver array support
    DriverArraySupport array_support = DAS_UNKNOWN;

    //! Array OracleConnection.createOracleArray(String, Object[]) method ID
    jmethodID methodOracleConnectionCreateOracleArray = 0;

    //! Mutex for atomic operations
    QoreThreadLock m;
#endif

    DLLLOCAL int connect(Env& env, ExceptionSink* xsink);

    //! Raises NETWORK-ACCESS-DENIED and returns -1 if a sandbox policy governs the calling code (qore#5747)
    DLLLOCAL static int checkSandbox(ExceptionSink* xsink);

    //! Raises JNI-SANDBOX-ERROR and returns -1 if code that may not choose a JDBC destination chose this connection
    /** Judges the code that set the values that choose the destination (the \c url option and, with a %Qore library
        that records them, the database name and the other connection values and the creators of the datasource), not
        the code that opens the connection; called by connect() for every connection

        @param restricted set to true if code that chose the connection has a parse option of
        JDBC_RESTRICTING_OPTIONS, which limits the connection to the allow-listed drivers and URLs (qore#7867)
        @param own_values set to true if sandboxed code chose the connection, or code acting for it: the connection
        has only its own values and none that the driver takes from the process
        @param xsink exception sink
    */
    DLLLOCAL int checkChoosers(bool& restricted, bool& own_values, ExceptionSink* xsink);

    //! Parse options passed through the Datasource
    /** @param xsink exception sink

        @return 0 for OK, -1 for error
     */
    DLLLOCAL int parseOptions(ExceptionSink* xsink);

    QoreJdbcConnection(const QoreJdbcConnection&) = delete;
    QoreJdbcConnection& operator=(const QoreJdbcConnection&) = delete;
};

}

#endif

/* -*- indent-tabs-mode: nil -*- */
/*
    QoreJdbcStatement.cpp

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

#include "QoreJdbcStatement.h"
#include "Globals.h"
#include "QoreToJava.h"
#include "JavaToQore.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <set>

namespace jni {

QoreJdbcColumn::QoreJdbcColumn(std::string&& name, std::string&& qname, jint ctype,
        std::string&& native_type, jint precision, jint scale, bool nullable, std::string&& class_name)
        : name(std::move(name)), qname(std::move(qname)), strip(ctype == Globals::typeChar), ctype(ctype),
        native_type(std::move(native_type)), precision(precision), scale(scale), nullable(nullable),
        class_name(std::move(class_name)) {
    // the vendor classes of Oracle's date and time types and row ids, which getObject() returns
    const std::string& cn = this->class_name;
    std::string nt = this->native_type;
    for (char& c : nt) {
        c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    }
    if (cn == "oracle.sql.TIMESTAMPLTZ") {
        fetch = Fetch::Timestamp;
    } else if (cn == "oracle.sql.TIMESTAMP" || cn == "oracle.sql.DATE") {
        fetch = Fetch::LocalDateTime;
    } else if (cn == "oracle.sql.TIMESTAMPTZ") {
        fetch = Fetch::OffsetDateTime;
    } else if (ctype == Globals::typeRowId || cn == "oracle.sql.ROWID") {
        fetch = Fetch::String;
    } else if (ctype == Globals::typeBlob) {
        fetch = Fetch::Blob;
    } else if (ctype == Globals::typeClob || ctype == Globals::typeNClob) {
        fetch = Fetch::Clob;
    } else if ((ctype == Globals::typeTimeWithTimezone || nt == "timetz" || nt == "time with time zone")
            && cn.compare(0, 10, "java.time.")) {
        fetch = Fetch::OffsetTime;
    } else if (ctype == Globals::typeTime && cn.compare(0, 10, "java.time.")) {
        // java.sql.Time has no fraction of a second
        fetch = Fetch::LocalTime;
    }
}

// the java.util.Date values of pgjdbc for 'infinity' and '-infinity' (PGStatement.DATE_POSITIVE_INFINITY and
// DATE_NEGATIVE_INFINITY)
static constexpr int64 JDBC_PG_DATE_POSITIVE_INFINITY = 9223372036825200000LL;
static constexpr int64 JDBC_PG_DATE_NEGATIVE_INFINITY = -9223372036832400000LL;

// the dates that the pgsql driver returns for 'infinity' and '-infinity': the largest and the smallest number of
// microseconds since 2000-01-01, which are outside PostgreSQL's range of dates, so no value equals them
static DateTimeNode* jdbc_pg_infinity(bool positive, const QoreJdbcColumn& col) {
    // the seconds from 1970-01-01 to 2000-01-01
    static constexpr int64 pg_epoch_offset = 946684800LL;
    if (col.ctype == Globals::typeDate) {
        int64 days = positive ? std::numeric_limits<int32_t>::max() : std::numeric_limits<int32_t>::min();
        return new DateTimeNode((days + 10957) * 86400);
    }
    int64 val = positive ? std::numeric_limits<int64>::max() : std::numeric_limits<int64>::min();
    int64 secs = val / 1000000 + pg_epoch_offset;
    int us = static_cast<int>(val % 1000000);
    std::string nt = col.native_type;
    for (char& c : nt) {
        c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    }
    // a timestamp with a time zone is a point in time; one without is the local time
    if (col.ctype == Globals::typeTimestampWithTimezone || nt == "timestamptz") {
        return DateTimeNode::makeAbsolute(currentTZ(), secs, us);
    }
    return DateTimeNode::makeAbsoluteLocal(currentTZ(), secs, us);
}

// the date of a java.sql.Timestamp from the time since the epoch: its local time (toString()) is ambiguous in the
// hour that is repeated when daylight saving time ends
static QoreValue jdbc_timestamp_to_qore(Env& env, jobject ts) {
    int64 ms = env.callLongMethod(ts, Globals::methodUtilDateGetTime, nullptr);
    int nanos = env.callIntMethod(ts, Globals::methodTimestampGetNanos, nullptr);
    // getTime() has the milliseconds of getNanos(): the seconds are rounded down
    int64 secs = ms / 1000;
    if (ms % 1000 < 0) {
        --secs;
    }
    return DateTimeNode::makeAbsolute(currentTZ(), secs, nanos / 1000);
}

// the SQLState classes and codes of errors that are raised by getObject(int, Class) rather than taken for a
// conversion that the driver does not make: a connection (08), a transaction rollback (40), an intervention (57,
// ex: a cancelled statement), a timeout (HYT00) and a cancellation (HY008)
static bool jdbc_is_connection_state(const char* state) {
    return !strncmp(state, "08", 2) || !strncmp(state, "40", 2) || !strncmp(state, "57", 2)
        || !strcmp(state, "HYT00") || !strcmp(state, "HY008");
}

// returns true if a Java exception of getObject(int, Class) is to be raised: a connection, transaction, timeout or
// cancellation error; any other error (ex: SQLFeatureNotSupportedException, AbstractMethodError, a type mismatch,
// or a driver's message in any language) means that the driver does not read the column as the class
static bool jdbc_is_raised_error_intern(Env& env, jthrowable t) {
    if (env.isInstanceOf(t, Globals::classSQLRecoverableException)
            || env.isInstanceOf(t, Globals::classSQLNonTransientConnectionException)
            || env.isInstanceOf(t, Globals::classSQLTransientConnectionException)
            || env.isInstanceOf(t, Globals::classSQLTimeoutException)) {
        return true;
    }
    if (!env.isInstanceOf(t, Globals::classSQLException)) {
        return false;
    }
    LocalReference<jstring> state = env.callObjectMethod(t, Globals::methodSQLExceptionGetSQLState, nullptr)
        .as<jstring>();
    if (!state) {
        return false;
    }
    Env::GetStringUtfChars chars(env, state);
    return jdbc_is_connection_state(chars.c_str());
}

//! the most causes of an exception that are examined
static constexpr int JDBC_MAX_CAUSES = 16;

// the error or any of its causes (ex: a connection error wrapped by a driver or a pool's proxy); the chain is
// followed for up to JDBC_MAX_CAUSES causes, and a cause that repeats an earlier one ends it
static bool jdbc_is_raised_error(Env& env, jthrowable t) {
    std::vector<LocalReference<jthrowable>> chain;
    chain.emplace_back(static_cast<jthrowable>(env.newLocalRef(t)));
    for (int i = 0; i <= JDBC_MAX_CAUSES; ++i) {
        jthrowable current = chain.back();
        if (jdbc_is_raised_error_intern(env, current)) {
            return true;
        }
        LocalReference<jthrowable> cause = env.callObjectMethod(current, Globals::methodThrowableGetCause, nullptr)
            .as<jthrowable>();
        if (!cause) {
            return false;
        }
        for (const auto& e : chain) {
            if (env.isSameObject(e, cause)) {
                return false;
            }
        }
        chain.push_back(std::move(cause));
    }
    return false;
}

// returns the value of a column read with getObject(int, Class), or false if the driver does not read the column as
// the class (the exception is cleared); a connection, transaction, timeout or cancellation error is raised
static bool jdbc_get_object_as(Env& env, jobject rs, int column, jclass cls, LocalReference<jobject>& val) {
    jvalue jargs[2];
    jargs[0].i = column;
    jargs[1].l = cls;
    try {
        val = env.callObjectMethod(rs, Globals::methodResultSetGetObjectAs, &jargs[0]);
        return true;
    } catch (JavaException& e) {
        LocalReference<jthrowable> t = e.save();
        if (!jdbc_is_raised_error(env, t)) {
            return false;
        }
        e.restore(t);
        throw;
    }
}

// the date of an Oracle TIMESTAMP WITH TIME ZONE as its string gives it ("2026-03-04 05:06:07.123456 +2:00"), or
// nothing if it has a time zone region instead of an offset
static DateTimeNode* jdbc_parse_offset_timestamp(const char* str) {
    int y, mo, d, h, mi, sec, oh, om;
    char frac[16] = "";
    char sign;
    int n = 0;
    if (sscanf(str, "%d-%d-%d %d:%d:%d%n", &y, &mo, &d, &h, &mi, &sec, &n) != 6) {
        return nullptr;
    }
    const char* p = str + n;
    if (*p == '.') {
        ++p;
        size_t i = 0;
        while (isdigit(static_cast<unsigned char>(*p))) {
            if (i < 6) {
                frac[i++] = *p;
            }
            ++p;
        }
        while (i < 6) {
            frac[i++] = '0';
        }
        frac[i] = '\0';
    }
    if (sscanf(p, " %c%d:%d", &sign, &oh, &om) != 3 || (sign != '+' && sign != '-')) {
        return nullptr;
    }
    QoreStringMaker iso("%04d-%02d-%02dT%02d:%02d:%02d.%s%c%02d:%02d", y, mo, d, h, mi, sec, *frac ? frac : "000000",
        sign, oh, om);
    return new DateTimeNode(iso.c_str());
}

namespace {
// frees a large object when a read ends, however it ends; an error of free() is ignored: it never fails a read that
// succeeded, and a read that failed raises its own error
class JdbcLobFreeHelper {
public:
    DLLLOCAL JdbcLobFreeHelper(Env& env, jobject lob, jmethodID free) : env(env), lob(lob), free(free) {
    }

    DLLLOCAL ~JdbcLobFreeHelper() {
        // the cleanup completes on a cancelled thread, and keeps an exception already in flight
        QoreCancelDeferralHelper cancel_deferral;
        JavaExceptionRethrowHelper pending_exception;
        try {
            env.callVoidMethod(lob, free, nullptr);
        } catch (JavaException& e) {
            // ex: SQLFeatureNotSupportedException, or AbstractMethodError from a JDBC 3 driver (jTDS)
            e.ignore();
        } catch (...) {
        }
    }

private:
    Env& env;
    jobject lob;
    jmethodID free;
};
}

//! the number of bytes or characters of a large object read at a time
static constexpr jint JDBC_LOB_CHUNK = 65536;
//! the most memory reserved for a large object before it is read: the value grows as it is read beyond it
static constexpr int64 JDBC_LOB_RESERVE_MAX = 16 * 1024 * 1024;

// the size of the next chunk of a large object to read: a chunk, or the rest of a large object of a known length
static jint jdbc_lob_request(int64 len, int64 pos) {
    return len > 0 ? static_cast<jint>(std::min<int64>(JDBC_LOB_CHUNK, len - pos + 1)) : JDBC_LOB_CHUNK;
}

// reads a BLOB in chunks, checking for cancellation before each chunk, and frees it; a BLOB of length 0 is not read,
// and one of a negative length (a driver that does not know it) is read until a chunk is shorter than requested
static QoreValue jdbc_read_blob(Env& env, jobject blob, int64 max_size, ExceptionSink* xsink) {
    JdbcLobFreeHelper free_lob(env, blob, Globals::methodBlobFree);
    int64 len = env.callLongMethod(blob, Globals::methodBlobLength, nullptr);
    SimpleRefHolder<BinaryNode> rv(new BinaryNode);
    // an empty large object (ex: Oracle's empty_blob()) is not read: its locator may not be readable
    if (!len) {
        return rv.release();
    }
    // the buffer starts with the length of the value (or a chunk), up to JDBC_LOB_RESERVE_MAX, and doubles as
    // needed; the bytes read are in [0, size)
    size_t cap = static_cast<size_t>(len > 0 ? std::min(len, JDBC_LOB_RESERVE_MAX) : JDBC_LOB_CHUNK);
    size_t size = 0;
    if (jni_preallocate(**rv, cap, xsink, "read a large object")) {
        return QoreValue();
    }
    int64 pos = 1;
    while (len < 0 || pos <= len) {
        if (qore_check_cancel(xsink, "JDBC BLOB read")) {
            return QoreValue();
        }
        jvalue jargs[2];
        jargs[0].j = pos;
        jargs[1].i = jdbc_lob_request(len, pos);
        LocalReference<jbyteArray> chunk = env.callObjectMethod(blob, Globals::methodBlobGetBytes, &jargs[0])
            .as<jbyteArray>();
        jsize n = chunk ? env.getArrayLength(chunk) : 0;
        // the end of the value (a driver whose length is too large stops here too)
        if (!n) {
            break;
        }
        // a value of an unknown length is read up to the lob-max-size option
        if (len < 0 && static_cast<int64>(size + n) > max_size) {
            xsink->raiseException("JDBC-LOB-SIZE-ERROR", "a BLOB of an unknown length has more than %lld bytes (the "
                "lob-max-size option)", static_cast<long long>(max_size));
            return QoreValue();
        }
        if (size + n > cap) {
            cap = std::max(size + n, cap * 2);
            if (len > 0) {
                cap = std::min(cap, static_cast<size_t>(std::max<int64>(len, size + n)));
            }
            if (jni_preallocate(**rv, cap, xsink, "read a large object")) {
                return QoreValue();
            }
        }
        // the bytes are copied once, into the value
        env.getByteArrayRegion(chunk, 0, n, reinterpret_cast<jbyte*>(const_cast<char*>(
            static_cast<const char*>(rv->getPtr())) + size));
        size += n;
        pos += n;
        // a value of an unknown length ends with a chunk shorter than requested
        if (len < 0 && n < jargs[1].i) {
            break;
        }
    }
    rv->setSize(size);
    return rv.release();
}

// reads a CLOB or an NCLOB in chunks, checking for cancellation before each chunk, and frees it; the lengths are as
// for jdbc_read_blob(); the value is built in a Qore string, from each chunk's UTF-16 converted to UTF-8
static QoreValue jdbc_read_clob(Env& env, jobject clob, int64 max_size, ExceptionSink* xsink) {
    JdbcLobFreeHelper free_lob(env, clob, Globals::methodClobFree);
    int64 len = env.callLongMethod(clob, Globals::methodClobLength, nullptr);
    try {
        SimpleRefHolder<QoreStringNode> rv(new QoreStringNode(QCS_UTF8));
        // an empty large object (ex: Oracle's empty_clob()) is not read: its locator may not be readable
        if (!len) {
            return rv.release();
        }
        // at least one byte per character
        rv->reserve(static_cast<size_t>(len > 0 ? std::min(len, JDBC_LOB_RESERVE_MAX) : JDBC_LOB_CHUNK));
        std::vector<jchar> units;
        std::string utf8;
        // a high surrogate at the end of a chunk, whose low surrogate is in the next chunk
        bool carry = false;
        jchar carry_unit = 0;
        int64 pos = 1;
        while (len < 0 || pos <= len) {
            if (qore_check_cancel(xsink, "JDBC CLOB read")) {
                return QoreValue();
            }
            jvalue jargs[2];
            jargs[0].j = pos;
            jargs[1].i = jdbc_lob_request(len, pos);
            LocalReference<jstring> chunk = env.callObjectMethod(clob, Globals::methodClobGetSubString, &jargs[0])
                .as<jstring>();
            jsize n = chunk ? env.getStringLength(chunk) : 0;
            if (!n) {
                break;
            }
            units.resize(n + (carry ? 1 : 0));
            if (carry) {
                units[0] = carry_unit;
            }
            env.getStringRegion(chunk, 0, n, units.data() + (carry ? 1 : 0));
            pos += n;
            // a value of an unknown length is read up to the lob-max-size option
            if (len < 0 && pos - 1 > max_size) {
                xsink->raiseException("JDBC-LOB-SIZE-ERROR", "a CLOB of an unknown length has more than %lld "
                    "characters (the lob-max-size option)", static_cast<long long>(max_size));
                return QoreValue();
            }
            bool last = (len > 0 && pos > len) || (len < 0 && n < jargs[1].i);
            size_t take = units.size();
            // a surrogate pair split by the chunk (also a chunk of one unit) is converted with the next chunk
            carry = !last && units[take - 1] >= 0xd800 && units[take - 1] < 0xdc00;
            if (carry) {
                carry_unit = units[--take];
            }
            utf8.clear();
            Env::appendUtf16(utf8, units.data(), take);
            rv->concat(utf8.data(), utf8.size());
            if (last) {
                break;
            }
        }
        // a high surrogate at the end of the value is not a character
        if (carry) {
            utf8.clear();
            Env::appendUtf16(utf8, &carry_unit, 1);
            rv->concat(utf8.data(), utf8.size());
        }
        return rv.release();
    } catch (std::bad_alloc&) {
        jni_raise_no_memory(xsink, "read a large object");
        return QoreValue();
    }
}

// the value of a LOB column: a large object is read and freed; a driver may return another value for the column
// (ex: SQLite's byte[] for a BLOB column), which is converted as any other value
static QoreValue jdbc_lob_value(Env& env, LocalReference<jobject>& val, QoreProgram* pgm, NumericOption numeric,
        int64 max_size, ExceptionSink* xsink) {
    if (env.isInstanceOf(val, Globals::classBlob)) {
        return jdbc_read_blob(env, val, max_size, xsink);
    }
    // java.sql.NClob extends java.sql.Clob
    if (env.isInstanceOf(val, Globals::classClob)) {
        return jdbc_read_clob(env, val, max_size, xsink);
    }
    return JavaToQore::convertToQore(val.release(), pgm, false, numeric);
}

QoreJdbcStatement::~QoreJdbcStatement() {
    // nothing can be released here: there is no sink of a calling code to release it into (qore#6807)
    assert(!stmt && !rs && !params);
}

void QoreJdbcStatement::release(ExceptionSink* xsink) {
    if (stmt || rs) {
        // the statement is closed on a cancelled thread too: Env's constructor raises a pending cancellation as a C++
        // exception, which must not leave a scope guard's destructor (it terminated the process when a large object
        // read was cancelled)
        QoreCancelDeferralHelper cancel_deferral;
        try {
            Env env;
            close(env, xsink);
        } catch (jni::Exception& e) {
            e.convert(xsink);
        } catch (...) {
        }
    }
    setParams(nullptr, xsink);
}

bool QoreJdbcStatement::exec(Env& env, ExceptionSink* xsink, const QoreString& qstr, const QoreListNode* args) {
    assert(!stmt);

    // Convert string to required character encoding.
    TempEncodingHelper str(qstr, QCS_UTF8, xsink);
    if (*xsink) {
        return false;
    }
    str.makeTemp();
    if (parse(const_cast<QoreString*>(*str), args, xsink)) {
        return false;
    }

    prepareAndBindStatement(env, xsink, **str);
    if (*xsink) {
        return false;
    }

    return execIntern(env, **str, xsink);
}

bool QoreJdbcStatement::execRaw(Env& env, ExceptionSink* xsink, const QoreString& qstr) {
    assert(!stmt);

    // Convert string to required character encoding.
    TempEncodingHelper str(qstr, QCS_UTF8, xsink);
    if (*xsink) {
        return false;
    }
    // the SQL is executed as given: it has no placeholders to parse and no arguments to bind
    setParams(nullptr, xsink);
    bind_size = 0;
    raw = true;
    raw_sql.assign(str->c_str(), str->size());

    createStatement(env);
    return execIntern(env, **str, xsink);
}

void QoreJdbcStatement::createStatement(Env& env) {
    assert(!stmt);
    // no exception handling needed; calls must be wrapped in a try/catch block
    stmt = env.callObjectMethod(conn->getConnectionObject(), Globals::methodConnectionCreateStatement, nullptr)
        .makeGlobal();
}

void QoreJdbcStatement::prepareAndBindStatement(Env& env, ExceptionSink* xsink, const QoreString& str) {
    prepareStatement(env, str);
    bindQueryArguments(env, xsink);
}

void QoreJdbcStatement::prepareStatement(Env& env, const QoreString& str) {
    assert(!stmt);
    // no exception handling needed; calls must be wrapped in a try/catch block
    std::vector<jvalue> jargs(1);
    LocalReference<jstring> jstr = env.newString(str.c_str(), str.size());
    jargs[0].l = jstr;

    stmt = env.callObjectMethod(conn->getConnectionObject(), Globals::methodConnectionPrepareStatement, &jargs[0])
        .makeGlobal();
}

int QoreJdbcStatement::bindQueryArguments(Env& env, ExceptionSink* xsink) {
    // A failed bind can leave a partially populated batch in a reusable statement.
    if (do_batch_execute) {
        env.callVoidMethod(stmt, Globals::methodPreparedStatementClearBatch, nullptr);
    }
    do_batch_execute = false;
    batch_rows_affected = -1;
    bool array_bind = hasArrayBind(xsink);
    if (*xsink) {
        return -1;
    }
    if (array_bind) {
        if (bindInternArray(env, params, xsink)) {
            return -1;
        }
    } else if (bindIntern(env, params, xsink)) {
        return -1;
    }
    return 0;
}

bool QoreJdbcStatement::executeOnce(Env& env, ExceptionSink* xsink) {
    if (do_batch_execute) {
        LocalReference<jintArray> counts = env.callObjectMethod(stmt,
            Globals::methodPreparedStatementExecuteBatch, nullptr).as<jintArray>();
        if (!counts) {
            xsink->raiseException("JDBC-BATCH-COUNT-ERROR", "JDBC driver returned no batch update counts");
            return false;
        }
        int total = 0;
        bool unknown = false;
        jsize size = env.getArrayLength(counts);
        if (static_cast<size_t>(size) != array_bind_size) {
            xsink->raiseException("JDBC-BATCH-COUNT-ERROR",
                "JDBC driver returned %d update counts for %zu batch entries", size, array_bind_size);
            return false;
        }
        for (jsize i = 0; i < size; ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "JDBC batch update counts")) {
                return false;
            }
            jint count = env.getIntArrayElement(counts, i);
            if (count == -2) { // java.sql.Statement.SUCCESS_NO_INFO
                unknown = true;
            } else if (count < 0) {
                xsink->raiseException("JDBC-BATCH-COUNT-ERROR",
                    "JDBC driver returned invalid update count %d for batch entry %d", count, i + 1);
                return false;
            } else if (count > std::numeric_limits<int>::max() - total) {
                xsink->raiseException("JDBC-BATCH-COUNT-ERROR",
                    "batch update count exceeds the supported integer range");
                return false;
            } else {
                total += count;
            }
        }
        batch_rows_affected = unknown ? -1 : total;
        return false;
    }
    if (raw) {
        std::vector<jvalue> jargs(1);
        LocalReference<jstring> jstr = env.newString(raw_sql.c_str(), raw_sql.size());
        jargs[0].l = jstr;
        return env.callBooleanMethod(stmt, Globals::methodStatementExecute, &jargs[0]);
    }
    return env.callBooleanMethod(stmt, Globals::methodPreparedStatementExecute, nullptr);
}

bool QoreJdbcStatement::execIntern(Env& env, const QoreString& qstr, ExceptionSink* xsink) {
    // Replay rule: a lost connection is re-established (see reconnectLostConnection()), but the interrupted
    // statement is executed again only if the lost attempt cannot have taken effect on the server:
    // - it ran with JDBC auto-commit disabled, so the server rolls it back with the lost session, and
    // - no earlier statement of the transaction was lost with it (the datasource has no active transaction; the
    //   DBI_CAP_AUTORECONNECT contract).
    // In auto-commit mode (a read outside a transaction, or a datasource in auto-commit mode) the server may have
    // completed and committed the statement before the connection dropped, so it is never executed twice: the
    // error is raised on the re-established connection. A statement is executed again at most once.
    // (SQL that commits by itself, ex: an explicit COMMIT in the batch, is outside this guarantee.)
    bool replayed = false;
    while (true) {
        bool replay_safe = !replayed && conn->inTransaction() && !conn->getDatasource()->activeTransaction();
        try {
            return executeOnce(env, xsink);
        } catch (JavaException& e) {
            if (!retryAfterLoss(env, e, replay_safe, xsink)) {
                return false;
            }
            if (raw) {
                createStatement(env);
            } else {
                prepareAndBindStatement(env, xsink, qstr);
            }
            if (*xsink) {
                return false;
            }
            replayed = true;
        }
    }
}

// Called from a JavaException handler. Only a successful recovery with a safe replay consumes the error.
bool QoreJdbcStatement::retryAfterLoss(Env& env, JavaException& e, bool replay_safe, ExceptionSink* xsink) {
    LocalReference<jthrowable> throwable = e.save();
    assert(throwable);
    ExceptionSink check_xsink;
    if (conn->isConnectionLost(env, throwable, &check_xsink) && !reconnectLostConnection(env, xsink)
            && replay_safe) {
        assert(!*xsink);
        return true;
    }
    e.restore(throwable);
    if (check_xsink) {
        // the validity check failed: the original error, then the error of the check
        e.convert(xsink);
        xsink->assimilate(check_xsink);
        return false;
    }
    throw;
}

void QoreJdbcStatement::close(Env& env, ExceptionSink* xsink) {
    // Preserve a Java exception already in flight, while reporting each independent cleanup
    // failure to Qore. Always attempt both closes and release both references.
    JavaExceptionRethrowHelper pending_exception;
    if (rs) {
        GlobalReference<jobject> closing = std::move(rs);
        try {
            env.callVoidMethod(closing, Globals::methodResultSetClose, nullptr);
        } catch (jni::Exception& e) {
            e.convert(xsink);
        }
    }
    if (stmt) {
        GlobalReference<jobject> closing = std::move(stmt);
        try {
            env.callVoidMethod(closing, Globals::methodStatementClose, nullptr);
        } catch (jni::Exception& e) {
            e.convert(xsink);
        }
    }
}

void QoreJdbcStatement::reset(Env& env, ExceptionSink* xsink) {
    close(env, xsink);

    bind_size = 0;
    array_bind_size = 0;
    do_batch_execute = false;
    batch_rows_affected = -1;
    update_count_total = -1;
    results_done = false;
    setParams(nullptr, xsink);
    raw = false;
    raw_sql.clear();
    cvec.clear();
}

void QoreJdbcStatement::freeHandles(Env& env, ExceptionSink* xsink) {
    close(env, xsink);
    do_batch_execute = false;
    batch_rows_affected = -1;
    update_count_total = -1;
    results_done = false;
    cvec.clear();
}

int QoreJdbcStatement::reconnectLostConnection(Env& env, ExceptionSink* xsink) {
    if (conn->getDatasource()->activeTransaction()) {
        printd(0, "QoreJdbcStatement::reconnectLostConnection() connection lost while in a transaction\n");
        xsink->raiseException("JDBC-TRANSACTION-ERROR", "connection to database server lost while in a "
            "transaction; transaction has been lost");
    }

    // Reset current statement state while the driver-specific context data is still present
    close(env, xsink);

    // Free and reset statement states for all active statements while the driver-specific context data is still
    // present
    conn->getDatasource()->connectionLost(xsink);

    // Disconnect first; the connection was found lost
    conn->close(env, true);

    // try to reconnect; xsink can already hold the lost-transaction error or statement cleanup errors, so the
    // reconnection reports into its own sink
    ExceptionSink reconnect_xsink;
    int reconnect_rc = conn->reconnect(env, &reconnect_xsink);
    xsink->assimilate(reconnect_xsink);
    if (reconnect_rc) {
        // Free state completely, into the sink of this call (qore#6807)
        reset(env, xsink);

        // Reconnect failed; marking connection as closed
        // The following call will close any open statements and then the datasource; the errors of closing the
        // statements go to this call's sink: the deprecated variant without a sink discarded them, also the
        // exception of the destructor of a bind argument that the Qore library holds for the statement and releases
        // when it closes it (qore#6807)
        // NOTE: the statements closed include a prepared statement executing this call, which is deleted then:
        // "this" must not be used after this call
        conn->getDatasource()->connectionAborted(xsink);
        return -1;
    }

    // Don't execute again if any exceptions have occured
    if (*xsink) {
        // Close all statements and remove private data but leave datasource open
        // NOTE: as above, this can delete this statement: "this" must not be used after this call
        conn->getDatasource()->connectionRecovered(xsink);
        return -1;
    }

    return 0;
}

int QoreJdbcStatement::describeResultSet(Env& env, ExceptionSink* xsink) {
    assert(rs);
    LocalReference<jobject> info = env.callObjectMethod(rs, Globals::methodResultSetGetMetaData,
        nullptr);
    assert(info);
    return describeColumns(env, info, xsink);
}

int QoreJdbcStatement::describeColumns(Env& env, jobject info, ExceptionSink* xsink) {
    jint count = env.callIntMethod(info, Globals::methodResultSetMetaDataGetColumnCount, nullptr);
    //printd(5, "QoreJdbcStatement::describeResultSet() column count: %d\n", count);
    if (!count) {
        return -1;
    }

    cvec.clear();
    cvec.reserve(count);

    // detect duplicate column names in the output
    typedef std::set<std::string> strset_t;
    strset_t strset;

    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    for (jint i = 0; i < count; ++i) {
        jvalue jarg;
        jarg.i = i + 1;
        // NOTE: if we use ResultSetMetaData.getColumnName() it will ignore column aliases
        LocalReference<jstring> cname = env.callObjectMethod(info, Globals::methodResultSetMetaDataGetColumnLabel,
            &jarg).as<jstring>();
        Env::GetStringUtfChars name(env, cname);

        // the label is a hash key of the results: it is converted from UTF-8 to the default encoding, which hash keys
        // are in; a hash key cannot have a NUL character, at which it would be cut, so a label with one is refused
        // (qore#6738)
        jni_check_key(name.c_str(), name.size(), "JDBC column label");
        QoreString label(name.c_str(), name.size(), QCS_UTF8);
        ExceptionSink conv_xsink;
        TempEncodingHelper key(label, QCS_DEFAULT, &conv_xsink);
        if (conv_xsink) {
            throw XsinkException(conv_xsink);
        }
        // convert to lower case
        QoreString qname(key->c_str(), key->size(), QCS_DEFAULT);
        qname.tolwr();

        std::string unique_qname;
        strset_t::iterator it = strset.find(qname.c_str());
        if (it == strset.end()) {
            unique_qname = qname.c_str();
        } else {
            // Find a unique column name: the lower-case name with a suffix
            unsigned num = 1;
            while (true) {
                QoreStringMaker tmp("%s_%d", qname.c_str(), num);
                it = strset.find(tmp.c_str());
                if (it == strset.end()) {
                    unique_qname = tmp.c_str();
                    break;
                }
                ++num;
                continue;
            }
        }
        strset.insert(it, unique_qname);

        // get column type
        jint ctype = env.callIntMethod(info, Globals::methodResultSetMetaDataGetColumnType, &jarg);
        LocalReference<jstring> type_name = env.callObjectMethod(info,
            Globals::methodResultSetMetaDataGetColumnTypeName, &jarg).as<jstring>();
        std::string native_type;
        if (type_name) {
            Env::GetStringUtfChars nt(env, type_name);
            native_type = nt.c_str();
        }
        jint precision = env.callIntMethod(info, Globals::methodResultSetMetaDataGetPrecision, &jarg);
        jint scale = env.callIntMethod(info, Globals::methodResultSetMetaDataGetScale, &jarg);
        jint nullable = env.callIntMethod(info, Globals::methodResultSetMetaDataIsNullable, &jarg);
        // the class of the values returned by getObject(), for describe(); not every driver reports it
        std::string class_name;
        try {
            LocalReference<jstring> cls = env.callObjectMethod(info,
                Globals::methodResultSetMetaDataGetColumnClassName, &jarg).as<jstring>();
            if (cls) {
                Env::GetStringUtfChars cn(env, cls);
                class_name = cn.c_str();
            }
        } catch (JavaException& e) {
            // describe() gives the type of the values from the column's SQL type instead
            e.ignore();
        }
        cvec.emplace_back(QoreJdbcColumn(qname.c_str(), std::move(unique_qname), ctype,
            std::move(native_type), precision, scale, nullable != 0, std::move(class_name)));
    }

    return 0;
}

//! Returns true if the column has the SQL type NUMERIC or DECIMAL
static bool jdbc_is_decimal_type(jint ctype) {
    return ctype == Globals::typeNumeric || ctype == Globals::typeDecimal;
}

//! Returns the type code of the values of a NUMERIC or DECIMAL column (java.math.BigDecimal values)
/** With the optimal-numbers option, a value without fractional digits that fits in 64 bits is an integer: the
    column is described as an integer column if it has no fractional digits and at most 18 digits, as for columnar
    results.
*/
static qore_type_t jdbc_decimal_type_code(const QoreJdbcColumn& col, NumericOption numeric) {
    switch (numeric) {
        case ENO_STRING:
            return NT_STRING;
        case ENO_NUMERIC:
            return NT_NUMBER;
        default:
            break;
    }
    return !col.scale && col.precision > 0 && col.precision <= 18 ? NT_INT : NT_NUMBER;
}

//! Returns the type code of the values of a column from its SQL type
/** Used when the driver does not report the class of the column's values, or when the class cannot be loaded; the
    classes are those that ResultSet.getObject() returns for the SQL types (JDBC 4.2 table B-3).
*/
static qore_type_t jdbc_sql_type_code(const QoreJdbcColumn& col, NumericOption numeric) {
    jint t = col.ctype;
    if (t == Globals::typeChar || t == Globals::typeVarchar || t == Globals::typeLongVarchar
        || t == Globals::typeNChar || t == Globals::typeNVarchar || t == Globals::typeLongNVarchar) {
        return NT_STRING;
    }
    if (jdbc_is_decimal_type(t)) {
        return jdbc_decimal_type_code(col, numeric);
    }
    if (t == Globals::typeBit || t == Globals::typeBoolean) {
        return NT_BOOLEAN;
    }
    if (t == Globals::typeTinyInt || t == Globals::typeSmallInt || t == Globals::typeInteger
        || t == Globals::typeBigInt) {
        return NT_INT;
    }
    if (t == Globals::typeReal || t == Globals::typeFloat || t == Globals::typeDouble) {
        return NT_FLOAT;
    }
    if (t == Globals::typeBinary || t == Globals::typeVarbinary || t == Globals::typeLongVarbinary) {
        return NT_BINARY;
    }
    // TIMESTAMP_WITH_TIMEZONE and TIME_WITH_TIMEZONE: java.time.OffsetDateTime and java.time.OffsetTime
    if (t == Globals::typeDate || t == Globals::typeTime || t == Globals::typeTimestamp
        || t == Globals::typeTimestampWithTimezone || t == Globals::typeTimeWithTimezone) {
        return NT_DATE;
    }
    if (t == Globals::typeNull) {
        return NT_NULL;
    }
    // ex: ARRAY and STRUCT; BLOB, CLOB and NCLOB values are read as values (see QoreJdbcColumn::Fetch)
    return NT_OBJECT;
}

qore_type_t QoreJdbcStatement::getColumnTypeCode(Env& env, const QoreJdbcColumn& col) {
    // the values that are not read with getObject() (see getColumnValue())
    switch (col.fetch) {
        case QoreJdbcColumn::Fetch::Timestamp:
        case QoreJdbcColumn::Fetch::OffsetDateTime:
        case QoreJdbcColumn::Fetch::LocalDateTime:
        case QoreJdbcColumn::Fetch::LocalTime:
        case QoreJdbcColumn::Fetch::OffsetTime:
            return NT_DATE;
        case QoreJdbcColumn::Fetch::String:
        case QoreJdbcColumn::Fetch::Clob:
            return NT_STRING;
        case QoreJdbcColumn::Fetch::Blob:
            return NT_BINARY;
        case QoreJdbcColumn::Fetch::Object:
            break;
    }
    NumericOption numeric = conn->getNumericOption();
    const std::string& name = col.class_name;
    if (name.empty()) {
        return jdbc_sql_type_code(col, numeric);
    }
    // arrays and the classes that are converted by name, as in JavaToQore::convertToQore() and
    // QoreJniClassMap::getValue() (getColumnValue() converts with compatibility types disabled)
    if (name == "[B") {
        return NT_BINARY;
    }
    if (name[0] == '[') {
        return NT_LIST;
    }
    if (name == "microsoft.sql.DateTimeOffset") {
        return NT_DATE;
    }
    JniExternalProgramData* jpc = conn->getQoreJniContext();
    if (!jpc) {
        return jdbc_sql_type_code(col, numeric);
    }
    LocalReference<jclass> cls;
    try {
        LocalReference<jstring> jname = env.newString(name.c_str());
        jvalue jarg;
        jarg.l = jname;
        cls = env.callObjectMethod(jpc->getClassLoader(), Globals::methodClassLoaderLoadClass, &jarg).as<jclass>();
    } catch (JavaException& e) {
        // the class is not available to the program
        e.ignore();
    }
    if (!cls) {
        return jdbc_sql_type_code(col, numeric);
    }

    // the order of the tests is that of JavaToQore::convertToQore(), for the classes of JDBC values
    auto is_a = [&env, &cls](jclass base) -> bool {
        jvalue jarg;
        jarg.l = cls;
        return env.callBooleanMethod(base, Globals::methodClassIsAssignableFrom, &jarg);
    };
    if (is_a(Globals::classString)) {
        return NT_STRING;
    }
    if (is_a(Globals::classZonedDateTime) || is_a(Globals::classLocalDateTime) || is_a(Globals::classInstant)
        || is_a(Globals::classOffsetDateTime) || is_a(Globals::classOffsetTime) || is_a(Globals::classLocalTime)
        || is_a(Globals::classLocalDate) || is_a(Globals::classTimestamp) || is_a(Globals::classDate)
        || is_a(Globals::classTime)) {
        return NT_DATE;
    }
    if (is_a(Globals::classBigDecimal)) {
        return jdbc_decimal_type_code(col, numeric);
    }
    if (is_a(Globals::classQoreObjectBase)) {
        return NT_OBJECT;
    }
    if (is_a(Globals::classMap) && !JniExternalProgramData::compatTypes()) {
        return NT_HASH;
    }
    if (is_a(Globals::classList)) {
        return NT_LIST;
    }
    if (is_a(Globals::classQoreRelativeTime)) {
        return NT_DATE;
    }
    // the boxed primitive types are converted when the value has exactly their class
    if (env.isSameObject(cls, Globals::classInteger) || env.isSameObject(cls, Globals::classLong)
        || env.isSameObject(cls, Globals::classShort) || env.isSameObject(cls, Globals::classByte)
        || env.isSameObject(cls, Globals::classCharacter)) {
        return NT_INT;
    }
    if (env.isSameObject(cls, Globals::classBoolean)) {
        return NT_BOOLEAN;
    }
    if (env.isSameObject(cls, Globals::classDouble) || env.isSameObject(cls, Globals::classFloat)) {
        return NT_FLOAT;
    }
    // any other value is a Java object
    return NT_OBJECT;
}

QoreHashNode* QoreJdbcStatement::describe(Env& env, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
    for (size_t i = 0, e = cvec.size(); i < e; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "describing JDBC result columns")) {
            return nullptr;
        }
        const QoreJdbcColumn& col = cvec[i];
        ReferenceHolder<QoreHashNode> desc(new QoreHashNode(autoTypeInfo), xsink);
        desc->setKeyValue("name", new QoreStringNode(col.name), xsink);
        desc->setKeyValue("type", static_cast<int64>(getColumnTypeCode(env, col)), xsink);
        // the column size: the length in characters for character data, in bytes for binary data, the maximum
        // precision for numeric data
        desc->setKeyValue("maxsize", static_cast<int64>(col.precision), xsink);
        // the type name from the driver is UTF-8
        desc->setKeyValue("native_type", new QoreStringNode(col.native_type, QCS_UTF8), xsink);
        desc->setKeyValue("internal_id", static_cast<int64>(col.ctype), xsink);
        desc->setKeyValue("nullable", col.nullable, xsink);
        if (jdbc_is_decimal_type(col.ctype)) {
            desc->setKeyValue("precision", static_cast<int64>(col.precision), xsink);
            desc->setKeyValue("scale", static_cast<int64>(col.scale), xsink);
        }
        h->setKeyValue(col.qname.c_str(), desc.release(), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    return h.release();
}

bool QoreJdbcStatement::next(Env& env, ExceptionSink* xsink) {
    if (results_done) {
        return false;
    }
    assert(rs);
    if (env.callBooleanMethod(rs, Globals::methodResultSetNext, nullptr)) {
        return true;
    }
    if (only_result_set) {
        finishResults(env, xsink);
    }
    return false;
}

bool QoreJdbcStatement::moreResults(Env& env) {
    // getMoreResults() closes the current result set; close it here so its handle is released either way
    if (rs) {
        GlobalReference<jobject> closing = std::move(rs);
        env.callVoidMethod(closing, Globals::methodResultSetClose, nullptr);
    }
    return env.callBooleanMethod(stmt, Globals::methodStatementGetMoreResults, nullptr);
}

int QoreJdbcStatement::getUpdateCount(Env& env, ExceptionSink* xsink) {
    jint count = env.callIntMethod(stmt, Globals::methodStatementGetUpdateCount, nullptr);
    if (count < -1) {
        xsink->raiseException("JDBC-UPDATE-COUNT-ERROR", "JDBC driver returned invalid update count %d", count);
    }
    return count;
}

int QoreJdbcStatement::addUpdateCount(int count, ExceptionSink* xsink) {
    assert(count >= 0);
    if (update_count_total < 0) {
        update_count_total = count;
        return 0;
    }
    if (count > std::numeric_limits<int>::max() - update_count_total) {
        xsink->raiseException("JDBC-UPDATE-COUNT-ERROR", "the total update count exceeds the supported integer "
            "range");
        return -1;
    }
    update_count_total += count;
    return 0;
}

bool QoreJdbcStatement::skipUpdateCounts(Env& env, bool result_set, ExceptionSink* xsink) {
    size_t results = 0;
    while (!result_set) {
        if (++results % 100 == 0 && qore_check_cancel(xsink, "JDBC update count iteration")) {
            return false;
        }
        int count = getUpdateCount(env, xsink);
        if (*xsink || count == -1) {
            return false;
        }
        if (addUpdateCount(count, xsink)) {
            return false;
        }
        result_set = moreResults(env);
    }
    return true;
}

int QoreJdbcStatement::finishResults(Env& env, ExceptionSink* xsink) {
    assert(only_result_set);
    assert(!results_done);
    // the rows end here even if a later result raises an error
    results_done = true;
    size_t results = 0;
    while (true) {
        if (++results % 100 == 0 && qore_check_cancel(xsink, "JDBC result iteration")) {
            return -1;
        }
        if (moreResults(env)) {
            xsink->raiseException(only_result_set_err, "%s returned more than one result set; use select() or "
                "exec()", only_result_set_desc);
            return -1;
        }
        int count = getUpdateCount(env, xsink);
        if (*xsink) {
            return -1;
        }
        if (count == -1) {
            return 0;
        }
        if (addUpdateCount(count, xsink)) {
            return -1;
        }
    }
}

QoreValue QoreJdbcStatement::getResults(Env& env, bool result_set, ExceptionSink* xsink) {
    assert(!only_result_set);
    if (do_batch_execute) {
        return batch_rows_affected;
    }

    // every result in the order reported by the driver
    ReferenceHolder<QoreListNode> results(new QoreListNode(autoTypeInfo), xsink);
    std::vector<bool> is_result_set;
    while (true) {
        size_t size = results->size();
        if (size && !(size % 100) && qore_check_cancel(xsink, "JDBC result iteration")) {
            return QoreValue();
        }
        if (result_set) {
            ReferenceHolder<QoreHashNode> h(getOutputHash(env, xsink, false), xsink);
            if (*xsink) {
                return QoreValue();
            }
            results->push(h.release(), xsink);
        } else {
            int count = getUpdateCount(env, xsink);
            if (*xsink) {
                return QoreValue();
            }
            if (count == -1) {
                break;
            }
            results->push(count, xsink);
        }
        is_result_set.push_back(result_set);
        result_set = moreResults(env);
    }

    size_t size = results->size();
    assert(size == is_result_set.size());
    // a statement without results returns the update count -1, as before
    if (!size) {
        return -1;
    }
    // a single result is returned as before
    if (size == 1) {
        return results->shift();
    }

    // several results are returned as module-sybase returns them: result sets and update counts greater than 0
    ReferenceHolder<QoreListNode> kept(new QoreListNode(autoTypeInfo), xsink);
    for (size_t i = 0; i < size; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "JDBC result assembly")) {
            return QoreValue();
        }
        QoreValue v = results->retrieveEntry(i);
        if (is_result_set[i] || v.getAsBigInt() > 0) {
            kept->push(v.refSelf(), xsink);
        }
    }
    size = kept->size();
    if (!size) {
        return QoreValue();
    }
    if (size == 1) {
        return kept->shift();
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    for (size_t i = 0; i < size; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "JDBC result assembly")) {
            return QoreValue();
        }
        QoreStringMaker key("query%zu", i);
        rv->setKeyValue(key.c_str(), kept->retrieveEntry(i).refSelf(), xsink);
    }
    return rv.release();
}

int QoreJdbcStatement::acquireOnlyResultSet(Env& env, bool result_set, const char* err, const char* desc,
        ExceptionSink* xsink) {
    setOnlyResultSet(err, desc);
    result_set = skipUpdateCounts(env, result_set, xsink);
    if (*xsink) {
        return -1;
    }
    if (!result_set) {
        xsink->raiseException(err, "%s did not return a result set", desc);
        return -1;
    }
    if (acquireResultSet(env, xsink)) {
        return -1;
    }
    if (describeResultSet(env, xsink)) {
        if (*xsink) {
            return -1;
        }
        // no columns, so no rows can be returned: read the remaining results
        return finishResults(env, xsink) ? -1 : 1;
    }
    return 0;
}

int QoreJdbcStatement::acquireResultSet(Env& env, ExceptionSink* xsink) {
    assert(!rs);
    LocalReference<jobject> result_set = env.callObjectMethod(stmt,
        Globals::methodStatementGetResultSet, nullptr);
    if (!result_set) {
        xsink->raiseException("JDBC-RESULTSET-ERROR", "no result set available from query");
        return -1;
    }
    rs = result_set.makeGlobal();

    return 0;
}

QoreHashNode* QoreJdbcStatement::getOutputHash(Env& env, ExceptionSink* xsink, bool empty_hash_if_nothing,
        int max_rows) {
    if (acquireResultSet(env, xsink) || describeResultSet(env, xsink)) {
        return nullptr;
    }

    return getOutputHashIntern(env, xsink, empty_hash_if_nothing, max_rows);
}

void QoreJdbcStatement::populateOutputHash(QoreHashNode& h, ExceptionSink* xsink) {
    for (auto& i : cvec) {
        h.setKeyValue(i.qname.c_str(), new QoreListNode(autoTypeInfo), xsink);
        assert(!*xsink);
    }
}

typedef std::vector<QoreListNode*> lvec_t;

class QoreListArray {
public:
    DLLLOCAL QoreListArray(ExceptionSink* xsink, cvec_t& cvec) : xsink(xsink), cvec(cvec) {
    }

    DLLLOCAL ~QoreListArray() {
        for (auto& i : l) {
            // a slot whose list could not be allocated, or whose list the result hash has, is empty
            if (i) {
                DBG_JNI_JDBC_COLUMN_LISTS(-1);
                i->deref(xsink);
            }
        }
        l.clear();
    }

    DLLLOCAL void populate() {
        assert(l.empty());
        for (size_t i = 0, e = cvec.size(); i < e; ++i) {
            // the slot is added before the list is allocated, so that the list is not leaked if the slot cannot
            // be allocated (qore#8737)
            DBG_JNI_ALLOC_FAIL_POINT(JdbcColumnList);
            l.push_back(nullptr);
            l.back() = new QoreListNode(autoTypeInfo);
            DBG_JNI_JDBC_COLUMN_LISTS(1);
        }
    }

    DLLLOCAL lvec_t& get() {
        return l;
    }

    DLLLOCAL QoreHashNode* getHash() {
        ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
        if (!l.empty()) {
            for (size_t i = 0, e = cvec.size(); i < e; ++i) {
                DBG_JNI_ALLOC_FAIL_POINT(JdbcColumnKey);
                rv->setKeyValue(cvec[i].qname.c_str(), l[i], xsink);
                DBG_JNI_JDBC_COLUMN_LISTS(-1);
                // the hash has the list now (also if it failed: it is discarded then), so that the list is not
                // dereferenced again by the destructor if the list of a later column cannot be added (qore#8737)
                l[i] = nullptr;
            }
            l.clear();
        }
        return rv.release();
    }

protected:
    lvec_t l;
    ExceptionSink* xsink;
    cvec_t& cvec;
};

QoreHashNode* QoreJdbcStatement::getOutputHashIntern(Env& env, ExceptionSink* xsink, bool empty_hash_if_nothing,
        int max_rows) {
    // we have to populate the lists and then assign the hash in case we have Java objects returned for DB values
    QoreListArray l(xsink, cvec);

    size_t row_count = 0;
    while (true) {
        // get next row
        if (!next(env, xsink)) {
            if (*xsink) {
                return nullptr;
            }
            break;
        }

        if (!row_count) {
            l.populate();
        }

        //! get column data
        for (jint c = 0, e = (jint)cvec.size(); c < e; ++c) {
            QoreJdbcColumn& col = cvec[c];
            ValueHolder val(getColumnValue(env, c + 1, col, xsink), xsink);
            if (*xsink) {
                return nullptr;
            }

            l.get()[c]->push(val.release(), xsink);
            assert(!*xsink);
        }
        ++row_count;
        if (max_rows > 0 && row_count == static_cast<size_t>(max_rows)) {
            break;
        }
        if (row_count && !(row_count % 100) && qore_check_cancel(xsink, "JDBC column result fetch")) {
            return nullptr;
        }
    }

    if (!row_count && !empty_hash_if_nothing) {
        l.populate();
    }
    return l.getHash();
}

QoreListNode* QoreJdbcStatement::getOutputListIntern(Env& env, ExceptionSink* xsink, int max_rows) {
    ReferenceHolder<QoreListNode> l(new QoreListNode(autoTypeInfo), xsink);

    int rowCount = 0;
    while (true) {
        if (!next(env, xsink)) {
            if (*xsink) {
                return nullptr;
            }
            break;
        }

        ReferenceHolder<QoreHashNode> h(getSingleRowIntern(env, xsink), xsink);
        if (!h) {
            break;
        }
        l->push(h.release(), xsink);
        ++rowCount;
        if (max_rows > 0 && rowCount == max_rows) {
            break;
        }
        if (rowCount && !(rowCount % 100) && qore_check_cancel(xsink, "JDBC row result fetch")) {
            return nullptr;
        }
    }

    return l.release();
}

#ifdef QORE_JNI_HAVE_COLUMNAR_RESULT_V2

static size_t jdbc_bitmap_bytes(size_t elements) {
    return ((elements + 63) / 64) * 8;
}

static bool jdbc_bitmap_is_set(const uint8_t* bitmap, size_t row) {
    return bitmap[row / 8] & (uint8_t(1) << (row % 8));
}

static void jdbc_bitmap_clear(std::vector<uint8_t>& bitmap, size_t row) {
    bitmap[row / 8] &= ~(uint8_t(1) << (row % 8));
}

static int jdbc_append_validity(std::vector<uint8_t>& dest, size_t dest_rows, const uint8_t* src, size_t src_rows,
        int64_t src_null_count, ExceptionSink* xsink) {
    if (!src_rows) {
        return 0;
    }
    if (!src_null_count && dest.empty()) {
        return 0;
    }

    size_t new_rows = dest_rows + src_rows;
    size_t new_bytes = jdbc_bitmap_bytes(new_rows);
    if (dest.empty()) {
        dest.assign(new_bytes, 0xff);
    } else if (dest.size() < new_bytes) {
        dest.resize(new_bytes, 0xff);
    }

    if (!src_null_count) {
        return 0;
    }
    if (!src) {
        xsink->raiseException("JDBC-COLUMNAR-ERROR", "JDBC Java batch returned null counts without a validity bitmap");
        return -1;
    }

    if (!(dest_rows % 8)) {
        memcpy(dest.data() + (dest_rows / 8), src, jdbc_bitmap_bytes(src_rows));
        return 0;
    }

    for (size_t i = 0; i < src_rows; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "JDBC columnar validity bitmap merge")) {
            return -1;
        }
        if (!jdbc_bitmap_is_set(src, i)) {
            jdbc_bitmap_clear(dest, dest_rows + i);
        }
    }
    return 0;
}

static int jdbc_append_bitmap(std::vector<uint8_t>& dest, size_t dest_rows, const uint8_t* src, size_t src_rows,
        ExceptionSink* xsink) {
    if (!src_rows) {
        return 0;
    }

    size_t new_rows = dest_rows + src_rows;
    size_t old_bytes = dest.size();
    size_t new_bytes = jdbc_bitmap_bytes(new_rows);
    if (old_bytes < new_bytes) {
        dest.resize(new_bytes, 0);
    }

    if (!(dest_rows % 8)) {
        memcpy(dest.data() + (dest_rows / 8), src, jdbc_bitmap_bytes(src_rows));
        return 0;
    }

    for (size_t i = 0; i < src_rows; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "JDBC columnar boolean bitmap merge")) {
            return -1;
        }
        if (jdbc_bitmap_is_set(src, i)) {
            dest[(dest_rows + i) / 8] |= uint8_t(1) << ((dest_rows + i) % 8);
        }
    }
    return 0;
}

static QoreColumnarTypeDescriptor jdbc_make_schema(const QoreJdbcColumn& col, QoreColumnarTypeKind kind,
        QoreColumnarColumnType column_type, QoreBufferElementType buffer_type, bool nullable) {
    QoreColumnarTypeDescriptor schema;
    schema.name = col.qname;
    schema.kind = kind;
    schema.column_type = column_type;
    schema.buffer_type = buffer_type;
    schema.nullable = nullable;
    schema.native_type = col.native_type;
    if (kind == QoreColumnarTypeKind::Decimal128 || column_type == QoreColumnarColumnType::Number) {
        schema.precision = col.precision;
        schema.scale = col.scale;
    } else if (kind == QoreColumnarTypeKind::Timestamp) {
        schema.time_unit = "us";
    }
    return schema;
}

enum class JdbcJavaBatchMode : jint {
    Unsupported = 0,
    Byte = 1,
    Short = 2,
    Int = 3,
    Long = 4,
    Float = 5,
    Double = 6,
    Boolean = 7,
    String = 8,
    DecimalString = 9,
};

constexpr int JDBC_COLUMNAR_JAVA_BATCH_ROWS = 8192;

class JdbcColumnarBuilder {
public:
    DLLLOCAL JdbcColumnarBuilder(QoreColumnarTypeDescriptor schema) : schema(std::move(schema)) {
    }

    DLLLOCAL virtual ~JdbcColumnarBuilder() {
    }

    DLLLOCAL virtual bool needsGenericValue() const {
        return false;
    }

    DLLLOCAL virtual int appendJdbcValue(Env& env, jobject rs, int column, const QoreJdbcColumn& col,
            ExceptionSink* xsink) {
        (void)env;
        (void)rs;
        (void)column;
        xsink->raiseException("JDBC-COLUMNAR-ERROR",
            "internal columnar builder for column '%s' does not support direct JDBC value retrieval",
            col.qname.c_str());
        return -1;
    }

    DLLLOCAL virtual int appendQoreValue(QoreValue value, ExceptionSink* xsink) {
        // the builder owns the value (qore#8737)
        value.discard(xsink);
        xsink->raiseException("JDBC-COLUMNAR-ERROR",
            "internal columnar builder does not support generic Qore value retrieval");
        return -1;
    }

    DLLLOCAL virtual JdbcJavaBatchMode getJavaBatchMode(const QoreJdbcColumn& col) const {
        (void)col;
        return JdbcJavaBatchMode::Unsupported;
    }

    DLLLOCAL virtual int appendJavaBatch(Env& env, jobject data, jbyteArray validity, int row_count,
            int64_t batch_null_count, const QoreJdbcColumn& col, ExceptionSink* xsink) {
        (void)env;
        (void)data;
        (void)validity;
        (void)row_count;
        (void)batch_null_count;
        xsink->raiseException("JDBC-COLUMNAR-ERROR",
            "internal columnar builder for column '%s' does not support Java batch retrieval",
            col.qname.c_str());
        return -1;
    }

    DLLLOCAL virtual QoreValue makeValue(ExceptionSink* xsink) = 0;

    DLLLOCAL const QoreColumnarTypeDescriptor& getSchema() const {
        return schema;
    }

protected:
    QoreColumnarTypeDescriptor schema;
};

template <typename T>
struct JdbcExternalColumnOwner {
    std::vector<T> data;
    std::vector<uint8_t> validity;
};

#ifdef QORE_JNI_HAVE_DECIMAL128_BUFFER

constexpr int32_t JDBC_DECIMAL128_MAX_PRECISION = 38;

struct JdbcDecimalParseResult {
    __int128 unscaled = 0;
    int32_t scale = 0;
    int32_t precision = 1;
};

static unsigned __int128 jdbc_decimal_abs_unsigned(__int128 value) {
    return value < 0
        ? static_cast<unsigned __int128>(-(value + 1)) + 1
        : static_cast<unsigned __int128>(value);
}

static int32_t jdbc_decimal_precision(__int128 value) {
    unsigned __int128 abs_value = jdbc_decimal_abs_unsigned(value);
    int32_t rv = 1;
    while (abs_value >= 10) {
        abs_value /= 10;
        ++rv;
    }
    return rv;
}

static __int128 jdbc_decimal_pow10(int32_t exponent) {
    __int128 rv = 1;
    for (int32_t i = 0; i < exponent; ++i) {
        rv *= 10;
    }
    return rv;
}

static QoreBufferDecimal128 jdbc_decimal_storage_from_int128(__int128 value) {
    unsigned __int128 bits = static_cast<unsigned __int128>(value);
    return QoreBufferDecimal128{static_cast<uint64_t>(bits), static_cast<int64_t>(bits >> 64)};
}

static int jdbc_decimal_parse_string(const std::string& input, JdbcDecimalParseResult& out,
        const QoreJdbcColumn& col, ExceptionSink* xsink) {
    size_t begin = 0;
    while (begin < input.size() && std::isspace(static_cast<unsigned char>(input[begin]))) {
        if (begin && !(begin % 100) && qore_check_cancel(xsink, "JDBC decimal parsing")) {
            return -1;
        }
        ++begin;
    }
    size_t end = input.size();
    size_t trailing = 0;
    while (end > begin && std::isspace(static_cast<unsigned char>(input[end - 1]))) {
        if (trailing && !(trailing % 100) && qore_check_cancel(xsink, "JDBC decimal parsing")) {
            return -1;
        }
        --end;
        ++trailing;
    }
    if (begin == end) {
        xsink->raiseException("JDBC-COLUMNAR-ERROR",
            "JDBC DECIMAL column '%s' returned an empty value", col.qname.c_str());
        return -1;
    }

    bool negative = false;
    size_t pos = begin;
    if (input[pos] == '+' || input[pos] == '-') {
        negative = input[pos] == '-';
        ++pos;
    }

    bool seen_digit = false;
    bool seen_dot = false;
    int64_t fractional_digits = 0;
    std::string digits;
    size_t scanned = 0;
    for (; pos < end; ++pos) {
        if (scanned && !(scanned % 100) && qore_check_cancel(xsink, "JDBC decimal parsing")) {
            return -1;
        }
        ++scanned;
        unsigned char c = static_cast<unsigned char>(input[pos]);
        if (std::isdigit(c)) {
            seen_digit = true;
            digits.push_back(static_cast<char>(c));
            if (seen_dot) {
                ++fractional_digits;
            }
            continue;
        }
        if (input[pos] == '.' && !seen_dot) {
            seen_dot = true;
            continue;
        }
        break;
    }

    if (!seen_digit) {
        xsink->raiseException("JDBC-COLUMNAR-ERROR",
            "JDBC DECIMAL column '%s' returned value '%s' without decimal digits",
            col.qname.c_str(), input.c_str());
        return -1;
    }

    int64_t exponent = 0;
    if (pos < end && (input[pos] == 'e' || input[pos] == 'E')) {
        ++pos;
        bool exponent_negative = false;
        if (pos < end && (input[pos] == '+' || input[pos] == '-')) {
            exponent_negative = input[pos] == '-';
            ++pos;
        }
        if (pos == end || !std::isdigit(static_cast<unsigned char>(input[pos]))) {
            xsink->raiseException("JDBC-COLUMNAR-ERROR",
                "JDBC DECIMAL column '%s' returned value '%s' with an invalid exponent",
                col.qname.c_str(), input.c_str());
            return -1;
        }
        size_t exponent_digits = 0;
        while (pos < end && std::isdigit(static_cast<unsigned char>(input[pos]))) {
            if (exponent_digits && !(exponent_digits % 100) && qore_check_cancel(xsink, "JDBC decimal parsing")) {
                return -1;
            }
            exponent = (exponent * 10) + (input[pos] - '0');
            if (exponent > JDBC_DECIMAL128_MAX_PRECISION * 2) {
                xsink->raiseException("JDBC-COLUMNAR-ERROR",
                    "JDBC DECIMAL column '%s' returned value '%s' with an exponent too large for decimal128",
                    col.qname.c_str(), input.c_str());
                return -1;
            }
            ++pos;
            ++exponent_digits;
        }
        if (exponent_negative) {
            exponent = -exponent;
        }
    }

    if (pos != end) {
        xsink->raiseException("JDBC-COLUMNAR-ERROR",
            "JDBC DECIMAL column '%s' returned value '%s' with unexpected character '%c'",
            col.qname.c_str(), input.c_str(), input[pos]);
        return -1;
    }

    int64_t scale = fractional_digits - exponent;
    if (scale < 0) {
        digits.append(static_cast<size_t>(-scale), '0');
        scale = 0;
    }
    if (scale > JDBC_DECIMAL128_MAX_PRECISION) {
        xsink->raiseException("JDBC-COLUMNAR-ERROR",
            "JDBC DECIMAL column '%s' returned value '%s' with scale %lld; maximum decimal128 scale is %d",
            col.qname.c_str(), input.c_str(), static_cast<long long>(scale), JDBC_DECIMAL128_MAX_PRECISION);
        return -1;
    }

    size_t first_non_zero = digits.find_first_not_of('0');
    size_t significant_digits = first_non_zero == std::string::npos ? 1 : digits.size() - first_non_zero;
    if (significant_digits > JDBC_DECIMAL128_MAX_PRECISION) {
        xsink->raiseException("JDBC-COLUMNAR-ERROR",
            "JDBC DECIMAL column '%s' returned value '%s' with %lld significant digits; maximum decimal128 "
            "precision is %d", col.qname.c_str(), input.c_str(), static_cast<long long>(significant_digits),
            JDBC_DECIMAL128_MAX_PRECISION);
        return -1;
    }

    __int128 unscaled = 0;
    for (size_t i = 0, e = digits.size(); i < e; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "JDBC decimal parsing")) {
            return -1;
        }
        char c = digits[i];
        unscaled = (unscaled * 10) + (c - '0');
    }
    if (negative) {
        unscaled = -unscaled;
    }

    out.unscaled = unscaled;
    out.scale = static_cast<int32_t>(scale);
    out.precision = static_cast<int32_t>(significant_digits);
    return 0;
}

static int jdbc_decimal_rescale(JdbcDecimalParseResult& value, int32_t target_precision, int32_t target_scale,
        const std::string& source, const QoreJdbcColumn& col, ExceptionSink* xsink) {
    assert(target_precision > 0 && target_precision <= JDBC_DECIMAL128_MAX_PRECISION);
    assert(target_scale >= 0 && target_scale <= target_precision);

    if (value.scale < target_scale) {
        int32_t diff = target_scale - value.scale;
        __int128 multiplier = jdbc_decimal_pow10(diff);
        unsigned __int128 limit = static_cast<unsigned __int128>(jdbc_decimal_pow10(target_precision) - 1);
        if (jdbc_decimal_abs_unsigned(value.unscaled) > limit / static_cast<unsigned __int128>(multiplier)) {
            xsink->raiseException("JDBC-COLUMNAR-ERROR",
                "JDBC DECIMAL column '%s' value '%s' exceeds decimal128 precision %d after scaling",
                col.qname.c_str(), source.c_str(), target_precision);
            return -1;
        }
        value.unscaled *= multiplier;
        value.scale = target_scale;
    } else if (value.scale > target_scale) {
        int32_t diff = value.scale - target_scale;
        __int128 divisor = jdbc_decimal_pow10(diff);
        if (value.unscaled % divisor) {
            xsink->raiseException("JDBC-COLUMNAR-ERROR",
                "JDBC DECIMAL column '%s' value '%s' cannot be represented at JDBC scale %d without losing "
                "precision", col.qname.c_str(), source.c_str(), target_scale);
            return -1;
        }
        value.unscaled /= divisor;
        value.scale = target_scale;
    }

    value.precision = jdbc_decimal_precision(value.unscaled);
    if (value.precision > target_precision) {
        xsink->raiseException("JDBC-COLUMNAR-ERROR",
            "JDBC DECIMAL column '%s' value '%s' exceeds decimal128 precision %d",
            col.qname.c_str(), source.c_str(), target_precision);
        return -1;
    }
    return 0;
}

static bool jdbc_decimal128_metadata_supported(const QoreJdbcColumn& col, int32_t& precision, int32_t& scale) {
    precision = col.precision > 0 ? col.precision : JDBC_DECIMAL128_MAX_PRECISION;
    scale = col.scale >= 0 ? col.scale : 0;
    return precision > 0 && precision <= JDBC_DECIMAL128_MAX_PRECISION && scale >= 0 && scale <= precision;
}

#endif

enum class JdbcFixedGetter {
    Byte,
    Short,
    Int,
    Long,
    Float,
    Double,
};

template <typename T, JdbcFixedGetter getter>
class JdbcFixedColumnarBuilder : public JdbcColumnarBuilder {
public:
    DLLLOCAL JdbcFixedColumnarBuilder(QoreColumnarTypeDescriptor schema, QoreBufferElementType element_type)
            : JdbcColumnarBuilder(std::move(schema)), element_type(element_type),
            owner(new JdbcExternalColumnOwner<T>) {
    }

    DLLLOCAL virtual int appendJdbcValue(Env& env, jobject rs, int column, const QoreJdbcColumn& col,
            ExceptionSink* xsink) {
        jvalue jarg;
        jarg.i = column;
        T value = 0;
        switch (getter) {
            case JdbcFixedGetter::Byte:
                value = static_cast<T>(env.callByteMethod(rs, Globals::methodResultSetGetByte, &jarg));
                break;
            case JdbcFixedGetter::Short:
                value = static_cast<T>(env.callShortMethod(rs, Globals::methodResultSetGetShort, &jarg));
                break;
            case JdbcFixedGetter::Int:
                value = static_cast<T>(env.callIntMethod(rs, Globals::methodResultSetGetInt, &jarg));
                break;
            case JdbcFixedGetter::Long:
                value = static_cast<T>(env.callLongMethod(rs, Globals::methodResultSetGetLong, &jarg));
                break;
            case JdbcFixedGetter::Float:
                value = static_cast<T>(env.callFloatMethod(rs, Globals::methodResultSetGetFloat, &jarg));
                break;
            case JdbcFixedGetter::Double:
                value = static_cast<T>(env.callDoubleMethod(rs, Globals::methodResultSetGetDouble, &jarg));
                break;
        }
        bool is_null = env.callBooleanMethod(rs, Globals::methodResultSetWasNull, nullptr);
        owner->data.push_back(is_null ? T() : value);
        appendValidity(is_null);
        return 0;
    }

    DLLLOCAL virtual JdbcJavaBatchMode getJavaBatchMode(const QoreJdbcColumn& col) const {
        (void)col;
        switch (getter) {
            case JdbcFixedGetter::Byte:
                return JdbcJavaBatchMode::Byte;
            case JdbcFixedGetter::Short:
                return JdbcJavaBatchMode::Short;
            case JdbcFixedGetter::Int:
                return JdbcJavaBatchMode::Int;
            case JdbcFixedGetter::Long:
                return JdbcJavaBatchMode::Long;
            case JdbcFixedGetter::Float:
                return JdbcJavaBatchMode::Float;
            case JdbcFixedGetter::Double:
                return JdbcJavaBatchMode::Double;
        }
        return JdbcJavaBatchMode::Unsupported;
    }

    DLLLOCAL virtual int appendJavaBatch(Env& env, jobject data, jbyteArray validity, int row_count,
            int64_t batch_null_count, const QoreJdbcColumn& col, ExceptionSink* xsink) {
        (void)col;
        if (!row_count) {
            return 0;
        }

        size_t old_rows = rows;
        owner->data.resize(old_rows + static_cast<size_t>(row_count));
        JNIEnv* jenv = *env;
        switch (getter) {
            case JdbcFixedGetter::Byte:
                jenv->GetByteArrayRegion(static_cast<jbyteArray>(data), 0, row_count,
                    reinterpret_cast<jbyte*>(owner->data.data() + old_rows));
                break;
            case JdbcFixedGetter::Short:
                jenv->GetShortArrayRegion(static_cast<jshortArray>(data), 0, row_count,
                    reinterpret_cast<jshort*>(owner->data.data() + old_rows));
                break;
            case JdbcFixedGetter::Int:
                jenv->GetIntArrayRegion(static_cast<jintArray>(data), 0, row_count,
                    reinterpret_cast<jint*>(owner->data.data() + old_rows));
                break;
            case JdbcFixedGetter::Long:
                jenv->GetLongArrayRegion(static_cast<jlongArray>(data), 0, row_count,
                    reinterpret_cast<jlong*>(owner->data.data() + old_rows));
                break;
            case JdbcFixedGetter::Float:
                jenv->GetFloatArrayRegion(static_cast<jfloatArray>(data), 0, row_count,
                    reinterpret_cast<jfloat*>(owner->data.data() + old_rows));
                break;
            case JdbcFixedGetter::Double:
                jenv->GetDoubleArrayRegion(static_cast<jdoubleArray>(data), 0, row_count,
                    reinterpret_cast<jdouble*>(owner->data.data() + old_rows));
                break;
        }
        if (jenv->ExceptionCheck()) {
            throw JavaException();
        }

        std::vector<uint8_t> validity_data;
        const uint8_t* validity_ptr = nullptr;
        if (batch_null_count) {
            validity_data.resize(jdbc_bitmap_bytes(static_cast<size_t>(row_count)));
            jenv->GetByteArrayRegion(validity, 0, static_cast<jsize>(validity_data.size()),
                reinterpret_cast<jbyte*>(validity_data.data()));
            if (jenv->ExceptionCheck()) {
                throw JavaException();
            }
            validity_ptr = validity_data.data();
        }
        if (jdbc_append_validity(owner->validity, old_rows, validity_ptr, static_cast<size_t>(row_count),
                batch_null_count, xsink)) {
            return -1;
        }

        rows += static_cast<size_t>(row_count);
        null_count += batch_null_count;
        return 0;
    }

    DLLLOCAL virtual QoreValue makeValue(ExceptionSink* xsink) {
        bool nullable = schema.nullable || null_count > 0;
        schema.nullable = nullable;
        return QoreBufferNode::wrapExternalStorage(element_type, nullable, rows,
            owner->data.empty() ? nullptr : owner->data.data(),
            nullable && !owner->validity.empty() ? owner->validity.data() : nullptr, owner, null_count, xsink);
    }

private:
    QoreBufferElementType element_type;
    std::shared_ptr<JdbcExternalColumnOwner<T>> owner;
    size_t rows = 0;
    int64_t null_count = 0;

    DLLLOCAL void appendValidity(bool is_null) {
        size_t row = rows++;
        if (is_null || !owner->validity.empty()) {
            size_t bytes = jdbc_bitmap_bytes(rows);
            if (owner->validity.size() < bytes) {
                owner->validity.resize(bytes, 0xff);
            }
            if (is_null) {
                owner->validity[row / 8] &= ~(uint8_t(1) << (row % 8));
                ++null_count;
            }
        }
    }
};

class JdbcBoolColumnarBuilder : public JdbcColumnarBuilder {
public:
    DLLLOCAL JdbcBoolColumnarBuilder(QoreColumnarTypeDescriptor schema) : JdbcColumnarBuilder(std::move(schema)),
            owner(new JdbcExternalColumnOwner<uint8_t>) {
    }

    DLLLOCAL virtual int appendJdbcValue(Env& env, jobject rs, int column, const QoreJdbcColumn& col,
            ExceptionSink* xsink) {
        jvalue jarg;
        jarg.i = column;
        bool value = env.callBooleanMethod(rs, Globals::methodResultSetGetBoolean, &jarg);
        bool is_null = env.callBooleanMethod(rs, Globals::methodResultSetWasNull, nullptr);
        size_t row = rows++;
        size_t bytes = jdbc_bitmap_bytes(rows);
        if (owner->data.size() < bytes) {
            owner->data.resize(bytes, 0);
        }
        if (!is_null && value) {
            owner->data[row / 8] |= uint8_t(1) << (row % 8);
        }
        appendValidity(row, is_null);
        return 0;
    }

    DLLLOCAL virtual JdbcJavaBatchMode getJavaBatchMode(const QoreJdbcColumn& col) const {
        (void)col;
        return JdbcJavaBatchMode::Boolean;
    }

    DLLLOCAL virtual int appendJavaBatch(Env& env, jobject data, jbyteArray validity, int row_count,
            int64_t batch_null_count, const QoreJdbcColumn& col, ExceptionSink* xsink) {
        (void)col;
        if (!row_count) {
            return 0;
        }

        JNIEnv* jenv = *env;
        std::vector<uint8_t> data_bits(jdbc_bitmap_bytes(static_cast<size_t>(row_count)));
        jenv->GetByteArrayRegion(static_cast<jbyteArray>(data), 0, static_cast<jsize>(data_bits.size()),
            reinterpret_cast<jbyte*>(data_bits.data()));
        if (jenv->ExceptionCheck()) {
            throw JavaException();
        }

        size_t old_rows = rows;
        if (jdbc_append_bitmap(owner->data, old_rows, data_bits.data(), static_cast<size_t>(row_count), xsink)) {
            return -1;
        }

        std::vector<uint8_t> validity_data;
        const uint8_t* validity_ptr = nullptr;
        if (batch_null_count) {
            validity_data.resize(jdbc_bitmap_bytes(static_cast<size_t>(row_count)));
            jenv->GetByteArrayRegion(validity, 0, static_cast<jsize>(validity_data.size()),
                reinterpret_cast<jbyte*>(validity_data.data()));
            if (jenv->ExceptionCheck()) {
                throw JavaException();
            }
            validity_ptr = validity_data.data();
        }
        if (jdbc_append_validity(owner->validity, old_rows, validity_ptr, static_cast<size_t>(row_count),
                batch_null_count, xsink)) {
            return -1;
        }

        rows += static_cast<size_t>(row_count);
        null_count += batch_null_count;
        return 0;
    }

    DLLLOCAL virtual QoreValue makeValue(ExceptionSink* xsink) {
        bool nullable = schema.nullable || null_count > 0;
        schema.nullable = nullable;
        return QoreBufferNode::wrapExternalStorage(QoreBufferElementType::Bool, nullable, rows,
            owner->data.empty() ? nullptr : owner->data.data(),
            nullable && !owner->validity.empty() ? owner->validity.data() : nullptr, owner, null_count, xsink);
    }

private:
    std::shared_ptr<JdbcExternalColumnOwner<uint8_t>> owner;
    size_t rows = 0;
    int64_t null_count = 0;

    DLLLOCAL void appendValidity(size_t row, bool is_null) {
        if (is_null || !owner->validity.empty()) {
            size_t bytes = jdbc_bitmap_bytes(rows);
            if (owner->validity.size() < bytes) {
                owner->validity.resize(bytes, 0xff);
            }
            if (is_null) {
                owner->validity[row / 8] &= ~(uint8_t(1) << (row % 8));
                ++null_count;
            }
        }
    }
};

#ifdef QORE_JNI_HAVE_DECIMAL128_BUFFER

class JdbcDecimal128ColumnarBuilder : public JdbcColumnarBuilder {
public:
    DLLLOCAL JdbcDecimal128ColumnarBuilder(QoreColumnarTypeDescriptor schema, int32_t precision, int32_t scale)
            : JdbcColumnarBuilder(std::move(schema)), owner(new JdbcExternalColumnOwner<QoreBufferDecimal128>),
            precision(precision), scale(scale) {
        this->schema.precision = precision;
        this->schema.scale = scale;
        this->schema.buffer_type = QoreBufferElementType::Decimal128;
    }

    DLLLOCAL virtual int appendJdbcValue(Env& env, jobject rs, int column, const QoreJdbcColumn& col,
            ExceptionSink* xsink) {
        jvalue jarg;
        jarg.i = column;
        LocalReference<jobject> num = env.callObjectMethod(rs, Globals::methodResultSetGetBigDecimal, &jarg);
        if (!num) {
            owner->data.push_back(QoreBufferDecimal128{0, 0});
            appendValidity(true);
            return 0;
        }

        LocalReference<jstring> jstr = env.callObjectMethod(num, Globals::methodBigDecimalToString, nullptr)
            .as<jstring>();
        Env::GetStringUtfChars str(env, jstr);
        std::string value(str.c_str());

        JdbcDecimalParseResult parsed;
        if (jdbc_decimal_parse_string(value, parsed, col, xsink)
                || jdbc_decimal_rescale(parsed, precision, scale, value, col, xsink)) {
            return -1;
        }
        owner->data.push_back(jdbc_decimal_storage_from_int128(parsed.unscaled));
        appendValidity(false);
        return 0;
    }

    DLLLOCAL virtual JdbcJavaBatchMode getJavaBatchMode(const QoreJdbcColumn& col) const {
        (void)col;
        return JdbcJavaBatchMode::DecimalString;
    }

    DLLLOCAL virtual int appendJavaBatch(Env& env, jobject data, jbyteArray validity, int row_count,
            int64_t batch_null_count, const QoreJdbcColumn& col, ExceptionSink* xsink) {
        if (!row_count) {
            return 0;
        }

        size_t old_rows = rows;
        jobjectArray strings = static_cast<jobjectArray>(data);
        for (int i = 0; i < row_count; ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "JDBC decimal batch conversion")) {
                return -1;
            }
            LocalReference<jstring> jstr = env.getObjectArrayElement(strings, i).as<jstring>();
            if (!jstr) {
                owner->data.push_back(QoreBufferDecimal128{0, 0});
                continue;
            }

            Env::GetStringUtfChars str(env, jstr);
            std::string value(str.c_str());

            JdbcDecimalParseResult parsed;
            if (jdbc_decimal_parse_string(value, parsed, col, xsink)
                    || jdbc_decimal_rescale(parsed, precision, scale, value, col, xsink)) {
                return -1;
            }
            owner->data.push_back(jdbc_decimal_storage_from_int128(parsed.unscaled));
        }

        std::vector<uint8_t> validity_data;
        const uint8_t* validity_ptr = nullptr;
        if (batch_null_count) {
            validity_data.resize(jdbc_bitmap_bytes(static_cast<size_t>(row_count)));
            JNIEnv* jenv = *env;
            jenv->GetByteArrayRegion(validity, 0, static_cast<jsize>(validity_data.size()),
                reinterpret_cast<jbyte*>(validity_data.data()));
            if (jenv->ExceptionCheck()) {
                throw JavaException();
            }
            validity_ptr = validity_data.data();
        }
        if (jdbc_append_validity(owner->validity, old_rows, validity_ptr, static_cast<size_t>(row_count),
                batch_null_count, xsink)) {
            return -1;
        }

        rows += static_cast<size_t>(row_count);
        null_count += batch_null_count;
        return 0;
    }

    DLLLOCAL virtual QoreValue makeValue(ExceptionSink* xsink) {
        bool nullable = schema.nullable || null_count > 0;
        schema.nullable = nullable;
        return QoreBufferNode::wrapExternalStorage(QoreBufferElementType::Decimal128, nullable, rows,
            owner->data.empty() ? nullptr : owner->data.data(),
            nullable && !owner->validity.empty() ? owner->validity.data() : nullptr, owner, null_count,
            precision, scale, xsink);
    }

private:
    std::shared_ptr<JdbcExternalColumnOwner<QoreBufferDecimal128>> owner;
    int32_t precision;
    int32_t scale;
    size_t rows = 0;
    int64_t null_count = 0;

    DLLLOCAL void appendValidity(bool is_null) {
        size_t row = rows++;
        if (is_null || !owner->validity.empty()) {
            size_t bytes = jdbc_bitmap_bytes(rows);
            if (owner->validity.size() < bytes) {
                owner->validity.resize(bytes, 0xff);
            }
            if (is_null) {
                owner->validity[row / 8] &= ~(uint8_t(1) << (row % 8));
                ++null_count;
            }
        }
    }
};

#endif

class JdbcStringColumnarBuilder : public JdbcColumnarBuilder {
public:
    DLLLOCAL JdbcStringColumnarBuilder(QoreColumnarTypeDescriptor schema) : JdbcColumnarBuilder(std::move(schema)) {
    }

    DLLLOCAL virtual int appendJdbcValue(Env& env, jobject rs, int column, const QoreJdbcColumn& col,
            ExceptionSink* xsink) {
        jvalue jarg;
        jarg.i = column;
        LocalReference<jstring> jstr = env.callObjectMethod(rs, Globals::methodResultSetGetString, &jarg)
            .as<jstring>();
        if (!jstr) {
            values.emplace_back();
            nulls.push_back(1);
            has_nulls = true;
            return 0;
        }

        Env::GetStringUtfChars str(env, jstr);
        // the length is given: the string may have NUL characters
        values.emplace_back(str.c_str(), str.size());
        if (col.strip) {
            size_t trimmed = 0;
            while (!values.back().empty() && values.back().back() == ' ') {
                if (trimmed && !(trimmed % 100) && qore_check_cancel(xsink, "JDBC CHAR column trimming")) {
                    return -1;
                }
                values.back().pop_back();
                ++trimmed;
            }
        }
        nulls.push_back(0);
        return 0;
    }

    DLLLOCAL virtual JdbcJavaBatchMode getJavaBatchMode(const QoreJdbcColumn& col) const {
        (void)col;
        return JdbcJavaBatchMode::String;
    }

    DLLLOCAL virtual int appendJavaBatch(Env& env, jobject data, jbyteArray validity, int row_count,
            int64_t batch_null_count, const QoreJdbcColumn& col, ExceptionSink* xsink) {
        (void)validity;
        (void)col;
        if (batch_null_count) {
            has_nulls = true;
        }
        jobjectArray strings = static_cast<jobjectArray>(data);
        for (int i = 0; i < row_count; ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "JDBC string batch conversion")) {
                return -1;
            }
            LocalReference<jstring> jstr = env.getObjectArrayElement(strings, i).as<jstring>();
            if (!jstr) {
                values.emplace_back();
                nulls.push_back(1);
                has_nulls = true;
                continue;
            }
            Env::GetStringUtfChars str(env, jstr);
            // the length is given: the string may have NUL characters
            values.emplace_back(str.c_str(), str.size());
            nulls.push_back(0);
        }
        return 0;
    }

    DLLLOCAL virtual QoreValue makeValue(ExceptionSink* xsink) {
        schema.nullable = schema.nullable || has_nulls;
        ReferenceHolder<QoreListNode> list(new QoreListNode(autoTypeInfo), xsink);
        for (size_t i = 0, e = values.size(); i < e; ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "JDBC string column buffer creation")) {
                return QoreValue();
            }
            if (nulls[i]) {
                list->push(QoreValue(), xsink);
            } else {
                list->push(new QoreStringNode(values[i], QCS_UTF8), xsink);
            }
            if (*xsink) {
                return QoreValue();
            }
        }
        return new QoreBufferNode(QoreBufferElementType::String, schema.nullable, *list, xsink);
    }

private:
    std::vector<std::string> values;
    std::vector<uint8_t> nulls;
    bool has_nulls = false;
};

class JdbcListColumnarBuilder : public JdbcColumnarBuilder {
public:
    DLLLOCAL JdbcListColumnarBuilder(QoreColumnarTypeDescriptor schema, ExceptionSink* xsink)
            : JdbcColumnarBuilder(std::move(schema)), list(new QoreListNode(autoTypeInfo)) {
        (void)xsink;
    }

    DLLLOCAL virtual ~JdbcListColumnarBuilder() {
        ExceptionSink xsink;
        if (list) {
            list->deref(&xsink);
        }
    }

    DLLLOCAL virtual bool needsGenericValue() const {
        return true;
    }

    DLLLOCAL virtual int appendQoreValue(QoreValue value, ExceptionSink* xsink) {
        assert(list);
        if (value.isNullOrNothing()) {
            has_nulls = true;
        }
        list->push(value, xsink);
        return *xsink ? -1 : 0;
    }

    DLLLOCAL virtual QoreValue makeValue(ExceptionSink* xsink) {
        schema.nullable = schema.nullable || has_nulls;
        QoreListNode* rv = list;
        list = nullptr;
        return rv;
    }

private:
    QoreListNode* list = nullptr;
    bool has_nulls = false;
};

static bool jdbc_is_string_type(jint ctype) {
    return ctype == Globals::typeChar || ctype == Globals::typeVarchar || ctype == Globals::typeLongVarchar
        || ctype == Globals::typeNChar || ctype == Globals::typeNVarchar || ctype == Globals::typeLongNVarchar;
}

static std::unique_ptr<JdbcColumnarBuilder> jdbc_make_columnar_builder(const QoreJdbcColumn& col,
        ExceptionSink* xsink) {
    if (col.ctype == Globals::typeTinyInt) {
        return std::unique_ptr<JdbcColumnarBuilder>(new JdbcFixedColumnarBuilder<int8_t, JdbcFixedGetter::Byte>(
            jdbc_make_schema(col, QoreColumnarTypeKind::Int, QoreColumnarColumnType::Int,
                QoreBufferElementType::Int8, col.nullable), QoreBufferElementType::Int8));
    }
    if (col.ctype == Globals::typeSmallInt) {
        return std::unique_ptr<JdbcColumnarBuilder>(new JdbcFixedColumnarBuilder<int16_t, JdbcFixedGetter::Short>(
            jdbc_make_schema(col, QoreColumnarTypeKind::Int, QoreColumnarColumnType::Int,
                QoreBufferElementType::Int16, col.nullable), QoreBufferElementType::Int16));
    }
    if (col.ctype == Globals::typeInteger) {
        return std::unique_ptr<JdbcColumnarBuilder>(new JdbcFixedColumnarBuilder<int32_t, JdbcFixedGetter::Int>(
            jdbc_make_schema(col, QoreColumnarTypeKind::Int, QoreColumnarColumnType::Int,
                QoreBufferElementType::Int32, col.nullable), QoreBufferElementType::Int32));
    }
    if (col.ctype == Globals::typeBigInt) {
        return std::unique_ptr<JdbcColumnarBuilder>(new JdbcFixedColumnarBuilder<int64_t, JdbcFixedGetter::Long>(
            jdbc_make_schema(col, QoreColumnarTypeKind::Int, QoreColumnarColumnType::Int,
                QoreBufferElementType::Int64, col.nullable), QoreBufferElementType::Int64));
    }
    if ((col.ctype == Globals::typeNumeric || col.ctype == Globals::typeDecimal)
            && !col.scale && col.precision > 0 && col.precision <= 18) {
        return std::unique_ptr<JdbcColumnarBuilder>(new JdbcFixedColumnarBuilder<int64_t, JdbcFixedGetter::Long>(
            jdbc_make_schema(col, QoreColumnarTypeKind::Int, QoreColumnarColumnType::Int,
                QoreBufferElementType::Int64, col.nullable), QoreBufferElementType::Int64));
    }
    if (col.ctype == Globals::typeReal) {
        return std::unique_ptr<JdbcColumnarBuilder>(new JdbcFixedColumnarBuilder<float, JdbcFixedGetter::Float>(
            jdbc_make_schema(col, QoreColumnarTypeKind::Float, QoreColumnarColumnType::Float,
                QoreBufferElementType::Float32, col.nullable), QoreBufferElementType::Float32));
    }
    if (col.ctype == Globals::typeFloat || col.ctype == Globals::typeDouble) {
        return std::unique_ptr<JdbcColumnarBuilder>(new JdbcFixedColumnarBuilder<double, JdbcFixedGetter::Double>(
            jdbc_make_schema(col, QoreColumnarTypeKind::Float, QoreColumnarColumnType::Float,
                QoreBufferElementType::Float64, col.nullable), QoreBufferElementType::Float64));
    }
    if (col.ctype == Globals::typeBit || col.ctype == Globals::typeBoolean) {
        return std::unique_ptr<JdbcColumnarBuilder>(new JdbcBoolColumnarBuilder(
            jdbc_make_schema(col, QoreColumnarTypeKind::Bool, QoreColumnarColumnType::Bool,
                QoreBufferElementType::Bool, col.nullable)));
    }
#ifdef QORE_JNI_HAVE_DECIMAL128_BUFFER
    if (col.ctype == Globals::typeNumeric || col.ctype == Globals::typeDecimal) {
        int32_t precision;
        int32_t scale;
        if (jdbc_decimal128_metadata_supported(col, precision, scale)) {
            return std::unique_ptr<JdbcColumnarBuilder>(new JdbcDecimal128ColumnarBuilder(
                jdbc_make_schema(col, QoreColumnarTypeKind::Decimal128, QoreColumnarColumnType::Number,
                    QoreBufferElementType::Decimal128, col.nullable), precision, scale));
        }
    }
#endif
    if (jdbc_is_string_type(col.ctype)) {
        return std::unique_ptr<JdbcColumnarBuilder>(new JdbcStringColumnarBuilder(
            jdbc_make_schema(col, QoreColumnarTypeKind::String, QoreColumnarColumnType::String,
                QoreBufferElementType::String, col.nullable)));
    }

    QoreColumnarTypeKind kind = QoreColumnarTypeKind::Auto;
    QoreColumnarColumnType column_type = QoreColumnarColumnType::Auto;
    if (col.ctype == Globals::typeNumeric || col.ctype == Globals::typeDecimal) {
        column_type = QoreColumnarColumnType::Number;
#ifdef QORE_JNI_HAVE_DECIMAL128_BUFFER
        int32_t precision;
        int32_t scale;
        if (jdbc_decimal128_metadata_supported(col, precision, scale)) {
            kind = QoreColumnarTypeKind::Decimal128;
        } else
#endif
        {
            kind = QoreColumnarTypeKind::Number;
        }
    } else if (col.ctype == Globals::typeDate) {
        kind = QoreColumnarTypeKind::Date;
        column_type = QoreColumnarColumnType::Date;
    } else if (col.ctype == Globals::typeTimestamp || col.ctype == Globals::typeTimestampWithTimezone) {
        kind = QoreColumnarTypeKind::Timestamp;
        column_type = QoreColumnarColumnType::Date;
    } else if (col.ctype == Globals::typeBinary || col.ctype == Globals::typeVarbinary
            || col.ctype == Globals::typeLongVarbinary || col.fetch == QoreJdbcColumn::Fetch::Blob) {
        // a BLOB is read as binary, as describe() gives it
        kind = QoreColumnarTypeKind::Binary;
        column_type = QoreColumnarColumnType::Binary;
    } else if (col.fetch == QoreJdbcColumn::Fetch::Clob) {
        // a CLOB or an NCLOB is read as a string, as describe() gives it
        kind = QoreColumnarTypeKind::String;
        column_type = QoreColumnarColumnType::String;
    }

    return std::unique_ptr<JdbcColumnarBuilder>(new JdbcListColumnarBuilder(
        jdbc_make_schema(col, kind, column_type, QoreBufferElementType::Invalid, col.nullable), xsink));
}

static int jdbc_set_int_array(Env& env, jintArray array, const std::vector<jint>& values) {
    if (values.empty()) {
        return 0;
    }
    JNIEnv* jenv = *env;
    jenv->SetIntArrayRegion(array, 0, static_cast<jsize>(values.size()), values.data());
    if (jenv->ExceptionCheck()) {
        throw JavaException();
    }
    return 0;
}

static int jdbc_set_boolean_array(Env& env, jbooleanArray array, const std::vector<jboolean>& values) {
    if (values.empty()) {
        return 0;
    }
    JNIEnv* jenv = *env;
    jenv->SetBooleanArrayRegion(array, 0, static_cast<jsize>(values.size()), values.data());
    if (jenv->ExceptionCheck()) {
        throw JavaException();
    }
    return 0;
}

static int jdbc_get_long_array(Env& env, jlongArray array, std::vector<jlong>& values) {
    if (values.empty()) {
        return 0;
    }
    JNIEnv* jenv = *env;
    jenv->GetLongArrayRegion(array, 0, static_cast<jsize>(values.size()), values.data());
    if (jenv->ExceptionCheck()) {
        throw JavaException();
    }
    return 0;
}

// at_end is set if the end of the result set was reached
static int jdbc_fetch_columnar_java_batches(Env& env, jobject rs,
        std::vector<std::unique_ptr<JdbcColumnarBuilder>>& builders, const cvec_t& cvec,
        const std::vector<jint>& modes, int max_rows, bool& at_end, ExceptionSink* xsink) {
    size_t column_count = builders.size();
    assert(column_count == cvec.size());
    assert(column_count == modes.size());

    LocalReference<jintArray> columns = env.newIntArray(static_cast<jsize>(column_count)).as<jintArray>();
    LocalReference<jintArray> jmodes = env.newIntArray(static_cast<jsize>(column_count)).as<jintArray>();
    LocalReference<jbooleanArray> trim = env.newBooleanArray(static_cast<jsize>(column_count)).as<jbooleanArray>();

    std::vector<jint> column_numbers(column_count);
    std::vector<jboolean> trim_values(column_count);
    for (size_t i = 0; i < column_count; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "JDBC columnar Java batch setup")) {
            return -1;
        }
        column_numbers[i] = static_cast<jint>(i + 1);
        trim_values[i] = cvec[i].strip ? JNI_TRUE : JNI_FALSE;
    }
    jdbc_set_int_array(env, columns, column_numbers);
    jdbc_set_int_array(env, jmodes, modes);
    jdbc_set_boolean_array(env, trim, trim_values);

    size_t fetched = 0;
    while (max_rows <= 0 || fetched < static_cast<size_t>(max_rows)) {
        int rows_to_fetch = JDBC_COLUMNAR_JAVA_BATCH_ROWS;
        if (max_rows > 0) {
            rows_to_fetch = std::min(rows_to_fetch, max_rows - static_cast<int>(fetched));
        }

        std::vector<jvalue> jargs(5);
        jargs[0].l = rs;
        jargs[1].l = columns;
        jargs[2].l = jmodes;
        jargs[3].l = trim;
        jargs[4].i = rows_to_fetch;
        LocalReference<jobject> batch = env.callStaticObjectMethod(Globals::classJdbcColumnarBatch,
            Globals::methodJdbcColumnarBatchRead, &jargs[0]);
        if (!batch) {
            xsink->raiseException("JDBC-COLUMNAR-ERROR", "JDBC Java batch reader returned no batch object");
            return -1;
        }

        int batch_rows = env.getIntField(batch, Globals::fieldJdbcColumnarBatchRows);
        if (!batch_rows) {
            at_end = true;
            break;
        }

        LocalReference<jobjectArray> data = env.getObjectField(batch, Globals::fieldJdbcColumnarBatchData)
            .as<jobjectArray>();
        LocalReference<jobjectArray> validity = env.getObjectField(batch, Globals::fieldJdbcColumnarBatchValidity)
            .as<jobjectArray>();
        LocalReference<jlongArray> null_counts = env.getObjectField(batch,
            Globals::fieldJdbcColumnarBatchNullCounts).as<jlongArray>();
        if (!data || !validity || !null_counts) {
            xsink->raiseException("JDBC-COLUMNAR-ERROR", "JDBC Java batch reader returned incomplete batch metadata");
            return -1;
        }

        std::vector<jlong> null_count_values(column_count);
        jdbc_get_long_array(env, null_counts, null_count_values);

        for (size_t c = 0; c < column_count; ++c) {
            if (c && !(c % 100) && qore_check_cancel(xsink, "JDBC columnar Java batch import")) {
                return -1;
            }
            LocalReference<jobject> column_data = env.getObjectArrayElement(data, static_cast<jsize>(c));
            LocalReference<jbyteArray> column_validity = env.getObjectArrayElement(validity, static_cast<jsize>(c))
                .as<jbyteArray>();
            if (!column_data || !column_validity) {
                xsink->raiseException("JDBC-COLUMNAR-ERROR",
                    "JDBC Java batch reader returned incomplete data for column '%s'", cvec[c].qname.c_str());
                return -1;
            }
            if (builders[c]->appendJavaBatch(env, column_data, column_validity, batch_rows, null_count_values[c],
                    cvec[c], xsink)) {
                return -1;
            }
        }

        fetched += static_cast<size_t>(batch_rows);
        // the Java reader returns fewer rows than requested only at the end of the result set
        if (batch_rows < rows_to_fetch) {
            at_end = true;
            break;
        }
        if (qore_check_cancel(xsink, "JDBC columnar Java batch result fetch")) {
            return -1;
        }
    }
    return 0;
}

QoreColumnarResult* QoreJdbcStatement::getOutputColumnarIntern(Env& env, ExceptionSink* xsink, int max_rows) {
    std::vector<std::unique_ptr<JdbcColumnarBuilder>> builders;
    builders.reserve(cvec.size());
    std::vector<jint> java_batch_modes;
    java_batch_modes.reserve(cvec.size());
    bool java_batch_supported = true;
    for (size_t i = 0, e = cvec.size(); i < e; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "JDBC columnar builder creation")) {
            return nullptr;
        }
        builders.push_back(jdbc_make_columnar_builder(cvec[i], xsink));
        if (*xsink) {
            return nullptr;
        }
        JdbcJavaBatchMode mode = builders.back()->getJavaBatchMode(cvec[i]);
        if (mode == JdbcJavaBatchMode::Unsupported) {
            java_batch_supported = false;
        }
        java_batch_modes.push_back(static_cast<jint>(mode));
    }

    if (java_batch_supported) {
        // a result set read to the end has no more rows
        if (!results_done) {
            bool at_end = false;
            if (jdbc_fetch_columnar_java_batches(env, rs, builders, cvec, java_batch_modes, max_rows, at_end,
                xsink)) {
                return nullptr;
            }
            if (at_end && only_result_set && finishResults(env, xsink)) {
                return nullptr;
            }
        }
    } else {
        size_t row_count = 0;
        while (true) {
            if (!next(env, xsink)) {
                if (*xsink) {
                    return nullptr;
                }
                break;
            }

            for (size_t c = 0, e = cvec.size(); c < e; ++c) {
                if (c && !(c % 100) && qore_check_cancel(xsink, "JDBC columnar row conversion")) {
                    return nullptr;
                }
                QoreJdbcColumn& col = cvec[c];
                if (builders[c]->needsGenericValue()) {
                    ValueHolder val(getColumnValue(env, static_cast<int>(c + 1), col, xsink), xsink);
                    if (*xsink) {
                        return nullptr;
                    }
                    if (builders[c]->appendQoreValue(val.release(), xsink)) {
                        return nullptr;
                    }
                } else if (builders[c]->appendJdbcValue(env, rs, static_cast<int>(c + 1), col, xsink)) {
                    return nullptr;
                }
            }
            ++row_count;
            if (max_rows > 0 && row_count == static_cast<size_t>(max_rows)) {
                break;
            }
            if (row_count && !(row_count % 100) && qore_check_cancel(xsink, "JDBC columnar result fetch")) {
                return nullptr;
            }
        }
    }

    ReferenceHolder<QoreColumnarResult> rv(new QoreColumnarResult, xsink);
    for (size_t i = 0, e = cvec.size(); i < e; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "JDBC columnar result creation")) {
            return nullptr;
        }
        ValueHolder value(builders[i]->makeValue(xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        if (rv->addColumn(cvec[i].qname.c_str(), value.release(), builders[i]->getSchema(), xsink)) {
            return nullptr;
        }
    }
    return rv.release();
}

#endif

QoreHashNode* QoreJdbcStatement::getSingleRow(Env& env, ExceptionSink* xsink) {
    assert(rs);
    // make sure there is at least one row; if not, return NOTHING
    if (!next(env, xsink)) {
        return nullptr;
    }

    ReferenceHolder<QoreHashNode> rv(getSingleRowIntern(env, xsink), xsink);
    if (*xsink) {
        return nullptr;
    }

    // make sure there's not another row
    if (next(env, xsink)) {
        xsink->raiseException("JDBC-SELECT-ROW-ERROR", "SQL passed to selectRow() returned more than 1 row");
        return nullptr;
    }
    if (*xsink) {
        return nullptr;
    }

    return rv.release();
}

QoreHashNode* QoreJdbcStatement::getSingleRowIntern(Env& env, ExceptionSink* xsink) {
    if (!rs) {
        assert(results_done);
        xsink->raiseException("JDBC-RESULTSET-ERROR", "no current row: the result set has been read to the end");
        return nullptr;
    }
    // get the row to return
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    jint c = 0;
    for (auto& col : cvec) {
        ValueHolder val(getColumnValue(env, c + 1, col, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }

        HashAssignmentHelper hah(**rv, col.qname.c_str());
        hah.assign(val.release(), xsink);
        assert(!*xsink);
        ++c;
    }

    return rv.release();
}

QoreValue QoreJdbcStatement::getColumnValue(Env& env, int column, QoreJdbcColumn& col, ExceptionSink* xsink) {
    // get column value for this row
    jvalue jarg;
    jarg.i = column;
    LocalReference<jobject> val;
    switch (col.fetch) {
        case QoreJdbcColumn::Fetch::Timestamp:
            val = env.callObjectMethod(rs, Globals::methodResultSetGetTimestamp, &jarg);
            if (!val) {
                return &Null;
            }
            return jdbc_timestamp_to_qore(env, val);
        case QoreJdbcColumn::Fetch::OffsetDateTime:
            if (!col.no_get_object_as) {
                if (jdbc_get_object_as(env, rs, column, Globals::classOffsetDateTime, val)) {
                    break;
                }
                col.no_get_object_as = true;
            }
            {
                // a driver without getObject(int, Class) for the type: the string of the value has its offset
                LocalReference<jstring> str = env.callObjectMethod(rs, Globals::methodResultSetGetString, &jarg)
                    .as<jstring>();
                if (!str) {
                    return &Null;
                }
                Env::GetStringUtfChars chars(env, str);
                DateTimeNode* d = jdbc_parse_offset_timestamp(chars.c_str());
                if (d) {
                    return d;
                }
                // a time zone region instead of an offset: the point in time, in the current time zone
                val = env.callObjectMethod(rs, Globals::methodResultSetGetTimestamp, &jarg);
                if (!val) {
                    return &Null;
                }
                return jdbc_timestamp_to_qore(env, val);
            }
        case QoreJdbcColumn::Fetch::LocalDateTime:
            // a local date and time: its wall clock is kept whatever the time zones of Qore and of the JVM
            if (!col.no_get_object_as) {
                if (jdbc_get_object_as(env, rs, column, Globals::classLocalDateTime, val)) {
                    break;
                }
                col.no_get_object_as = true;
            }
            // a driver without it: the java.sql.Timestamp of getTimestamp() (getObject() gives Oracle's own class),
            // whose local time (toString()) is the value's in the JVM's time zone; a time in the hour skipped when
            // daylight saving time starts in that time zone is moved forward by the driver
            val = env.callObjectMethod(rs, Globals::methodResultSetGetTimestamp, &jarg);
            break;
        case QoreJdbcColumn::Fetch::LocalTime:
        case QoreJdbcColumn::Fetch::OffsetTime:
            if (!col.no_get_object_as && jdbc_get_object_as(env, rs, column,
                    col.fetch == QoreJdbcColumn::Fetch::LocalTime
                    ? Globals::classLocalTime : Globals::classOffsetTime, val)) {
                break;
            }
            col.no_get_object_as = true;
            val = env.callObjectMethod(rs, Globals::methodResultSetGetObject, &jarg);
            break;
        case QoreJdbcColumn::Fetch::String:
            val = env.callObjectMethod(rs, Globals::methodResultSetGetString, &jarg);
            break;
        case QoreJdbcColumn::Fetch::Object:
            val = env.callObjectMethod(rs, Globals::methodResultSetGetObject, &jarg);
            // PostgreSQL's 'infinity' and '-infinity'
            if (val && (col.ctype == Globals::typeTimestamp || col.ctype == Globals::typeDate
                    || col.ctype == Globals::typeTimestampWithTimezone)
                    && env.isInstanceOf(val, Globals::classUtilDate)) {
                int64 ms = env.callLongMethod(val, Globals::methodUtilDateGetTime, nullptr);
                if (ms == JDBC_PG_DATE_POSITIVE_INFINITY || ms == JDBC_PG_DATE_NEGATIVE_INFINITY) {
                    return jdbc_pg_infinity(ms == JDBC_PG_DATE_POSITIVE_INFINITY, col);
                }
            }
            break;
        case QoreJdbcColumn::Fetch::Blob:
        case QoreJdbcColumn::Fetch::Clob:
            val = env.callObjectMethod(rs, Globals::methodResultSetGetObject, &jarg);
            if (!val) {
                return &Null;
            }
            return jdbc_lob_value(env, val, conn->getProgram(), conn->getNumericOption(), conn->getLobMaxSize(),
                xsink);
    }
    if (!val) {
        return &Null;
    }
    // return Qore value
    ValueHolder rv(JavaToQore::convertToQore(val.release(), conn->getProgram(), false, conn->getNumericOption()),
        xsink);
    // strip trailing spaces in CHAR columns if necessary
    if (col.strip && rv->getType() == NT_STRING) {
        QoreStringNodeValueHelper str(*rv);
        QoreStringNode* trimmed = new QoreStringNode(**str);
        trimmed->trim_trailing(' ');
        rv = trimmed;
    }
    return rv.release();
}

int QoreJdbcStatement::rowsAffected() const {
    if (do_batch_execute) {
        return batch_rows_affected;
    }
    return update_count_total;
}

int QoreJdbcStatement::parse(QoreString* str, const QoreListNode* args, ExceptionSink* xsink) {
    char quote = 0;
    const char *p = str->c_str();
    QoreString tmp;
    int index = 0;
    SQLCommentType comment = ESCT_NONE;
    setParams(nullptr, xsink);
    bind_size = 0;

    while (*p) {
        if (!quote) {
            if (comment == ESCT_NONE) {
                if ((*p) == '-' && (*(p+1)) == '-') {
                    comment = ESCT_LINE;
                    p += 2;
                    continue;
                }

                if ((*p) == '/' && (*(p+1)) == '*') {
                    comment = ESCT_BLOCK;
                    p += 2;
                    continue;
                }
            } else {
                if (comment == ESCT_LINE) {
                    if ((*p) == '\n' || ((*p) == '\r')) {
                        comment = ESCT_NONE;
                    }
                    ++p;
                    continue;
                }

                assert(comment == ESCT_BLOCK);
                if ((*p) == '*' && (*(p+1)) == '/') {
                    comment = ESCT_NONE;
                    p += 2;
                    continue;
                }

                ++p;
                continue;
            }

            if ((*p) == '%' && (p == str->c_str() || !isalnum(*(p-1)))) { // Found value marker.
                int offset = p - str->c_str();

                ++p;
                QoreValue v = args ? args->retrieveEntry(index++) : QoreValue();
                if ((*p) == 'd') {
                    DBI_concat_numeric(&tmp, v);
                    str->replace(offset, 2, tmp.c_str());
                    p = str->c_str() + offset + tmp.strlen();
                    tmp.clear();
                    continue;
                }
                if ((*p) == 's') {
                    if (DBI_concat_string(&tmp, v, xsink)) {
                        return -1;
                    }
                    str->replace(offset, 2, tmp.c_str());
                    p = str->c_str() + offset + tmp.strlen();
                    tmp.clear();
                    continue;
                }
                if ((*p) != 'v') {
                    xsink->raiseException("JDBC-PARSE-ERROR", "invalid value specification (expecting '%%v' or "
                        "'%%d', got %%%c)", *p);
                    return -1;
                }
                ++p;
                if (isalpha(*p)) {
                    xsink->raiseException("JDBC-PARSE-ERROR", "invalid value specification (expecting '%%v' or "
                        "'%%d', got %%v%c*)", *p);
                    return -1;
                }

                str->replace(offset, 2, "?");
                p = str->c_str() + offset + 1;
                ++bind_size;
                if (!params) {
                    params = new QoreListNode(autoTypeInfo);
                }
                params->push(v.refSelf(), xsink);
                continue;
            }

            // Allow escaping of '%' characters.
            if ((*p) == '\\' && (*(p+1) == ':' || *(p+1) == '%')) {
                str->splice(p - str->c_str(), 1, xsink);
                p += 2;
                continue;
            }
        }

        if (((*p) == '\'') || ((*p) == '\"')) {
            if (!quote) {
                quote = *p;
            } else if (quote == (*p)) {
                quote = 0;
            }
            ++p;
            continue;
        }

        ++p;
    }

    return 0;
}

int QoreJdbcStatement::bindIntern(Env& env, const QoreListNode* args, ExceptionSink* xsink) {
    size_t count = args ? args->size() : 0;
    // ignore excess arguments
    if (count > bind_size) {
        count = bind_size;
    }
    for (unsigned int i = 0; i < count; ++i) {
        QoreValue arg = args->retrieveEntry(i);
        if (bindParamSingleValue(env, i + 1, arg, xsink)) {
            return -1;
        }
    }
    // bind excess positions with NULL
    for (unsigned i = count; i < bind_size; ++i) {
        if (bindParamSingleValue(env, i + 1, QoreValue(), xsink)) {
            return -1;
        }
    }

    return 0;
}

int QoreJdbcStatement::bindParamSingleValue(Env& env, int column, QoreValue arg, ExceptionSink* xsink) {
    std::vector<jvalue> jargs(2);
    jargs[0].i = column;

    switch (arg.getType()) {
        case NT_NULL:
        case NT_NOTHING: {
            jargs[1].i = Globals::typeNull;
            env.callVoidMethod(stmt, Globals::methodPreparedStatementSetNull, &jargs[0]);
            break;
        }

        case NT_INT: {
            int64 i = arg.getAsBigInt();
            // an integer is bound as an INTEGER or a BIGINT: setByte() binds a TINYINT, which is unsigned on SQL
            // Server (-1 is stored as 255), and setShort() a SMALLINT, whose range is no reason to narrow the value's
            // type for the server
            if (i <= 2147483647 && i >= -2147483648) {
                jargs[1].i = (int32_t)i;
                env.callVoidMethod(stmt, Globals::methodPreparedStatementSetInt, &jargs[0]);
            } else {
                jargs[1].j = i;
                env.callVoidMethod(stmt, Globals::methodPreparedStatementSetLong, &jargs[0]);
            }
            break;
        }

        case NT_FLOAT: {
            jargs[1].d = arg.getAsFloat();
            env.callVoidMethod(stmt, Globals::methodPreparedStatementSetDouble, &jargs[0]);
            break;
        }

        case NT_BOOLEAN: {
            jargs[1].z = arg.getAsBool();
            env.callVoidMethod(stmt, Globals::methodPreparedStatementSetBoolean, &jargs[0]);
            break;
        }

        case NT_STRING: {
            // the string can be in any encoding, and have NUL characters
            QoreStringValueHelper str(arg);
            LocalReference<jstring> jstr = env.newString(**str);
            jargs[1].l = jstr;
            env.callVoidMethod(stmt, Globals::methodPreparedStatementSetString, &jargs[0]);
            break;
        }

        case NT_BINARY: {
            LocalReference<jbyteArray> array = QoreToJava::makeByteArray(env, *arg.get<const BinaryNode>());
            jargs[1].l = array;
            env.callVoidMethod(stmt, Globals::methodPreparedStatementSetBytes, &jargs[0]);
            break;
        }

        case NT_DATE: {
            const DateTimeNode* dt = arg.get<const DateTimeNode>();
            jvalue jarg;
            int64 epoch_s = dt->getEpochSecondsUTC();
            int us = dt->getMicrosecond();
            // set milliseconds from seconds value
            jarg.j = epoch_s * 1000;
            LocalReference<jobject> ts = env.newObject(Globals::classTimestamp, Globals::ctorTimestamp, &jarg);
            // set nanoseconds
            jint ns = us * 1000;
            jarg.i = ns;
            env.callVoidMethod(ts, Globals::methodTimestampSetNanos, &jarg);
            // bind timestamp value
            jargs[1].l = ts;
            env.callVoidMethod(stmt, Globals::methodPreparedStatementSetTimestamp, &jargs[0]);
            break;
        }

        case NT_NUMBER: {
            LocalReference<jobject> num = QoreToJava::makeBigDecimal(env, *arg.get<const QoreNumberNode>());
            jargs[1].l = num;
            env.callVoidMethod(stmt, Globals::methodPreparedStatementSetBigDecimal, &jargs[0]);
            break;
        }

        default:
            xsink->raiseException("JDBC-BIND-ERROR", "do not know how to bind arguments of type '%s'",
                arg.getFullTypeName());
            return -1;
    }

    return 0;
}

int QoreJdbcStatement::bindInternArray(Env& env, const QoreListNode* args, ExceptionSink* xsink) {
    // Check that enough parameters were passed for binding.
    size_t count = args ? args->size() : 0;
    if (bind_size != count) {
        xsink->raiseException("JDBC-BIND-ERROR",
            "mismatch between the parameter list size and number of parameters in the SQL command; %lu "
            "required, %lu passed", bind_size, args->size());
        return -1;
    }

    return bindInternArrayBatch(env, args, xsink);
#if 0
    if (conn->areArraysSupported(env)) {
        return bindInternArrayNative(env, args, xsink);
    } else {
        return bindInternArrayBatch(env, args, xsink);
    }
#endif
}

#if 0
const char* QoreJdbcStatement::getArrayBindType(const QoreListNode* l) const {
    ConstListIterator i(l);
    while (i.next()) {
        switch (i.getValue().getType()) {
            case NT_NOTHING:
            case NT_NULL:
                break;

            case NT_INT:
                return "int";

            case NT_FLOAT:
                return "double";

            case NT_NUMBER:
                return "numeric";

            case NT_STRING:
                return "varchar";

            case NT_BOOLEAN:
                return "boolean";

            case NT_DATE:
                return "timestamp";

            case NT_BINARY:
                return "blob";

            default:
                return i.getValue().getTypeName();
        }
    }

    return "null";
}

int QoreJdbcStatement::bindInternArrayNative(Env& env, const QoreListNode* args, ExceptionSink* xsink) {
    size_t count = args ? args->size() : 0;
    for (unsigned int i = 0; i < count; ++i) {
        QoreValue arg = args->retrieveEntry(i);

        if (arg.getType() != NT_LIST) {
            if (bindParamSingleValue(env, i + 1, arg, xsink)) {
                return -1;
            }
            continue;
        }

        const char* bind_type = getArrayBindType(arg.get<const QoreListNode>());
        printd(0, "QoreJdbcStatement::bindInternArray() binding array of SQL type '%s'\n", bind_type);

        std::vector<jvalue> jargs(2);
        LocalReference<jstring> jurl = env.newString(bind_type);
        jargs[0].l = jurl;
        LocalReference<jobject> array_arg = QoreToJava::toAnyObject(env, arg, conn->getQoreJniContext());
        jargs[1].l = array_arg;
        LocalReference<jobject> array = env.callObjectMethod(conn->getConnectionObject(),
            Globals::methodConnectionCreateArrayOf, &jargs[0]);
        jargs[0].l = array;
        env.callVoidMethod(stmt, Globals::methodPreparedStatementSetArray, &jargs[0]);
    }

    return 0;
}
#endif

int QoreJdbcStatement::bindInternArrayBatch(Env& env, const QoreListNode* args, ExceptionSink* xsink) {
    do_batch_execute = true;
    size_t list_size = array_bind_size;
    size_t arg_count = args ? args->size() : 0;

    // Validate every array before queuing anything, including when the first array is empty.
    for (size_t j = 0; j < arg_count; ++j) {
        if (j && !(j % 100) && qore_check_cancel(xsink, "JDBC batch bind validation")) {
            return -1;
        }
        QoreValue arg = args->retrieveEntry(j);
        if (arg.getType() == NT_LIST && arg.get<const QoreListNode>()->size() != list_size) {
            xsink->raiseException("JDBC-BIND-ERROR", "the array size for bind argument %zu (starting from 1) "
                "is %zu which is inconsistent with the detected array size %zu. All array bind arguments "
                "must have the same array / list size.", j + 1, arg.get<const QoreListNode>()->size(), list_size);
            return -1;
        }
    }

    for (size_t i = 0; i < list_size; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "JDBC batch binding")) {
            return -1;
        }
        for (unsigned int j = 0; j < arg_count; ++j) {
            if (j && !(j % 10) && qore_check_cancel(xsink, "JDBC batch parameter binding")) {
                return -1;
            }
            QoreValue arg = args->retrieveEntry(j);
            // get value to bind from the list if necessary
            if (arg.getType() == NT_LIST) {
                const QoreListNode* l = arg.get<const QoreListNode>();
                arg = l->retrieveEntry(i);
            }
            if (bindParamSingleValue(env, j + 1, arg, xsink)) {
                return -1;
            }
        }
        env.callVoidMethod(stmt, Globals::methodPreparedStatementAddBatch, nullptr);
    }
    return 0;
}

}

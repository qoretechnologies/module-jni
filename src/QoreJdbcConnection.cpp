/* -*- indent-tabs-mode: nil -*- */
/*
    QoreJdbcConnection.cpp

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

#include "QoreJdbcConnection.h"
#include "QoreJdbcStatement.h"
#include "QoreJdbcDriver.h"
#include "QoreJdbcUrlPolicy.h"
#include "LocalReference.h"
#include "Globals.h"
#include "QoreToJava.h"
#include "Env.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <utility>
#include <vector>

namespace jni {

//! Returns a Java string of a connection value of the datasource (ex: the user name)
/** The datasource keeps its connection values as the bytes that it was given, which are converted from the
    datasource's encoding (the default encoding unless one was set for it) to UTF-8

    @throw XsinkException the value cannot be converted
*/
static LocalReference<jstring> ds_string(Env& env, const Datasource* ds, const std::string& val) {
    const QoreEncoding* enc = ds->getQoreEncoding();
    return env.newString(QoreString(val.data(), val.size(), enc ? enc : QCS_DEFAULT));
}

static void set_prop(Env& env, LocalReference<jobject>& props, const char* prop, const Datasource* ds,
        const std::string& val) {
    std::vector<jvalue> jargs(2);

    LocalReference<jstring> jprop = env.newString(prop);
    jargs[0].l = jprop;
    LocalReference<jstring> jval = ds_string(env, ds, val);
    jargs[1].l = jval;
    LocalReference<jobject> ignore = env.callObjectMethod(props, Globals::methodPropertiesSetProperty, &jargs[0]);
}

//! The masked form of a secret in the text of an exception (qore#7344)
static constexpr const char* JDBC_MASK = "****";

//! The shortest secret that is masked wherever it is in the text of an exception; a shorter one (ex: a short
//! password) is masked only where it is not next to an ASCII letter or digit, so that it is not masked in words that
//! contain it (ex: a password "p" in "SQLException")
static constexpr size_t JDBC_MASK_ANYWHERE_MIN = 6;

//! A secret of a connection and the text that replaces it in the text of an exception
typedef std::pair<std::string, std::string> jdbc_secret_t;

//! A list of secrets of a connection
typedef std::vector<jdbc_secret_t> jdbc_secret_list_t;

//! Returns a connection value of the datasource in UTF-8: in the datasource's encoding, as it is passed to Java
/** a value that cannot be converted is returned as it is
*/
static std::string ds_utf8(const Datasource* ds, const std::string& val) {
    const QoreEncoding* enc = ds->getQoreEncoding();
    if (!enc) {
        enc = QCS_DEFAULT;
    }
    if (enc == QCS_UTF8 || val.empty()) {
        return val;
    }
    QoreString str(val.data(), val.size(), enc);
    ExceptionSink xsink;
    TempEncodingHelper utf8(str, QCS_UTF8, &xsink);
    if (xsink) {
        xsink.clear();
        return val;
    }
    return std::string(utf8->c_str(), utf8->size());
}

//! Returns a string with its percent-encoded bytes decoded
static std::string jdbc_percent_decode(const std::string& str) {
    std::string rv;
    rv.reserve(str.size());
    for (size_t i = 0; i < str.size(); ++i) {
        if (str[i] == '%' && i + 2 < str.size() && isxdigit(static_cast<unsigned char>(str[i + 1]))
            && isxdigit(static_cast<unsigned char>(str[i + 2]))) {
            rv += static_cast<char>(std::stoi(str.substr(i + 1, 2), nullptr, 16));
            i += 2;
        } else {
            rv += str[i];
        }
    }
    return rv;
}

//! Adds a credential value of a URL and its percent-decoded form to the secrets
static void jdbc_add_credential(jdbc_secret_list_t& secrets, const std::string& val) {
    if (val.empty()) {
        return;
    }
    secrets.emplace_back(val, JDBC_MASK);
    std::string decoded = jdbc_percent_decode(val);
    if (!decoded.empty() && decoded != val) {
        secrets.emplace_back(decoded, JDBC_MASK);
    }
    // the form decoding of java.net.URLDecoder, which also gives "+" as a space
    if (val.find('+') != std::string::npos) {
        std::string spaced = val;
        std::replace(spaced.begin(), spaced.end(), '+', ' ');
        std::string form_decoded = jdbc_percent_decode(spaced);
        if (form_decoded != decoded) {
            secrets.emplace_back(std::move(form_decoded), JDBC_MASK);
        }
    }
}

//! Returns true if the name of a URL property is the name of a property whose value is a secret
static bool jdbc_is_secret_property(std::string name) {
    std::transform(name.begin(), name.end(), name.begin(),
        [](unsigned char c) { return static_cast<char>(tolower(c)); });
    // names that contain one of these
    static const char* const words[] = {"pass", "pwd", "secret", "token", "credential", "apikey", "api_key",
        "accesskey", "access_key", "privatekey", "private_key", "pvtkey", "sslkey", "jwt", "sharedaccesssignature"};
    for (const char* word : words) {
        if (name.find(word) != std::string::npos) {
            return true;
        }
    }
    // names that are one of these
    return name == "sas" || name == "auth";
}

//! Adds a JDBC URL, its forms and the credentials in it to the secrets of a connection
/** @param secrets the list to add to
    @param str the URL as it was configured, with or without the \c jdbc: prefix, in UTF-8
*/
static void jdbc_add_url_secrets(jdbc_secret_list_t& secrets, const std::string& str) {
    if (str.empty()) {
        return;
    }
    // the URL as it is passed to the driver manager (see QoreJdbcConnection::connect())
    std::string url = !str.rfind("jdbc:", 0) ? str : "jdbc:" + str;
    // the "jdbc:<subprotocol>:" prefix, which is kept in the masked form
    size_t pos = url.find(':', 5);
    std::string prefix = pos == std::string::npos ? std::string("jdbc:") : url.substr(0, pos + 1);
    secrets.emplace_back(url, prefix + JDBC_MASK);
    // the URL without "jdbc:"
    secrets.emplace_back(url.substr(5), prefix.substr(5) + JDBC_MASK);
    if (str != url && str != url.substr(5)) {
        secrets.emplace_back(str, JDBC_MASK);
    }

    // the password in the user info of an authority: "//user:password@host"
    for (size_t start = url.find("//"); start != std::string::npos; start = url.find("//", start + 2)) {
        size_t end = url.find_first_of("/?;#", start + 2);
        std::string authority = url.substr(start + 2, end == std::string::npos ? std::string::npos
            : end - start - 2);
        size_t at = authority.rfind('@');
        if (at == std::string::npos) {
            continue;
        }
        size_t colon = authority.find(':');
        if (colon != std::string::npos && colon < at) {
            jdbc_add_credential(secrets, authority.substr(colon + 1, at - colon - 1));
        }
    }

    // an Oracle-style "user/password@" after the last ':' before the first '@' (ex:
    // "jdbc:oracle:thin:scott/password@host:1521:sid")
    {
        size_t at = url.find('@');
        if (at != std::string::npos) {
            size_t colon = url.rfind(':', at);
            if (colon != std::string::npos && colon >= 4) {
                std::string cred = url.substr(colon + 1, at - colon - 1);
                size_t slash = cred.find('/');
                if (slash != std::string::npos && slash > 0 && cred.find_first_of(";?&=") == std::string::npos) {
                    jdbc_add_credential(secrets, cred.substr(slash + 1));
                }
            }
        }
    }

    // the values of properties whose name is the name of a secret: "password=value" after one of ";&?:,(" or a space;
    // a value in braces (ex: "password={a;b}") ends with the closing brace
    for (size_t eq = url.find('='); eq != std::string::npos; eq = url.find('=', eq + 1)) {
        size_t kstart = eq;
        while (kstart > 0) {
            unsigned char c = url[kstart - 1];
            if (!isalnum(c) && c != '_' && c != '.' && c != '-') {
                break;
            }
            --kstart;
        }
        if (kstart == eq || (kstart > 0 && (!url[kstart - 1] || !strchr(";&?:,( \t/", url[kstart - 1])))) {
            continue;
        }
        if (!jdbc_is_secret_property(url.substr(kstart, eq - kstart))) {
            continue;
        }
        size_t vstart = eq + 1;
        size_t vend;
        if (vstart < url.size() && url[vstart] == '{') {
            size_t close = url.find('}', vstart);
            vend = close == std::string::npos ? url.size() : close + 1;
            // the value in the braces too
            jdbc_add_credential(secrets, close == std::string::npos ? url.substr(vstart + 1)
                : url.substr(vstart + 1, close - vstart - 1));
        } else {
            vend = url.find_first_of(";&,) \t", vstart);
            if (vend == std::string::npos) {
                vend = url.size();
            }
        }
        jdbc_add_credential(secrets, url.substr(vstart, vend - vstart));
    }
}

//! Returns true if \a secret is at \a pos in \a text; ASCII letters are matched in any case
static bool jdbc_match_at(const char* text, size_t len, size_t pos, const std::string& secret) {
    if (secret.size() > len - pos) {
        return false;
    }
    for (size_t i = 0; i < secret.size(); ++i) {
        if (tolower(static_cast<unsigned char>(text[pos + i])) != tolower(static_cast<unsigned char>(secret[i]))) {
            return false;
        }
    }
    return true;
}

void QoreJdbcSecretMasker::addUsedUrl(const std::string& used) {
    if (used.empty() || std::find(used_urls.begin(), used_urls.end(), used) != used_urls.end()) {
        return;
    }
    if (used_urls.size() == 16) {
        used_urls.erase(used_urls.begin());
    }
    used_urls.push_back(used);
}

bool QoreJdbcSecretMasker::maskText(QoreString& text) const {
    if (text.empty()) {
        return false;
    }
    jdbc_secret_list_t secrets;
    // the url option, in UTF-8, or the database name if there is no url option, as connect() uses them: a database
    // name that the url option overrides is often a placeholder (ex: "ignored") that is not masked
    if (!url.empty()) {
        jdbc_add_url_secrets(secrets, url);
    } else {
        jdbc_add_url_secrets(secrets, ds_utf8(ds, ds->getDBNameStr()));
    }
    // the URLs that the connection used, which an open Java connection can still name
    for (const std::string& used : used_urls) {
        jdbc_add_url_secrets(secrets, used);
    }
    // the password of the datasource, which is passed to the driver as a property
    {
        std::string pass = ds_utf8(ds, ds->getPasswordStr());
        if (!pass.empty()) {
            secrets.emplace_back(std::move(pass), JDBC_MASK);
        }
    }
    if (secrets.empty()) {
        return false;
    }
    // the longest first, so that the URL is replaced with its masked form before the credentials in it
    std::stable_sort(secrets.begin(), secrets.end(), [](const jdbc_secret_t& a, const jdbc_secret_t& b) {
        return a.first.size() > b.first.size();
    });

    // one pass over the text: a replacement is not searched again
    const char* p = text.c_str();
    size_t len = text.size();
    QoreString rv(text.getEncoding());
    bool masked = false;
    size_t pos = 0;
    size_t copied = 0;
    while (pos < len) {
        const jdbc_secret_t* match = nullptr;
        for (const jdbc_secret_t& secret : secrets) {
            if (!secret.first.empty() && jdbc_match_at(p, len, pos, secret.first)
                && (secret.first.size() >= JDBC_MASK_ANYWHERE_MIN
                    || ((!pos || !isalnum(static_cast<unsigned char>(p[pos - 1])))
                        && (pos + secret.first.size() == len
                            || !isalnum(static_cast<unsigned char>(p[pos + secret.first.size()])))))) {
                match = &secret;
                break;
            }
        }
        if (!match) {
            ++pos;
            continue;
        }
        rv.concat(p + copied, pos - copied);
        rv.concat(match->second.c_str(), match->second.size());
        pos += match->first.size();
        copied = pos;
        masked = true;
    }
    if (!masked) {
        return false;
    }
    rv.concat(p + copied, len - copied);
    text.set(rv);
    return true;
}

QoreJdbcConnection::QoreJdbcConnection(Datasource* ds, std::shared_ptr<QoreJdbcSecretMasker> masker,
        ExceptionSink* xsink) : ds(ds), masker(std::move(masker)) {
    assert(this->masker);
    assert(pgm.get());
    // the secrets of the connection are masked in the text of the Java exceptions raised while it is opened by the
    // helper of the caller, jdbc_open(), which shares the masker (qore#7344)
    // before the options are processed: the classpath option loads jars and instantiates the JDBC drivers in them
    if (checkSandbox(xsink)) {
        return;
    }
    // the Program is used while the connection is opened, from before its jni data is looked up, so that its teardown
    // waits for the connection to be opened; a Program whose teardown has marked its state deleted (ex: a connection
    // opened in the context of a deleted Program) is not used (qore#7665)
    QoreJdbcProgramUse use;
    try {
        if (!Jvm::isForkedChild()) {
            pgm_state = QoreJdbcProgramState::get(pgm.get());
        }
        if (!useProgram(use)) {
            xsink->raiseException("JDBC-CONNECTION-ERROR", "the Program that opens the jdbc connection has been "
                "deleted; the connection cannot be opened");
            return;
        }
    } catch (std::exception& e) {
        // no C++ exception may reach libqore, which calls the driver
        xsink->raiseException("JDBC-CONNECTION-ERROR", "error taking the Program of the jdbc connection: %s",
            e.what());
        if (pgm_state) {
            // best effort: if the state cannot be discarded, its registry entry stays until the process ends
            try {
                use.reset();
                QoreJdbcProgramState::discardUnused(pgm.get(), pgm_state);
            } catch (std::exception& e) {
                xsink->raiseException("JDBC-CONNECTION-ERROR", "error releasing the Program of the jdbc connection: "
                    "%s", e.what());
            }
        }
        return;
    }
    try {
        jpc = JniExternalProgramData::getCreateJniProgramData(pgm.get());
    } catch (jni::Exception& e) {
        e.convert(xsink);
        // the state of a Program that has no jni data, which would unregister it, is not kept; the use is released
        // first
        use.reset();
        if (pgm_state) {
            QoreJdbcProgramState::discardUnused(pgm.get(), pgm_state);
        }
        return;
    }
    assert(jpc);

    // Parse options passed through the datasource.
    if (parseOptions(xsink)) {
        return;
    }

    Env env;
    if (connect(env, xsink)) {
        assert(*xsink);
        return;
    }

    // determine DB type
    LocalReference<jobject> md;
    try {
        md = env.callObjectMethod(connection, Globals::methodConnectionGetMetaData, nullptr);
    } catch (jni::Exception& e) {
        e.convert(xsink);
        QoreCancelDeferralHelper cancel_deferral;
        try {
            close(env);
        } catch (jni::Exception& close_error) {
            close_error.convert(xsink);
        }
        return;
    }
    if (!md) {
        return;
    }

#if 0
    LocalReference<jstring> str = env.callObjectMethod(md,
        Globals::methodDatabaseMetaDataGetDatabaseProductName, nullptr).as<jstring>();
    if (str) {
        Env::GetStringUtfChars jname(env, str);
        QoreString product_name(jname.c_str());
        product_name.tolwr();
        if (product_name.startsWith("oracle")) {
            dbtype = DBT_ORACLE;
            array_support = DAS_SUPPORTED;
            LocalReference<jclass> cls = env.callObjectMethod(connection, Globals::methodObjectGetClass, nullptr)
                .as<jclass>();
            methodOracleConnectionCreateOracleArray = env.getMethod(cls, "createOracleArray",
                "(Ljava/lang/String;Ljava/lang/Object;)Ljava/sql/Array;");
        }
    }
#endif
}

QoreJdbcConnection::~QoreJdbcConnection() {
    assert(!connection);
}

bool QoreJdbcConnection::useProgram(QoreJdbcProgramUse& use) const {
    QoreProgram* p = pgm.get();
    assert(p);
    // the dependency reference keeps the Program allocated, so its address names no other Program: a thread that runs
    // in it keeps its data, as its teardown destroys the data only once no other thread is in it (its own destructors
    // run in the thread that deletes it, before the data is destroyed).  A thread can also have the Program as its
    // current Program without having entered it (counted as one of its threads): while a Program is parsed, for
    // metadata lookups, and with QoreProgramContextHelper; the teardown does not wait for such a thread.  None of
    // them makes a jdbc operation, and code that runs in the Program, which a jdbc operation is called from, has
    // entered it, so such a thread does not reach this shortcut in practice
    if (p == ::getProgram()) {
        return true;
    }
    // Java cannot be used in a child process created with fork(), and a thread of the parent can have held the
    // state's lock when the process was created: the operation fails in Java, as it did before; no state is taken in
    // the child
    if (Jvm::isForkedChild()) {
        return true;
    }
    assert(pgm_state);
    // the cleanup callback of the Program's teardown marks the state deleted and waits for the uses held by other
    // threads before the data is destroyed
    return use.acquire(pgm_state);
}

namespace {
//! the states of the Programs that opened jdbc connections, by Program id; created on first use and never destroyed,
//! as the cleanup callback of a Program deleted during the process's static destruction can use it
struct QoreJdbcProgramStateRegistry {
    std::mutex lock;
    std::map<qore_program_id_t, std::shared_ptr<QoreJdbcProgramState>> map;
};

QoreJdbcProgramStateRegistry& jdbc_program_states() {
    static QoreJdbcProgramStateRegistry& reg = *new QoreJdbcProgramStateRegistry;
    return reg;
}
}  // namespace

std::shared_ptr<QoreJdbcProgramState> QoreJdbcProgramState::get(QoreProgram* pgm) {
    QoreJdbcProgramStateRegistry& reg = jdbc_program_states();
    std::lock_guard<std::mutex> guard(reg.lock);
    std::shared_ptr<QoreJdbcProgramState>& entry = reg.map[pgm->getProgramId()];
    if (!entry) {
        entry = std::make_shared<QoreJdbcProgramState>();
    }
    return entry;
}

void QoreJdbcProgramState::programDeleted(QoreProgram* pgm) {
    // in a child process created with fork(), no thread uses Java, and a thread of the parent can have held a lock
    if (Jvm::isForkedChild()) {
        return;
    }
    std::shared_ptr<QoreJdbcProgramState> state;
    {
        QoreJdbcProgramStateRegistry& reg = jdbc_program_states();
        std::lock_guard<std::mutex> guard(reg.lock);
        auto i = reg.map.find(pgm->getProgramId());
        if (i != reg.map.end()) {
            state = i->second;
        } else if (JniExternalProgramData::hasProgramData(pgm)) {
            // the state stays registered, deleted, until the Program's jni data is destroyed, so that a connection
            // that the Program opens later is refused to other threads
            state = std::make_shared<QoreJdbcProgramState>();
            reg.map[pgm->getProgramId()] = state;
        }
        // a Program without jni data and without a state has no connection; if it gets jni data later (its own
        // destructors run code in it), the destruction of the data marks the state (see programDataDestroyed())
    }
    if (state) {
        state->markDeleted();
    }
}

void QoreJdbcProgramState::programDataDestroyed(const QoreProgram* pgm) noexcept {
    if (Jvm::isForkedChild()) {
        return;
    }
    // called from a destructor: no exception may leave it (no memory is allocated here; a lock error is reported)
    jni_teardown_step("marking the jdbc connections of a Program deleted", [pgm] () {
        programDataDestroyedIntern(pgm);
    });
}

void QoreJdbcProgramState::programDataDestroyedIntern(const QoreProgram* pgm) {
    QoreJdbcProgramStateRegistry& reg = jdbc_program_states();
    qore_program_id_t id = pgm->getProgramId();
    std::shared_ptr<QoreJdbcProgramState> state;
    {
        std::lock_guard<std::mutex> guard(reg.lock);
        auto i = reg.map.find(id);
        if (i == reg.map.end()) {
            return;
        }
        state = i->second;
    }
    // the state of a connection opened after the cleanup callback (by the Program's own destructors) is marked here,
    // before the data is destroyed; a state that the callback marked is already deleted.  The state stays registered
    // while the uses are waited for, so that a connection opened meanwhile gets the deleted state
    state->markDeleted();
    std::lock_guard<std::mutex> guard(reg.lock);
    reg.map.erase(id);
}

void QoreJdbcProgramState::discardUnused(const QoreProgram* pgm, std::shared_ptr<QoreJdbcProgramState>& state) {
    QoreJdbcProgramStateRegistry& reg = jdbc_program_states();
    std::lock_guard<std::mutex> guard(reg.lock);
    auto i = reg.map.find(pgm->getProgramId());
    // released first: the state is discarded only if no other connection holds it and the Program has no jni data
    state.reset();
    if (i != reg.map.end() && i->second.use_count() == 1 && !JniExternalProgramData::hasProgramData(pgm)) {
        reg.map.erase(i);
    }
}

bool QoreJdbcProgramState::acquire() {
    std::lock_guard<std::mutex> guard(m);
    if (deleted) {
        return false;
    }
    ++users[q_gettid()];
    return true;
}

void QoreJdbcProgramState::release() {
    // a use held by the thread that created a child process with fork() is not released in the child: a thread of
    // the parent can have held the lock then, and no thread of the child waits for the use
    if (Jvm::isForkedChild()) {
        return;
    }
    std::lock_guard<std::mutex> guard(m);
    auto i = users.find(q_gettid());
    assert(i != users.end());
    if (!--i->second) {
        users.erase(i);
        if (deleted) {
            cv.notify_all();
        }
    }
}

void QoreJdbcProgramState::markDeleted() {
    int tid = q_gettid();
    std::unique_lock<std::mutex> guard(m);
    deleted = true;
    // an operation of another thread that uses the Program completes before its data is destroyed; an operation of
    // this thread that deletes the Program (ex: by releasing its last reference) is not waited for, as that would
    // never end
    auto done = [this, tid] () { return users.empty() || (users.size() == 1 && users.count(tid)); };
#ifdef DEBUG
    // a test can wait until the teardown has marked the state, and see whether it blocks for the operations of other
    // threads (see dbg_jni_jdbc_deleted_wait()): the wait is reported when this thread is about to block in it, with
    // the state's lock held, so it cannot have ended before an operation that it waits for has released its use
    bool reported = false;
    while (!done()) {
        if (!reported) {
            reported = true;
            dbg_jni_jdbc_deleted_wait_entered(true);
        }
        cv.wait(guard);
    }
    if (!reported) {
        dbg_jni_jdbc_deleted_wait_entered(false);
    }
#else
    cv.wait(guard, done);
#endif
}

int QoreJdbcConnection::reconnect(Env& env, ExceptionSink* xsink) {
    close(env);
#ifdef QORE_HAS_DBI_CHECK_RECONNECT
    // the reconnect is decided with the sandbox policies in force now, as an open of the connection would be
    // (qore#8669); a refused reconnect makes no connection, and the caller aborts the datasource so that its
    // next use reopens it through Datasource::open(), which checks it again; use a clean ExceptionSink
    {
        ExceptionSink check_xsink;
        if (qore_dbi_check_reconnect(ds, &check_xsink)) {
            xsink->assimilate(check_xsink);
            return -1;
        }
    }
#endif
    return connect(env, xsink);
}

#ifndef _QORE_HAS_SANDBOX_RESTRICTS_API
//! Returns true if the network policy of the manager restricts network access in any way
/** A manager that is attached to a Program does not restrict it by itself: an allow-all manager (the default network
    policy allows, and no host, range or port rule is set) restricts nothing, and Qorus attaches one to every trusted
    interface Program for interruptible I/O.  The network policy restricts if the default policy denies, or if any
    allowed IP range (which denies all other addresses), denied IP range or allowed port rule is set.  Allowed host
    names are not counted: they only matter with a default policy that denies.

    The policy is read from the configuration of the manager.  If the configuration cannot be read, the policy is
    assumed to restrict (fail closed).
*/
static bool network_policy_restricts(const QoreSandboxManager& manager) {
    ExceptionSink xsink;
    ReferenceHolder<QoreHashNode> config(manager.network().getConfiguration(&xsink), &xsink);
    if (xsink || !config) {
        xsink.clear();
        return true;
    }
    QoreValue policy = config->getKeyValue("default_policy");
    if (policy.getType() != NT_STRING) {
        return true;
    }
    QoreStringValueHelper policy_str(policy);
    if (policy_str->compare("allow")) {
        return true;
    }
    for (const char* key : {"allowed_ranges_count", "denied_ranges_count"}) {
        QoreValue count = config->getKeyValue(key);
        if (count.getType() != NT_INT || count.getAsBigInt()) {
            return true;
        }
    }
    QoreValue ports = config->getKeyValue("allowed_ports");
    if (ports.getType() != NT_LIST || ports.get<const QoreListNode>()->size()) {
        return true;
    }
    return false;
}
#endif

int QoreJdbcConnection::checkSandbox(ExceptionSink* xsink) {
    // the JDBC driver is uncontrolled Java code: it resolves and connects to its destinations in Java and discovers
    // some of them itself (failover hosts, redirects), so the sandbox network policy cannot be applied to them
    // (qore#5747), and it can do file I/O, start threads and allocate memory that no sandbox policy or limit applies
    // to
#ifdef _QORE_HAS_SANDBOX_RESTRICTS_API
    // the connection is refused unless the governing sandbox (resolved for a policy check, so a system-policy
    // capability of trusted code connects) trusts the code with uncontrolled APIs, whatever it restricts
    // (jni_sandbox_refuses_uncontrolled_code()); for a composition of sandboxes, every member must trust the code.
    // A Qore library that checks the destinations of connections refuses the driver first, whatever the trust, for a
    // connection chosen by code whose governing sandbox restricts network or filesystem access, as the driver cannot
    // report its destinations
    if (jni_sandbox_refuses_uncontrolled_code(QoreSandboxManagerHelper::Policy)) {
        xsink->raiseException("NETWORK-ACCESS-DENIED", "the jdbc driver cannot connect for code that a sandbox "
            "does not trust with uncontrolled APIs, because the JDBC driver is uncontrolled Java code: it resolves "
            "and connects to its destinations, and does its other I/O, in Java, where the sandbox policy and limits "
            "cannot be applied to it");
        return -1;
    }
#else
    // without the restriction API of sandboxes, which aggregates over the members of a composition of sandboxes, the
    // connection is refused for code that a network policy restricts.  A manager that restricts nothing (an allow-all
    // manager) is no restriction: the code is not governed by a policy, and the driver connects for it
    QoreSandboxManagerHelper governing(QoreSandboxManagerHelper::Policy);
    if (governing && network_policy_restricts(*governing.get())) {
        xsink->raiseException("NETWORK-ACCESS-DENIED", "the jdbc driver cannot connect for code that a sandbox "
            "network policy restricts, because the JDBC driver resolves and connects to its destinations in Java, "
            "where the sandbox network policy cannot be applied to them");
        return -1;
    }
#endif
    return 0;
}

//! Returns true if code that chose a value of a connection may not choose the destination of the jdbc driver
/** The code that chose the value is judged by the rule that checkSandbox() applies to the code that opens a connection:
    - code that its sandbox trusts with uncontrolled APIs (or that no sandbox governs) is not refused;
    - otherwise, with the sandbox API that has QoreSandboxManager::trustsUncontrolledApis(), it is refused whatever its
      sandbox restricts; without it, its policy manager decides: it is refused if the manager's network policy
      restricts;
    - without the sandbox trust API, code that is not trusted but has no policy manager is refused (fail closed)

    @param trusted true if the sandbox of the code trusts it with uncontrolled APIs, or no sandbox governs it
    @param mgr the policy manager of the code when it chose the value, or nullptr
*/
static bool jdbc_chooser_refused(bool trusted, const QoreSandboxManager* mgr) {
    if (trusted) {
        return false;
    }
#ifdef _QORE_HAS_SANDBOX_RESTRICTS_API
    return true;
#else
    return !mgr || network_policy_restricts(*mgr);
#endif
}

int QoreJdbcConnection::checkChoosers(bool& restricted, bool& own_values, ExceptionSink* xsink) {
    // the url option and the database name choose the destination of the connection and carry the driver properties
    // that make a JDBC driver instantiate classes, so they are judged by the code that set them, as the classpath
    // option is: trusted code that opens a datasource that sandboxed code configured is otherwise refused nothing.
    //
    // The parse options of the same code limit the connection to the allow-listed drivers and URLs (qore#7867): code
    // restricted from the filesystem, the network, external processes, uncontrolled APIs or embedded logic cannot
    // choose a driver that can reach them for it (an embedded database's files, code that its SQL defines).  The code
    // that opens the connection is not judged by them: a connection that trusted code chose is a capability that it
    // can lend to restricted code, which can also open it (a DatasourcePool grows on the thread that needs a
    // connection)
    //
    // A connection that sandboxed code chose also has only its own values: the login that the driver takes from the
    // process otherwise belongs to the host.  Parse options without a sandbox do not change that, and trusted code
    // that chose the connection in a system-policy call (SandboxManager::callWithSystemPolicy()) acts as the system
    // for its caller and is not sandboxed here; therefore the policy decides and not
    // QoreModuleCommandRestrictions::isSandboxed(), which sees a caller beyond that barrier
    restricted = false;
    own_values = false;
    const QoreParseOptions restricting_options(JDBC_RESTRICTING_OPTIONS);
#ifdef _QORE_HAS_DATASOURCE_CONNECT_CHOOSERS
    // the code that chose the connection (qore#6142): the creators of the datasource, the setters of the connection
    // values in use (also the database name), and the setter of the url option
    QoreDatasourceConnectChoosers choosers;
    if (ds->getConnectChoosers(choosers, xsink)) {
        return -1;
    }
    if (!db.empty() && ds->addOptionChooser(JDBC_OPT_URL, choosers, xsink) < 0) {
        return -1;
    }
    // a missing record is never a permission: a datasource always has a creator
    if (!choosers.size()) {
        restricted = true;
        own_values = true;
    }
    for (size_t i = 0, e = choosers.size(); i < e; ++i) {
        ReferenceHolder<QoreSandboxManager> mgr(choosers.getPolicyManagerRef(i), xsink);
        if (jdbc_chooser_refused(choosers.allowsUncontrolledApis(i), *mgr)) {
            xsink->raiseException("JNI-SANDBOX-ERROR", "the jdbc driver cannot connect to a destination that code "
                "chose that a sandbox does not trust with uncontrolled APIs (the code that created the datasource, or "
                "set its database name, connection values or '%s' option)", JDBC_OPT_URL);
            return -1;
        }
        QoreModuleCommandRestrictions r;
        // a missing record is not a permission
        bool known = choosers.getRestrictions(i, r);
        if (!known || r.hasAny(restricting_options)) {
            restricted = true;
        }
        // code that its sandbox trusts with uncontrolled APIs can read the values of the process itself, unless it is
        // restricted from the environment or from files
        const QoreParseOptions process_options(PO_NO_EXTERNAL_INFO | PO_NO_FILESYSTEM);
        if (!known || !choosers.allowsUncontrolledApis(i) || (*mgr && r.hasAny(process_options))) {
            own_values = true;
        }
#ifdef _QORE_HAS_DATASOURCE_CHOOSER_CALLER_DOMAINS
        // the domains of the code that the chooser acted for (qore#7910): library module code has no parse options
        // of its own, so a datasource that a library module creates or configures from a value that restricted code
        // gives is judged by the restricted code
        QoreParseOptions dom;
        known = choosers.getCallerDomainRestrictions(i, dom);
        if (!known || dom.hasAny(restricting_options)) {
            restricted = true;
        }
        if (!known || (*mgr && dom.hasAny(process_options))) {
            own_values = true;
        }
#endif
    }
#elif defined(_QORE_HAS_DATASOURCE_OPTION_RESTRICTIONS) && defined(QORE_JNI_HAS_COMMAND_CONTEXT)
    // the setter of the url option (qore#5741); the database name has no recorded setter with this Qore library, so
    // it is judged only by the code that opens the connection (checkSandbox())
    if (!db.empty()) {
        QoreModuleCommandRestrictions setter;
        if (ds->getOptionRestrictions(JDBC_OPT_URL, setter)) {
            ReferenceHolder<QoreSandboxManager> mgr(ds->getOptionPolicyManagerRef(JDBC_OPT_URL), xsink);
            // the setter is judged as the code that opens a connection is, for a policy check: a sandboxed setter
            // without a policy manager is trusted code that set the value under a system-policy barrier or
            // capability on behalf of a sandboxed caller, which is not refused, as the record of the code that chose a
            // connection does not refuse it either (QoreDatasourceConnectChoosers::allowsUncontrolledApis()); unlike
            // the classpath option, which is judged as a module command is, through a barrier; the setter's sandbox
            // was resolved for every purpose when it set the value, which sees a caller beyond a barrier, while its
            // policy manager stops at the barrier: trusted code of a Program whose sandbox trusts it, which set the
            // value inside a barrier for a caller that its sandbox does not trust, is trusted by its policy manager
            // and is not refused, as it would not be if it opened the connection itself
            bool trusted = !setter.isSandboxed() || !mgr;
#ifdef _QORE_HAS_SANDBOX_RESTRICTS_API
            if (!trusted) {
                trusted = mgr->trustsUncontrolledApis();
            }
#endif
            if (jdbc_chooser_refused(trusted, *mgr)) {
                xsink->raiseException("JNI-SANDBOX-ERROR", "the jdbc '%s' option chooses the destination of the "
                    "connection, which code that a sandbox does not trust with uncontrolled APIs cannot choose",
                    JDBC_OPT_URL);
                return -1;
            }
            restricted = setter.hasAny(restricting_options);
            // a setter that its sandbox does not trust was refused above
            own_values = *mgr && setter.hasAny(QoreParseOptions(PO_NO_EXTERNAL_INFO | PO_NO_FILESYSTEM));
        }
    }
    // this Qore library records no other code that chose the connection: it is judged by the code that opens it
    {
        QoreModuleCommandRestrictions caller = QoreModuleCommandRestrictions::getCallerRestrictions();
        if (caller.hasAny(restricting_options)) {
            restricted = true;
        }
        if (QoreSandboxManagerHelper(QoreSandboxManagerHelper::Policy)) {
            own_values = true;
        }
    }
#else
    // this Qore library records no code that chose the connection: it is judged by the code that opens it
    restricted = QoreReflectionCaller().getParseOptions().hasAny(restricting_options);
    own_values = (bool)QoreSandboxManagerHelper(QoreSandboxManagerHelper::Policy);
#endif
    return 0;
}

int QoreJdbcConnection::connect(Env& env, ExceptionSink* xsink) {
    assert(!connection);
    // also for a reconnect, which can be made for other code than the code that opened the connection
    bool restricted;
    bool own_values;
    if (checkSandbox(xsink) || checkChoosers(restricted, own_values, xsink)) {
        return -1;
    }
    if (no_process_defaults) {
        own_values = true;
    }
    if (own_values) {
        // only for the drivers on the list is it known what they take from the process
        restricted = true;
    }

    // get URL
    const std::string& str = db.empty() ? ds->getDBNameStr() : db;
    if (str.empty()) {
        xsink->raiseException("JDBC-CONNECTION-ERROR", "cannot build JDBC URL without a db name or 'url' connection "
            "option");
        return -1;
    }
    // the url option is in UTF-8, and the database name in the datasource's encoding (see ds_string())
    std::string url;
    // the drivers that may serve a connection that restricted code chose and its properties (qore#7867); no driver
    // classes if not restricted
    QoreJdbcRestrictedUrl allowed;
    const std::vector<std::string>& driver_classes = allowed.driver_classes;
    // no C++ exception may reach libqore, which calls the driver (ex: std::bad_alloc)
    try {
        url = !str.rfind("jdbc:", 0) ? str : "jdbc:" + str;
        if (restricted) {
            std::string error;
            if (!qore_jdbc_check_restricted_url(url, own_values, allowed, error)) {
                if (no_process_defaults) {
                    xsink->raiseException("JNI-SANDBOX-ERROR", "the jdbc driver connects with the '%s' option only "
                        "with an allow-listed client/server driver and URL: %s", JDBC_OPT_NO_PROCESS_DEFAULTS,
                        error.c_str());
                } else {
                    xsink->raiseException("JNI-SANDBOX-ERROR", "the jdbc driver cannot connect for code that chose "
                        "the connection and is sandboxed or restricted from the filesystem, the network, external "
                        "processes, uncontrolled APIs or embedded logic, except with an allow-listed client/server "
                        "driver and URL: %s", error.c_str());
                }
                return -1;
            }
            assert(!driver_classes.empty());
            // a driver takes the name of the system user of the process if there is none
            if (own_values && !qore_jdbc_check_own_login(allowed, !ds->getUsernameStr().empty(),
                !ds->getPasswordStr().empty(), error)) {
                xsink->raiseException("JNI-SANDBOX-ERROR", "%s for a connection that sandboxed code chose or that has "
                    "the '%s' option; set it in the datasource", error.c_str(), JDBC_OPT_NO_PROCESS_DEFAULTS);
                return -1;
            }
        }
    } catch (std::exception& e) {
        xsink->raiseException("JDBC-CONNECTION-ERROR", "error building the JDBC URL: %s", e.what());
        return -1;
    }

    // the URL is masked in the text of the Java exceptions of the connection also after the url option changes
    // (qore#7344)
    masker->addUsedUrl(db.empty() ? ds_utf8(ds, str) : str);

    printd(5, "QoreJdbcConnection::connect() using URL '%s' (jpc: %p: %x)\n", url.c_str(), jpc,
        env.callIntMethod(jpc->getClassLoader(), jni::Globals::methodObjectHashCode, nullptr));

    try {
        LocalReference<jobject> props = env.newObject(Globals::classProperties, Globals::ctorProperties, nullptr);
        // the properties that turn off the features of an allowed driver that reach local files or the credentials
        // of the host (qore#7867); before the user and password, which replace an empty one
        for (const auto& i : allowed.properties) {
            set_prop(env, props, i.first.c_str(), ds, i.second);
        }
        {
            const std::string& str = ds->getUsernameStr();
            if (!str.empty()) {
                set_prop(env, props, "user", ds, str);
            }
        }
        {
            const std::string& str = ds->getPasswordStr();
            if (!str.empty()) {
                set_prop(env, props, "password", ds, str);
            }
        }

        // use the dynamic API to ensure that the DriverManager.getConnection() call is made in the right context
        LocalReference<jstring> jurl = db.empty()
            ? ds_string(env, ds, url)
            : env.newString(url.c_str(), url.size());
        std::vector<jvalue> jargs(2);
        jargs[0].l = jurl;
        jargs[1].l = props;

        if (driver_classes.empty()) {
            connection = env.callStaticObjectMethod(jpc->getDynamicApi(), jpc->getGetConnectionMethodId(),
                &jargs[0]).makeGlobal();
        } else {
            // the connection is made with the driver that DriverManager selects for the URL, which must be one of
            // the expected classes, so that no other driver on the classpath that accepts the URL serves it
            LocalReference<jobjectArray> jclasses = env.newObjectArray(static_cast<jsize>(driver_classes.size()),
                Globals::classString);
            for (size_t i = 0, e = driver_classes.size(); i < e; ++i) {
                LocalReference<jstring> name = env.newString(driver_classes[i].c_str());
                env.setObjectArrayElement(jclasses, static_cast<jsize>(i), name);
            }
            jargs.resize(3);
            jargs[2].l = jclasses;
            connection = env.callStaticObjectMethod(jpc->getDynamicApi(),
                jpc->getGetRestrictedConnectionMethodId(), &jargs[0]).makeGlobal();
        }

        printd(5, "QoreJdbcConnection::connect() got connection: %p\n", (jobject)connection);

        // Qore starts transactions explicitly. Keep unallocated reads in auto-commit mode.
        // Reconnection before the first write must preserve an already requested transaction.
        jargs[0].z = !transaction;
        env.callVoidMethod(connection, Globals::methodConnectionSetAutoCommit, &jargs[0]);
    } catch (jni::Exception& e) {
        if (qore_check_cancel(xsink, "connecting to the JDBC server")) {
            e.ignore();
        } else {
            e.convert(xsink);
        }
        // A connection can exist even when setting its initial mode failed.
        QoreCancelDeferralHelper cancel_deferral;
        try {
            close(env);
        } catch (jni::Exception& close_error) {
            close_error.convert(xsink);
        }
        return -1;
    }
    if (qore_check_cancel(xsink, "connecting to the JDBC server")) {
        QoreCancelDeferralHelper cancel_deferral;
        try {
            close(env);
        } catch (jni::Exception& e) {
            e.convert(xsink);
        }
        return -1;
    }
    assert(!*xsink);
    return 0;
}

int QoreJdbcConnection::parseOptions(ExceptionSink* xsink) {
    ConstHashIterator hi(ds->getConnectOptions());
    // the name of the option is accepted in any case; if there are several, one true value is enough
    bool own_values = false;
    while (hi.next()) {
        //printd(5, "QoreJdbcConnection::parseOptions() this: %p '%s' = %s\n", this, hi.getKey(),
        //    hi.get().getFullTypeName());
        if (setOption(hi.getKey(), hi.get(), xsink)) {
            return -1;
        }
        if (!strcasecmp(hi.getKey(), JDBC_OPT_NO_PROCESS_DEFAULTS)) {
            own_values = own_values || no_process_defaults;
        }
    }
    no_process_defaults = own_values;
    return 0;
}

//! Reads a value of the no-process-defaults option
/** An option in a datasource string is text, which the conversions of Qore do not read as a boolean, so the text is read
    here; a value with no clear meaning is an error, as it would otherwise decide which login is used

    @param v the value: a boolean, 0 or 1, or one of these texts in any case: true, false, yes, no, on, off, 1, 0
    @param on set to the value of the option
    @param xsink exception sink

    @return 0 for OK, -1 if an exception was raised
*/
static int parse_no_process_defaults(const QoreValue& v, bool& on, ExceptionSink* xsink) {
    switch (v.getType()) {
        case NT_NOTHING:
            on = false;
            return 0;
        case NT_BOOLEAN:
            on = v.getAsBool();
            return 0;
        case NT_INT: {
            int64 i = v.getAsBigInt();
            if (!i || i == 1) {
                on = i;
                return 0;
            }
            break;
        }
        case NT_STRING: {
            QoreStringValueHelper text(v);
            QoreString str(**text);
            str.trim();
            for (const char* t : {"true", "yes", "on", "1"}) {
                if (!strcasecmp(str.c_str(), t)) {
                    on = true;
                    return 0;
                }
            }
            for (const char* t : {"false", "no", "off", "0"}) {
                if (!strcasecmp(str.c_str(), t)) {
                    on = false;
                    return 0;
                }
            }
            break;
        }
        default:
            break;
    }
    // the value is not shown, as it can be a part of a datasource string that was split in another way than intended
    xsink->raiseException("JDBC-OPTION-ERROR", "the value of the '%s' option must be a boolean or one of the texts "
        "true, false, yes, no, on, off, 1 and 0", JDBC_OPT_NO_PROCESS_DEFAULTS);
    return -1;
}

void QoreJdbcConnection::discardTransaction(Env& env, jobject closing, bool lost) {
    // one successful call is enough; with a driver that supports neither, the connection is only closed
    for (bool abort : {lost, !lost}) {
        try {
            if (abort) {
                LocalReference<jobject> executor = env.callStaticObjectMethod(Globals::classQoreJavaApi,
                    Globals::methodQoreJavaApiGetDirectExecutor, nullptr);
                jvalue arg{};
                arg.l = executor;
                env.callVoidMethod(closing, Globals::methodConnectionAbort, &arg);
                // some drivers accept the call and do nothing
                if (!env.callBooleanMethod(closing, Globals::methodConnectionIsClosed, nullptr)) {
                    continue;
                }
            } else {
                env.callVoidMethod(closing, Globals::methodConnectionRollback, nullptr);
            }
            return;
        } catch (jni::Exception& e) {
            e.ignore();
        }
    }
}

int QoreJdbcConnection::close(Env& env, bool lost) {
    if (!connection) {
        return 0;
    }
    JavaExceptionRethrowHelper erh;
    // the transaction is ended and the connection closed on a cancelled thread too
    QoreCancelDeferralHelper cancel_deferral;
    // Release our reference even if the JDBC driver's close() throws.
    GlobalReference<jobject> closing = std::move(connection);
    // "transaction" is not reset: a lost connection is replaced with one in the same mode
    if (transaction) {
        discardTransaction(env, closing, lost);
    }
    env.callVoidMethod(closing, Globals::methodConnectionClose, nullptr);

    return 0;
}

int QoreJdbcConnection::setOption(const char* opt, const QoreValue val, ExceptionSink* xsink) {
    if (!strcasecmp(opt, JDBC_OPT_CLASSPATH)) {
        if (val.getType() != NT_STRING) {
            xsink->raiseException("JDBC-OPTION-ERROR", "'%s' expects a 'string' value; got type '%s' instead",
                JDBC_OPT_CLASSPATH, val.getFullTypeName());
            return -1;
        }
        // the classpath in the default encoding, the encoding of Qore's file names and of the environment variables
        // that q_env_subst() substitutes
        QoreStringValueHelper cp_str(val, QCS_DEFAULT, xsink);
        if (*xsink) {
            return -1;
        }
        // a classpath with a NUL character is refused before it is used in any way (qore#6771)
        if (jni_check_classpath(cp_str->c_str(), cp_str->size(), "JDBC-OPTION-ERROR", xsink)) {
            return -1;
        }
        const char* cp = cp_str->c_str();

        // the value is judged by the code that sets it before it is compared with the current classpath: the same
        // value set again by other code is recorded with that code as its setter, so restricted code that sets it is
        // refused now, not only when the next connection is opened (qore#5741)
        QoreString arg(cp);
        q_env_subst(arg);
        //printd(5, "QoreJdbcConnection::setOption() %p '%s' jpc: %p arg: '%s'\n", this, opt, jpc, arg.c_str());

        // the rule of the "add-classpath" module command, for the code that set the option (qore#5699): it loads jars
        // into the Program's class loader and reads the filesystem.
        //
        // The option is applied when a connection is opened, which can happen on another thread and for other code
        // than the code that set it: a DatasourcePool opens a connection on the thread that first needs one, and
        // trusted code can open a datasource that sandboxed code configured.  So whoever configured the datasource
        // decides (qore#5741): the Qore library records the restrictions and the filesystem policy of the code that
        // set each option (Datasource::getOptionRestrictions()), and the option is judged by them, not by the code
        // that opens the connection.  An option with no recorded setter, and every option with a Qore library that
        // does not record setters, is judged by the code that is running, as the option was before.
#ifdef _QORE_HAS_DATASOURCE_OPTION_RESTRICTIONS
        // true if the code that set the option is known
        bool setter_known = false;
#endif
#ifdef QORE_JNI_HAS_COMMAND_CONTEXT
        {
            // the restrictions that a module command from the same code would have: library module code is judged by
            // the sandbox only, not by the parse options that its Program inherited from the code that loaded it
            QoreModuleCommandRestrictions setter;
#ifdef _QORE_HAS_DATASOURCE_OPTION_RESTRICTIONS
            setter_known = ds->getOptionRestrictions(opt, setter);
            if (!setter_known) {
                setter = QoreModuleCommandRestrictions::getCallerRestrictions();
            }
#else
            setter = QoreModuleCommandRestrictions::getCallerRestrictions();
#endif
            if (setter.isSandboxed()) {
                xsink->raiseException("JNI-SANDBOX-ERROR", "the jdbc '%s' option adds to the Program's classpath, "
                    "which sandboxed code cannot use", JDBC_OPT_CLASSPATH);
                return -1;
            }
            if (setter.hasAny(QoreParseOptions(PO_NO_UNCONTROLLED_APIS | PO_NO_FILESYSTEM))) {
                xsink->raiseException("JNI-SANDBOX-ERROR", "the jdbc '%s' option adds to the Program's classpath, "
                    "which code that does not allow uncontrolled APIs or the filesystem cannot use", JDBC_OPT_CLASSPATH);
                return -1;
            }
        }
#else
        // before module API 2.3: the parse options of the calling code and the sandbox that governs it
        {
            QoreReflectionCaller caller;
            if (caller.getParseOptions().hasAny(QoreParseOptions(PO_NO_UNCONTROLLED_APIS | PO_NO_FILESYSTEM))) {
                xsink->raiseException("JNI-SANDBOX-ERROR", "the jdbc '%s' option adds to the Program's classpath, "
                    "which code that does not allow uncontrolled APIs or the filesystem cannot use", JDBC_OPT_CLASSPATH);
                return -1;
            }
            // trust only, as for the jdbc driver and check_class_option(): adding to the classpath is a direct use of
            // an uncontrolled API, which the core refuses on trust alone (qore#5741), so a sandbox that restricts
            // nothing but does not trust the code still refuses it
            if (jni_sandbox_restricts_caller(QoreSandboxManagerHelper::All)) {
                xsink->raiseException("JNI-SANDBOX-ERROR", "the jdbc '%s' option adds to the Program's classpath, "
                    "which sandboxed code cannot use", JDBC_OPT_CLASSPATH);
                return -1;
            }
        }
#endif
        // the administrator's strict provider allowlist, if it is enabled, for every setter, trusted code included
        // (qore#5742): the value as it was given, so that no '$' is substituted after the check
        if (jni_provider_check_classpath("jdbc", JDBC_OPT_CLASSPATH, cp_str->c_str(), cp_str->size(), xsink)) {
            return -1;
        }

        try {
            // the entries are read by this Program's class loader, as with the "add-classpath" module command, so they
            // are checked against the filesystem policy of the code that set the option (qore#5741): the code that
            // configured the datasource can read only what its own policy allows, also when other code opens the
            // connection, and the policy of the code that opens it does not refuse a configuration that is not its own.
            // A setter that a refusing sandbox governs was refused above, so this is the policy of trusted code that a
            // sandbox governs only for its limits and interrupts (it allows uncontrolled APIs)
            // one Java string is both checked and added
            Env env;
            LocalReference<jstring> jcp = env.newPathString(arg);
            // the classpath as it was checked, which is added as it is (qore#6818)
            LocalReference<jobject> checked;
#ifdef _QORE_HAS_DATASOURCE_OPTION_RESTRICTIONS
            if (setter_known) {
                ReferenceHolder<QoreSandboxManager> setter_policy(ds->getOptionPolicyManagerRef(opt), xsink);
                checked = ::jni_check_classpath_policy(*setter_policy, env, jcp);
            } else {
                checked = ::jni_check_classpath_sandbox("jdbc classpath option", pgm.get(), env, jcp, false);
            }
#else
            checked = ::jni_check_classpath_sandbox("jdbc classpath option", pgm.get(), env, jcp, false);
#endif
            // the classpath of the connection is already this value: nothing to add
            if (classpath == arg.c_str()) {
                return 0;
            }
            jpc->addClasspath(env, jcp, "jdbc classpath option", checked);
            classpath = arg.c_str();

            // try to load new drivers

            printd(5, "QoreJdbcConnection::setOption() %p '%s' jpc: %p (%x) add classpath: '%s' (driver: %p)\n", this,
                opt, jpc, env.callIntMethod(jpc->getClassLoader(), jni::Globals::methodObjectHashCode, nullptr),
                arg.c_str(), static_cast<jclass>(Globals::classDriver));

            LocalReference<jobject> sm = jpc->loadServiceLoader(env, Globals::classDriver);
            LocalReference<jobject> iterator = env.callObjectMethod(sm, Globals::methodServiceLoaderIterator,
                nullptr);
            while (true) {
                jboolean b = env.callBooleanMethod(iterator, Globals::methodIteratorHasNext, nullptr);
                if (!b) {
                    break;
                }
                LocalReference<jobject> o = env.callObjectMethod(iterator, Globals::methodIteratorNext, nullptr);

                // XXX DEBUG
                LocalReference<jstring> ostr = env.callObjectMethod(o, Globals::methodObjectToString, nullptr).as<jstring>();
                Env::GetStringUtfChars oname(env, ostr);

                LocalReference<jclass> jcls = env.callObjectMethod(o, Globals::methodObjectGetClass, nullptr).as<jclass>();
                LocalReference<jstring> cstr = env.callObjectMethod(jcls, Globals::methodObjectToString, nullptr).as<jstring>();
                Env::GetStringUtfChars cname(env, cstr);

                printd(5, "loaded driver '%s' (%s)\n", oname.c_str(), cname.c_str());
            }
        } catch (jni::Exception& e) {
            e.convert(xsink);
            return -1;
        }
    } else if (!strcasecmp(opt, JDBC_OPT_URL)) {
        if (val.getType() != NT_STRING) {
            xsink->raiseException("JDBC-OPTION-ERROR", "'%s' expects a 'string' value; got type '%s' instead",
                JDBC_OPT_URL, val.getFullTypeName());
            return -1;
        }
        // kept in UTF-8
        QoreStringValueHelper db_str(val, QCS_UTF8, xsink);
        if (*xsink) {
            return -1;
        }
        db.assign(db_str->c_str(), db_str->size());
        masker->url = db;
    } else if (!strcasecmp(opt, JDBC_OPT_LOB_MAX_SIZE)) {
        // an integer, or a string of digits only (ex: from a datasource string); "2G" or "1e9x" is refused
        int64 v = -1;
        if (val.getType() == NT_INT) {
            v = val.getAsBigInt();
        } else if (val.getType() == NT_STRING) {
            QoreStringValueHelper str(val);
            const char* p = str->c_str();
            size_t len = str->size();
            if (len && len <= 18 && strspn(p, "0123456789") == len) {
                v = strtoll(p, nullptr, 10);
            }
        }
        if (v <= 0) {
            QoreStringValueHelper text(val);
            xsink->raiseException("JDBC-OPTION-ERROR", "option '%s' must be a positive integer number of bytes or "
                "characters; got %s '%s'", opt, val.getTypeName(), text->c_str());
            return -1;
        }
        lob_max_size = v;
    } else if (!strcasecmp(opt, JDBC_OPT_NO_PROCESS_DEFAULTS)) {
        bool on;
        if (parse_no_process_defaults(val, on, xsink)) {
            return -1;
        }
        no_process_defaults = on;
    } else if (!strcasecmp(opt, DBI_OPT_NUMBER_OPT)) {
        numeric = ENO_OPTIMAL;
    } else if (!strcasecmp(opt, DBI_OPT_NUMBER_STRING)) {
        numeric = ENO_STRING;
    } else if (!strcasecmp(opt, DBI_OPT_NUMBER_NUMERIC)) {
        numeric = ENO_NUMERIC;
    } else {
        xsink->raiseException("JDBC-OPTION-ERROR", "invalid option '%s'", opt);
        return -1;
    }
    return 0;
}

QoreValue QoreJdbcConnection::getOption(const char* opt) {
    if (!strcasecmp(opt, JDBC_OPT_CLASSPATH)) {
        return classpath.empty() ? QoreValue() : new QoreStringNode(classpath);
    } else if (!strcasecmp(opt, JDBC_OPT_URL)) {
        return db.empty() ? QoreValue() : new QoreStringNode(db, QCS_UTF8);
    } else if (!strcasecmp(opt, JDBC_OPT_LOB_MAX_SIZE)) {
        return lob_max_size;
    } else if (!strcasecmp(opt, JDBC_OPT_NO_PROCESS_DEFAULTS)) {
        return no_process_defaults;
    } else if (!strcasecmp(opt, DBI_OPT_NUMBER_OPT)) {
        return numeric == ENO_OPTIMAL;
    } else if (!strcasecmp(opt, DBI_OPT_NUMBER_STRING)) {
        return numeric == ENO_STRING;
    } else if (!strcasecmp(opt, DBI_OPT_NUMBER_NUMERIC)) {
        return numeric == ENO_NUMERIC;
    } else {
        assert(false);
    }
    return QoreValue();
}

#if 0
bool QoreJdbcConnection::areArraysSupported(Env& env) {
    if (array_support == DAS_SUPPORTED) {
        return true;
    }
    if (array_support == DAS_NOT_SUPPORTED) {
        return false;
    }
    // lock and check again
    AutoLocker al(m);
    if (array_support == DAS_SUPPORTED) {
        return true;
    }
    if (array_support == DAS_NOT_SUPPORTED) {
        return false;
    }

    // try to create an array of strings
    ExceptionSink xsink;
    ReferenceHolder<QoreListNode> l(new QoreListNode(autoTypeInfo), &xsink);
    l->push(new QoreStringNode("x"), &xsink);
    LocalReference<jobject> array_arg = QoreToJava::toAnyObject(env, *l, jpc);

    std::vector<jvalue> jargs(2);
    LocalReference<jstring> jurl = env.newString("VARCHAR");
    jargs[0].l = jurl;
    jargs[1].l = array_arg;
    try {
        LocalReference<jobject> array = env.callObjectMethod(connection, Globals::methodConnectionCreateArrayOf,
            &jargs[0]);
        printd(0, "QoreJdbcConnection::areArraysSupported() OK\n");
        array_support = DAS_SUPPORTED;
        return true;
    } catch (JavaException& e) {
        SimpleRefHolder<QoreStringNode> errtxt(e.toString(false));
        printd(0, "QoreJdbcConnection::areArraysSupported() %s\n", errtxt->c_str());
        e.ignore();
    }
    array_support = DAS_NOT_SUPPORTED;
    return false;
}
#endif

bool QoreJdbcConnection::isConnectionLost(Env& env, jthrowable error, ExceptionSink* check_xsink) {
    if (!connection || !env.isInstanceOf(error, Globals::classSQLException)) {
        return false;
    }
    try {
        // 1 second timeout
        jvalue jarg{};
        jarg.i = 1;
        return !env.callBooleanMethod(connection, Globals::methodConnectionIsValid, &jarg);
    } catch (JavaException& e) {
        // the validity check failed, so the connection is not known to be lost; the caller raises the original error,
        // followed by this one
        e.convert(check_xsink);
    }
    return false;
}

int QoreJdbcConnection::beginTransaction(ExceptionSink* xsink) {
    assert(connection);
    if (transaction) {
        return 0;
    }
    try {
        Env env;
        jvalue arg{};
        arg.z = false;
        try {
            env.callVoidMethod(connection, Globals::methodConnectionSetAutoCommit, &arg);
        } catch (JavaException& e) {
            LocalReference<jthrowable> throwable = e.save();
            assert(throwable);
            // Recovery rule: a connection found lost when the transaction is started is re-established, and the
            // transaction is started on the new connection, because nothing can be lost or executed twice:
            // - the connection was in auto-commit mode (transaction is false), so it had no uncommitted work, and the
            //   datasource has no active transaction (SQL that starts a transaction by itself, ex: an explicit BEGIN
            //   TRANSACTION in a select, is outside this guarantee, as it is for the replay rule)
            // - no statement of the transaction has been sent: the transaction is started before its first statement
            //   is passed to the driver (Datasource::exec() and execRaw() start it before the driver executes the SQL,
            //   jdbc_stmt_exec() before the prepared statement is executed, and Datasource::beginTransaction()
            //   before any statement)
            // Some JDBC drivers start a transaction with a request to the server (the SQL Server driver sends
            // "set implicit_transactions on" in setAutoCommit(false)), so they find a lost connection here; others,
            // such as the PostgreSQL driver, only when the statement is executed, where the replay rule of
            // QoreJdbcStatement::execIntern() applies. The connection is replaced once: an error on the new
            // connection, or when releasing the lost connection's statements, is raised after the lost connection's
            // error, and the caller discards the connection.
            ExceptionSink check_xsink;
            if (ds->activeTransaction() || !isConnectionLost(env, throwable, &check_xsink)) {
                // the original error, then the error of the validity check, if it failed
                e.restore(throwable);
                e.convert(xsink);
                xsink->assimilate(check_xsink);
                return -1;
            }
            assert(!check_xsink);
            ExceptionSink reconnect_xsink;
            if (reconnectInTransaction(env, &reconnect_xsink)) {
                // the lost connection's error first, then the errors of the recovery
                e.restore(throwable);
                e.convert(xsink);
                xsink->assimilate(reconnect_xsink);
                return -1;
            }
            assert(transaction && !reconnect_xsink);
            return 0;
        }
        transaction = true;
        return 0;
    } catch (jni::Exception& e) {
        e.convert(xsink);
    }
    return -1;
}

int QoreJdbcConnection::reconnectInTransaction(Env& env, ExceptionSink* xsink) {
    assert(!transaction);
    // release the JDBC handles of the datasource's statements, which belong to the lost connection, while the
    // driver-specific context data is still present; the statements keep their SQL and bind arguments and are
    // prepared again on the new connection when they are next executed
    ds->connectionLost(xsink);
    if (*xsink) {
        return -1;
    }
    try {
        close(env);
    } catch (jni::Exception& e) {
        e.convert(xsink);
        return -1;
    }
#ifdef QORE_HAS_DBI_CHECK_RECONNECT
    // the reconnect is decided with the sandbox policies in force now, as an open of the connection would be
    // (qore#8669); a refused reconnect makes no connection, and the caller aborts the datasource so that its
    // next use reopens it through Datasource::open(), which checks it again; use a clean ExceptionSink
    {
        ExceptionSink check_xsink;
        if (qore_dbi_check_reconnect(ds, &check_xsink)) {
            xsink->assimilate(check_xsink);
            return -1;
        }
    }
#endif
    // connect() starts the new connection in the transaction
    transaction = true;
    if (connect(env, xsink)) {
        transaction = false;
        return -1;
    }
    return 0;
}

int QoreJdbcConnection::endTransaction(bool do_commit, ExceptionSink* xsink) {
    assert(connection);
    if (!transaction) {
        return 0;
    }
    try {
        Env env;
        env.callVoidMethod(connection, do_commit ? Globals::methodConnectionCommit
            : Globals::methodConnectionRollback, nullptr);
        // Restore auto-commit only after a successful outcome. setAutoCommit(true) can itself
        // commit pending work, so it must never run after a failed commit or rollback.
        jvalue arg{};
        arg.z = true;
        env.callVoidMethod(connection, Globals::methodConnectionSetAutoCommit, &arg);
        transaction = false;
        return 0;
    } catch (jni::Exception& e) {
        e.convert(xsink);
    }
    return -1;
}

int QoreJdbcConnection::commit(ExceptionSink* xsink) {
    return endTransaction(true, xsink);
}

int QoreJdbcConnection::rollback(ExceptionSink* xsink) {
    return endTransaction(false, xsink);
}

QoreValue QoreJdbcConnection::getServerVersion(ExceptionSink* xsink) {
    assert(connection);
    try {
        // Env's constructor raises a pending cancellation as an exception
        Env env;
        LocalReference<jobject> md = env.callObjectMethod(connection, Globals::methodConnectionGetMetaData, nullptr);
        if (!md) {
            xsink->raiseException("JDBC-METADATA-ERROR", "the connection returned no metadata");
            return QoreValue();
        }

        ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);

        LocalReference<jstring> str = env.callObjectMethod(md,
            Globals::methodDatabaseMetaDataGetDatabaseProductName, nullptr).as<jstring>();
        if (str) {
            Env::GetStringUtfChars desc(env, str);
            rv->setKeyValue("name", new QoreStringNode(desc.c_str(), desc.size(), QCS_UTF8), xsink);
        }
        str = env.callObjectMethod(md,
            Globals::methodDatabaseMetaDataGetDatabaseProductVersion, nullptr).as<jstring>();
        if (str) {
            Env::GetStringUtfChars desc(env, str);
            rv->setKeyValue("version", new QoreStringNode(desc.c_str(), desc.size(), QCS_UTF8), xsink);
        }
        jint i = env.callIntMethod(md,
            Globals::methodDatabaseMetaDataGetDatabaseMajorVersion, nullptr);
        rv->setKeyValue("major_version", i, xsink);
        i = env.callIntMethod(md,
            Globals::methodDatabaseMetaDataGetDatabaseMinorVersion, nullptr);
        rv->setKeyValue("minor_version", i, xsink);
        return rv.release();
    } catch (jni::Exception& e) {
        e.convert(xsink);
    }
    return *xsink ? -1 : 0;
}

QoreValue QoreJdbcConnection::getClientVersion(ExceptionSink* xsink) {
    assert(connection);
    try {
        // Env's constructor raises a pending cancellation as an exception
        Env env;
        LocalReference<jobject> md = env.callObjectMethod(connection, Globals::methodConnectionGetMetaData, nullptr);
        if (!md) {
            xsink->raiseException("JDBC-METADATA-ERROR", "the connection returned no metadata");
            return QoreValue();
        }

        ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);

        LocalReference<jstring> str = env.callObjectMethod(md,
            Globals::methodDatabaseMetaDataGetDriverName, nullptr).as<jstring>();
        if (str) {
            Env::GetStringUtfChars desc(env, str);
            rv->setKeyValue("name", new QoreStringNode(desc.c_str(), desc.size(), QCS_UTF8), xsink);
        }
        str = env.callObjectMethod(md,
            Globals::methodDatabaseMetaDataGetDriverVersion, nullptr).as<jstring>();
        if (str) {
            Env::GetStringUtfChars desc(env, str);
            rv->setKeyValue("version", new QoreStringNode(desc.c_str(), desc.size(), QCS_UTF8), xsink);
        }
        jint i = env.callIntMethod(md,
            Globals::methodDatabaseMetaDataGetDriverMajorVersion, nullptr);
        rv->setKeyValue("major_version", i, xsink);
        i = env.callIntMethod(md,
            Globals::methodDatabaseMetaDataGetDriverMinorVersion, nullptr);
        rv->setKeyValue("minor_version", i, xsink);
        return rv.release();
    } catch (jni::Exception& e) {
        e.convert(xsink);
    }
    return *xsink ? -1 : 0;
}

QoreStringNode* QoreJdbcConnection::getDriverRealName(ExceptionSink* xsink) {
    assert(connection);
    try {
        // Env's constructor raises a pending cancellation as an exception
        Env env;
        LocalReference<jobject> md = env.callObjectMethod(connection, Globals::methodConnectionGetMetaData, nullptr);
        if (!md) {
            xsink->raiseException("JDBC-METADATA-ERROR", "the connection returned no metadata");
            return nullptr;
        }
        LocalReference<jstring> str = env.callObjectMethod(md,
            Globals::methodDatabaseMetaDataGetDatabaseProductName, nullptr).as<jstring>();
        if (!str) {
            xsink->raiseException("JDBC-METADATA-ERROR", "Connection.getMetaData() returned no server product name");
            return nullptr;
        }
        Env::GetStringUtfChars desc(env, str);
        SimpleRefHolder<QoreStringNode> rv(new QoreStringNode(desc.c_str(), desc.size(), QCS_UTF8));
        return rv.release();
    } catch (jni::Exception& e) {
        e.convert(xsink);
    }
    assert(*xsink);
    return nullptr;
}

QoreValue QoreJdbcConnection::select(const QoreString* qstr, const QoreListNode* args, ExceptionSink* xsink) {
    assert(connection);
    try {
        // Env's constructor raises a pending cancellation as an exception
        Env env;
        QoreJdbcTempStatement stmt(xsink, this);

        bool result_set = stmt.exec(env, xsink, qstr, args);
        if (*xsink) {
            return QoreValue();
        }

        return stmt.getResults(env, result_set, xsink);
    } catch (jni::Exception& e) {
        e.convert(xsink);
    }
    assert(*xsink);
    return QoreValue();
}

#ifdef QORE_JNI_HAVE_COLUMNAR_RESULT_V2
QoreColumnarResult* QoreJdbcConnection::selectColumnar(const QoreString* qstr, const QoreListNode* args,
        ExceptionSink* xsink) {
    assert(connection);
    try {
        // Env's constructor raises a pending cancellation as an exception
        Env env;
        QoreJdbcTempStatement stmt(xsink, this);

        bool result_set = stmt.exec(env, xsink, qstr, args);
        if (*xsink) {
            return nullptr;
        }

        // update counts are skipped; exactly one result set is required
        if (stmt.acquireOnlyResultSet(env, result_set, "JDBC-SELECT-COLUMNAR-ERROR",
            "SQL passed to selectColumnar()", xsink)) {
            return nullptr;
        }

        return stmt.getOutputColumnar(env, xsink, -1);
    } catch (jni::Exception& e) {
        e.convert(xsink);
    }
    assert(*xsink);
    return nullptr;
}
#endif

QoreListNode* QoreJdbcConnection::selectRows(const QoreString* qstr, const QoreListNode* args, ExceptionSink* xsink) {
    assert(connection);
    ValueHolder rv(xsink);
    try {
        // Env's constructor raises a pending cancellation as an exception
        Env env;
        QoreJdbcTempStatement stmt(xsink, this);

        bool result_set = stmt.exec(env, xsink, qstr, args);
        if (*xsink) {
            return nullptr;
        }

        // update counts are skipped; exactly one result set is required
        if (stmt.acquireOnlyResultSet(env, result_set, "JDBC-SELECT-ROWS-ERROR", "SQL passed to selectRows()",
            xsink)) {
            return nullptr;
        }

        return stmt.getOutputList(env, xsink);
    } catch (jni::Exception& e) {
        e.convert(xsink);
    }
    assert(*xsink);
    return nullptr;
}

QoreHashNode* QoreJdbcConnection::selectRow(const QoreString* qstr, const QoreListNode* args, ExceptionSink* xsink) {
    assert(connection);
    ValueHolder rv(xsink);
    try {
        // Env's constructor raises a pending cancellation as an exception
        Env env;
        QoreJdbcTempStatement stmt(xsink, this);

        bool result_set = stmt.exec(env, xsink, qstr, args);
        if (*xsink) {
            return nullptr;
        }

        // update counts are skipped; exactly one result set is required
        if (stmt.acquireOnlyResultSet(env, result_set, "JDBC-SELECT-ROW-ERROR", "SQL passed to selectRow()",
            xsink)) {
            return nullptr;
        }

        return stmt.getSingleRow(env, xsink);
    } catch (jni::Exception& e) {
        e.convert(xsink);
    }
    assert(*xsink);
    return nullptr;
}

QoreValue QoreJdbcConnection::exec(const QoreString* qstr, const QoreListNode* args, ExceptionSink* xsink) {
    assert(connection);
    try {
        // Env's constructor raises a pending cancellation as an exception
        Env env;
        QoreJdbcTempStatement stmt(xsink, this);

        bool result_set = stmt.exec(env, xsink, qstr, args);
        if (*xsink) {
            return QoreValue();
        }

        return stmt.getResults(env, result_set, xsink);
    } catch (jni::Exception& e) {
        e.convert(xsink);
    }
    assert(*xsink);
    return QoreValue();
}

QoreValue QoreJdbcConnection::execRaw(const QoreString* qstr, ExceptionSink* xsink) {
    assert(connection);
    try {
        // Env's constructor raises a pending cancellation as an exception
        Env env;
        QoreJdbcTempStatement stmt(xsink, this);

        // a plain java.sql.Statement executes the SQL as given (no placeholders are parsed), and its effects last for
        // the session: SQL Server runs a prepared statement with sp_prepexec, which drops the #temp tables it creates
        bool result_set = stmt.execRaw(env, xsink, *qstr);
        if (*xsink) {
            return QoreValue();
        }

        return stmt.getResults(env, result_set, xsink);
    } catch (jni::Exception& e) {
        e.convert(xsink);
    }
    assert(*xsink);
    return QoreValue();
}
}

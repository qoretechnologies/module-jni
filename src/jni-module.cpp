/* -*- indent-tabs-mode: nil -*- */
/*
    jni-module.cpp

    JNI integration to Qore

    Qore Programming Language

    Copyright (C) 2016 - 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.

    Note that the Qore library is released under a choice of three open-source
    licenses: MIT (as above), LGPL 2+, or GPL 2+; see README-LICENSE for more
    information.
*/

#include <qore/Qore.h>

#include <unistd.h>
#include <errno.h>
#include <string.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <new>
#include <optional>
#include <system_error>
#include <string>
#include <vector>

#include <dlfcn.h>

#include "jni-module.h"

#include <qore/QoreSandboxManager.h>

#include "defs.h"
#include "Jvm.h"
#include "QoreJniClassMap.h"
#include "Array.h"
#include "GeneratedBinding.h"
#include "Method.h"
#include "QoreToJava.h"
#include "Globals.h"
#include "JavaSandbox.h"
#include "QoreJdbcDriver.h"
#include "QoreJdbcConnection.h"
#include "ql_jni_debug.h"

using namespace jni;

#ifndef Q_WINDOWS
#include <signal.h>
#include <pthread.h>
#endif

//! the signals that the module reserves for the JVM, which can also be reserved by the library itself
static const sig_vec_t jvm_sys_signals = {
#ifndef Q_WINDOWS
    SIGTRAP, SIGSEGV, SIGBUS, SIGCHLD, SIGILL, SIGFPE
#endif
};

//! the signals that the module has reserved for the JVM
/** jvm_sys_signals and the JVM's suspend/resume signal (see jvm_sr_signal()); set when the module is initialized
*/
sig_vec_t sig_vec;

#ifndef Q_WINDOWS
//! Returns the signal that HotSpot uses to suspend and resume threads (qore#6707)
/** HotSpot uses \c SIGUSR2, or the signal in the \c _JAVA_SR_SIGNUM environment variable if it is a decimal number
    greater than \c SIGSEGV and \c SIGBUS and less than \c NSIG (otherwise it warns and uses \c SIGUSR2).  It handles
    the signal in its own threads, where it unblocks it, so the signal is delivered to them and a %Qore handler for it
    never runs; the signal is therefore reserved for the JVM.
*/
static int jvm_sr_signal() {
    QoreString val;
    if (SystemEnvironment::get("_JAVA_SR_SIGNUM", val) || val.empty()) {
        return SIGUSR2;
    }
    errno = 0;
    char* end = nullptr;
    long sig = strtol(val.c_str(), &end, 10);
    if (errno || *end || sig <= std::max(SIGSEGV, SIGBUS) || sig >= NSIG) {
        return SIGUSR2;
    }
    return static_cast<int>(sig);
}

//! the JVM's suspend/resume signal if the module reserved it alone (see jni_module_init()), otherwise 0
static int jvm_sr_reserved = 0;
//! true if the suspend/resume signal was blocked in the thread that reserved it
/** libqore unblocks a signal that it reserves for a module in the reserving thread and does not block it again when
    the module releases it; unlike the other signals that the module reserves, which no %Qore thread blocks, the
    suspend/resume signal (ex: \c SIGUSR2) is blocked in %Qore threads, and with its default action it would end the
    process if it were delivered to that thread after a failed initialization released it
*/
static bool jvm_sr_was_blocked = false;
//! the thread that reserved the suspend/resume signal alone
static pthread_t jvm_sr_thread;

//! after the suspend/resume signal has been released: blocks it again in the calling thread if it is the thread that
//! reserved it alone and it was blocked there before
/** jni_module_init_finalize() can also fail in a Java thread in bootstrap mode (when a Java process loads %Qore),
    after the module's initialization has succeeded; the mask of the reserving thread cannot be restored there
*/
static void jni_reblock_sr_signal() {
    if (!jvm_sr_reserved) {
        return;
    }
    if (jvm_sr_was_blocked && pthread_equal(jvm_sr_thread, pthread_self())) {
        sigset_t set;
        sigemptyset(&set);
        sigaddset(&set, jvm_sr_reserved);
        pthread_sigmask(SIG_BLOCK, &set, nullptr);
    }
    jvm_sr_reserved = 0;
}
#endif

#ifndef Q_WINDOWS
//! reserves the suspend/resume signal alone for the module, without taking it over from the library or another module
/** Records whether the signal was blocked in the calling thread, as libqore unblocks it there (see
    jvm_sr_was_blocked).

    @return nullptr if reserved, or the error, which the caller owns
*/
static QoreStringNode* jni_reserve_sr_signal(int sig) {
    sigset_t cur;
    bool was_blocked = !pthread_sigmask(SIG_BLOCK, nullptr, &cur) && sigismember(&cur, sig) == 1;
    QoreStringNode* err = qore_reassign_signal(sig, QORE_JNI_MODULE_NAME, false);
    if (err) {
        return err;
    }
    jvm_sr_reserved = sig;
    jvm_sr_was_blocked = was_blocked;
    jvm_sr_thread = pthread_self();
    return nullptr;
}
#endif

#ifndef Q_WINDOWS
//! true if the module chooses the JVM's suspend/resume signal on this platform
#define QORE_JNI_CHOOSE_SR_SIGNAL 1

//! reserves the given signal for the JVM's suspend/resume signal if it is free
/** The signal is free if HotSpot accepts it in \c _JAVA_SR_SIGNUM (a number greater than \c SIGSEGV and \c SIGBUS
    and less than \c NSIG), its disposition is \c SIG_DFL (no handler installed in the process and not ignored), and
    the library can reserve it for the module (no %Qore handler is set for it, and neither the library nor another
    module manages it).

    @return true if the signal was reserved
*/
static bool jni_reserve_free_sr_signal(int sig) {
    if (sig <= std::max(SIGSEGV, SIGBUS) || sig >= NSIG) {
        return false;
    }
    struct sigaction sa;
    if (sigaction(sig, nullptr, &sa)) {
        return false;
    }
    // only the handler decides: macOS keeps the flags of a handler that the parent process installed (ex: the
    // SA_SIGINFO of the JVM's handler) across exec(), which resets the handler to the default
    if ((sa.sa_flags & SA_SIGINFO) ? sa.sa_sigaction != nullptr : sa.sa_handler != SIG_DFL) {
        return false;
    }
    QoreStringNode* err = jni_reserve_sr_signal(sig);
    if (err) {
        err->deref();
        return false;
    }
    return true;
}

#if defined(SIGRTMIN) && defined(SIGRTMAX)
//! Chooses and reserves the real-time signal that the JVM is told to use to suspend and resume its threads
/** The candidates are the real-time signals from \c SIGRTMAX() down to \c SIGRTMIN() + 2, determined at run time
    (the C library reserves real-time signals below \c SIGRTMIN() for itself), except:
    - \c SIGRTMIN() and \c SIGRTMIN() + 1: libqore's internal signal is \c SIGRTMIN() + 1 on Linux, and the lowest
      real-time signals are the ones that other libraries take first
    - \c SIGRTMAX() - 2: the JDK's NIO library interrupts threads blocked in I/O with it on Linux
    - a signal that HotSpot does not accept in \c _JAVA_SR_SIGNUM (a number greater than \c SIGSEGV and \c SIGBUS and
      less than \c NSIG)

    The first free candidate (see jni_reserve_free_sr_signal()) is reserved and returned.  This is normally
    \c SIGRTMAX(); under valgrind, which reserves \c SIGRTMAX() for itself and reports it as ignored, it is
    \c SIGRTMAX() - 1.

    @return the signal reserved, 0 if no candidate is free, or -1 if the platform has no real-time signal that HotSpot
    would accept (ex: FreeBSD, where \c NSIG is 32 and the real-time signals start above it)
*/
static int jni_choose_rt_sr_signal() {
    int rtmin = SIGRTMIN;
    int rtmax = SIGRTMAX;
    if (rtmin + 2 >= NSIG) {
        return -1;
    }
    for (int sig = rtmax; sig >= rtmin + 2; --sig) {
        if (sig == rtmax - 2) {
            continue;
        }
        if (jni_reserve_free_sr_signal(sig)) {
            return sig;
        }
    }
    return 0;
}
#endif

//! the classic signals that the module can give the JVM to suspend and resume its threads, in order of preference
/** Used on platforms without real-time signals that HotSpot accepts (macOS; FreeBSD) (qore#7129).  HotSpot accepts
    signals from <tt>max(SIGSEGV, SIGBUS) + 1</tt> (12 on macOS) to <tt>NSIG - 1</tt> (31), of which the others are
    used by the JVM, by %Qore, by the C library or the kernel, or by programs:
    - \c SIGSYS: %Qore's internal signal (\c QORE_STATUS_SIGNAL) where there are no real-time signals
    - \c SIGPIPE, \c SIGXFSZ: handled by the JVM; \c SIGIO: the JDK's network and NIO libraries interrupt threads
      blocked in I/O with it on BSD and macOS; \c SIGTERM (and \c SIGHUP, \c SIGINT, \c SIGQUIT below 12): the JVM's
      shutdown and thread dump signals, and handled by %Qore programs
    - \c SIGALRM: managed by %Qore (sleep()); \c SIGUSR1, \c SIGUSR2: used by %Qore programs (ex: Qorus)
    - \c SIGSTOP (cannot be caught), \c SIGTSTP, \c SIGCONT, \c SIGTTIN, \c SIGTTOU: job control; \c SIGCHLD: reserved
      for the JVM already and used by %Qore
    - \c SIGURG (out-of-band socket data; the Go runtime's preemption signal), \c SIGWINCH (terminal size changes)
      and \c SIGINFO (status request, Ctrl-T): sent to the process by the terminal or the kernel, which the JVM would
      see as stray suspend/resume signals
    - \c SIGXCPU: the kernel's warning for the CPU time limit, whose default action ends the process

    That leaves \c SIGVTALRM, which only \c setitimer(ITIMER_VIRTUAL) raises, and \c SIGPROF, which only
    \c setitimer(ITIMER_PROF) raises (CPU profilers, also %Qore built with profiling, which then manages it).
*/
static const int jni_classic_sr_signals[] = {
#ifdef SIGVTALRM
    SIGVTALRM,
#endif
#ifdef SIGPROF
    SIGPROF,
#endif
};

//! Chooses and reserves a classic signal that the JVM is told to use to suspend and resume its threads (qore#7129)
/** The first free candidate in jni_classic_sr_signals (see jni_reserve_free_sr_signal()) is reserved and returned:
    normally \c SIGVTALRM.

    @return the signal reserved, or 0 if no candidate is free
*/
static int jni_choose_classic_sr_signal() {
    for (int sig : jni_classic_sr_signals) {
        if (jni_reserve_free_sr_signal(sig)) {
            return sig;
        }
    }
    return 0;
}

//! Chooses and reserves the signal that the JVM is told to use to suspend and resume its threads
/** Without \c _JAVA_SR_SIGNUM, HotSpot uses \c SIGUSR2, which %Qore programs use (ex: Qorus for its shutdown); the
    module therefore gives the JVM a free signal in \c _JAVA_SR_SIGNUM: a real-time signal (qore#6707), or, on
    platforms without real-time signals that HotSpot accepts (macOS; FreeBSD), a classic signal that programs hardly
    use (qore#7129).

    @param rt set to true if real-time signals were the candidates, false if classic signals were

    @return the signal reserved, or 0 if no candidate is free
*/
static int jni_choose_sr_signal(bool& rt) {
#if defined(SIGRTMIN) && defined(SIGRTMAX)
    int sig = jni_choose_rt_sr_signal();
    if (sig >= 0) {
        rt = true;
        return sig;
    }
#endif
    rt = false;
    return jni_choose_classic_sr_signal();
}

//! Sets \c _JAVA_SR_SIGNUM for the JVM that the module creates, and unsets it when destroyed
/** The variable is set through libqore's environment API, under its environment lock, and the JVM is created while
    the lock is held shared, so that no %Qore code changes the environment meanwhile; it is unset after the JVM is
    created, so that it is not inherited by the child processes that the process starts afterwards.  A child process
    started by another thread between the setting and the unsetting can inherit it.
*/
class JniSrSignalEnv {
public:
    //! sets the variable if \a sig is not 0
    /** @return 0 if OK or nothing to set, -1 for error (with \c errno set)
    */
    int set(int sig) {
        if (!sig) {
            return 0;
        }
        char val[16];
        snprintf(val, sizeof val, "%d", sig);
        // not overwritten: another thread can have set the variable since the module checked that it is not set
        if (SystemEnvironment::set("_JAVA_SR_SIGNUM", val, false)) {
            return -1;
        }
        lock.emplace();
        // the value must be the module's: another thread can have set the variable before, or changed it after
        QoreString cur;
        if (SystemEnvironment::get("_JAVA_SR_SIGNUM", cur) || cur != val) {
            // not the module's value, which is left as it is
            errno = EAGAIN;
            return -1;
        }
        is_set = true;
        return 0;
    }

    ~JniSrSignalEnv() {
        // the shared lock must be released before the variable can be unset
        lock.reset();
        if (is_set && SystemEnvironment::unset("_JAVA_SR_SIGNUM")) {
            printd(0, "jni module: cannot unset _JAVA_SR_SIGNUM: %s\n", strerror(errno));
        }
    }

private:
    //! true if the variable was set
    bool is_set = false;
    //! held shared while the JVM is created
    std::optional<QoreEnvironmentReadLock> lock;
};
#endif

//! releases the signals that the module reserved for the JVM when its initialization fails
static void jni_release_signals() {
    // all of them or none: the suspend/resume signal is in sig_vec if the module reserved it
    qore_release_signals(sig_vec, QORE_JNI_MODULE_NAME);
#ifndef Q_WINDOWS
    jni_reblock_sr_signal();
#endif
}

static void jni_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink);

//! Raises the error of a C++ exception other than a jni exception in a callback of the module, which libqore calls
//! with no handler for C++ exceptions: they must not unwind into it (qore#8872)
/** Called in a catch block: std::bad_alloc raises MEMORY-ALLOCATION-ERROR (not ExceptionSink::outOfMemory(), which
    ends the process), any other exception JNI-ERROR; \a what says what the module could not do.  If the error itself
    cannot be allocated, none is raised
*/
static void jni_raise_callback_error(ExceptionSink& xsink, const char* what) noexcept {
    try {
        try {
            throw;
        } catch (std::bad_alloc&) {
            xsink.raiseException("MEMORY-ALLOCATION-ERROR", "the jni module could not allocate the memory that it "
                "needed to %s", what);
        } catch (std::exception& e) {
            xsink.raiseException("JNI-ERROR", "the jni module could not %s: %s", what, e.what());
        } catch (...) {
            xsink.raiseException("JNI-ERROR", "the jni module could not %s: unknown C++ exception", what);
        }
    } catch (...) {
    }
}
#if defined(QORE_JNI_HAS_COMMAND_CONTEXT) && !defined(NDEBUG)
static bool jni_command_rules_match_commands();
#endif
static void jni_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink);
static void jni_module_delete() noexcept;
static void jni_module_parse_cmd(const QoreString& cmd, ExceptionSink* xsink);
static bool jni_exported_import_allowed(const QoreProgram* pgm, std::string& refused);
static QoreNamespace* jni_find_create_java_namespace_intern(QoreString& arg, QoreProgram* pgm);

void jni_qore_module_desc(QoreModuleInfo& mod_info) {
#ifdef QORE_JNI_HAS_COMMAND_CONTEXT
    // jni_module_parse_cmd() checks the issuer of every command (jni_check_command_issuer()); the field exists from
    // module API 2.3, so it is set only when the loading library supports the API this module was built for (see the
    // QoreModuleInfo::cmd_caller_aware docs; a library supports only its current API: qore#8188)
    if (is_module_api_supported(QORE_MODULE_API_MAJOR, QORE_MODULE_API_MINOR)) {
        mod_info.cmd_caller_aware = true;
    }
#endif
    mod_info.name = QORE_JNI_MODULE_NAME;
    mod_info.version = PACKAGE_VERSION;
    mod_info.desc = "JNI module";
    mod_info.author = "Qore Technologies, s.r.o.";
    mod_info.url = "http://qore.org";
    mod_info.api_major = QORE_MODULE_API_MAJOR;
    mod_info.api_minor = QORE_MODULE_API_MINOR;
    mod_info.init = jni_module_init;
    mod_info.ns_init = jni_module_ns_init;
    mod_info.del = jni_module_delete;
    mod_info.parse_cmd = jni_module_parse_cmd;
    mod_info.license = QL_MIT;
    mod_info.license_str = "MIT";
    // the Qore library takes over the hash
    mod_info.info = jni_make_module_info();
}

QoreHashNode* jni_make_module_info() {
    // the features of the module that depend on the Qore library it was built with, in the "info" key of the module
    // hash (get_module_hash()); the hash is owned until it is returned, so that it is not leaked if an entry cannot be
    // allocated (qore#8872)
    ExceptionSink xsink;
    ReferenceHolder<QoreHashNode> info(&xsink);
    // adds a feature, as True; the hash is made with the first one
    [[maybe_unused]] auto add = [&info] (const char* feature) {
        if (!info) {
            info = new QoreHashNode(autoTypeInfo);
        }
        // a test fail point: the entry cannot be allocated
        DBG_JNI_ALLOC_FAIL_POINT(ModuleInfo);
        info->setKeyValue(feature, true, nullptr);
    };
#ifdef _QORE_HAS_SANDBOX_UNCONTROLLED_API_POLICY
    // "uncontrolled_api_policy": code counts as restricted only if a governing sandbox refuses uncontrolled APIs
    // (qore#5741, jni_sandbox_restricts_caller()); without it, any governing sandbox restricts the code
    add("uncontrolled_api_policy");
#endif
#if defined(_QORE_HAS_DATASOURCE_OPTION_RESTRICTIONS) && defined(QORE_JNI_HAS_COMMAND_CONTEXT)
    // "jdbc_option_setter": the jdbc driver judges its options by the code that set them (qore#5741), which it does
    // only when both are available (QoreJdbcConnection::setOption())
    add("jdbc_option_setter");
#endif
#ifdef _QORE_HAS_BUILTIN_CALL_SITE_PROGRAM
    // "builtin_call_site_program": the Program of the code that calls Java is the call site's of the builtin call,
    // also for code that another Program called directly (qore#7023, qore#7028; JniJavaCallerScope::callSite())
    add("builtin_call_site_program");
#endif
#ifdef _QORE_HAS_FUNCTION_OWN_CALL_PROGRAM_CONTEXT
    // "function_own_call_program_context": the body of every function, closure and method runs with its own Program
    // as the Program context of the calls that it makes, so library code that calls other library code names its own
    // Program, which the module resolves to the Program of the code that the library code serves (qore#7394;
    // jni_calling_code_program())
    add("function_own_call_program_context");
#endif
#ifdef _QORE_HAS_PROGRAM_CREATOR_SANDBOX
    // "program_creator_sandbox": a Program that code with a restricting sandbox created counts as sandboxed for the
    // attribution of the Java code on the stack (qore#7023, qore#7028)
    add("program_creator_sandbox");
#endif
#ifdef _QORE_HAS_DATASOURCE_CONNECT_CHOOSERS
    // "jdbc_connect_choosers": the jdbc driver judges the code that chose a connection, also the code that set its
    // database name (qore#6142, QoreJdbcConnection::checkChoosers())
    add("jdbc_connect_choosers");
#endif
#ifdef _QORE_HAS_DATASOURCE_CHOOSER_CALLER_DOMAINS
    // "jdbc_chooser_caller_domains": the jdbc driver limits a connection that library code chose for restricted code
    // to the allow-listed drivers (qore#7910, QoreJdbcConnection::checkChoosers())
    add("jdbc_chooser_caller_domains");
#endif
#ifdef _QORE_HAS_SANDBOX_RESTRICTS_API
    // "sandbox_restricts_api": uncontrolled code (the jdbc driver, check_class_option()) is refused unless the
    // governing sandbox trusts the code with uncontrolled APIs, as aggregated over compositions by
    // QoreSandboxManager::trustsUncontrolledApis() (jni_sandbox_refuses_uncontrolled_code())
    add("sandbox_restricts_api");
#endif
    return info.release();
}

// global type compatibility option
DLLLOCAL bool jni_compat_types = false;

static bool jni_init_failed = false;

// module cmd type
using qore_jni_module_cmd_t = void (*) (const QoreString& arg, QoreProgram* pgm, JniExternalProgramData* jpc);
static void qore_jni_mc_import(const QoreString& arg, QoreProgram* pgm, JniExternalProgramData* jpc);
static void qore_jni_mc_global_add_relative_classpath(const QoreString& arg, QoreProgram* pgm,
    JniExternalProgramData* jpc);
static void qore_jni_mc_global_add_classpath(const QoreString& arg, QoreProgram* pgm, JniExternalProgramData* jpc);
static void qore_jni_mc_add_classpath(const QoreString& arg, QoreProgram* pgm, JniExternalProgramData* jpc);
static void qore_jni_mc_add_relative_classpath(const QoreString& arg, QoreProgram* pgm, JniExternalProgramData* jpc);
// define-pending-class: for resolving circular dependencies with inner classes
static void qore_jni_mc_define_pending_class(const QoreString& arg, QoreProgram* pgm, JniExternalProgramData* jpc);
static void qore_jni_mc_define_class(const QoreString& arg, QoreProgram* pgm, JniExternalProgramData* jpc);
static void qore_jni_mc_set_compat_types(const QoreString& arg, QoreProgram* pgm, JniExternalProgramData* jpc);
static void qore_jni_mc_set_property(const QoreString& arg, QoreProgram* pgm, JniExternalProgramData* jpc);
static void qore_jni_mc_mark_module_injected(const QoreString& arg, QoreProgram* pgm, JniExternalProgramData* jpc);
static void qore_jni_mc_register_shared_class(const QoreString& arg, QoreProgram* pgm,
    JniExternalProgramData* jpc);
static void qore_jni_mc_kotlin_eval(const QoreString& arg, QoreProgram* pgm, JniExternalProgramData* jpc);
static void qore_jni_mc_set_java_thread_policy(const QoreString& arg, QoreProgram* pgm, JniExternalProgramData* jpc);

// module cmds
typedef std::map<std::string, qore_jni_module_cmd_t> mcmap_t;
static mcmap_t mcmap = {
    {"import", qore_jni_mc_import},
    {"add-classpath", qore_jni_mc_add_classpath},
    {"add-relative-classpath", qore_jni_mc_add_relative_classpath},
    {"define-pending-class", qore_jni_mc_define_pending_class},
    {"define-class", qore_jni_mc_define_class},
    {"global-add-classpath", qore_jni_mc_global_add_classpath},
    {"global-add-relative-classpath", qore_jni_mc_global_add_relative_classpath},
    {"set-compat-types", qore_jni_mc_set_compat_types},
    {"set-property", qore_jni_mc_set_property},
    {"mark-module-injected", qore_jni_mc_mark_module_injected},
    {"register-shared-class", qore_jni_mc_register_shared_class},
    {"kotlin-eval", qore_jni_mc_kotlin_eval},
    {"set-java-thread-policy", qore_jni_mc_set_java_thread_policy},
};

static void jni_thread_cleanup(void*) {
    jni::Jvm::threadCleanup();
}

#ifdef QORE_HAS_PROCESS_END_CALLBACKS
//! The ID of the module's process-end callback (jni_process_end()), or 0 if it is not registered
static int64_t jni_process_end_id = 0;

//! The module's process-end callback (qore#7173): closes the shutdown gate before the library is torn down
/** For \c QPE_CLEANUP, qore_cleanup() calls it after the exit hooks and the wait for the %Qore threads, before it sets
    libqore's shutdown flag and tears anything down, while every module is loaded; the module's own shutdown
    (Globals::clearGlobalContext()) runs only later, when the module is deleted, and a class loader access check that
    a Java thread made in that window used Qore APIs while the library was being torn down.  The gate is now closed
    here: the checks that run end first, and a later one uses no Qore API (Globals::closeShutdownGateAtCleanup()).

    The callback runs no %Qore code, starts no thread and waits only for the checks that run, which hold no lock that
    the calling thread holds; for \c QPE_EXIT it only announces the closing, as the process then ends with C exit(),
    and for \c QPE_QUICK_EXIT it does not block, as any thread can still hold the gate then.
*/
static void jni_process_end(qore_process_end_e reason, void* arg) noexcept {
    switch (reason) {
        case QPE_CLEANUP:
            Globals::closeShutdownGateAtCleanup();
            break;
        case QPE_EXIT:
            Globals::announceShutdownGateClosing();
#ifdef DEBUG
            Globals::dbgContextMarker("jni-dbg: process end: exit: announced the closing of the shutdown gate\n");
#endif
            break;
        case QPE_QUICK_EXIT: {
            bool free = Globals::tryCloseShutdownGate();
#ifdef DEBUG
            Globals::dbgContextMarker(free
                ? "jni-dbg: process end: quick exit: the shutdown gate was free\n"
                : "jni-dbg: process end: quick exit: a check held the shutdown gate\n");
#else
            (void)free;
#endif
            break;
        }
        default:
            // a reason added to a later library: announcing the closing never blocks
            Globals::announceShutdownGateClosing();
            break;
    }
}

//! Registers the module's process-end callback (qore#7173)
static void jni_register_process_end() {
    assert(!jni_process_end_id);
    int64_t id = qore_register_process_end_callback(jni_process_end, nullptr);
    if (id > 0) {
        jni_process_end_id = id;
    } else {
        // the process has started to end; the gate is closed when the module is deleted, as with a library that has
        // no process-end callbacks
        printd(5, "jni_register_process_end(): the process has started to end; the callback is not registered\n");
    }
}

//! Deregisters the module's process-end callback, if it is registered; never waits (qore#7173)
static void jni_deregister_process_end() noexcept {
    if (!jni_process_end_id) {
        return;
    }
    int64_t id = jni_process_end_id;
    jni_process_end_id = 0;
    // a child process created with fork() runs none of the parent's callbacks, which libqore forgets there
    if (jni::Jvm::isForkedChild()) {
        return;
    }
    qore_deregister_process_end_callback(id);
}
#endif

static bool bootstrap = false;
static bool already_initialized = false;
static bool deferred_ns_init = false;

// Ensures the JVM is quiesced before process exit even when the module's del
// function is never run.  The `oload --compile-java` / `--kotlinc` / validation
// workers spawned by qorus-core finish by calling the Qore exit() builtin, which
// (for a single-threaded Qore process) calls C exit() — running atexit handlers
// and static destructors but NOT the Qore module-manager teardown that would
// otherwise invoke jni_module_delete() -> Jvm::destroyVM().  If the JVM is left
// running while libqore's static destructors tear down global state, a JVM daemon
// thread (GC, JIT, Reference-Handler, NativeCleanup) can fault (SIGSEGV) and die
// fatally inside the JVM<->Qore chained signal handler, crashing the process.
//
// Registering this handler from jni_module_init() (after createVM() succeeds)
// guarantees it runs before those static destructors: C++ runs atexit handlers
// and static destructors in reverse order of registration/construction, and the
// module is initialized long after libqore's globals are constructed, so our
// handler runs first.  destroyVM() is idempotent, so this is a no-op when the
// normal del path already ran.  Only registered when we created the VM ourselves
// (not when a host process passed in an existing JVM via the jvm-ptr option).
static void jni_atexit_destroy_vm() noexcept {
    // when the JVM ends the process (see Jvm::isExiting()), destroyVM() leaves the JVM, which can be neither called
    // nor destroyed; the global Program is abandoned in any case, as its static destructor must not run
    // an atexit handler must never propagate an exception: a failure is reported, and the JVM is destroyed
    // nonetheless (qore#6788)
    // Prevent the global Program's static destructor from running after
    // function-local libqore synchronization objects have been torn down.
    // the handler does work only if the module's delete function did not run (ex: the process ended with the Qore
    // exit() function), when the state of the Qore library cannot be relied on, so an error is not converted to a
    // Qore exception to report it
    jni::jni_report_set_plain();
    jni::jni_teardown_step("abandoning the global context", [] () { Globals::abandonGlobalContext(); });
    jni::Jvm::destroyVM();
}

//! Returns the description of an exception that failed the module's initialization, as the text of the error
/** A Java exception is described as text, as the global context Program, which converts a Java exception to a %Qore
    exception with its Java object, could not be created; another exception is converted, and its error code and
    description are returned.  No exception is left pending in the JVM or reported as unhandled.
*/
static QoreStringNode* jni_init_error_desc(jni::Exception& e) {
    JavaException* je = dynamic_cast<JavaException*>(&e);
    if (je) {
        return je->toString();
    }
    ExceptionSink xsink;
    e.convert(&xsink);
    if (!xsink) {
        return new QoreStringNode("unknown error");
    }
    QoreStringNodeValueHelper err(xsink.getExceptionErr());
    QoreStringNodeValueHelper desc(xsink.getExceptionDesc());
    // the module's errors are in the default encoding
    SimpleRefHolder<QoreStringNode> rv(new QoreStringNodeMaker("%s: %s", err->c_str(), desc->c_str()));
    xsink.clear();
    return rv.release();
}

QoreStringNode* jni_module_init_finalize(bool system) {
    tclist.push(jni_thread_cleanup, nullptr);

    try {
        QoreProgram* pgm = Globals::createJavaContextProgram();
        if (!pgm) {
            // no global context Program is created once the module's shutdown has started
            throw jni::BasicException("the jni module is being shut down; it cannot be initialized");
        }
        printd(5, "jni_module_init_finalize() pgm: %p\n", pgm);
        // issue #4006: ensure there is a program context for initialization
        QoreProgramContextHelper pgm_ctx(pgm);

        qjcm.init(pgm, already_initialized);
    } catch (jni::Exception& e) {
        // the error is described while the JVM still runs; it is the error of the module's initialization (ex: a
        // classpath error in the QORE_JNI_CLASSPATH environment variable: qore#6778, qore#6779)
        SimpleRefHolder<QoreStringNode> err;
        if (!system) {
            err = jni_init_error_desc(e);
        }
        tclist.pop(false);
        jni_release_signals();
        jni::Jvm::destroyVM();
        if (system) {
            throw;
        }
        return err.release();
    }

    ExceptionSink xsink;
    // the option is set by a value that is True in a boolean context, as documented; False, NULL and NOTHING leave
    // it off
    ValueHolder v(qore_get_module_option("jni", "compat-types"), &xsink);
    if (v->getAsBool()) {
        jni_compat_types = true;
    }

    jni::jni_qore_init_done = true;

    printd(5, "jni_module_init_finalize() jni module init done\n");
    return nullptr;
}

//! Drops everything the jni module caches for a Program that is being torn down
/** Called by libqore for every Program before its namespace data is cleared - see
    qore_register_program_cleanup_callback().
*/
static void jni_program_cleanup(QoreProgram* pgm) noexcept {
    // libqore calls this from the teardown of the Program, where no C++ exception may propagate (qore#6788)
    // first, before the Program's jni data is destroyed and before the caches below are purged, so that no operation
    // fills them again: the operations of other threads on the jdbc connections that the Program opened complete, and
    // no new one uses it (qore#7665)
    jni::jni_teardown_step("marking the jdbc connections of a Program deleted", [pgm] () {
        jni::QoreJdbcProgramState::programDeleted(pgm);
    });
    jni::jni_teardown_step("purging the generated bindings of a Program", [pgm] () {
        jni::purge_generated_bindings(pgm);
    });
    jni::jni_teardown_step("purging the module root namespace cache of a Program", [pgm] () {
        jni::purge_module_root_ns_cache(pgm);
    });
    jni::jni_teardown_step("purging the shared class records of a Program", [pgm] () {
        jni::jni_purge_shared_classes(*pgm);
    });
    // the values of the static final fields read when they are used, and the pending class types of the Program,
    // before its declarations are released (qore#7703)
    jni::jni_teardown_step("purging the static final field values of a Program", [pgm] () {
        jni::jni_purge_lazy_field_values(pgm);
    });
    jni::jni_teardown_step("releasing the pending class types of a Program", [pgm] () {
        jni::jni_purge_program_pending_classes(pgm);
    });
}

//! Undoes what a failed jni_module_init() set up
/** libqore unloads a module whose initialization fails without calling its del function, so everything the
    initialization registered with libqore or created must be released here: a callback, a handler, or a JVM left
    behind would refer to the module's code after it is unmapped (ex: the program cleanup callback was called for
    every Program destroyed afterwards, which crashed the process), and memory the module allocated would be lost.
    Steps are undone in the reverse order of jni_module_init(), as in jni_module_delete().

    @param vm_created true if the initialization created the JVM, which is then destroyed, as its native methods and
    threads run the module's code; a JVM passed in with the \c jvm-ptr option is left to its owner
*/
static void jni_module_init_rollback(bool vm_created) noexcept {
    // called from a scope guard, also while an exception propagates: a step that fails is reported, and the rollback
    // continues (qore#6788)
    jni::jni_teardown_step("clearing the generated bindings", [] () { clear_generated_bindings(); });
    // the Program created for the Java context, if any, is destroyed while the program cleanup callback is still
    // registered, so its cached entries are purged
    jni::jni_teardown_step("clearing the global context", [] () { Globals::clearGlobalContext(); });
    jni::jni_teardown_step("destroying the class map", [] () {
        // the JavaArray class is created before the Java classes, and a namespace of the class map owns it once the
        // initialization adds it at its end: a failed initialization deletes it here when no namespace owns it; it is
        // deleted after the classes, whose variants can take it (qore#7985)
        QoreClass* unowned_array_class = QC_JAVAARRAY && !QC_JAVAARRAY->getNamespace() ? QC_JAVAARRAY : nullptr;
        // the class map's namespaces exist from the module's load on, also if they were never initialized
        ExceptionSink xsink;
        qjcm.destroy(xsink);
        // a failure to release them cannot be reported, as the module initialization already failed
        xsink.clear();
        // deleted with the public holder (the destructor of QoreClass is not public)
        QoreClassHolder array_class_holder(unowned_array_class);
        // the class no longer exists in either case
        QC_JAVAARRAY = nullptr;
    });
    if (vm_created) {
        // stops the NativeCleanup thread, releases the global references, and destroys the JVM; the atexit handler
        // registered for the JVM then has nothing to do
        jni::Jvm::destroyVM();
    }
}

static void jni_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink) {
    if (jni_init_failed) {
        xsink.raiseException("MODULE-INIT-ERROR", "jni module initialization failed");
        return;
    }
    printd(5, "jni_module_init()\n");
    // the administrator's strict provider allowlist, from the environment, as the module's other settings
    // (qore#5742)
    jni_provider_allowlist_init();
#ifdef DEBUG
    // a test fail point that is reached before Jni::dbg_jni_fail_point() can be called
    {
        QoreStringNode* err = dbg_jni_set_env_fail_point();
        if (err) {
            xsink.raiseException("MODULE-INIT-ERROR", err);
            return;
        }
    }
#endif
#ifdef QORE_JNI_HAS_COMMAND_CONTEXT
    // the issuer rules and the commands are kept in two tables: every command must have a rule and every rule a
    // command, or a command would fall back to the rule for unlisted commands
    assert(jni_command_rules_match_commands());
#endif

    jni::jni_qore_init = true;

    // get_module_root_ns() caches borrowed QoreNamespace pointers keyed by the owning Program;
    // those namespaces die with the Program and its address is then reused, so the entries must
    // go before the namespaces do or a later Program inherits pointers to freed memory
    qore_register_program_cleanup_callback(jni_program_cleanup);
#ifdef QORE_HAS_PROCESS_END_CALLBACKS
    // the shutdown gate is closed when qore_cleanup() starts, before libqore is torn down (qore#7173)
    jni_register_process_end();
#endif

    // everything set up below is undone if the initialization fails, also when an exception propagates, as the
    // module is then unloaded without its del function being called (see jni_module_init_rollback())
    bool init_done = false;
    bool signals_assigned = false;
    bool fork_handler_registered = false;
    bool vm_created = false;
    ON_BLOCK_EXIT([&]() {
        if (init_done) {
            return;
        }
        jni_init_failed = true;
#ifdef QORE_HAS_PROCESS_END_CALLBACKS
        // first, so that the callback does not run while the rollback destroys what it uses
        jni_deregister_process_end();
#endif
        jni_module_init_rollback(vm_created);
        if (fork_handler_registered) {
            jni::Jvm::unregisterForkHandler();
        }
        if (signals_assigned) {
            // jni_module_init_finalize() releases them itself when it fails, in which case this has no effect
            jni_release_signals();
        }
#ifndef Q_WINDOWS
        else if (jvm_sr_reserved) {
            // the suspend/resume signal was reserved alone, but the reservation of the others did not complete
            qore_release_signal(jvm_sr_reserved, QORE_JNI_MODULE_NAME);
            jni_reblock_sr_signal();
        }
#endif
        qore_deregister_program_cleanup_callback(jni_program_cleanup);
    });

    qore_set_module_option("jni", "jni-version", JNI_VERSION_21);

    // fail closed: the options of a JVM that the host started cannot be checked or set (qore#7023)
    {
        QoreString restricted;
        if (!SystemEnvironment::get("QORE_JNI_RESTRICTED_JVM", restricted) && q_parse_bool(restricted.c_str())) {
            ValueHolder host_jvm(qore_get_module_option("jni", "jvm-ptr"), nullptr);
            if (host_jvm->getType() == NT_INT) {
                xsink.raiseException("MODULE-INIT-ERROR", "QORE_JNI_RESTRICTED_JVM is set, but the module was given "
                    "a JVM that it did not start, whose options it cannot restrict");
                return;
            }
        }
    }

    sig_vec = jvm_sys_signals;
#ifndef Q_WINDOWS
    // the JVM's suspend/resume signal if the module chose it and tells the JVM with _JAVA_SR_SIGNUM, otherwise 0
    int sr_chosen = 0;
    // the JVM's suspend/resume signal is reserved too (qore#6707); unlike the signals above, it cannot be taken over
    // from the library (ex: if _JAVA_SR_SIGNUM names the library's internal signal), so it is reserved alone first,
    // which fails if the library or another module manages it
    int sr_sig = 0;
    // allocated first, so that nothing can fail once the signal is reserved
    sig_vec.reserve(sig_vec.size() + 1);
    {
        ValueHolder host_jvm(qore_get_module_option("jni", "jvm-ptr"), nullptr);
#ifdef QORE_JNI_CHOOSE_SR_SIGNAL
        // the module chooses the signal for a JVM that it creates, unless the user has set _JAVA_SR_SIGNUM
        if (host_jvm->getType() != NT_INT && !SystemEnvironment::isSet("_JAVA_SR_SIGNUM")) {
            bool rt = false;
            sr_sig = jni_choose_sr_signal(rt);
            if (!sr_sig) {
#if defined(SIGRTMIN) && defined(SIGRTMAX)
                if (rt) {
                    xsink.raiseException("MODULE-INIT-ERROR", "the jni module cannot start the JVM: no real-time "
                        "signal from SIGRTMAX down to SIGRTMIN+2 (%d - %d) is free for the JVM to suspend and resume "
                        "its threads with (each has a handler installed in the process or a Qore handler, or is "
                        "managed by the Qore library or another module); set _JAVA_SR_SIGNUM to choose the signal",
                        SIGRTMAX, SIGRTMIN + 2);
                    return;
                }
#endif
                xsink.raiseException("MODULE-INIT-ERROR", "the jni module cannot start the JVM: neither SIGVTALRM "
                    "nor SIGPROF is free for the JVM to suspend and resume its threads with (each has a handler "
                    "installed in the process or a Qore handler, or is managed by the Qore library or another "
                    "module); set _JAVA_SR_SIGNUM to choose the signal");
                return;
            }
            sr_chosen = sr_sig;
        }
#endif
        if (!sr_chosen) {
            // the signal that the user set in _JAVA_SR_SIGNUM, or that the host process's JVM uses (SIGUSR2 by
            // default)
            sr_sig = jvm_sr_signal();
        }
    }
    bool sr_alone = std::find(sig_vec.begin(), sig_vec.end(), sr_sig) == sig_vec.end();
    if (sr_alone) {
        if (!sr_chosen) {
            QoreStringNode* err = jni_reserve_sr_signal(sr_sig);
            if (err) {
                xsink.raiseException("MODULE-INIT-ERROR", err);
                return;
            }
        }
        sig_vec.push_back(sr_sig);
    }
#endif
    // the error is owned until the exception takes it, so that it is not leaked if a call before can fail to allocate
    // (qore#8872)
    SimpleRefHolder<QoreStringNode> err(qore_reassign_signals(sig_vec, QORE_JNI_MODULE_NAME, true));
    if (err) {
#ifndef Q_WINDOWS
        if (sr_alone) {
            qore_release_signal(sr_sig, QORE_JNI_MODULE_NAME);
            jni_reblock_sr_signal();
            sig_vec.pop_back();
        }
#endif
        xsink.raiseException("MODULE-INIT-ERROR", err.release());
        return;
    }
    signals_assigned = true;

    // marks a child process created with fork() after the JVM is started, which cannot use the JVM (see
    // jni::Jvm::isForkedChild()), and initializes the save object callback lock again in the child; registered before
    // the JVM is started, so that no fork() is missed, and removed
    // when the module is deleted, or here if its initialization fails, as the module is then unloaded
    if (jni::Jvm::registerForkHandler()) {
        jni::jni_raise_no_memory(&xsink, "register its handler for fork()");
        return;
    }
    fork_handler_registered = true;

    ValueHolder jvm_ptr(qore_get_module_option("jni", "jvm-ptr"), nullptr);
    if (jvm_ptr->getType() == NT_INT) {
        jni::Jvm::setVmPtr(reinterpret_cast<JavaVM*>(jvm_ptr->getAsBigInt()));
        already_initialized = true;
        Globals::setAlreadyInitialized();
    } else {
        already_initialized = false;
        try {
#ifdef QORE_JNI_CHOOSE_SR_SIGNAL
            // _JAVA_SR_SIGNUM is set only while the JVM is created
            JniSrSignalEnv sr_env;
            if (sr_env.set(sr_chosen)) {
                err = errno == EAGAIN
                    ? new QoreStringNodeMaker("cannot set _JAVA_SR_SIGNUM to %d: another thread set or changed the "
                        "variable meanwhile", sr_chosen)
                    : new QoreStringNodeMaker("cannot set _JAVA_SR_SIGNUM to %d: %s", sr_chosen, strerror(errno));
            } else {
                err = jni::Jvm::createVM();
            }
#else
            err = jni::Jvm::createVM();
#endif
        } catch (jni::Exception& e) {
            ExceptionSink xsink;
            e.convert(&xsink);
            const QoreValue desc = xsink.getExceptionDesc();
            if (desc.getType() == NT_STRING) {
                QoreStringValueHelper desc_str(desc);
                err = new QoreStringNode(**desc_str);
            } else {
                err = new QoreStringNode("unknown exception calling Jvm::createVM()");
            }
        }
        if (err) {
            err->prepend("Could not create the Java Virtual Machine: ");
            xsink.raiseException("MODULE-INIT-ERROR", err.release());
            return;
        }
        vm_created = true;

        // We created the VM, so we own its teardown: register an atexit handler to
        // quiesce the JVM before C exit() runs static destructors, covering exit
        // paths that bypass jni_module_delete() (see jni_atexit_destroy_vm()).
        // A registration failure is non-fatal — the JVM is still fully usable; only
        // the bare-exit() teardown safety net is lost — so log it and continue.
        if (atexit(jni_atexit_destroy_vm)) {
            printd(0, "jni module: failed to register atexit JVM teardown handler; "
                "the JVM will not be quiesced on exit paths that bypass module teardown\n");
        }
    }

    try {
        bootstrap = Globals::init();
    } catch (QoreStandardException &e) {
        throw;
    } catch (JavaException& e) {
        xsink.raiseException("MODULE-INIT-ERROR", e.toString());
        return;
    } catch (Exception &e) {
        // ex: a classpath error in the QORE_JNI_CLASSPATH environment variable, which is added when the global
        // context Program is created here (qore#6778, qore#6779)
        SimpleRefHolder<QoreStringNode> err(jni_init_error_desc(e));
        err->prepend("JVM initialization failed: ");
        xsink.raiseException("MODULE-INIT-ERROR", err.release());
        return;
    } catch (std::bad_alloc&) {
        // ex: the jni data of the global context Program cannot be attached to it; raised as the other errors of the
        // initialization instead of unwinding into libqore's module loader (qore#8872)
        jni_raise_callback_error(xsink, "initialize the module");
        return;
    }

    // Spawn the NativeCleanup C++ background thread now that the bootstrap
    // classes (NativeCleanup, NativeCleanup$Ref, the wrapper classes) are
    // defined and the JNI ID caches the thread depends on can be populated.
    try {
        Globals::startNativeCleanupThread();
    } catch (const std::system_error& e) {
        xsink.raiseException("MODULE-INIT-ERROR", "Failed to start native cleanup thread: system error %d (%s)",
            e.code().value(), e.what());
        return;
    } catch (const std::bad_alloc&) {
        xsink.raiseException("MODULE-INIT-ERROR", "Failed to start native cleanup thread: out of memory");
        return;
    } catch (JavaException& e) {
        xsink.raiseException("MODULE-INIT-ERROR", e.toString());
        return;
    } catch (Exception& e) {
        xsink.raiseException("MODULE-INIT-ERROR", "Failed to start native cleanup thread");
        return;
    }

    printd(5, "jni_module_init() initialized JVM\n");

    if (!bootstrap) {
        QoreStringNode* finalize_err = jni_module_init_finalize();
        if (finalize_err) {
            xsink.raiseException("MODULE-INIT-ERROR", finalize_err);
            return;
        }
    } else {
        jni::jni_qore_init_done = true;
    }

    // the jdbc DBI driver is registered last, as libqore has no API to deregister a driver: registered before a
    // step that fails, it would be left pointing to the code of the unloaded module
    jni::setup_jdbc_driver();
    init_done = true;
}

static void jni_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink) {
    QoreProgram* pgm = getProgram();
    // we can ignore the first program to be initialized when bootstrapping
    if (bootstrap && !deferred_ns_init) {
        deferred_ns_init = true;
        return;
    }
    assert(pgm->getRootNS() == rns);
    if (pgm->getExternalData("jni")) {
        return;
    }
    // libqore calls this with no handler for C++ exceptions, which must not unwind into it: an error is raised in
    // xsink, which fails the load of the module.  A Java exception raised while setting up the Program's class loader
    // and dynamic API must be converted here, while it is still pending in the JVM; left to unwind into the module
    // loader, it terminated the process; std::bad_alloc left the module loader's state inconsistent (qore#8872)
    try {
        // the namespace as it is after the module's initialization, without the classes other Programs imported
        QoreNamespace* jnins = qjcm.copyProgramJniNs();
        rns->addNamespace(jnins);
        // the data is released if the Program cannot take it (qore#8872)
        JniExternalProgramData::attach(pgm, new JniExternalProgramData(jnins, pgm));
    } catch (jni::Exception& e) {
        try {
            e.convert(&xsink);
        } catch (...) {
            jni_raise_callback_error(xsink, "add its namespace and data to the Program");
        }
    } catch (...) {
        // if no error can be raised, the Program has no jni data, which is created when it uses the module
        // (JniExternalProgramData::getCreateJniProgramData())
        jni_raise_callback_error(xsink, "add its namespace and data to the Program");
    }
}

// qore#6788: libqore calls this from its own teardown, where a C++ exception ends the process in std::terminate(), so
// a step that fails is reported (there is no exception sink) and the teardown continues with the next step
static void jni_module_delete() noexcept {
    // stop libqore calling into this module's code once it is unloaded
#ifdef QORE_HAS_PROCESS_END_CALLBACKS
    // the callback has run already if qore_cleanup() deletes the module; it is deregistered without waiting
    jni_deregister_process_end();
#endif
    qore_deregister_program_cleanup_callback(jni_program_cleanup);
    jni::jni_teardown_step("clearing the generated bindings", [] () { clear_generated_bindings(); });

    // clear all objects from stored classes before destroying the JVM (releases all global references)
    jni::jni_teardown_step("clearing the global context", [] () { Globals::clearGlobalContext(); });
#ifdef DEBUG
    // a test can make a Java thread call into Qore here, after the global context Program is gone, while the JVM still
    // runs (see Jni::dbg_jni_set_shutdown_window_hook())
    dbg_jni_run_shutdown_window_hook();
#endif
    jni::jni_teardown_step("destroying the class map", [] () {
        ExceptionSink xsink;
        qjcm.destroy(xsink);
    });
    tclist.pop(false);
    jni::Jvm::destroyVM();
    jni::Jvm::unregisterForkHandler();
#ifdef DEBUG
    // each global context Program created must have been deleted (qore#6799)
    dbg_jni_report_context_programs();
    Globals::dbgContextMarker("jni-dbg: the module has been deleted\n");
#endif
    // the signals reserved for the JVM stay reserved: the module is deleted as the library is torn down, or the JVM
    // belongs to the Java host (the jvm-ptr option) and keeps running, and its handlers stay installed in either case
}

static QoreNamespace* qore_jni_wildcard_import(QoreString& arg, QoreProgram* pgm, JniExternalProgramData* jpc) {
    if (arg[-2] != '.' || arg.strlen() < 3) {
        // the argument of the module command is UTF-8; the text of the error is in the default encoding
        throw QoreJniException("JNI-IMPORT-ERROR", "invalid import argument: '%s'",
            jni_utf8_to_default(arg.c_str()).c_str());
        return nullptr;
    }

    arg.terminate(arg.strlen() - 2);

    arg.replaceAll(".", "::");
    return jni_find_create_java_namespace_intern(arg, pgm);
}

// exported function
extern "C" QoreNamespace* jni_module_find_create_java_namespace(QoreString& arg, QoreProgram* pgm) {
    // the namespace's class handler loads Java classes when they are used: refused as an import (qore#5699); this
    // function has no exception sink, so a refusal returns nullptr, which its caller reports
    std::string refused;
    if (!jni_exported_import_allowed(pgm, refused)) {
        printd(LogLevel, "jni_module_find_create_java_namespace() '%s': %s\n", arg.c_str(), refused.c_str());
        return nullptr;
    }
    return jni_find_create_java_namespace_intern(arg, pgm);
}

//! Creates the Java namespace for a wildcard import; the caller has checked that the import is allowed
static QoreNamespace* jni_find_create_java_namespace_intern(QoreString& arg, QoreProgram* pgm) {
    arg.concat("::x");

    // create jni namespace in root namespace if necessary
    QoreNamespace* jns = pgm->getRootNS()->findLocalNamespace("Jni");

    QoreNamespace* ns = jns->findCreateNamespacePath(arg.c_str());
    printd(LogLevel, "jni_module_find_create_java_namespace() nsp: '%s' ns: %p '%s'\n", arg.c_str(), ns,
        ns->getName());
    ns->setClassHandler(jni_class_handler);

    return ns;
}

//! Returns true if the code that imports Java classes through an exported function may do so (qore#5699)
/** The exported functions jni_module_import() and jni_module_find_create_java_namespace() are called by other modules
    (module-python's Java loader), not through jni_module_parse_cmd(), so they apply the rule of the \c import command
    themselves: code that a governing sandbox does not trust with uncontrolled APIs is refused, and so is code with
    \c PO_NO_UNCONTROLLED_APIS.  The import is refused if either of these refuses it:
    - the Program that the classes are imported into: if it has \c PO_NO_UNCONTROLLED_APIS, no code can give it Java
      classes, whoever calls the loader (trusted code calling Python code in a standalone Program that does not allow
      uncontrolled APIs, for example)
    - the code that imports them: with module API 2.3 it is judged as the issuer of a module command is, with
      QoreModuleCommandRestrictions::getCallerRestrictions() (as the \c classpath option of the \c jdbc driver is):
      within a module command, its issuer; otherwise the code that calls into the loader, where the code of a library
      module has no parse options, only the sandbox that governs it, so the parse options that its Program inherited
      from the code that loaded it do not refuse it.  Before module API 2.3, the sandbox that governs the calling code
      is used.

    Called on the thread of the exported function, which %Qore knows (the Python code runs in a %Qore call).

    @param pgm the Program the classes are imported into
    @param refused set to a description of the refusal when the import is not allowed
*/
static bool jni_exported_import_allowed(const QoreProgram* pgm, std::string& refused) {
    // the Program that the classes are imported into
    if (pgm && (pgm->getParseOptions64() & PO_NO_UNCONTROLLED_APIS)) {
        refused = "a Program that does not allow uncontrolled APIs cannot import Java classes";
        return false;
    }
#ifdef QORE_JNI_HAS_COMMAND_CONTEXT
    // the restrictions that a module command issued by the same code would have; inside a module command, those of
    // its issuer
    QoreModuleCommandRestrictions caller = QoreModuleCommandRestrictions::getCallerRestrictions();
    if (caller.isSandboxed()) {
        refused = "sandboxed code cannot import Java classes";
        return false;
    }
    if (caller.hasAny(QoreParseOptions(PO_NO_UNCONTROLLED_APIS))) {
        refused = "code that does not allow uncontrolled APIs cannot import Java classes";
        return false;
    }
    return true;
#else
    // trust only, as for the jdbc driver and check_class_option(): importing a Java class is a direct use of an
    // uncontrolled API, which the core refuses on trust alone (qore#5741), so a sandbox that restricts nothing but does
    // not trust the code still refuses it
    if (jni_sandbox_restricts_caller(QoreSandboxManagerHelper::All)) {
        refused = "sandboxed code cannot import Java classes";
        return false;
    }
    return true;
#endif
}

// exported function
extern "C" int jni_module_import(ExceptionSink* xsink, QoreProgram* pgm, const char* import) {
    {
        std::string refused;
        if (!jni_exported_import_allowed(pgm, refused)) {
            xsink->raiseException("JNI-SANDBOX-ERROR", "cannot import Java class '%s': %s", import, refused.c_str());
            return -1;
        }
    }
    QoreString arg(import);
    try {
        // creating the Program's JNI context can raise a Java exception, which must be converted below
        JniExternalProgramData* jpc = JniExternalProgramData::getCreateJniProgramData(pgm);
        //printd(5, "jni_module_import '%s' jpc: %p jnins: %p pgm: %p\n", import, jpc, jpc->getJniNamespace(), pgm);
        if (arg[-1] != '*') {
            Env env;
            //printd(5, "jni_module_import() non wc lcc arg: '%s' (pgm: %p)\n", arg.c_str(), pgm);
            // the following call adds the class to the current program as well
            qjcm.findCreateQoreClass(env, arg.c_str(), pgm);
        } else {
            QoreNamespace* ns = qore_jni_wildcard_import(arg, pgm, jpc);
            if (!ns) {
                assert(*xsink);
                return -1;
            }
        }
    } catch (jni::Exception& e) {
        e.convert(xsink);
        return -1;
    }
    return 0;
}

#ifdef QORE_JNI_HAS_COMMAND_CONTEXT
//! The restrictions of the issuing code that refuse a module command (qore#5699)
struct JniCommandIssuerRule {
    //! the restricting parse options that refuse the command; ignored if \c all_restricted is set
    int64 mask;
    //! true if the command is refused to every restricted issuer: it changes state that every Program shares
    bool all_restricted;
    //! what the command does, for the error
    const char* what;
    //! true if the command is not checked: it changes only flags of its target Program
    bool exempt = false;
};

//! The issuer rules of every module command in mcmap; a command that is not listed is refused to restricted issuers
static const std::map<std::string, JniCommandIssuerRule> jni_command_issuer_rules = {
    // flags of the target Program
    {"set-compat-types", {0, false, "sets the type compatibility of the Program", true}},
    {"mark-module-injected", {0, false, "marks a module as injected in the Program", true}},
    // loads Java classes, running their static initializers; a wildcard import loads them when they are used
    {"import", {PO_NO_UNCONTROLLED_APIS, false, "imports Java classes"}},
    // loads jars or classes from the filesystem into the Program's class loader
    {"add-classpath", {PO_NO_UNCONTROLLED_APIS | PO_NO_FILESYSTEM, false, "adds to the Program's classpath"}},
    {"add-relative-classpath", {PO_NO_UNCONTROLLED_APIS | PO_NO_FILESYSTEM, false,
        "adds to the Program's classpath"}},
    // the parent class loader that every Program shares
    {"global-add-classpath", {0, true, "changes the classpath of every Program"}},
    {"global-add-relative-classpath", {0, true, "changes the classpath of every Program"}},
    // defines and runs code
    {"define-class", {PO_NO_UNCONTROLLED_APIS | PO_NO_EMBEDDED_LOGIC, false, "defines a Java class"}},
    {"define-pending-class", {PO_NO_UNCONTROLLED_APIS | PO_NO_EMBEDDED_LOGIC, false, "defines a Java class"}},
    {"kotlin-eval", {PO_NO_UNCONTROLLED_APIS | PO_NO_EMBEDDED_LOGIC, false, "runs Kotlin code"}},
    // process-wide state
    {"set-property", {0, true, "sets a system property of the JVM"}},
    {"register-shared-class", {0, true, "makes the class of this Program the class of every Program"}},
    {"set-java-thread-policy", {0, true, "sets the policy of the Java threads of the process"}},
};

#ifndef NDEBUG
//! Returns true if every module command in mcmap has an issuer rule and every issuer rule a command
static bool jni_command_rules_match_commands() {
    if (mcmap.size() != jni_command_issuer_rules.size()) {
        return false;
    }
    for (const auto& i : mcmap) {
        if (jni_command_issuer_rules.find(i.first) == jni_command_issuer_rules.end()) {
            return false;
        }
    }
    return true;
}
#endif

//! Refuses a module command to an issuer that may not do what it does (qore#5699)
/** The command is judged by the restrictions of the code that issued it (QoreModuleCommandContext), which Qore
    captures before it switches to the target Program: a sandboxed issuer is refused every command that is listed in
    jni_command_issuer_rules, and an issuer with a restricting parse option is refused the commands that the option
    forbids (every restricted issuer for the commands that change state that every Program shares).  Code of a library
    module has no parse options, so only a sandbox restricts its commands.

    @param name the command
    @param xsink raises \c JNI-SANDBOX-ERROR when the command is refused

    @return 0 if the command is allowed, -1 if an exception was raised
*/
static int jni_check_command_issuer(const char* name, ExceptionSink* xsink) {
    auto i = jni_command_issuer_rules.find(name);
    if (i != jni_command_issuer_rules.end() && i->second.exempt) {
        return 0;
    }
    const QoreModuleCommandContext* ctx = QoreModuleCommandContext::get();
    if (!ctx) {
        // the core gives every command a context: none means the issuer is unknown
        xsink->raiseException("JNI-SANDBOX-ERROR", "the issuer of the \"%s\" module command is unknown", name);
        return -1;
    }
    if (i == jni_command_issuer_rules.end()) {
        // a command with no rule is refused to every restricted issuer (fail closed)
        QoreStringMaker what("use the \"%s\" module command", name);
        return ctx->check(QoreModuleCommandRestrictions::getRestrictingOptions(), true, "JNI-SANDBOX-ERROR",
            what.c_str(), xsink);
    }
    QoreStringMaker what("use the \"%s\" module command, which %s", name, i->second.what);
    const QoreParseOptions mask = i->second.all_restricted
        ? QoreModuleCommandRestrictions::getRestrictingOptions()
        : QoreParseOptions(i->second.mask);
    return ctx->check(mask, true, "JNI-SANDBOX-ERROR", what.c_str(), xsink);
}

//! Returns true if the target-side parse-option checks of a command apply (qore#5699)
/** When the command's issuer is its target Program, the issuer's restrictions (checked by jni_check_command_issuer())
    are that Program's, except for the directives of a library module, which have none (only a sandbox restricts
    them): the target's own parse options, which a module's Program inherits from the code that loads it, must not
    refuse them.  For a command issued into another Program, the target's options still apply.
*/
static bool jni_check_target_options() {
    const QoreModuleCommandContext* ctx = QoreModuleCommandContext::get();
    return !ctx || ctx->getIssuerProgram() != ctx->getTargetProgram();
}
#else
//! Before module API 2.3, the target-side checks are the only checks
static bool jni_check_target_options() {
    return true;
}
#endif

static void jni_module_parse_cmd(const QoreString& cmd_arg, ExceptionSink* xsink) {
    // the command can be in any encoding: it is processed in UTF-8, in which its arguments are passed to Java (ex:
    // a class name, a system property, Kotlin code)
    TempEncodingHelper cmd_utf8(cmd_arg, QCS_UTF8, xsink);
    if (*xsink) {
        return;
    }
    const QoreString& cmd = **cmd_utf8;
    printd(LogLevel, "jni_module_parse_cmd() cmd: '%s'\n", cmd.c_str());

    const char* p = strchr(cmd.c_str(), ' ');

    if (!p) {
        // the description shows the command as it was given, in its encoding, as Qore appends it to the description
        SimpleRefHolder<QoreStringNode> desc(new QoreStringNode(cmd_arg.getEncoding()));
        desc->sprintf("missing command name in parse command: '%s'", cmd_arg.c_str());
        xsink->raiseException("JNI-PARSE-COMMAND-ERROR", desc.release());
        return;
    }

    QoreString str(&cmd, p - cmd.c_str());

    QoreString arg(cmd);

    arg.replace(0, p - cmd.c_str() + 1, (const char*)0);
    arg.trim();

    mcmap_t::const_iterator i = mcmap.find(str.c_str());
    if (i == mcmap.end()) {
        // the description shows the command as it was given, in its encoding, as Qore appends it to the description
        const char* cmd_end = strchr(cmd_arg.c_str(), ' ');
        QoreString name(&cmd_arg, cmd_end ? cmd_end - cmd_arg.c_str() : cmd_arg.size());
        SimpleRefHolder<QoreStringNode> desc(new QoreStringNode(cmd_arg.getEncoding()));
        desc->sprintf("unrecognized command '%s' in '%s' (valid commands: ", name.c_str(), cmd_arg.c_str());
        for (mcmap_t::const_iterator i = mcmap.begin(), e = mcmap.end(); i != e; ++i) {
            if (i != mcmap.begin()) {
                desc->concat(", ");
            }
            desc->sprintf("'%s'", i->first.c_str());
        }
        desc->concat(')');
        xsink->raiseException("JNI-PARSE-COMMAND-ERROR", desc.release());
        return;
    }

#ifdef QORE_JNI_HAS_COMMAND_CONTEXT
    // the issuer first (qore#5699); the commands also check the target Program and its sandbox
    if (jni_check_command_issuer(str.c_str(), xsink)) {
        return;
    }
#endif

    // we must use "getProgram()" here for the parse context QoreProgram
    QoreProgram* pgm = getProgram();
    // a module command acts for the Program that it is issued in (its issuer has been checked above): the Java code
    // that it runs (class loading, class definition) calls into that Program, also when trusted code issues it into a
    // Program that a sandbox governs (qore#7023, qore#7041)
    JniJavaCallerScope caller(pgm);
    try {
        // creating the Program's JNI context can raise a Java exception, which must be converted below
        JniExternalProgramData* jpc = JniExternalProgramData::getCreateJniProgramData(pgm);
        i->second(arg, pgm, jpc);
    } catch (jni::Exception& e) {
        e.convert(xsink);
    }
}

static void qore_jni_mc_import(const QoreString& cmd_arg, QoreProgram* pgm, JniExternalProgramData* jpc) {
    QoreString arg(cmd_arg);
    assert(pgm);
    assert(pgm->checkFeature(QORE_JNI_MODULE_NAME));

    // process import statement
    printd(LogLevel, "qore_jni_mc_import() pgm: %p arg: %s c: %c\n", pgm, arg.c_str(), arg[-1]);

    // see if there is a wildcard at the end
    if (arg[-1] == '*') {
        // the package is a NUL-terminated namespace path from here on, so a name with a NUL character is refused
        // (qore#6738)
        jni_check_name(arg.c_str(), arg.size(), "package name", "package names");
        qore_jni_wildcard_import(arg, pgm, jpc);
    } else {
        // the name is a NUL-terminated string from here on, so a name with a NUL character is refused (qore#6738)
        jni_check_name(arg.c_str(), arg.size(), "class name", "class names");
        printd(LogLevel, "jni_module_parse_cmd() non wc lcc arg: '%s' (pgm: %p)\n", arg.c_str(), pgm);
        Env env;
        env.callVoidMethod(jpc->getClassLoader(), Globals::methodQoreURLClassLoaderSetContext, nullptr);
        // the following call adds the class to the current program as well
        qjcm.findCreateQoreClass(env, arg.c_str(), pgm, jpc);
    }
}

//! Refuses a module command that runs Java code, or changes state of the JVM, to sandboxed and restricted code
/** These commands do what an uncontrolled API does: they change state that every Program shares (the parent
    classpath, JVM system properties, the owners of shared dynamic classes), or they run Java code that the module
    command names or defines.  So they are refused:
    - in a Program that does not allow uncontrolled APIs (\c PO_NO_UNCONTROLLED_APIS), where the module's functions
      and Java classes are not available either
    - to any governing sandbox, also through a policy barrier or a system-policy capability: a sandboxed Program must
      not change what trusted Programs load or how the JVM connects for them

    @param cmd the module command, for the error
    @param pgm the Program that the command is issued in
    @param what what the command does, for the error

    @throw JNI-SANDBOX-ERROR the command is issued in a restricted Program or under a sandbox
*/
static void jni_check_uncontrolled_cmd(const char* cmd, const QoreProgram* pgm, const char* what) {
    if (pgm && jni_check_target_options() && (pgm->getParseOptions64() & PO_NO_UNCONTROLLED_APIS)) {
        throw QoreJniException("JNI-SANDBOX-ERROR", "the \"%s\" module command %s, so it cannot be used in a Program "
            "that does not allow uncontrolled APIs", cmd, what);
    }
    // trust only, as for the jdbc driver and check_class_option(): the module command is a direct use of an
    // uncontrolled API, which the core refuses on trust alone (qore#5741), so a sandbox that restricts nothing but does
    // not trust the code still refuses it
    if (jni_sandbox_restricts_caller(QoreSandboxManagerHelper::All)) {
        throw QoreJniException("JNI-SANDBOX-ERROR", "sandboxed code cannot use the \"%s\" module command, which %s",
            cmd, what);
    }
}

//! Refuses a class definition module command in a Program that does not allow uncontrolled APIs
/** Defining a class from byte code is running Java code: its static initializer runs when the class is first used,
    as when its constants are imported, so it is an uncontrolled API.

    @param cmd the module command, for the error
    @param pgm the Program that the command is issued in

    @throw JNI-SANDBOX-ERROR the Program does not allow uncontrolled APIs
*/
static void jni_check_define_class_restricted(const char* cmd, const QoreProgram* pgm) {
    if (pgm && jni_check_target_options() && (pgm->getParseOptions64() & PO_NO_UNCONTROLLED_APIS)) {
        throw QoreJniException("JNI-SANDBOX-ERROR", "the \"%s\" module command defines Java code, so it cannot be used "
            "in a Program that does not allow uncontrolled APIs", cmd);
    }
}

//! Refuses a classpath module command to sandboxed code where its policy does not allow it
/** A \c global-* command changes the classpath that every Program shares, so a sandboxed Program could make trusted
    Programs load its classes: it is refused as jni_check_uncontrolled_cmd() describes.  A Program's own classpath is
    checked against the filesystem policy file by file, as jni_check_classpath_policy() describes, so that sandboxed
    code reads no class or resource from a path its policy denies.

    @param cmd the module command, for the error
    @param pgm the Program that the command is issued in
    @param classpath the classpath: entries separated by the system path separator or \c ';', as
    QoreURLClassLoader.addPath() splits them
    @param global if the command changes the classpath that every Program shares

    @return the checked classpath, to be given to JniExternalProgramData::addClasspath(), or a null reference if no
    filesystem policy governs the classpath, and for a \c global-* command

    @throw JNI-SANDBOX-ERROR sandboxed or restricted code uses a \c global-* classpath command
    @throw FILESYSTEM-ACCESS-DENIED the sandbox policy denies reading a classpath entry
    @throw JNI-CLASSPATH-ERROR the sandbox policy denies reading a file that a wildcard entry selects or that a
    manifest \c Class-Path attribute names, or a manifest \c Class-Path entry cannot be checked

    @see jni_check_classpath_policy()
*/
LocalReference<jobject> jni_check_classpath_sandbox(const char* cmd, const QoreProgram* pgm, Env& env,
        jstring classpath, bool global) {
    if (global) {
        jni_check_uncontrolled_cmd(cmd, pgm, "changes the classpath of every Program");
        // a sandbox can trust its code with uncontrolled APIs and still restrict the filesystem: the entry of the
        // shared classpath would carry no policy, and an entry with none is not checked (qore#7276)
        QoreSandboxManagerHelper governing(QoreSandboxManagerHelper::Policy);
        if (governing && governing->filesystemRestricts()) {
            throw QoreJniException("JNI-SANDBOX-ERROR", "the \"%s\" module command changes the classpath of every "
                "Program, so it cannot be used under a sandbox filesystem policy", cmd);
        }
        return nullptr;
    }
    // the filesystem policy, as for Qore's own file operations
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
    return jni_check_classpath_policy(smh.get(), env, classpath);
}

//! Returns a Java string in UTF-8, or an empty string for null
static std::string jni_classpath_string(Env& env, jstring str) {
    if (!str) {
        return std::string();
    }
    Env::GetStringUtfChars chars(env, str);
    return std::string(chars.c_str(), chars.size());
}

LocalReference<jobject> jni_check_classpath_policy(QoreSandboxManager* policy, Env& env, jstring classpath) {
    if (!policy) {
        return nullptr;
    }
    // the classpath is resolved once, in Java, and the same object is then added, so that every file that is added
    // is one that is checked here (qore#6818); each path is as the JVM uses it (made absolute
    // against its user.dir, with symbolic links resolved), in the bytes that the JVM passes to the operating system
    // for it, so that the policy judges the representation that is used, and a wildcard entry is its directory and
    // each file that it selects
    jvalue jargs[4];
    jargs[0].l = classpath;
    // a JDK feature version for the check of manifest Class-Path attributes to assume as well as the running JDK's,
    // which can only make the check stricter: 0 for none; only a debug build can pass one, for its tests (qore#6822)
    jargs[1].i = 0;
#ifdef DEBUG
    jargs[1].i = dbg_jni_classpath_jdk_feature.load(std::memory_order_acquire);
#endif
    // a sandbox that does not restrict the filesystem (ex: one for interrupts or limits only) still refuses a special
    // file with an archive name, which the class loader would open, but not one with another name, which it does not;
    // a manifest Class-Path entry must have an exact path only for a caller whose filesystem access is restricted
    // (qore#7349), and cannot name another location for one whose network access is restricted (qore#7195).  The policy
    // is bound to the entries below exactly when the classpath is resolved as restricted for the filesystem; an entry
    // added while the policy restricts nothing there is not bound, so tightening the policy later does not reach it
    const bool restricts = policy->filesystemRestricts();
    jargs[2].z = restricts ? JNI_TRUE : JNI_FALSE;
    jargs[3].z = policy->networkRestricts() ? JNI_TRUE : JNI_FALSE;
    LocalReference<jobject> rc = env.callStaticObjectMethod(Globals::classQoreSandbox,
        Globals::methodQoreSandboxResolveClasspath, jargs);
    // the elements grow as they are checked: after an element is allowed, the jars and directories that its manifest
    // Class-Path attribute names are added as further elements, so that each of them is checked before it is opened,
    // and every file that the class loader reaches through a manifest is checked too (qore#6822)
    for (jint i = 0; i < env.callIntMethod(rc, Globals::methodResolvedClasspathSize, nullptr); ++i) {
        jvalue ji;
        ji.i = i;
        LocalReference<jbyteArray> bytes = env.callObjectMethod(rc, Globals::methodResolvedClasspathEncodedPath,
            &ji).as<jbyteArray>();
        jsize len = env.getArrayLength(bytes);
        // the bytes have no NUL: a path with one is refused when it is encoded
        std::string entry(static_cast<size_t>(len), '\0');
        if (len) {
            env.getByteArrayRegion(bytes, 0, len, reinterpret_cast<jbyte*>(&entry[0]));
        }
        // read before the check, so that no Java call is made while the sink holds an exception
        bool match = env.callBooleanMethod(rc, Globals::methodResolvedClasspathIsWildcardMatch, &ji);
        LocalReference<jstring> jreferrer = env.callObjectMethod(rc, Globals::methodResolvedClasspathManifestReferrer,
            &ji).as<jstring>();
        bool named = jreferrer;
        // the entry as the caller gave it: the only path that a denial names
        LocalReference<jstring> jgiven = env.callObjectMethod(rc, Globals::methodResolvedClasspathGivenEntry,
            &ji).as<jstring>();
        std::string given = jni_classpath_string(env, jgiven);
        {
            ExceptionSink xsink;
            if (!policy->checkFilesystemAccess(entry.c_str(), QSEC_READ, &xsink)) {
                // any denial refuses the whole classpath, and nothing is added; a file that a wildcard selected or
                // that a manifest named is refused as a classpath error that names it, as a classpath that would add
                // only some of its files would load another classpath than the one given (qore#6818, qore#6822)
                // the path that was checked is a resolved one, which the code that gave the classpath may not be
                // allowed to know, so an error names only the entry that it gave
                // every failure of the check is the same denial: an error that resolving the path raised would tell
                // what is at a path that the caller may not be allowed to know about
                xsink.clear();
                if (match || named) {
                    if (named) {
                        throw QoreJniException("JNI-CLASSPATH-ERROR", "cannot add the classpath entry '%s': a file "
                            "that its manifest Class-Path attribute names is not allowed by the sandbox filesystem "
                            "policy", given.c_str());
                    }
                    throw QoreJniException("JNI-CLASSPATH-ERROR", "cannot add the wildcard classpath entry '%s': a "
                        "file that it selects is not allowed by the sandbox filesystem policy", given.c_str());
                }
                throw QoreJniException("FILESYSTEM-ACCESS-DENIED", "the classpath entry '%s' is not allowed by the "
                    "sandbox filesystem policy", given.c_str());
            }
        }
        // an element that cannot be checked refuses the classpath; only after the policy has allowed its path, as the
        // reason tells what the file is
        LocalReference<jstring> refusal = env.callObjectMethod(rc, Globals::methodResolvedClasspathRefusal,
            &ji).as<jstring>();
        if (refusal) {
            std::string msg = jni_classpath_string(env, refusal);
            throw QoreJniException("JNI-CLASSPATH-ERROR", "cannot add the classpath: %s", msg.c_str());
        }
        // the element is allowed: the entries of its manifest Class-Path, if any, are added to be checked
        jvalue args[2];
        args[0].l = rc;
        args[1].i = i;
        env.callStaticVoidMethod(Globals::classQoreSandbox, Globals::methodQoreSandboxExpandClasspath, args);
    }
    if (restricts) {
        // every class and resource lookup below the entries applies this policy, on any thread; the classpath takes
        // the reference, unless the call raises an exception, in which case it took nothing
        jni_bind_classpath_policy(env, rc, policy);
    }
    return rc;
}

//! Returns a module command's argument in the default encoding
/** The command is processed in UTF-8 (see jni_module_parse_cmd()); a classpath is made in the default encoding, the
    encoding of Qore's file names, of the Program's script directory and of the environment variables that
    q_env_subst() substitutes, before it is converted once to the Java string that is both checked and used; a
    module name is compared with Qore's module names, which are in the default encoding too

    @throw XsinkException the argument cannot be converted to the default encoding
*/
static QoreString jni_cmd_default_arg(const QoreString& arg) {
    ExceptionSink xsink;
    TempEncodingHelper str(arg, QCS_DEFAULT, &xsink);
    if (xsink) {
        throw XsinkException(xsink);
    }
    return QoreString(*str);
}

static void qore_jni_mc_global_add_classpath(const QoreString& cmd_arg, QoreProgram* pgm,
        JniExternalProgramData* jpc) {
    QoreString arg = jni_cmd_default_arg(cmd_arg);
    // a classpath with a NUL character is refused before it is used in any way (qore#6771)
    jni_check_classpath(arg, "JNI-ERROR");
    q_env_subst(arg);
    Env env;
    LocalReference<jstring> jcp = env.newPathString(arg);
    jni_check_classpath_sandbox("global-add-classpath", pgm, env, jcp, true);
    printd(LogLevel, "qore_jni_mc_global_add_classpath() jpc: %p arg: '%s'\n", jpc, arg.c_str());
    jpc->addGlobalClasspath(env, jcp, "global-add-classpath");
}

static void qore_jni_mc_global_add_relative_classpath(const QoreString& arg, QoreProgram* pgm,
        JniExternalProgramData* jpc) {
    SimpleRefHolder<QoreStringNode> cwd_str;

    assert(pgm);
    cwd_str = pgm->getScriptDir();

    if (!cwd_str) {
        char* cwd = getcwd(nullptr, 0);
        if (!cwd) {
            throw QoreJniException("JNI-GLOBAL-ADD-RELATIVE-CLASSPATH-ERROR", "cannot determine relative path; there "
                "is no information in the Program context and cannot get current working directory: %s",
                strerror(errno));
        }
        ON_BLOCK_EXIT(free, cwd);
        cwd_str = new QoreStringNode(cwd);
    }

    // the path in the default encoding, as the script directory is; a path with a NUL character is refused before
    // it is used in any way (qore#6771)
    QoreString rel = jni_cmd_default_arg(arg);
    jni_check_classpath(rel, "JNI-ERROR");
    cwd_str->concat(QORE_DIR_SEP);
    cwd_str->concat(rel.c_str(), rel.size());
    q_normalize_path(**cwd_str);

    cwd_str->concat('/');

    printd(LogLevel, "qore_jni_mc_global_add_relative_classpath() arg: '%s' cwd: '%s'\n", arg.c_str(),
        cwd_str->c_str());
    Env env;
    LocalReference<jstring> jcp = env.newPathString(QoreString(cwd_str->c_str(), QCS_DEFAULT));
    jni_check_classpath_sandbox("global-add-relative-classpath", pgm, env, jcp, true);

    jpc->addGlobalClasspath(env, jcp, "global-add-relative-classpath");
}

static void qore_jni_mc_add_classpath(const QoreString& cmd_arg, QoreProgram* pgm, JniExternalProgramData* jpc) {
    QoreString arg = jni_cmd_default_arg(cmd_arg);
    // a classpath with a NUL character is refused before it is used in any way (qore#6771)
    jni_check_classpath(arg, "JNI-ERROR");
    q_env_subst(arg);
    printd(LogLevel, "qore_jni_mc_add_classpath() jpc: %p arg: '%s'\n", jpc, arg.c_str());
    // one Java string is both checked and added
    Env env;
    LocalReference<jstring> jcp = env.newPathString(arg);
    LocalReference<jobject> checked = jni_check_classpath_sandbox("add-classpath", pgm, env, jcp, false);
    jpc->addClasspath(env, jcp, "add-classpath", checked);
}

static void qore_jni_mc_add_relative_classpath(const QoreString& arg, QoreProgram* pgm, JniExternalProgramData* jpc) {
    SimpleRefHolder<QoreStringNode> cwd_str;

    assert(pgm);
    cwd_str = pgm->getScriptDir();

    if (!cwd_str) {
        char* cwd = getcwd(nullptr, 0);
        if (!cwd) {
            throw QoreJniException("JNI-ADD-RELATIVE-CLASSPATH-ERROR", "cannot determine relative path; there is no "
                "information in the Program context and cannot get current working directory: %s", strerror(errno));
        }
        ON_BLOCK_EXIT(free, cwd);
        cwd_str = new QoreStringNode(cwd);
    }

    // the path in the default encoding, as the script directory is; a path with a NUL character is refused before
    // it is used in any way (qore#6771)
    QoreString rel = jni_cmd_default_arg(arg);
    jni_check_classpath(rel, "JNI-ERROR");
    cwd_str->concat(QORE_DIR_SEP);
    cwd_str->concat(rel.c_str(), rel.size());
    q_normalize_path(**cwd_str);

    cwd_str->concat('/');

    printd(LogLevel, "qore_jni_mc_add_relative_classpath() arg: '%s' cwd: '%s'\n", arg.c_str(), cwd_str->c_str());
    // one Java string is both checked and added
    Env env;
    LocalReference<jstring> jcp = env.newPathString(QoreString(cwd_str->c_str(), QCS_DEFAULT));
    LocalReference<jobject> checked = jni_check_classpath_sandbox("add-relative-classpath", pgm, env, jcp, false);

    jpc->addClasspath(env, jcp, "add-relative-classpath", checked);
}

static void qore_jni_mc_define_pending_class(const QoreString& arg, QoreProgram* pgm, JniExternalProgramData* jpc) {
    jni_check_define_class_restricted("define-pending-class", pgm);
    assert(pgm);
    assert(pgm->checkFeature(QORE_JNI_MODULE_NAME));

    // find end of name; the whole argument is searched, as it can have a NUL character (qore#6738)
    const char* name_end = static_cast<const char*>(memchr(arg.c_str(), ' ', arg.size()));
    if (!name_end) {
        throw QoreJniException("JNI-DEFINE-CLASS-ERROR", "cannot find the end of the class name in the "
            "'define-pending-class' directive");
    }
    qore_offset_t end = name_end - arg.c_str();
    QoreString java_name(&arg, end);
    // a class name with a NUL character is refused, as it is for the other commands, which would cut it at the NUL
    // character (qore#6738)
    jni_check_name(java_name.c_str(), java_name.size(), "class name", "class names");
    QoreString base64(arg.c_str() + end + 1);
    ExceptionSink xsink;
    SimpleRefHolder<BinaryNode> byte_code(base64.parseBase64(&xsink));
    if (xsink) {
        throw XsinkException(xsink);
    }
    jni::Env env;
    assert(jpc);

    printd(5, "define-pending-class %s pgm: %p loader: %x\n", java_name.c_str(), pgm,
        env.callIntMethod((jobject)jpc->getClassLoader(), jni::Globals::methodObjectHashCode, nullptr));

    // convert java name to dot name; QoreURLClassLoader.addPendingClass() requires the dot name
    java_name.replaceAll("/", ".");

    // add the byte code as a pending class
    LocalReference<jstring> jname = env.newString(java_name.c_str(), java_name.size());
    LocalReference<jbyteArray> jbyte_code = QoreToJava::makeByteArray(env, **byte_code);

    std::vector<jvalue> jargs(2);
    jargs[0].l = jname;
    jargs[1].l = jbyte_code;

    env.callVoidMethod(jpc->getClassLoader(), Globals::methodQoreURLClassLoaderAddPendingClass, &jargs[0]);
}

static void qore_jni_mc_define_class(const QoreString& arg, QoreProgram* pgm, JniExternalProgramData* jpc) {
    jni_check_define_class_restricted("define-class", pgm);
    assert(pgm);
    assert(pgm->checkFeature(QORE_JNI_MODULE_NAME));
    assert(jpc);

    // find end of name; the whole argument is searched, as it can have a NUL character (qore#6738)
    const char* name_end = static_cast<const char*>(memchr(arg.c_str(), ' ', arg.size()));
    if (!name_end) {
        throw QoreJniException("JNI-DEFINE-CLASS-ERROR", "cannot find the end of the class name in the "
            "'define-class' directive");
    }
    qore_offset_t end = name_end - arg.c_str();
    QoreString java_name(&arg, end);
    // the name is a NUL-terminated string from here on, so a name with a NUL character is refused (qore#6738)
    jni_check_name(java_name.c_str(), java_name.size(), "class name", "class names");
    QoreString base64(arg.c_str() + end + 1);
    ExceptionSink xsink;
    SimpleRefHolder<BinaryNode> byte_code(base64.parseBase64(&xsink));
    if (xsink) {
        throw XsinkException(xsink);
    }
    jni::Env env;

    // The loader ownership probe is only needed for the debug invariant.
#ifndef NDEBUG
    QoreProgram* ptr = reinterpret_cast<QoreProgram*>(env.callLongMethod(jpc->getClassLoader(),
        Globals::methodQoreURLClassLoaderGetPtr, nullptr));
    assert(ptr == pgm);
#endif

    env.callVoidMethod(jpc->getClassLoader(), Globals::methodQoreURLClassLoaderSetContext, nullptr);
    //printd(5, "qore_jni_mc_define_class() jpc: %p name: '%s' class size: %d\n", jpc, java_name.c_str(),
    //    byte_code->size());

    // conver to binary name
    QoreString binary_name(java_name);
    binary_name.replaceAll("/", ".");

    assert(jpc->getClassLoader());

    // Define the class in the loader of the QoreProgram that owns the underlying QoreClass
    // so every consumer Program references the same Class object.  Defining in the
    // consumer's loader instead leaves child / parent classes in disjoint loaders and the
    // JVM rejects cross-loader override resolution and field references with
    // "loader constraint violation" / NoClassDefFoundError.  See Globals::getCanonicalLoader
    // for the dispatch rules — qoremod.<mod>.<X> routes by module, qore.<X>.<Y>... routes
    // by QoreClass lookup.  When no owning Program can be determined (genuinely
    // anonymous / per-Program classes) we fall back to the consumer loader.
    jobject define_loader = jpc->getClassLoader();
    {
        jobject canon = Globals::getCanonicalLoader(env, jpc->getClassLoader(), binary_name.c_str());
        if (canon) {
            define_loader = canon;
        }
    }
    // a sandboxed Program defines classes only in its own loader: in the loader of another Program, its byte code
    // would become the class that the other Program, and every Program that it serves, loads under that name
    if (!env.isSameObject(define_loader, jpc->getClassLoader())) {
        // trust only, as for the jdbc driver and check_class_option(): defining a class in another Program's loader is
        // a direct use of an uncontrolled API, which the core refuses on trust alone (qore#5741), so a sandbox that
        // restricts nothing but does not trust the code still refuses it
        if (jni_sandbox_restricts_caller(QoreSandboxManagerHelper::All)) {
            // the class name of the module command is UTF-8; the text of the error is in the default encoding
            throw QoreJniException("JNI-SANDBOX-ERROR", "sandboxed code cannot use the \"define-class\" module "
                "command to define class '%s', which belongs to another Program",
                jni_utf8_to_default(binary_name.c_str()).c_str());
        }
    }

    LocalReference<jclass> jcls = Globals::findDefineClass(env, binary_name.c_str(), define_loader,
        static_cast<const unsigned char*>(byte_code->getPtr()), byte_code->size());

    // import the class immediately
    qjcm.findCreateQoreClassInProgram(binary_name, java_name.c_str(), new Class(jcls), pgm);
}

static void qore_jni_mc_set_compat_types(const QoreString& arg, QoreProgram* pgm, JniExternalProgramData* jpc) {
    assert(pgm);
    assert(pgm->checkFeature(QORE_JNI_MODULE_NAME));
    assert(jpc);

    bool compat_types = q_parse_bool(arg.c_str());
    jpc->overrideCompatTypes(compat_types);
}

// set-java-thread-policy strict: from now on, Java threads whose Qore caller is not known reach no Program by a Program
// pointer, as once code that a sandbox governs has called Java in the process; it cannot be undone (qore#7023)
static void qore_jni_mc_set_java_thread_policy(const QoreString& arg, QoreProgram* pgm, JniExternalProgramData* jpc) {
    jni_check_uncontrolled_cmd("set-java-thread-policy", pgm, "sets the policy of the Java threads of the process");
    QoreString policy(arg);
    policy.trim();
    if (policy != "strict") {
        throw QoreJniException("JNI-ERROR", "the 'set-java-thread-policy' command takes 'strict' as its argument; "
            "got '%s'", policy.c_str());
    }
    jni_set_java_thread_policy_strict();
}

static void qore_jni_mc_set_property(const QoreString& arg, QoreProgram* pgm, JniExternalProgramData* jpc) {
    jni_check_uncontrolled_cmd("set-property", pgm, "sets a system property of the JVM");
    assert(pgm);
    assert(pgm->checkFeature(QORE_JNI_MODULE_NAME));
    assert(jpc);

    // find end of property name
    qore_offset_t end = arg.find(' ');
    if (end == -1) {
        throw QoreJniException("JNI-SET-PROPERTY-ERROR", "cannot find the end of the property name in the "
            "'set-property' directive");
    }

    QoreString property(&arg, end);
    QoreString value(arg.c_str() + end + 1, arg.size() - end - 1, QCS_UTF8);

    //printd(5, "qore_jni_mc_set_property() '%s' = '%s'\n", property.c_str(), value.c_str());

    jni::Env env;

    LocalReference<jstring> jprop = env.newString(property.c_str(), property.size());
    LocalReference<jstring> jval = env.newString(value.c_str(), value.size());

    std::vector<jvalue> jargs(2);
    jargs[0].l = jprop;
    jargs[1].l = jval;

    LocalReference<jstring> str = env.callStaticObjectMethod(Globals::classSystem,
        Globals::methodSystemSetProperty, &jargs[0]).as<jstring>();
    str = nullptr;
}

static void qore_jni_mc_mark_module_injected(const QoreString& arg, QoreProgram* pgm, JniExternalProgramData* jpc) {
    assert(pgm);
    assert(pgm->checkFeature(QORE_JNI_MODULE_NAME));
    assert(jpc);

    // a module name is a NUL-terminated string, so a name with a NUL character is refused (qore#6738)
    jni_check_name(arg.c_str(), arg.size(), "module name", "module names");
    // module names are in the default encoding
    jpc->addInjectedModule(jni_cmd_default_arg(arg).c_str());
}

static void qore_jni_mc_register_shared_class(const QoreString& arg, QoreProgram* pgm,
        JniExternalProgramData* jpc) {
    jni_check_uncontrolled_cmd("register-shared-class", pgm, "makes the class of this Program the class of every "
        "Program");
    assert(pgm);
    assert(pgm->checkFeature(QORE_JNI_MODULE_NAME));
    assert(jpc);

    // a class name with a NUL character is refused, as it is for the other commands, which would cut it at the NUL
    // character (qore#6738)
    jni_check_name(arg.c_str(), arg.size(), "class name", "class names");
    Env env;
    LocalReference<jstring> jname = env.newString(arg.c_str(), arg.size());
    jvalue jarg;
    jarg.l = jname;
    env.callVoidMethod(jpc->getClassLoader(), Globals::methodQoreURLClassLoaderRegisterSharedDynamicClass, &jarg);
    // recorded once the class loader accepted the name
    jni_record_shared_class(arg.c_str(), *pgm);
}

static void qore_jni_mc_kotlin_eval(const QoreString& arg, QoreProgram* pgm, JniExternalProgramData* jpc) {
    jni_check_uncontrolled_cmd("kotlin-eval", pgm, "runs Kotlin code");
    assert(pgm);
    assert(pgm->checkFeature(QORE_JNI_MODULE_NAME));
    assert(jpc);

    jni::Env env;
    // qore#6551: the script engine's discovery, which the first use makes through the thread's context class loader
    // and whose failure is kept, and the evaluation run in the context of the Program being parsed
    env.callVoidMethod(jpc->getClassLoader(), Globals::methodQoreURLClassLoaderSetContext, nullptr);

    // Initialize the Kotlin script engine if not already done
    Globals::initKotlinScriptEngine();

    if (!Globals::classKotlinScriptEngine) {
        throw QoreJniException("KOTLIN-SCRIPTING-NOT-AVAILABLE",
            "Kotlin scripting is not available - KotlinScriptEngine class not found");
    }

    // Check if scripting is available
    jboolean available = env.callStaticBooleanMethod(Globals::classKotlinScriptEngine,
        Globals::methodKotlinScriptEngineIsAvailable, nullptr);

    if (!available) {
        // Get the error message
        LocalReference<jstring> errMsg = env.callStaticObjectMethod(Globals::classKotlinScriptEngine,
            Globals::methodKotlinScriptEngineGetInitError, nullptr).as<jstring>();
        if (errMsg) {
            Env::GetStringUtfChars err(env, errMsg);
            // the message from Java is UTF-8; the text of the error is in the default encoding
            throw QoreJniException("KOTLIN-SCRIPTING-NOT-AVAILABLE", "Kotlin scripting is not available: %s",
                jni_utf8_to_default(err.c_str()).c_str());
        } else {
            throw QoreJniException("KOTLIN-SCRIPTING-NOT-AVAILABLE",
                "Kotlin scripting is not available - ensure kotlin-scripting-jsr223 JARs are in the classpath");
        }
    }

    // Evaluate the Kotlin code
    LocalReference<jstring> jscript = env.newString(arg.c_str(), arg.size());
    std::vector<jvalue> jargs(1);
    jargs[0].l = jscript;

    LocalReference<jobject> result = env.callStaticObjectMethod(Globals::classKotlinScriptEngine,
        Globals::methodKotlinScriptEngineEval, &jargs[0]);

    // Result is discarded for module command - use kotlin_eval() function for return value
    printd(5, "qore_jni_mc_kotlin_eval() executed Kotlin code successfully\n");
}

//! Returns true if the sandbox manager \a mgr does not trust the code it governs with uncontrolled APIs
static bool jni_manager_refuses_uncontrolled(const QoreSandboxManager* mgr) {
    if (!mgr) {
        return false;
    }
#if defined(_QORE_HAS_SANDBOX_RESTRICTS_API)
    return !mgr->trustsUncontrolledApis();
#elif defined(_QORE_HAS_SANDBOX_UNCONTROLLED_API_POLICY)
    // the uncontrolled-API policy decides, which these headers already AND over the members of a composition (as in
    // QoreJniClassMap's check of sandboxes)
    return !mgr->getUncontrolledApiPolicy();
#else
    // without the uncontrolled-API policy of sandboxes, any sandbox restricts its code
    return true;
#endif
}

//! Returns true if the parse options of \a pgm restrict the code being parsed in it
/** The code of a library module (a module from a module directory that the process has from its start, see
    QoreModuleManager::isTrustedModulePath(); not one found through a path that the loading code added) has no parse
    options, only the sandbox that governs it: its Program inherits the parse options of the code
    that first loaded it, which do not restrict the module's own code.  With module API 2.3, the code being parsed is
    judged with QoreModuleCommandRestrictions::getCallerRestrictions() when it is the code of \a pgm, which gives the
    code of a library module no parse options; otherwise the parse options of \a pgm apply.
*/
static bool jni_class_handler_options_apply(const QoreProgram* pgm) {
#ifdef QORE_JNI_HAS_COMMAND_CONTEXT
    if (getProgram() == pgm) {
        return QoreModuleCommandRestrictions::getCallerRestrictions().hasAny(
            QoreParseOptions(PO_NO_UNCONTROLLED_APIS));
    }
#endif
    return true;
}

//! Returns true if the code of \a pgm may not use uncontrolled APIs, so that its class handler loads no Java class
/** The class handler runs while the code of the Program is parsed, and finding a class that is not yet loaded loads
    and initializes it, which runs Java code of the class (its static initializers) before any use of the class could
    be refused.  Java classes are uncontrolled APIs, so the lookup is refused, before the class is loaded, to a Program
    whose code may not use them:
    - a Program with \c PO_NO_UNCONTROLLED_APIS, except for the code of a library module, whose Program has only
      the options that it inherited from the code that first loaded it (jni_class_handler_options_apply())
    - a Program whose own sandbox does not trust its code with uncontrolled APIs
    - a Program that code under such a sandbox created or added code to (qore_program_get_creator_sandbox()); defence
      in depth: no case is known where this check alone refuses, as the governing sandbox of code parsed in such a
      Program includes the sandbox of its creator
    - code that parses under a governing sandbox that does not allow uncontrolled APIs, as the sandbox of code that
      adds code to another Program is attached to that Program only when the code is committed
*/
static bool jni_class_handler_refused(QoreProgram* pgm) {
    assert(pgm);
    if ((pgm->getParseOptions64() & PO_NO_UNCONTROLLED_APIS) && jni_class_handler_options_apply(pgm)) {
        return true;
    }
    {
        QoreSandboxManagerHelper own(pgm);
        if (jni_manager_refuses_uncontrolled(own.get())) {
            return true;
        }
    }
#ifdef _QORE_HAS_PROGRAM_CREATOR_SANDBOX
    QoreSandboxManager* policy = nullptr;
    SimpleRefHolder<QoreSandboxManager> creator(qore_program_get_creator_sandbox(pgm, &policy));
    SimpleRefHolder<QoreSandboxManager> creator_policy(policy);
    if (jni_manager_refuses_uncontrolled(*creator) || jni_manager_refuses_uncontrolled(*creator_policy)) {
        return true;
    }
#endif
    // the code that parses: the sandbox of code that adds code to a Program is attached to the Program only when the
    // code is committed
    return jni_sandbox_restricts_caller(QoreSandboxManagerHelper::All);
}

QoreClass* jni_class_handler(QoreNamespace* ns, const char* cname) {
    // get full class path
    QoreString cp(ns->getName());
    cp.concat('.');
    cp.concat(cname);

    const QoreNamespace* jns = ns;
    while (true) {
        printd(LogLevel, "jni_class_handler() ns: %p (%s) jns: %p (%s) cname: %s\n", ns, ns->getName(), jns,
            jns->getName(), cname);
        jns = jns->getParent();
        assert(jns);
        if (!strcmp(jns->getName(), "Jni"))
            break;
        cp.prepend(".");
        cp.prepend(jns->getName());
    }

    printd(LogLevel, "jni_class_handler() ns: %p cname: %s cp: %s\n", ns, cname, cp.c_str());

    QoreProgram* pgm = ns->getProgram();
    assert(pgm);
    // refused before the class is looked up: the class is not found, and the parse raises its error for the class name
    if (jni_class_handler_refused(pgm)) {
        printd(LogLevel, "jni_class_handler() cp: %s refused: the Program may not use uncontrolled APIs\n",
            cp.c_str());
        return nullptr;
    }
    // the parse that calls the handler takes no exception from it: a request that is pending is raised by the next
    // check that is made after the lookup
    QoreCancelDeferralHelper cancel_deferral;
    try {
        Env env;
        QoreClass* qc = qjcm.findCreateQoreClass(env, cp.c_str(), pgm);
        printd(LogLevel, "jni_class_handler() cp: %s returning qc: %p\n", cp.c_str(), qc);
        return qc;
    } catch (jni::JavaException& e) {
        // ignore class not found exceptions here
        e.ignoreOrRethrowNoClass();
    } catch (JniClassCreationCycleException& e) {
        // the class's creation would have waited forever for another thread (qore#8135); the Qore library calls the
        // handler while code is parsed and takes no exception from it: the class is not found, so that the parse
        // raises its error for the class name, and the reason is displayed on the console
        ExceptionSink xsink;
        e.convert(&xsink);
    } catch (jni::Exception& e) {
        // display exception info on the console as an unhandled exception
        {
            ExceptionSink xsink;
            e.convert(&xsink);
        }
        assert(false);
    }
    return nullptr;
}

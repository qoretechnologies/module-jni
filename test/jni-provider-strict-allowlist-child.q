#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# The child process of jni-provider-strict-allowlist.qtest: the strict provider allowlist of the jni module is
# process-wide state that is read from the environment when the module is loaded and that can only grow, so each case
# runs in a process of its own.  The mode is the first argument, then the allowed class and the allowed directory;
# each check prints "<label>\t<result>", where the result is "ok" or "<error>: <description>", and the child prints
# "end" when it ran to its end.

%modern
%no-child-restrictions
%prepend-module-path "${SCRIPT_DIR}/../build"
%prepend-module-path "${SCRIPT_DIR}/../qlib"
%prepend-module-path "${SCRIPT_DIR}/../build/qlib"
%prepend-module-path "${SCRIPT_DIR}/../build/qlib-qmod"
%prepend-module-path "${SCRIPT_DIR}"

#! The code of the Programs that the checks run in; the functions of the jni module's strict provider allowlist are
#! resolved at run time, so that the checks also run with a module that has none
const Code = "
string sub run_code(code c) {
    try {
        c();
        return \"ok\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + \": \" + ex.desc;
    }
}

JdbcDataProvider::JdbcConnection sub jdbc(hash<auto> opts) {
    return new JdbcDataProvider::JdbcConnection(\"j\", \"j\", \"jdbc-dp://x\", {}, {\"user\": \"u\",
        \"password\": \"p\"} + opts);
}

JakartaJmsDataProvider::JmsConnection sub jms(hash<auto> opts) {
    return new JakartaJmsDataProvider::JmsConnection(\"m\", \"m\", \"jms://127.0.0.1:1\", {}, opts);
}

# the JDBC data provider of a connection with the driver class or classpath
string sub use_jdbc(hash<auto> opts) {
    return run_code(sub () { jdbc(opts).getDataProvider(); });
}

# the JMS connection factory of a connection with the factory class and provider classpath
string sub use_jms(hash<auto> opts) {
    return run_code(sub () { jms(opts).get(False); });
}

string sub check_class(string cls) {
    return run_code(sub () {
        call_function(\"Jni::org::qore::jni::check_provider_class\", \"qore-test\", \"placeholder\", cls);
    });
}

string sub check_classpath(string cp) {
    return run_code(sub () {
        call_function(\"Jni::org::qore::jni::check_provider_classpath\", \"qore-test\", \"placeholder\", cp);
    });
}

bool sub enabled() {
    try {
        return call_function(\"Jni::org::qore::jni::provider_allowlist_enabled\");
    } catch (hash<ExceptionInfo> ex) {
        # a jni module without the strict provider allowlist
        return False;
    }
}

string sub allow_class(string cls) {
    return run_code(allow_class_closure(cls));
}

code sub allow_class_closure(string cls) {
    return sub () { call_function(\"Jni::org::qore::jni::allow_provider_class\", cls); };
}

string sub allow_classpath(string path) {
    return run_code(sub () { call_function(\"Jni::org::qore::jni::allow_provider_classpath\", path); });
}

string sub enable() {
    return run_code(sub () { call_function(\"Jni::org::qore::jni::enable_provider_allowlist\"); });
}

AllowlistLentLibrary::AllowlistAdmin sub admin() {
    return new AllowlistLentLibrary::AllowlistAdmin();
}

string sub lent_call(object admin, string what, *string arg) {
    switch (what) {
        case \"enable\": return admin.enableProviderAllowlist();
        case \"class\": return admin.allowProviderClass(arg);
        case \"classpath\": return admin.allowProviderClasspath(arg);
    }
    return \"unknown \" + what;
}

string sub use_lent_jdbc(object c) {
    return run_code(sub () { c.getDataProvider(); });
}
";

#! The code of the jdbc driver's classpath option, for the Programs that may use databases
const DbiCode = "
# the classpath option of the jdbc driver, applied when the datasource is opened
string sub use_dbi(string cp) {
    return run_code(sub () {
        Datasource ds(\"jdbc:u/p@jdbc:qore-none://x\");
        ds.setOption(\"classpath\", cp);
        ds.open();
    });
}
";

#! Returns a Program with the given parse options (and sandbox) that loaded the modules
Program sub get_program(int po, bool sandboxed = False) {
    Program p(PO_NEW_STYLE | po);
    if (sandboxed) {
        p.setSandboxManager(new SandboxManager());
    }
    map p.loadModule($1), ("jni", "JdbcDataProvider", "JakartaJmsDataProvider", "AllowlistLentLibrary");
    p.parse(Code + (po & PO_NO_DATABASE ? "" : DbiCode), "jni-provider-strict-allowlist");
    return p;
}

#! Prints the result of a check
sub out(string label, auto result) {
    # one line per check
    string str = result.typeCode() == NT_BOOLEAN ? (result ? "True" : "False") : sprintf("%s", result);
    printf("%s\t%s\n", label, replace(str, "\n", " "));
}

#! The class values for the allowed class
hash<string, string> sub class_values(string cls) {
    return {
        "allowed": cls,
        "slash": replace(cls, ".", "/"),
        "other": cls + "Other",
        "padded": " " + cls,
        "array": "[L" + cls + ";",
        "package": cls.substr(0, cls.rfind(".")),
    };
}

#! The classpath values for the allowed directory
hash<string, string> sub classpath_values(string dir) {
    string other = dirname(dir) + "/other-qore-test-dir";
    return {
        "dir": dir,
        "trailing": dir + "/",
        "jar": dir + "/driver.jar",
        "wildcard": dir + "/*",
        "sub": dir + "/sub/x.jar",
        "two": dir + "/a.jar:" + dir + "/b.jar",
        "semicolon": dir + "/a.jar;" + dir + "/b.jar",
        "other": other + "/x.jar",
        "sibling": dir + "x/y.jar",
        "parent": dir + "/../other-qore-test-dir/x.jar",
        "dot": dir + "/./x.jar",
        "double": dir + "//x.jar",
        "relative": dir.substr(1) + "/x.jar",
        "env": dir + "/$HOME.jar",
        "mixed": dir + "/a.jar:" + other + "/b.jar",
        "comma": dir + "/a.jar," + other + "/b.jar",
        "wild-mid": dir + "/*/x.jar",
        "backslash": dir + "/..\\other-qore-test-dir\\x.jar",
        "above": dirname(dir),
        "root": "/",
    };
}

#! Prints the results of every value in every entry path
sub out_values(Program p, string cls, string dir) {
    out("enabled", p.callFunction("enabled"));
    foreach hash<auto> i in (class_values(cls).pairIterator()) {
        out("class:" + i.key + ":check", p.callFunction("check_class", i.value));
        out("class:" + i.key + ":jdbc", p.callFunction("use_jdbc", {"driver_class": i.value}));
        out("class:" + i.key + ":jms", p.callFunction("use_jms", {"connection_factory_class": i.value}));
    }
    foreach hash<auto> i in (classpath_values(dir).pairIterator()) {
        out("cp:" + i.key + ":check", p.callFunction("check_classpath", i.value));
        out("cp:" + i.key + ":jdbc", p.callFunction("use_jdbc", {"classpath": i.value}));
        out("cp:" + i.key + ":jms", p.callFunction("use_jms", {"connection_factory_class": cls,
            "provider_classpath": i.value}));
        out("cp:" + i.key + ":dbi", p.callFunction("use_dbi", i.value));
    }
    # a value in another encoding is checked as it is used, in the default encoding; ISO-8859-1 is an encoding that
    # every iconv has (musl's has no UTF-7); these paths are ASCII, so they check the parent and prefix rules of a
    # converted value: the conversion itself is checked by the "setter-encoding" mode with a non-ASCII path
    out("cpx:latin1-parent:check", p.callFunction("check_classpath", convert_encoding(dir + "/../other/x.jar",
        "ISO-8859-1")));
    out("cpx:latin1-allowed:check", p.callFunction("check_classpath", convert_encoding(dir + "/x.jar",
        "ISO-8859-1")));
}

#! Returns "proc" if the jni module reads the environment that the process started with from /proc/self/environ,
#! "current" if it reads the current environment when it is initialized instead
string sub startup_env_source() {
    if (Platform.OS != "Linux") {
        return "current";
    }
    try {
        ReadOnlyFile f("/proc/self/environ");
        f.readBinary(-1);
        return "proc";
    } catch (hash<ExceptionInfo> ex) {
        return "current";
    }
}

string mode = shift ARGV ?? "";
string cls = shift ARGV ?? "com.example.qoretest.AllowedDriver";
string dir = shift ARGV ?? "/nonexistent-qore-test-dir/allowed";

# a change of the environment after the start, before the jni module is loaded, changes nothing
switch (mode) {
    case "setenv": setenv("QORE_JNI_PROVIDER_ALLOWED_CLASSPATHS", dir); break;
    case "unsetenv":
        unsetenv("QORE_JNI_PROVIDER_ALLOWED_CLASSES");
        unsetenv("QORE_JNI_PROVIDER_ALLOWED_CLASSPATHS");
        break;
}

map load_module($1), ("jni", "JdbcDataProvider", "JakartaJmsDataProvider", "AllowlistLentLibrary");
Program tp = get_program(0);

# where the jni module read the environment that the process started with: on Linux, /proc/self/environ when it can
# be read; otherwise the current environment when the module was initialized
out("startup-env", startup_env_source());

switch (mode) {
    # the values with what the environment allowed, if anything
    case "paths":
    case "setenv":
    case "unsetenv": {
        out_values(tp, cls, dir);
        break;
    }

    # the setters: the class and directory are allowed by trusted code, then the checks are run
    case "setter": {
        out("enabled-before", tp.callFunction("enabled"));
        out("allow-class", tp.callFunction("allow_class", cls));
        out("allow-classpath", tp.callFunction("allow_classpath", dir));
        out_values(tp, cls, dir);
        break;
    }

    # the setters with values in another encoding: they are allowed as they are checked, in the default encoding
    case "setter-encoding": {
        string cdir = dirname(dir) + "/café";
        out("allow-class:utf16", tp.callFunction("allow_class", convert_encoding(cls, "UTF-16LE")));
        out("allow-classpath:latin1", tp.callFunction("allow_classpath", convert_encoding(cdir, "ISO-8859-1")));
        # invalid values stay invalid after the conversion
        out("allow-class:utf16-invalid", tp.callFunction("allow_class", convert_encoding("com..x", "UTF-16LE")));
        out("allow-classpath:latin1-invalid", tp.callFunction("allow_classpath", convert_encoding(cdir + "/../x",
            "ISO-8859-1")));
        out("enabled", tp.callFunction("enabled"));
        out("class:allowed:check", tp.callFunction("check_class", cls));
        out("class:allowed-utf16:check", tp.callFunction("check_class", convert_encoding(cls, "UTF-16LE")));
        out("class:other:check", tp.callFunction("check_class", cls + "Other"));
        out("class:invalid:check", tp.callFunction("check_class", "com..x"));
        out("cp:allowed:check", tp.callFunction("check_classpath", cdir + "/x.jar"));
        out("cp:allowed-latin1:check", tp.callFunction("check_classpath", convert_encoding(cdir + "/x.jar",
            "ISO-8859-1")));
        # the bytes of the value in the other encoding, as a string in the default encoding, are not a path that is
        # allowed
        out("cp:encoded:check", tp.callFunction("check_classpath",
            binary_to_string(convert_encoding(cdir + "/x.jar", "ISO-8859-1").toBinary())));
        out("cp:parent:check", tp.callFunction("check_classpath", dirname(dir) + "/x"));
        break;
    }

    # strict mode without an allowlist
    case "enable": {
        out("enabled-before", tp.callFunction("enabled"));
        out("enable", tp.callFunction("enable"));
        out_values(tp, cls, dir);
        break;
    }

    # the setters with invalid arguments; then the checks are run
    case "setter-invalid": {
        foreach string name in (" " + cls, cls + " ", "com..x", ".com.x", "com.x.", "com.x.Y[]", "[Lcom.x;", "1com.x",
                "com.x-y", "com.x y", "") {
            out("allow-class:" + name, tp.callFunction("allow_class", name));
        }
        foreach string path in ("relative/dir", "/", "", dir + "/", dir + "/../x", dir + "/./x", dir + "//x",
                dir + ":/x", dir + ";/x", dir + "/$X", dir + "/*", " " + dir) {
            out("allow-classpath:" + path, tp.callFunction("allow_classpath", path));
        }
        # the invalid calls changed nothing
        out("enabled", tp.callFunction("enabled"));
        break;
    }

    # the setters called by restricted code: refused, and nothing changes
    case "setter-restricted": {
        Program rp = get_program(PO_NO_UNCONTROLLED_APIS);
        object admin = tp.callFunction("admin");
        foreach hash<auto> i in (
                {"label": "PO_NO_EXTERNAL_PROCESS", "po": PO_NO_EXTERNAL_PROCESS},
                {"label": "PO_NO_PROCESS_CONTROL", "po": PO_NO_PROCESS_CONTROL},
                {"label": "PO_NO_UNCONTROLLED_APIS", "po": PO_NO_UNCONTROLLED_APIS},
                {"label": "PO_LOCKDOWN", "po": PO_LOCKDOWN & ~PO_NO_MODULES},
                {"label": "sandboxed", "po": 0, "sandboxed": True},
            ) {
            Program p = get_program(i.po, i.sandboxed);
            out("enable:" + i.label, p.callFunction("enable"));
            out("class:" + i.label, p.callFunction("allow_class", cls));
            out("classpath:" + i.label, p.callFunction("allow_classpath", dir));
        }
        # a closure of restricted code that trusted code calls is still restricted code
        out("class:closure", tp.callFunction("run_code", rp.callFunction("allow_class_closure", cls)));
        # a library object that the host created and lent to restricted code
        out("enable:lent", rp.callFunction("lent_call", admin, "enable"));
        out("class:lent", rp.callFunction("lent_call", admin, "class", cls));
        out("classpath:lent", rp.callFunction("lent_call", admin, "classpath", dir));
        # nothing changed: strict mode is still off, so everything is accepted as before
        out("enabled", tp.callFunction("enabled"));
        out("class:other:check", tp.callFunction("check_class", cls + "Other"));
        # the host may use the library object itself; then the class is allowed and strict mode is on
        out("class:host-object", tp.callFunction("lent_call", admin, "class", cls));
        out("enabled-after-host", tp.callFunction("enabled"));
        out("class:allowed:after-host", tp.callFunction("check_class", cls));
        out("class:other:after-host", tp.callFunction("check_class", cls + "Other"));
        # the classpath was not allowed by the refused calls
        out("cp:dir:after-host", tp.callFunction("check_classpath", dir));
        break;
    }

    # restricted code in strict mode: the host's allowed values in a lent connection, and its own values
    case "restricted": {
        out("allow-class", tp.callFunction("allow_class", cls));
        Program rp = get_program(PO_NO_UNCONTROLLED_APIS);
        object c = tp.callFunction("jdbc", {"driver_class": cls});
        out("restricted:lent", rp.callFunction("use_lent_jdbc", c));
        c = tp.callFunction("jdbc", {"driver_class": cls + "Other"});
        out("restricted:lent-other", rp.callFunction("use_lent_jdbc", c));
        out("restricted:own", rp.callFunction("use_jdbc", {"driver_class": cls}));
        break;
    }

    default:
        throw "MODE-ERROR", sprintf("unknown mode %y", mode);
}

print("end\n");

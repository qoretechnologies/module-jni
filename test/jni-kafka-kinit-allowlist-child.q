#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# The child process of jni-kafka-kinit-allowlist.qtest: the commands that an administrator allows are process-wide
# state that is set from the environment that the process started with and that can only grow, so each case runs in
# a process of its own.  The mode is the first argument; each check prints "<label>\t<result>", where the result is
# "ok" or "<error>: <description>", and the child prints "end" when it ran to its end.

%modern
%no-child-restrictions
%prepend-module-path "${SCRIPT_DIR}/../build"
%prepend-module-path "${SCRIPT_DIR}/../qlib"
%prepend-module-path "${SCRIPT_DIR}/../build/qlib"
%prepend-module-path "${SCRIPT_DIR}/../build/qlib-qmod"

const Opt = "sasl.kerberos.kinit.cmd";

#! The code of the Programs that the checks run in; the module is loaded at run time, so that the mode can change
#! the environment first
const Code = sprintf("
string sub run_code(code c) {
    try {
        c();
        return \"ok\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + \": \" + ex.desc;
    }
}

KafkaDataProvider::KafkaConnection sub conn(*hash<auto> opts) {
    return new KafkaDataProvider::KafkaConnection(\"k\", \"k\", \"kafka://127.0.0.1:1\", {}, opts ?? {});
}

# the options of a login, as the option is used only with a protocol that has one (qore#9812)
hash<auto> sub login() {
    return {
        \"security.protocol\": \"SASL_PLAINTEXT\",
        \"sasl.mechanism\": \"PLAIN\",
        \"sasl.jaas.config\": \"org.apache.kafka.common.security.plain.PlainLoginModule required \"
            \"username='user' password='test-only';\",
    };
}

# a connection created without the option, whose option is then changed: only the data providers check it then
KafkaDataProvider::KafkaConnection sub changed_conn(auto cmd) {
    KafkaDataProvider::KafkaConnection c = conn(login());
    c.opts{%y} = cmd;
    return c;
}

string sub check(auto cmd) {
    return run_code(sub () { KafkaDataProvider::KafkaDataProviderBase::checkCommandOptions({%y: cmd}); });
}

string sub check_class(auto cmd) {
    return run_code(sub () { KafkaDataProvider::KafkaDataProviderBase::checkClassOptions({%y: cmd}); });
}

string sub ctor_args(auto cmd) {
    return run_code(sub () { conn({%y: cmd}); });
}

string sub ctor_config(auto cmd) {
    return run_code(sub () {
        new KafkaDataProvider::KafkaConnection({\"name\": \"k\", \"url\": \"kafka://127.0.0.1:1\",
            \"opts\": {%y: cmd}});
    });
}

string sub consumer(auto cmd) {
    return run_code(sub () {
        new KafkaDataProvider::KafkaConsumerDataProvider(changed_conn(cmd), {\"topics\": (\"t\",)});
    });
}

string sub producer(auto cmd) {
    return run_code(sub () { new KafkaDataProvider::KafkaProducerDataProvider(changed_conn(cmd)); });
}

string sub child(auto cmd, string name) {
    return run_code(sub () {
        changed_conn(cmd).getDataProvider(name == \"consumer\" ? {\"topics\": (\"t\",)} : NOTHING)
            .getChildProviderEx(name);
    });
}

string sub parent_child(auto cmd) {
    return run_code(sub () {
        new KafkaDataProvider::KafkaDataProvider(changed_conn(cmd)).getChildProviderEx(\"producer\");
    });
}

string sub copy(auto cmd) {
    return run_code(sub () { changed_conn(cmd).copy().getDataProvider().getChildProviderEx(\"producer\"); });
}

string sub provider_option(auto cmd) {
    return run_code(sub () { new KafkaDataProvider::KafkaProducerDataProvider(conn(login()), {%y: cmd}); });
}

string sub factory_option(auto cmd) {
    return run_code(sub () {
        DataProvider::AbstractDataProvider dp = DataProvider::DataProvider::getFactoryObject(\"kafka\",
            {\"server\": \"127.0.0.1:1\", %y: cmd});
        dp.getChildProviderEx(\"producer\");
    });
}

string sub key_variant(string key, auto cmd) {
    return run_code(sub () { conn({key: cmd}); });
}

string sub use(KafkaDataProvider::KafkaConnection c) {
    return run_code(sub () { new KafkaDataProvider::KafkaProducerDataProvider(c); });
}

string sub allow(string opt, string path) {
    return run_code(allow_closure(opt, path));
}

code sub allow_closure(string opt, string path) {
    # resolved at run time, so that the other checks run with a module that has no such method
    return sub () {
        call_static_method(\"KafkaDataProvider::KafkaDataProviderBase\", \"allowCommand\", opt, path);
    };
}
", Opt, Opt, Opt, Opt, Opt, Opt, Opt);

#! The checks of every way that the option reaches the Kafka client
const Paths = ("check", "check_class", "ctor_args", "ctor_config", "consumer", "producer", "child_consumer",
    "child_producer", "parent_child", "copy");

#! Returns a Program with the given parse options (and sandbox) that loaded the module
Program sub get_program(int po, bool sandboxed = False) {
    Program p(PO_NEW_STYLE | po);
    if (sandboxed) {
        p.setSandboxManager(new SandboxManager());
    }
    p.loadModule("KafkaDataProvider");
    p.loadModule("DataProvider");
    p.parse(Code, "jni-kafka-kinit-allowlist");
    return p;
}

#! Prints the result of a check
sub out(string label, string result) {
    # one line per check
    printf("%s\t%s\n", label, replace(result, "\n", " "));
}

#! Runs the check of one entry path in the Program
string sub run_path(Program p, string path, auto cmd) {
    switch (path) {
        case "child_consumer": return p.callFunction("child", cmd, "consumer");
        case "child_producer": return p.callFunction("child", cmd, "producer");
    }
    return p.callFunction(path, cmd);
}

#! Prints the result of each entry path for the command
sub out_paths(Program p, string prefix, auto cmd) {
    foreach string path in (Paths) {
        out(prefix + ":" + path, run_path(p, path, cmd));
    }
}

string mode = shift ARGV ?? "";
list<string> cmds = ARGV;

if (mode == "setenv") {
    # a change of the environment after the start does not allow a command
    setenv("QORE_KAFKA_KINIT_COMMANDS", cmds[0]);
}
if (mode == "withheld") {
    # the module is loaded first by code restricted from external information: its dependencies are loaded by
    # trusted code, so that only KafkaDataProvider is loaded by the restricted code.  When KafkaDataProvider is
    # installed in the process-wide module path (a library module, qore#6874), Qore initializes it with its own
    # options and the real process ENV (so restricted code cannot poison/disable the allowlist for trusted callers);
    # when loaded outside the process-wide module path (qore#7860), its Program inherits PO_NO_EXTERNAL_INFO and has
    # an empty ENV.  If a local tree copy shadows an installed library module, ModuleManager refuses the shadow load
    # from restricted code with LOAD-MODULE-ERROR.
    map load_module($1), ("jni", "Util", "Logger", "DataProvider", "ConnectionProvider", "AsyncApi",
        "FileLocationHandler");
    Program rp(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO);
    rp.parse("string sub load() { try { load_module(\"KafkaDataProvider\"); return \"ok\"; } catch (hash<ExceptionInfo> ex) { return ex.err + \": \" + ex.desc; } }",
        "jni-kafka-kinit-allowlist-withheld");
    out("restricted-load", rp.callFunction("load"));
}
load_module("KafkaDataProvider");
Program tp = get_program(0);

switch (mode) {
    # the trusted code's commands with what the environment allowed, if anything: "<label>:<path>" for each command
    case "paths":
    case "setenv":
    case "withheld":
    case "empty-env": {
        if (mode == "withheld" || mode == "empty-env") {
            out("no-external-info:check", get_program(PO_NO_EXTERNAL_INFO).callFunction("check", cmds[0]));
            out("sandboxed:check", get_program(0, True).callFunction("check", cmds[0]));
        }
        out_paths(tp, "default", "/usr/bin/kinit");
        foreach string cmd in (cmds) {
            out_paths(tp, cmd, cmd);
        }
        break;
    }

    # values that are not exactly an allowed command, with the first command allowed by the environment
    case "variants": {
        string cmd = cmds[0];
        foreach hash<auto> i in ({"label": "padded", "val": " " + cmd + " "}, {"label": "trailing", "val": cmd + " "},
                {"label": "case", "val": cmd.upr()}, {"label": "dot", "val": dirname(cmd) + "/./" + basename(cmd)},
                {"label": "double-slash", "val": "/" + cmd}, {"label": "int", "val": 1},
                {"label": "empty-prefix", "val": cmd + "x"}) {
            foreach string path in ("check", "ctor_args", "producer") {
                out(i.label + ":" + path, run_path(tp, path, i.val));
            }
        }
        # keys that are not the option are refused as unknown connection options; the option is not a provider option
        foreach string key in (Opt.upr(), " " + Opt, Opt + " ") {
            out("key:" + key, tp.callFunction("key_variant", key, cmd));
        }
        out("provider_option", tp.callFunction("provider_option", cmd));
        out("factory_option", tp.callFunction("factory_option", cmd));
        break;
    }

    # the setter: the first command is allowed by trusted code, then the checks of every command are run
    case "setter": {
        out("allow:" + cmds[0], tp.callFunction("allow", Opt, cmds[0]));
        out_paths(tp, "default", "/usr/bin/kinit");
        foreach string cmd in (cmds) {
            out_paths(tp, cmd, cmd);
        }
        break;
    }

    # the setter with invalid arguments; the first command is valid, the others are not; then the checks are run
    case "setter-invalid": {
        out("allow-option", tp.callFunction("allow", "ssl.engine.factory.class", cmds[0]));
        foreach string cmd in (cmds[1..]) {
            out("allow:" + cmd, tp.callFunction("allow", Opt, cmd));
        }
        foreach string cmd in (cmds) {
            out("check:" + cmd, tp.callFunction("check", cmd));
        }
        break;
    }

    # the setter called by restricted code: refused, and the command stays refused to trusted code
    case "setter-restricted": {
        string cmd = cmds[0];
        foreach hash<auto> i in (
                {"label": "PO_NO_EXTERNAL_PROCESS", "po": PO_NO_EXTERNAL_PROCESS},
                {"label": "PO_NO_PROCESS_CONTROL", "po": PO_NO_PROCESS_CONTROL},
                {"label": "PO_NO_UNCONTROLLED_APIS", "po": PO_NO_UNCONTROLLED_APIS},
                {"label": "PO_LOCKDOWN", "po": PO_LOCKDOWN & ~PO_NO_MODULES},
                {"label": "sandboxed", "po": 0, "sandboxed": True},
            ) {
            out("allow:" + i.label, get_program(i.po, i.sandboxed).callFunction("allow", Opt, cmd));
        }
        # a closure of restricted code that trusted code calls is still restricted code
        Program rp = get_program(PO_NO_EXTERNAL_PROCESS);
        out("allow:closure", tp.callFunction("run_code", rp.callFunction("allow_closure", Opt, cmd)));
        out("check:trusted", tp.callFunction("check", cmd));
        break;
    }

    # an allowed command is still refused to restricted code
    case "restricted": {
        string cmd = cmds[0];
        out("allow", tp.callFunction("allow", Opt, cmd));
        out("check:trusted", tp.callFunction("check", cmd));
        # code restricted from external processes, with the connections that it creates itself
        Program rp = get_program(PO_NO_EXTERNAL_PROCESS);
        foreach string path in ("check", "ctor_args", "ctor_config", "producer", "consumer") {
            out("PO_NO_EXTERNAL_PROCESS:" + path, run_path(rp, path, cmd));
        }
        # a connection that trusted code created with the allowed command, used by restricted code
        object c = tp.callFunction("conn", tp.callFunction("login") + {Opt: cmd});
        out("PO_NO_EXTERNAL_PROCESS:lent", rp.callFunction("use", c));
        # PO_LOCKDOWN code cannot create connections; it is also given the creator's copy of a lent one (qore#7811)
        Program lp = get_program(PO_LOCKDOWN & ~PO_NO_MODULES);
        out("PO_LOCKDOWN:check", lp.callFunction("check", cmd));
        out("PO_LOCKDOWN:lent", lp.callFunction("use", c));
        out("lent:trusted", tp.callFunction("use", c));
        # sandboxed code is refused before the options are read (the app), and by the check itself
        Program sp = get_program(0, True);
        out("sandboxed:check", sp.callFunction("check", cmd));
        break;
    }

    default:
        throw "MODE-ERROR", sprintf("unknown mode %y", mode);
}

print("end\n");

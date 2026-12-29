#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# The child process of jni-kafka-login-options.qtest: what an administrator allows is process-wide state, so each case
# runs in a process of its own.  The mode is the first argument; each check prints "<label>\t<result>", where the
# result is "ok" or "<error>: <description>", and the child prints "end" when it ran to its end.

%modern
%no-child-restrictions
%prepend-module-path "${SCRIPT_DIR}/../build"
%prepend-module-path "${SCRIPT_DIR}/../qlib"
%prepend-module-path "${SCRIPT_DIR}/../build/qlib"
%prepend-module-path "${SCRIPT_DIR}/../build/qlib-qmod"

%requires jni
%requires KafkaDataProvider

%module-cmd(jni) import org.apache.kafka.clients.admin.AdminClientConfig
%module-cmd(jni) import org.apache.kafka.clients.consumer.ConsumerConfig
%module-cmd(jni) import org.apache.kafka.clients.producer.ProducerConfig

const Unsupported = ("sasl.oauthbearer.token.endpoint.url", "sasl.oauthbearer.jwks.endpoint.url");

#! The Kafka client reads an option with the name of the SASL mechanism before it as well
const Prefixes = ("", "oauthbearer.", "listener.name.l1.oauthbearer.");

#! The code that the checks run: each way in which an option reaches the module
const Code = "
%requires KafkaDataProvider
%requires DataProvider

string sub run_code(code c) {
    try {
        c();
        return \"ok\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + \": \" + ex.desc;
    }
}

KafkaConnection sub conn(*hash<auto> opts) {
    return new KafkaConnection(\"k\", \"k\", \"kafka://127.0.0.1:1\", {}, opts ?? {});
}

# a connection whose options were changed after it was created
KafkaConnection sub changed(*hash<auto> opts, *hash<auto> changes) {
    KafkaConnection c = conn(opts);
    c.opts += changes;
    return c;
}

nothing sub use(KafkaConnection c, *hash<auto> opts) {
    new KafkaProducerDataProvider(c, opts);
}

const Topics = {\"topics\": (\"t\",)};

const Paths = {
    \"connection\": sub (hash<auto> o) { conn(o); },
    \"connection-config\": sub (hash<auto> o) {
        new KafkaConnection({\"name\": \"k\", \"url\": \"kafka://127.0.0.1:1\", \"opts\": o});
    },
    \"producer-option\": sub (hash<auto> o) { use(conn(), o); },
    \"consumer-option\": sub (hash<auto> o) { new KafkaConsumerDataProvider(conn(), Topics + o); },
    \"parent-option\": sub (hash<auto> o) { new KafkaDataProvider(conn(), o); },
    \"parent-config\": sub (hash<auto> o) { new KafkaDataProvider({\"server\": \"kafka://127.0.0.1:1\"} + o); },
    \"get-data-provider\": sub (hash<auto> o) { conn().getDataProvider(o); },
    \"changed-producer\": sub (hash<auto> o) { use(changed(NOTHING, o)); },
    \"changed-consumer\": sub (hash<auto> o) { new KafkaConsumerDataProvider(changed(NOTHING, o), Topics); },
    \"changed-child\": sub (hash<auto> o) { changed(NOTHING, o).getDataProvider().getChildProviderEx(\"producer\"); },
    \"changed-get\": sub (hash<auto> o) { changed(NOTHING, o).get(False); },
    \"changed-options\": sub (hash<auto> o) { KafkaConnection::getCheckedKafkaOptions(changed(NOTHING, o)); },
    \"copied\": sub (hash<auto> o) { use(changed(NOTHING, o).copy()); },
    \"deserialized\": sub (hash<auto> o) {
        Serializable::deserialize(Serializable::serialize(changed(NOTHING, o)));
    },
    \"check\": sub (hash<auto> o) { KafkaDataProviderBase::checkClassOptions(o); },
    \"check-caller\": sub (hash<auto> o) { KafkaDataProviderBase::checkClassOptions(o, True); },
    \"check-client\": sub (hash<auto> o) { KafkaDataProviderBase::checkClientOptions(o); },
    \"check-allowed\": sub (hash<auto> o) { KafkaDataProviderBase::checkAllowedClasses(o); },
};

list<string> sub paths() {
    return keys Paths;
}

string sub path(string name, hash<auto> o) {
    code c = Paths{name};
    return run_code(sub () { c(o); });
}

string sub data_context(hash<auto> o) {
    return run_code(sub () {
        DataProviderDataContextHelper h(o);
        use(conn());
    });
}

# uses a connection with the given URL and options whose options were changed
string sub server(string url, hash<auto> opts, string path, *hash<auto> changes) {
    return run_code(sub () {
        if (path == \"connection\") {
            new KafkaConnection(\"k\", \"k\", url, {}, opts + changes);
            return;
        }
        KafkaConnection c(\"k\", \"k\", url, {}, opts);
        c.opts += changes;
        if (path == \"producer\") {
            use(c);
        } else {
            new KafkaConsumerDataProvider(c, Topics);
        }
    });
}

string sub allow(string opt, string cls) {
    return run_code(sub () { KafkaDataProviderBase::allowClass(opt, cls); });
}
";

#! Returns a Program with the code
Program sub get_program() {
    Program p(PO_NEW_STYLE);
    p.parse(Code, "jni-kafka-login-options");
    return p;
}

#! Prints the result of a check
sub out(string label, auto result) {
    # one line per check
    printf("%s\t%s\n", label, regex_subst(string(result), "[\r\n\t]+", " ", RE_Global));
}

# the execution mode of the %modern Programs of this process, which the test checks against the one given to its own
# process; a Program takes its execution mode when its code is committed
{
    Program mode_pgm();
    mode_pgm.parse("%modern\nint sub f() { return 1; }\n", "exec-mode");
    out("exec mode", mode_pgm.getExecMode());
}

string mode = shift ARGV ?? "";
switch (mode) {
    # each way in which an option reaches the module
    case "paths": {
        Program p = get_program();
        foreach string opt in (Unsupported) {
            foreach string prefix in (Prefixes) {
                foreach string path in (p.callFunction("paths")) {
                    out(path + ":" + prefix + opt, p.callFunction("path", path, {prefix + opt: "x"}));
                }
            }
            # a name that starts with a dot
            out("check:." + opt, p.callFunction("path", "check", {"." + opt: "x"}));
        }
        # the checks do not depend on the value
        foreach hash<auto> i in ({"empty": "", "int": 1, "list": ("a", "b"), "hash": {"a": 1},
                "null": NULL}.pairIterator()) {
            foreach string path in ("check", "check-caller", "check-client", "check-allowed", "connection",
                    "changed-producer") {
                out(sprintf("value:%s:%s:%s", i.key, path, Unsupported[0]),
                    p.callFunction("path", path, {Unsupported[0]: i.value}));
            }
        }
        # the data context of the thread gives only the options of the data provider
        out("context", p.callFunction("data_context", {Unsupported[0]: "x"}));
        # other options with a similar name are checked as any unknown option
        foreach string opt in ("x" + Unsupported[0], Unsupported[0] + ".x") {
            out("similar:" + opt, p.callFunction("path", "check", {opt: "x"}));
        }
        out("no-options", p.callFunction("path", "check-allowed", {}));
        break;
    }

    # an option that is not supported and a server that is not valid, alone and together
    case "servers": {
        Program p = get_program();
        foreach hash<auto> i in ({
                "valid": {"url": "127.0.0.1:1", "opts": {}},
                "invalid": {"url": "127.0.0.1", "opts": {}},
                "additional": {"url": "127.0.0.1:1", "opts": {"bootstrap.servers": ("127.0.0.1",)}},
            }.pairIterator()) {
            foreach string path in ("connection", "producer", "consumer") {
                string label = i.key + ":" + path;
                out(label, p.callFunction("server", "kafka://" + i.value.url, i.value.opts, path));
                foreach string opt in (Unsupported) {
                    out(label + ":" + opt, p.callFunction("server", "kafka://" + i.value.url, i.value.opts, path,
                        {opt: "x"}));
                }
            }
        }
        break;
    }

    # the options are not ones of the list of allowed classes; the environment has entries for them as well
    case "allow": {
        Program p = get_program();
        foreach string opt in (Unsupported) {
            foreach string prefix in (Prefixes) {
                foreach string val in ("com.example.X", "x", "*", "") {
                    out(sprintf("allow:%s:%s", val, prefix + opt), p.callFunction("allow", prefix + opt, val));
                }
                foreach string val in ("com.example.X", "x", "*") {
                    foreach string path in ("check", "check-allowed", "changed-producer", "deserialized") {
                        out(sprintf("after:%s:%s:%s", path, val, prefix + opt),
                            p.callFunction("path", path, {prefix + opt: val}));
                    }
                }
            }
        }
        # the refusal of another class tells how many entries of the environment were ignored
        out("note", p.callFunction("path", "check", {"interceptor.classes": "com.example.Y"}));
        break;
    }

    # the options of the Kafka client, and how the module treats a value that can be the name of a class
    case "options": {
        Program p = get_program();
        hash<string, bool> names = {};
        foreach string list_str in (
            Jni::java::lang::String::join(",", ProducerConfig::configDef().names()),
            Jni::java::lang::String::join(",", ConsumerConfig::configDef().names()),
            Jni::java::lang::String::join(",", AdminClientConfig::configDef().names()),
        ) {
            list<string> l = list_str.split(",");
            out("count", l.size());
            map names{$1} = True, l;
        }
        foreach string opt in (sort(keys names)) {
            out("option:" + opt, p.callFunction("path", "check-client",
                {opt: opt == "sasl.jaas.config" ? "com.example.X required;" : "com.example.X"}));
        }
        foreach string opt in (sort(keys KafkaDataProviderBase::PlainClientOptions)) {
            out("plain:" + opt, True);
        }
        # an option that the Kafka client does not have any more
        foreach string path in ("check", "check-client", "connection", "changed-producer", "deserialized") {
            out("gone:" + path, p.callFunction("path", path, {"auto.include.jmx.reporter": False}));
        }
        # what its error names
        foreach string path in ("check", "check-client") {
            out("no-reporter:" + path, p.callFunction("path", path, {"metric.reporters": ""}));
        }
        break;
    }

    default:
        throw "MODE-ERROR", sprintf("unknown mode %y", mode);
}

print("end\n");

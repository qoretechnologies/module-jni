#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# The child process of jni-kafka-class-allowlist.qtest: the classes that an administrator allows are process-wide
# state that is set from the environment that the process started with and that can only grow, so each case runs in
# a process of its own.  The mode is the first argument, the class to check the second; each check prints
# "<label>\t<result>", where the result is "ok" or "<error>: <description>", and the child prints "end" when it ran
# to its end.

%modern
%no-child-restrictions
%prepend-module-path "${SCRIPT_DIR}/../build"
%prepend-module-path "${SCRIPT_DIR}/../qlib"
%prepend-module-path "${SCRIPT_DIR}/../build/qlib"
%prepend-module-path "${SCRIPT_DIR}/../build/qlib-qmod"
%prepend-module-path "${SCRIPT_DIR}"

#! The options that name classes, and how each reaches the Kafka client: "conn" (a connection option),
#! "producer"/"consumer" (a data provider option) or "changed" (an option outside of the scheme, set in the
#! connection's opts member)
const Options = {
    "ssl.engine.factory.class": "conn",
    "sasl.client.callback.handler.class": "conn",
    "sasl.login.callback.handler.class": "conn",
    "sasl.login.class": "conn",
    "sasl.jaas.config": "conn",
    "key.serializer": "producer",
    "value.serializer": "producer",
    "key.deserializer": "consumer",
    "value.deserializer": "consumer",
    "interceptor.classes": "changed",
};

#! Kafka client options that are not options of the connection or of the data providers and that take plain values,
#! which name no class, with a value for each
const PlainOptions = {
    "client.id": "orders-producer",
    "group.instance.id": "orders-1",
    "transactional.id": "orders-tx",
    "client.rack": "rack-1",
    "client.dns.lookup": "use_all_dns_ips",
    "security.protocol": "PLAINTEXT",
    "partitioner.ignore.keys": "false",
    "isolation.level": "read_committed",
    "metrics.recording.level": "INFO",
    "linger.ms": "5",
    "enable.idempotence": "true",
    "sasl.oauthbearer.expected.audience": ("aud-1", "aud-2"),
    "group.protocol": "classic",
};

#! Kafka client options outside of the scheme that name classes
const ClassListOptions = (
    "interceptor.classes", "metric.reporters", "partition.assignment.strategy", "partitioner.class",
    "security.providers", "config.providers", "x-qore-test.unknown",
);

#! The code of the Programs that the checks run in; the module is loaded at run time, so that the mode can change
#! the environment first
const Code = "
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

# the value of the option for the class: the login module of a JAAS entry, or the class
auto sub value(string opt, auto cls) {
    return opt == \"sasl.jaas.config\" && cls.typeCode() == NT_STRING ? cls + \" required;\" : cls;
}

# the static check of the client options
string sub check(string opt, auto cls) {
    return run_code(sub () { KafkaDataProvider::KafkaDataProviderBase::checkClassOptions({opt: value(opt, cls)}); });
}

# a data provider created with the option as it reaches the client in the given way
string sub use(string opt, auto cls, string how, string type = \"producer\") {
    return run_code(sub () {
        auto val = value(opt, cls);
        switch (how) {
            case \"conn\":
                if (type == \"consumer\") {
                    new KafkaDataProvider::KafkaConsumerDataProvider(conn({opt: val}), {\"topics\": (\"t\",)});
                } else {
                    new KafkaDataProvider::KafkaProducerDataProvider(conn({opt: val}));
                }
                break;
            case \"producer\":
                new KafkaDataProvider::KafkaProducerDataProvider(conn(), {opt: val});
                break;
            case \"consumer\":
                new KafkaDataProvider::KafkaConsumerDataProvider(conn(), {\"topics\": (\"t\",), opt: val});
                break;
            case \"changed\": {
                KafkaDataProvider::KafkaConnection c = conn();
                c.opts{opt} = val;
                # deserialize so the creator records the extra client option (qore#8326)
                c = Serializable::deserialize(Serializable::serialize(c));
                if (type == \"consumer\") {
                    new KafkaDataProvider::KafkaConsumerDataProvider(c, {\"topics\": (\"t\",)});
                } else {
                    new KafkaDataProvider::KafkaProducerDataProvider(c);
                }
                break;
            }
            # the child of a data provider of a connection
            case \"child\": {
                KafkaDataProvider::KafkaConnection c = conn();
                c.opts{opt} = val;
                c = Serializable::deserialize(Serializable::serialize(c));
                c.getDataProvider().getChildProviderEx(type);
                break;
            }
            # the child of a parent data provider whose creator gave it the option
            case \"parent\": {
                KafkaDataProvider::KafkaDataProvider parent(conn(), {opt: val});
                parent.getChildProviderEx(type);
                break;
            }
        }
    });
}

# a connection with the option, for another Program to use
KafkaDataProvider::KafkaConnection sub conn_with(string opt, auto cls) {
    return conn({opt: value(opt, cls)});
}

# uses a connection of another Program
string sub use_conn(KafkaDataProvider::KafkaConnection c) {
    return run_code(sub () { new KafkaDataProvider::KafkaProducerDataProvider(c); });
}

string sub allow(string opt, string cls) {
    return run_code(allow_closure(opt, cls));
}

code sub allow_closure(string opt, string cls) {
    # resolved at run time, so that the other checks run with a module that has no such method
    return sub () {
        call_static_method(\"KafkaDataProvider::KafkaDataProviderBase\", \"allowClass\", opt, cls);
    };
}

AllowlistLentLibrary::AllowlistAdmin sub admin() {
    return new AllowlistLentLibrary::AllowlistAdmin();
}

string sub lent_allow(object admin, string opt, string cls) {
    return admin.allowKafkaClass(opt, cls);
}
";

#! Returns a Program with the given parse options (and sandbox) that loaded the module
Program sub get_program(int po, bool sandboxed = False) {
    Program p(PO_NEW_STYLE | po);
    if (sandboxed) {
        p.setSandboxManager(new SandboxManager());
    }
    map p.loadModule($1), ("KafkaDataProvider", "DataProvider", "AllowlistLentLibrary");
    p.parse(Code, "jni-kafka-class-allowlist");
    return p;
}

#! Prints the result of a check
sub out(string label, string result) {
    # one line per check
    printf("%s\t%s\n", label, replace(result, "\n", " "));
}

#! Prints the result of each entry path of each option for the class (with the label prefix)
sub out_options(Program p, string prefix, auto cls) {
    foreach hash<auto> i in (Options.pairIterator()) {
        string l = prefix + ":" + i.key;
        out(l + ":check", p.callFunction("check", i.key, cls));
        out(l + ":use", p.callFunction("use", i.key, cls, i.value, i.value == "consumer" ? "consumer" : "producer"));
        if (i.value == "conn" || i.value == "changed") {
            out(l + ":consumer", p.callFunction("use", i.key, cls, i.value, "consumer"));
            out(l + ":child", p.callFunction("use", i.key, cls, "child", "producer"));
        }
        if (i.value == "producer") {
            out(l + ":parent", p.callFunction("use", i.key, cls, "parent", "producer"));
        }
    }
}

string mode = shift ARGV ?? "";
list<string> classes = ARGV;

if (mode == "setenv") {
    # a change of the environment after the start does not allow a class
    setenv("QORE_KAFKA_ALLOWED_CLASSES", (map sprintf("%s=%s", $1, classes[0]), keys Options).join(":"));
}
load_module("KafkaDataProvider");
load_module("AllowlistLentLibrary");
Program tp = get_program(0);

switch (mode) {
    # the trusted code's classes with what the environment allowed, if anything
    case "paths":
    case "setenv": {
        foreach string cls in (classes) {
            out_options(tp, cls, cls);
        }
        # Kafka's own default classes and serializers need no allowlist
        out("default:ssl.engine.factory.class", tp.callFunction("check", "ssl.engine.factory.class",
            "org.apache.kafka.common.security.ssl.DefaultSslEngineFactory"));
        foreach string opt in ("key.serializer", "value.serializer") {
            out("default:" + opt, tp.callFunction("use", opt,
                "org.apache.kafka.common.serialization.StringSerializer", "producer"));
        }
        foreach string opt in ("key.deserializer", "value.deserializer") {
            out("default:" + opt, tp.callFunction("use", opt,
                "org.apache.kafka.common.serialization.ByteArrayDeserializer", "consumer"));
        }
        out("default:sasl.jaas.config", tp.callFunction("check", "sasl.jaas.config",
            "org.apache.kafka.common.security.plain.PlainLoginModule"));
        out("default:interceptor.classes", tp.callFunction("check", "interceptor.classes", ""));
        out("default:none", tp.callFunction("use", "key.serializer", NOTHING, "producer"));
        break;
    }

    # Kafka client options outside of the scheme that take plain values and name no class, and options that name
    # classes with the same values
    case "plain": {
        foreach hash<auto> i in (PlainOptions.pairIterator()) {
            out("plain:" + i.key + ":check", tp.callFunction("check", i.key, i.value));
            out("plain:" + i.key + ":producer", tp.callFunction("use", i.key, i.value, "changed", "producer"));
            out("plain:" + i.key + ":consumer", tp.callFunction("use", i.key, i.value, "changed", "consumer"));
            out("plain:" + i.key + ":allow", tp.callFunction("allow", i.key, classes[0]));
        }
        foreach string opt in (ClassListOptions) {
            out("class:" + opt + ":check", tp.callFunction("check", opt, "orders-producer"));
            out("class:" + opt + ":use", tp.callFunction("use", opt, "orders-producer", "changed", "producer"));
        }
        # restricted code may give an option that names no class, but not one that names classes
        Program rp = get_program(PO_NO_UNCONTROLLED_APIS);
        out("restricted:client.id", rp.callFunction("check", "client.id", "orders-producer"));
        out("restricted:partition.assignment.strategy", rp.callFunction("check", "partition.assignment.strategy",
            classes[0]));
        break;
    }

    # values that are not exactly an allowed class, with the first class allowed by the environment for every
    # option
    case "variants": {
        string cls = classes[0];
        foreach hash<auto> i in ({"label": "padded", "val": " " + cls + " "}, {"label": "case", "val": cls.upr()},
                {"label": "suffix", "val": cls + "x"}, {"label": "slash", "val": replace(cls, ".", "/")},
                {"label": "int", "val": 1}, {"label": "list", "val": (cls,)}) {
            foreach string opt in ("sasl.login.class", "value.serializer") {
                out(i.label + ":" + opt, tp.callFunction("check", opt, i.val));
            }
        }
        # a list of classes in an option outside of the scheme: every class must be allowed
        out("list:allowed", tp.callFunction("check", "interceptor.classes", (cls, cls)));
        out("string-list:allowed", tp.callFunction("check", "interceptor.classes", cls + " , " + cls));
        out("list:other", tp.callFunction("check", "interceptor.classes", (cls, cls + "x")));
        out("string-list:other", tp.callFunction("check", "interceptor.classes", cls + "," + cls + "x"));
        out("list:int", tp.callFunction("check", "interceptor.classes", (cls, 1)));
        out("hash", tp.callFunction("check", "interceptor.classes", {"a": cls}));
        # a number names no class
        out("int:interceptor.classes", tp.callFunction("check", "interceptor.classes", 1));
        # a JAAS configuration with more than one entry, or an entry with something else after it
        out("jaas:two", tp.callFunction("check", "sasl.jaas.config", cls + " required; " + cls + " required"));
        out("jaas:trailing", tp.callFunction("check", "sasl.jaas.config", cls + " required; x"));
        # a class allowed for another option only
        out("other-option", tp.callFunction("check", "sasl.login.class", classes[1]));
        break;
    }

    # the setter: the classes are allowed by trusted code for every option, then the checks are run
    case "setter": {
        foreach string opt in (keys Options) {
            out("allow:" + opt, tp.callFunction("allow", opt, classes[0]));
        }
        foreach string cls in (classes) {
            out_options(tp, cls, cls);
        }
        break;
    }

    # the setter with invalid arguments; then the checks are run
    case "setter-invalid": {
        string cls = classes[0];
        foreach string opt in ("bootstrap.servers", "sasl.kerberos.kinit.cmd", "acks", "ssl.keystore.location",
                "client.id", "a b", "") {
            out("allow-option:" + opt, tp.callFunction("allow", opt, cls));
        }
        foreach string name in (" " + cls, cls + " ", "com..x", ".com.x", "com.x.", "com/x/Y", "com.x.Y[]", "[Lcom.x;",
                "1com.x", "com.x-y", "") {
            out("allow-class:" + name, tp.callFunction("allow", "sasl.login.class", name));
        }
        out("check", tp.callFunction("check", "sasl.login.class", cls));
        break;
    }

    # the setter called by restricted code: refused, and the class stays refused to trusted code
    case "setter-restricted": {
        string cls = classes[0];
        string opt = "sasl.login.class";
        foreach hash<auto> i in (
                {"label": "PO_NO_EXTERNAL_PROCESS", "po": PO_NO_EXTERNAL_PROCESS},
                {"label": "PO_NO_PROCESS_CONTROL", "po": PO_NO_PROCESS_CONTROL},
                {"label": "PO_NO_UNCONTROLLED_APIS", "po": PO_NO_UNCONTROLLED_APIS},
                {"label": "PO_LOCKDOWN", "po": PO_LOCKDOWN & ~PO_NO_MODULES},
                {"label": "sandboxed", "po": 0, "sandboxed": True},
            ) {
            out("allow:" + i.label, get_program(i.po, i.sandboxed).callFunction("allow", opt, cls));
        }
        # a closure of restricted code that trusted code calls is still restricted code
        Program rp = get_program(PO_NO_UNCONTROLLED_APIS);
        out("allow:closure", tp.callFunction("run_code", rp.callFunction("allow_closure", opt, cls)));
        # a library object that the host created and lent to restricted code
        object admin = tp.callFunction("admin");
        out("allow:lent", rp.callFunction("lent_allow", admin, opt, cls));
        out("check:trusted", tp.callFunction("check", opt, cls));
        # the host itself may use the object
        out("allow:host-object", tp.callFunction("lent_allow", admin, opt, cls));
        out("check:after-host", tp.callFunction("check", opt, cls));
        break;
    }

    # an allowed class is still refused to restricted code that chose it itself
    case "restricted": {
        string cls = classes[0];
        string opt = "sasl.login.class";
        out("allow", tp.callFunction("allow", opt, cls));
        out("check:trusted", tp.callFunction("check", opt, cls));
        Program rp = get_program(PO_NO_UNCONTROLLED_APIS);
        out("restricted:check", rp.callFunction("check", opt, cls));
        # restricted code creating its own connection (mutating a connection is covered by jni-kafka-creator-rule)
        out("restricted:use", rp.callFunction("use", opt, cls, "conn"));
        # the host's connection with the allowed class, lent to restricted code
        object c = tp.callFunction("conn_with", opt, cls);
        out("restricted:lent", rp.callFunction("use_conn", c));
        # the host's connection with a class that is not allowed, lent to restricted code
        c = tp.callFunction("conn_with", opt, classes[1]);
        out("restricted:lent-other", rp.callFunction("use_conn", c));
        Program sp = get_program(0, True);
        out("sandboxed:check", sp.callFunction("check", opt, cls));
        break;
    }

    default:
        throw "MODE-ERROR", sprintf("unknown mode %y", mode);
}

print("end\n");

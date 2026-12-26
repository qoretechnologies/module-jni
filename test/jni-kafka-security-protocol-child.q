#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# The child process of jni-kafka-security-protocol.qtest: the classes that an administrator allows and the class path
# are process-wide state.  The clients connect to a stand-in broker (test/java/kafka/KafkaTestBroker.java); the results
# are printed as "<label>\t<result>", and the child prints "end" when it ran to its end.

%modern
%no-child-restrictions
%prepend-module-path "${SCRIPT_DIR}/../build"
%prepend-module-path "${SCRIPT_DIR}/../qlib"
%prepend-module-path "${SCRIPT_DIR}/../build/qlib"
%prepend-module-path "${SCRIPT_DIR}/../build/qlib-qmod"

%requires DataProvider
%requires FsUtil
%requires Logger
%requires jni
%requires KafkaDataProvider

%module-cmd(jni) import java.lang.System
%module-cmd(jni) import javax.tools.ToolProvider

#! The longest time to wait for a message or a record
const Timeout = 60s;

#! The password of the key store of the broker
const StorePassword = "storepass";

#! The login modules of the examples in the guide
const PlainModule = "org.apache.kafka.common.security.plain.PlainLoginModule";
const ScramModule = "org.apache.kafka.common.security.scram.ScramLoginModule";
const TokenModule = "org.apache.kafka.common.security.oauthbearer.OAuthBearerLoginModule";

#! The code that uses the classes that are compiled here
const Code = "
%module-cmd(jni) import KafkaTestBroker

KafkaTestBroker sub get_broker(string key_store, string password, bool client_cert, bool login) {
    return KafkaTestBroker::create(\"topic\", key_store, password, client_cert, login);
}

nothing sub write_pem(string key_store, string password, string cert_file, string key_file) {
    KafkaTestBroker::writePem(key_store, password, cert_file, key_file);
}
";

#! Puts the messages of a logger in a queue
class QueueAppender inherits LoggerAppenderWithLayout {
    public {
        Queue queue();
    }

    constructor() : LoggerAppenderWithLayout("queue", new LoggerLayoutPattern("%p: %m")) {
        open();
    }

    processEventImpl(int type, auto params) {
        if (type == EVENT_LOG) {
            queue.push(params);
        }
    }

    list<string> getMessages() {
        list<string> rv = ();
        while (!queue.empty()) {
            rv += string(queue.get());
        }
        return rv;
    }
}

#! Puts the values of the records in a queue
class ValueObserver inherits Observer {
    private {
        Queue queue;
    }

    constructor(Queue queue) {
        self.queue = queue;
    }

    update(string event_id, hash<auto> data_) {
        queue.push("record: " + data_.value);
    }
}

#! Prints the result of a check
sub out(string label, auto result) {
    # one line per check
    printf("%s\t%s\n", label, regex_subst(string(result), "[\r\n\t]+", " ", RE_Global));
}

string sub run_code(code c) {
    try {
        c();
        return "ok";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + ": " + ex.desc;
    }
}

#! Compiles the test classes and adds them to the class path that all Programs share
Program sub compile(string dir) {
    Dir d();
    if (!d.chdir(get_script_dir() + "/../qlib/KafkaDataProvider/jar")) {
        throw "DIR-ERROR", "cannot open the directory with the Kafka client";
    }
    list<string> jars = map d.path() + DirSep + $1, d.list("^(kafka-clients|slf4j-api)-.*\\.jar$");
    string src = get_script_dir() + "/java/kafka/";
    int rc = ToolProvider::getSystemJavaCompiler().run(NOTHING, NOTHING, NOTHING, "-proc:none", "-nowarn", "-d", dir,
        "-cp", jars.join(PathSep), src + "KafkaTestBroker.java", src + "KafkaTestLoginHandler.java");
    if (rc) {
        throw "COMPILE-ERROR", sprintf("rc: %d", rc);
    }
    Program p(PO_NEW_STYLE);
    p.issueModuleCmd("jni", "global-add-classpath " + dir);
    p.parse(Code, "jni-kafka-security-protocol");
    return p;
}

#! Creates the key and the certificate of the broker, which is also the client certificate
sub create_keys(string file) {
    int rc;
    string text = backquote(sprintf("'%s/bin/keytool' -genkeypair -alias test -keyalg RSA -keysize 2048 -validity 2 "
        "-storetype PKCS12 -keystore '%s' -storepass %s -dname CN=test -ext SAN=ip:127.0.0.1 2>&1",
        System::getProperty("java.home"), file, StorePassword), \rc);
    if (rc) {
        throw "KEYTOOL-ERROR", text;
    }
}

# the execution mode of the %modern Programs of this process, which the test checks against the one given to its own
# process; a Program takes its execution mode when its code is committed
{
    Program mode_pgm();
    mode_pgm.parse("%modern\nint sub f() { return 1; }\n", "exec-mode");
    out("exec mode", mode_pgm.getExecMode());
}

TmpDir dir();
Program pgm = compile(dir.path);
string key_store = dir.path + "/broker.p12";
string ca_file = dir.path + "/ca.pem";
string client_file = dir.path + "/client.pem";
create_keys(key_store);
pgm.callFunction("write_pem", key_store, StorePassword, ca_file, client_file);

#! Creates a logger for a connection
Logger sub get_logger(QueueAppender appender) {
    Logger logger("test", LoggerLevel::getLevelWarn());
    logger.addAppender(appender);
    return logger;
}

#! Creates a connection and changes its options afterwards, if wanted
KafkaConnection sub get_connection(string url, *hash<auto> opts, *hash<auto> changes, *bool deserialize) {
    KafkaConnection conn({"name": "k", "url": url, "opts": opts ?? {}});
    if (changes) {
        conn.opts += changes;
    }
    return deserialize ? Serializable::deserialize(Serializable::serialize(conn)) : conn;
}

#! Runs a consumer and a producer of a new connection with a broker
/** Prints the first record or error of the consumer, and what the broker saw of both clients
*/
sub connect(string label, hash<auto> broker_opts, *hash<auto> opts, string password = "password",
        bool additional = False) {
    foreach string kind in ("consumer", "producer") {
        object broker = pgm.callFunction("get_broker", broker_opts.tls ? key_store : "", StorePassword,
            broker_opts.client_cert ?? False, broker_opts.login ?? False);
        on_exit { broker.close(); }
        broker.add(0, "value");
        string server = "127.0.0.1:" + broker.getPort();
        KafkaConnection conn = additional
            ? get_connection("kafka://127.0.0.1:1", opts + {"bootstrap.servers": (server,)})
            : get_connection("kafka://" + server, opts);
        QueueAppender appender();
        conn.setLogger(get_logger(appender));
        if (kind == "producer") {
            # the producer asks for the metadata by itself; a refused login ends here as well
            KafkaProducerDataProvider p(conn);
            broker.await(password == "password" ? "METADATA" : "login refused");
        } else {
            KafkaConsumerDataProvider p(conn, {
                "topics": "topic",
                "group.id": "g",
                "auto.offset.reset": "earliest",
                "value.deserializer": "org.apache.kafka.common.serialization.StringDeserializer",
            });
            QueueAppender errors();
            p.setLogger(get_logger(errors));
            ValueObserver observer(errors.queue);
            p.registerObserver(observer);
            p.observersReady();
            on_exit { p.stopEvents(); }
            out(label, errors.queue.get(Timeout));
        }
        out(label + ":" + kind, broker.getLog());
        out(label + ":" + kind + ":warnings", appender.getMessages().join(" "));
    }
}

#! Returns a value for an option that is not its default value
auto sub get_value(string name, hash<ConnectionOptionInfo> info) {
    # the command that the test allows; no client is created with it, so it is never run
    if (name == "sasl.kerberos.kinit.cmd") {
        return "/nonexistent/Value6";
    }
    if (info.allowed_values) {
        return (map $1.value, info.allowed_values, $1.value != info.default_value)[0];
    }
    switch (info.type) {
        case "string": return "Value6";
        case "int": return 7;
        case "float": return 0.7;
        default: throw "TYPE-ERROR", info.type;
    }
}

#! Prints what a producer sends first to a listener, and the warnings
sub first_bytes(string label, hash<auto> opts) {
    Socket listener();
    listener.bindINET("127.0.0.1", "0", True);
    listener.listen();
    Queue queue();
    background sub () {
        try {
            Socket s = listener.accept(Timeout);
            on_exit { s.close(); }
            queue.push(s.recvBinary(8, Timeout).toHex());
        } catch (hash<ExceptionInfo> ex) {
            queue.push(ex.err + ": " + ex.desc);
        }
    }();
    QueueAppender appender();
    KafkaConnection conn = get_connection("kafka://127.0.0.1:" + listener.getSocketInfo().port, opts);
    conn.setLogger(get_logger(appender));
    KafkaProducerDataProvider p(conn);
    out("first-bytes:" + label, queue.get(Timeout));
    out("first-bytes:" + label + ":warnings", appender.getMessages().join(" "));
}

#! Prints the result of a client with options or servers but without a protocol, and what the broker saw
/** @param server what is before the host of the broker
    @param additional give the broker in the \c bootstrap.servers option after another server
*/
sub no_protocol(string label, *hash<auto> opts, string server = "kafka://", bool additional = False) {
    object broker = pgm.callFunction("get_broker", "", StorePassword, False, False);
    on_exit { broker.close(); }
    out("no-protocol-refused:" + label, run_code(sub () {
        string url = server + "127.0.0.1:" + broker.getPort();
        KafkaProducerDataProvider p(additional
            ? get_connection("kafka://127.0.0.1:" + broker.getPort(),
                {"bootstrap.servers": ("127.0.0.1:" + broker.getPort(), url)} + opts)
            : get_connection(url, opts));
        broker.await("METADATA");
    }));
    out("no-protocol-refused:" + label + ":broker", broker.getLog());
}

string sub jaas(string module, string password = "password") {
    return sprintf("%s required username=\"user\" password=\"%s\";", module, password);
}

# the examples of the guide
hash<auto> tls = {"ssl.truststore.location": ca_file};
hash<auto> plain = {"sasl.mechanism": "PLAIN", "sasl.jaas.config": jaas(PlainModule)};
connect("no-protocol", {});
connect("tls", {"tls": True}, {"security.protocol": "SSL"} + tls);
connect("client-certificate", {"tls": True, "client_cert": True},
    {"security.protocol": "SSL"} + tls + {"ssl.keystore.location": client_file});
foreach hash<auto> i in ({"SASL_PLAINTEXT": {}, "SASL_SSL": tls}.pairIterator()) {
    hash<auto> broker_opts = {"tls": i.key == "SASL_SSL", "login": True};
    hash<auto> opts = {"security.protocol": i.key} + i.value;
    connect(i.key + ":PLAIN", broker_opts, opts + plain);
    foreach string mechanism in ("SCRAM-SHA-256", "SCRAM-SHA-512") {
        connect(i.key + ":" + mechanism, broker_opts,
            opts + {"sasl.mechanism": mechanism, "sasl.jaas.config": jaas(ScramModule)});
    }
    connect(i.key + ":OAUTHBEARER", broker_opts, opts + {
        "sasl.mechanism": "OAUTHBEARER",
        "sasl.jaas.config": TokenModule + " required;",
        "sasl.login.callback.handler.class": "KafkaTestLoginHandler",
    });
}
# the broker checks the login
connect("wrong-password", {"tls": True, "login": True}, {"security.protocol": "SASL_SSL"} + tls
    + plain + {"sasl.jaas.config": jaas(PlainModule, "wrong")}, "wrong");

# the server of the URL cannot be used, but an additional one (qore#9813)
connect("additional-server", {}, NOTHING, "password", True);

# options that the protocol does not use; no client can connect to the server, and no file is read
const Url = "kafka://127.0.0.1:1";
const Unused = {
    "login": {"sasl.jaas.config": PlainModule + " required username=\"Value1\" password=\"Value2\";"},
    "key-store": {"ssl.keystore.location": "/nonexistent/Value3.pem"},
    "trust-store": {"ssl.truststore.location": "/nonexistent/Value4.pem"},
};

#! What can be before the host of a server
const ServerForms = ("", "kafka://", "KAFKA://", "PLAINTEXT://", "SSL://", "SASL_PLAINTEXT://", "SASL_SSL://", "ssl://",
    "tls://", "kafkas://", "kafka://tls://", " tls://", "kafka:// tls://",
    "user:tls://@");

#! Tries to log in at a broker without TLS that is given with another protocol, and prints what the broker saw
sub server_protocol(string label, *string url, *string server) {
    object broker = pgm.callFunction("get_broker", "", StorePassword, False, True);
    on_exit { broker.close(); }
    string address = "127.0.0.1:" + broker.getPort();
    hash<auto!> opts = {"security.protocol": "SASL_PLAINTEXT"} + plain;
    if (server) {
        opts."bootstrap.servers" = (sprintf(server, address),);
    }
    out("server-refused:" + label, run_code(sub () {
        KafkaProducerDataProvider p(get_connection(url ? sprintf(url, address) : Url, opts));
        broker.await("METADATA");
    }));
    out("server-refused:" + label + ":broker", broker.getLog());
}

#! Creates a client of a connection and prints its result and the warnings
sub warnings(string label, code<KafkaConnection()> get) {
    foreach string kind in ("producer", "consumer") {
        QueueAppender appender();
        out(label + ":" + kind, run_code(sub () {
            KafkaConnection conn = get();
            conn.setLogger(get_logger(appender));
            if (kind == "producer") {
                new KafkaProducerDataProvider(conn);
            } else {
                new KafkaConsumerDataProvider(conn, {"topics": "topic"});
            }
        }));
        out(label + ":" + kind + ":warnings", appender.getMessages().join(" "));
    }
}

foreach hash<auto> i in ((Unused + {"all": Unused."login" + Unused."key-store" + Unused."trust-store"})
        .pairIterator()) {
    # a new connection without the protocol
    warnings("not-given:" + i.key, KafkaConnection sub () { return get_connection(Url, i.value); });
    # with a protocol that does not use the options
    foreach string protocol in (("PLAINTEXT",) + (i.key == "all" ? cast<list<string>>(()) : (i.key == "login"
            ? "SSL" : "SASL_PLAINTEXT",))) {
        # a client with a login needs one
        hash<auto> opts = {"security.protocol": protocol} + (protocol == "SASL_PLAINTEXT" ? plain : {});
        out(sprintf("given:%s:%s", protocol, i.key), run_code(sub () { get_connection(Url, opts + i.value); }));
        out(sprintf("given-arguments:%s:%s", protocol, i.key), run_code(sub () {
            new KafkaConnection("k", "k", Url, {}, opts + i.value);
        }));
        # an existing connection is refused when a client is created; its login is the one that it was created with
        hash<auto> existing = opts - "security.protocol" + i.value;
        hash<auto> changes = {"security.protocol": protocol};
        warnings(sprintf("changed:%s:%s", protocol, i.key),
            KafkaConnection sub () { return get_connection(Url, existing, changes); });
        warnings(sprintf("deserialized:%s:%s", protocol, i.key),
            KafkaConnection sub () { return get_connection(Url, existing, changes, True); });
    }
}
# other options are reported as well, but no empty values
warnings("other-options", KafkaConnection sub () {
    return get_connection(Url, {"sasl.mechanism": "PLAIN", "ssl.keystore.type": "JKS", "ssl.truststore.location": ""});
});
# the options of a stored connection include the default values, which are not reported
*hash<auto> defaults = map {$1.key: $1.value.default_value}, KafkaConnection::ConnectionScheme.options.pairIterator(),
    exists $1.value.default_value;
warnings("default-values", KafkaConnection sub () { return get_connection(Url, defaults); });

# every option for TLS and for a login, with a value that is not its default value
hash<auto> all_opts = map {$1.key: get_value($1.key, $1.value)}, KafkaConnection::ConnectionScheme.options.pairIterator(),
    $1.key =~ /^(ssl|sasl)\./;
out("all-options", (keys all_opts).join(","));
hash<auto> tls_opts = map {$1.key: $1.value}, all_opts.pairIterator(), $1.key =~ /^ssl/;
hash<auto> login_opts = all_opts - keys tls_opts;
foreach hash<auto> i in (all_opts.pairIterator()) {
    out("each-option:" + i.key, run_code(sub () {
        get_connection(Url, {"security.protocol": "PLAINTEXT", i.key: i.value});
    }));
}
# every client option that the module knows, and options that are not options of a connection
list<string> known = ("sasl.other", "ssl.other") + select keys KafkaDataProviderBase::KnownClientOptions + KafkaDataProviderBase::PlainClientOptions,
    $1 =~ /^(ssl|sasl)\./;
out("known-options", sort(known).join(","));
foreach string protocol in (("PLAINTEXT", "SSL", "SASL_PLAINTEXT", "SASL_SSL")) {
    hash<auto> opts = {"security.protocol": protocol};
    out("unused:" + protocol, (KafkaDataProviderBase::getUnusedSecurityOptions(opts + map {$1: "Value6"}, known)
        ?? ()).join(","));
    # the default values can be given with every protocol, and options that are used with theirs
    out("defaults-with:" + protocol, run_code(sub () { get_connection(Url, defaults + opts); }));
    out("tls-options-with:" + protocol, run_code(sub () { get_connection(Url, tls_opts + opts); }));
    out("login-options-with:" + protocol, run_code(sub () { get_connection(Url, login_opts + opts); }));
    out("all-options-with:" + protocol, run_code(sub () { get_connection(Url, all_opts + opts); }));
}

# the first bytes of a client at a listener that does not answer
hash<auto> handler = {
    "sasl.mechanism": "OAUTHBEARER",
    "sasl.jaas.config": TokenModule + " required;",
    "sasl.login.callback.handler.class": "KafkaTestLoginHandler",
};
first_bytes("tls", {"security.protocol": "SSL"} + tls);
no_protocol("tls", tls);
first_bytes("handler", {"security.protocol": "SASL_SSL"} + handler);
no_protocol("handler", handler);
# the client ignores the case of the protocol
warnings("lower-case", KafkaConnection sub () {
    return get_connection(Url, NOTHING, {"security.protocol": "ssl"} + tls);
});
# a protocol that is given for the server only
warnings("server-protocol", KafkaConnection sub () { return get_connection("SSL://u:Value5@127.0.0.1:1"); });
warnings("server-protocol-valid", KafkaConnection sub () { return get_connection("SSL://127.0.0.1:1"); });
warnings("server-protocol-additional", KafkaConnection sub () {
    return get_connection(Url, {"bootstrap.servers": ("127.0.0.1:2", "SSL://127.0.0.1:1")});
});
# "PLAINTEXT" is what the client uses
warnings("server-protocol-plaintext", KafkaConnection sub () {
    return get_connection("PLAINTEXT://127.0.0.1:1", {"bootstrap.servers": ("PLAINTEXT://127.0.0.1:2",)});
});
# the broker, which accepts clients without TLS and without a login, sees only the client of "PLAINTEXT"
foreach string scheme in ("SSL", "SASL_SSL", "SASL_PLAINTEXT", "tls", "PLAINTEXT") {
    no_protocol("url:" + scheme, NOTHING, scheme + "://");
    no_protocol("option:" + scheme, NOTHING, scheme + "://", True);
}
warnings("server-protocol-same", KafkaConnection sub () {
    return get_connection("SSL://127.0.0.1:1", {"security.protocol": "SSL"} + tls);
});

# with a given protocol: a new connection is refused, and the broker, which accepts the login, sees no client
foreach hash<auto> i in ({
    "SSL": "SSL://%s",
    "ssl": "ssl://%s",
    "tls": "tls://%s",
    "kafkas": "kafkas://%s",
    "https": "https://%s",
}.pairIterator()) {
    server_protocol("url:" + i.key, i.value);
}
foreach string scheme in (("SSL", "SASL_SSL", "sasl_ssl", "tls", "kafkas", "https")) {
    server_protocol("option:" + scheme, NOTHING, scheme + "://%s");
}
# each protocol with each form of a server
foreach string protocol in ("PLAINTEXT", "SSL", "SASL_PLAINTEXT", "SASL_SSL") {
    foreach string server in (ServerForms) {
        out(sprintf("server-form:%s:%s", protocol, server), run_code(sub () {
            get_connection(Url, {"security.protocol": protocol, "bootstrap.servers": (server + "127.0.0.1:2",)});
        }));
    }
}
# the error gives no part of the server
out("server-login", run_code(sub () {
    get_connection(Url, {"security.protocol": "SSL", "bootstrap.servers": ("SASL_SSL://Value1:Value2@127.0.0.1:1",)});
}));
# a server with a character that is not valid in its encoding
out("server-encoding", run_code(sub () {
    string server = binary_to_string(binary("tls://h") + <ff> + binary(":1"), "UTF-8");
    get_connection(Url, {"security.protocol": "SASL_PLAINTEXT", "bootstrap.servers": (server,)});
}));
# the option is one of connections only: a parent data provider without a connection does not pass it to a client
out("server-provider", run_code(sub () {
    KafkaDataProvider p({"server": "tls://127.0.0.1:1", "security.protocol": "PLAINTEXT"});
    p.getChildProvider("producer");
}));
# an existing connection can be loaded and is refused when a client is created, with and without the option
foreach string scheme in ("SSL", "tls") {
    string url = scheme + "://127.0.0.1:1";
    warnings("server-not-given:" + scheme, KafkaConnection sub () { return get_connection(url); });
    foreach bool deserialize in ((False, True)) {
        warnings(sprintf("server-%s:%s", deserialize ? "deserialized" : "changed", scheme), KafkaConnection sub () {
            return get_connection(url, NOTHING, {"security.protocol": "PLAINTEXT"}, deserialize);
        });
    }
}

# the option
out("first", (keys KafkaConnection::ConnectionScheme.options)[0]);
hash<auto> info = KafkaConnection::ConnectionScheme.options."security.protocol";
out("values", (map $1.value, info.allowed_values).join(","));
out("default", exists info.default_value);
out("not-allowed", run_code(sub () { get_connection(Url, {"security.protocol": "TLS"}); }));
foreach string protocol in (map $1.value, info.allowed_values) {
    KafkaConnection conn = get_connection(Url, {"security.protocol": protocol});
    out("option:" + protocol, KafkaConnection::getCheckedKafkaOptions(conn)."security.protocol");
}
out("option:none", KafkaConnection::getCheckedKafkaOptions(get_connection(Url)).hasKey("security.protocol"));

print("end\n");

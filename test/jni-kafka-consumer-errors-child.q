#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# The child process of jni-kafka-consumer-errors.qtest: the classes that an administrator allows and the class path are
# process-wide state.  Each case starts a stand-in broker (test/java/kafka/KafkaTestBroker.java) and a consumer that
# stops with an error; the results are printed as "<label>\t<result>", and the child prints "end" when it ran to its
# end.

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

%module-cmd(jni) import javax.tools.ToolProvider

#! The start of the message that a consumer logs when it stops
const StopMessage = "KafkaConsumerDataProvider: the consumer stops after an error of the Kafka client: ";

#! The longest time to wait for the message
const Timeout = 60s;

#! The code that uses the classes that are compiled here
const Code = "
%module-cmd(jni) import KafkaTestBroker

KafkaTestBroker sub get_broker(string topic, int partitions) {
    return new KafkaTestBroker(topic, partitions);
}
";

#! Puts the messages of the consumer in a queue
class QueueAppender inherits LoggerAppenderWithLayout {
    public {
        Queue queue();
    }

    constructor() : LoggerAppenderWithLayout("queue", new LoggerLayoutPattern("%m")) {
        open();
    }

    processEventImpl(int type, auto params) {
        if (type == EVENT_LOG) {
            queue.push(params);
        }
    }
}

#! Collects the values of the records
class ValueObserver inherits Observer {
    public {
        list<string> values();
        #! The number of records that are still expected
        Counter missing;
    }

    constructor(int records) {
        missing = new Counter(records);
    }

    update(string event_id, hash<auto> data_) {
        values += data_.value;
        if (missing.getCount()) {
            missing.dec();
        }
    }
}

#! Prints the result of a check
sub out(string label, auto result) {
    # one line per check
    printf("%s\t%s\n", label, regex_subst(string(result), "[\r\n\t]+", " ", RE_Global));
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
        "-cp", jars.join(PathSep), src + "KafkaTestBroker.java", src + "KafkaTestLoginHandler.java",
        src + "KafkaTestDeserializer.java", src + "KafkaTestAssignor.java");
    if (rc) {
        throw "COMPILE-ERROR", sprintf("rc: %d", rc);
    }
    Program p(PO_NEW_STYLE);
    p.issueModuleCmd("jni", "global-add-classpath " + dir);
    p.parse(Code, "jni-kafka-consumer-errors");
    return p;
}

#! Runs a consumer until it stops with an error or, if the number of records is given, until it has delivered them
list<string> sub consume(string label, object broker, string topic, int partitions, *hash<auto> copts,
        int records = 0, *hash<auto> popts) {
    KafkaConnection conn("k", "k", "kafka://127.0.0.1:" + broker.getPort(), {}, {});
    if (copts) {
        # the options of a connection that is deserialized are the ones of its creator
        conn.opts += copts;
        conn = Serializable::deserialize(Serializable::serialize(conn));
    }
    KafkaConsumerDataProvider p(conn, {
        "topics": topic,
        "group.id": "g",
        "auto.offset.reset": "earliest",
        "value.deserializer": "KafkaTestDeserializer",
    } + popts);
    QueueAppender appender();
    Logger logger("test", LoggerLevel::getLevelError());
    logger.addAppender(appender);
    p.setLogger(logger);
    ValueObserver observer(records);
    p.registerObserver(observer);
    p.observersReady();
    on_exit { p.stopEvents(); }
    if (label == "stopped-waiting") {
        # the poll of the consumer waits for the answer to its fetch
        broker.awaitFetch();
        p.stopEvents();
        out(label, appender.queue.empty() ? "no error" : appender.queue.get());
    } else if (records) {
        observer.missing.waitForZero(Timeout);
        p.stopEvents();
        out(label, appender.queue.empty() ? "no error" : appender.queue.get());
    } else {
        string msg = string(appender.queue.get(Timeout));
        # the consumer is closed before its thread ends
        p.stopEvents();
        out(label, msg.equalPartial(StopMessage) ? msg.substr(StopMessage.size()) : "unexpected message: " + msg);
    }
    out(label + ":values", sort(observer.values).join(","));
    out(label + ":committed", (map broker.getCommitted($1), xrange(partitions)).join(","));
    return observer.values;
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

#! Runs a case with a new broker
sub test(string label, int partitions, code<nothing(object)> setup, *hash<auto> copts, int records = 0) {
    string topic = "topic." + label;
    object broker = pgm.callFunction("get_broker", topic, partitions);
    on_exit { broker.close(); }
    setup(broker);
    # the option has no effect: only the offsets of delivered records are committed
    list<string> values = consume(label, broker, topic, partitions, copts, records, {"enable.auto.commit": True});
    if (label == "memory") {
        # another consumer of the group starts at the first record that was not delivered
        consume(label + "-again", broker, topic, partitions, copts);
    }
    if (label =~ /^others/) {
        # another consumer of the group that can read all records gets all that were not delivered
        consume(label + "-again", broker, topic, partitions, copts, 5 - values.size(),
            {"value.deserializer": "org.apache.kafka.common.serialization.StringDeserializer"});
    }
}

# the error of the second record of the second batch
test("memory", 1, sub (object b) { b.add(0, "a,b"); b.add(0, "c,memory,d"); });
# the client does not tell the partition
test("partitions", 2, sub (object b) { b.add(1, "memory"); });
test("many", 12, sub (object b) { b.add(7, "memory"); });
# records of other partitions that the client reads before the one that fails, which is in the last partition
test("others", 5, sub (object b) { map b.add($1, $1 == 4 ? "memory" : "a" + $1), xrange(5); });
# the same with a poll for each record, so that the others are delivered before the error
test("others-single", 5, sub (object b) { map b.add($1, $1 == 4 ? "memory" : "a" + $1), xrange(5); },
    {"max.poll.records": 1});
# a batch with a wrong checksum
test("damaged", 1, sub (object b) { b.add(0, "a,b,c"); b.addDamaged(0, "d"); b.add(0, "e"); });
test("damaged-partitions", 2, sub (object b) { b.add(1, "a"); b.addDamaged(1, "b"); });
test("damaged-others", 3, sub (object b) { b.add(0, "a0"); b.addDamaged(1, "b"); b.add(2, "a2"); });
# a value that the deserializer refuses
test("value", 2, sub (object b) { b.add(1, "a"); b.add(1, "bad"); });
# the record is converted after the client returned it
test("conversion", 2, sub (object b) { b.add(1, "a"); b.add(1, "b,header,c"); });
# an error that is the cause of another one
test("cause", 1, sub (object b) { b.add(0, "a"); }, {"partition.assignment.strategy": "KafkaTestAssignor"});
# an error that does not concern a record
test("authorization", 1, sub (object b) { b.add(0, "a"); b.refuseTopic(); });

# a consumer that is stopped has no error
test("stopped", 1, sub (object b) { b.add(0, "a"); }, NOTHING, 1);
# the same while its poll waits for records
test("stopped-waiting", 1, sub (object b) { b.holdFetches(); });

print("end\n");

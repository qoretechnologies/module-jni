// Copyright (C) 2026 Qore Technologies, s.r.o.
// SPDX-License-Identifier: MIT

import java.time.Duration;
import java.util.ArrayList;
import java.util.List;
import java.util.Properties;
import java.util.concurrent.TimeUnit;

import org.apache.kafka.clients.admin.Admin;
import org.apache.kafka.clients.consumer.ConsumerRecord;
import org.apache.kafka.clients.consumer.ConsumerRecords;
import org.apache.kafka.clients.consumer.KafkaConsumer;
import org.apache.kafka.clients.producer.KafkaProducer;
import org.apache.kafka.clients.producer.ProducerRecord;
import org.apache.kafka.common.InvalidRecordException;
import org.apache.kafka.common.KafkaException;
import org.apache.kafka.common.RecordSizeException;
import org.apache.kafka.common.TopicPartition;
import org.apache.kafka.common.serialization.StringDeserializer;
import org.apache.kafka.common.serialization.StringSerializer;

/** Uses the Kafka clients directly to check the size limits of the patched client jar (see third-party/kafka-clients)

    The result of a consumer has its polls separated by "|", and in each poll the records as "partition@offset:size",
    separated by ","; an error is at the end, after "!".
 */
public class KafkaTestSizes {
    /** The longest time to wait for a record or an error */
    private static final long TIMEOUT_MS = 60000;

    private static Properties getProperties(int port, String options) {
        Properties p = new Properties();
        p.put("bootstrap.servers", "127.0.0.1:" + port);
        p.put("key.deserializer", StringDeserializer.class.getName());
        p.put("value.deserializer", StringDeserializer.class.getName());
        p.put("key.serializer", StringSerializer.class.getName());
        p.put("value.serializer", StringSerializer.class.getName());
        p.put("auto.offset.reset", "earliest");
        p.put("enable.auto.commit", "false");
        for (String option : options.split(";")) {
            if (!option.isEmpty()) {
                int i = option.indexOf('=');
                p.put(option.substring(0, i), option.substring(i + 1));
            }
        }
        return p;
    }

    private static KafkaConsumer<String, String> getConsumer(int port, String topic, int partitions, String options) {
        // the producer's options are unused
        Properties p = getProperties(port, options);
        p.remove("key.serializer");
        p.remove("value.serializer");
        KafkaConsumer<String, String> rv = new KafkaConsumer<>(p);
        List<TopicPartition> list = new ArrayList<>();
        for (int i = 0; i < partitions; ++i) {
            list.add(new TopicPartition(topic, i));
        }
        rv.assign(list);
        return rv;
    }

    /** Polls until the given number of records was returned, or until an error */
    public static String read(int port, String topic, int partitions, String options, int records) {
        try (KafkaConsumer<String, String> c = getConsumer(port, topic, partitions, options)) {
            return read(c, topic, records);
        }
    }

    private static String read(KafkaConsumer<String, String> c, String topic, int records) {
        List<String> polls = new ArrayList<>();
        String error = "";
        long end = System.nanoTime() + TimeUnit.MILLISECONDS.toNanos(TIMEOUT_MS);
        try {
            while (records > 0) {
                ConsumerRecords<String, String> recs = c.poll(Duration.ofMillis(1000));
                if (!recs.isEmpty()) {
                    polls.add(toString(recs));
                    records -= recs.count();
                } else if (System.nanoTime() > end) {
                    error = "!timeout";
                    break;
                }
            }
        } catch (RuntimeException e) {
            error = describe(e, c, topic);
            // the error is raised again, and the position does not change
            try {
                c.poll(Duration.ofMillis(1000));
                error += " then nothing";
            } catch (RuntimeException e1) {
                error += describe(e1, c, topic).equals(error) ? " again" : " then " + e1;
            }
        }
        return String.join("|", polls) + error;
    }

    /** Polls until the given number of records was returned and returns the number of records of each poll */
    public static String count(int port, String topic, String options, int records) {
        String rv = read(port, topic, 1, options, records);
        List<String> list = new ArrayList<>();
        for (String poll : rv.split("\\|")) {
            list.add(poll.startsWith("!") ? poll : String.valueOf(poll.split(",").length));
        }
        return String.join(",", list);
    }

    private static String toString(ConsumerRecords<String, String> recs) {
        List<String> list = new ArrayList<>();
        for (ConsumerRecord<String, String> rec : recs) {
            list.add(rec.partition() + "@" + rec.offset() + ":" + rec.value().length());
        }
        return String.join(",", list);
    }

    private static String describe(RuntimeException e, KafkaConsumer<String, String> c, String topic) {
        String position = "none";
        try {
            position = String.valueOf(c.position(new TopicPartition(topic, 0), Duration.ZERO));
        } catch (KafkaException e1) {
            // the position is not known yet
        }
        if (e.getCause() instanceof RecordSizeException) {
            RecordSizeException size = (RecordSizeException)e.getCause();
            return "!size " + size.size() + " limit " + size.limit() + " position " + position;
        }
        String cause = e.getCause() instanceof InvalidRecordException ? " cause " + e.getCause().getMessage() : "";
        return "!" + e + cause + " position " + position;
    }

    /** Checks a record that did not fit in a poll when the partition is paused and when the position is changed

        The partition 0 has five records with 400 bytes, and two of them fit in a poll.
     */
    public static String keep(int port, String topic) {
        String options = "max.record.bytes=1000;max.poll.bytes=1400";
        try (KafkaConsumer<String, String> c = getConsumer(port, topic, 1, options)) {
            TopicPartition tp = new TopicPartition(topic, 0);
            StringBuilder sb = new StringBuilder(read(c, topic, 1));
            c.pause(List.of(tp));
            sb.append(" paused ").append(toString(c.poll(Duration.ofMillis(200))));
            c.resume(List.of(tp));
            sb.append(" resumed ").append(read(c, topic, 1));
            c.seek(tp, 1);
            sb.append(" back ").append(read(c, topic, 1));
            c.seek(tp, 4);
            sb.append(" forward ").append(read(c, topic, 1));
            return sb.toString();
        }
    }

    /** Sends a record and returns the error */
    public static String send(int port, String topic) {
        try (KafkaProducer<String, String> p = new KafkaProducer<>(getProperties(port, "max.block.ms="
                + TIMEOUT_MS))) {
            p.send(new ProducerRecord<>(topic, "value")).get();
            return "no error";
        } catch (Exception e) {
            return e.toString();
        }
    }

    /** Asks for the nodes of the broker and returns the error */
    public static String describe(int port) {
        try (Admin a = Admin.create(getProperties(port, "default.api.timeout.ms=2000;request.timeout.ms=1000"))) {
            a.describeCluster().nodes().get();
            return "no error";
        } catch (Exception e) {
            return String.valueOf(e.getCause());
        }
    }
}

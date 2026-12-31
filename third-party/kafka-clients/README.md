# Patched Apache Kafka client

`qlib/KafkaDataProvider/jar/kafka-clients-4.3.2-qore1.jar` is a modified version of the Apache Kafka client 4.3.2
(`org.apache.kafka:kafka-clients:4.3.2`). The KafkaDataProvider module bundles it instead of the release jar.

## The patch

`kafka-clients-4.3.2-qore.patch` limits how much the client reads into memory.

- Two options of the consumer, `max.record.bytes` and `max.poll.bytes` (64 MiB each by default, at least 1):
  - `max.record.bytes` is the maximum size of a record after decompression. 256 bytes are counted for the
    objects of each header. A larger record raises an exception before the memory for it is allocated. The position of
    the consumer does not change, no record is skipped, and each further poll raises the exception again.
    The client reads a batch from its start, also if the position is in the middle of it, so the limit is also for the
    records before the position: to read what follows a larger record in its batch, raise the limit.
  - `max.poll.bytes` is the maximum size of the records of a poll. 256 bytes are counted for the objects of each record
    and each header, so that the number of records is limited as well. A record that does not fit is kept and returned
    first by the next poll. The first record of a poll is always returned.
- `RecordSizeException`, a subclass of `InvalidRecordException` with the size and the limit, is the cause of the
  `KafkaException` that the consumer raises for a record.
- A compressed batch of the old message formats 0 and 1 is read completely by the client, so the size of all of its
  records is limited as well, by the larger one of the two options. 256 bytes are counted for the objects of each
  record.
- A block of a batch compressed with snappy is decompressed as a whole. The size that the block states is compared with
  the larger one of the two options before the memory is allocated (`SnappyBlockSizes`).
- A negative size of a record is refused in a batch without compression as well, as it is in a compressed one.
- The other formats need no further limit. gzip is decompressed in small pieces and lz4 in blocks of at most 4 MiB.
  zstd needs a window whose size depends on the compression level: at most 128 MiB, the default limit of the library
  (`ZSTD_WINDOWLOG_LIMIT_DEFAULT`, 2^27 bytes), which is kept because producers can use every level. The memory is not
  part of the Java heap.
- The limits hold for each partition whose batch is partly read. After a pause of partitions there can be more than one,
  each with its own memory for decompression, such as a block of snappy or the window of zstd.
- The first record of a control batch is read with the limit of a record, and no other record is read to look for the
  end of an aborted transaction. A control batch without a record is no such end.
- The size of a response is limited: for a consumer to the larger one of `fetch.max.bytes` and `max.record.bytes` plus
  1 MiB, for a producer and an admin client to 65 MiB, and for an answer during a login to 1 MiB.
  - A consumer and a producer raise an exception for a refused response, and an admin client ends at its time limit.
  - A refused answer during a login is a `SaslAuthenticationException`. Responses to earlier requests can arrive while a
    client logs in again on an open connection; the limit of the client's other responses is used then.

The share consumer (`KafkaShareConsumer`), which the module does not use, reads records with its own class
(`ShareCompletedFetch`), which the patch does not change; the limits of a record and of a poll do not apply to it.

## Rebuilding the jar

    third-party/kafka-clients/build-patched-jar.py --work DIR

needs Python 3.12 or later, `patch`, JDK 25 and network access (or the inputs in `--cache`). The script

- downloads the release jar, its source jar and the SLF4J API, and checks their pinned SHA-256 hashes;
- compiles the source files that the patch changes against the release jar without the patch, and stops unless each
  class is equal to the one in the release jar, so that a replaced class has no other change than the patch;
- compiles them with the patch, and replaces the classes that differ;
- adds `RecordSizeException.class`, `SnappyBlockSizes.class` and `META-INF/QORE-MODIFICATIONS.txt`, and copies all other
  members unchanged.

The result does not depend on the machine: the hash is the one in `qlib/java-provider-dependencies.sha256` and
`debian/java-dependencies.json`. After a change of the patch, update both, and regenerate the RPM vendor component pins
(`rpm/vendor-sources.json`, see `rpm/README.rst`).

For a newer Kafka client, apply the patch to its sources, update the names and hashes in the script, and run
`test/jni-kafka-size-limits.qtest` and the other Kafka tests.

## License

Kafka is made available under the Apache License, Version 2.0 (see `LICENSE` and `NOTICE` in the jar). The source of the
modified jar is the upstream source with the patch in this directory, which is made available under the same license.

// Copyright (C) 2026 Qore Technologies, s.r.o.
// SPDX-License-Identifier: MIT

import org.apache.kafka.clients.consumer.ConsumerGroupMetadata;
import org.apache.kafka.clients.consumer.RangeAssignor;

/** An assignor of partitions that fails after they were assigned, for tests: the client gives the error as the cause of
    another one, as for an error of its other threads
 */
public class KafkaTestAssignor extends RangeAssignor {
    @Override
    public void onAssignment(Assignment assignment, ConsumerGroupMetadata metadata) {
        throw new IllegalStateException("test: assignor", new OutOfMemoryError("test: assignment"));
    }
}

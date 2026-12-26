// Copyright (C) 2026 Qore Technologies, s.r.o.
// SPDX-License-Identifier: MIT

import org.apache.kafka.common.header.Header;
import org.apache.kafka.common.header.Headers;
import org.apache.kafka.common.serialization.Deserializer;

/** A deserializer for strings that fails for some values, for tests
 */
public class KafkaTestDeserializer implements Deserializer<String> {
    @Override
    public String deserialize(String topic, byte[] data) {
        return new String(data);
    }

    @Override
    public String deserialize(String topic, Headers headers, byte[] data) {
        String value = deserialize(topic, data);
        switch (value) {
            case "memory":
                throw new OutOfMemoryError("test: value");
            case "bad":
                throw new IllegalArgumentException("test: value", new OutOfMemoryError("test: cause"));
            case "header":
                // the value of the header is only read when the record is converted
                headers.add(new Header() {
                    @Override
                    public String key() {
                        return "h";
                    }

                    @Override
                    public byte[] value() {
                        throw new OutOfMemoryError("test: header");
                    }
                });
                break;
        }
        return value;
    }
}

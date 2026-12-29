/*  AvroTestHelper.java Copyright 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.
*/

package org.qore.dataprovider.avro;

import org.apache.avro.Schema;
import org.apache.avro.file.CodecFactory;
import org.apache.avro.file.DataFileReader;
import org.apache.avro.file.DataFileWriter;
import org.apache.avro.file.SeekableByteArrayInput;
import org.apache.avro.generic.GenericData;
import org.apache.avro.generic.GenericDatumReader;
import org.apache.avro.generic.GenericDatumWriter;
import org.apache.avro.generic.GenericRecord;
import org.apache.avro.io.DatumWriter;
import org.apache.avro.io.BinaryEncoder;
import org.apache.avro.io.EncoderFactory;

import java.io.ByteArrayOutputStream;
import java.io.IOException;

import java.nio.ByteBuffer;

import java.util.ArrayList;
import java.util.Collection;
import java.util.HashMap;
import java.util.Map;
import java.util.Random;

import org.qore.jni.Hash;

/**
 * Helper class for creating test Avro data for the AvroDataProvider tests.
 */
public class AvroTestHelper {

    /**
     * Returns a simple Avro schema JSON string with fields: name (string), age (int),
     * and email (nullable string).
     *
     * @return the simple schema as a JSON string
     */
    public static String getSimpleSchema() {
        return "{"
            + "\"type\": \"record\","
            + "\"name\": \"Person\","
            + "\"namespace\": \"org.qore.test\","
            + "\"fields\": ["
            + "  {\"name\": \"name\", \"type\": \"string\"},"
            + "  {\"name\": \"age\", \"type\": \"int\"},"
            + "  {\"name\": \"email\", \"type\": [\"null\", \"string\"], \"default\": null}"
            + "]"
            + "}";
    }

    /**
     * Returns a nested Avro schema JSON string with a nested record (address with
     * street/city/zip), an array field (tags: array of string), and nullable fields.
     *
     * @return the nested schema as a JSON string
     */
    public static String getNestedSchema() {
        return "{"
            + "\"type\": \"record\","
            + "\"name\": \"Employee\","
            + "\"namespace\": \"org.qore.test\","
            + "\"fields\": ["
            + "  {\"name\": \"name\", \"type\": \"string\"},"
            + "  {\"name\": \"age\", \"type\": \"int\"},"
            + "  {\"name\": \"email\", \"type\": [\"null\", \"string\"], \"default\": null},"
            + "  {\"name\": \"address\", \"type\": {"
            + "    \"type\": \"record\","
            + "    \"name\": \"Address\","
            + "    \"fields\": ["
            + "      {\"name\": \"street\", \"type\": \"string\"},"
            + "      {\"name\": \"city\", \"type\": \"string\"},"
            + "      {\"name\": \"zip\", \"type\": \"string\"}"
            + "    ]"
            + "  }},"
            + "  {\"name\": \"tags\", \"type\": {\"type\": \"array\", \"items\": \"string\"}},"
            + "  {\"name\": \"notes\", \"type\": [\"null\", \"string\"], \"default\": null}"
            + "]"
            + "}";
    }

    /**
     * Creates a small Avro container file with 3 records using the simple schema
     * and returns the data as a byte array.
     *
     * @return The Avro container file data as bytes
     * @throws IOException if an I/O error occurs
     */
    public static byte[] createTestAvroData() throws IOException {
        Schema schema = new Schema.Parser().parse(getSimpleSchema());
        DatumWriter<GenericRecord> datumWriter = new GenericDatumWriter<>(schema);

        try (ByteArrayOutputStream out = new ByteArrayOutputStream();
             DataFileWriter<GenericRecord> dataFileWriter = new DataFileWriter<>(datumWriter)) {

            dataFileWriter.create(schema, out);

            // Record 1: Alice with email
            GenericRecord alice = new GenericData.Record(schema);
            alice.put("name", "Alice Smith");
            alice.put("age", 30);
            alice.put("email", "alice@example.com");
            dataFileWriter.append(alice);

            // Record 2: Bob without email (null)
            GenericRecord bob = new GenericData.Record(schema);
            bob.put("name", "Bob Johnson");
            bob.put("age", 25);
            bob.put("email", null);
            dataFileWriter.append(bob);

            // Record 3: Charlie with email
            GenericRecord charlie = new GenericData.Record(schema);
            charlie.put("name", "Charlie Brown");
            charlie.put("age", 35);
            charlie.put("email", "charlie@example.com");
            dataFileWriter.append(charlie);

            dataFileWriter.flush();
            return out.toByteArray();
        }
    }

    /**
     * Creates a container with one record, whose field "text" has the given number of characters.
     *
     * @param codec The name of the codec of the blocks
     * @param size The number of characters
     * @return The container
     */
    public static byte[] createTextData(String codec, int size) throws IOException {
        Schema schema = new Schema.Parser().parse(
            "{\"type\":\"record\",\"name\":\"T\",\"fields\":[{\"name\":\"text\",\"type\":\"string\"}]}");
        GenericRecord record = new GenericData.Record(schema);
        record.put("text", "a".repeat(size));
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        try (DataFileWriter<GenericRecord> writer = new DataFileWriter<>(new GenericDatumWriter<>(schema))) {
            writer.setCodec(CodecFactory.fromString(codec));
            writer.create(schema, out);
            writer.append(record);
        }
        return out.toByteArray();
    }

    /**
     * Creates a container with one block of records with an array of nulls, "nulls", which take no bytes.
     *
     * @param records The number of records given for the block
     * @param items The number of items of the array in each of its two parts
     * @param written The number of records written to the block
     * @return The container
     */
    public static byte[] createNullsData(long records, long items, int written) throws IOException {
        ByteArrayOutputStream block = new ByteArrayOutputStream();
        BinaryEncoder encoder = EncoderFactory.get().directBinaryEncoder(block, null);
        for (int i = 0; i < written; ++i) {
            if (items > 0) {
                encoder.writeLong(items);
                encoder.writeLong(items);
            }
            encoder.writeLong(0);
        }
        return createBlock("{\"type\":\"record\",\"name\":\"N\",\"fields\":[{\"name\":\"nulls\",\"type\":"
            + "{\"type\":\"array\",\"items\":\"null\"}}]}", records, block.toByteArray());
    }

    /**
     * Creates a container with one block of records that take no bytes.
     *
     * @param records The number of records given for the block
     * @return The container
     */
    public static byte[] createEmptyRecordsData(long records) throws IOException {
        return createBlock("{\"type\":\"record\",\"name\":\"E\",\"fields\":[{\"name\":\"n\",\"type\":\"null\"}]}",
            records, new byte[0]);
    }

    /**
     * Creates a container with one block of the given data.
     *
     * @param json The schema
     * @param records The number of records given for the block
     * @param block The data of the block
     * @return The container
     */
    public static byte[] createBlockData(String json, long records, byte[] block) throws IOException {
        return createBlock(json, records, block);
    }

    /**
     * Returns the records of a container as Avro's own reader reads them, for comparison.
     *
     * @param data The container
     * @return The records
     */
    public static ArrayList<Object> readWithAvro(byte[] data) throws IOException {
        ArrayList<Object> rv = new ArrayList<>();
        try (DataFileReader<Object> reader = new DataFileReader<>(new SeekableByteArrayInput(data),
                new GenericDatumReader<>())) {
            while (reader.hasNext()) {
                rv.add(convert(reader.next(), reader.getSchema()));
            }
        }
        return rv;
    }

    private static Object convert(Object value, Schema schema) {
        switch (schema.getType()) {
            case UNION:
                return convert(value, schema.getTypes().get(GenericData.get().resolveUnion(schema, value)));
            case RECORD: {
                Hash h = new Hash();
                for (Schema.Field field : schema.getFields()) {
                    h.put(field.name(), convert(((GenericRecord)value).get(field.pos()), field.schema()));
                }
                return h;
            }
            case ARRAY: {
                ArrayList<Object> list = new ArrayList<>();
                for (Object item : (Collection<?>)value) {
                    list.add(convert(item, schema.getElementType()));
                }
                return list;
            }
            case MAP: {
                Hash h = new Hash();
                for (Map.Entry<?, ?> entry : ((Map<?, ?>)value).entrySet()) {
                    h.put(entry.getKey().toString(), convert(entry.getValue(), schema.getValueType()));
                }
                return h;
            }
            case STRING:
            case ENUM:
                return value.toString();
            case BYTES: {
                byte[] bytes = new byte[((ByteBuffer)value).remaining()];
                ((ByteBuffer)value).duplicate().get(bytes);
                return bytes;
            }
            case FIXED:
                return ((GenericData.Fixed)value).bytes();
            default:
                return value;
        }
    }

    /**
     * Creates a container with a schema and records made from a seed.
     *
     * The schemas have all types, logical types, unions, defaults, and named types that are used again, also in
     * themselves.
     *
     * @param seed The seed
     * @param codec The codec, or "blocking" for arrays and maps whose parts are written with their sizes
     * @return The container
     */
    public static byte[] createRandomData(long seed, String codec) throws IOException {
        RandomData random = new RandomData(seed);
        String json = random.record(0);
        Schema schema = new Schema.Parser().parse(json);
        int count = random.nextInt(40);
        if (codec.equals("blocking")) {
            ByteArrayOutputStream block = new ByteArrayOutputStream();
            BinaryEncoder encoder = new EncoderFactory().configureBlockSize(64).blockingBinaryEncoder(block, null);
            DatumWriter<Object> writer = new GenericDatumWriter<>(schema);
            for (int i = 0; i < count; ++i) {
                writer.write(random.value(schema, 0), encoder);
            }
            encoder.flush();
            return createBlock(json, count, block.toByteArray());
        }
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        try (DataFileWriter<Object> writer = new DataFileWriter<>(new GenericDatumWriter<>(schema))) {
            writer.setCodec(CodecFactory.fromString(codec));
            // more than one block
            writer.setSyncInterval(100);
            writer.setMeta("test.seed", seed);
            writer.create(schema, out);
            for (int i = 0; i < count; ++i) {
                writer.append(random.value(schema, 0));
            }
        }
        return out.toByteArray();
    }

    // makes schemas and values from a seed
    private static final class RandomData extends Random {
        private static final long serialVersionUID = 1L;
        private static final String[] SIMPLE = {
            "\"null\"", "\"boolean\"", "\"int\"", "\"long\"", "\"float\"", "\"double\"", "\"string\"", "\"bytes\"",
            "{\"type\":\"int\",\"logicalType\":\"date\"}",
            "{\"type\":\"long\",\"logicalType\":\"timestamp-millis\"}",
            "{\"type\":\"string\",\"logicalType\":\"uuid\"}",
            "{\"type\":\"bytes\",\"logicalType\":\"decimal\",\"precision\":9,\"scale\":2}",
            "{\"type\":\"string\",\"avro.java.string\":\"String\"}",
        };
        private final ArrayList<String> records = new ArrayList<>();
        private final ArrayList<String> named = new ArrayList<>();
        private int names = 0;

        RandomData(long seed) {
            super(seed);
        }

        String record(int depth) {
            String name = "R" + names++;
            records.add(name);
            StringBuilder b = new StringBuilder("{\"type\":\"record\",\"name\":\"" + name + "\",\"fields\":[");
            int fields = depth == 0 ? 1 + nextInt(8) : nextInt(4);
            for (int i = 0; i < fields; ++i) {
                b.append(i == 0 ? "" : ",").append("{\"name\":\"f").append(i).append("\",\"type\":");
                // a default is not used when the schema of the writer is the one of the reader
                b.append(nextInt(8) == 0 ? "\"int\",\"default\":7" : type(depth + 1)).append("}");
            }
            return b.append("]}").toString();
        }

        private String type(int depth) {
            switch (depth > 4 ? 0 : nextInt(12)) {
                case 6:
                    return "{\"type\":\"array\",\"items\":" + type(depth + 1) + "}";
                case 7:
                    return "{\"type\":\"map\",\"values\":" + type(depth + 1) + "}";
                case 8:
                    return record(depth);
                case 9: {
                    String name = "N" + names++;
                    String json = nextBoolean()
                        ? "{\"type\":\"enum\",\"name\":\"" + name + "\",\"symbols\":[\"A\",\"B\",\"C\"]}"
                        : "{\"type\":\"fixed\",\"name\":\"" + name + "\",\"size\":" + nextInt(5) + "}";
                    named.add(name);
                    return json;
                }
                case 10:
                    if (!named.isEmpty()) {
                        return "\"" + named.get(nextInt(named.size())) + "\"";
                    }
                    return "\"string\"";
                case 11: {
                    // a record can be used in itself in a union only, so that its values end
                    String[] unions = {
                        "[\"null\",\"" + records.get(nextInt(records.size())) + "\"]",
                        "[\"int\",\"null\",\"string\",{\"type\":\"array\",\"items\":\"long\"}]",
                        "[\"null\",{\"type\":\"map\",\"values\":\"bytes\"},\"double\",\"boolean\"]",
                    };
                    return unions[nextInt(unions.length)];
                }
                default:
                    return SIMPLE[nextInt(SIMPLE.length)];
            }
        }

        Object value(Schema schema, int depth) {
            int size = depth > 8 ? 0 : nextInt(5);
            switch (schema.getType()) {
                case NULL:
                    return null;
                case BOOLEAN:
                    return nextBoolean();
                case INT:
                    return nextInt() >> nextInt(32);
                case LONG:
                    return nextLong() >> nextInt(64);
                case FLOAT:
                    return nextFloat() * 1000 - 500;
                case DOUBLE:
                    return nextDouble() * 1e9 - 5e8;
                case STRING: {
                    String[] parts = {"", "a", "text", "\u00e4\u20ac", "\ud83d\ude00", " x\n"};
                    return parts[nextInt(parts.length)] + parts[nextInt(parts.length)];
                }
                case BYTES: {
                    byte[] bytes = new byte[nextInt(20)];
                    nextBytes(bytes);
                    return ByteBuffer.wrap(bytes);
                }
                case FIXED: {
                    byte[] bytes = new byte[schema.getFixedSize()];
                    nextBytes(bytes);
                    return new GenericData.Fixed(schema, bytes);
                }
                case ENUM:
                    return new GenericData.EnumSymbol(schema, schema.getEnumSymbols().get(nextInt(3)));
                case ARRAY: {
                    ArrayList<Object> list = new ArrayList<>();
                    for (int i = 0; i < size; ++i) {
                        list.add(value(schema.getElementType(), depth + 1));
                    }
                    return list;
                }
                case MAP: {
                    Map<String, Object> map = new HashMap<>();
                    for (int i = 0; i < size; ++i) {
                        map.put("key" + i, value(schema.getValueType(), depth + 1));
                    }
                    return map;
                }
                case UNION: {
                    int branch = nextInt(schema.getTypes().size());
                    if (depth > 8 && schema.getTypes().get(0).getType() == Schema.Type.NULL) {
                        branch = 0;
                    }
                    return value(schema.getTypes().get(branch), depth + 1);
                }
                default: {
                    GenericRecord record = new GenericData.Record(schema);
                    for (Schema.Field field : schema.getFields()) {
                        record.put(field.pos(), value(field.schema(), depth + 1));
                    }
                    return record;
                }
            }
        }
    }

    // creates a container with one block as given
    private static byte[] createBlock(String json, long records, byte[] block) throws IOException {
        Schema schema = new Schema.Parser().parse(json);
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        try (DataFileWriter<GenericRecord> writer = new DataFileWriter<>(new GenericDatumWriter<>(schema))) {
            writer.create(schema, out);
        }
        // the header ends with the sync marker
        byte[] header = out.toByteArray();
        BinaryEncoder encoder = EncoderFactory.get().directBinaryEncoder(out, null);
        encoder.writeLong(records);
        encoder.writeLong(block.length);
        encoder.writeFixed(block);
        encoder.writeFixed(header, header.length - 16, 16);
        return out.toByteArray();
    }
}

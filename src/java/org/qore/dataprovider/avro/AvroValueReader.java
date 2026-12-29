/*  AvroValueReader.java Copyright 2026 Qore Technologies, s.r.o.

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

import java.io.EOFException;
import java.io.IOException;

import java.nio.charset.StandardCharsets;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

import org.apache.avro.Schema;

import org.qore.jni.Hash;
import org.qore.jni.InputLimits;
import org.qore.jni.QoreException;

/**
 * Reads values in the binary encoding of Avro from a part of an array
 *
 * INVARIANT: the size of a value is compared with the bytes that are left before memory is taken for it, and each value
 * is counted before it is read, also one that takes no bytes; so what is built is bounded by the data and the limits,
 * whatever the schema and the data declare.
 */
final class AvroValueReader {
    /** The most records, arrays and maps in each other; more would use up the stack */
    static final int MAX_DEPTH = 512;

    // the capacity of a list before its items are read
    private static final int INITIAL_CAPACITY = 1024;

    private final byte[] buf;
    private final int start;
    private final int end;
    private final InputLimits limits;
    private int pos;
    // the values of the current record: fields, items of arrays and entries of maps, at each level
    private long items = 0;
    // the most values that the current record can have within the limit for the whole document
    private long max_values = Long.MAX_VALUE;
    private int depth = 0;

    AvroValueReader(byte[] buf, int start, int end, InputLimits limits) {
        this.buf = buf;
        this.start = start;
        this.end = end;
        this.limits = limits;
        pos = start;
    }

    int getPosition() {
        return pos;
    }

    int getSize() {
        return end - start;
    }

    /** Returns the number of bytes that have not been read */
    int getRemaining() {
        return end - pos;
    }

    boolean isEnd() {
        return pos == end;
    }

    /** Returns the number of values of the last record read */
    long getItems() {
        return items;
    }

    /**
     * Reads a record of a file, whose values are counted from 0
     *
     * @param schema the schema of the records
     * @param max_values the most values that the record can have within the limit for the whole document: with more, it
     * exceeds the limit whatever bytes its values take, so they are refused before they are made
     */
    Hash readTopRecord(Schema schema, long max_values) throws IOException {
        this.max_values = max_values;
        items = 0;
        depth = 0;
        Schema actual = schema.getType() == Schema.Type.UNION ? readBranch(schema) : schema;
        if (actual.getType() != Schema.Type.RECORD) {
            throw new IOException("The values of the file are not records");
        }
        return readRecord(actual);
    }

    private Hash readRecord(Schema schema) throws IOException {
        enter();
        List<Schema.Field> fields = schema.getFields();
        count(fields.size());
        Hash h = new Hash();
        for (Schema.Field field : fields) {
            h.put(field.name(), readValue(field.schema()));
        }
        --depth;
        return h;
    }

    // logical types are not converted: the value has its underlying type
    private Object readValue(Schema schema) throws IOException {
        switch (schema.getType()) {
            case NULL:
                return null;
            case BOOLEAN:
                return readByte() == 1;
            case INT:
                return readInt();
            case LONG:
                return readLong();
            case FLOAT:
                return Float.intBitsToFloat((int)readLittleEndian(4));
            case DOUBLE:
                return Double.longBitsToDouble(readLittleEndian(8));
            case STRING:
                return readString();
            case BYTES:
                return readBytes();
            case FIXED:
                return readFixed(schema.getFixedSize());
            case ENUM:
                return select(schema.getEnumSymbols(), "symbol of an enum");
            case UNION:
                return readValue(readBranch(schema));
            case RECORD:
                return readRecord(schema);
            case ARRAY:
                return readArray(schema.getElementType());
            case MAP:
                return readMap(schema.getValueType());
            default:
                throw new IOException("Unknown type in the schema");
        }
    }

    private ArrayList<Object> readArray(Schema element) throws IOException {
        enter();
        ArrayList<Object> list = null;
        for (long n = readCount(); n != 0; n = readCount()) {
            count(n);
            if (list == null) {
                list = new ArrayList<>((int)Math.min(n, INITIAL_CAPACITY));
            }
            for (long i = 0; i < n; ++i) {
                list.add(readValue(element));
            }
        }
        --depth;
        return list == null ? new ArrayList<>(0) : list;
    }

    private Hash readMap(Schema value) throws IOException {
        enter();
        Hash h = new Hash();
        for (long n = readCount(); n != 0; n = readCount()) {
            count(n);
            for (long i = 0; i < n; ++i) {
                String key = readString();
                h.put(key, readValue(value));
            }
        }
        --depth;
        return h;
    }

    private Schema readBranch(Schema union) throws IOException {
        return select(union.getTypes(), "branch of a union");
    }

    private <T> T select(List<T> list, String what) throws IOException {
        int i = readInt();
        if (i < 0 || i >= list.size()) {
            throw new IOException("Unknown " + what);
        }
        return list.get(i);
    }

    private void enter() {
        if (++depth > MAX_DEPTH) {
            throw InputLimits.limitError(String.format("a record has more than %d records, arrays and maps in each "
                + "other", MAX_DEPTH));
        }
    }

    /** Returns the exception for a file that exceeds the limit for the whole document */
    static QoreException sizeError(InputLimits limits) {
        return InputLimits.limitError(String.format("the blocks of the document expand to more than %d bytes, or "
            + "have more records or values (max_uncompressed_size)", limits.max_uncompressed_size));
    }

    private void count(long n) {
        if (n > limits.max_items - items) {
            throw InputLimits.limitError(String.format("a record has more than %d fields and items of arrays and maps "
                + "(max_items)", limits.max_items));
        }
        if (n > max_values - items) {
            throw sizeError(limits);
        }
        items += n;
    }

    /** Reads the number of items of the next part of an array or a map; 0 is its end */
    long readCount() throws IOException {
        long n = readLong();
        if (n >= 0) {
            return n;
        }
        // the size of the part in bytes follows, which is not needed
        if (n == Long.MIN_VALUE || readLong() < 0) {
            throw new IOException("Invalid number of items");
        }
        return -n;
    }

    String readString() throws IOException {
        int size = readSize();
        String rv = new String(buf, pos, size, StandardCharsets.UTF_8);
        pos += size;
        return rv;
    }

    byte[] readBytes() throws IOException {
        return readFixed(readSize());
    }

    byte[] readFixed(int size) throws IOException {
        need(size);
        pos += size;
        return Arrays.copyOfRange(buf, pos - size, pos);
    }

    private int readSize() throws IOException {
        long size = readLong();
        if (size < 0) {
            throw new IOException("Negative size of a value");
        }
        need(size);
        return (int)size;
    }

    private void need(long size) throws IOException {
        if (size > end - pos) {
            throw new EOFException("The data ends in a value");
        }
    }

    private int readByte() throws IOException {
        need(1);
        return buf[pos++] & 0xff;
    }

    private long readLittleEndian(int size) throws IOException {
        need(size);
        long rv = 0;
        for (int i = 0; i < size; ++i) {
            rv |= (buf[pos++] & 0xffL) << (8 * i);
        }
        return rv;
    }

    private int readInt() throws IOException {
        int n = (int)readVarint(5);
        return (n >>> 1) ^ -(n & 1);
    }

    long readLong() throws IOException {
        long n = readVarint(10);
        return (n >>> 1) ^ -(n & 1);
    }

    // bits beyond the type are dropped, as Avro does
    private long readVarint(int max) throws IOException {
        long rv = 0;
        for (int i = 0; i < max; ++i) {
            int b = readByte();
            rv |= (b & 0x7fL) << (7 * i);
            if (b <= 0x7f) {
                return rv;
            }
        }
        throw new IOException("Invalid number");
    }
}

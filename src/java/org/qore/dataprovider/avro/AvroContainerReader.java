/*  AvroContainerReader.java Copyright 2026 Qore Technologies, s.r.o.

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

import java.io.ByteArrayInputStream;
import java.io.EOFException;
import java.io.IOException;

import java.nio.charset.StandardCharsets;

import java.util.Arrays;
import java.util.HashMap;
import java.util.Map;

import java.util.zip.DataFormatException;
import java.util.zip.Inflater;

import org.apache.avro.AvroRuntimeException;
import org.apache.avro.NameValidator;
import org.apache.avro.Schema;

import org.apache.commons.compress.compressors.bzip2.BZip2CompressorInputStream;

import org.qore.jni.Hash;
import org.qore.jni.InputLimits;

/**
 * Reads the records of an Avro container file within limits
 *
 * Avro parses the schema only.  The blocks and the values are read here, so that nothing is built before it is known to
 * be within the limits: Avro's own reader takes the memory for a value from its declared size or from the schema alone.
 */
final class AvroContainerReader {
    /** The most entries of the header */
    static final int MAX_HEADER_ENTRIES = 10000;

    private static final byte[] MAGIC = {'O', 'b', 'j', 1};
    private static final int SYNC_SIZE = 16;
    private static final int BUFFER_SIZE = 64 * 1024;

    private final byte[] data;
    private final InputLimits limits;
    private final AvroValueReader header;
    private final Schema schema;
    private final String codec;
    private final byte[] sync;
    // the position of the next block
    private int pos;
    // the bytes of the blocks read, with one for each value that takes none
    private long total = 0;
    // the values of the current block, and the number of its records that have not been read
    private AvroValueReader values = null;
    private long remaining = 0;

    /**
     * Reads the header of a container file
     *
     * @param data the container file
     * @param limits the limits
     * @throws IOException the data is not a container file that can be read
     * @throws org.qore.jni.QoreException the file exceeds a limit
     */
    AvroContainerReader(byte[] data, InputLimits limits) throws IOException {
        this.data = limits.checkSize(data);
        this.limits = limits;
        if (data.length < MAGIC.length || !Arrays.equals(data, 0, MAGIC.length, MAGIC, 0, MAGIC.length)) {
            throw new IOException("Not an Avro data file.");
        }
        header = new AvroValueReader(data, MAGIC.length, data.length, limits);
        Map<String, byte[]> meta = new HashMap<>();
        int entries = 0;
        for (long n = header.readCount(); n != 0; n = header.readCount()) {
            if (n > MAX_HEADER_ENTRIES - entries) {
                throw InputLimits.limitError(String.format("the header of the document has more than %d entries",
                    MAX_HEADER_ENTRIES));
            }
            entries += (int)n;
            for (long i = 0; i < n; ++i) {
                String key = header.readString();
                meta.put(key, header.readBytes());
            }
        }
        sync = header.readFixed(SYNC_SIZE);
        pos = header.getPosition();

        byte[] json = meta.get("avro.schema");
        if (json == null) {
            throw new IOException("The Avro data file has no schema");
        }
        try {
            // as Avro reads the schema of a file: names and defaults that are not valid do not prevent it
            schema = new Schema.Parser(NameValidator.NO_VALIDATION).setValidateDefaults(false)
                .parse(new String(json, StandardCharsets.UTF_8));
        } catch (AvroRuntimeException e) {
            throw new IOException("The schema of the Avro data file is not valid: " + e.getMessage(), e);
        }
        byte[] name = meta.get("avro.codec");
        codec = name == null ? "null" : new String(name, StandardCharsets.UTF_8);
        if (!codec.equals("null") && !codec.equals("deflate") && !codec.equals("bzip2")) {
            throw new IOException("The codec of the Avro data file is not supported; supported codecs: null, deflate, "
                + "bzip2");
        }
    }

    /** Returns the schema of the file */
    Schema getSchema() {
        return schema;
    }

    /**
     * Returns the next record, or null at the end of the file
     *
     * @throws IOException the data is not valid
     * @throws org.qore.jni.QoreException the file exceeds a limit
     */
    Hash next() throws IOException {
        while (remaining == 0) {
            if (values != null && !values.isEnd()) {
                throw new IOException("Block read partially, the data may be corrupt");
            }
            values = null;
            if (!readBlock()) {
                return null;
            }
        }
        int start = values.getPosition();
        Hash rv = values.readTopRecord(schema);
        --remaining;
        // the record is counted with its bytes or, if it has none, with its block
        charge(values.getItems() - Math.max(values.getPosition() - start, 1));
        return rv;
    }

    // reads the next block; returns false at the end of the file; as in Avro, a last block that is not complete is not
    // read and is no error
    private boolean readBlock() throws IOException {
        if (pos == data.length) {
            return false;
        }
        AvroValueReader in = new AvroValueReader(data, pos, data.length, limits);
        long count;
        long size;
        try {
            count = in.readLong();
            size = in.readLong();
        } catch (EOFException e) {
            return false;
        }
        if (size < 0 || size > Integer.MAX_VALUE) {
            throw new IOException("Block with an invalid size");
        }
        int start = in.getPosition();
        if (size > (long)data.length - start - SYNC_SIZE) {
            return false;
        }
        if (count < 0) {
            throw new IOException("Block with a negative number of records");
        }
        int end = start + (int)size;
        if (!Arrays.equals(data, end, end + SYNC_SIZE, sync, 0, SYNC_SIZE)) {
            throw new IOException("Invalid sync!");
        }
        pos = end + SYNC_SIZE;
        values = codec.equals("null")
            ? new AvroValueReader(data, start, end, limits)
            : expand(start, (int)size);
        // a record can take no bytes, so each counts as one byte at least
        charge(Math.max(count, values.getSize()));
        remaining = count;
        return true;
    }

    // expands a block; no more than one byte above the limit is expanded
    private AvroValueReader expand(int start, int size) throws IOException {
        byte[] buf = new byte[(int)Math.min(BUFFER_SIZE, limits.max_uncompressed_size - total + 1)];
        int len = 0;
        try (Source source = codec.equals("deflate") ? new DeflateSource(data, start, size)
                : new Bzip2Source(data, start, size)) {
            int n;
            while ((n = source.read(buf, len, buf.length - len)) >= 0) {
                len += n;
                checkTotal(len);
                if (len == buf.length) {
                    buf = Arrays.copyOf(buf, (int)Math.min(2L * len, limits.max_uncompressed_size - total + 1));
                }
            }
        }
        return new AvroValueReader(buf, 0, len, limits);
    }

    private void checkTotal(long n) {
        if (n > limits.max_uncompressed_size - total) {
            throw InputLimits.limitError(String.format("the blocks of the document expand to more than %d bytes, or "
                + "have more records or values (max_uncompressed_size)", limits.max_uncompressed_size));
        }
    }

    private void charge(long n) {
        if (n > 0) {
            checkTotal(n);
            total += n;
        }
    }

    // the expanded bytes of a block
    private interface Source extends AutoCloseable {
        // returns -1 at the end
        int read(byte[] buf, int off, int len) throws IOException;

        @Override
        void close() throws IOException;
    }

    private static final class DeflateSource implements Source {
        private final Inflater inflater = new Inflater(true);

        DeflateSource(byte[] data, int start, int size) {
            inflater.setInput(data, start, size);
        }

        @Override
        public int read(byte[] buf, int off, int len) throws IOException {
            try {
                int n = inflater.inflate(buf, off, len);
                if (n > 0) {
                    return n;
                }
            } catch (DataFormatException e) {
                throw new IOException("Block that is not valid deflate data", e);
            }
            // as Avro reads it: data that ends early gives a block that ends early, which its values show
            return -1;
        }

        @Override
        public void close() {
            inflater.end();
        }
    }

    private static final class Bzip2Source implements Source {
        private final BZip2CompressorInputStream in;

        Bzip2Source(byte[] data, int start, int size) throws IOException {
            in = new BZip2CompressorInputStream(new ByteArrayInputStream(data, start, size));
        }

        @Override
        public int read(byte[] buf, int off, int len) throws IOException {
            return in.read(buf, off, len);
        }

        @Override
        public void close() throws IOException {
            in.close();
        }
    }
}

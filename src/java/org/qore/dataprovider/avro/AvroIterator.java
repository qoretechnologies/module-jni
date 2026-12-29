/*  AvroIterator.java Copyright 2026 Qore Technologies, s.r.o.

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

import java.io.Closeable;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;

import org.qore.jni.Hash;
import org.qore.jni.InputLimits;
import org.qore.jni.QoreException;

/**
 * Iterator for reading Apache Avro data container files.
 * The schema is read from the Avro container file header, and the records are read one at a time within the limits.
 * Implements Closeable to ensure proper resource cleanup.
 */
public class AvroIterator extends qore.Qore.AbstractIterator implements Closeable {
    private AvroContainerReader reader;
    private Hash currentValue = null;
    private long count = 0;

    /**
     * Creates an AvroIterator from a Java InputStream with the largest limits.
     *
     * @param stream The input stream containing Avro data, which is closed
     * @throws Throwable if an error occurs reading or parsing Avro data
     */
    public AvroIterator(InputStream stream) throws Throwable {
        this(stream, new InputLimits());
    }

    /**
     * Creates an AvroIterator from a Java InputStream.
     * Reads all bytes from the stream first.
     *
     * @param stream The input stream containing Avro data, which is closed
     * @param limits The limits of the data
     * @throws Throwable if an error occurs reading or parsing Avro data
     */
    public AvroIterator(InputStream stream, InputLimits limits) throws Throwable {
        try {
            reader = new AvroContainerReader(limits.read(stream), limits);
        } finally {
            stream.close();
        }
    }

    /**
     * Creates an AvroIterator from a Qore InputStream with the largest limits.
     *
     * @param stream The Qore input stream containing Avro data
     * @throws Throwable if an error occurs reading or parsing Avro data
     */
    public AvroIterator(qore.Qore.InputStream stream) throws Throwable {
        this(new org.qore.jni.QoreInputStreamWrapper(stream));
    }

    /**
     * Creates an AvroIterator from a Qore InputStream.
     *
     * @param stream The Qore input stream containing Avro data
     * @param maxSize The most bytes read
     * @param maxUncompressedSize The most bytes that the blocks of the data may expand to
     * @param maxItems The most values of a record: its fields and the items of its arrays and maps, at each level
     * @throws Throwable if an error occurs reading or parsing Avro data
     */
    public AvroIterator(qore.Qore.InputStream stream, long maxSize, long maxUncompressedSize, long maxItems)
            throws Throwable {
        this(new org.qore.jni.QoreInputStreamWrapper(stream),
            new InputLimits(maxSize, maxUncompressedSize, maxItems));
    }

    /**
     * Creates an AvroIterator from a file path with the largest limits.
     *
     * @param path The path to the Avro container file
     * @throws Throwable if an error occurs reading or parsing Avro data
     */
    public AvroIterator(String path) throws Throwable {
        this(new FileInputStream(new File(path)));
    }

    /**
     * Creates an AvroIterator from raw byte data with the largest limits.
     *
     * @param data The Avro container file data as bytes
     * @throws Throwable if an error occurs reading or parsing Avro data
     */
    public AvroIterator(byte[] data) throws Throwable {
        reader = new AvroContainerReader(data, new InputLimits());
    }

    /**
     * Returns the Avro schema as a JSON string.
     *
     * @return the Avro schema JSON, or null if the reader is closed
     */
    public String getSchema() {
        if (reader == null) {
            return null;
        }
        return reader.getSchema().toString(true);
    }

    /**
     * Returns the number of records iterated so far.
     *
     * @return the count of iterated records
     */
    public long getCount() {
        return count;
    }

    @Override
    public boolean next() {
        currentValue = null;
        if (reader == null) {
            return false;
        }

        try {
            currentValue = reader.next();
        } catch (IOException e) {
            throw new RuntimeException("Error reading Avro record: " + e.getMessage(), e);
        }
        if (currentValue == null) {
            return false;
        }
        ++count;
        return true;
    }

    @Override
    public Hash getValue() throws QoreException {
        if (currentValue == null) {
            throw new QoreException("INVALID-ITERATOR", "iterator is not valid; next() must return true before " +
                "calling this method");
        }
        return currentValue;
    }

    @Override
    public boolean valid() {
        return currentValue != null;
    }

    /**
     * Closes the iterator and releases resources.
     */
    @Override
    public void close() throws IOException {
        reader = null;
        currentValue = null;
    }
}

/*  InputLimits.java Copyright 2026 Qore Technologies, s.r.o.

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

package org.qore.jni;

import java.io.IOException;
import java.io.InputStream;

import java.util.Arrays;

/**
 * The limits of a document read by a Java library that holds the document in memory
 *
 * The size of the input is checked while it is read, and the size that a compressed document expands to, and the number
 * of its XML tags and attributes, before the library reads it.  A document that exceeds a limit is refused with
 * {@code INPUT-LIMIT-ERROR}, whose description has the limit and no data of the document.
 */
public final class InputLimits {
    /** The error code of a document that exceeds a limit */
    public static final String LIMIT_ERROR = "INPUT-LIMIT-ERROR";
    /** The error code of a limit that is not valid */
    public static final String OPTION_ERROR = "INPUT-LIMIT-OPTION-ERROR";

    /** The hard maximum of the size of the input, in bytes */
    public static final long HARD_MAX_SIZE = 256L * 1024 * 1024;
    /** The hard maximum of the bytes that a document may expand to */
    public static final long HARD_MAX_UNCOMPRESSED_SIZE = 1024L * 1024 * 1024;
    /** The hard maximum of the number of XML tags and attributes */
    public static final long HARD_MAX_ITEMS = 20000000;
    /** The most entries of an archive */
    public static final int MAX_ARCHIVE_ENTRIES = 10000;

    // the size of a block read
    private static final int BLOCK = 64 * 1024;

    /** The largest input read, in bytes */
    public final long max_size;
    /** The most bytes that all parts of a document may expand to */
    public final long max_uncompressed_size;
    /** The most XML tags and attributes that all parts of a document may have */
    public final long max_items;

    /** Creates the limits with the hard maximums */
    public InputLimits() {
        this(HARD_MAX_SIZE, HARD_MAX_UNCOMPRESSED_SIZE, HARD_MAX_ITEMS);
    }

    /**
     * Creates the limits
     *
     * @param max_size the largest input read, in bytes
     * @param max_uncompressed_size the most bytes that all parts of a document may expand to
     * @param max_items the most XML tags and attributes that all parts of a document may have
     * @throws QoreException a limit is less than 1 or more than its hard maximum
     */
    public InputLimits(long max_size, long max_uncompressed_size, long max_items) {
        this.max_size = check("max_size", max_size, HARD_MAX_SIZE);
        this.max_uncompressed_size = check("max_uncompressed_size", max_uncompressed_size,
            HARD_MAX_UNCOMPRESSED_SIZE);
        this.max_items = check("max_items", max_items, HARD_MAX_ITEMS);
    }

    private static long check(String name, long value, long max) {
        if (value < 1 || value > max) {
            throw new QoreException(OPTION_ERROR, String.format("limit \"%s\" must be between 1 and %d; got %d", name,
                max, value));
        }
        return value;
    }

    /**
     * Returns the exception for a document that exceeds a limit
     *
     * @param desc the description of the limit exceeded, without any data of the document
     * @return the exception
     */
    public static QoreException limitError(String desc) {
        return new QoreException(LIMIT_ERROR, desc);
    }

    /**
     * Returns the data given if its size is within the limit
     *
     * @param data the input
     * @return the input
     * @throws QoreException the input is larger than the limit
     */
    public byte[] checkSize(byte[] data) {
        if (data.length > max_size) {
            throw sizeError();
        }
        return data;
    }

    /**
     * Reads a stream to its end; at most one block more than the limit is read
     *
     * @param in the stream, which is not closed
     * @return the bytes read
     * @throws IOException the stream cannot be read
     * @throws QoreException the stream has more bytes than the limit
     */
    public byte[] read(InputStream in) throws IOException {
        byte[] buf = new byte[BLOCK];
        int len = 0;
        while (true) {
            if (len == buf.length) {
                // the array is never larger than one byte more than the limit, with which more data is found
                buf = Arrays.copyOf(buf, (int)Math.min((long)buf.length * 2, Math.max(max_size + 1, buf.length + 1L)));
            }
            // a stream can make an array of the size asked for
            int n = in.read(buf, len, Math.min(BLOCK, buf.length - len));
            if (n < 0) {
                return len == buf.length ? buf : Arrays.copyOf(buf, len);
            }
            len += n;
            if (len > max_size) {
                throw sizeError();
            }
        }
    }

    private QoreException sizeError() {
        return limitError(String.format("the document is larger than %d bytes (max_size)", max_size));
    }
}

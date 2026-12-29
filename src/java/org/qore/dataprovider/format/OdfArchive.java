/*  OdfArchive.java Copyright 2026 Qore Technologies, s.r.o.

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

package org.qore.dataprovider.format;

import java.io.Closeable;
import java.io.FilterInputStream;
import java.io.IOException;
import java.io.InputStream;

import java.util.Enumeration;
import java.util.HashMap;
import java.util.Map;

import org.apache.commons.compress.archivers.zip.ZipArchiveEntry;
import org.apache.commons.compress.archivers.zip.ZipFile;
import org.apache.commons.compress.utils.SeekableInMemoryByteChannel;

import org.qore.jni.InputLimits;
import org.qore.jni.QoreException;

/**
 * An OpenDocument package that is read under the limits of its document
 *
 * The package is held in memory as it was given.  Its parts are expanded while they are read, and never kept.  All
 * parts, those of embedded documents, and all values made from them are paid for here before they are made: XML tags,
 * their attributes and namespaces, the cells of a table with their repetitions, characters and the levels of nesting.
 */
public final class OdfArchive implements Closeable {
    /** The error code of a document that is not valid */
    public static final String FORMAT_ERROR = "ODF-FORMAT-ERROR";

    /** The most levels of XML elements, counted on through the embedded documents */
    public static final int MAX_DEPTH = 512;
    /** The most levels of documents embedded in documents */
    public static final int MAX_EMBEDDED_DEPTH = 10;

    /** The exception for a document that is not valid */
    static final class FormatException extends QoreException {
        private static final long serialVersionUID = 1L;

        FormatException(String desc) {
            super(FORMAT_ERROR, desc);
        }
    }

    private final InputLimits limits;
    private final ZipFile zip;
    private final Map<String, ZipArchiveEntry> entries = new HashMap<String, ZipArchiveEntry>();

    // the bytes that the parts read so far expanded to
    private long bytes = 0;
    // the characters of the values made so far
    private long characters = 0;
    // the XML tags, attributes and namespaces read, and the cells and rows made so far
    private long items = 0;
    private int depth = 0;

    /**
     * Opens a package
     *
     * @param in the stream with the package, which is not closed
     * @param limits the limits
     * @throws IOException the stream cannot be read
     * @throws QoreException the package is not valid or exceeds a limit
     */
    public OdfArchive(InputStream in, InputLimits limits) throws IOException {
        this.limits = limits;
        byte[] data = limits.read(in);
        checkEntryCount(data);
        try {
            zip = ZipFile.builder().setSeekableByteChannel(new SeekableInMemoryByteChannel(data))
                .setUseUnicodeExtraFields(false).get();
        } catch (IOException | RuntimeException e) {
            throw formatError("the document is not an OpenDocument package: " + e.getMessage());
        }
        Enumeration<ZipArchiveEntry> e = zip.getEntries();
        while (e.hasMoreElements()) {
            ZipArchiveEntry entry = e.nextElement();
            entries.put(entry.getName(), entry);
        }
    }

    // the archive reader makes an object for each entry of the directory; each of them starts with these four bytes
    private static void checkEntryCount(byte[] data) {
        int count = 0;
        for (int i = 0, e = data.length - 3; i < e; ++i) {
            if (data[i] == 'P' && data[i + 1] == 'K' && data[i + 2] == 1 && data[i + 3] == 2
                    && ++count > InputLimits.MAX_ARCHIVE_ENTRIES) {
                throw InputLimits.limitError(String.format("the document has more than %d archive entries",
                    InputLimits.MAX_ARCHIVE_ENTRIES));
            }
        }
    }

    /**
     * Returns the exception for a document that is not valid
     *
     * @param desc the description
     * @return the exception
     */
    public static QoreException formatError(String desc) {
        return new FormatException(desc);
    }

    /**
     * Opens an XML part
     *
     * @param name the name of its entry
     * @return the part; null if there is no such entry
     * @throws QoreException the part cannot be read
     */
    public OdfPart open(String name) {
        ZipArchiveEntry entry = entries.get(name);
        if (entry == null) {
            return null;
        }
        // these are the methods of OpenDocument; the memory that others take is given by the entry
        if (entry.getMethod() != ZipArchiveEntry.STORED && entry.getMethod() != ZipArchiveEntry.DEFLATED) {
            throw formatError(String.format("part \"%s\" has the unsupported compression method %d", name,
                entry.getMethod()));
        }
        try {
            return new OdfPart(this, name, new CountingStream(zip.getInputStream(entry)));
        } catch (IOException e) {
            throw formatError(String.format("part \"%s\" cannot be read: %s", name, e.getMessage()));
        }
    }

    /**
     * Opens the content of the document and moves to the element with it
     *
     * @param type the local name of the element: "text" or "presentation"
     * @return the part at the start of the element
     * @throws QoreException the document is not valid or has another type
     */
    public OdfPart openContent(String type) {
        OdfPart part = open("content.xml");
        if (part == null) {
            throw formatError("the document has no part \"content.xml\"; it is not an OpenDocument package");
        }
        try {
            if (part.findBody() && part.is(OdfPart.OFFICE, type)) {
                return part;
            }
            throw formatError(String.format("the document has no element \"office:%s\"; it is another kind of document",
                type));
        } catch (Throwable t) {
            part.close();
            throw t;
        }
    }

    /**
     * Pays for tags, attributes, namespaces, rows and cells
     *
     * @param n the number, at least 0
     */
    void payItems(long n) {
        if (n > limits.max_items - items) {
            throw InputLimits.limitError(String.format("the document has more than %d XML tags and attributes and "
                + "cells with their repetitions (max_items)", limits.max_items));
        }
        items += n;
    }

    /**
     * Pays for the characters of values
     *
     * @param n the number, at least 0
     */
    void payCharacters(long n) {
        if (n > limits.max_uncompressed_size - characters) {
            throw InputLimits.limitError(String.format("the text of the document with its repetitions has more than %d "
                + "characters (max_uncompressed_size)", limits.max_uncompressed_size));
        }
        characters += n;
    }

    private void payBytes(long n) {
        if (n > limits.max_uncompressed_size - bytes) {
            throw InputLimits.limitError(String.format("the parts of the document expand to more than %d bytes "
                + "(max_uncompressed_size)", limits.max_uncompressed_size));
        }
        bytes += n;
    }

    /** Pays for a level of nesting */
    void enter() {
        if (depth == MAX_DEPTH) {
            throw InputLimits.limitError(String.format("the document has more than %d levels of XML elements",
                MAX_DEPTH));
        }
        ++depth;
    }

    /**
     * Gives back levels of nesting
     *
     * @param n the number of levels
     */
    void leave(int n) {
        depth -= n;
    }

    /**
     * Returns the product of two numbers that are at least 0, or the largest number if it is larger
     *
     * @param a the first number
     * @param b the second number
     * @return the product
     */
    static long multiply(long a, long b) {
        return b != 0 && a > Long.MAX_VALUE / b ? Long.MAX_VALUE : a * b;
    }

    @Override
    public void close() throws IOException {
        zip.close();
    }

    // counts the bytes that the parts expand to
    private final class CountingStream extends FilterInputStream {
        CountingStream(InputStream in) {
            super(in);
        }

        @Override
        public int read() throws IOException {
            int c = super.read();
            if (c >= 0) {
                payBytes(1);
            }
            return c;
        }

        @Override
        public int read(byte[] b, int off, int len) throws IOException {
            int n = super.read(b, off, len);
            if (n > 0) {
                payBytes(n);
            }
            return n;
        }

        @Override
        public long skip(long n) throws IOException {
            long rv = super.skip(n);
            if (rv > 0) {
                payBytes(rv);
            }
            return rv;
        }

        @Override
        public boolean markSupported() {
            return false;
        }
    }
}

/*  InMemoryZip.java Copyright 2026 Qore Technologies, s.r.o.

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

package org.qore.dataprovider.spreadsheet;

import java.io.FilterInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Enumeration;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

import org.apache.commons.compress.archivers.zip.ZipArchiveEntry;
import org.apache.commons.compress.archivers.zip.ZipFile;
import org.apache.commons.compress.utils.InputStreamStatistics;
import org.apache.commons.compress.utils.SeekableInMemoryByteChannel;
import org.apache.poi.openxml4j.util.ZipEntrySource;

/**
 * A ZIP archive (an .xlsx or .ods workbook) read from memory
 *
 * The archive is read through its central directory from the bytes given, and each entry is inflated only when it is
 * read, so no entry is held in memory unless its reader keeps it; nothing is written to a file.  Each entry read is
 * checked against the limit of the bytes one part may expand to, and all entries read together against four times
 * that limit, so that a compressed archive that expands to more ("zip bomb") is refused with
 * {@code SPREADSHEET-LIMIT-ERROR} while it is read.  An entry that has expanded to more than
 * {@link SpreadsheetLimits#INFLATE_RATIO_GRACE} bytes is also refused when it has expanded more than
 * 1 / {@link SpreadsheetLimits#MIN_INFLATE_RATIO} times, and an archive with more than
 * {@link SpreadsheetLimits#MAX_ARCHIVE_ENTRIES} entries is refused when it is opened.
 */
final class InMemoryZip implements ZipEntrySource {
    // the archive
    private final ZipFile zip;
    // the entries in archive order, and by name
    private final List<ZipArchiveEntry> entries;
    private final Map<String, ZipArchiveEntry> by_name;
    // the most bytes that one entry may expand to
    private final long max_entry;
    // the most bytes that all entries read may expand to
    private final long max_total;
    // the bytes inflated so far by all entries read
    private long total;
    // true once closed
    private boolean closed;

    /**
     * Opens the archive in the given bytes
     *
     * @param data the archive
     * @param limits the limits
     * @param what the kind of workbook, for error messages
     * @throws IOException the data is not a valid ZIP archive
     */
    InMemoryZip(byte[] data, SpreadsheetLimits limits, String what) throws IOException {
        max_entry = limits.max_uncompressed_size;
        max_total = limits.max_uncompressed_size > Long.MAX_VALUE / 4
            ? Long.MAX_VALUE : limits.max_uncompressed_size * 4;
        zip = ZipFile.builder().setSeekableByteChannel(new SeekableInMemoryByteChannel(data)).get();
        boolean ok = false;
        try {
            entries = new ArrayList<ZipArchiveEntry>();
            by_name = new HashMap<String, ZipArchiveEntry>();
            Enumeration<ZipArchiveEntry> e = zip.getEntries();
            while (e.hasMoreElements()) {
                ZipArchiveEntry entry = e.nextElement();
                if (entries.size() == SpreadsheetLimits.MAX_ARCHIVE_ENTRIES) {
                    throw SpreadsheetLimits.limitError(String.format("the %s has more than %d archive entries",
                        what, SpreadsheetLimits.MAX_ARCHIVE_ENTRIES));
                }
                entries.add(entry);
                by_name.put(entry.getName(), entry);
            }
            ok = true;
        } finally {
            if (!ok) {
                zip.close();
            }
        }
    }

    /** Returns the entry with the given name, or null if there is none */
    @Override
    public ZipArchiveEntry getEntry(String path) {
        return by_name.get(path);
    }

    @Override
    public Enumeration<? extends ZipArchiveEntry> getEntries() {
        return Collections.enumeration(entries);
    }

    /** Returns a stream that inflates the entry as it is read, and that checks the limits */
    @Override
    public InputStream getInputStream(ZipArchiveEntry entry) throws IOException {
        if (closed) {
            throw new IOException("the archive is closed");
        }
        InputStream in = zip.getInputStream(entry);
        if (!(in instanceof InputStreamStatistics)) {
            // every compression method that the archive library reads counts its bytes; a stream that does not
            // cannot be checked for its compression ratio, so it is not read
            in.close();
            throw new IOException("workbook part \"" + entry.getName() + "\" uses an unsupported compression method");
        }
        return new LimitedInputStream(in, (InputStreamStatistics)in, entry.getName());
    }

    /** Returns a stream that inflates the named entry, or null if there is no such entry */
    InputStream getInputStream(String name) throws IOException {
        ZipArchiveEntry entry = by_name.get(name);
        return entry == null ? null : getInputStream(entry);
    }

    /**
     * Reads the named entry, which must be small, to a string
     *
     * @param name the entry
     * @param max the most bytes read; more is not read
     * @return the bytes read as UTF-8, or null if there is no such entry
     */
    String readSmallEntry(String name, int max) throws IOException {
        try (InputStream in = getInputStream(name)) {
            if (in == null) {
                return null;
            }
            byte[] buf = new byte[max];
            int len = 0;
            int n;
            while (len < max && (n = in.read(buf, len, max - len)) > 0) {
                len += n;
            }
            return new String(buf, 0, len, java.nio.charset.StandardCharsets.UTF_8);
        }
    }

    @Override
    public void close() throws IOException {
        if (!closed) {
            closed = true;
            zip.close();
        }
    }

    @Override
    public boolean isClosed() {
        return closed;
    }

    // counts the bytes inflated by the stream of an entry
    private synchronized void count(String name, long n) throws IOException {
        total += n;
        if (total > max_total) {
            throw SpreadsheetLimits.limitError(String.format("the parts of the workbook read expand to more than %d "
                + "bytes in total (max_uncompressed_size %d); the workbook is too large or is not a valid workbook",
                max_total, max_entry));
        }
    }

    // a stream of an entry that refuses to expand beyond the limits
    private final class LimitedInputStream extends FilterInputStream {
        private final InputStreamStatistics stats;
        private final String name;
        private long read;

        LimitedInputStream(InputStream in, InputStreamStatistics stats, String name) {
            super(in);
            this.stats = stats;
            this.name = name;
        }

        private void add(long n) throws IOException {
            if (n <= 0) {
                return;
            }
            read += n;
            if (read > max_entry) {
                throw SpreadsheetLimits.limitError(String.format("workbook part \"%s\" expands to more than %d bytes "
                    + "(max_uncompressed_size); the workbook is too large or is not a valid workbook", name,
                    max_entry));
            }
            count(name, n);
            if (read > SpreadsheetLimits.INFLATE_RATIO_GRACE) {
                long compressed = stats.getCompressedCount();
                long uncompressed = stats.getUncompressedCount();
                if (uncompressed > 0 && (double)compressed / uncompressed < SpreadsheetLimits.MIN_INFLATE_RATIO) {
                    throw SpreadsheetLimits.limitError(String.format("workbook part \"%s\" expands more than %d "
                        + "times (%d compressed bytes to %d); the workbook is not a valid workbook", name,
                        Math.round(1 / SpreadsheetLimits.MIN_INFLATE_RATIO), compressed, uncompressed));
                }
            }
        }

        @Override
        public int read() throws IOException {
            int c = super.read();
            if (c >= 0) {
                add(1);
            }
            return c;
        }

        @Override
        public int read(byte[] b, int off, int len) throws IOException {
            int n = super.read(b, off, len);
            add(n);
            return n;
        }

        @Override
        public long skip(long n) throws IOException {
            long rv = super.skip(n);
            add(rv);
            return rv;
        }

        @Override
        public boolean markSupported() {
            return false;
        }
    }
}

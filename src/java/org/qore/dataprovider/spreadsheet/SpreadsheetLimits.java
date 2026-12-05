/*  SpreadsheetLimits.java Copyright 2026 Qore Technologies, s.r.o.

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

import org.qore.jni.QoreException;

/**
 * The limits that bound the memory and work of reading or writing one workbook
 *
 * Every limit is checked while the workbook is read or written, and a workbook that exceeds one is refused with
 * {@code SPREADSHEET-LIMIT-ERROR} before more memory is used, never with an out-of-memory error.
 */
public final class SpreadsheetLimits {
    /** The error code of a workbook that exceeds a limit */
    public static final String LIMIT_ERROR = "SPREADSHEET-LIMIT-ERROR";

    /** The most rows that an Excel worksheet can hold */
    public static final long EXCEL_MAX_ROWS = 1048576;
    /** The most columns that an Excel worksheet can hold */
    public static final int EXCEL_MAX_COLUMNS = 16384;
    /** The most rows that an Excel 97-2003 (.xls) worksheet can hold */
    public static final long XLS_MAX_ROWS = 65536;
    /** The most columns that an Excel 97-2003 (.xls) worksheet can hold */
    public static final int XLS_MAX_COLUMNS = 256;
    /** The most archive entries that a workbook may have */
    public static final int MAX_ARCHIVE_ENTRIES = 10000;
    /**
     * The smallest ratio of the compressed to the uncompressed bytes of an archive entry read, once it has expanded
     * to more than {@link #INFLATE_RATIO_GRACE} bytes: a part that expands more than 100 times is refused; the same
     * as Apache POI's default ({@code ZipSecureFile}), which the Excel module's workbooks are opened with
     */
    public static final double MIN_INFLATE_RATIO = 0.01;
    /** The bytes that an archive entry may expand to before its compression ratio is checked */
    public static final long INFLATE_RATIO_GRACE = 100 * 1024;

    // the largest workbook read or written, in bytes
    final long max_size;
    // the most bytes that the parts of a workbook may expand to when they are read
    final long max_uncompressed_size;
    // the most data rows read from or written to one worksheet
    final long max_rows;
    // the most columns of a row
    final int max_columns;

    /**
     * Creates the limits
     *
     * @param max_size the largest workbook read or written, in bytes
     * @param max_uncompressed_size the most bytes that the compressed parts of a workbook may expand to when it is
     * read; each part is checked against it, and all parts read together against four times the value
     * @param max_rows the most data rows read from or written to one worksheet
     * @param max_columns the most columns of a row
     */
    public SpreadsheetLimits(long max_size, long max_uncompressed_size, long max_rows, int max_columns) {
        if (max_size < 1 || max_uncompressed_size < 1 || max_rows < 1 || max_columns < 1) {
            throw new QoreException("SPREADSHEET-OPTION-ERROR", String.format("every spreadsheet limit must be "
                + "positive; got max_size %d, max_uncompressed_size %d, max_rows %d, max_columns %d", max_size,
                max_uncompressed_size, max_rows, max_columns));
        }
        this.max_size = max_size;
        this.max_uncompressed_size = max_uncompressed_size;
        this.max_rows = max_rows;
        this.max_columns = max_columns;
    }

    /** Returns the largest workbook read or written, in bytes */
    public long getMaxSize() {
        return max_size;
    }

    /** Returns the most bytes that one part of a workbook may expand to when it is read */
    public long getMaxUncompressedSize() {
        return max_uncompressed_size;
    }

    /** Returns the most data rows read from or written to one worksheet */
    public long getMaxRows() {
        return max_rows;
    }

    /** Returns the most columns of a row */
    public int getMaxColumns() {
        return max_columns;
    }

    /**
     * Returns the exception for a workbook that exceeds a limit
     *
     * @param desc the description of the limit exceeded
     * @return the exception
     */
    static QoreException limitError(String desc) {
        return new QoreException(LIMIT_ERROR, desc);
    }
}

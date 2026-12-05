/*  SheetSink.java Copyright 2026 Qore Technologies, s.r.o.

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

import java.io.Closeable;
import java.time.LocalDateTime;

import org.qore.dataprovider.format.SpreadsheetFormatCode;

/**
 * Writes the worksheets of a workbook of one format to memory
 *
 * The values of a row are {@code null} (an empty cell), {@code String}, {@code Long}, {@code Double},
 * {@code Boolean} or {@code LocalDateTime}; the writer has converted every other value.
 */
abstract class SheetSink implements Closeable {
    // the limits
    protected final SpreadsheetLimits limits;

    protected SheetSink(SpreadsheetLimits limits) {
        this.limits = limits;
    }

    /** Returns the most rows of a worksheet in the format, the header row included */
    abstract long maxRows();

    /** Returns the most columns of a worksheet in the format */
    abstract int maxColumns();

    /**
     * Starts a worksheet
     *
     * @param name the worksheet name
     * @param columns the number of columns of the worksheet
     * @param codes the display format code of each column, or null for none; a column's code is used for the
     * values that it shows (see {@link #shows(SpreadsheetFormatCode, Object)})
     */
    abstract void startSheet(String name, int columns, SpreadsheetFormatCode[] codes) throws Exception;

    /**
     * Returns true if a format code shows a value of a cell: a number for a number or percent code, a date for a date
     * code, and a string for a text code; another value is written without the format
     */
    static boolean shows(SpreadsheetFormatCode code, Object v) {
        if (code == null || v == null) {
            return false;
        }
        switch (code.getKind()) {
            case NUMBER:
            case PERCENT:
                return v instanceof Long || v instanceof Double;
            case DATE:
                return v instanceof LocalDateTime;
            default:
                return v instanceof String;
        }
    }

    /** Returns the format code of a column, or null if it has none */
    static SpreadsheetFormatCode code(SpreadsheetFormatCode[] codes, int col) {
        return codes == null || col >= codes.length ? null : codes[col];
    }

    /** Writes a row of the current worksheet */
    abstract void writeRow(Object[] values) throws Exception;

    /** Ends the workbook and returns it */
    abstract byte[] finish() throws Exception;

    /** Returns a date as an ISO 8601 date and time with seconds, and a fraction if it has one */
    static String isoDateTime(LocalDateTime d) {
        String s = String.format(java.util.Locale.ROOT, "%04d-%02d-%02dT%02d:%02d:%02d", d.getYear(),
            d.getMonthValue(), d.getDayOfMonth(), d.getHour(), d.getMinute(), d.getSecond());
        int nanos = d.getNano();
        if (nanos == 0) {
            return s;
        }
        String f = String.format(java.util.Locale.ROOT, "%09d", nanos);
        int end = f.length();
        while (f.charAt(end - 1) == '0') {
            --end;
        }
        return s + "." + f.substring(0, end);
    }

    /** Returns the text of a date as the workbook shows it */
    static String dateText(LocalDateTime d) {
        return isoDateTime(d).replace('T', ' ');
    }
}

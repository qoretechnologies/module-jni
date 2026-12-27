/*  OdsSheetFill.java Copyright 2026 Qore Technologies, s.r.o.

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

/**
 * Shared rule for recognizing trailing sheet-filling empty row runs in OpenDocument (.ods) worksheets.
 *
 * Compiled into both {@code qore-dataprovider-spreadsheet.jar} and {@code qore-dataprovider-ods.jar} so
 * {@code SpreadsheetReadDataProvider} and {@code OdsReadDataProvider} share a single implementation.
 */
public final class OdsSheetFill {
    /** Minimum repeat count of the first empty row element that can start a trailing sheet-filling block. */
    public static final long MIN_REPEAT = 1024L;
    /** Legacy Calc (&lt;= 2.x) worksheet row boundary. */
    public static final long CALC_LEGACY_MAX_ROWS = 32768L;
    /** Calc 3.0 / Excel .xls worksheet row boundary. */
    public static final long CALC_OLD_MAX_ROWS = 65536L;
    /** Modern Calc / Excel .xlsx worksheet row boundary. */
    public static final long CALC_MAX_ROWS = 1048576L;

    private OdsSheetFill() {
    }

    /**
     * Returns true if a contiguous block of empty rows at the end of a table, starting with an empty row element
     * having at least {@link #MIN_REPEAT} repetitions, reaches a standard sheet boundary (32768, 65536, or 1048576)
     * or extends past 1048576.
     *
     * Uses overflow-safe {@code long} arithmetic.
     */
    public static boolean isTrailingSheetFill(long start_1based, long total_count) {
        if (total_count < MIN_REPEAT) {
            return false;
        }
        if (start_1based > CALC_MAX_ROWS) {
            return true;
        }
        long to_max = CALC_MAX_ROWS - start_1based + 1L;
        if (total_count >= to_max) {
            return true;
        }
        long last = start_1based + total_count - 1L;
        return last == CALC_LEGACY_MAX_ROWS || last == CALC_OLD_MAX_ROWS;
    }

    /**
     * Overflow-safe saturating addition of two non-negative row counts.
     */
    public static long addSaturating(long a, long b) {
        return b > Long.MAX_VALUE - a ? Long.MAX_VALUE : a + b;
    }
}

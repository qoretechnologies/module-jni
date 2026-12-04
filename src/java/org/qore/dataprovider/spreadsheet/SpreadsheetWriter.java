/*  SpreadsheetWriter.java Copyright 2026 Qore Technologies, s.r.o.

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
import java.math.BigDecimal;
import java.math.BigInteger;
import java.time.LocalDate;
import java.time.LocalDateTime;
import java.time.OffsetDateTime;
import java.time.ZonedDateTime;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

import org.qore.dataprovider.format.SpreadsheetSheetName;
import org.qore.jni.QoreException;

/**
 * Writes an Excel (.xlsx, .xls) or OpenDocument (.ods) workbook to memory and returns it as bytes
 *
 * No file is created or opened and no network connection is made, also not by Apache POI, whose temporary files are
 * refused while a workbook is written.  The workbook is refused with {@code SPREADSHEET-LIMIT-ERROR} as soon as it
 * would be larger than {@code max_size}, or a worksheet would have more data rows than {@code max_rows} or more
 * columns than {@code max_columns} or the format holds.
 *
 * Usage: create the writer, then for each worksheet {@link #addSheet(String, String[], boolean)} and
 * {@link #writeRows(Object[])}, then {@link #finish()}; close it when done.
 */
public class SpreadsheetWriter implements Closeable {
    private final String format;
    private final SpreadsheetLimits limits;
    private final SheetSink sink;
    // the keys of the worksheet names, which two worksheets cannot share
    private final Set<String> names = new HashSet<String>();
    // the worksheet being written: its name, its headers, and its data rows written
    private String sheet_name;
    private String[] headers;
    private long sheet_rows;
    // the rows of the worksheet, the header row included
    private long sheet_all_rows;
    // the data rows written to all worksheets
    private long rows;
    private boolean finished;

    /**
     * Creates the writer
     *
     * @param format {@code "xlsx"}, {@code "xls"} or {@code "ods"}
     * @param limits the limits
     */
    public SpreadsheetWriter(String format, SpreadsheetLimits limits) {
        SpreadsheetReader.checkFormat(format);
        this.format = format;
        this.limits = limits;
        sink = Poi.call(() -> {
            switch (format) {
                case "xlsx":
                    return new XlsxSink(limits);
                case "xls":
                    return new XlsSink(limits);
                default:
                    return new OdsSink(limits);
            }
        }, "SPREADSHEET-WRITE-ERROR", "the " + SpreadsheetReader.describe(format) + " cannot be created");
    }

    /**
     * Returns why a worksheet name cannot be used in a workbook of the given format, or null if it can
     *
     * @param name the worksheet name
     * @param format {@code "xlsx"}, {@code "xls"} or {@code "ods"}
     */
    public static String sheetNameIssue(String name, String format) {
        return SpreadsheetSheetName.issue(name, !"ods".equals(format));
    }

    /** Returns the format of the workbook */
    public String getFormat() {
        return format;
    }

    /**
     * Starts a worksheet
     *
     * @param name the worksheet name
     * @param headers the column names, in the order of the values of each row
     * @param write_headers true to write the column names as the first row
     *
     * @throws QoreException {@code SPREADSHEET-WRITE-ERROR} the name is not valid in the format or is the name of
     * another worksheet, or there are no headers; {@code SPREADSHEET-LIMIT-ERROR} there are more columns than the
     * limit
     */
    public void addSheet(String name, String[] headers, boolean write_headers) {
        checkOpen();
        String issue = sheetNameIssue(name, format);
        if (issue != null) {
            throw new QoreException("SPREADSHEET-WRITE-ERROR", String.format("invalid worksheet name \"%s\": %s",
                name, issue));
        }
        String key = SpreadsheetSheetName.key(name);
        if (names.contains(key)) {
            throw new QoreException("SPREADSHEET-WRITE-ERROR", String.format("the workbook already has a worksheet "
                + "named \"%s\"; worksheet names differing only in case are the same name", name));
        }
        if (headers == null || headers.length == 0) {
            throw new QoreException("SPREADSHEET-WRITE-ERROR", String.format("worksheet \"%s\" has no columns",
                name));
        }
        int max_cols = Math.min(limits.max_columns, sink.maxColumns());
        if (headers.length > max_cols) {
            throw SpreadsheetLimits.limitError(String.format("worksheet \"%s\" has %d columns; a %s can have at most "
                + "%d (max_columns %d)", name, headers.length, SpreadsheetReader.describe(format), sink.maxColumns(),
                limits.max_columns));
        }
        names.add(key);
        Poi.call(() -> {
            sink.startSheet(name, headers.length);
            return null;
        }, "SPREADSHEET-WRITE-ERROR", "worksheet \"" + name + "\" cannot be created");
        sheet_name = name;
        this.headers = headers.clone();
        sheet_rows = 0;
        sheet_all_rows = 0;
        if (write_headers) {
            Object[] row = new Object[headers.length];
            for (int i = 0; i < headers.length; ++i) {
                row[i] = headers[i];
            }
            writeRowIntern(row);
        }
    }

    /**
     * Writes rows to the current worksheet
     *
     * @param rows each row is a list of values in the order of the headers of the worksheet: {@code null}, a string,
     * an integer, a floating-point or arbitrary-precision number, a boolean or a date (written as the date and time
     * in its own time zone, as a workbook's dates have none)
     *
     * @throws QoreException {@code SPREADSHEET-WRITE-ERROR} a value cannot be written;
     * {@code SPREADSHEET-LIMIT-ERROR} a limit is exceeded
     */
    public void writeRows(Object[] rows) {
        checkOpen();
        if (sheet_name == null) {
            throw new QoreException("SPREADSHEET-WRITE-ERROR", "no worksheet has been started");
        }
        if (rows == null) {
            return;
        }
        for (Object r : rows) {
            Object[] in;
            if (r instanceof Object[]) {
                in = (Object[])r;
            } else if (r instanceof List) {
                in = ((List<?>)r).toArray();
            } else {
                throw new QoreException("SPREADSHEET-WRITE-ERROR", String.format("worksheet \"%s\" row %d is not a "
                    + "list of values", sheet_name, sheet_rows + 1));
            }
            if (in.length > headers.length) {
                throw new QoreException("SPREADSHEET-WRITE-ERROR", String.format("worksheet \"%s\" row %d has %d "
                    + "values, but the worksheet has %d columns", sheet_name, sheet_rows + 1, in.length,
                    headers.length));
            }
            if (sheet_rows == limits.max_rows) {
                throw SpreadsheetLimits.limitError(String.format("worksheet \"%s\" would have more than %d data rows "
                    + "(max_rows)", sheet_name, limits.max_rows));
            }
            Object[] row = new Object[in.length];
            for (int i = 0; i < in.length; ++i) {
                row[i] = convert(in[i], i);
            }
            writeRowIntern(row);
            ++sheet_rows;
            ++this.rows;
        }
    }

    // writes a row, checking the rows that the format can hold
    private void writeRowIntern(Object[] row) {
        if (sheet_all_rows == sink.maxRows()) {
            throw SpreadsheetLimits.limitError(String.format("worksheet \"%s\" would have more than %d rows, which "
                + "is the most that a %s worksheet can hold", sheet_name, sink.maxRows(),
                SpreadsheetReader.describe(format)));
        }
        Poi.call(() -> {
            sink.writeRow(row);
            return null;
        }, "SPREADSHEET-WRITE-ERROR", "worksheet \"" + sheet_name + "\" row " + (sheet_rows + 1)
            + " cannot be written");
        ++sheet_all_rows;
    }

    // converts a value to a value of a cell
    private Object convert(Object v, int col) {
        if (v == null || v instanceof String || v instanceof Boolean) {
            return v;
        }
        if (v instanceof Long || v instanceof Integer || v instanceof Short || v instanceof Byte) {
            return ((Number)v).longValue();
        }
        if (v instanceof Double || v instanceof Float || v instanceof BigDecimal || v instanceof BigInteger) {
            double d = ((Number)v).doubleValue();
            if (Double.isNaN(d) || Double.isInfinite(d)) {
                throw valueError(col, "the number " + v + ", which a spreadsheet cannot hold");
            }
            return d;
        }
        if (v instanceof ZonedDateTime) {
            return ((ZonedDateTime)v).toLocalDateTime();
        }
        if (v instanceof OffsetDateTime) {
            return ((OffsetDateTime)v).toLocalDateTime();
        }
        if (v instanceof LocalDateTime) {
            return v;
        }
        if (v instanceof LocalDate) {
            return ((LocalDate)v).atStartOfDay();
        }
        throw valueError(col, "a value of type " + describeType(v) + ", which is not a string, number, boolean "
            + "or absolute date");
    }

    private static String describeType(Object v) {
        if (v instanceof byte[]) {
            return "binary";
        }
        if (v instanceof java.util.Map) {
            return "hash";
        }
        if (v instanceof Object[] || v instanceof List) {
            return "list";
        }
        return v.getClass().getSimpleName();
    }

    private QoreException valueError(int col, String what) {
        return new QoreException("SPREADSHEET-WRITE-ERROR", String.format("worksheet \"%s\" row %d column \"%s\" "
            + "has %s", sheet_name, sheet_rows + 1, headers[col], what));
    }

    /** Returns the data rows written to all worksheets */
    public long getRowCount() {
        return rows;
    }

    /**
     * Ends the workbook and returns it
     *
     * @throws QoreException {@code SPREADSHEET-WRITE-ERROR} no worksheet was added;
     * {@code SPREADSHEET-LIMIT-ERROR} the workbook is larger than {@code max_size}
     */
    public byte[] finish() {
        checkOpen();
        if (names.isEmpty()) {
            throw new QoreException("SPREADSHEET-WRITE-ERROR", "the workbook has no worksheet");
        }
        finished = true;
        return Poi.call(() -> sink.finish(), "SPREADSHEET-WRITE-ERROR", "the " + SpreadsheetReader.describe(format)
            + " cannot be written");
    }

    private void checkOpen() {
        if (finished) {
            throw new QoreException("SPREADSHEET-WRITE-ERROR", "the workbook has already been written");
        }
    }

    @Override
    public void close() {
        try {
            sink.close();
        } catch (Exception e) {
            // the workbook is in memory: closing it releases memory only
        }
    }
}

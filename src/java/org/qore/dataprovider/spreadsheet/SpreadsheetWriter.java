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
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

import org.qore.dataprovider.format.SpreadsheetFormatCode;
import org.qore.dataprovider.format.SpreadsheetSheetName;
import org.qore.jni.Hash;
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
    // the keys of the worksheet names, which two worksheets cannot share, and the names in workbook order
    private final Set<String> names = new HashSet<String>();
    private final List<String> sheet_names = new java.util.ArrayList<String>();
    // the worksheet being written: its name, its headers, and its data rows written
    private String sheet_name;
    private String[] headers;
    // the options of the next worksheet: the header text and the format code of columns by name, and the 1-based
    // header row
    private Map<String, String> column_headers;
    private Map<String, SpreadsheetFormatCode> column_formats;
    private long header_row = 1;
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
     * Sets the header text of columns by name, for columns whose header is not their name, for the next worksheet
     *
     * @throws QoreException {@code SPREADSHEET-OPTION-ERROR} a header text is not a string
     */
    public void setColumnHeaders(Hash headers) {
        Map<String, String> m = new HashMap<String, String>();
        if (headers != null) {
            for (Map.Entry<String, Object> e : headers.entrySet()) {
                if (!(e.getValue() instanceof String)) {
                    throw new QoreException("SPREADSHEET-OPTION-ERROR", String.format("the header of column \"%s\" "
                        + "in \"column_headers\" is not a string", e.getKey()));
                }
                m.put(e.getKey(), (String)e.getValue());
            }
        }
        column_headers = m;
    }

    /**
     * Sets the display format code of columns by name for the next worksheet (see {@link SpreadsheetFormatCode})
     *
     * @throws QoreException {@code SPREADSHEET-OPTION-ERROR} a format code is not valid
     */
    public void setColumnFormats(Hash formats) {
        Map<String, SpreadsheetFormatCode> m = new HashMap<String, SpreadsheetFormatCode>();
        if (formats != null) {
            for (Map.Entry<String, Object> e : formats.entrySet()) {
                String code = e.getValue() == null ? null : e.getValue().toString();
                String issue = code == null ? "no format code" : SpreadsheetFormatCode.issue(code);
                if (issue != null) {
                    throw new QoreException("SPREADSHEET-OPTION-ERROR", String.format("column \"%s\": %s",
                        e.getKey(), issue));
                }
                m.put(e.getKey(), SpreadsheetFormatCode.parse(code));
            }
        }
        column_formats = m;
    }

    /**
     * Sets the 1-based row of the header row of the next worksheet (default 1); the rows above it are empty
     *
     * @throws QoreException {@code SPREADSHEET-OPTION-ERROR} the row is not a row of a worksheet of the format
     */
    public void setHeaderRow(long row) {
        if (row < 1 || row > sink.maxRows()) {
            throw new QoreException("SPREADSHEET-OPTION-ERROR", String.format("invalid header_row %d: expected a "
                + "row from 1 to %d", row, sink.maxRows()), arg("header_row", row, null, null));
        }
        header_row = row;
    }

    // returns the argument of an error: one or two keys and their values
    private static Hash arg(String k1, Object v1, String k2, Object v2) {
        Hash h = new Hash();
        h.put(k1, v1);
        if (k2 != null) {
            h.put(k2, v2);
        }
        return h;
    }

    /**
     * Returns why a display format code cannot be used, or null if it can
     *
     * @param code the format code
     */
    public static String formatCodeIssue(String code) {
        return SpreadsheetFormatCode.issue(code);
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
                name, issue), arg("worksheet", name, null, null));
        }
        String key = SpreadsheetSheetName.key(name);
        if (names.contains(key)) {
            throw new QoreException("SPREADSHEET-WRITE-ERROR", String.format("the workbook already has a worksheet "
                + "named \"%s\"; worksheet names differing only in case are the same name", name),
                arg("worksheet", name, "available", new java.util.ArrayList<String>(sheet_names)));
        }
        if (headers == null || headers.length == 0) {
            throw new QoreException("SPREADSHEET-WRITE-ERROR", String.format("worksheet \"%s\" has no columns",
                name), arg("worksheet", name, null, null));
        }
        int max_cols = Math.min(limits.max_columns, sink.maxColumns());
        if (headers.length > max_cols) {
            throw SpreadsheetLimits.limitError(String.format("worksheet \"%s\" has %d columns; a %s can have at most "
                + "%d (max_columns %d)", name, headers.length, SpreadsheetReader.describe(format), sink.maxColumns(),
                limits.max_columns));
        }
        if (header_row > 1 && !write_headers) {
            throw new QoreException("SPREADSHEET-OPTION-ERROR", String.format("invalid header_row %d: a header row "
                + "after row 1 requires write_headers", header_row), arg("header_row", header_row, "worksheet", name));
        }
        // the column options name columns of the worksheet
        Set<String> cols = new HashSet<String>(java.util.Arrays.asList(headers));
        for (Map<String, ?> m : java.util.Arrays.asList(column_headers, column_formats)) {
            if (m == null) {
                continue;
            }
            for (String c : m.keySet()) {
                if (!cols.contains(c)) {
                    throw new QoreException("SPREADSHEET-OPTION-ERROR", String.format("worksheet \"%s\": a column "
                        + "option is given for column \"%s\", which is not written; the columns written are: %s",
                        name, c, java.util.Arrays.asList(headers)));
                }
            }
        }
        SpreadsheetFormatCode[] codes = null;
        if (column_formats != null && !column_formats.isEmpty()) {
            codes = new SpreadsheetFormatCode[headers.length];
            for (int i = 0; i < headers.length; ++i) {
                codes[i] = column_formats.get(headers[i]);
            }
        }
        names.add(key);
        sheet_names.add(name);
        SpreadsheetFormatCode[] c = codes;
        Poi.call(() -> {
            sink.startSheet(name, headers.length, c);
            return null;
        }, "SPREADSHEET-WRITE-ERROR", "worksheet \"" + name + "\" cannot be created");
        sheet_name = name;
        this.headers = headers.clone();
        sheet_rows = 0;
        sheet_all_rows = 0;
        if (write_headers) {
            // the rows above the header row are empty
            for (long i = 1; i < header_row; ++i) {
                writeRowIntern(new Object[0]);
            }
            Object[] row = new Object[headers.length];
            for (int i = 0; i < headers.length; ++i) {
                String text = column_headers == null ? null : column_headers.get(headers[i]);
                row[i] = text != null ? text : headers[i];
            }
            writeRowIntern(row);
        }
        // the options apply to one worksheet
        column_headers = null;
        column_formats = null;
        header_row = 1;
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

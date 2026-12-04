/*  SpreadsheetReader.java Copyright 2026 Qore Technologies, s.r.o.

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
import java.io.IOException;
import java.math.BigDecimal;
import java.time.DateTimeException;
import java.time.LocalDateTime;
import java.time.ZoneId;
import java.time.ZonedDateTime;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

import org.qore.jni.Hash;
import org.qore.jni.QoreException;

/**
 * Reads the records of a worksheet of an Excel (.xlsx, .xls) or OpenDocument (.ods) workbook given as bytes
 *
 * The workbook is read from memory only: no file is created or opened and no network connection is made, also not by
 * Apache POI, whose temporary files are refused while a workbook is read.  The memory and work are bounded by the
 * {@link SpreadsheetLimits}: the input size, the size its compressed parts may expand to, the rows read and the
 * columns of a row; exceeding one raises {@code SPREADSHEET-LIMIT-ERROR}.
 *
 * Usage: create the reader, call the setters, then {@link #openSheet(String)} or {@link #openSheetIndex(int)}, then
 * {@link #getColumns()} and {@link #next(int)} until it returns no records; close it when done.
 */
public class SpreadsheetReader implements Closeable {
    /** The column types */
    public static final String TYPE_STRING = "string";
    public static final String TYPE_INT = "int";
    public static final String TYPE_FLOAT = "float";
    public static final String TYPE_NUMBER = "number";
    public static final String TYPE_BOOL = "bool";
    public static final String TYPE_DATE = "date";
    public static final String TYPE_ANY = "any";

    private static final Set<String> TYPES = new HashSet<String>(java.util.Arrays.asList(TYPE_STRING, TYPE_INT,
        TYPE_FLOAT, TYPE_NUMBER, TYPE_BOOL, TYPE_DATE, TYPE_ANY));

    /** The most rows that the type sample may have */
    public static final int MAX_SAMPLE_ROWS = 10000;

    // the largest integer that a double holds exactly
    private static final double MAX_EXACT_INT = 9007199254740992.0;

    private final String format;
    private final SpreadsheetLimits limits;
    private final SheetSource source;

    // options
    private ZoneId zone = ZoneId.systemDefault();
    private boolean header_row = true;
    private String[] headers;
    private long start_row = 1;
    private String error_cells = "fail";
    private Map<String, String> column_types = new HashMap<String, String>();
    private int type_sample_rows = 100;

    // the worksheet being read
    private String sheet_name;
    // the columns: names, 0-based indexes in the row, and types
    private List<String> col_names;
    private int[] col_index;
    private String[] col_type;
    private Object[] col_example;
    // without headers, the columns found in the sample; a later value in another column is an error
    private boolean named_by_letter;
    // the rows read for the type sample, not yet returned
    private final ArrayDeque<SheetSource.Row> pending = new ArrayDeque<SheetSource.Row>();
    // the number of records returned
    private long count;
    private boolean opened;

    /**
     * Opens the workbook in the given bytes
     *
     * @param data the workbook
     * @param format the format: {@code "xlsx"}, {@code "xls"} or {@code "ods"}, or null to detect it from the data
     * @param limits the limits
     *
     * @throws QoreException {@code SPREADSHEET-LIMIT-ERROR} the data is larger than {@code max_size};
     * {@code SPREADSHEET-FORMAT-ERROR} the data is not a workbook of a supported format, or not of the format given;
     * {@code SPREADSHEET-READ-ERROR} the workbook cannot be read
     */
    public SpreadsheetReader(byte[] data, String format, SpreadsheetLimits limits) {
        this.limits = limits;
        if (data == null || data.length == 0) {
            throw new QoreException("SPREADSHEET-FORMAT-ERROR", "the spreadsheet data is empty");
        }
        if (data.length > limits.max_size) {
            throw SpreadsheetLimits.limitError(String.format("the spreadsheet data has %d bytes, more than the limit "
                + "of %d bytes (max_size)", data.length, limits.max_size));
        }
        String detected = detectFormat(data);
        if (format == null || format.isEmpty()) {
            if (detected == null) {
                throw new QoreException("SPREADSHEET-FORMAT-ERROR", "the data is not an Excel (.xlsx, .xls) or "
                    + "OpenDocument (.ods) spreadsheet");
            }
            format = detected;
        } else {
            checkFormat(format);
            if (detected != null && !detected.equals(format)) {
                throw new QoreException("SPREADSHEET-FORMAT-ERROR", String.format("the data is a \"%s\" "
                    + "spreadsheet, not a \"%s\" spreadsheet", detected, format));
            }
        }
        this.format = format;
        String f = format;
        source = Poi.call(() -> open(data, f, limits), "SPREADSHEET-FORMAT-ERROR", "the data is not a valid "
            + describe(f));
    }

    private static SheetSource open(byte[] data, String format, SpreadsheetLimits limits) throws Exception {
        switch (format) {
            case "xlsx":
                return new XlsxSource(data, limits);
            case "xls":
                return new XlsSource(data, limits);
            default:
                return new OdsSource(data, limits);
        }
    }

    /** Returns a description of a format for messages */
    static String describe(String format) {
        switch (format) {
            case "xlsx":
                return "Excel (.xlsx) workbook";
            case "xls":
                return "Excel 97-2003 (.xls) workbook";
            default:
                return "OpenDocument (.ods) spreadsheet";
        }
    }

    /**
     * Checks a format name
     *
     * @throws QoreException {@code SPREADSHEET-OPTION-ERROR} the format is not supported
     */
    static void checkFormat(String format) {
        if (!"xlsx".equals(format) && !"xls".equals(format) && !"ods".equals(format)) {
            throw new QoreException("SPREADSHEET-OPTION-ERROR", String.format("unsupported spreadsheet format \"%s\"; "
                + "expecting \"xlsx\", \"xls\" or \"ods\"", format));
        }
    }

    /**
     * Returns the format of a workbook from its first bytes: {@code "xlsx"}, {@code "xls"} or {@code "ods"}, or null if
     * the data is none of them
     *
     * A ZIP archive is an .ods spreadsheet if its first entry is {@code mimetype} with the spreadsheet MIME type, as
     * ODF requires, and an .xlsx workbook otherwise; an OLE2 compound document is an .xls workbook.  The format is
     * verified when the workbook is read.
     *
     * @param data the workbook
     */
    public static String detectFormat(byte[] data) {
        if (data == null || data.length < 8) {
            return null;
        }
        if ((data[0] & 0xff) == 0xd0 && (data[1] & 0xff) == 0xcf && (data[2] & 0xff) == 0x11
                && (data[3] & 0xff) == 0xe0 && (data[4] & 0xff) == 0xa1 && (data[5] & 0xff) == 0xb1
                && (data[6] & 0xff) == 0x1a && (data[7] & 0xff) == 0xe1) {
            return "xls";
        }
        if (data[0] == 'P' && data[1] == 'K' && data[2] == 3 && data[3] == 4) {
            // the first local file header: the name starts at offset 30, its length is at offset 26
            if (data.length > 30) {
                int name_len = (data[26] & 0xff) | ((data[27] & 0xff) << 8);
                int extra_len = (data[28] & 0xff) | ((data[29] & 0xff) << 8);
                if (name_len == 8 && data.length >= 38 && "mimetype".equals(new String(data, 30, 8,
                        java.nio.charset.StandardCharsets.US_ASCII))) {
                    int start = 30 + name_len + extra_len;
                    int len = OdsSource.MIME_TYPE.length();
                    if (data.length >= start + len && OdsSource.MIME_TYPE.equals(new String(data, start, len,
                            java.nio.charset.StandardCharsets.US_ASCII))) {
                        return "ods";
                    }
                }
            }
            return "xlsx";
        }
        return null;
    }

    /** Returns the format of the workbook: {@code "xlsx"}, {@code "xls"} or {@code "ods"} */
    public String getFormat() {
        return format;
    }

    /**
     * Returns the worksheets in workbook order: each with {@code name}, 0-based {@code index} and {@code hidden}
     */
    public Hash[] getSheets() {
        List<SheetSource.SheetInfo> sheets = Poi.call(() -> source.getSheets(), "the worksheets of the "
            + describe(format) + " cannot be read");
        Hash[] rv = new Hash[sheets.size()];
        for (int i = 0; i < rv.length; ++i) {
            SheetSource.SheetInfo si = sheets.get(i);
            Hash h = new Hash();
            h.put("name", si.name);
            h.put("index", (long)si.index);
            h.put("hidden", si.hidden);
            rv[i] = h;
        }
        return rv;
    }

    /**
     * Sets the time zone of the dates read; the dates of a workbook have no time zone
     *
     * @param zone a region such as {@code "Europe/Prague"} or an offset such as {@code "+01:00"}
     */
    public void setTimeZone(String zone) {
        try {
            this.zone = ZoneId.of(zone);
        } catch (DateTimeException e) {
            throw new QoreException("SPREADSHEET-OPTION-ERROR", "invalid time zone \"" + zone + "\": "
                + e.getMessage());
        }
    }

    /** Sets whether the first row with a value (at or after the start row) holds the column names (default true) */
    public void setHeaderRow(boolean header_row) {
        this.header_row = header_row;
    }

    /** Sets the column names; with a header row, they replace its names */
    public void setHeaders(String[] headers) {
        this.headers = headers == null || headers.length == 0 ? null : headers;
    }

    /** Sets the first row read, 1-based (default 1): rows above it are not read */
    public void setStartRow(long start_row) {
        if (start_row < 1) {
            throw new QoreException("SPREADSHEET-OPTION-ERROR", "the start row must be 1 or greater; got "
                + start_row);
        }
        this.start_row = start_row;
    }

    /**
     * Sets how cells with an error such as {@code #DIV/0!} are read: {@code "fail"} (the default) raises
     * {@code SPREADSHEET-CELL-ERROR}, {@code "null"} reads no value, and {@code "text"} reads the error's text
     */
    public void setErrorCells(String mode) {
        if (!"fail".equals(mode) && !"null".equals(mode) && !"text".equals(mode)) {
            throw new QoreException("SPREADSHEET-OPTION-ERROR", String.format("invalid error_cells value \"%s\"; "
                + "expecting \"fail\", \"null\" or \"text\"", mode));
        }
        error_cells = mode;
    }

    /** Sets the number of data rows read to infer the column types (default 100; 0 reads every value as stored) */
    public void setTypeSampleRows(long rows) {
        if (rows < 0 || rows > MAX_SAMPLE_ROWS) {
            throw new QoreException("SPREADSHEET-OPTION-ERROR", String.format("type_sample_rows must be between 0 "
                + "and %d; got %d", MAX_SAMPLE_ROWS, rows));
        }
        type_sample_rows = (int)rows;
    }

    /**
     * Sets the type of columns by name: {@code string}, {@code int}, {@code float}, {@code number}, {@code bool},
     * {@code date} or {@code any}
     */
    public void setColumnTypes(Hash types) {
        Map<String, String> m = new HashMap<String, String>();
        if (types != null) {
            for (Map.Entry<String, Object> e : types.entrySet()) {
                String t = e.getValue() == null ? null : e.getValue().toString();
                if (t == null || !TYPES.contains(t)) {
                    throw new QoreException("SPREADSHEET-OPTION-ERROR", String.format("column \"%s\" has invalid "
                        + "type \"%s\" in column_types; expecting one of: string, int, float, number, bool, date, "
                        + "any", e.getKey(), t));
                }
                m.put(e.getKey(), t);
            }
        }
        column_types = m;
    }

    /**
     * Starts reading the worksheet with the given name, or the first worksheet if null
     *
     * @throws QoreException {@code SPREADSHEET-WORKSHEET-ERROR} the workbook has no such worksheet
     */
    public void openSheet(String name) {
        List<SheetSource.SheetInfo> sheets = Poi.call(() -> source.getSheets(), "the worksheets of the "
            + describe(format) + " cannot be read");
        if (sheets.isEmpty()) {
            throw new QoreException("SPREADSHEET-WORKSHEET-ERROR", "the " + describe(format) + " has no worksheet");
        }
        if (name == null) {
            open(0, sheets);
            return;
        }
        List<String> names = new ArrayList<String>();
        for (SheetSource.SheetInfo si : sheets) {
            if (si.name.equals(name)) {
                open(si.index, sheets);
                return;
            }
            names.add(si.name);
        }
        throw new QoreException("SPREADSHEET-WORKSHEET-ERROR", String.format("the %s has no worksheet \"%s\"; its "
            + "worksheets are: %s", describe(format), name, names));
    }

    /**
     * Starts reading the worksheet with the given 0-based index
     *
     * @throws QoreException {@code SPREADSHEET-WORKSHEET-ERROR} the workbook has no such worksheet
     */
    public void openSheetIndex(long index) {
        List<SheetSource.SheetInfo> sheets = Poi.call(() -> source.getSheets(), "the worksheets of the "
            + describe(format) + " cannot be read");
        if (index < 0 || index >= sheets.size()) {
            throw new QoreException("SPREADSHEET-WORKSHEET-ERROR", String.format("the %s has %d worksheet(s); "
                + "worksheet index %d is not one of them", describe(format), sheets.size(), index));
        }
        open((int)index, sheets);
    }

    // starts reading a worksheet: reads the header row and the type sample
    private void open(int index, List<SheetSource.SheetInfo> sheets) {
        sheet_name = sheets.get(index).name;
        pending.clear();
        count = 0;
        opened = true;
        Poi.call(() -> {
            source.openSheet(index);
            return null;
        }, "worksheet \"" + sheet_name + "\" cannot be read");

        // the header row
        List<String> names = null;
        if (header_row) {
            SheetSource.Row row = nextSourceRow();
            if (row != null) {
                names = new ArrayList<String>();
                for (Object v : row.cells) {
                    names.add(v == null ? null : toText(v));
                }
                // trailing columns without a name are not columns
                while (!names.isEmpty() && (names.get(names.size() - 1) == null
                        || names.get(names.size() - 1).trim().isEmpty())) {
                    names.remove(names.size() - 1);
                }
            }
        }
        if (headers != null) {
            names = new ArrayList<String>(java.util.Arrays.asList(headers));
        }

        // the type sample
        for (int i = 0; i < type_sample_rows; ++i) {
            SheetSource.Row row = nextSourceRow();
            if (row == null) {
                break;
            }
            pending.add(row);
        }

        named_by_letter = names == null;
        if (named_by_letter) {
            int width = 0;
            for (SheetSource.Row r : pending) {
                width = Math.max(width, r.cells.size());
            }
            names = new ArrayList<String>();
            for (int i = 0; i < width; ++i) {
                names.add(SheetSource.getColumnName(i));
            }
        }
        setColumns(names);
        inferTypes();
    }

    // sets the column names: a column without a name is named by its letters, and a repeated name gets a suffix
    private void setColumns(List<String> names) {
        col_names = new ArrayList<String>();
        List<Integer> idx = new ArrayList<Integer>();
        Set<String> used = new HashSet<String>();
        for (int i = 0; i < names.size(); ++i) {
            String n = names.get(i);
            n = n == null ? "" : n.trim();
            if (n.isEmpty()) {
                if (headers != null) {
                    throw new QoreException("SPREADSHEET-OPTION-ERROR", String.format("header %d of the \"headers\" "
                        + "option is empty", i + 1));
                }
                n = SheetSource.getColumnName(i);
            }
            if (used.contains(n)) {
                if (headers != null) {
                    throw new QoreException("SPREADSHEET-OPTION-ERROR", String.format("the \"headers\" option "
                        + "names column \"%s\" more than once", n));
                }
                int k = 2;
                while (used.contains(n + "_" + k)) {
                    ++k;
                }
                n = n + "_" + k;
            }
            used.add(n);
            col_names.add(n);
            idx.add(i);
        }
        col_index = new int[idx.size()];
        for (int i = 0; i < col_index.length; ++i) {
            col_index[i] = idx.get(i);
        }
        for (String c : column_types.keySet()) {
            if (!used.contains(c)) {
                throw new QoreException("SPREADSHEET-OPTION-ERROR", String.format("the \"column_types\" option names "
                    + "column \"%s\", which is not a column of worksheet \"%s\"; the columns are: %s", c, sheet_name,
                    col_names));
            }
        }
    }

    // infers the type of each column from the sample, and records an example value
    private void inferTypes() {
        int n = col_names.size();
        col_type = new String[n];
        col_example = new Object[n];
        for (int c = 0; c < n; ++c) {
            String given = column_types.get(col_names.get(c));
            Set<String> kinds = new LinkedHashSet<String>();
            if (given == null && type_sample_rows > 0) {
                for (SheetSource.Row r : pending) {
                    Object v = cell(r, col_index[c]);
                    if (v == null || v instanceof SheetSource.CellError) {
                        continue;
                    }
                    kinds.add(kindOf(v));
                }
            }
            String type;
            if (given != null) {
                type = given;
            } else if (kinds.size() == 1) {
                type = kinds.iterator().next();
            } else if (kinds.size() == 2 && kinds.contains(TYPE_INT) && kinds.contains(TYPE_FLOAT)) {
                type = TYPE_FLOAT;
            } else {
                type = TYPE_ANY;
            }
            col_type[c] = type;
        }
        // the example value of each column: its first value in the sample, converted
        for (SheetSource.Row r : pending) {
            for (int c = 0; c < n; ++c) {
                if (col_example[c] != null) {
                    continue;
                }
                Object v = cell(r, col_index[c]);
                if (v == null || v instanceof SheetSource.CellError) {
                    continue;
                }
                col_example[c] = convert(v, c, r.number);
            }
        }
    }

    // returns the kind of a value for type inference
    private static String kindOf(Object v) {
        if (v instanceof Double) {
            double d = (Double)v;
            return isInt(d) ? TYPE_INT : TYPE_FLOAT;
        }
        if (v instanceof Boolean) {
            return TYPE_BOOL;
        }
        if (v instanceof LocalDateTime) {
            return TYPE_DATE;
        }
        return TYPE_STRING;
    }

    private static boolean isInt(double d) {
        return d == Math.rint(d) && Math.abs(d) <= MAX_EXACT_INT && !Double.isInfinite(d);
    }

    private static Object cell(SheetSource.Row r, int i) {
        return i < r.cells.size() ? r.cells.get(i) : null;
    }

    // returns the next row with a value at or after the start row, or null at the end of the worksheet
    private SheetSource.Row nextSourceRow() {
        while (true) {
            SheetSource.Row r = Poi.call(() -> source.nextRow(), "worksheet \"" + sheet_name + "\" cannot be read");
            if (r == null) {
                return null;
            }
            if (r.number < start_row || r.isEmpty()) {
                continue;
            }
            return r;
        }
    }

    /**
     * Returns the columns of the worksheet being read, in order: each with {@code name}, {@code column} (the letters
     * of the column in the worksheet), {@code type}, and {@code example} (its first value, if the type sample has one)
     */
    public Hash[] getColumns() {
        checkOpen();
        Hash[] rv = new Hash[col_names.size()];
        for (int i = 0; i < rv.length; ++i) {
            Hash h = new Hash();
            h.put("name", col_names.get(i));
            h.put("column", SheetSource.getColumnName(col_index[i]));
            h.put("type", col_type[i]);
            h.put("example", col_example[i]);
            rv[i] = h;
        }
        return rv;
    }

    /** Returns the name of the worksheet being read */
    public String getSheetName() {
        checkOpen();
        return sheet_name;
    }

    /** Returns the number of records returned so far */
    public long getCount() {
        return count;
    }

    /**
     * Returns the next records of the worksheet, at most {@code max}; an empty array at its end
     *
     * Each record has every column; rows without a value are not records.
     *
     * @throws QoreException {@code SPREADSHEET-LIMIT-ERROR} the worksheet has more data rows than {@code max_rows}:
     * raised by the call that would return the first row past the limit, so a caller that stops before it is not
     * refused;
     * {@code SPREADSHEET-COLUMN-TYPE-ERROR} a value does not have the type of its column;
     * {@code SPREADSHEET-CELL-ERROR} a cell holds an error and {@code error_cells} is {@code "fail"}
     */
    public Hash[] next(long max) {
        checkOpen();
        if (max < 1) {
            max = 1;
        }
        ArrayList<Hash> rv = new ArrayList<Hash>();
        while (rv.size() < max) {
            SheetSource.Row r = pending.isEmpty() ? nextSourceRow() : pending.poll();
            if (r == null) {
                break;
            }
            if (count == limits.max_rows) {
                if (!rv.isEmpty()) {
                    // the records up to the limit are returned; the next call raises the error
                    pending.addFirst(r);
                    break;
                }
                throw SpreadsheetLimits.limitError(String.format("worksheet \"%s\" has more than %d data rows "
                    + "(max_rows)", sheet_name, limits.max_rows));
            }
            rv.add(toRecord(r));
            ++count;
        }
        return rv.toArray(new Hash[0]);
    }

    // converts a row to a record
    private Hash toRecord(SheetSource.Row r) {
        if (named_by_letter && r.cells.size() > col_names.size()) {
            for (int i = col_names.size(); i < r.cells.size(); ++i) {
                if (r.cells.get(i) != null) {
                    throw new QoreException("SPREADSHEET-READ-ERROR", String.format("worksheet \"%s\" row %d has a "
                        + "value in column %s, which none of the rows of the type sample has; set the \"headers\" "
                        + "option or a larger \"type_sample_rows\"", sheet_name, r.number,
                        SheetSource.getColumnName(i)));
                }
            }
        }
        Hash h = new Hash();
        for (int c = 0; c < col_names.size(); ++c) {
            Object v = cell(r, col_index[c]);
            h.put(col_names.get(c), v == null ? null : convert(v, c, r.number));
        }
        return h;
    }

    // converts a value to the type of its column
    private Object convert(Object v, int c, long row) {
        if (v instanceof SheetSource.CellError) {
            switch (error_cells) {
                case "null":
                    return null;
                case "text":
                    return v.toString();
                default:
                    throw new QoreException("SPREADSHEET-CELL-ERROR", String.format("worksheet \"%s\" cell %s%d "
                        + "(column \"%s\") holds the error %s; set error_cells to \"null\" or \"text\" to read such "
                        + "cells", sheet_name, SheetSource.getColumnName(col_index[c]), row, col_names.get(c), v));
            }
        }
        String type = col_type[c];
        switch (type) {
            case TYPE_STRING:
                return toText(v);
            case TYPE_INT:
                if (v instanceof Double && isInt((Double)v)) {
                    return (long)(double)(Double)v;
                }
                break;
            case TYPE_FLOAT:
                if (v instanceof Double) {
                    return v;
                }
                break;
            case TYPE_NUMBER:
                if (v instanceof Double) {
                    return BigDecimal.valueOf((Double)v);
                }
                break;
            case TYPE_BOOL:
                if (v instanceof Boolean) {
                    return v;
                }
                break;
            case TYPE_DATE:
                if (v instanceof LocalDateTime) {
                    return ZonedDateTime.of((LocalDateTime)v, zone);
                }
                break;
            default:
                // any: as stored
                if (v instanceof LocalDateTime) {
                    return ZonedDateTime.of((LocalDateTime)v, zone);
                }
                return v;
        }
        throw new QoreException("SPREADSHEET-COLUMN-TYPE-ERROR", String.format("worksheet \"%s\" cell %s%d (column "
            + "\"%s\") holds %s %s, which is not a value of the column's type \"%s\"; the type is inferred from the "
            + "first %d data rows: set the column's type with the \"column_types\" option (for example \"string\" "
            + "or \"any\"), or read more rows for the inference with \"type_sample_rows\"", sheet_name,
            SheetSource.getColumnName(col_index[c]), row, col_names.get(c), kindOf(v), describeValue(v), type,
            type_sample_rows));
    }

    private static String describeValue(Object v) {
        String s = toText(v);
        if (s.length() > 40) {
            s = s.substring(0, 40) + "...";
        }
        return "\"" + s + "\"";
    }

    // returns the text of a value
    static String toText(Object v) {
        if (v instanceof Double) {
            double d = (Double)v;
            if (isInt(d)) {
                return Long.toString((long)d);
            }
            if (Double.isNaN(d) || Double.isInfinite(d)) {
                return Double.toString(d);
            }
            return BigDecimal.valueOf(d).stripTrailingZeros().toPlainString();
        }
        if (v instanceof Boolean) {
            return ((Boolean)v) ? "true" : "false";
        }
        return v.toString();
    }

    private void checkOpen() {
        if (!opened) {
            throw new QoreException("SPREADSHEET-READ-ERROR", "no worksheet is being read; call openSheet() first");
        }
    }

    @Override
    public void close() {
        pending.clear();
        try {
            source.close();
        } catch (IOException e) {
            // the workbook is in memory: closing it releases memory only
        }
    }
}

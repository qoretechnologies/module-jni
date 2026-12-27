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
import java.util.BitSet;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;
import java.util.PriorityQueue;
import java.util.Set;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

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
    /** The most cells of the worksheets that {@link #getGrid(long)} returns */
    public static final long MAX_GRID_CELLS = 10000000;

    // the largest integer that a double holds exactly
    private static final double MAX_EXACT_INT = 9007199254740992.0;

    private final String format;
    private final SpreadsheetLimits limits;
    private final SheetSource source;

    // a cell or a range of cells: [letters]digits[:[letters]digits], as the Excel data provider takes them
    private static final Pattern RANGE = Pattern.compile("^([a-zA-Z]*)([0-9]+)(?::([a-zA-Z]*)([0-9]+))?$");

    // options
    private ZoneId zone = ZoneId.systemDefault();
    // whether the header row holds the column names (default false)
    private Boolean header_names;
    private String[] headers;
    // the header cells: the 0-based first column (-1 if not given), the 1-based row, and the 0-based last column and
    // the 1-based last row (-1 if not given); header_row is 0 if not given
    private int header_col = -1;
    private long header_row;
    private int header_end_col = -1;
    private long header_end_row = -1;
    // the header cells and the data cells as given, for the arguments of errors
    private String header_cells_text;
    private String data_cells_text;
    // the data cells, as the header cells; data_row is 0 if not given
    private int data_col = -1;
    private long data_row;
    private int data_end_col = -1;
    private long data_end_row = -1;
    // whether empty rows are skipped (true) or end the data (false), and whether they are returned as records
    private boolean ignore_empty;
    private boolean preserve_empty_rows;
    // the field with the formulas of each record's cells; null if not returned
    private String formula_field;
    private String error_cells = "fail";
    // whether each record includes an integer "source_row" field with the 1-based physical row number
    private boolean source_row;
    // how cells of merged ranges are read: "first" (default), "fill_right", or "fill"
    private String merged_cells = "first";
    // active merged ranges for the worksheet being read (when merged_cells is "fill_right" or "fill"), sorted by
    // 0-based first row
    private List<int[]> merged_regions;
    private int next_merged_region;
    private final ArrayList<int[]> open_merged = new ArrayList<int[]>();
    private final HashMap<int[], Object> merged_anchors = new HashMap<int[], Object>();
    // 0-based columns filled from a merged cell in the last row returned by sourceRow()
    private Set<Integer> last_filled_cols;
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
    // the number of data columns, or -1 if not yet known
    private int width = -1;
    // the 0-based first column of the data
    private int first_col;
    // the rows read for the type sample, not yet returned
    private final ArrayDeque<SheetSource.Row> pending = new ArrayDeque<SheetSource.Row>();
    // the data rows: the number of the next row, the row read from the worksheet and not yet taken, and whether the
    // data has ended
    private long next_row;
    private SheetSource.Row ahead;
    private boolean ended;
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

    /**
     * Sets whether the header row holds the column names (default false); the header row is the first row unless
     * {@link #setHeaderCells(String)} gives it
     */
    public void setHeaderNames(boolean header_names) {
        this.header_names = header_names;
    }

    /** Sets the column names, in order from the first data column; with header names, they cannot be given */
    public void setHeaders(String[] headers) {
        this.headers = headers == null || headers.length == 0 ? null : headers;
    }

    /**
     * Sets the header cells: a row number such as {@code "3"}, a cell such as {@code "b3"}, or a range such as
     * {@code "b3:f3"}; the column names are read from the cells of its first row from its first column, up to its
     * last column or the first cell without a value, and the data starts below its last row
     *
     * @throws QoreException {@code SPREADSHEET-INVALID-LOCATION} the range is not valid
     */
    public void setHeaderCells(String range) {
        long[] r = parseRange(range, "header_cells");
        header_cells_text = range;
        header_col = (int)r[0];
        header_row = r[1];
        header_end_col = (int)r[2];
        header_end_row = r[3];
    }

    /**
     * Sets the data cells: a row number such as {@code "5"}, a cell such as {@code "b5"} (the first data cell), or a
     * range such as {@code "b5:f100"}; the records are read from its first row, and only its columns are read
     *
     * @throws QoreException {@code SPREADSHEET-INVALID-LOCATION} the range is not valid
     */
    public void setDataCells(String range) {
        long[] r = parseRange(range, "data_cells");
        data_cells_text = range;
        data_col = (int)r[0];
        data_row = r[1];
        data_end_col = (int)r[2];
        data_end_row = r[3];
    }

    /** Sets whether empty rows are skipped (true) or end the data (false, the default) */
    public void setIgnoreEmpty(boolean ignore_empty) {
        this.ignore_empty = ignore_empty;
    }

    /**
     * Sets whether empty rows up to the last row that the worksheet stores are returned as records whose fields have
     * no value (default false); takes precedence over {@link #setIgnoreEmpty(boolean)}
     */
    public void setPreserveEmptyRows(boolean preserve_empty_rows) {
        this.preserve_empty_rows = preserve_empty_rows;
    }

    /**
     * Sets the name of a field added to each record with the formulas of the record's cells: a hash of the formula
     * text (without the leading {@code =}) by the cell's reference in the worksheet, such as {@code "B5"}, or no value
     * if none of the record's cells has a formula
     *
     * @throws QoreException {@code SPREADSHEET-FORMULA-FIELD-ERROR} the name is empty
     */
    public void setFormulaField(String name) {
        if (name == null || name.isEmpty()) {
            throw new QoreException("SPREADSHEET-FORMULA-FIELD-ERROR", "the \"formula_field\" option must not be "
                + "empty");
        }
        formula_field = name;
        source.enableFormulas();
        source.setPreserveEmptyRows(false);
    }

    // parses a range: {first column or -1, first row, last column or -1, last row or -1}
    private static long[] parseRange(String range, String option) {
        Matcher m = range == null ? null : RANGE.matcher(range.trim());
        if (m == null || !m.matches()) {
            throw new QoreException("SPREADSHEET-INVALID-LOCATION", String.format("invalid \"%s\" option \"%s\"; "
                + "expecting a row number, a cell such as \"b5\", or a range such as \"b5:f100\"", option, range),
                locationArg(option, range, null, null));
        }
        long[] rv = {column(m.group(1), option, range), row(m.group(2), option, range), -1, -1};
        if (m.group(4) != null) {
            rv[2] = column(m.group(3), option, range);
            rv[3] = row(m.group(4), option, range);
            if (rv[0] >= 0 && rv[2] >= 0 && rv[0] > rv[2]) {
                throw new QoreException("SPREADSHEET-INVALID-LOCATION", String.format("invalid \"%s\" option "
                    + "\"%s\": the start column is after the end column", option, range),
                locationArg(option, range, null, null));
            }
            if (rv[1] > rv[3]) {
                throw new QoreException("SPREADSHEET-INVALID-LOCATION", String.format("invalid \"%s\" option "
                    + "\"%s\": the start row is after the end row", option, range),
                locationArg(option, range, null, null));
            }
        }
        return rv;
    }

    private static long column(String letters, String option, String range) {
        if (letters == null || letters.isEmpty()) {
            return -1;
        }
        if (letters.length() > 3) {
            throw new QoreException("SPREADSHEET-INVALID-LOCATION", String.format("invalid \"%s\" option \"%s\": "
                + "column \"%s\" is beyond the last column", option, range, letters),
                locationArg(option, range, null, null));
        }
        int col = SheetSource.getColumnIndex(letters.toUpperCase());
        if (col >= SpreadsheetLimits.EXCEL_MAX_COLUMNS) {
            throw new QoreException("SPREADSHEET-INVALID-LOCATION", String.format("invalid \"%s\" option \"%s\": "
                + "column \"%s\" is beyond the last column", option, range, letters),
                locationArg(option, range, null, null));
        }
        return col;
    }

    private static long row(String digits, String option, String range) {
        long row;
        try {
            row = Long.parseLong(digits);
        } catch (NumberFormatException e) {
            row = Long.MAX_VALUE;
        }
        if (row < 1 || row > SpreadsheetLimits.EXCEL_MAX_ROWS) {
            throw new QoreException("SPREADSHEET-INVALID-LOCATION", String.format("invalid \"%s\" option \"%s\": "
                + "row %s is not a row of a worksheet (1 to %d)", option, range, digits,
                SpreadsheetLimits.EXCEL_MAX_ROWS), locationArg(option, range, null, null));
        }
        return row;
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

    /**
     * Sets whether an integer {@code source_row} field with the 1-based physical worksheet row number is added to each
     * returned record (default false)
     */
    public void setSourceRow(boolean source_row) {
        this.source_row = source_row;
    }

    /**
     * Sets how the cells of merged ranges are read: {@code "first"} (the default), {@code "fill_right"} (each cell of
     * a range's first row gets the first cell's value), or {@code "fill"} (every cell of the range gets the first
     * cell's value)
     */
    public void setMergedCells(String mode) {
        if (!"first".equals(mode) && !"fill_right".equals(mode) && !"fill".equals(mode)) {
            throw new QoreException("SPREADSHEET-OPTION-ERROR", String.format("invalid \"merged_cells\" option "
                + "\"%s\"; expecting \"first\", \"fill_right\", or \"fill\"", mode));
        }
        merged_cells = mode;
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
            throw new QoreException("SPREADSHEET-WORKSHEET-ERROR", "the " + describe(format) + " has no worksheet",
                worksheetArg("worksheet", name, sheets));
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
            + "worksheets are: %s", describe(format), name, names), worksheetArg("worksheet", name, sheets));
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
                + "worksheet index %d is not one of them; its worksheets are: %s", describe(format), sheets.size(),
                index, sheetNames(sheets)), worksheetArg("worksheet_index", index, sheets));
        }
        open((int)index, sheets);
    }

    // returns the names of the worksheets in workbook order
    private static ArrayList<String> sheetNames(List<SheetSource.SheetInfo> sheets) {
        ArrayList<String> names = new ArrayList<String>();
        for (SheetSource.SheetInfo si : sheets) {
            names.add(si.name);
        }
        return names;
    }

    // returns the argument of a worksheet error: the option and its value, and the worksheets in workbook order
    private static Hash worksheetArg(String option, Object value, List<SheetSource.SheetInfo> sheets) {
        Hash h = new Hash();
        h.put(option, value);
        h.put("available", sheetNames(sheets));
        return h;
    }

    // returns the argument of a location error: the option or options and their values
    private static Hash locationArg(String option, Object value, String option2, Object value2) {
        Hash h = new Hash();
        h.put(option, value);
        if (option2 != null) {
            h.put(option2, value2);
        }
        return h;
    }

    // starts reading a worksheet: reads the header row and the type sample
    private void open(int index, List<SheetSource.SheetInfo> sheets) {
        boolean names_from_row = header_names != null && header_names;
        if (names_from_row && headers != null) {
            throw new QoreException("SPREADSHEET-OPTION-ERROR", "the \"headers\" and \"header_names\" options "
                + "conflict; give the column names in \"headers\" or read them with \"header_names\"");
        }
        // the header cells, given or by default the first row
        long hrow = header_row;
        int hcol = header_col;
        if (hrow == 0 && names_from_row) {
            hrow = 1;
        }
        if (hrow > 0 && data_row > 0) {
            if (hcol >= 0 && data_col >= 0 && hcol > data_col) {
                throw new QoreException("SPREADSHEET-INVALID-LOCATION", String.format("the first column of the header "
                    + "cells (%s) is after the first column of the data cells (%s)", SheetSource.getColumnName(hcol),
                    SheetSource.getColumnName(data_col)), locationArg("header_cells", header_cells_text, "data_cells",
                    data_cells_text));
            }
            if (hrow > data_row) {
                throw new QoreException("SPREADSHEET-INVALID-LOCATION", String.format("the header row (%d) is after "
                    + "the first row of the data cells (%d)", hrow, data_row), locationArg("header_cells",
                    header_cells_text, "data_cells", data_cells_text));
            }
        }
        sheet_name = sheets.get(index).name;
        if (source_row && "source_row".equals(formula_field)) {
            throw new QoreException("SPREADSHEET-OPTION-ERROR", "the \"source_row\" option conflicts with "
                + "\"formula_field\" set to \"source_row\"; choose another name for \"formula_field\"");
        }
        pending.clear();
        count = 0;
        opened = true;
        ahead = null;
        ended = false;
        merged_regions = null;
        if (!"first".equals(merged_cells)) {
            source.setPreserveEmptyRows(false);
            restart(index);
            if (!"xls".equals(format)) {
                while (sourceRow() != null) {
                }
            }
            List<int[]> raw = source.getMerged();
            if (!raw.isEmpty()) {
                List<int[]> regions = new ArrayList<int[]>();
                for (int[] m : raw) {
                    if (m[1] > m[0] || m[3] > m[2]) {
                        regions.add(m);
                    }
                }
                if (!regions.isEmpty()) {
                    regions.sort((a, b) -> {
                        int c = Integer.compare(a[0], b[0]);
                        return c != 0 ? c : Integer.compare(a[2], b[2]);
                    });
                    checkNoOverlappingMergedRegions(regions);
                    merged_regions = regions;
                }
            }
        }
        // the data starts in the first column of the data cells, or of the header cells
        first_col = data_col >= 0 ? data_col : Math.max(hcol, 0);
        int max_width = data_end_col >= 0 ? data_end_col - first_col + 1 : Integer.MAX_VALUE;
        if (max_width < 1) {
            throw new QoreException("SPREADSHEET-INVALID-LOCATION", "the data cells end before the first column of "
                + "the header cells", locationArg("header_cells", header_cells_text, "data_cells", data_cells_text));
        }

        // the header row
        List<String> names = null;
        if (hrow > 0 && (header_row > 0 || names_from_row)) {
            source.setPreserveEmptyRows(false);
            restart(index);
            SheetSource.Row row;
            while ((row = sourceRow()) != null && row.number < hrow) {
            }
            if (row != null && row.number == hrow) {
                names = new ArrayList<String>();
                List<Boolean> filled = new ArrayList<Boolean>();
                int end = header_end_col >= 0 ? header_end_col : Integer.MAX_VALUE;
                for (int c = Math.max(hcol, 0); c <= end && c < row.cells.size(); ++c) {
                    Object v = row.cells.get(c);
                    if (v == null) {
                        break;
                    }
                    names.add(headerText(v));
                    filled.add(last_filled_cols != null && last_filled_cols.contains(c));
                }
                // trailing columns without a name are not columns
                while (!names.isEmpty() && names.get(names.size() - 1).trim().isEmpty()) {
                    names.remove(names.size() - 1);
                    filled.remove(filled.size() - 1);
                }
                checkFilledHeaders(names, filled);
            }
        }
        if (headers != null && !names_from_row && header_row == 0) {
            names = new ArrayList<String>(java.util.Arrays.asList(headers));
        }
        if (names != null && names.size() > max_width) {
            names = new ArrayList<String>(names.subList(0, max_width));
        }

        // the data
        source.setPreserveEmptyRows(preserve_empty_rows);
        restart(index);
        next_row = data_row > 0 ? data_row : (hrow > 0 ? (header_end_row > 0 ? header_end_row : hrow) + 1 : 1);
        named_by_letter = names == null;
        width = names == null ? (data_end_col >= 0 ? max_width : -1) : names.size();

        // the type sample; without names, the columns are those of the sample, which is read for them also when the
        // types are not inferred
        int sample = named_by_letter ? Math.max(type_sample_rows, 100) : type_sample_rows;
        for (int i = 0; i < sample; ++i) {
            SheetSource.Row row = nextDataRow();
            if (row == null) {
                break;
            }
            pending.add(row);
        }

        if (named_by_letter) {
            int w = 0;
            for (SheetSource.Row r : pending) {
                w = Math.max(w, r.cells.size() - first_col);
            }
            w = Math.min(w, max_width);
            names = new ArrayList<String>();
            for (int i = 0; i < w; ++i) {
                names.add(SheetSource.getColumnName(first_col + i));
            }
            width = w;
        }
        setColumns(names);
        if (source_row && col_names.contains("source_row")) {
            throw new QoreException("SPREADSHEET-OPTION-ERROR", String.format("the \"source_row\" option cannot be "
                + "enabled because worksheet \"%s\" already has a column named \"source_row\"; rename the column or "
                + "disable \"source_row\"", sheet_name));
        }
        if (formula_field != null && col_names.contains(formula_field)) {
            throw new QoreException("SPREADSHEET-FORMULA-FIELD-ERROR", String.format("the \"formula_field\" option "
                + "\"%s\" is the name of a column of worksheet \"%s\"; choose a name that is not a column: %s",
                formula_field, sheet_name, col_names));
        }
        inferTypes();
    }

    // starts a new pass over the rows of the worksheet
    private void restart(int index) {
        next_merged_region = 0;
        open_merged.clear();
        merged_anchors.clear();
        last_filled_cols = null;
        Poi.call(() -> {
            source.openSheet(index);
            return null;
        }, "worksheet \"" + sheet_name + "\" cannot be read");
    }

    // returns the next row that the worksheet stores, or null at its end
    private SheetSource.Row sourceRow() {
        SheetSource.Row r = Poi.call(() -> source.nextRow(), "worksheet \"" + sheet_name + "\" cannot be read");
        if (r == null || merged_regions == null) {
            last_filled_cols = null;
            return r;
        }
        return applyMerged(r);
    }

    // refuses overlapping merged ranges in O(total covered columns) time using a sweep line over active rows
    private void checkNoOverlappingMergedRegions(List<int[]> regions) {
        PriorityQueue<int[]> active = new PriorityQueue<int[]>((a, b) -> Integer.compare(a[1], b[1]));
        BitSet cols = new BitSet();
        for (int[] r : regions) {
            while (!active.isEmpty() && active.peek()[1] < r[0]) {
                int[] done = active.poll();
                int done_end = Math.min(done[3], limits.max_columns - 1);
                if (done[2] <= done_end) {
                    cols.clear(done[2], done_end + 1);
                }
            }
            int start = r[2];
            int end = Math.min(r[3], limits.max_columns - 1);
            if (start > end) {
                continue;
            }
            int hit = cols.nextSetBit(start);
            if (hit >= 0 && hit <= end) {
                throw new QoreException("SPREADSHEET-FORMAT-ERROR", String.format("worksheet \"%s\" has overlapping "
                    + "merged cell ranges at row %d, column %s", sheet_name, r[0] + 1,
                    SheetSource.getColumnName(hit)));
            }
            cols.set(start, end + 1);
            active.add(r);
        }
    }

    // applies merged_cells ("fill_right" or "fill") to a row
    private SheetSource.Row applyMerged(SheetSource.Row row) {
        int r0 = (int)(row.number - 1);
        boolean down = "fill".equals(merged_cells);
        for (int i = open_merged.size() - 1; i >= 0; --i) {
            if (open_merged.get(i)[1] < r0) {
                merged_anchors.remove(open_merged.remove(i));
            }
        }
        while (next_merged_region < merged_regions.size() && merged_regions.get(next_merged_region)[0] <= r0) {
            int[] region = merged_regions.get(next_merged_region++);
            if (region[1] >= r0) {
                open_merged.add(region);
            }
        }
        last_filled_cols = null;
        if (open_merged.isEmpty()) {
            return row;
        }
        ArrayList<Object> cells = null;
        for (int[] region : open_merged) {
            Object anchor;
            if (r0 == region[0]) {
                anchor = region[2] < row.cells.size() ? row.cells.get(region[2]) : null;
                if (down && region[1] > r0) {
                    merged_anchors.put(region, anchor);
                }
            } else if (!down) {
                continue;
            } else {
                anchor = merged_anchors.get(region);
            }
            if (!hasMergedValue(anchor)) {
                continue;
            }
            if (cells == null) {
                cells = new ArrayList<Object>(row.cells);
            }
            if (last_filled_cols == null) {
                last_filled_cols = new HashSet<Integer>();
            }
            int start_col = r0 == region[0] ? region[2] + 1 : region[2];
            int end_col = Math.min(region[3], limits.max_columns - 1);
            while (cells.size() <= end_col) {
                cells.add(null);
            }
            for (int c = start_col; c <= end_col; ++c) {
                cells.set(c, anchor);
                last_filled_cols.add(c);
            }
        }
        return cells == null ? row : new SheetSource.Row(row.number, cells, row.formulas);
    }

    // returns true if a merged range's first cell holds a non-blank value to propagate
    private static boolean hasMergedValue(Object anchor) {
        if (anchor == null) {
            return false;
        }
        if (anchor instanceof String) {
            return !((String)anchor).trim().isEmpty();
        }
        return true;
    }

    // refuses a header row where a merged cell gives its value to more than one header column
    private static void checkFilledHeaders(List<String> headers, List<Boolean> filled) {
        HashMap<String, Integer> counts = new HashMap<String, Integer>();
        for (String h : headers) {
            counts.merge(h, 1, Integer::sum);
        }
        for (int i = 0; i < headers.size() && i < filled.size(); ++i) {
            if (filled.get(i) && counts.get(headers.get(i)) > 1) {
                throw new QoreException("SPREADSHEET-OPTION-ERROR", String.format("the header row names more than one "
                    + "column \"%s\" with the \"merged_cells\" option, as a merged cell gives its value to several "
                    + "header cells; the values of the columns would replace each other in the records; read the "
                    + "header row as data, or give the column names with \"headers\"; headers: %s",
                    headers.get(i), headers));
            }
        }
    }

    // returns the text of a header cell, as the Excel data provider reads it
    private static String headerText(Object v) {
        if (v instanceof Double) {
            return String.format("%s", v);
        }
        if (v instanceof Boolean) {
            return ((Boolean)v) ? "true" : "false";
        }
        if (v instanceof SheetSource.CellError) {
            return "ERROR";
        }
        return toText(v).trim();
    }

    // returns true if the row has no value in the data columns; an error is a value
    private boolean isEmptyRow(SheetSource.Row r) {
        int end = width >= 0 ? first_col + width : r.cells.size();
        for (int c = first_col; c < end && c < r.cells.size(); ++c) {
            Object v = r.cells.get(c);
            if (v != null && !(v instanceof String && ((String)v).isEmpty())) {
                return false;
            }
        }
        return true;
    }

    // returns the next data row, or null at the end of the data: an empty row ends it unless empty rows are skipped
    // or returned; a returned empty row has no cells
    private SheetSource.Row nextDataRow() {
        while (!ended) {
            if (data_end_row > 0 && next_row > data_end_row) {
                ended = true;
                break;
            }
            SheetSource.Row r = ahead != null ? ahead : sourceRow();
            ahead = null;
            if (r != null && r.number < next_row) {
                continue;
            }
            if (r == null) {
                ended = true;
                break;
            }
            if (r.number > next_row) {
                // the rows before it are empty
                if (preserve_empty_rows) {
                    ahead = r;
                    return new SheetSource.Row(next_row++, new ArrayList<Object>());
                }
                if (!ignore_empty) {
                    ended = true;
                    break;
                }
                next_row = r.number;
                ahead = r;
                continue;
            }
            ++next_row;
            if (isEmptyRow(r)) {
                if (preserve_empty_rows) {
                    return new SheetSource.Row(r.number, new ArrayList<Object>());
                }
                if (!ignore_empty) {
                    ended = true;
                    break;
                }
                continue;
            }
            return r;
        }
        return null;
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
            idx.add(first_col + i);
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

    /**
     * Returns every worksheet of the workbook as a raw grid of cells, as the Excel data provider's profile action
     * reads it: {@code format}, {@code sheets} (each with {@code name}, {@code hidden}, {@code rows}: the values of
     * the rows from the first row of the worksheet, up to {@code max_rows} rows; {@code row_count}: the number of
     * rows, if more than were read; {@code merged}: the merged ranges, 0-based; and {@code formulas}: the formula
     * text by A1 reference) and {@code named_ranges}
     *
     * A value is a string, a number, a boolean or a date (in the time zone of the reader); an error cell holds its
     * error text (for example {@code #DIV/0!} or {@code #N/A}).
     *
     * @param max_rows the most rows read for each worksheet; the others are counted
     *
     * @throws QoreException {@code SPREADSHEET-OPTION-ERROR} {@code max_rows} is not positive
     */
    public Hash getGrid(long max_rows) {
        if (max_rows < 1) {
            throw new QoreException("SPREADSHEET-OPTION-ERROR", "max_rows must be positive; got " + max_rows);
        }
        merged_regions = null;
        List<SheetSource.SheetInfo> sheets = Poi.call(() -> source.getSheets(), "the worksheets of the "
            + describe(format) + " cannot be read");
        source.enableFormulas();
        source.setPreserveEmptyRows(false);
        ArrayList<Hash> grids = new ArrayList<Hash>();
        // the cells kept for all worksheets
        long cells = 0;
        for (SheetSource.SheetInfo si : sheets) {
            sheet_name = si.name;
            restart(si.index);
            ArrayList<Object> rows = new ArrayList<Object>();
            Hash formulas = new Hash();
            long row_count = 0;
            SheetSource.Row r;
            while ((r = sourceRow()) != null) {
                row_count = r.number;
                if (r.number > max_rows) {
                    continue;
                }
                while (rows.size() < r.number - 1) {
                    rows.add(new ArrayList<Object>());
                }
                ArrayList<Object> values = new ArrayList<Object>();
                for (Object v : r.cells) {
                    values.add(gridValue(v));
                }
                // trailing empty cells are left out
                while (!values.isEmpty() && values.get(values.size() - 1) == null) {
                    values.remove(values.size() - 1);
                }
                rows.add(values);
                cells += values.size() + 1;
                if (cells > MAX_GRID_CELLS) {
                    throw SpreadsheetLimits.limitError(String.format("the cells of the first %d rows of the "
                        + "worksheets are more than %d", max_rows, MAX_GRID_CELLS));
                }
                if (r.formulas != null) {
                    for (int c = 0; c < r.formulas.size(); ++c) {
                        if (r.formulas.get(c) != null) {
                            formulas.put(FormulaText.reference(r.number, c), r.formulas.get(c));
                        }
                    }
                }
            }
            long read_rows = Math.min(row_count, max_rows);
            while (rows.size() < read_rows) {
                rows.add(new ArrayList<Object>());
            }
            Hash g = new Hash();
            g.put("name", si.name);
            g.put("hidden", si.hidden);
            g.put("rows", rows);
            if (row_count > read_rows) {
                g.put("row_count", row_count);
            }
            ArrayList<Hash> merged = new ArrayList<Hash>();
            for (int[] m : source.getMerged()) {
                Hash h = new Hash();
                h.put("first_row", (long)m[0]);
                h.put("last_row", (long)m[1]);
                h.put("first_col", (long)m[2]);
                h.put("last_col", (long)m[3]);
                merged.add(h);
            }
            g.put("merged", merged);
            g.put("formulas", formulas);
            grids.add(g);
        }
        Hash named = new Hash();
        named.putAll(source.getNamedRanges());
        Hash rv = new Hash();
        rv.put("format", format);
        rv.put("sheets", grids);
        rv.put("named_ranges", named);
        return rv;
    }

    // returns the value of a cell of a grid
    private Object gridValue(Object v) {
        if (v instanceof SheetSource.CellError) {
            return v.toString();
        }
        if (v instanceof LocalDateTime) {
            return ZonedDateTime.of((LocalDateTime)v, zone);
        }
        return v;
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
            SheetSource.Row r = pending.isEmpty() ? nextDataRow() : pending.poll();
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
        int last = data_end_col >= 0 ? Math.min(data_end_col + 1, r.cells.size()) : r.cells.size();
        if (named_by_letter && last > first_col + col_names.size()) {
            for (int i = first_col + col_names.size(); i < last; ++i) {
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
        if (formula_field != null) {
            Hash f = null;
            for (int c = 0; c < col_names.size(); ++c) {
                String formula = r.formula(col_index[c]);
                if (formula != null) {
                    if (f == null) {
                        f = new Hash();
                    }
                    f.put(FormulaText.reference(r.number, col_index[c]), formula);
                }
            }
            h.put(formula_field, f);
        }
        if (source_row) {
            h.put("source_row", r.number);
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

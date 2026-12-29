/*  StrictSheetReader.java Copyright 2026 Qore Technologies, s.r.o.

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

import java.io.IOException;
import java.io.InputStream;
import java.math.BigDecimal;
import java.math.MathContext;
import java.math.RoundingMode;
import java.time.Duration;
import java.time.LocalDate;
import java.time.LocalDateTime;
import java.time.LocalTime;
import java.time.OffsetDateTime;
import java.time.ZoneId;
import java.time.ZonedDateTime;
import java.time.format.DateTimeParseException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.BitSet;
import java.util.Comparator;
import java.util.Enumeration;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.PriorityQueue;
import java.util.Set;

import javax.xml.stream.XMLStreamConstants;
import javax.xml.stream.XMLStreamException;
import javax.xml.stream.XMLStreamReader;

import org.apache.commons.compress.archivers.zip.ZipArchiveEntry;
import org.apache.poi.openxml4j.opc.OPCPackage;
import org.apache.poi.openxml4j.opc.PackagePart;
import org.apache.poi.openxml4j.opc.PackageRelationship;
import org.apache.poi.openxml4j.opc.PackageRelationshipTypes;
import org.apache.poi.openxml4j.opc.TargetMode;
import org.apache.poi.ss.usermodel.DateUtil;

import org.qore.jni.Hash;
import org.qore.jni.QoreException;

/**
 * Reads one worksheet of an .xlsx or .ods workbook for a program that processes its values
 *
 * A cell has a value only if the value can be taken as it is; any other cell has an error and what the file holds for
 * it.  The reader is separate from {@link SpreadsheetReader}, which gives what can be shown of a workbook.  It uses
 * the same archive and XML readers, and like it opens no file or URL and never follows a link.
 *
 * No message or argument of an exception holds the content of a cell.
 */
public final class StrictSheetReader {
    /** The error code of a workbook that is refused as a whole */
    public static final String STRICT_ERROR = "SPREADSHEET-STRICT-ERROR";

    /** The largest limits */
    public static final long MAX_SIZE = 32L * 1024 * 1024;
    public static final long MAX_UNCOMPRESSED_SIZE = 128L * 1024 * 1024;
    public static final long MAX_ROWS = 10000;
    public static final int MAX_COLUMNS = 100;
    public static final long MAX_CELLS = 1000000;
    public static final long MAX_HEADING_SIZE = 64 * 1024;
    /** The most columns of a worksheet whose headings or chosen columns are read */
    public static final int MAX_WIDTH = 512;
    /** The most entries of each list of a layout, and of the merged ranges of a grid */
    public static final int MAX_RANGES = 1000;
    /** The most names of worksheets in an error */
    public static final int MAX_NAMES = 50;
    /** The greatest size of all names of worksheets in an error together, in bytes in UTF-8 */
    public static final int MAX_NAMES_SIZE = 16 * 1024;

    private static final Comparator<long[]> MERGED_ORDER = Comparator.<long[]>comparingLong(m -> m[0])
        .thenComparingLong(m -> m[2]).thenComparingLong(m -> m[1]).thenComparingLong(m -> m[3]);

    // the errors of a cell
    private static final String ERR_FORMULA = "formula";
    private static final String ERR_PRECISION = "precision";
    private static final String ERR_EXTERNAL_LINK = "external_link";
    private static final String ERR_DATE_SERIAL = "date_serial";
    private static final String ERR_TIME_OF_DAY = "time_of_day";
    private static final String ERR_ELAPSED_TIME = "elapsed_time";
    private static final String ERR_UNKNOWN_FORMAT = "unknown_format";
    private static final String ERR_VALUE = "error_value";

    // the kinds of dates and times
    private static final String CLOCK = "clock";
    private static final String FRACTIONAL_TIME = "fractional_time";
    private static final String DURATION = "duration";
    private static final String DATE = "date";
    private static final String DATETIME = "datetime";

    // the first serial of the 1900 date system that names the same day in all programs: 1 March 1900; the system has a
    // 29 February 1900, and programs differ in how they number the days before it
    private static final double FIRST_SERIAL_1900 = 61;
    // the serials of the first day that no date can have: 1 January 10000
    private static final double END_SERIAL_1900 = 2958466;
    private static final double END_SERIAL_1904 = END_SERIAL_1900 - 1462;
    private static final long MILLIS_PER_DAY = 24L * 60 * 60 * 1000;
    private static final long NANOS_PER_DAY = MILLIS_PER_DAY * 1000000;
    // the most digits that programs write for a double
    private static final int MAX_DIGITS = 17;
    // the longest text of a number that is read: more characters than any double needs
    private static final int MAX_NUMBER_TEXT = 1100;

    // a cell: a value, or an error with what the file holds
    private static final class Cell {
        Object value;
        String error;
        String text;
        Object cached_value;
        boolean formula;
        // true if the file has the content only once for this cell and others
        boolean copy;

        // what the file has for a number, a date or a time, also for the result of a formula
        // the number
        String number_text;
        // true for a number that is a date or time by its format in .xlsx; and the number, or null if it cannot be read
        // as a finite one
        boolean dated;
        Double serial;
        // a date; and true if the file gives it without a time
        LocalDateTime date;
        boolean date_only;
        // a time without a date, in nanoseconds
        Long nanos;
        // the name of the .ods style
        String style;

        // what is told of it, if that is asked for
        String number_format;
        Integer zero_pad_digits;
        String time_kind;
        String cached_error;

        static Cell value(Object v) {
            Cell c = new Cell();
            c.value = v;
            return c;
        }

        static Cell error(String error, String text) {
            Cell c = new Cell();
            c.error = error;
            c.text = text;
            return c;
        }

        // returns true for an empty string, which is no value
        boolean isEmpty() {
            return error == null && "".equals(value);
        }

        /*  Returns the cell of a formula with the given result.  Only a result that could be taken as it is becomes the
            cached value; of any other one, the text is given.
        */
        static Cell formula(String error, Cell result) {
            Cell c = new Cell();
            c.error = error;
            c.formula = true;
            if (result != null) {
                c.cached_value = result.value;
                c.text = result.text;
                c.copy = result.copy;
                c.cached_error = result.error;
                c.copyFacts(result);
            }
            return c;
        }

        private void copyFacts(Cell c) {
            number_text = c.number_text;
            dated = c.dated;
            serial = c.serial;
            date = c.date;
            date_only = c.date_only;
            nanos = c.nanos;
            style = c.style;
        }

        // returns the cell with what its format tells
        Cell describe(StrictFormat f) {
            Cell c = new Cell();
            c.value = value;
            c.error = error;
            c.text = text;
            c.cached_value = cached_value;
            c.formula = formula;
            c.cached_error = cached_error;
            c.copyFacts(this);
            if (number_text != null) {
                c.number_format = f.number_format;
                c.zero_pad_digits = f.digits;
            }
            c.time_kind = timeKind(f);
            return c;
        }

        private String timeKind(StrictFormat f) {
            if (dated) {
                if (serial == null) {
                    return StrictFormat.UNKNOWN;
                }
                double d = serial;
                if (f.elapsed) {
                    return DURATION;
                }
                if (d < 0) {
                    return StrictFormat.UNKNOWN;
                }
                long ms = Math.round((d - Math.floor(d)) * MILLIS_PER_DAY);
                if (d < 1) {
                    // midnight of the first day of the date system, or a time
                    return ms == 0 && !f.shows_time ? DATE : clock(ms);
                }
                return ms % MILLIS_PER_DAY == 0 && !f.shows_time ? DATE : DATETIME;
            }
            if (date != null) {
                boolean no_time = f.is_date ? !f.shows_time : date_only;
                return no_time && date.toLocalTime().equals(LocalTime.MIDNIGHT) ? DATE : DATETIME;
            }
            if (nanos != null) {
                if (nanos < 0 || nanos >= NANOS_PER_DAY || f.elapsed) {
                    return DURATION;
                }
                // the length alone does not tell a time of day from a short duration
                return f.is_date ? clock(millis(nanos)) : StrictFormat.UNKNOWN;
            }
            return null;
        }

        private static String clock(long ms) {
            // the last half millisecond of a day does not become the next day
            return Math.min(ms, MILLIS_PER_DAY - 1) % 1000 == 0 ? CLOCK : FRACTIONAL_TIME;
        }
    }

    // a workbook that is refused; raised as a QoreException, and told by its class from one of the archive reader
    private static final class Refused extends RuntimeException {
        private static final long serialVersionUID = 1L;
        final String err;
        final transient Hash arg;

        Refused(String err, String desc, Hash arg) {
            super(desc);
            this.err = err;
            this.arg = arg;
        }
    }

    // what is read of the worksheet: its cells, its header row, or where its cells are without their values
    private enum Mode { GRID, HEADINGS, LAYOUT }

    private final Mode mode;
    private final long max_size;
    private final long max_uncompressed_size;
    private final long max_rows;
    // the most columns that the worksheet can have
    private final int max_columns;
    private final long max_cells;
    private final long max_heading_size;
    // the 0-based header row
    private final long header_row;
    // the chosen columns in their order, and by column the place in that order, or -1; null if all columns are read
    private final long[] columns;
    private final int[] places;
    // the columns that are not chosen and have a cell after the header row that is not empty
    private final BitSet other = new BitSet();
    // true if the formats of the cells are told
    private final boolean formats;
    private final ZoneId zone = ZoneId.systemDefault();

    private InMemoryZip zip;
    // the unpacked size of the workbook, with the repeats of its content
    private long unpacked;
    private String format;
    private String sheet_name;

    // the result: the cells of the rows from the header row on
    private final ArrayList<Hash> rows = new ArrayList<Hash>();
    // what is told of the cells of the row that is read, by key and column
    private final Map<String, List<Object>> row_info = new HashMap<String, List<Object>>();
    private long last_row = -1;
    private int last_col = -1;
    // the last column with a cell that is not empty, also if it is not chosen; last_row counts these cells as well
    private int sheet_last_col = -1;
    // the cells kept after the header row, and the bytes of the texts in the header row
    private long cell_count;
    private long heading_size;
    // the positions of the hidden rows and columns
    private final BitSet hidden_rows = new BitSet();
    private final BitSet hidden_cols = new BitSet();
    // the merged ranges {first row, last row, first column, last column, times that it is repeated in the rows below,
    // times in the columns to the right}, 0-based, without those that cannot be among the first MAX_RANGES + 1 of the
    // result; the last one is on top
    private final PriorityQueue<long[]> merged = new PriorityQueue<long[]>(MERGED_ORDER.reversed());
    // by column, the last row of the last formula seen that gives the cells of a range, and that formula's error; only
    // the first cell of the range has the formula
    private final long[] filled_to;
    private final String[] filled_by;
    private final Hash options;

    private StrictSheetReader(Hash opts) {
        options = opts;
        mode = Mode.valueOf(opts.getString("mode"));
        max_size = option(opts, "max_size", 1, MAX_SIZE);
        max_uncompressed_size = option(opts, "max_uncompressed_size", 1, MAX_UNCOMPRESSED_SIZE);
        header_row = mode == Mode.LAYOUT ? 0 : option(opts, "header_row", 0, SpreadsheetLimits.EXCEL_MAX_ROWS - 1);
        max_rows = mode == Mode.GRID ? option(opts, "max_rows", 1, MAX_ROWS) : SpreadsheetLimits.EXCEL_MAX_ROWS;
        max_cells = mode == Mode.GRID ? option(opts, "max_cells", 1, MAX_CELLS) : 0;
        max_heading_size = mode == Mode.HEADINGS ? option(opts, "max_heading_size", 1, MAX_HEADING_SIZE) : 0;
        formats = mode == Mode.GRID && opts.getBool("formats");
        List<Object> choice = mode == Mode.GRID && opts.get("columns") != null ? opts.getList("columns") : null;
        if (choice == null) {
            columns = null;
            places = null;
            max_columns = mode == Mode.LAYOUT ? SpreadsheetLimits.EXCEL_MAX_COLUMNS
                : (int)option(opts, "max_columns", 1, mode == Mode.GRID ? MAX_COLUMNS : MAX_WIDTH);
        } else {
            max_columns = MAX_WIDTH;
            check("max_columns", choice.size(), 1, option(opts, "max_columns", 1, MAX_COLUMNS));
            columns = new long[choice.size()];
            places = new int[MAX_WIDTH];
            Arrays.fill(places, -1);
            for (int i = 0; i < columns.length; ++i) {
                columns[i] = ((Number)choice.get(i)).longValue();
                check("columns", columns[i], i == 0 ? 0 : columns[i - 1] + 1, MAX_WIDTH - 1);
                places[(int)columns[i]] = i;
            }
        }
        // a layout looks at the ranges of formulas in the columns that the other modes can read
        filled_to = new long[Math.min(max_columns, MAX_WIDTH)];
        filled_by = new String[filled_to.length];
    }

    private static long option(Hash opts, String name, long min, long max) {
        long rv = opts.getLong(name);
        check(name, rv, min, max);
        return rv;
    }

    private static void check(String name, long v, long min, long max) {
        if (v < min || v > max) {
            throw new QoreException("SPREADSHEET-OPTION-ERROR", String.format("limit \"%s\" must be between %d and "
                + "%d; got %d", name, min, max, v));
        }
    }

    /**
     * Reads a worksheet
     *
     * @param data the workbook
     * @param sheet the name of the worksheet, or null for the only visible one
     * @param opts what is read, all of it but {@code columns} required for its {@code mode}:
     * - {@code mode}: {@code GRID}, {@code HEADINGS} or {@code LAYOUT}
     * - {@code max_size}: the largest workbook in bytes
     * - {@code max_uncompressed_size}: the most bytes of the unpacked parts of the workbook together, with the repeats
     *   of its content
     * - {@code header_row}: the 0-based header row (not for a layout)
     * - {@code max_columns}: the most columns that are read (not for a layout)
     * - {@code max_rows}: the most rows after the header row (for a grid)
     * - {@code max_cells}: the most cells after the header row that are not empty (for a grid)
     * - {@code formats}: true to tell the formats of the cells (for a grid)
     * - {@code columns}: the chosen columns in ascending order (for a grid)
     * - {@code max_heading_size}: the most bytes of the texts in the header row (for the headings)
     * @return {@code format}, {@code name}, {@code column_count}, {@code row_count}, {@code hidden_rows},
     * {@code hidden_columns}, {@code merged}, {@code more_merged} and {@code rows}: for each row with a cell that is
     * not empty, {@code row}, its 0-based position, and {@code values}, the values by column; null stands for an empty
     * cell and a hash for a cell with an {@code error}; with formats, also {@code number_text}, {@code number_format},
     * {@code zero_pad_digits}, {@code time_kind} and {@code cached_error}, each a list by column, if a cell of the row
     * has it; for a grid of chosen columns, also {@code columns}, and the lists have the chosen columns only, and
     * {@code other_columns}, the ranges of the other ones that are not empty after the header row; for the
     * headings, only {@code format}, {@code name}, {@code column_count} and {@code rows}; for a layout, see
     * {@link #layout()}
     *
     * @throws QoreException {@code SPREADSHEET-STRICT-ERROR} the workbook is refused; {@code SPREADSHEET-FORMAT-ERROR}
     * the data is not a valid .xlsx or .ods workbook; {@code SPREADSHEET-OPTION-ERROR} a limit is not valid
     */
    public static Hash read(byte[] data, String sheet, Hash opts) {
        StrictSheetReader r = new StrictSheetReader(opts);
        return Poi.call(() -> {
            try {
                return r.readData(data, sheet);
            } catch (Refused e) {
                throw e.arg == null ? new QoreException(e.err, e.getMessage())
                    : new QoreException(e.err, e.getMessage(), e.arg);
            }
        }, "SPREADSHEET-FORMAT-ERROR", "the workbook cannot be read");
    }

    private Hash readData(byte[] data, String sheet) throws IOException {
        if (data == null || data.length == 0) {
            throw formatError("the data is empty", null);
        }
        if (data.length > max_size) {
            throw limitError("max_size", max_size);
        }
        format = SpreadsheetReader.detectFormat(data);
        if (!"xlsx".equals(format) && !"ods".equals(format)) {
            throw formatError("the data is not an .xlsx or .ods spreadsheet", null);
        }
        try {
            open(data);
            try {
                measure();
                if ("xlsx".equals(format)) {
                    readXlsx(sheet);
                } else {
                    readOds(data, sheet);
                }
            } finally {
                zip.close();
            }
        } catch (Refused e) {
            throw e;
        } catch (Exception e) {
            for (Throwable t = e; t != null && t != t.getCause(); t = t.getCause()) {
                if (t instanceof Refused) {
                    throw (Refused)t;
                }
                if (t instanceof QoreException) {
                    // a limit of the archive reader
                    throw limitError("max_uncompressed_size", max_uncompressed_size);
                }
            }
            // the message of the original error can hold content of the workbook
            throw formatError("the data is not a valid ." + format + " spreadsheet", e);
        }
        return mode == Mode.LAYOUT ? layout() : result();
    }

    private void open(byte[] data) throws IOException {
        try {
            // the size of all parts together is limited, so the ratio is not
            zip = new InMemoryZip(data, new SpreadsheetLimits(max_size, max_uncompressed_size, max_rows, max_columns),
                "workbook");
        } catch (QoreException e) {
            throw limitError("archive_entries", SpreadsheetLimits.MAX_ARCHIVE_ENTRIES);
        }
    }

    // counts the unpacked size of all parts, as they are and not as the archive declares them
    private void measure() throws IOException {
        Set<String> names = new HashSet<String>();
        byte[] buf = new byte[65536];
        Enumeration<? extends ZipArchiveEntry> e = zip.getEntries();
        while (e.hasMoreElements()) {
            ZipArchiveEntry entry = e.nextElement();
            if (!names.add(entry.getName())) {
                throw formatError("the archive has two parts with the same name", null);
            }
            if (entry.isDirectory()) {
                continue;
            }
            try (InputStream in = zip.getRawInputStream(entry)) {
                int n;
                while ((n = in.read(buf)) > 0) {
                    addUnpacked(n, 1);
                }
            }
        }
    }

    // adds content to the unpacked size, checking the limit before the content is built
    private void addUnpacked(long size, long times) {
        if (size <= 0 || times <= 0) {
            return;
        }
        long left = max_uncompressed_size - unpacked;
        if (size > left || times > left / size) {
            throw limitError("max_uncompressed_size", max_uncompressed_size);
        }
        unpacked += size * times;
    }

    // ------------------------------------------------------------------------------------------------ errors

    private static Refused strictError(String reason, String desc, Object... args) {
        Hash h = new Hash();
        h.put("reason", reason);
        for (int i = 0; i < args.length; i += 2) {
            h.put((String)args[i], args[i + 1]);
        }
        return new Refused(STRICT_ERROR, desc, h);
    }

    /*  An error of the choice of a worksheet: {@code sheet} is the name that was given, if any, and
        {@code visible_sheets} has up to MAX_NAMES names of visible worksheets in their order, with at most
        MAX_NAMES_SIZE bytes; a name that does not fit is left out, and shorter ones after it can follow;
        {@code more_visible_sheets} tells if there are others.  A hidden worksheet is never named, except by the caller.
    */
    private static Refused sheetError(String reason, String desc, List<SheetSource.SheetInfo> sheets, String sheet) {
        List<String> names = new ArrayList<String>();
        boolean more = false;
        int size = 0;
        for (SheetSource.SheetInfo si : sheets) {
            if (si.hidden) {
                continue;
            }
            if (names.size() == MAX_NAMES) {
                more = true;
                break;
            }
            // the file gives the names, and neither format limits them here; a text has at least one byte for each
            // character, so that a long one is not converted
            int left = MAX_NAMES_SIZE - size;
            int length = si.name.length() > left ? left + 1
                : si.name.getBytes(java.nio.charset.StandardCharsets.UTF_8).length;
            if (length > left) {
                more = true;
                continue;
            }
            size += length;
            names.add(si.name);
        }
        Refused rv = strictError(reason, desc, "visible_sheets", names.toArray(new String[0]), "more_visible_sheets",
            more);
        if (sheet != null) {
            rv.arg.put("sheet", sheet);
        }
        return rv;
    }

    private static Refused limitError(String limit, long max) {
        return strictError("limit", String.format("the workbook exceeds the limit \"%s\" (%d)", limit, max),
            "limit", limit, "max", max);
    }

    private static Refused formatError(String desc, Exception e) {
        String where = "";
        if (e instanceof XMLStreamException && ((XMLStreamException)e).getLocation() != null) {
            where = String.format(" (invalid XML in line %d, column %d of a part)",
                ((XMLStreamException)e).getLocation().getLineNumber(),
                ((XMLStreamException)e).getLocation().getColumnNumber());
        } else if (e != null) {
            where = " (" + e.getClass().getSimpleName() + ")";
        }
        return new Refused("SPREADSHEET-FORMAT-ERROR", desc + where, null);
    }

    // an error of a cell that is not valid, with its 0-based position
    private static Refused cellError(long row, long col, String desc) {
        Hash h = new Hash();
        h.put("row", row);
        h.put("col", col);
        return new Refused("SPREADSHEET-FORMAT-ERROR", String.format("the cell in row %d, column %d (counted "
            + "from 0) %s", row, col, desc), h);
    }

    // ------------------------------------------------------------------------------------------------ the result

    // checks the position of a cell against the limits
    private void checkPosition(long row, long col) {
        checkColumn(col);
        // a layout has the rows of the file formats
        if (mode == Mode.LAYOUT ? row >= max_rows : row - header_row > max_rows) {
            throw limitError("max_rows", max_rows);
        }
    }

    // checks the column of a cell that is not empty, also if the column is not chosen
    private void checkColumn(long col) {
        if (col >= max_columns) {
            throw limitError("max_columns", max_columns);
        }
    }

    // returns true if one of the columns is read
    private boolean isRead(long col, long count) {
        if (places == null) {
            return true;
        }
        for (long i = col; i < Math.min(col + count, max_columns); ++i) {
            if (places[(int)i] >= 0) {
                return true;
            }
        }
        return false;
    }

    /*  Records the columns of a cell that are not chosen, if it is not empty; the cell is in the given rows, up to the
        one before "stop", and columns.  An empty string counts in the rows where a formula gives it.  Returns the row
        after the last one with content, or "first" if there is none.
    */
    private long useOther(long first, long stop, long col, long count, boolean empty) {
        long end = first;
        for (long i = col; i < Math.min(col + count, max_columns); ++i) {
            if (places[(int)i] >= 0 || empty && filledBy(first, i) == null) {
                continue;
            }
            // the last row with content
            long row = empty ? Math.min(filled_to[(int)i], stop - 1) : stop - 1;
            checkPosition(row, i);
            end = Math.max(end, row + 1);
            last_row = Math.max(last_row, row);
            sheet_last_col = Math.max(sheet_last_col, (int)i);
            if (row > header_row) {
                other.set((int)i);
            }
        }
        return end;
    }

    // records that a cell of a column that is read is not empty
    private void use(long row, long col) {
        last_row = Math.max(last_row, row);
        last_col = Math.max(last_col, (int)col);
        sheet_last_col = Math.max(sheet_last_col, last_col);
    }

    // adds a cell of a row to the result, after the ones before it; all content that is given back goes through here,
    // so a further copy of content that the file has only once is counted here and nowhere else
    private void addCell(List<Object> cells, long row, long col, Cell c, boolean copy) {
        checkPosition(row, col);
        use(row, col);
        if (mode == Mode.LAYOUT) {
            return;
        }
        // the header row does not count, as for max_rows
        if (mode == Mode.GRID && row > header_row && ++cell_count > max_cells) {
            throw limitError("max_cells", max_cells);
        }
        if (mode == Mode.HEADINGS) {
            heading_size += textSize(c.value) + textSize(c.text) + textSize(c.cached_value);
            if (heading_size > max_heading_size) {
                throw limitError("max_heading_size", max_heading_size);
            }
        }
        if (copy) {
            addUnpacked(size(c.value) + size(c.text) + size(c.cached_value) + (formats ? size(c.number_text) : 0), 1);
        }
        Object v = c.value;
        if (c.error != null) {
            Hash h = new Hash();
            h.put("error", c.error);
            if (c.text != null) {
                h.put("text", c.text);
            }
            if (c.cached_value != null) {
                h.put("cached_value", c.cached_value);
            }
            v = h;
        }
        // the lists have only the chosen columns
        long place = places == null ? col : places[(int)col];
        while (cells.size() < place) {
            cells.add(null);
        }
        cells.add(v);
        if (formats) {
            addInfo("number_text", place, c.number_text);
            addInfo("number_format", place, c.number_format);
            addInfo("zero_pad_digits", place, c.zero_pad_digits);
            addInfo("time_kind", place, c.time_kind);
            addInfo("cached_error", place, c.cached_error);
        }
    }

    // adds what is told of a cell of the current row; lists of plain values are passed to Qore much faster than hashes
    private void addInfo(String key, long place, Object v) {
        if (v != null) {
            List<Object> l = row_info.computeIfAbsent(key, k -> new ArrayList<Object>());
            while (l.size() < place) {
                l.add(null);
            }
            l.add(v);
        }
    }

    // adds a row that has a cell that is not empty, also if none of its columns is chosen
    private void addRow(long row, List<Object> cells) {
        if (mode != Mode.LAYOUT) {
            Hash h = new Hash();
            h.put("row", row);
            h.put("values", cells.toArray());
            for (Map.Entry<String, List<Object>> i : row_info.entrySet()) {
                h.put(i.getKey(), i.getValue().toArray());
            }
            rows.add(h);
        }
        row_info.clear();
    }

    // records a formula in the given row that gives the cells of a range
    private void fill(long row, long[] range, String error) {
        for (long c = range[2]; c <= Math.min(range[3], filled_by.length - 1); ++c) {
            if (range[0] <= row && (filled_by[(int)c] == null || filled_to[(int)c] <= Math.max(range[1], row))) {
                filled_to[(int)c] = range[1];
                filled_by[(int)c] = error;
            }
        }
    }

    // returns the error of the formula that gives a cell of its range, or null if there is none
    private String filledBy(long row, long col) {
        return col < filled_by.length && filled_by[(int)col] != null && row <= filled_to[(int)col]
            ? filled_by[(int)col] : null;
    }

    // returns the last row that a formula gives in one of the columns, or -1
    private long filledTo(long col, long cols) {
        long rv = -1;
        for (long c = col; c < Math.min(col + cols, filled_by.length); ++c) {
            if (filled_by[(int)c] != null) {
                rv = Math.max(rv, filled_to[(int)c]);
            }
        }
        return rv;
    }

    // hides rows or columns; the file can have any positions, and those after the last one that is read do not matter
    private static void hide(BitSet hidden, long first, long last, long max) {
        first = Math.max(first, 0);
        last = Math.min(last, max - 1);
        if (first <= last) {
            hidden.set((int)first, (int)last + 1);
        }
    }

    private void hideRows(long first, long last) {
        hide(hidden_rows, first, last, SpreadsheetLimits.EXCEL_MAX_ROWS + MAX_ROWS);
    }

    private void hideColumns(long first, long last) {
        hide(hidden_cols, first, last, SpreadsheetLimits.EXCEL_MAX_COLUMNS);
    }

    // returns the positions that are set from the first to the last one given
    private static List<Long> positions(BitSet set, long first, long last) {
        List<Long> rv = new ArrayList<Long>();
        for (int i = set.nextSetBit((int)first); i >= 0 && i <= last; i = set.nextSetBit(i + 1)) {
            rv.add((long)i);
        }
        return rv;
    }

    /*  Returns the first column at which a merged range, which can be repeated in the given number of columns, touches
        a column that is read, or -1 if it cannot be in the result: it has one cell, ends before the header row, or
        touches no such column.
    */
    private int mergedColumn(long[] range, long rows, long cols) {
        if (range[1] == range[0] && range[3] == range[2] || range[1] + rows - 1 < header_row) {
            return -1;
        }
        for (long i = range[2]; i < Math.min(range[2] + cols, max_columns); ++i) {
            if (isRead(i, range[3] - range[2] + 1)) {
                return (int)i;
            }
        }
        return -1;
    }

    // puts the merged ranges that touch the header row or the data, and a column that is read, in their order
    private void putMerged(Hash rv) {
        List<long[]> sorted = new ArrayList<long[]>(merged);
        sorted.sort(MERGED_ORDER);
        List<Hash> ranges = new ArrayList<Hash>();
        // the repeats of ranges that start in the same row are repeated in the same rows
        for (int from = 0, to = 0; from < sorted.size() && ranges.size() <= MAX_RANGES; from = to) {
            long row = sorted.get(from)[0];
            while (to < sorted.size() && sorted.get(to)[0] == row) {
                ++to;
            }
            long repeats = sorted.get(from)[4];
            for (long i = repeats > 1 ? Math.max(header_row - row, 0) : 0;
                    i < repeats && row + i <= last_row && ranges.size() <= MAX_RANGES; ++i) {
                int before = ranges.size();
                for (int k = from; k < to; ++k) {
                    long[] m = sorted.get(k);
                    for (long j = 0; j < m[5] && m[2] + j <= sheet_last_col && ranges.size() <= MAX_RANGES; ++j) {
                        if (isRead(m[2] + j, m[3] - m[2] + 1)) {
                            ranges.add(mergedRange(m, i, j));
                        }
                    }
                }
                if (ranges.size() == before) {
                    // none of them touches the columns with cells
                    break;
                }
            }
        }
        putLimited(rv, "merged", ranges);
    }

    private Hash result() {
        Hash rv = new Hash();
        rv.put("format", format);
        rv.put("name", sheet_name);
        rv.put("column_count", (long)last_col + 1);
        rv.put("rows", rows.toArray(new Hash[0]));
        if (mode == Mode.HEADINGS) {
            return rv;
        }
        rv.put("row_count", Math.max(0, last_row - header_row));
        rv.put("hidden_rows", positions(hidden_rows, header_row, last_row).toArray(new Long[0]));
        List<Long> cols = positions(hidden_cols, 0, sheet_last_col);
        cols.removeIf(c -> !isRead(c, 1));
        rv.put("hidden_columns", cols.toArray(new Long[0]));
        putMerged(rv);
        if (columns != null) {
            Long[] chosen = new Long[columns.length];
            for (int i = 0; i < chosen.length; ++i) {
                chosen[i] = columns[i];
            }
            rv.put("columns", chosen);
            // there are fewer than MAX_RANGES columns
            rv.put("other_columns", ranges(other, MAX_WIDTH - 1).toArray(new Hash[0]));
        }
        return rv;
    }

    // returns a merged range, repeated the given numbers of times
    private static Hash mergedRange(long[] m, long rows, long cols) {
        Hash h = new Hash();
        h.put("first_row", m[0] + rows);
        h.put("last_row", m[1] + rows);
        h.put("first_col", m[2] + cols);
        h.put("last_col", m[3] + cols);
        return h;
    }

    /*  Returns the layout: {@code format}, {@code name}, {@code row_count} and {@code column_count} up to the last cell
        that is not empty, and up to MAX_RANGES entries of {@code hidden_rows} and {@code hidden_columns}, as ranges
        ({@code first}, {@code last}), and {@code merged}, all in the order of their positions;
        {@code more_hidden_rows}, {@code more_hidden_columns} and {@code more_merged} tell if there are others.
    */
    private Hash layout() {
        Hash rv = new Hash();
        rv.put("format", format);
        rv.put("name", sheet_name);
        rv.put("row_count", last_row + 1);
        rv.put("column_count", (long)last_col + 1);
        putLimited(rv, "hidden_rows", ranges(hidden_rows, last_row));
        putLimited(rv, "hidden_columns", ranges(hidden_cols, last_col));
        putMerged(rv);
        return rv;
    }

    // returns the ranges of the positions that are set up to the last one given, but at most one more than MAX_RANGES
    private static List<Hash> ranges(BitSet set, long last) {
        List<Hash> rv = new ArrayList<Hash>();
        for (int i = set.nextSetBit(0); i >= 0 && i <= last && rv.size() <= MAX_RANGES; ) {
            int end = set.nextClearBit(i);
            Hash h = new Hash();
            h.put("first", (long)i);
            h.put("last", Math.min(end - 1, last));
            rv.add(h);
            i = set.nextSetBit(end);
        }
        return rv;
    }

    private static void putLimited(Hash rv, String key, List<Hash> l) {
        boolean more = l.size() > MAX_RANGES;
        rv.put(key, (more ? l.subList(0, MAX_RANGES) : l).toArray(new Hash[0]));
        rv.put("more_" + key, more);
    }

    // returns the position of the worksheet to read
    private int select(List<SheetSource.SheetInfo> sheets, String sheet) {
        int rv = -1;
        int visible = 0;
        for (int i = 0; i < sheets.size(); ++i) {
            SheetSource.SheetInfo si = sheets.get(i);
            if (sheet == null) {
                if (!si.hidden) {
                    ++visible;
                    rv = i;
                }
            } else if (si.name.equals(sheet)) {
                if (si.hidden) {
                    throw sheetError("sheet_hidden", "the worksheet with the given name is hidden", sheets, sheet);
                }
                rv = i;
                break;
            }
        }
        if (sheet == null && visible > 1) {
            throw sheetError("several_visible_sheets", String.format("the workbook has %d visible worksheets; give "
                + "the name of one", visible), sheets, null);
        }
        if (rv < 0) {
            throw sheet == null
                ? sheetError("no_visible_sheet", "the workbook has no visible worksheet", sheets, null)
                : sheetError("sheet_not_found", "the workbook has no worksheet with the given name", sheets, sheet);
        }
        sheet_name = sheets.get(rv).name;
        return rv;
    }

    // ------------------------------------------------------------------------------------------------ numbers

    // reads a number, or returns null if the text is not one
    private static BigDecimal decimal(String text) {
        if (text.length() > MAX_NUMBER_TEXT) {
            return null;
        }
        try {
            return new BigDecimal(text);
        } catch (NumberFormatException e) {
            return null;
        }
    }

    /**
     * Returns true if the text of a number names the double that is read from it
     *
     * A whole number must be the double exactly.  Any other number names the double if it is the double rounded to the
     * digits of the text, at most 17, which are the most that programs write; this holds for every text of up to 15
     * digits in the range of the normal doubles.
     */
    static boolean isExact(BigDecimal t, double d) {
        if (Double.isInfinite(d) || Double.isNaN(d)) {
            return false;
        }
        if (d == 0) {
            return t.signum() == 0;
        }
        BigDecimal exact = new BigDecimal(d);
        if (t.compareTo(exact) == 0) {
            return true;
        }
        BigDecimal s = t.stripTrailingZeros();
        return s.scale() > 0 && s.precision() <= MAX_DIGITS
            && s.compareTo(exact.round(new MathContext(s.precision(), RoundingMode.HALF_EVEN))) == 0;
    }

    private static Cell number(String text, long row, long col) {
        String s = text.trim();
        BigDecimal t = decimal(s);
        if (t == null) {
            if (s.length() > MAX_NUMBER_TEXT) {
                Cell rv = Cell.error(ERR_PRECISION, s);
                rv.number_text = s;
                return rv;
            }
            throw cellError(row, col, "has an invalid number");
        }
        double d = Double.parseDouble(s);
        Cell rv = isExact(t, d) ? Cell.value(d) : Cell.error(ERR_PRECISION, s);
        rv.number_text = s;
        return rv;
    }

    // returns the number of a cell from number(), also if it was not taken as it is; null if it is not a finite one
    private static Double finite(Cell c) {
        if (c.error == null) {
            return (Double)c.value;
        }
        if (decimal(c.number_text) == null) {
            return null;
        }
        double d = Double.parseDouble(c.number_text);
        return Double.isInfinite(d) ? null : Double.valueOf(d);
    }

    // returns the cell of a date; a time that the clocks of the time zone skip would be another one
    private Cell date(LocalDateTime v, String text) {
        ZonedDateTime rv = ZonedDateTime.of(v, zone);
        return rv.toLocalDateTime().equals(v) ? Cell.value(rv) : Cell.error(ERR_DATE_SERIAL, text);
    }

    // returns the cell of a time without a date, given in nanoseconds; text is what the file has
    private static Cell time(long nanos, String text) {
        // a longer time is not a time of day
        Cell rv = nanos < 0 || nanos >= NANOS_PER_DAY ? Cell.error(ERR_ELAPSED_TIME, text)
            : Cell.error(ERR_TIME_OF_DAY, timeText(LocalTime.ofNanoOfDay(millis(nanos) * 1000000)));
        rv.nanos = nanos;
        return rv;
    }

    // returns a time of day in the milliseconds that programs count in; the last one does not become the next day
    private static long millis(long nanos) {
        return Math.min((nanos + 500000) / 1000000, MILLIS_PER_DAY - 1);
    }

    // returns a time as HH:MM:SS, with a fraction if there is one
    private static String timeText(LocalTime t) {
        String rv = String.format("%02d:%02d:%02d", t.getHour(), t.getMinute(), t.getSecond());
        return t.getNano() == 0 ? rv
            : rv + String.format(".%09d", t.getNano()).replaceFirst("0+$", "");
    }

    // returns the cell of the serial of a date
    private Cell serial(double d, boolean date1904, boolean elapsed, String text) {
        if (elapsed) {
            // a number of hours, such as 1500:00, and no day
            return Cell.error(ERR_ELAPSED_TIME, text);
        }
        if (d >= 0 && d < 1) {
            // the milliseconds that programs count in; the last one does not become the next day
            return time(Math.min(Math.round(d * MILLIS_PER_DAY), MILLIS_PER_DAY - 1) * 1000000, text);
        }
        if (date1904 ? (d < 0 || d >= END_SERIAL_1904) : (d < FIRST_SERIAL_1900 || d >= END_SERIAL_1900)) {
            return Cell.error(ERR_DATE_SERIAL, text);
        }
        return date(DateUtil.getLocalDateTime(d, date1904), text);
    }

    // ------------------------------------------------------------------------------------------------ .xlsx

    private void readXlsx(String sheet) throws Exception {
        XlsxSource.allowArchiveEntries();
        OPCPackage pkg = OPCPackage.open(zip);
        try {
            PackageRelationship main = pkg.getRelationshipsByType(PackageRelationshipTypes.CORE_DOCUMENT)
                .getRelationship(0);
            PackagePart workbook = main == null ? null : pkg.getPart(main);
            if (workbook == null) {
                throw formatError("the workbook has no main part", null);
            }
            List<SheetSource.SheetInfo> sheets = new ArrayList<SheetSource.SheetInfo>();
            List<PackageRelationship> rels = new ArrayList<PackageRelationship>();
            boolean date1904 = false;
            try (InputStream in = workbook.getInputStream()) {
                XMLStreamReader x = Xml.reader(in);
                while (x.hasNext()) {
                    if (x.next() != XMLStreamConstants.START_ELEMENT) {
                        continue;
                    }
                    if ("workbookPr".equals(x.getLocalName())) {
                        date1904 = isTrue(Xml.attr(x, "date1904"));
                    } else if ("sheet".equals(x.getLocalName())) {
                        String name = Xml.attr(x, "name");
                        String id = Xml.attr(x, "id");
                        PackageRelationship rel = id == null ? null : workbook.getRelationship(id);
                        if (name == null || rel == null) {
                            throw formatError("a worksheet has no name or no part", null);
                        }
                        // a chart sheet or a macro sheet has no cells
                        if (rel.getRelationshipType().endsWith("/worksheet")) {
                            String state = Xml.attr(x, "state");
                            sheets.add(new SheetSource.SheetInfo(name, sheets.size(), state != null
                                && !"visible".equals(state)));
                            rels.add(rel);
                        }
                    }
                }
            }
            PackageRelationship rel = rels.get(select(sheets, sheet));
            PackagePart part = part(workbook, rel);
            XlsxStyles styles = new XlsxStyles(workbook);
            Set<Integer> needed = null;
            if (mode == Mode.HEADINGS) {
                // the header row is read twice in the same way: the first time only to know its shared strings
                SharedStrings used = new SharedStrings();
                try (InputStream in = part.getInputStream()) {
                    new StrictSheetReader(options).new XlsxCells(date1904, used, styles).read(Xml.reader(in));
                }
                needed = used.needed;
            }
            XlsxCells cells = new XlsxCells(date1904, new SharedStrings(workbook, mode == Mode.LAYOUT, needed), styles);
            try (InputStream in = part.getInputStream()) {
                cells.read(Xml.reader(in));
            }
        } finally {
            pkg.revert();
        }
    }

    // returns the part of a relationship of the workbook's main part, which must be in the workbook
    private static PackagePart part(PackagePart workbook, PackageRelationship rel) throws Exception {
        if (rel == null || rel.getTargetMode() == TargetMode.EXTERNAL) {
            throw formatError("a part of the workbook is missing or not in the workbook", null);
        }
        PackagePart rv = workbook.getRelatedPart(rel);
        if (rv == null) {
            throw formatError("a part of the workbook is missing", null);
        }
        return rv;
    }

    // returns the first part of a type that the workbook refers to, or null if there is none
    private static PackagePart partOfType(PackagePart workbook, String type) throws Exception {
        for (PackageRelationship rel : workbook.getRelationships()) {
            if (rel.getRelationshipType().endsWith(type)) {
                return part(workbook, rel);
            }
        }
        return null;
    }

    private static boolean isTrue(String v) {
        return v != null && ("1".equals(v.trim()) || "true".equals(v.trim()) || "on".equals(v.trim()));
    }

    // the shared strings of an .xlsx workbook, or what is needed of them
    private static final class SharedStrings {
        // all strings, or only those that are needed by their index; both are empty for a layout
        private final List<String> all = new ArrayList<String>();
        private final Map<Integer, String> some = new HashMap<Integer, String>();
        // the indexes of the strings that are not empty, for a layout
        private final BitSet not_empty = new BitSet();
        private final boolean layout;
        // the indexes of the strings that are needed, or null for all
        private final Set<Integer> needed;
        // true if the indexes are collected: each string is there and empty
        private final boolean collect;
        private int size;

        // only collects the indexes of the strings that are asked for
        SharedStrings() {
            layout = false;
            needed = new HashSet<Integer>();
            collect = true;
        }

        // with "layout", only tells which strings are empty; otherwise "needed" has the indexes, or is null for all
        SharedStrings(PackagePart workbook, boolean layout, Set<Integer> needed) throws Exception {
            this.layout = layout;
            this.needed = needed;
            collect = false;
            PackagePart p = partOfType(workbook, "/sharedStrings");
            if (p == null) {
                return;
            }
            try (InputStream in = p.getInputStream()) {
                XMLStreamReader x = Xml.reader(in);
                while (x.hasNext()) {
                    if (x.next() != XMLStreamConstants.START_ELEMENT || !"si".equals(x.getLocalName())) {
                        continue;
                    }
                    if (needed != null && !needed.contains(size)) {
                        Xml.skipElement(x);
                    } else {
                        String s = unescape(richText(x));
                        if (layout) {
                            not_empty.set(size, !s.isEmpty());
                        } else if (needed != null) {
                            some.put(size, s);
                        } else {
                            all.add(s);
                        }
                    }
                    ++size;
                }
            }
        }

        // returns the index that a cell has, or -1 if it is none
        static int index(String v) {
            try {
                return Integer.parseInt(v.trim());
            } catch (NumberFormatException e) {
                return -1;
            }
        }

        // returns true if the workbook has a string with the index
        boolean has(int i) {
            return i >= 0 && (collect || i < size);
        }

        // returns a string that the workbook has and that is needed; for a layout, a text that is empty if it is
        String get(int i) {
            if (collect) {
                // a row has no more cells than that; a string that is missing for this reason is an error below
                if (needed.size() < SpreadsheetLimits.EXCEL_MAX_COLUMNS) {
                    needed.add(i);
                }
                return "";
            }
            if (layout) {
                return not_empty.get(i) ? "text" : "";
            }
            if (needed == null) {
                return all.get(i);
            }
            String rv = some.get(i);
            if (rv == null) {
                throw formatError("a shared string of the header row was not read", null);
            }
            return rv;
        }
    }

    // reads a string element (si or is), at whose start the reader is: its text, without phonetic runs
    private static String richText(XMLStreamReader x) throws XMLStreamException {
        StringBuilder sb = new StringBuilder();
        int depth = 1;
        while (depth > 0) {
            int ev = x.next();
            if (ev == XMLStreamConstants.START_ELEMENT) {
                if ("rPh".equals(x.getLocalName())) {
                    Xml.skipElement(x);
                } else if ("t".equals(x.getLocalName())) {
                    sb.append(x.getElementText());
                } else {
                    ++depth;
                }
            } else if (ev == XMLStreamConstants.END_ELEMENT) {
                --depth;
            }
        }
        return sb.toString();
    }

    // replaces the escapes of characters that XML cannot hold (_x000D_)
    private static String unescape(String s) {
        int i = s.indexOf("_x");
        if (i < 0) {
            return s;
        }
        StringBuilder sb = new StringBuilder(s.length());
        int from = 0;
        while (i >= 0) {
            int c = i + 7 <= s.length() && s.charAt(i + 6) == '_' ? hex(s, i + 2) : -1;
            if (c < 0) {
                i = s.indexOf("_x", i + 1);
                continue;
            }
            sb.append(s, from, i).append((char)c);
            from = i + 7;
            i = s.indexOf("_x", from);
        }
        return sb.append(s, from, s.length()).toString();
    }

    private static int hex(String s, int pos) {
        int rv = 0;
        for (int i = pos; i < pos + 4; ++i) {
            int d = Character.digit(s.charAt(i), 16);
            if (d < 0 || s.charAt(i) > 'f') {
                return -1;
            }
            rv = rv * 16 + d;
        }
        return rv;
    }

    // the cell formats of the workbook
    private static final class XlsxStyles {
        private final List<Integer> ids = new ArrayList<Integer>();
        private final Map<Integer, String> codes = new HashMap<Integer, String>();
        private final Map<Integer, StrictFormat> formats = new HashMap<Integer, StrictFormat>();

        XlsxStyles(PackagePart workbook) throws Exception {
            PackagePart p = partOfType(workbook, "/styles");
            if (p == null) {
                return;
            }
            try (InputStream in = p.getInputStream()) {
                XMLStreamReader x = Xml.reader(in);
                boolean in_xfs = false;
                while (x.hasNext()) {
                    int ev = x.next();
                    if (ev == XMLStreamConstants.END_ELEMENT && "cellXfs".equals(x.getLocalName())) {
                        in_xfs = false;
                    } else if (ev == XMLStreamConstants.START_ELEMENT) {
                        String ln = x.getLocalName();
                        if ("cellXfs".equals(ln)) {
                            in_xfs = true;
                        } else if ("dxfs".equals(ln)) {
                            // the formats of conditions
                            Xml.skipElement(x);
                        } else if (in_xfs && "xf".equals(ln)) {
                            String id = Xml.attr(x, "numFmtId");
                            ids.add(id == null ? 0 : Integer.valueOf(id.trim()));
                        } else if ("numFmt".equals(ln)) {
                            codes.put(Integer.valueOf(Xml.attr(x, "numFmtId").trim()), Xml.attr(x, "formatCode"));
                        }
                    }
                }
            }
        }

        // returns the format of a cell style; a cell that names none has the first one
        StrictFormat format(String style) {
            if (style == null && ids.isEmpty()) {
                return StrictFormat.NUMBER;
            }
            int i = style == null ? 0 : Integer.parseInt(style.trim());
            StrictFormat rv = formats.get(i);
            if (rv == null) {
                int id = ids.get(i);
                rv = StrictFormat.ofXlsx(id, codes.get(id));
                formats.put(i, rv);
            }
            return rv;
        }
    }

    // the cells of an .xlsx worksheet
    private final class XlsxCells {
        private final boolean date1904;
        private final SharedStrings strings;
        private final XlsxStyles styles;
        // the errors of the formulas that other cells share, by their index
        private final Map<String, String> shared = new HashMap<String, String>();
        // the indexes of the shared strings already given to a cell
        private final BitSet used = new BitSet();
        // true if the row that is read has a cell that is not empty
        private boolean has_content;

        XlsxCells(boolean date1904, SharedStrings strings, XlsxStyles styles) {
            this.date1904 = date1904;
            this.strings = strings;
            this.styles = styles;
        }

        void read(XMLStreamReader x) throws XMLStreamException, IOException {
            boolean rows_hidden = false;
            // the next row
            long next = 0;
            // true after the first merged range, which the format has after the rows
            boolean after_data = false;
            while (x.hasNext()) {
                if (x.next() != XMLStreamConstants.START_ELEMENT) {
                    continue;
                }
                switch (x.getLocalName()) {
                    case "sheetFormatPr":
                        // rows that the worksheet does not list are hidden
                        rows_hidden = isTrue(Xml.attr(x, "zeroHeight"));
                        break;
                    case "col":
                        if (isTrue(Xml.attr(x, "hidden")) || isZero(Xml.attr(x, "width"))) {
                            hideColumns(Long.parseLong(Xml.attr(x, "min").trim()) - 1,
                                Long.parseLong(Xml.attr(x, "max").trim()) - 1);
                        }
                        break;
                    case "row": {
                        String r = Xml.attr(x, "r");
                        long row = r == null ? next : Long.parseLong(r.trim()) - 1;
                        if (row < next || row >= SpreadsheetLimits.EXCEL_MAX_ROWS) {
                            throw formatError("the rows are not in order", null);
                        }
                        if (rows_hidden && row > next) {
                            hideRows(next, row - 1);
                        }
                        if (isTrue(Xml.attr(x, "hidden")) || isZero(Xml.attr(x, "ht"))) {
                            hideRows(row, row);
                        }
                        if (mode == Mode.HEADINGS && row > header_row) {
                            return;
                        }
                        next = row + 1;
                        readRow(x, row);
                        break;
                    }
                    case "mergeCell": {
                        after_data = true;
                        long[] range = range(Xml.attr(x, "ref"));
                        // all cells have been read, so one that starts after them is not in the result
                        if (range[0] <= last_row && range[2] <= sheet_last_col && mergedColumn(range, 1, 1) >= 0) {
                            merged.add(new long[] {range[0], range[1], range[2], range[3], 1, 1});
                            if (merged.size() > MAX_RANGES + 1) {
                                merged.poll();
                            }
                        }
                        break;
                    }
                    case "sheetData":
                        if (after_data) {
                            throw formatError("the elements of the worksheet are not in order", null);
                        }
                        break;
                    case "worksheet":
                    case "cols":
                    case "mergeCells":
                        break;
                    default:
                        // hyperlinks, drawings and the rest
                        Xml.skipElement(x);
                        break;
                }
            }
        }

        private boolean isZero(String v) {
            BigDecimal d = v == null ? null : decimal(v.trim());
            return d != null && d.signum() == 0;
        }

        // reads a row element, at whose start the reader is
        private void readRow(XMLStreamReader x, long row) throws XMLStreamException, IOException {
            // the rows before the header row are read for the formulas that give cells of later rows
            List<Object> cells = new ArrayList<Object>();
            has_content = false;
            long next = 0;
            while (x.next() != XMLStreamConstants.END_ELEMENT) {
                if (x.getEventType() != XMLStreamConstants.START_ELEMENT) {
                    continue;
                }
                if (!"c".equals(x.getLocalName())) {
                    Xml.skipElement(x);
                    continue;
                }
                String ref = Xml.attr(x, "r");
                long col = next;
                if (ref != null) {
                    long[] pos = position(ref);
                    if (pos[0] != row || pos[1] < next) {
                        throw formatError("the cells of a row are not in order", null);
                    }
                    col = pos[1];
                }
                next = col + 1;
                String style = Xml.attr(x, "s");
                Cell c = readCell(x, row, col);
                if (c != null) {
                    has_content = true;
                    addCell(cells, row, col, formats ? c.describe(formatOf(c, style)) : c, c.copy);
                }
            }
            if (has_content) {
                addRow(row, cells);
            }
        }

        // returns the format of a cell; only that of a number, a date or a time has been checked
        private StrictFormat formatOf(Cell c, String style) {
            return c.number_text == null && c.date == null && c.nanos == null ? StrictFormat.NONE
                : styles.format(style);
        }

        // reads a cell element, at whose start the reader is; returns null for a blank cell
        private Cell readCell(XMLStreamReader x, long row, long col) throws XMLStreamException, IOException {
            String type = Xml.attr(x, "t");
            String style = Xml.attr(x, "s");
            String v = null;
            String is = null;
            String formula = null;
            while (x.next() != XMLStreamConstants.END_ELEMENT) {
                if (x.getEventType() != XMLStreamConstants.START_ELEMENT) {
                    continue;
                }
                switch (x.getLocalName()) {
                    case "v":
                        v = x.getElementText();
                        break;
                    case "is":
                        is = richText(x);
                        break;
                    case "f": {
                        String ref = Xml.attr(x, "ref");
                        String ft = Xml.attr(x, "t");
                        String si = "shared".equals(ft) ? Xml.attr(x, "si") : null;
                        String text = x.getElementText();
                        formula = isExternal(text) ? ERR_EXTERNAL_LINK : ERR_FORMULA;
                        if (si != null) {
                            if (text.isEmpty()) {
                                formula = shared.getOrDefault(si, ERR_FORMULA);
                            } else {
                                shared.put(si, formula);
                            }
                        }
                        // an array formula or a data table gives all cells of its range; only one of them has it
                        if (ref != null && ("array".equals(ft) || "dataTable".equals(ft))) {
                            fill(row, range(ref), formula);
                        }
                        break;
                    }
                    default:
                        Xml.skipElement(x);
                        break;
                }
            }
            if (row < header_row) {
                return null;
            }
            if (!isRead(col, 1)) {
                // the content is not checked
                String content = formula != null ? "formula" : content(type == null ? "n" : type, v, is);
                if (content != null) {
                    if (!content.isEmpty()) {
                        checkColumn(col);
                    }
                    has_content |= useOther(row, row + 1, col, 1, content.isEmpty()) > row;
                }
                return null;
            }
            Cell c = value(type == null ? "n" : type, style, v, is, row, col);
            if (formula != null) {
                return Cell.formula(formula, c);
            }
            String filled = filledBy(row, col);
            if (filled != null && c != null) {
                return Cell.formula(filled, c);
            }
            // an empty string is no value
            return c != null && c.isEmpty() ? null : c;
        }

        // tells if a cell has content, without a check of it, apart from its formula: returns null if it has none, or a
        // text, which is empty only for an empty string
        private String content(String type, String v, String is) {
            if ("inlineStr".equals(type)) {
                return is != null ? is : v;
            }
            if ("str".equals(type)) {
                return v;
            }
            if (v == null || v.isEmpty()) {
                return null;
            }
            if ("s".equals(type)) {
                int i = SharedStrings.index(v);
                return strings.has(i) ? strings.get(i) : v;
            }
            return v;
        }

        private Cell value(String type, String style, String v, String is, long row, long col) {
            String content = content(type, v, is);
            if (content == null) {
                return null;
            }
            switch (type) {
                case "inlineStr":
                case "str":
                    return Cell.value(unescape(content));
                case "s": {
                    int i = SharedStrings.index(v);
                    if (!strings.has(i)) {
                        throw cellError(row, col, "refers to a string that the workbook does not have");
                    }
                    Cell rv = Cell.value(content);
                    // each further use is a further copy in the result
                    // an empty one adds nothing; the index of one that is only collected can be any number
                    if (!content.isEmpty()) {
                        rv.copy = used.get(i);
                        used.set(i);
                    }
                    return rv;
                }
                case "b":
                    switch (v.trim()) {
                        case "1":
                        case "true":
                            return Cell.value(true);
                        case "0":
                        case "false":
                            return Cell.value(false);
                        default:
                            throw cellError(row, col, "has an invalid boolean value");
                    }
                case "e":
                    return Cell.error(ERR_VALUE, v);
                case "d":
                    try {
                        return iso(v.trim());
                    } catch (DateTimeParseException e) {
                        throw cellError(row, col, "has an invalid date");
                    }
                case "n": {
                    Cell c = number(v, row, col);
                    StrictFormat f;
                    try {
                        f = styles.format(style);
                    } catch (IndexOutOfBoundsException | NumberFormatException e) {
                        throw cellError(row, col, "has a format that the workbook does not have");
                    }
                    if (f == StrictFormat.NONE && c.error == null) {
                        // it can be a date
                        Cell rv = Cell.error(ERR_UNKNOWN_FORMAT, v.trim());
                        rv.number_text = c.number_text;
                        return rv;
                    }
                    if (!f.is_date) {
                        return c;
                    }
                    Cell rv = c.error != null ? c : serial((Double)c.value, date1904, f.elapsed, v.trim());
                    rv.number_text = c.number_text;
                    rv.dated = true;
                    rv.serial = finite(c);
                    return rv;
                }
                default:
                    throw cellError(row, col, "has an unknown type");
            }
        }
    }

    /*  Returns true if a formula refers to another workbook: a number in brackets that starts a reference, such as
        [1]Sheet1!A1 or '[1]Sheet 1'!A1.  Text in quotes and the columns of a table (Table1[1]) are not references.
    */
    static boolean isExternal(String f) {
        boolean text = false;
        boolean quoted = false;
        for (int i = 0; i < f.length(); ++i) {
            char c = f.charAt(i);
            if (text) {
                text = c != '"';
            } else if (c == '"' && !quoted) {
                text = true;
            } else if (c == '\'') {
                quoted = !quoted;
            } else if (c == '[') {
                int e = i + 1;
                while (e < f.length() && f.charAt(e) >= '0' && f.charAt(e) <= '9') {
                    ++e;
                }
                char before = i == 0 ? ' ' : f.charAt(i - 1);
                // the name of a worksheet, or ! follows
                if (e > i + 1 && e + 1 < f.length() && f.charAt(e) == ']' && "],:;) ".indexOf(f.charAt(e + 1)) < 0
                        && (quoted ? before == '\''
                            : !Character.isLetterOrDigit(before) && "_.\\?[]".indexOf(before) < 0)) {
                    return true;
                }
            }
        }
        return false;
    }

    // parses a reference such as B2 to a 0-based {row, column}
    private static long[] position(String ref) throws IOException {
        int i = 0;
        long col = 0;
        while (i < ref.length() && i < 4 && ref.charAt(i) >= 'A' && ref.charAt(i) <= 'Z') {
            col = col * 26 + (ref.charAt(i++) - 'A' + 1);
        }
        if (i > 0 && ref.length() > i && ref.length() - i <= 7 && ref.charAt(i) != '-' && ref.charAt(i) != '+') {
            long row = Long.parseLong(ref.substring(i));
            if (col <= SpreadsheetLimits.EXCEL_MAX_COLUMNS && row >= 1 && row <= SpreadsheetLimits.EXCEL_MAX_ROWS) {
                return new long[] {row - 1, col - 1};
            }
        }
        throw formatError("a cell reference is not valid", null);
    }

    // parses a range such as B2:D3 to a 0-based {first row, last row, first column, last column}
    private static long[] range(String ref) throws IOException {
        if (ref == null) {
            throw formatError("a range has no reference", null);
        }
        int i = ref.indexOf(':');
        long[] a = position(i < 0 ? ref : ref.substring(0, i));
        long[] b = i < 0 ? a : position(ref.substring(i + 1));
        return new long[] {Math.min(a[0], b[0]), Math.max(a[0], b[0]), Math.min(a[1], b[1]), Math.max(a[1], b[1])};
    }

    // returns the cell of a date or a time in ISO 8601 format
    private Cell iso(String v) {
        if (v.length() > 2 && v.indexOf(':') == (v.startsWith("T") ? 3 : 2)) {
            return time(LocalTime.parse(v.startsWith("T") ? v.substring(1) : v).toNanoOfDay(), v);
        }
        LocalDateTime d = isoDate(v);
        Cell rv = date(d, v);
        rv.date = d;
        rv.date_only = v.indexOf('T') < 0;
        return rv;
    }

    // parses a date, or a date and time with an optional fraction and offset; an offset is not part of the value
    private static LocalDateTime isoDate(String v) {
        int t = v.indexOf('T');
        if (t < 0) {
            return LocalDate.parse(v).atStartOfDay();
        }
        return v.endsWith("Z") || v.lastIndexOf('+') > t || v.lastIndexOf('-') > t
            ? OffsetDateTime.parse(v).toLocalDateTime() : LocalDateTime.parse(v);
    }

    // returns the size of a value in the result, 0 for none
    private static long size(Object v) {
        return v == null ? 0 : v instanceof String ? utf8Length((String)v) : 8;
    }

    private static long textSize(Object v) {
        return v instanceof String ? utf8Length((String)v) : 0;
    }

    private static long utf8Length(String s) {
        long rv = 0;
        for (int i = 0; i < s.length(); ++i) {
            char c = s.charAt(i);
            // each half of a surrogate pair counts two of its four bytes
            rv += c < 0x80 ? 1 : c < 0x800 || Character.isSurrogate(c) ? 2 : 3;
        }
        return rv;
    }

    // ------------------------------------------------------------------------------------------------ .ods

    private void readOds(byte[] data, String sheet) throws Exception {
        int index;
        try (OdsSource source = new OdsSource(data, new SpreadsheetLimits(max_size, max_uncompressed_size, max_rows,
                max_columns))) {
            index = select(source.getSheets(), sheet);
        }
        try (InputStream in = zip.getInputStream("content.xml")) {
            XMLStreamReader x = Xml.reader(in);
            StrictFormat.OdsStyles styles = new StrictFormat.OdsStyles();
            if (formats && zip.getEntry("styles.xml") != null) {
                try (InputStream styles_in = zip.getInputStream("styles.xml")) {
                    styles.readCommon(Xml.reader(styles_in));
                }
            }
            boolean automatic = false;
            boolean body = false;
            int i = 0;
            while (x.hasNext()) {
                int ev = x.next();
                if (ev == XMLStreamConstants.END_ELEMENT && isElement(x, OdsSource.NS_OFFICE, "automatic-styles")) {
                    automatic = false;
                }
                if (ev != XMLStreamConstants.START_ELEMENT) {
                    continue;
                }
                if (automatic) {
                    styles.readAutomatic(x);
                } else if (formats && !body && isElement(x, OdsSource.NS_OFFICE, "automatic-styles")) {
                    automatic = true;
                } else if (!body) {
                    body = isElement(x, OdsSource.NS_OFFICE, "spreadsheet");
                } else if (isElement(x, OdsSource.NS_TABLE, "table") && i++ == index) {
                    new OdsCells(x, styles).read();
                    return;
                } else {
                    Xml.skipElement(x);
                }
            }
        }
        throw formatError("the worksheet is missing", null);
    }

    private static boolean isElement(XMLStreamReader x, String ns, String name) {
        return name.equals(x.getLocalName()) && ns.equals(x.getNamespaceURI());
    }

    /*  Returns true if an OpenFormula formula refers to another document: a reference that starts with the address of
        the document, such as ['file:///x.ods'#$Sheet1.A1].  Text in quotes is not a reference.
    */
    static boolean isExternalOdf(String f) {
        boolean text = false;
        boolean quoted = false;
        for (int i = 0; i < f.length(); ++i) {
            char c = f.charAt(i);
            if (text) {
                text = c != '"';
            } else if (c == '"' && !quoted) {
                text = true;
            } else if (c == '\'') {
                quoted = !quoted;
                if (!quoted && i + 1 < f.length() && f.charAt(i + 1) == '#') {
                    return true;
                }
            }
        }
        return false;
    }

    // the cells of an .ods table
    private final class OdsCells {
        private final XMLStreamReader x;
        // the next row and column
        private long row;
        private long col;
        private final StrictFormat.OdsStyles styles;
        // the columns that have a style for their cells {first column, last column}, and the names of the styles
        private final List<long[]> col_ranges = new ArrayList<long[]>();
        private final List<String> col_styles = new ArrayList<String>();
        // the number of merged ranges kept by their first column that is read, as a binary indexed tree
        private final int[] merged_counts = new int[max_columns + 1];

        OdsCells(XMLStreamReader x, StrictFormat.OdsStyles styles) {
            this.x = x;
            this.styles = styles;
        }

        // returns the style of a cell in the given column: its own, or that of the row or of the column
        private StrictFormat format(Cell c, String row_style, long col) {
            String name = c.style != null ? c.style : row_style;
            for (int i = 0; name == null && i < col_ranges.size(); ++i) {
                if (col_ranges.get(i)[0] <= col && col <= col_ranges.get(i)[1]) {
                    name = col_styles.get(i);
                }
            }
            return styles.get(name);
        }

        private String table(String name) {
            return x.getAttributeValue(OdsSource.NS_TABLE, name);
        }

        // returns a count, which is at least 1
        private long count(String name) throws IOException {
            String v = table(name);
            long rv = v == null ? 1 : Long.parseLong(v.trim());
            if (rv < 1 || rv > Integer.MAX_VALUE) {
                throw formatError("a count is not valid", null);
            }
            return rv;
        }

        // reads the table element, at whose start the reader is
        void read() throws XMLStreamException, IOException {
            // for each group that the reader is in, whether it or one around it is hidden
            ArrayList<Boolean> groups = new ArrayList<Boolean>();
            groups.add(false);
            while (!groups.isEmpty()) {
                int ev = x.next();
                if (ev == XMLStreamConstants.END_ELEMENT) {
                    groups.remove(groups.size() - 1);
                } else if (ev == XMLStreamConstants.START_ELEMENT) {
                    boolean hidden = groups.get(groups.size() - 1);
                    String ln = OdsSource.NS_TABLE.equals(x.getNamespaceURI()) ? x.getLocalName() : "";
                    switch (ln) {
                        case "table-row-group":
                        case "table-column-group":
                            groups.add(hidden || "false".equals(table("display")));
                            break;
                        case "table-header-rows":
                        case "table-rows":
                        case "table-header-columns":
                        case "table-columns":
                            groups.add(hidden);
                            break;
                        case "table-column": {
                            long n = count("number-columns-repeated");
                            if (hidden || isHidden()) {
                                hideColumns(col, col + n - 1);
                            }
                            // the columns after the last one that is allowed have no cells
                            if (table("default-cell-style-name") != null && col < max_columns) {
                                col_ranges.add(new long[] {col, col + n - 1});
                                col_styles.add(table("default-cell-style-name"));
                            }
                            col += n;
                            Xml.skipElement(x);
                            break;
                        }
                        case "table-row":
                            if (mode == Mode.HEADINGS && row > header_row) {
                                return;
                            }
                            readRow(hidden);
                            break;
                        default:
                            Xml.skipElement(x);
                            break;
                    }
                }
            }
        }

        /*  Adds a merged range; they come in the order of their positions.  How far the cells of the worksheet go is
            not known yet, but if they go to this range, they also go to all ranges before it whose column is not after
            its column: with more than MAX_RANGES of these, this range is not needed.
        */
        private void addMerged(long[] range) {
            int column = mergedColumn(range, range[4], range[5]);
            if (column < 0) {
                return;
            }
            int before = 0;
            for (int i = column + 1; i > 0; i -= i & -i) {
                before += merged_counts[i];
            }
            if (before > MAX_RANGES) {
                return;
            }
            for (int i = column + 1; i < merged_counts.length; i += i & -i) {
                ++merged_counts[i];
            }
            merged.add(range);
        }

        // returns true if the row or column at whose start the reader is is hidden, by hand or by a filter
        private boolean isHidden() {
            String v = table("visibility");
            return v != null && !"visible".equals(v);
        }

        // reads a row element, at whose start the reader is
        private void readRow(boolean hidden) throws XMLStreamException, IOException {
            long repeated = count("number-rows-repeated");
            long first = row;
            row += repeated;
            if (hidden || isHidden()) {
                hideRows(first, row - 1);
            }
            // the repeats of the row from the header row on; the rows before it are read for the formulas that give
            // cells of later rows
            long start = first;
            String row_style = table("default-cell-style-name");
            first = Math.max(first, header_row);
            // the row after the last one that is read
            long stop = mode == Mode.HEADINGS ? Math.min(row, header_row + 1) : row;
            repeated = Math.max(stop - first, 0);
            List<Cell> cells = new ArrayList<Cell>();
            // for each of them, its first column and the number of its columns
            List<long[]> spans = new ArrayList<long[]>();
            long c = 0;
            // the row after the last one with content; the rows from the first one to it have some
            long end = first;
            while (x.next() != XMLStreamConstants.END_ELEMENT) {
                if (x.getEventType() != XMLStreamConstants.START_ELEMENT) {
                    continue;
                }
                if (!isElement(x, OdsSource.NS_TABLE, "table-cell")
                        && !isElement(x, OdsSource.NS_TABLE, "covered-table-cell")) {
                    Xml.skipElement(x);
                    continue;
                }
                long n = count("number-columns-repeated");
                long rows_spanned = count("number-rows-spanned");
                long cols_spanned = count("number-columns-spanned");
                if (rows_spanned > 1 || cols_spanned > 1) {
                    if (rows_spanned > 1 && row - start > 1 || cols_spanned > 1 && n > 1) {
                        throw formatError("a merged range is repeated over itself", null);
                    }
                    addMerged(new long[] {start, start + rows_spanned - 1, c, c + cols_spanned - 1, row - start, n});
                }
                String formula = table("formula");
                if (formula != null) {
                    formula = isExternalOdf(formula) ? ERR_EXTERNAL_LINK : ERR_FORMULA;
                    // a formula that gives all cells of a range, with its repeats; only the first cell has it
                    fill(start, new long[] {start, row - 1 + count("number-matrix-rows-spanned") - 1, c,
                        c + n - 1 + count("number-matrix-columns-spanned") - 1}, formula);
                }
                Cell v = readCell(first, c, n, repeated == 0, formula);
                if (v != null && places != null) {
                    end = Math.max(end, useOther(first, stop, c, n, v.isEmpty()));
                    if (!isRead(c, n)) {
                        if (!v.isEmpty()) {
                            checkColumn(c + n - 1);
                        }
                        c += n;
                        continue;
                    }
                }
                if (v != null && !v.isEmpty()) {
                    checkPosition(stop - 1, c + n - 1);
                    if (mode == Mode.LAYOUT) {
                        use(stop - 1, c + n - 1);
                        c += n;
                        continue;
                    }
                    end = stop;
                    cells.add(v);
                    spans.add(new long[] {c, n});
                } else if (v != null) {
                    // an empty string is only of interest as the result of a formula that gives the cells of a range
                    long filled = filledTo(c, n);
                    if (filled >= first && mode == Mode.LAYOUT) {
                        for (long k = c; k < Math.min(c + n, filled_by.length); ++k) {
                            if (filledBy(first, k) != null) {
                                long last = Math.min(filled_to[(int)k], stop - 1);
                                checkPosition(last, k);
                                use(last, k);
                            }
                        }
                    } else if (filled >= first) {
                        end = Math.max(end, Math.min(filled + 1, stop));
                        cells.add(v);
                        spans.add(new long[] {c, Math.min(n, max_columns - c)});
                    }
                }
                c += n;
            }
            // whether a cell has been given once: the file has its content one time
            boolean[] given = new boolean[cells.size()];
            for (long r = first; r < end; ++r) {
                List<Object> out = new ArrayList<Object>();
                for (int i = 0; i < cells.size(); ++i) {
                    long[] p = spans.get(i);
                    for (long k = p[0]; k < p[0] + p[1]; ++k) {
                        if (!isRead(k, 1)) {
                            continue;
                        }
                        Cell v = cells.get(i);
                        String filled = v.formula ? null : filledBy(r, k);
                        if (filled != null) {
                            v = Cell.formula(filled, v);
                        } else if (v.isEmpty()) {
                            continue;
                        }
                        addCell(out, r, k, formats ? v.describe(format(v, row_style, k)) : v, given[i]);
                        given[i] = true;
                    }
                }
                addRow(r, out);
            }
        }

        // reads a cell element, at whose start the reader is; returns null for a blank cell or if it is not needed
        private Cell readCell(long r, long c, long n, boolean skip, String formula) throws XMLStreamException {
            String type = x.getAttributeValue(OdsSource.NS_OFFICE, "value-type");
            String attr = type == null ? null : x.getAttributeValue(OdsSource.NS_OFFICE, valueAttribute(type));
            boolean error = "error".equals(x.getAttributeValue(OdsSource.NS_CALCEXT, "value-type"));
            String style = table("style-name");
            String text = readText();
            if (skip) {
                return null;
            }
            if (!isRead(c, n)) {
                // the content is not checked
                String content = error || formula != null ? "error" : content(type, attr, text);
                return content == null ? null : Cell.value(content);
            }
            Cell rv = error ? Cell.error(ERR_VALUE, text.trim()) : value(type, attr, text, r, c);
            if (rv != null) {
                rv.style = style;
            }
            return formula == null ? rv : Cell.formula(formula, rv);
        }

        // tells if a cell has content, without a check of it, apart from its formula or error: returns null if it has
        // none, or a text, which is empty only for an empty string
        private String content(String type, String attr, String text) {
            if (type == null || type.isEmpty()) {
                // without a type and without text there is no value; a string can be empty
                return text.isEmpty() ? null : text;
            }
            if ("string".equals(type)) {
                return attr != null ? attr : text;
            }
            // a type without a value is an error where it is checked
            return "void".equals(type) ? null : type;
        }

        private String valueAttribute(String type) {
            switch (type) {
                case "string":
                    return "string-value";
                case "date":
                    return "date-value";
                case "time":
                    return "time-value";
                case "boolean":
                    return "boolean-value";
                default:
                    return "value";
            }
        }

        private Cell value(String type, String attr, String text, long r, long c) {
            String content = content(type, attr, text);
            if (content == null) {
                return null;
            }
            if (type == null || type.isEmpty() || "string".equals(type)) {
                return Cell.value(content);
            }
            if (attr == null || attr.trim().isEmpty()) {
                throw cellError(r, c, "has a type but no value");
            }
            String v = attr.trim();
            try {
                switch (type) {
                    case "float":
                    case "percentage":
                    case "currency":
                        return number(v, r, c);
                    case "boolean":
                        if (!"true".equals(v) && !"false".equals(v)) {
                            throw cellError(r, c, "has an invalid boolean value");
                        }
                        return Cell.value("true".equals(v));
                    case "date":
                        return iso(v);
                    case "time":
                        return time(Duration.parse(v).toNanos(), v);
                    default:
                        throw cellError(r, c, "has an unknown type");
                }
            } catch (DateTimeParseException | ArithmeticException e) {
                throw cellError(r, c, "has an invalid date or time");
            }
        }

        /*  Reads the content of a cell element, at whose start the reader is, up to its end: its paragraphs separated
            by line breaks, without annotations, drawings and tables in the cell.  White space in the XML is one space,
            and none at the start of a paragraph, as OpenDocument defines it.  Spaces that the file gives as a number
            are counted before they are added.
        */
        private String readText() throws XMLStreamException {
            StringBuilder sb = new StringBuilder();
            int depth = 1;
            // the depth of the paragraph that the reader is in; 0 if none
            int para = 0;
            boolean first = true;
            // true if further white space is not part of the text
            boolean skip_space = true;
            while (depth > 0) {
                int ev = x.next();
                if (ev == XMLStreamConstants.START_ELEMENT) {
                    String ln = x.getLocalName();
                    if (!OdsSource.NS_TEXT.equals(x.getNamespaceURI()) || "ruby-text".equals(ln) || "note".equals(ln)) {
                        // an annotation, a drawing with text of its own, a table in the cell, or a reading aid
                        Xml.skipElement(x);
                        continue;
                    }
                    ++depth;
                    if (para == 0) {
                        if ("p".equals(ln) || "h".equals(ln)) {
                            para = depth;
                            if (!first) {
                                sb.append('\n');
                            }
                            first = false;
                            skip_space = true;
                        }
                    } else if ("s".equals(ln)) {
                        String n = x.getAttributeValue(OdsSource.NS_TEXT, "c");
                        int spaces = n == null ? 1 : Integer.parseInt(n.trim());
                        if (spaces < 0) {
                            throw formatError("a count is not valid", null);
                        }
                        addUnpacked(spaces, 1);
                        for (int i = 0; i < spaces; ++i) {
                            sb.append(' ');
                        }
                        skip_space = false;
                    } else if ("tab".equals(ln)) {
                        sb.append('\t');
                        skip_space = false;
                    } else if ("line-break".equals(ln)) {
                        sb.append('\n');
                        skip_space = false;
                    }
                } else if (ev == XMLStreamConstants.END_ELEMENT) {
                    if (depth == para) {
                        para = 0;
                    }
                    --depth;
                } else if (para != 0 && (ev == XMLStreamConstants.CHARACTERS || ev == XMLStreamConstants.CDATA
                        || ev == XMLStreamConstants.SPACE)) {
                    String s = x.getText();
                    for (int i = 0; i < s.length(); ++i) {
                        char c = s.charAt(i);
                        boolean space = c == ' ' || c == '\t' || c == '\n' || c == '\r';
                        if (!space || !skip_space) {
                            sb.append(space ? ' ' : c);
                        }
                        skip_space = space;
                    }
                }
            }
            return sb.toString();
        }
    }
}

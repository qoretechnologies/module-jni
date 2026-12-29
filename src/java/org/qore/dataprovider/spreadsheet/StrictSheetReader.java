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
import java.util.Enumeration;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.regex.Pattern;
import java.util.TreeSet;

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

    /** The largest and default limits */
    public static final long MAX_SIZE = 32L * 1024 * 1024;
    public static final long MAX_UNCOMPRESSED_SIZE = 32L * 1024 * 1024;
    public static final long MAX_ROWS = 10000;
    public static final int MAX_COLUMNS = 100;

    // the errors of a cell
    private static final String ERR_FORMULA = "formula";
    private static final String ERR_PRECISION = "precision";
    private static final String ERR_EXTERNAL_LINK = "external_link";
    private static final String ERR_DATE_SERIAL = "date_serial";
    private static final String ERR_TIME_OF_DAY = "time_of_day";
    private static final String ERR_ELAPSED_TIME = "elapsed_time";
    private static final String ERR_UNKNOWN_FORMAT = "unknown_format";
    private static final String ERR_VALUE = "error_value";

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
            }
            return c;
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

    private final long max_size;
    private final long max_uncompressed_size;
    private final long max_rows;
    private final int max_columns;
    // the 0-based header row
    private final long header_row;
    private final ZoneId zone = ZoneId.systemDefault();

    private InMemoryZip zip;
    // the unpacked size of the workbook, with the repeats of its content
    private long unpacked;
    private String format;
    private String sheet_name;

    // the result: the cells of the rows from the header row on
    private final ArrayList<Hash> rows = new ArrayList<Hash>();
    private long last_row = -1;
    private int last_col = -1;
    // the hidden rows and columns {first, last} and the merged ranges {first row, last row, first column, last column,
    // times that it is repeated in the rows below, times in the columns to the right}, 0-based
    private final List<long[]> hidden_rows = new ArrayList<long[]>();
    private final List<long[]> hidden_cols = new ArrayList<long[]>();
    private final List<long[]> merged = new ArrayList<long[]>();
    // by column, the last row of the last formula seen that gives the cells of a range, and that formula's error; only
    // the first cell of the range has the formula
    private final long[] filled_to;
    private final String[] filled_by;

    private StrictSheetReader(long max_size, long max_uncompressed_size, long max_rows, long max_columns,
            long header_row) {
        check("max_size", max_size, 1, MAX_SIZE);
        check("max_uncompressed_size", max_uncompressed_size, 1, MAX_UNCOMPRESSED_SIZE);
        check("max_rows", max_rows, 1, MAX_ROWS);
        check("max_columns", max_columns, 1, MAX_COLUMNS);
        check("header_row", header_row, 0, SpreadsheetLimits.EXCEL_MAX_ROWS - 1);
        this.max_size = max_size;
        this.max_uncompressed_size = max_uncompressed_size;
        this.max_rows = max_rows;
        this.max_columns = (int)max_columns;
        this.header_row = header_row;
        filled_to = new long[this.max_columns];
        filled_by = new String[this.max_columns];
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
     * @param max_size the largest workbook in bytes
     * @param max_uncompressed_size the most bytes of the unpacked parts of the workbook together, with the repeats of
     * its content
     * @param max_rows the most rows after the header row
     * @param max_columns the most columns
     * @param header_row the 0-based header row
     * @return {@code format}, {@code name}, {@code column_count}, {@code row_count}, {@code hidden_rows},
     * {@code hidden_columns}, {@code merged} and {@code rows}: for each row with a cell that is not empty, {@code row},
     * its 0-based position, and {@code values}, the values by column; null stands for an empty cell and a hash for a
     * cell with an {@code error}
     *
     * @throws QoreException {@code SPREADSHEET-STRICT-ERROR} the workbook is refused; {@code SPREADSHEET-FORMAT-ERROR}
     * the data is not a valid .xlsx or .ods workbook; {@code SPREADSHEET-OPTION-ERROR} a limit is not valid
     */
    public static Hash read(byte[] data, String sheet, long max_size, long max_uncompressed_size, long max_rows,
            long max_columns, long header_row) {
        StrictSheetReader r = new StrictSheetReader(max_size, max_uncompressed_size, max_rows, max_columns,
            header_row);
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
        return result();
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
        if (col >= max_columns) {
            throw limitError("max_columns", max_columns);
        }
        if (row - header_row > max_rows) {
            throw limitError("max_rows", max_rows);
        }
    }

    // adds a cell of a row to the result, after the ones before it; all content that is given back goes through here,
    // so a further copy of content that the file has only once is counted here and nowhere else
    private void addCell(List<Object> cells, long row, long col, Cell c, boolean copy) {
        checkPosition(row, col);
        if (copy) {
            addUnpacked(size(c.value) + size(c.text) + size(c.cached_value), 1);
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
        while (cells.size() < col) {
            cells.add(null);
        }
        cells.add(v);
        last_row = Math.max(last_row, row);
        last_col = Math.max(last_col, (int)col);
    }

    private void addRow(long row, List<Object> cells) {
        if (!cells.isEmpty()) {
            Hash h = new Hash();
            h.put("row", row);
            h.put("values", cells.toArray());
            rows.add(h);
        }
    }

    // records a formula in the given row that gives the cells of a range
    private void fill(long row, long[] range, String error) {
        for (long c = range[2]; c <= Math.min(range[3], max_columns - 1); ++c) {
            if (range[0] <= row && (filled_by[(int)c] == null || filled_to[(int)c] <= Math.max(range[1], row))) {
                filled_to[(int)c] = range[1];
                filled_by[(int)c] = error;
            }
        }
    }

    // returns the error of the formula that gives a cell of its range, or null if there is none
    private String filledBy(long row, long col) {
        return col < max_columns && filled_by[(int)col] != null && row <= filled_to[(int)col]
            ? filled_by[(int)col] : null;
    }

    // returns the last row that a formula gives in one of the columns, or -1
    private long filledTo(long col, long cols) {
        long rv = -1;
        for (long c = col; c < Math.min(col + cols, max_columns); ++c) {
            if (filled_by[(int)c] != null) {
                rv = Math.max(rv, filled_to[(int)c]);
            }
        }
        return rv;
    }

    // returns the positions of ranges {first, last} from the first to the last one given
    private static Long[] positions(List<long[]> ranges, long first, long last) {
        TreeSet<Long> rv = new TreeSet<Long>();
        for (long[] r : ranges) {
            for (long i = Math.max(r[0], first); i <= Math.min(r[1], last); ++i) {
                rv.add(i);
            }
        }
        return rv.toArray(new Long[0]);
    }

    // adds a merged range that is repeated in the given number of rows and columns; a range of several rows is not
    // repeated in rows, and one of several columns not in columns
    private void addMerged(long[] range, long rows, long cols) {
        if (range[1] > range[0] || range[3] > range[2]) {
            merged.add(new long[] {range[0], range[1], range[2], range[3], rows, cols});
        }
    }

    private Hash result() {
        List<Hash> ranges = new ArrayList<Hash>();
        for (long[] m : merged) {
            // the repeats that touch the header row or the data
            long first = m[4] > 1 ? Math.max(header_row - m[0], 0) : m[1] >= header_row ? 0 : 1;
            for (long i = first; i < m[4] && m[0] + i <= last_row; ++i) {
                for (long j = 0; j < m[5] && m[2] + j <= last_col; ++j) {
                    if (i > first || j > 0) {
                        // a copy of the four positions
                        addUnpacked(4 * 8, 1);
                    }
                    Hash h = new Hash();
                    h.put("first_row", m[0] + i);
                    h.put("last_row", m[1] + i);
                    h.put("first_col", m[2] + j);
                    h.put("last_col", m[3] + j);
                    ranges.add(h);
                }
            }
        }
        Hash rv = new Hash();
        rv.put("format", format);
        rv.put("name", sheet_name);
        rv.put("column_count", (long)last_col + 1);
        rv.put("row_count", Math.max(0, last_row - header_row));
        rv.put("rows", rows.toArray(new Hash[0]));
        rv.put("hidden_rows", positions(hidden_rows, header_row, last_row));
        rv.put("hidden_columns", positions(hidden_cols, 0, last_col));
        rv.put("merged", ranges.toArray(new Hash[0]));
        return rv;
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
                    throw strictError("sheet_hidden", "the worksheet with the given name is hidden", "sheet", sheet);
                }
                rv = i;
                break;
            }
        }
        if (sheet == null && visible > 1) {
            throw strictError("several_visible_sheets", String.format("the workbook has %d visible worksheets; give "
                + "the name of one", visible));
        }
        if (rv < 0) {
            throw sheet == null
                ? strictError("no_visible_sheet", "the workbook has no visible worksheet")
                : strictError("sheet_not_found", "the workbook has no worksheet with the given name", "sheet", sheet);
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
                return Cell.error(ERR_PRECISION, s);
            }
            throw cellError(row, col, "has an invalid number");
        }
        double d = Double.parseDouble(s);
        return isExact(t, d) ? Cell.value(d) : Cell.error(ERR_PRECISION, s);
    }

    // returns the cell of a date; a time that the clocks of the time zone skip would be another one
    private Cell date(LocalDateTime v, String text) {
        ZonedDateTime rv = ZonedDateTime.of(v, zone);
        return rv.toLocalDateTime().equals(v) ? Cell.value(rv) : Cell.error(ERR_DATE_SERIAL, text);
    }

    // returns the cell of a time without a date, given in nanoseconds; text is what the file has
    private static Cell time(long nanos, String text) {
        // a longer time is not a time of day
        return nanos < 0 || nanos >= NANOS_PER_DAY ? Cell.error(ERR_ELAPSED_TIME, text)
            : Cell.error(ERR_TIME_OF_DAY, timeText(LocalTime.ofNanoOfDay(nanos)));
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
            long ms = Math.min(Math.round(d * MILLIS_PER_DAY), MILLIS_PER_DAY - 1);
            return time(ms * 1000000, text);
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
            XlsxCells cells = new XlsxCells(date1904, strings(workbook), new XlsxStyles(workbook));
            try (InputStream in = part(workbook, rel).getInputStream()) {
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

    // reads the shared strings
    private static List<String> strings(PackagePart workbook) throws Exception {
        List<String> rv = new ArrayList<String>();
        PackagePart p = partOfType(workbook, "/sharedStrings");
        if (p == null) {
            return rv;
        }
        try (InputStream in = p.getInputStream()) {
            XMLStreamReader x = Xml.reader(in);
            while (x.hasNext()) {
                if (x.next() == XMLStreamConstants.START_ELEMENT && "si".equals(x.getLocalName())) {
                    rv.add(unescape(richText(x)));
                }
            }
        }
        return rv;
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
        private final Map<Integer, FormatCode> formats = new HashMap<Integer, FormatCode>();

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
        FormatCode format(String style) {
            if (style == null && ids.isEmpty()) {
                return FormatCode.of(0, null);
            }
            int i = style == null ? 0 : Integer.parseInt(style.trim());
            FormatCode rv = formats.get(i);
            if (rv == null) {
                int id = ids.get(i);
                rv = FormatCode.of(id, codes.get(id));
                formats.put(i, rv);
            }
            return rv;
        }
    }

    // the cells of an .xlsx worksheet
    private final class XlsxCells {
        private final boolean date1904;
        private final List<String> strings;
        private final XlsxStyles styles;
        // the errors of the formulas that other cells share, by their index
        private final Map<String, String> shared = new HashMap<String, String>();
        // the shared strings already given to a cell
        private final Set<Integer> used = new HashSet<Integer>();

        XlsxCells(boolean date1904, List<String> strings, XlsxStyles styles) {
            this.date1904 = date1904;
            this.strings = strings;
            this.styles = styles;
        }

        void read(XMLStreamReader x) throws XMLStreamException, IOException {
            boolean rows_hidden = false;
            // the next row
            long next = 0;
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
                            hidden_cols.add(new long[] {Long.parseLong(Xml.attr(x, "min").trim()) - 1,
                                Long.parseLong(Xml.attr(x, "max").trim()) - 1});
                        }
                        break;
                    case "row": {
                        String r = Xml.attr(x, "r");
                        long row = r == null ? next : Long.parseLong(r.trim()) - 1;
                        if (row < next || row >= SpreadsheetLimits.EXCEL_MAX_ROWS) {
                            throw formatError("the rows are not in order", null);
                        }
                        if (rows_hidden && row > next) {
                            hidden_rows.add(new long[] {next, row - 1});
                        }
                        if (isTrue(Xml.attr(x, "hidden")) || isZero(Xml.attr(x, "ht"))) {
                            hidden_rows.add(new long[] {row, row});
                        }
                        next = row + 1;
                        readRow(x, row);
                        break;
                    }
                    case "mergeCell":
                        addMerged(range(Xml.attr(x, "ref")), 1, 1);
                        break;
                    case "worksheet":
                    case "cols":
                    case "sheetData":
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
                Cell c = readCell(x, row, col);
                if (c != null) {
                    addCell(cells, row, col, c, c.copy);
                }
            }
            addRow(row, cells);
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

        private Cell value(String type, String style, String v, String is, long row, long col) {
            if ("inlineStr".equals(type)) {
                String s = is != null ? is : v;
                return s == null ? null : Cell.value(unescape(s));
            }
            if ("str".equals(type)) {
                return v == null ? null : Cell.value(unescape(v));
            }
            if (v == null || v.isEmpty()) {
                return null;
            }
            switch (type) {
                case "s": {
                    int i;
                    try {
                        i = Integer.parseInt(v.trim());
                    } catch (NumberFormatException e) {
                        i = -1;
                    }
                    if (i < 0 || i >= strings.size()) {
                        throw cellError(row, col, "refers to a string that the workbook does not have");
                    }
                    String s = strings.get(i);
                    Cell rv = Cell.value(s);
                    // each further use is a further copy in the result
                    rv.copy = !used.add(i);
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
                    FormatCode f;
                    try {
                        f = styles.format(style);
                    } catch (IndexOutOfBoundsException | NumberFormatException e) {
                        throw cellError(row, col, "has a format that the workbook does not have");
                    }
                    if (f.kind == FormatCode.Kind.NUMBER || c.error != null) {
                        return c;
                    }
                    if (f.kind == FormatCode.Kind.UNKNOWN) {
                        // it can be a date
                        return Cell.error(ERR_UNKNOWN_FORMAT, v.trim());
                    }
                    return serial((Double)c.value, date1904, f.elapsed, v.trim());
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
        return date(isoDate(v), v);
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
            boolean body = false;
            int i = 0;
            while (x.hasNext()) {
                if (x.next() != XMLStreamConstants.START_ELEMENT) {
                    continue;
                }
                if (!body) {
                    body = isElement(x, OdsSource.NS_OFFICE, "spreadsheet");
                } else if (isElement(x, OdsSource.NS_TABLE, "table") && i++ == index) {
                    new OdsCells(x).read();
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

        OdsCells(XMLStreamReader x) {
            this.x = x;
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
                                hidden_cols.add(new long[] {col, col + n - 1});
                            }
                            col += n;
                            Xml.skipElement(x);
                            break;
                        }
                        case "table-row":
                            readRow(hidden);
                            break;
                        default:
                            Xml.skipElement(x);
                            break;
                    }
                }
            }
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
                hidden_rows.add(new long[] {first, row - 1});
            }
            // the repeats of the row from the header row on; the rows before it are read for the formulas that give
            // cells of later rows
            long start = first;
            first = Math.max(first, header_row);
            repeated = Math.max(row - first, 0);
            List<Cell> cells = new ArrayList<Cell>();
            List<long[]> places = new ArrayList<long[]>();
            long c = 0;
            // the row after the last one with a value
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
                    addMerged(new long[] {start, start + rows_spanned - 1, c, c + cols_spanned - 1}, row - start, n);
                }
                String formula = table("formula");
                if (formula != null) {
                    formula = isExternalOdf(formula) ? ERR_EXTERNAL_LINK : ERR_FORMULA;
                    // a formula that gives all cells of a range, with its repeats; only the first cell has it
                    fill(start, new long[] {start, row - 1 + count("number-matrix-rows-spanned") - 1, c,
                        c + n - 1 + count("number-matrix-columns-spanned") - 1}, formula);
                }
                Cell v = readCell(first, c, repeated == 0, formula);
                if (v != null && !v.isEmpty()) {
                    checkPosition(row - 1, c + n - 1);
                    end = row;
                    cells.add(v);
                    places.add(new long[] {c, n});
                } else if (v != null) {
                    // an empty string is only of interest as the result of a formula that gives the cells of a range
                    long filled = filledTo(c, n);
                    if (filled >= first) {
                        end = Math.max(end, Math.min(filled + 1, row));
                        cells.add(v);
                        places.add(new long[] {c, Math.min(n, max_columns - c)});
                    }
                }
                c += n;
            }
            for (long r = first; r < end; ++r) {
                List<Object> out = new ArrayList<Object>();
                for (int i = 0; i < cells.size(); ++i) {
                    long[] p = places.get(i);
                    for (long k = p[0]; k < p[0] + p[1]; ++k) {
                        Cell v = cells.get(i);
                        String filled = v.formula ? null : filledBy(r, k);
                        if (filled == null && v.isEmpty()) {
                            continue;
                        }
                        // the file has the content for the first of the cells
                        addCell(out, r, k, filled == null ? v : Cell.formula(filled, v), r > first || k > p[0]);
                    }
                }
                addRow(r, out);
            }
        }

        // reads a cell element, at whose start the reader is; returns null for a blank cell or if it is not needed
        private Cell readCell(long r, long c, boolean skip, String formula) throws XMLStreamException {
            String type = x.getAttributeValue(OdsSource.NS_OFFICE, "value-type");
            String attr = type == null ? null : x.getAttributeValue(OdsSource.NS_OFFICE, valueAttribute(type));
            boolean error = "error".equals(x.getAttributeValue(OdsSource.NS_CALCEXT, "value-type"));
            String text = readText();
            if (skip) {
                return null;
            }
            Cell rv = error ? Cell.error(ERR_VALUE, text.trim()) : value(type, attr, text, r, c);
            return formula == null ? rv : Cell.formula(formula, rv);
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
            if (type == null || type.isEmpty()) {
                // without a type and without text there is no value; a string can be empty
                return text.isEmpty() ? null : Cell.value(text);
            }
            if ("string".equals(type)) {
                return Cell.value(attr != null ? attr : text);
            }
            if ("void".equals(type)) {
                return null;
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

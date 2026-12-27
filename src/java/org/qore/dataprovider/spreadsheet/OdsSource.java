/*  OdsSource.java Copyright 2026 Qore Technologies, s.r.o.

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
import java.time.Duration;
import java.time.LocalDate;
import java.time.LocalDateTime;
import java.time.OffsetDateTime;
import java.time.format.DateTimeParseException;
import java.util.ArrayList;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

import javax.xml.stream.XMLStreamConstants;
import javax.xml.stream.XMLStreamException;
import javax.xml.stream.XMLStreamReader;

import org.qore.dataprovider.format.OdsSheetFill;

/**
 * The worksheets (tables) of an OpenDocument Spreadsheet (.ods) workbook, read from memory as a stream
 *
 * The workbook's {@code content.xml} is read with the JDK's StAX parser, one row at a time; no third-party library
 * is used.  Repeated empty rows and cells (which spreadsheet applications write to fill a sheet to its end) are
 * counted without being expanded.
 */
final class OdsSource extends SheetSource {
    /** The MIME type of an OpenDocument spreadsheet */
    static final String MIME_TYPE = "application/vnd.oasis.opendocument.spreadsheet";

    static final String NS_OFFICE = "urn:oasis:names:tc:opendocument:xmlns:office:1.0";
    static final String NS_TABLE = "urn:oasis:names:tc:opendocument:xmlns:table:1.0";
    static final String NS_TEXT = "urn:oasis:names:tc:opendocument:xmlns:text:1.0";
    static final String NS_STYLE = "urn:oasis:names:tc:opendocument:xmlns:style:1.0";
    static final String NS_CALCEXT = "urn:org:documentfoundation:names:experimental:calc:xmlns:calcext:1.0";

    // the date of time cells: Excel's day zero, as the ODS data provider reads them
    private static final LocalDateTime TIME_BASE = LocalDateTime.of(1899, 12, 31, 0, 0);

    private final InMemoryZip zip;
    // the worksheets, read when first needed
    private List<SheetInfo> sheets;
    // the worksheet being read
    private InputStream content_in;
    private XMLStreamReader xr;
    // the depth of the reader below the table element being read
    private int depth;
    // the number of the next row
    private long next_number;
    // a row repeated more than once: the row and the copies still to return
    private ArrayList<Object> repeat_cells;
    private long repeat_left;
    // contiguous empty rows starting from a run with >= OdsSheetFill.MIN_REPEAT repetitions, held in O(1) memory
    // until either later content appears (SpreadsheetReader fills the gap) or the table ends (judged as sheet fill)
    private long pending_empty_start;
    private long pending_empty_count;

    /**
     * Opens the workbook in the given bytes
     *
     * @throws Exception the data is not a valid .ods workbook
     */
    OdsSource(byte[] data, SpreadsheetLimits limits) throws Exception {
        super(limits);
        zip = new InMemoryZip(data, limits, "ODS workbook");
        boolean ok = false;
        try {
            String mime = zip.readSmallEntry("mimetype", 256);
            if (mime != null && !MIME_TYPE.equals(mime.trim())) {
                throw new IOException("the document is not an OpenDocument spreadsheet; its MIME type is \""
                    + mime.trim() + "\"");
            }
            if (zip.getEntry("content.xml") == null) {
                throw new IOException("the archive has no content.xml, so it is not an OpenDocument spreadsheet");
            }
            ok = true;
        } finally {
            if (!ok) {
                zip.close();
            }
        }
    }

    // opens content.xml and moves the reader to the office:spreadsheet element; returns false if it has none
    private XMLStreamReader openContent() throws IOException, XMLStreamException {
        closeSheet();
        content_in = zip.getInputStream("content.xml");
        xr = Xml.reader(content_in);
        while (xr.hasNext()) {
            if (xr.next() == XMLStreamConstants.START_ELEMENT && NS_OFFICE.equals(xr.getNamespaceURI())
                    && "spreadsheet".equals(xr.getLocalName())) {
                return xr;
            }
        }
        throw new IOException("the document has no spreadsheet body, so it is not an OpenDocument spreadsheet");
    }

    @Override
    List<SheetInfo> getSheets() throws IOException {
        if (sheets != null) {
            return sheets;
        }
        List<SheetInfo> rv = new ArrayList<SheetInfo>();
        // the names of the table styles that hide a table
        Set<String> hidden_styles = new HashSet<String>();
        closeSheet();
        try {
            content_in = zip.getInputStream("content.xml");
            xr = Xml.reader(content_in);
            boolean in_body = false;
            String style = null;
            while (xr.hasNext()) {
                int ev = xr.next();
                if (ev != XMLStreamConstants.START_ELEMENT) {
                    continue;
                }
                String ns = xr.getNamespaceURI();
                String ln = xr.getLocalName();
                if (!in_body) {
                    if (NS_STYLE.equals(ns) && "style".equals(ln)) {
                        style = "table".equals(xr.getAttributeValue(NS_STYLE, "family"))
                            ? xr.getAttributeValue(NS_STYLE, "name") : null;
                    } else if (style != null && NS_STYLE.equals(ns) && "table-properties".equals(ln)) {
                        if ("false".equals(xr.getAttributeValue(NS_TABLE, "display"))) {
                            hidden_styles.add(style);
                        }
                    } else if (NS_OFFICE.equals(ns) && "spreadsheet".equals(ln)) {
                        in_body = true;
                    }
                    continue;
                }
                if (NS_TABLE.equals(ns) && "table".equals(ln)) {
                    String name = xr.getAttributeValue(NS_TABLE, "name");
                    String sn = xr.getAttributeValue(NS_TABLE, "style-name");
                    rv.add(new SheetInfo(name == null ? "" : name, rv.size(), sn != null && hidden_styles.contains(sn)));
                }
                // the content of a table and the other elements of the body are not tables of the workbook
                Xml.skipElement(xr);
            }
        } catch (XMLStreamException e) {
            throw new IOException("content.xml is not valid XML: " + e.getMessage(), e);
        } finally {
            closeSheet();
        }
        sheets = rv;
        return sheets;
    }

    @Override
    void openSheet(int index) throws IOException {
        try {
            openContent();
            int i = 0;
            while (xr.hasNext()) {
                int ev = xr.next();
                if (ev == XMLStreamConstants.END_ELEMENT) {
                    // the end of the spreadsheet body
                    break;
                }
                if (ev != XMLStreamConstants.START_ELEMENT) {
                    continue;
                }
                if (NS_TABLE.equals(xr.getNamespaceURI()) && "table".equals(xr.getLocalName()) && i++ == index) {
                    depth = 0;
                    next_number = 1;
                    merged.clear();
                    repeat_cells = null;
                    repeat_left = 0;
                    pending_empty_start = 0;
                    pending_empty_count = 0;
                    return;
                }
                Xml.skipElement(xr);
            }
            closeSheet();
            throw new IOException("the workbook has no worksheet " + index);
        } catch (XMLStreamException e) {
            closeSheet();
            throw new IOException("content.xml is not valid XML: " + e.getMessage(), e);
        }
    }

    @Override
    Row nextRow() throws IOException {
        if (repeat_left > 0) {
            --repeat_left;
            return new Row(next_number++, new ArrayList<Object>(repeat_cells));
        }
        if (xr == null) {
            return null;
        }
        try {
            while (true) {
                int ev = xr.next();
                if (ev == XMLStreamConstants.START_ELEMENT) {
                    String ns = xr.getNamespaceURI();
                    String ln = xr.getLocalName();
                    if (NS_TABLE.equals(ns)) {
                        if ("table-row".equals(ln)) {
                            Row row = readRow();
                            if (row != null) {
                                return row;
                            }
                            continue;
                        }
                        if ("table-row-group".equals(ln) || "table-header-rows".equals(ln)
                                || "table-rows".equals(ln)) {
                            // rows in groups are rows of the table
                            ++depth;
                            continue;
                        }
                    }
                    // columns, shapes, named ranges and other content of the table
                    Xml.skipElement(xr);
                } else if (ev == XMLStreamConstants.END_ELEMENT) {
                    if (depth == 0) {
                        // the end of the table: judge any pending trailing empty block together
                        long pend_start = pending_empty_start;
                        long pend_count = pending_empty_count;
                        closeSheet();
                        if (pend_count > 0 && !OdsSheetFill.isTrailingSheetFill(pend_start, pend_count)) {
                            ArrayList<Object> empty = new ArrayList<Object>();
                            if (pend_count > 1) {
                                repeat_cells = empty;
                                repeat_left = pend_count - 1;
                                next_number = pend_start + 1;
                            }
                            return new Row(pend_start, empty, null);
                        }
                        return null;
                    }
                    --depth;
                }
            }
        } catch (XMLStreamException e) {
            closeSheet();
            throw new IOException("content.xml is not valid XML: " + e.getMessage(), e);
        }
    }

    // reads a row element, at whose start the reader is; returns null for an empty row
    private Row readRow() throws XMLStreamException, IOException {
        long repeated = getRepeat(xr.getAttributeValue(NS_TABLE, "number-rows-repeated"));
        long number = next_number;
        ArrayList<Object> cells = new ArrayList<Object>();
        ArrayList<String> formulas = null;
        int col = 0;
        while (true) {
            int ev = xr.next();
            if (ev == XMLStreamConstants.START_ELEMENT) {
                String ln = xr.getLocalName();
                if (NS_TABLE.equals(xr.getNamespaceURI())
                        && ("table-cell".equals(ln) || "covered-table-cell".equals(ln))) {
                    long cols = getRepeat(xr.getAttributeValue(NS_TABLE, "number-columns-repeated"));
                    long span_cols = getRepeat(xr.getAttributeValue(NS_TABLE, "number-columns-spanned"));
                    long span_rows = getRepeat(xr.getAttributeValue(NS_TABLE, "number-rows-spanned"));
                    if ((span_cols > 1 || span_rows > 1) && number <= SpreadsheetLimits.EXCEL_MAX_ROWS
                            && col < limits.max_columns) {
                        addMerged(new int[] {(int)number - 1, (int)Math.min(SpreadsheetLimits.EXCEL_MAX_ROWS,
                            number - 1 + span_rows - 1), col, (int)Math.min(limits.max_columns - 1,
                            col + span_cols - 1)});
                    }
                    String formula = read_formulas ? xr.getAttributeValue(NS_TABLE, "formula") : null;
                    Object v = readCell(number, col);
                    if (v != null) {
                        for (long i = 0; i < cols; ++i) {
                            setCell(cells, (int)Math.min(Integer.MAX_VALUE, col + i), v, number);
                        }
                    }
                    if (formula != null && !formula.isEmpty()) {
                        // the columns beyond the limit hold no value, so they are not records' cells
                        for (long i = 0; i < cols && col + i < limits.max_columns; ++i) {
                            formulas = setFormula(formulas, (int)(col + i), FormulaText.fromOdf(formula));
                        }
                    }
                    col = (int)Math.min(Integer.MAX_VALUE, col + cols);
                } else {
                    Xml.skipElement(xr);
                }
            } else if (ev == XMLStreamConstants.END_ELEMENT) {
                break;
            }
        }
        next_number = OdsSheetFill.addSaturating(next_number, repeated);
        if (cells.isEmpty() && formulas == null) {
            // empty rows are skipped when not requested; when requested, any empty block starting with at least
            // OdsSheetFill.MIN_REPEAT repetitions is accumulated in O(1) memory and judged at the end of the table
            // (so LibreOffice's long-run + final-single-row tail and split fills are dropped together, while interior
            // gaps before later content are reconstructed by SpreadsheetReader)
            if (!preserve_empty_rows) {
                return null;
            }
            if (pending_empty_count > 0) {
                pending_empty_count = OdsSheetFill.addSaturating(pending_empty_count, repeated);
                return null;
            }
            if (repeated >= OdsSheetFill.MIN_REPEAT) {
                pending_empty_start = number;
                pending_empty_count = repeated;
                return null;
            }
            if (repeated > 1) {
                repeat_cells = cells;
                repeat_left = repeated - 1;
                next_number = number + 1;
            }
            return new Row(number, cells, null);
        }
        // a non-empty row ends any pending empty block; SpreadsheetReader fills the interior gap up to number
        pending_empty_start = 0;
        pending_empty_count = 0;
        if (repeated > 1) {
            repeat_cells = cells;
            repeat_left = repeated - 1;
            next_number = number + 1;
        }
        // the formulas are those of the first row of repeated rows, as the ODS data provider reads them
        return new Row(number, cells, formulas);
    }

    // returns the repeat count of a row or cell
    private static long getRepeat(String v) throws IOException {
        if (v == null || v.isEmpty()) {
            return 1;
        }
        try {
            long n = Long.parseLong(v.trim());
            if (n < 1) {
                throw new IOException("invalid repeat count \"" + v + "\"");
            }
            return n;
        } catch (NumberFormatException e) {
            throw new IOException("invalid repeat count \"" + v + "\"");
        }
    }

    // reads a cell element, at whose start the reader is, and returns its value, or null if it has none
    private Object readCell(long row, int col) throws XMLStreamException, IOException {
        String type = xr.getAttributeValue(NS_OFFICE, "value-type");
        String value = xr.getAttributeValue(NS_OFFICE, "value");
        String bool_value = xr.getAttributeValue(NS_OFFICE, "boolean-value");
        String date_value = xr.getAttributeValue(NS_OFFICE, "date-value");
        String time_value = xr.getAttributeValue(NS_OFFICE, "time-value");
        String string_value = xr.getAttributeValue(NS_OFFICE, "string-value");
        boolean error = "error".equals(xr.getAttributeValue(NS_CALCEXT, "value-type"));
        String text = readCellText();
        String where = getColumnName(col) + row;
        if (error) {
            return new CellError(text.trim());
        }
        if (type == null || type.isEmpty()) {
            return text.isEmpty() ? null : text;
        }
        try {
            switch (type) {
                case "float":
                case "percentage":
                case "currency":
                    return value == null || value.isEmpty() ? null : Double.parseDouble(value.trim());
                case "boolean":
                    return bool_value == null || bool_value.isEmpty() ? null
                        : "true".equalsIgnoreCase(bool_value.trim()) || "1".equals(bool_value.trim());
                case "date":
                    return date_value == null || date_value.isEmpty() ? null : parseDate(date_value.trim());
                case "time":
                    return time_value == null || time_value.isEmpty() ? null
                        : TIME_BASE.plus(Duration.parse(time_value.trim()));
                case "string":
                    return string_value != null ? string_value : text;
                default:
                    return text.isEmpty() ? null : text;
            }
        } catch (NumberFormatException | DateTimeParseException e) {
            throw new IOException("cell " + where + " has an invalid " + type + " value: " + e.getMessage());
        }
    }

    // parses an ODF date value: a date, or a date and time with an optional fraction and offset
    private static LocalDateTime parseDate(String v) {
        if (v.indexOf('T') < 0) {
            return LocalDate.parse(v).atStartOfDay();
        }
        // a time zone offset is not part of a cell's value, which has no time zone
        if (v.endsWith("Z") || v.lastIndexOf('+') > v.indexOf('T') || v.lastIndexOf('-') > v.indexOf('T')) {
            return OffsetDateTime.parse(v).toLocalDateTime();
        }
        return LocalDateTime.parse(v);
    }

    /**
     * Reads the content of a cell element, at whose start the reader is, up to and including its end tag, and
     * returns its text: its paragraphs separated by line breaks; the text of annotations and of tables in the cell is
     * not part of it
     */
    private String readCellText() throws XMLStreamException {
        StringBuilder sb = new StringBuilder();
        int d = 1;
        // the depth of the paragraph element that the reader is in; 0 if none
        int para = 0;
        boolean first = true;
        while (d > 0) {
            int ev = xr.next();
            if (ev == XMLStreamConstants.START_ELEMENT) {
                String ns = xr.getNamespaceURI();
                String ln = xr.getLocalName();
                if ((NS_OFFICE.equals(ns) && "annotation".equals(ln)) || (NS_TABLE.equals(ns) && "table".equals(ln))) {
                    Xml.skipElement(xr);
                    continue;
                }
                ++d;
                if (NS_TEXT.equals(ns)) {
                    if (para == 0 && ("p".equals(ln) || "h".equals(ln))) {
                        para = d;
                        if (!first) {
                            sb.append('\n');
                        }
                        first = false;
                    } else if (para != 0) {
                        if ("s".equals(ln)) {
                            String c = xr.getAttributeValue(NS_TEXT, "c");
                            int n = 1;
                            if (c != null) {
                                try {
                                    n = Math.max(1, Math.min(Integer.parseInt(c.trim()), 65536));
                                } catch (NumberFormatException e) {
                                    n = 1;
                                }
                            }
                            for (int i = 0; i < n; ++i) {
                                sb.append(' ');
                            }
                        } else if ("tab".equals(ln)) {
                            sb.append('\t');
                        } else if ("line-break".equals(ln)) {
                            sb.append('\n');
                        }
                    }
                }
            } else if (ev == XMLStreamConstants.END_ELEMENT) {
                if (d == para) {
                    para = 0;
                }
                --d;
            } else if (para != 0 && (ev == XMLStreamConstants.CHARACTERS || ev == XMLStreamConstants.CDATA
                    || ev == XMLStreamConstants.SPACE)) {
                sb.append(xr.getText());
            }
        }
        return sb.toString();
    }

    private void closeSheet() {
        if (xr != null) {
            try {
                xr.close();
            } catch (XMLStreamException e) {
                // nothing to release
            }
            xr = null;
        }
        if (content_in != null) {
            try {
                content_in.close();
            } catch (IOException e) {
                // an in-memory stream has nothing to release
            }
            content_in = null;
        }
        repeat_cells = null;
        repeat_left = 0;
        pending_empty_start = 0;
        pending_empty_count = 0;
    }

    @Override
    public void close() throws IOException {
        closeSheet();
        zip.close();
    }
}

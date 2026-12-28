/*  XlsxSource.java Copyright 2026 Qore Technologies, s.r.o.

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
import java.io.PushbackInputStream;
import java.time.LocalDate;
import java.time.LocalDateTime;
import java.time.format.DateTimeParseException;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

import javax.xml.parsers.ParserConfigurationException;
import javax.xml.stream.XMLStreamConstants;
import javax.xml.stream.XMLStreamException;
import javax.xml.stream.XMLStreamReader;

import org.apache.poi.openxml4j.opc.OPCPackage;
import org.apache.poi.openxml4j.util.ZipSecureFile;
import org.apache.poi.ss.usermodel.BuiltinFormats;
import org.apache.poi.ss.usermodel.DateUtil;
import org.apache.poi.util.XMLHelper;
import org.apache.poi.xssf.eventusermodel.ReadOnlySharedStringsTable;
import org.apache.poi.xssf.eventusermodel.XSSFReader;

import org.qore.dataprovider.format.XmlDocuments;

import org.xml.sax.InputSource;
import org.xml.sax.SAXException;
import org.xml.sax.XMLReader;

/**
 * The worksheets of an Excel 2007+ (.xlsx) workbook, read from memory as a stream
 *
 * The workbook is opened with Apache POI's package API on an {@link InMemoryZip}, the worksheet list and the shared
 * string table are read with POI, and each worksheet's XML is read as a stream, one row at a time, so only the shared
 * strings, the cell styles and the current row are in memory.
 *
 * Every XML part is read with a parser that loads no DTD and resolves no external entity: the workbook, the
 * worksheets and the styles with {@link Xml}, and the package's content types, relationships and properties and the
 * shared strings with POI's own parsers ({@code XMLHelper}), which refuse a document type declaration.  Relationships
 * to external targets (external workbook links, linked OLE objects, hyperlinks) are never followed, and embedded
 * objects are never read.
 */
final class XlsxSource extends SheetSource {
    private final InMemoryZip zip;
    private final OPCPackage pkg;
    private final XSSFReader reader;
    // the worksheets and the relationship ID of each
    private final List<SheetInfo> sheets = new ArrayList<SheetInfo>();
    private final List<String> rel_ids = new ArrayList<String>();
    // true if the workbook's dates count from 1904
    private boolean date1904;
    // the shared strings and the styles, read when first needed
    private ReadOnlySharedStringsTable sst;
    private boolean styles_read;
    // the number format ID of each cell format (cellXfs), by style index, and the custom number formats by ID
    private final List<Integer> xf_formats = new ArrayList<Integer>();
    private final Map<Integer, String> num_formats = new HashMap<Integer, String>();
    // whether each style is a date format, by style index
    private final Map<Integer, Boolean> date_styles = new HashMap<Integer, Boolean>();
    // the worksheet being read
    private InputStream sheet_in;
    private XMLStreamReader xr;
    private long last_row;
    // the formula of the cell being read, if formulas are read
    private String cell_formula;
    // the shared formulas of the worksheet by their index: the formula of the first cell, its row and column
    private final Map<String, Object[]> shared_formulas = new HashMap<String, Object[]>();

    /**
     * Opens the workbook in the given bytes
     *
     * @throws Exception the data is not a valid .xlsx workbook
     */
    XlsxSource(byte[] data, SpreadsheetLimits limits) throws Exception {
        super(limits);
        zip = new InMemoryZip(data, limits, "Excel workbook");
        allowArchiveEntries();
        OPCPackage p = null;
        boolean ok = false;
        try {
            p = OPCPackage.open(zip);
            reader = new XSSFReader(p);
            readWorkbook();
            ok = true;
        } finally {
            if (!ok) {
                if (p != null) {
                    p.revert();
                }
                zip.close();
            }
        }
        pkg = p;
    }

    /**
     * Lets POI's package reader open a workbook with as many archive entries as InMemoryZip allows, which refuses more
     * with SPREADSHEET-LIMIT-ERROR before POI reads the workbook, so that the limit of the entries is the same for
     * every format
     *
     * POI refuses a package with more entries than ZipSecureFile's maximum file count (1000 by default) with an error
     * that is not a limit error.  The maximum is a static of the POI classes, which the class loader of the module's
     * Program loads for the module alone; it is only ever raised to the module's limit, never lowered.  POI's other
     * ZipSecureFile limits (entry size, text size, inflate ratio) apply only to POI's own zip readers, which the module
     * does not use: InMemoryZip applies the module's limits instead.
     */
    private static synchronized void allowArchiveEntries() {
        if (ZipSecureFile.getMaxFileCount() < SpreadsheetLimits.MAX_ARCHIVE_ENTRIES) {
            ZipSecureFile.setMaxFileCount(SpreadsheetLimits.MAX_ARCHIVE_ENTRIES);
        }
    }

    // reads the worksheet list and the date system of the workbook
    private void readWorkbook() throws Exception {
        try (InputStream in = reader.getWorkbookData()) {
            XMLStreamReader x = Xml.reader(in);
            try {
                while (x.hasNext()) {
                    if (x.next() != XMLStreamConstants.START_ELEMENT) {
                        continue;
                    }
                    String ln = x.getLocalName();
                    if ("workbookPr".equals(ln)) {
                        String v = Xml.attr(x, "date1904");
                        date1904 = "1".equals(v) || "true".equalsIgnoreCase(v);
                    } else if ("definedName".equals(ln)) {
                        // a named range: not a function name, and with a reference
                        String name = Xml.attr(x, "name");
                        String function = Xml.attr(x, "function");
                        String ref = x.getElementText();
                        if (name != null && ref != null && !ref.isEmpty()
                                && !("1".equals(function) || "true".equals(function))) {
                            named_ranges.put(name, ref);
                        }
                    } else if ("sheet".equals(ln)) {
                        String name = Xml.attr(x, "name");
                        String state = Xml.attr(x, "state");
                        String id = Xml.attr(x, "id");
                        if (name == null || id == null) {
                            throw new IOException("a worksheet of the workbook has no name or no relationship ID");
                        }
                        sheets.add(new SheetInfo(name, sheets.size(), state != null && !"visible".equals(state)));
                        rel_ids.add(id);
                    }
                }
            } finally {
                x.close();
            }
        }
    }

    @Override
    List<SheetInfo> getSheets() {
        return sheets;
    }

    /** The shared strings, read with POI's parser without its limit for text with character entities */
    private static final class SharedStringTable extends ReadOnlySharedStringsTable {
        SharedStringTable(OPCPackage pkg) throws IOException, SAXException {
            super(pkg, false);
        }

        // called by the constructor of the base class
        @Override
        public void readFrom(InputStream in) throws IOException, SAXException {
            PushbackInputStream data = new PushbackInputStream(in, 1);
            int first = data.read();
            if (first < 0) {
                return;
            }
            data.unread(first);
            XMLReader parser;
            try {
                parser = XMLHelper.newXMLReader();
            } catch (ParserConfigurationException e) {
                throw new IOException("no parser for the shared strings: " + e.getMessage(), e);
            }
            Xml.allowCharacterEntities(parser);
            parser.setContentHandler(this);
            parser.parse(new InputSource(data));
        }
    }

    @Override
    void openSheet(int index) throws IOException {
        closeSheet();
        if (sst == null) {
            try {
                sst = new SharedStringTable(pkg);
            } catch (SAXException e) {
                throw new IOException("the shared strings of the workbook cannot be read: " + e.getMessage(), e);
            }
        }
        try {
            sheet_in = reader.getSheet(rel_ids.get(index));
            xr = Xml.reader(sheet_in);
            // move to the sheet data
            while (xr.hasNext()) {
                if (xr.next() == XMLStreamConstants.START_ELEMENT && "sheetData".equals(xr.getLocalName())) {
                    last_row = 0;
                    shared_formulas.clear();
                    merged.clear();
                    return;
                }
            }
            // a worksheet without sheet data has no rows
            closeSheet();
        } catch (XMLStreamException e) {
            closeSheet();
            throw new IOException("worksheet \"" + sheets.get(index).name + "\" is not valid XML: "
                + e.getMessage(), e);
        } catch (org.apache.poi.openxml4j.exceptions.InvalidFormatException e) {
            closeSheet();
            throw new IOException("worksheet \"" + sheets.get(index).name + "\" cannot be read: " + e.getMessage(), e);
        }
    }

    @Override
    Row nextRow() throws IOException {
        if (xr == null) {
            return null;
        }
        try {
            while (xr.hasNext()) {
                int ev = xr.next();
                if (ev == XMLStreamConstants.START_ELEMENT) {
                    if ("row".equals(xr.getLocalName())) {
                        return readRow();
                    }
                    Xml.skipElement(xr);
                } else if (ev == XMLStreamConstants.END_ELEMENT) {
                    // the end of the sheet data
                    readMergedCells();
                    break;
                }
            }
            closeSheet();
            return null;
        } catch (XMLStreamException e) {
            closeSheet();
            throw new IOException("a worksheet is not valid XML: " + e.getMessage(), e);
        }
    }

    // reads the merged ranges after the sheet data, up to the end of the worksheet
    private void readMergedCells() throws XMLStreamException {
        while (xr.hasNext()) {
            int ev = xr.next();
            if (ev != XMLStreamConstants.START_ELEMENT) {
                continue;
            }
            if ("mergeCell".equals(xr.getLocalName())) {
                int[] range = parseRange(Xml.attr(xr, "ref"));
                if (range != null) {
                    addMerged(range);
                }
            } else if (!"mergeCells".equals(xr.getLocalName())) {
                Xml.skipElement(xr);
            }
        }
    }

    // parses a range such as B2:D3 to 0-based {first row, last row, first column, last column}, or null if invalid
    private static int[] parseRange(String ref) {
        if (ref == null) {
            return null;
        }
        String[] parts = ref.split(":", -1);
        if (parts.length > 2) {
            return null;
        }
        int[] a = parseCell(parts[0]);
        int[] b = parts.length == 2 ? parseCell(parts[1]) : a;
        if (a == null || b == null) {
            return null;
        }
        return new int[] {Math.min(a[0], b[0]), Math.max(a[0], b[0]), Math.min(a[1], b[1]), Math.max(a[1], b[1])};
    }

    // parses a cell reference to 0-based {row, column}, or null if invalid
    private static int[] parseCell(String ref) {
        int col = getColumnIndex(ref);
        if (col < 0) {
            return null;
        }
        int i = 0;
        while (i < ref.length() && Character.isLetter(ref.charAt(i))) {
            ++i;
        }
        try {
            long row = Long.parseLong(ref.substring(i));
            if (row < 1 || row > SpreadsheetLimits.EXCEL_MAX_ROWS) {
                return null;
            }
            return new int[] {(int)row - 1, col};
        } catch (NumberFormatException e) {
            return null;
        }
    }

    // reads a row element, at whose start the reader is
    private Row readRow() throws XMLStreamException, IOException {
        String r = Xml.attr(xr, "r");
        long number;
        if (r != null) {
            try {
                number = Long.parseLong(r);
            } catch (NumberFormatException e) {
                throw new IOException("a row has an invalid row number \"" + r + "\"");
            }
            if (number <= last_row) {
                throw new IOException(String.format("row %d follows row %d; the rows of a worksheet must be in "
                    + "order", number, last_row));
            }
        } else {
            number = last_row + 1;
        }
        last_row = number;
        ArrayList<Object> cells = new ArrayList<Object>();
        ArrayList<String> formulas = null;
        int col = -1;
        while (true) {
            int ev = xr.next();
            if (ev == XMLStreamConstants.START_ELEMENT) {
                if ("c".equals(xr.getLocalName())) {
                    String ref = Xml.attr(xr, "r");
                    int c = ref == null ? -1 : getColumnIndex(ref);
                    col = c < 0 ? col + 1 : c;
                    cell_formula = null;
                    Object v = readCell(number, col);
                    if (v != null) {
                        setCell(cells, col, v, number);
                    }
                    if (cell_formula != null) {
                        formulas = setFormula(formulas, col, cell_formula);
                    }
                } else {
                    Xml.skipElement(xr);
                }
            } else if (ev == XMLStreamConstants.END_ELEMENT) {
                return new Row(number, cells, formulas);
            }
        }
    }

    // reads a cell element, at whose start the reader is, and returns its value
    private Object readCell(long row, int col) throws XMLStreamException, IOException {
        String t = Xml.attr(xr, "t");
        String s = Xml.attr(xr, "s");
        String v = null;
        String is = null;
        while (true) {
            int ev = xr.next();
            if (ev == XMLStreamConstants.START_ELEMENT) {
                String ln = xr.getLocalName();
                if ("v".equals(ln)) {
                    v = xr.getElementText();
                } else if ("f".equals(ln) && read_formulas) {
                    readFormula(row, col);
                } else if ("is".equals(ln)) {
                    is = readInlineString();
                } else {
                    // the formula (f), whose value is the cached value in v, and extensions
                    Xml.skipElement(xr);
                }
            } else if (ev == XMLStreamConstants.END_ELEMENT) {
                break;
            }
        }
        String where = getColumnName(col) + row;
        if (t == null) {
            t = "n";
        }
        switch (t) {
            case "inlineStr":
                return is != null ? is : v;
            case "s": {
                if (v == null || v.isEmpty()) {
                    return null;
                }
                int idx;
                try {
                    idx = Integer.parseInt(v.trim());
                } catch (NumberFormatException e) {
                    throw new IOException("cell " + where + " has an invalid shared string index \"" + v + "\"");
                }
                // the attributes of the table with the number of its strings are optional and can be wrong
                try {
                    return sst.getItemAt(idx).getString();
                } catch (IllegalStateException | IndexOutOfBoundsException e) {
                    // the message of POI has all strings of the table
                    throw new IOException("cell " + where + " refers to shared string " + idx + ", which the "
                        + "workbook does not have");
                }
            }
            case "str":
                return v;
            case "b":
                if (v == null || v.isEmpty()) {
                    return null;
                }
                return "1".equals(v.trim()) || "true".equalsIgnoreCase(v.trim());
            case "e":
                return v == null ? null : new CellError(v);
            case "d": {
                if (v == null || v.isEmpty()) {
                    return null;
                }
                try {
                    return v.indexOf('T') >= 0 ? LocalDateTime.parse(v) : LocalDate.parse(v).atStartOfDay();
                } catch (DateTimeParseException e) {
                    throw new IOException("cell " + where + " has an invalid date \"" + v + "\"");
                }
            }
            case "n": {
                if (v == null || v.isEmpty()) {
                    return null;
                }
                double d;
                try {
                    d = Double.parseDouble(v);
                } catch (NumberFormatException e) {
                    throw new IOException("cell " + where + " has an invalid number \"" + v + "\"");
                }
                if (s != null && DateUtil.isValidExcelDate(d) && isDateStyle(s)) {
                    return DateUtil.getLocalDateTime(d, date1904);
                }
                return d;
            }
            default:
                throw new IOException("cell " + where + " has an unknown type \"" + t + "\"");
        }
    }

    // reads a formula element, at whose start the reader is: its text, or for a cell of a shared formula the formula
    // of the shared formula's first cell moved to the cell
    private void readFormula(long row, int col) throws XMLStreamException {
        String type = Xml.attr(xr, "t");
        String si = "shared".equals(type) ? Xml.attr(xr, "si") : null;
        String text = xr.getElementText();
        if (text != null && !text.isEmpty()) {
            if (si != null) {
                shared_formulas.put(si, new Object[] {text, row, col});
            }
            cell_formula = text;
            return;
        }
        Object[] master = si == null ? null : shared_formulas.get(si);
        if (master != null) {
            cell_formula = FormulaText.move((String)master[0], row - (Long)master[1], col - (Integer)master[2]);
        }
    }

    // reads an inline string element, at whose start the reader is: its text, without phonetic runs
    private String readInlineString() throws XMLStreamException {
        StringBuilder sb = new StringBuilder();
        int depth = 1;
        // the depth of a phonetic run (rPh) that the reader is in; 0 if none
        int skip = 0;
        boolean in_t = false;
        while (depth > 0) {
            int ev = xr.next();
            if (ev == XMLStreamConstants.START_ELEMENT) {
                ++depth;
                String ln = xr.getLocalName();
                if (skip == 0 && "rPh".equals(ln)) {
                    skip = depth;
                } else if (skip == 0 && "t".equals(ln)) {
                    in_t = true;
                }
            } else if (ev == XMLStreamConstants.END_ELEMENT) {
                if (depth == skip) {
                    skip = 0;
                }
                in_t = false;
                --depth;
            } else if (in_t && (ev == XMLStreamConstants.CHARACTERS || ev == XMLStreamConstants.CDATA
                    || ev == XMLStreamConstants.SPACE)) {
                sb.append(xr.getText());
            }
        }
        return sb.toString();
    }

    // returns true if the given style is a date format; throws an exception if the styles have a document type
    // declaration
    private boolean isDateStyle(String s) throws IOException {
        int idx;
        try {
            idx = Integer.parseInt(s.trim());
        } catch (NumberFormatException e) {
            return false;
        }
        Boolean rv = date_styles.get(idx);
        if (rv != null) {
            return rv;
        }
        if (!styles_read) {
            try {
                readStyles();
            } catch (XmlDocuments.DocumentTypeException e) {
                throw new IOException("the styles of the workbook cannot be read: " + e.getMessage(), e);
            } catch (Exception e) {
                // a workbook whose styles cannot be read has no date formats
                xf_formats.clear();
                num_formats.clear();
            }
            styles_read = true;
        }
        boolean date = false;
        if (idx >= 0 && idx < xf_formats.size()) {
            int id = xf_formats.get(idx);
            String fmt = num_formats.get(id);
            if (fmt == null) {
                fmt = BuiltinFormats.getBuiltinFormat(id);
            }
            date = fmt != null && DateUtil.isADateFormat(id, fmt);
        }
        date_styles.put(idx, date);
        return date;
    }

    // reads the number formats and the cell formats of the styles part, if any
    private void readStyles() throws Exception {
        try (InputStream in = reader.getStylesData()) {
            XMLStreamReader x = Xml.reader(in);
            try {
                // the depth of the cellXfs element that the reader is in; 0 if none
                int depth = 0;
                int in_xfs = 0;
                while (x.hasNext()) {
                    int ev = x.next();
                    if (ev == XMLStreamConstants.END_ELEMENT) {
                        if (depth == in_xfs) {
                            in_xfs = 0;
                        }
                        --depth;
                        continue;
                    }
                    if (ev != XMLStreamConstants.START_ELEMENT) {
                        continue;
                    }
                    ++depth;
                    String ln = x.getLocalName();
                    if ("cellXfs".equals(ln)) {
                        in_xfs = depth;
                    } else if (in_xfs > 0 && depth == in_xfs + 1 && "xf".equals(ln)) {
                        xf_formats.add(parseFormatId(Xml.attr(x, "numFmtId")));
                    } else if (in_xfs == 0 && "numFmt".equals(ln)) {
                        String code = Xml.attr(x, "formatCode");
                        int id = parseFormatId(Xml.attr(x, "numFmtId"));
                        if (code != null && id >= 0) {
                            num_formats.put(id, code);
                        }
                    }
                }
            } finally {
                x.close();
            }
        } catch (org.apache.poi.openxml4j.exceptions.InvalidFormatException e) {
            // the workbook has no styles part
        }
    }

    // returns a number format ID, or 0 (General) if there is none or it is not valid
    private static int parseFormatId(String v) {
        if (v == null) {
            return 0;
        }
        try {
            int id = Integer.parseInt(v.trim());
            return id < 0 ? 0 : id;
        } catch (NumberFormatException e) {
            return 0;
        }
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
        if (sheet_in != null) {
            try {
                sheet_in.close();
            } catch (IOException e) {
                // an in-memory stream has nothing to release
            }
            sheet_in = null;
        }
    }

    @Override
    public void close() throws IOException {
        closeSheet();
        try {
            // a package opened for reading is closed without saving
            pkg.revert();
        } finally {
            zip.close();
        }
    }
}

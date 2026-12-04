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
import java.time.LocalDate;
import java.time.LocalDateTime;
import java.time.format.DateTimeParseException;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

import javax.xml.stream.XMLStreamConstants;
import javax.xml.stream.XMLStreamException;
import javax.xml.stream.XMLStreamReader;

import org.apache.poi.openxml4j.opc.OPCPackage;
import org.apache.poi.ss.usermodel.DateUtil;
import org.apache.poi.xssf.eventusermodel.ReadOnlySharedStringsTable;
import org.apache.poi.xssf.eventusermodel.XSSFReader;
import org.apache.poi.xssf.model.StylesTable;
import org.apache.poi.xssf.usermodel.XSSFCellStyle;

/**
 * The worksheets of an Excel 2007+ (.xlsx) workbook, read from memory as a stream
 *
 * The workbook is opened with Apache POI's package API on an {@link InMemoryZip}, the worksheet list and the shared
 * string table are read with POI, and each worksheet's XML is read as a stream, one row at a time, so only the shared
 * strings, the cell styles and the current row are in memory.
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
    private StylesTable styles;
    private boolean styles_read;
    // whether each style is a date format, by style index
    private final Map<Integer, Boolean> date_styles = new HashMap<Integer, Boolean>();
    // the worksheet being read
    private InputStream sheet_in;
    private XMLStreamReader xr;
    private long last_row;

    /**
     * Opens the workbook in the given bytes
     *
     * @throws Exception the data is not a valid .xlsx workbook
     */
    XlsxSource(byte[] data, SpreadsheetLimits limits) throws Exception {
        super(limits);
        zip = new InMemoryZip(data, limits, "Excel workbook");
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

    @Override
    void openSheet(int index) throws IOException {
        closeSheet();
        if (sst == null) {
            try {
                sst = new ReadOnlySharedStringsTable(pkg, false);
            } catch (org.xml.sax.SAXException e) {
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
        int col = -1;
        while (true) {
            int ev = xr.next();
            if (ev == XMLStreamConstants.START_ELEMENT) {
                if ("c".equals(xr.getLocalName())) {
                    String ref = Xml.attr(xr, "r");
                    int c = ref == null ? -1 : getColumnIndex(ref);
                    col = c < 0 ? col + 1 : c;
                    Object v = readCell(number, col);
                    if (v != null) {
                        setCell(cells, col, v, number);
                    }
                } else {
                    Xml.skipElement(xr);
                }
            } else if (ev == XMLStreamConstants.END_ELEMENT) {
                return new Row(number, cells);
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
                if (idx < 0 || idx >= sst.getCount()) {
                    throw new IOException("cell " + where + " refers to shared string " + idx + ", which the "
                        + "workbook does not have");
                }
                return sst.getItemAt(idx).getString();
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

    // returns true if the given style is a date format
    private boolean isDateStyle(String s) {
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
            styles_read = true;
            try {
                styles = reader.getStylesTable();
            } catch (Exception e) {
                // a workbook without styles has no date formats
                styles = null;
            }
        }
        boolean date = false;
        if (styles != null && idx >= 0 && idx < styles.getNumCellStyles()) {
            XSSFCellStyle cs = styles.getStyleAt(idx);
            String fmt = cs.getDataFormatString();
            date = DateUtil.isADateFormat(cs.getDataFormat(), fmt);
        }
        date_styles.put(idx, date);
        return date;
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

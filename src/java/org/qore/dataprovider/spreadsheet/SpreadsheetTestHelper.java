/*  SpreadsheetTestHelper.java Copyright 2026 Qore Technologies, s.r.o.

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

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.time.LocalDateTime;
import java.util.Map;
import java.util.zip.CRC32;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

import org.apache.poi.hssf.usermodel.HSSFClientAnchor;
import org.apache.poi.hssf.usermodel.HSSFPatriarch;
import org.apache.poi.hssf.usermodel.HSSFSheet;
import org.apache.poi.hssf.usermodel.HSSFWorkbook;
import org.apache.poi.ss.usermodel.Cell;
import org.apache.poi.ss.usermodel.CellStyle;
import org.apache.poi.ss.usermodel.DataFormatter;
import org.apache.poi.ss.usermodel.Row;
import org.apache.poi.ss.usermodel.Sheet;
import org.apache.poi.ss.usermodel.Workbook;
import org.apache.poi.ss.usermodel.WorkbookFactory;
import org.apache.poi.xssf.usermodel.XSSFWorkbook;

/**
 * Creates workbooks in memory for the tests of the spreadsheet data provider; not used by the provider itself
 */
public final class SpreadsheetTestHelper {
    private SpreadsheetTestHelper() {
    }

    /**
     * Returns an Excel workbook (.xlsx, or .xls if {@code xls} is true) written with Apache POI's user model
     *
     * Worksheets, in order:
     * - "Data": header Id, Name, Price, Paid, Shipped, Mixed, Total; three data rows: Id 1-3, Name "item-1"..3,
     *   Price 1.25 * Id, Paid true for even Id, Shipped 2026-01-0Id 10:30 (a date cell), Mixed 1 / "two" / true, and
     *   Total the formula Id+Price, whose cached value is calculated
     * - "Empty": no cells
     * - "Single": header Key, Value and one data row "k", 42
     * - "Hidden": hidden; header H and one data row "h"
     * - "Errors": header A, B; one data row 1 and the formula 1/0, whose cached value is #DIV/0!
     * - "Gaps": a title in A1, the header X, Y in row 3, data rows 4 and 6 (row 5 is empty)
     */
    public static byte[] createWorkbook(boolean xls) throws IOException {
        try (Workbook wb = xls ? new HSSFWorkbook() : new XSSFWorkbook()) {
            CellStyle date_style = wb.createCellStyle();
            date_style.setDataFormat(wb.createDataFormat().getFormat("yyyy-mm-dd hh:mm"));

            Sheet s = wb.createSheet("Data");
            row(s, 0, "Id", "Name", "Price", "Paid", "Shipped", "Mixed", "Total");
            for (int i = 1; i <= 3; ++i) {
                Row r = s.createRow(i);
                r.createCell(0).setCellValue(i);
                r.createCell(1).setCellValue("item-" + i);
                r.createCell(2).setCellValue(1.25 * i);
                r.createCell(3).setCellValue(i % 2 == 0);
                Cell d = r.createCell(4);
                d.setCellValue(LocalDateTime.of(2026, 1, i, 10, 30));
                d.setCellStyle(date_style);
                Cell m = r.createCell(5);
                if (i == 1) {
                    m.setCellValue(1);
                } else if (i == 2) {
                    m.setCellValue("two");
                } else {
                    m.setCellValue(true);
                }
                r.createCell(6).setCellFormula("A" + (i + 1) + "+C" + (i + 1));
            }

            wb.createSheet("Empty");

            s = wb.createSheet("Single");
            row(s, 0, "Key", "Value");
            Row r = s.createRow(1);
            r.createCell(0).setCellValue("k");
            r.createCell(1).setCellValue(42);

            s = wb.createSheet("Hidden");
            row(s, 0, "H");
            row(s, 1, "h");
            wb.setSheetHidden(wb.getSheetIndex("Hidden"), true);

            s = wb.createSheet("Errors");
            row(s, 0, "A", "B");
            r = s.createRow(1);
            r.createCell(0).setCellValue(1);
            r.createCell(1).setCellFormula("1/0");

            s = wb.createSheet("Gaps");
            row(s, 0, "Title");
            row(s, 2, "X", "Y");
            row(s, 3, "a", "b");
            row(s, 5, "c", "d");

            wb.getCreationHelper().createFormulaEvaluator().evaluateAll();
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            wb.write(out);
            return out.toByteArray();
        }
    }

    private static void row(Sheet s, int n, String... values) {
        Row r = s.createRow(n);
        for (int i = 0; i < values.length; ++i) {
            r.createCell(i).setCellValue(values[i]);
        }
    }

    /**
     * Returns an .ods workbook with the same worksheets as {@link #createWorkbook(boolean)}, written as ODF XML as
     * LibreOffice writes it: the formula cells have their cached values, the "Hidden" table has a style that hides
     * it, the error cell is marked as LibreOffice marks it, and the rows end with repeated empty cells and rows
     */
    public static byte[] createOds() throws IOException {
        StringBuilder sb = new StringBuilder();
        sb.append("<table:table table:name=\"Data\"><table:table-column table:number-columns-repeated=\"7\"/>");
        sb.append("<table:table-row>").append(str("Id")).append(str("Name")).append(str("Price")).append(str("Paid"))
            .append(str("Shipped")).append(str("Mixed")).append(str("Total")).append("</table:table-row>");
        for (int i = 1; i <= 3; ++i) {
            sb.append("<table:table-row>").append(num(i)).append(str("item-" + i)).append(num(1.25 * i))
                .append(bool(i % 2 == 0))
                .append("<table:table-cell office:value-type=\"date\" office:date-value=\"2026-01-0" + i
                    + "T10:30:00\"><text:p>2026-01-0" + i + " 10:30</text:p></table:table-cell>")
                .append(i == 1 ? num(1) : i == 2 ? str("two") : bool(true))
                .append("<table:table-cell table:formula=\"of:=[.A" + (i + 1) + "]+[.C" + (i + 1) + "]\" "
                    + "office:value-type=\"float\" office:value=\"" + (i + 1.25 * i) + "\"><text:p>" + (i + 1.25 * i)
                    + "</text:p></table:table-cell>")
                .append("<table:table-cell table:number-columns-repeated=\"16377\"/>")
                .append("</table:table-row>");
        }
        sb.append("<table:table-row table:number-rows-repeated=\"1048572\"><table:table-cell "
            + "table:number-columns-repeated=\"16384\"/></table:table-row>");
        sb.append("</table:table>");
        sb.append("<table:table table:name=\"Empty\"><table:table-row><table:table-cell/></table:table-row>"
            + "</table:table>");
        sb.append("<table:table table:name=\"Single\"><table:table-row>").append(str("Key")).append(str("Value"))
            .append("</table:table-row><table:table-row>").append(str("k")).append(num(42))
            .append("</table:table-row></table:table>");
        sb.append("<table:table table:name=\"Hidden\" table:style-name=\"ta2\"><table:table-row>").append(str("H"))
            .append("</table:table-row><table:table-row>").append(str("h")).append("</table:table-row></table:table>");
        sb.append("<table:table table:name=\"Errors\"><table:table-row>").append(str("A")).append(str("B"))
            .append("</table:table-row><table:table-row>").append(num(1))
            .append("<table:table-cell table:formula=\"of:=1/0\" office:value-type=\"float\" office:value=\"0\" "
                + "calcext:value-type=\"error\"><text:p>#DIV/0!</text:p></table:table-cell>")
            .append("</table:table-row></table:table>");
        sb.append("<table:table table:name=\"Gaps\"><table:table-row>").append(str("Title"))
            .append("</table:table-row><table:table-row><table:table-cell/></table:table-row><table:table-row>")
            .append(str("X")).append(str("Y")).append("</table:table-row><table:table-row>").append(str("a"))
            .append(str("b")).append("</table:table-row><table:table-row/><table:table-row>").append(str("c"))
            .append(str("d")).append("</table:table-row></table:table>");
        return createOds(sb.toString(), 0);
    }

    private static String str(String s) {
        return "<table:table-cell office:value-type=\"string\"><text:p>" + s + "</text:p></table:table-cell>";
    }

    private static String num(double d) {
        String v = d == Math.rint(d) ? Long.toString((long)d) : Double.toString(d);
        return "<table:table-cell office:value-type=\"float\" office:value=\"" + v + "\"><text:p>" + v
            + "</text:p></table:table-cell>";
    }

    private static String bool(boolean b) {
        return "<table:table-cell office:value-type=\"boolean\" office:boolean-value=\"" + b + "\"><text:p>"
            + (b ? "TRUE" : "FALSE") + "</text:p></table:table-cell>";
    }

    /**
     * Returns an .ods workbook with the given tables
     *
     * @param tables the table elements of the spreadsheet body
     * @param padding the number of spaces in an XML comment added to content.xml, which compresses to a few bytes
     */
    public static byte[] createOds(String tables, int padding) throws IOException {
        StringBuilder content = new StringBuilder();
        content.append("<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
            + "<office:document-content xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\" "
            + "xmlns:style=\"urn:oasis:names:tc:opendocument:xmlns:style:1.0\" "
            + "xmlns:text=\"urn:oasis:names:tc:opendocument:xmlns:text:1.0\" "
            + "xmlns:table=\"urn:oasis:names:tc:opendocument:xmlns:table:1.0\" "
            + "xmlns:calcext=\"urn:org:documentfoundation:names:experimental:calc:xmlns:calcext:1.0\" "
            + "office:version=\"1.2\"><office:automatic-styles>"
            + "<style:style style:name=\"ta2\" style:family=\"table\">"
            + "<style:table-properties table:display=\"false\"/></style:style></office:automatic-styles>");
        if (padding > 0) {
            content.append("<!--");
            for (int i = 0; i < padding; ++i) {
                content.append(' ');
            }
            content.append("-->");
        }
        content.append("<office:body><office:spreadsheet>").append(tables)
            .append("</office:spreadsheet></office:body></office:document-content>");
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        try (ZipOutputStream zip = new ZipOutputStream(out)) {
            byte[] mime = OdsSource.MIME_TYPE.getBytes(StandardCharsets.US_ASCII);
            ZipEntry e = new ZipEntry("mimetype");
            e.setMethod(ZipEntry.STORED);
            e.setSize(mime.length);
            e.setCompressedSize(mime.length);
            CRC32 crc = new CRC32();
            crc.update(mime);
            e.setCrc(crc.getValue());
            zip.putNextEntry(e);
            zip.write(mime);
            zip.closeEntry();
            entry(zip, "content.xml", content.toString());
            entry(zip, "META-INF/manifest.xml", "<?xml version=\"1.0\" encoding=\"UTF-8\"?><manifest:manifest "
                + "xmlns:manifest=\"urn:oasis:names:tc:opendocument:xmlns:manifest:1.0\" manifest:version=\"1.2\">"
                + "<manifest:file-entry manifest:full-path=\"/\" manifest:version=\"1.2\" manifest:media-type=\""
                + OdsSource.MIME_TYPE + "\"/><manifest:file-entry manifest:full-path=\"content.xml\" "
                + "manifest:media-type=\"text/xml\"/></manifest:manifest>");
        }
        return out.toByteArray();
    }

    /**
     * Returns an .xlsx workbook with one worksheet "Sheet1" whose sheet data is given as XML
     *
     * @param sheet_data the content of the sheetData element
     */
    public static byte[] createXlsx(String sheet_data) throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        try (ZipOutputStream zip = new ZipOutputStream(out)) {
            entry(zip, "[Content_Types].xml", "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                + "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
                + "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
                + "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
                + "<Override PartName=\"/xl/workbook.xml\" ContentType=\"application/vnd.openxmlformats-"
                + "officedocument.spreadsheetml.sheet.main+xml\"/>"
                + "<Override PartName=\"/xl/worksheets/sheet1.xml\" ContentType=\"application/vnd.openxmlformats-"
                + "officedocument.spreadsheetml.worksheet+xml\"/></Types>");
            entry(zip, "_rels/.rels", "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                + "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
                + "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/"
                + "relationships/officeDocument\" Target=\"xl/workbook.xml\"/></Relationships>");
            entry(zip, "xl/workbook.xml", "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                + "<workbook xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\" "
                + "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\">"
                + "<sheets><sheet name=\"Sheet1\" sheetId=\"1\" r:id=\"rId1\"/></sheets></workbook>");
            entry(zip, "xl/_rels/workbook.xml.rels", "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                + "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
                + "<Relationship Id=\"rId1\" Type=\"http://schemas.openxmlformats.org/officeDocument/2006/"
                + "relationships/worksheet\" Target=\"worksheets/sheet1.xml\"/></Relationships>");
            entry(zip, "xl/worksheets/sheet1.xml", "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                + "<worksheet xmlns=\"http://schemas.openxmlformats.org/spreadsheetml/2006/main\"><sheetData>"
                + sheet_data + "</sheetData></worksheet>");
        }
        return out.toByteArray();
    }

    /** Returns a ZIP archive that is neither an .xlsx nor an .ods workbook */
    public static byte[] createOtherZip() throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        try (ZipOutputStream zip = new ZipOutputStream(out)) {
            entry(zip, "readme.txt", "not a workbook");
        }
        return out.toByteArray();
    }

    /**
     * Returns a ZIP archive with the given entries, in their order; an entry named {@code mimetype} is stored
     * uncompressed, as an .ods workbook has it
     *
     * @param entries the text of each entry by name
     */
    public static byte[] createZip(Map<String, Object> entries) throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        try (ZipOutputStream zip = new ZipOutputStream(out)) {
            for (Map.Entry<String, Object> e : entries.entrySet()) {
                if ("mimetype".equals(e.getKey())) {
                    byte[] b = e.getValue().toString().getBytes(StandardCharsets.US_ASCII);
                    ZipEntry ze = new ZipEntry("mimetype");
                    ze.setMethod(ZipEntry.STORED);
                    ze.setSize(b.length);
                    ze.setCompressedSize(b.length);
                    CRC32 crc = new CRC32();
                    crc.update(b);
                    ze.setCrc(crc.getValue());
                    zip.putNextEntry(ze);
                    zip.write(b);
                    zip.closeEntry();
                } else {
                    entry(zip, e.getKey(), e.getValue().toString());
                }
            }
        }
        return out.toByteArray();
    }

    /**
     * Returns an .xls workbook whose worksheet "Sheet1" has the header {@code A} and a data row with a formula that
     * refers to a cell of the external workbook {@code target}, and an embedded OLE package object whose file name
     * and command are {@code target}
     *
     * @param target the external workbook and the OLE object's file: a path or a URL
     */
    public static byte[] createXlsWithExternalLink(String target) throws IOException {
        try (HSSFWorkbook wb = new HSSFWorkbook(); HSSFWorkbook ext = new HSSFWorkbook()) {
            ext.createSheet("Ext").createRow(0).createCell(0).setCellValue(7);
            HSSFSheet s = wb.createSheet("Sheet1");
            s.createRow(0).createCell(0).setCellValue("A");
            wb.linkExternalWorkbook(target, ext);
            s.createRow(1).createCell(0).setCellFormula("[" + target + "]Ext!A1");
            int ole = wb.addOlePackage(target.getBytes(StandardCharsets.UTF_8), target, target, target);
            int pic = wb.addPicture(new byte[] {(byte)0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'},
                Workbook.PICTURE_TYPE_PNG);
            HSSFPatriarch p = s.createDrawingPatriarch();
            p.createObjectData(new HSSFClientAnchor(0, 0, 0, 0, (short)2, 2, (short)4, 4), ole, pic);
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            wb.write(out);
            return out.toByteArray();
        }
    }

    /**
     * Returns a copy of an .xlsx or .ods archive with tiny extra entries ({@code extra/1.txt}, ...) added, so that it
     * has the given number of entries; an .xlsx workbook's content types get a default for {@code .txt} parts
     *
     * @param data the archive
     * @param entries the number of entries of the copy
     */
    public static byte[] withEntries(byte[] data, int entries) throws IOException {
        java.util.LinkedHashMap<String, byte[]> parts = new java.util.LinkedHashMap<String, byte[]>();
        // read from the central directory, as an archive written with data descriptors has no sizes in its local
        // headers
        try (org.apache.commons.compress.archivers.zip.ZipFile in = org.apache.commons.compress.archivers.zip.ZipFile
                .builder()
                .setSeekableByteChannel(new org.apache.commons.compress.utils.SeekableInMemoryByteChannel(data))
                .get()) {
            for (org.apache.commons.compress.archivers.zip.ZipArchiveEntry e
                    : java.util.Collections.list(in.getEntriesInPhysicalOrder())) {
                try (java.io.InputStream is = in.getInputStream(e)) {
                    parts.put(e.getName(), is.readAllBytes());
                }
            }
        }
        byte[] ct = parts.get("[Content_Types].xml");
        if (ct != null) {
            String s = new String(ct, StandardCharsets.UTF_8);
            s = s.replaceFirst("(<Types[^>]*>)", "$1<Default Extension=\"txt\" ContentType=\"text/plain\"/>");
            parts.put("[Content_Types].xml", s.getBytes(StandardCharsets.UTF_8));
        }
        for (int i = 1; parts.size() < entries; ++i) {
            parts.put("extra/" + i + ".txt", new byte[] {'x'});
        }
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        try (ZipOutputStream zip = new ZipOutputStream(out)) {
            for (Map.Entry<String, byte[]> e : parts.entrySet()) {
                ZipEntry ze = new ZipEntry(e.getKey());
                if ("mimetype".equals(e.getKey())) {
                    ze.setMethod(ZipEntry.STORED);
                    ze.setSize(e.getValue().length);
                    ze.setCompressedSize(e.getValue().length);
                    CRC32 crc = new CRC32();
                    crc.update(e.getValue());
                    ze.setCrc(crc.getValue());
                }
                zip.putNextEntry(ze);
                zip.write(e.getValue());
                zip.closeEntry();
            }
        }
        return out.toByteArray();
    }

    private static void entry(ZipOutputStream zip, String name, String text) throws IOException {
        zip.putNextEntry(new ZipEntry(name));
        zip.write(text.getBytes(StandardCharsets.UTF_8));
        zip.closeEntry();
    }

    /**
     * Returns the display format code of a cell of an .xlsx or .xls workbook, as POI reads it, or null if there is no
     * such cell
     *
     * @param data the workbook
     * @param sheet the worksheet name
     * @param row the 0-based row
     * @param col the 0-based column
     */
    public static String readCellFormat(byte[] data, String sheet, int row, int col) throws IOException {
        try (Workbook wb = WorkbookFactory.create(new ByteArrayInputStream(data))) {
            Sheet s = wb.getSheet(sheet);
            Row r = s == null ? null : s.getRow(row);
            Cell c = r == null ? null : r.getCell(col);
            return c == null ? null : c.getCellStyle().getDataFormatString();
        }
    }

    /**
     * Describes the data style of a cell of the first table of an .ods spreadsheet written by the provider: the
     * value type of the cell, then the elements of its data style in order, each as its local name with its
     * {@code number:style} or text in parentheses, such as {@code date:day(long),text(.),month(long)}; the value type
     * alone if the cell has no data style, or null if there is no such cell
     *
     * The rows and cells are counted as written, without repetition, which the provider does not write.
     *
     * @param data the spreadsheet
     * @param row the 0-based row
     * @param col the 0-based column
     */
    public static String odsCellFormat(byte[] data, int row, int col) throws Exception {
        java.util.Map<String, byte[]> parts = new java.util.HashMap<String, byte[]>();
        try (java.util.zip.ZipInputStream zip = new java.util.zip.ZipInputStream(new ByteArrayInputStream(data))) {
            for (ZipEntry e = zip.getNextEntry(); e != null; e = zip.getNextEntry()) {
                parts.put(e.getName(), zip.readAllBytes());
            }
        }
        javax.xml.parsers.DocumentBuilderFactory f = javax.xml.parsers.DocumentBuilderFactory.newInstance();
        f.setNamespaceAware(true);
        f.setFeature("http://apache.org/xml/features/disallow-doctype-decl", true);
        org.w3c.dom.Document content = f.newDocumentBuilder().parse(new ByteArrayInputStream(parts.get("content.xml")));
        org.w3c.dom.Document styles = f.newDocumentBuilder().parse(new ByteArrayInputStream(parts.get("styles.xml")));
        String table = OdsSource.NS_TABLE;
        org.w3c.dom.Element t = (org.w3c.dom.Element)content.getElementsByTagNameNS(table, "table").item(0);
        org.w3c.dom.NodeList rows = t.getElementsByTagNameNS(table, "table-row");
        if (row >= rows.getLength()) {
            return null;
        }
        org.w3c.dom.NodeList cells = ((org.w3c.dom.Element)rows.item(row)).getElementsByTagNameNS(table,
            "table-cell");
        if (col >= cells.getLength()) {
            return null;
        }
        org.w3c.dom.Element cell = (org.w3c.dom.Element)cells.item(col);
        String type = cell.getAttributeNS(OdsSource.NS_OFFICE, "value-type");
        String style = cell.getAttributeNS(table, "style-name");
        if (style.isEmpty()) {
            return type;
        }
        // the cell style, a common style in styles.xml or an automatic one in content.xml, and its data style
        String data_style = null;
        for (org.w3c.dom.Document d : new org.w3c.dom.Document[] {styles, content}) {
            org.w3c.dom.NodeList l = d.getElementsByTagNameNS(OdsSource.NS_STYLE, "style");
            for (int i = 0; i < l.getLength(); ++i) {
                org.w3c.dom.Element e = (org.w3c.dom.Element)l.item(i);
                if (style.equals(e.getAttributeNS(OdsSource.NS_STYLE, "name"))) {
                    data_style = e.getAttributeNS(OdsSource.NS_STYLE, "data-style-name");
                }
            }
        }
        StringBuilder sb = new StringBuilder(type);
        String ns_number = "urn:oasis:names:tc:opendocument:xmlns:datastyle:1.0";
        for (org.w3c.dom.Document d : new org.w3c.dom.Document[] {styles, content}) {
            org.w3c.dom.NodeList l = d.getElementsByTagNameNS(ns_number, "*");
            for (int i = 0; i < l.getLength(); ++i) {
                org.w3c.dom.Element e = (org.w3c.dom.Element)l.item(i);
                if (data_style == null || !data_style.equals(e.getAttributeNS(OdsSource.NS_STYLE, "name"))) {
                    continue;
                }
                sb.append(':').append(e.getLocalName());
                String sep = "=";
                for (org.w3c.dom.Node n = e.getFirstChild(); n != null; n = n.getNextSibling()) {
                    if (!(n instanceof org.w3c.dom.Element)) {
                        continue;
                    }
                    org.w3c.dom.Element p = (org.w3c.dom.Element)n;
                    String ln = p.getLocalName();
                    String detail = "text".equals(ln) ? p.getTextContent() : p.getAttributeNS(ns_number, "style");
                    if ("number".equals(ln)) {
                        detail = p.getAttributeNS(ns_number, "decimal-places")
                            + ("true".equals(p.getAttributeNS(ns_number, "grouping")) ? "g" : "");
                    }
                    sb.append(sep).append(ln).append('(').append(detail).append(')');
                    sep = ",";
                }
            }
        }
        return sb.toString();
    }

    /**
     * Reads a cell of a workbook written by the provider with Apache POI's user model, as it would show it
     *
     * @param data the .xlsx or .xls workbook
     * @param sheet the worksheet name
     * @param row the 0-based row
     * @param col the 0-based column
     * @return the cell's text as POI formats it, or null if there is no such cell
     */
    public static String readCell(byte[] data, String sheet, int row, int col) throws IOException {
        try (Workbook wb = WorkbookFactory.create(new ByteArrayInputStream(data))) {
            Sheet s = wb.getSheet(sheet);
            Row r = s == null ? null : s.getRow(row);
            Cell c = r == null ? null : r.getCell(col);
            return c == null ? null : new DataFormatter().formatCellValue(c);
        }
    }
}

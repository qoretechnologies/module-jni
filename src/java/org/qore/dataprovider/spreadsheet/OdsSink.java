/*  OdsSink.java Copyright 2026 Qore Technologies, s.r.o.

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

import java.io.FilterOutputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.time.LocalDateTime;
import java.util.zip.CRC32;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

import javax.xml.stream.XMLStreamException;
import javax.xml.stream.XMLStreamWriter;

/**
 * Writes an OpenDocument Spreadsheet (.ods) workbook to memory as a stream
 *
 * The workbook's {@code content.xml} is written with the JDK's StAX writer directly into the compressed archive as
 * the rows are written, so only the compressed workbook is held in memory, and it counts against {@code max_size};
 * no third-party library is used.  The archive holds {@code mimetype} (first and uncompressed, as ODF requires),
 * {@code content.xml}, {@code styles.xml}, {@code meta.xml} and {@code META-INF/manifest.xml}.
 */
final class OdsSink extends SheetSink {
    private static final String NS_NUMBER = "urn:oasis:names:tc:opendocument:xmlns:datastyle:1.0";
    private static final String NS_FO = "urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0";
    private static final String NS_META = "urn:oasis:names:tc:opendocument:xmlns:meta:1.0";
    private static final String NS_MANIFEST = "urn:oasis:names:tc:opendocument:xmlns:manifest:1.0";
    private static final String ODF_VERSION = "1.2";
    // the style of date cells and its date format
    private static final String DATE_CELL_STYLE = "ce1";
    private static final String DATE_DATA_STYLE = "N1";

    private final BoundedOutputStream out;
    private final ZipOutputStream zip;
    private XMLStreamWriter xw;
    private boolean in_table;
    // the rows written to the current table
    private long table_rows;

    OdsSink(SpreadsheetLimits limits) throws IOException, XMLStreamException {
        super(limits);
        out = new BoundedOutputStream(limits.max_size, "OpenDocument spreadsheet written");
        zip = new ZipOutputStream(out);
        boolean ok = false;
        try {
            // the MIME type: the first entry, uncompressed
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

            zip.putNextEntry(new ZipEntry("content.xml"));
            xw = Xml.writer(new NonClosingStream(zip));
            xw.writeStartDocument("UTF-8", "1.0");
            xw.setPrefix("office", OdsSource.NS_OFFICE);
            xw.setPrefix("table", OdsSource.NS_TABLE);
            xw.setPrefix("text", OdsSource.NS_TEXT);
            xw.setPrefix("style", OdsSource.NS_STYLE);
            xw.setPrefix("number", NS_NUMBER);
            xw.setPrefix("fo", NS_FO);
            xw.writeStartElement(OdsSource.NS_OFFICE, "document-content");
            xw.writeNamespace("office", OdsSource.NS_OFFICE);
            xw.writeNamespace("table", OdsSource.NS_TABLE);
            xw.writeNamespace("text", OdsSource.NS_TEXT);
            xw.writeNamespace("style", OdsSource.NS_STYLE);
            xw.writeNamespace("number", NS_NUMBER);
            xw.writeNamespace("fo", NS_FO);
            xw.writeAttribute(OdsSource.NS_OFFICE, "version", ODF_VERSION);

            // the date format and the style of date cells
            xw.writeStartElement(OdsSource.NS_OFFICE, "automatic-styles");
            xw.writeStartElement(NS_NUMBER, "date-style");
            xw.writeAttribute(OdsSource.NS_STYLE, "name", DATE_DATA_STYLE);
            dateField("year", null);
            dateField(null, "-");
            dateField("month", null);
            dateField(null, "-");
            dateField("day", null);
            dateField(null, " ");
            dateField("hours", null);
            dateField(null, ":");
            dateField("minutes", null);
            dateField(null, ":");
            dateField("seconds", null);
            xw.writeEndElement();
            xw.writeStartElement(OdsSource.NS_STYLE, "style");
            xw.writeAttribute(OdsSource.NS_STYLE, "name", DATE_CELL_STYLE);
            xw.writeAttribute(OdsSource.NS_STYLE, "family", "table-cell");
            xw.writeAttribute(OdsSource.NS_STYLE, "data-style-name", DATE_DATA_STYLE);
            xw.writeEndElement();
            xw.writeEndElement();

            xw.writeStartElement(OdsSource.NS_OFFICE, "body");
            xw.writeStartElement(OdsSource.NS_OFFICE, "spreadsheet");
            ok = true;
        } finally {
            if (!ok) {
                close();
            }
        }
    }

    // writes a field (a number element) or a literal (a text element) of the date format
    private void dateField(String field, String text) throws XMLStreamException {
        if (field != null) {
            xw.writeEmptyElement(NS_NUMBER, field);
            xw.writeAttribute(NS_NUMBER, "style", "long");
        } else {
            xw.writeStartElement(NS_NUMBER, "text");
            xw.writeCharacters(text);
            xw.writeEndElement();
        }
    }

    @Override
    long maxRows() {
        return SpreadsheetLimits.EXCEL_MAX_ROWS;
    }

    @Override
    int maxColumns() {
        return SpreadsheetLimits.EXCEL_MAX_COLUMNS;
    }

    @Override
    void startSheet(String name, int columns) throws XMLStreamException {
        endTable();
        xw.writeStartElement(OdsSource.NS_TABLE, "table");
        xw.writeAttribute(OdsSource.NS_TABLE, "name", Xml.xmlText(name));
        // ODF requires a table to declare its columns before its rows
        xw.writeEmptyElement(OdsSource.NS_TABLE, "table-column");
        if (columns > 1) {
            xw.writeAttribute(OdsSource.NS_TABLE, "number-columns-repeated", Integer.toString(columns));
        }
        in_table = true;
        table_rows = 0;
    }

    // ends the current table, if any; ODF requires a table to have a row
    private void endTable() throws XMLStreamException {
        if (!in_table) {
            return;
        }
        if (table_rows == 0) {
            xw.writeStartElement(OdsSource.NS_TABLE, "table-row");
            xw.writeEmptyElement(OdsSource.NS_TABLE, "table-cell");
            xw.writeEndElement();
        }
        xw.writeEndElement();
        in_table = false;
    }

    @Override
    void writeRow(Object[] values) throws XMLStreamException {
        ++table_rows;
        xw.writeStartElement(OdsSource.NS_TABLE, "table-row");
        // trailing empty cells are not written
        int end = values.length;
        while (end > 0 && values[end - 1] == null) {
            --end;
        }
        for (int i = 0; i < end; ++i) {
            Object v = values[i];
            if (v == null) {
                xw.writeEmptyElement(OdsSource.NS_TABLE, "table-cell");
                continue;
            }
            xw.writeStartElement(OdsSource.NS_TABLE, "table-cell");
            String text;
            if (v instanceof String) {
                xw.writeAttribute(OdsSource.NS_OFFICE, "value-type", "string");
                writeText(Xml.xmlText((String)v));
                xw.writeEndElement();
                continue;
            } else if (v instanceof Long) {
                xw.writeAttribute(OdsSource.NS_OFFICE, "value-type", "float");
                text = v.toString();
                xw.writeAttribute(OdsSource.NS_OFFICE, "value", text);
            } else if (v instanceof Double) {
                xw.writeAttribute(OdsSource.NS_OFFICE, "value-type", "float");
                text = SpreadsheetReader.toText(v);
                xw.writeAttribute(OdsSource.NS_OFFICE, "value", text);
            } else if (v instanceof Boolean) {
                boolean b = (Boolean)v;
                xw.writeAttribute(OdsSource.NS_OFFICE, "value-type", "boolean");
                xw.writeAttribute(OdsSource.NS_OFFICE, "boolean-value", b ? "true" : "false");
                text = b ? "TRUE" : "FALSE";
            } else {
                LocalDateTime d = (LocalDateTime)v;
                xw.writeAttribute(OdsSource.NS_TABLE, "style-name", DATE_CELL_STYLE);
                xw.writeAttribute(OdsSource.NS_OFFICE, "value-type", "date");
                xw.writeAttribute(OdsSource.NS_OFFICE, "date-value", isoDateTime(d));
                text = dateText(d);
            }
            xw.writeStartElement(OdsSource.NS_TEXT, "p");
            xw.writeCharacters(text);
            xw.writeEndElement();
            xw.writeEndElement();
        }
        xw.writeEndElement();
    }

    /**
     * Writes the text of a string cell: one paragraph per line, with runs of spaces and tabs as ODF elements, as
     * whitespace in the text of a paragraph is collapsed when it is read
     */
    private void writeText(String s) throws XMLStreamException {
        String[] lines = s.split("\r\n|\r|\n", -1);
        for (String line : lines) {
            xw.writeStartElement(OdsSource.NS_TEXT, "p");
            StringBuilder run = new StringBuilder();
            int i = 0;
            int len = line.length();
            while (i < len) {
                char c = line.charAt(i);
                if (c == ' ') {
                    int j = i;
                    while (j < len && line.charAt(j) == ' ') {
                        ++j;
                    }
                    int n = j - i;
                    // a single space between other characters stays a space
                    if (n == 1 && i > 0 && j < len) {
                        run.append(' ');
                    } else {
                        flush(run);
                        xw.writeEmptyElement(OdsSource.NS_TEXT, "s");
                        if (n > 1) {
                            xw.writeAttribute(OdsSource.NS_TEXT, "c", Integer.toString(n));
                        }
                    }
                    i = j;
                } else if (c == '\t') {
                    flush(run);
                    xw.writeEmptyElement(OdsSource.NS_TEXT, "tab");
                    ++i;
                } else {
                    run.append(c);
                    ++i;
                }
            }
            flush(run);
            xw.writeEndElement();
        }
    }

    private void flush(StringBuilder run) throws XMLStreamException {
        if (run.length() > 0) {
            xw.writeCharacters(run.toString());
            run.setLength(0);
        }
    }

    @Override
    byte[] finish() throws IOException, XMLStreamException {
        endTable();
        // spreadsheet, body, document-content
        xw.writeEndElement();
        xw.writeEndElement();
        xw.writeEndElement();
        xw.writeEndDocument();
        xw.flush();
        xw.close();
        xw = null;
        zip.closeEntry();

        writeSmallPart("styles.xml", "office", OdsSource.NS_OFFICE, "document-styles", null);
        writeSmallPart("meta.xml", "office", OdsSource.NS_OFFICE, "document-meta", NS_META);
        writeManifest();
        zip.finish();
        zip.close();
        return out.toByteArray();
    }

    // writes a part with an empty root element
    private void writeSmallPart(String name, String prefix, String ns, String root, String meta_ns)
            throws IOException, XMLStreamException {
        zip.putNextEntry(new ZipEntry(name));
        XMLStreamWriter w = Xml.writer(new NonClosingStream(zip));
        w.writeStartDocument("UTF-8", "1.0");
        w.setPrefix(prefix, ns);
        w.writeStartElement(ns, root);
        w.writeNamespace(prefix, ns);
        w.writeAttribute(ns, "version", ODF_VERSION);
        if (meta_ns != null) {
            w.setPrefix("meta", meta_ns);
            w.writeNamespace("meta", meta_ns);
            w.writeStartElement(ns, "meta");
            w.writeStartElement(meta_ns, "generator");
            w.writeCharacters("Qore SpreadsheetDataProvider");
            w.writeEndElement();
            w.writeEndElement();
        }
        w.writeEndElement();
        w.writeEndDocument();
        w.flush();
        w.close();
        zip.closeEntry();
    }

    private void writeManifest() throws IOException, XMLStreamException {
        zip.putNextEntry(new ZipEntry("META-INF/manifest.xml"));
        XMLStreamWriter w = Xml.writer(new NonClosingStream(zip));
        w.writeStartDocument("UTF-8", "1.0");
        w.setPrefix("manifest", NS_MANIFEST);
        w.writeStartElement(NS_MANIFEST, "manifest");
        w.writeNamespace("manifest", NS_MANIFEST);
        w.writeAttribute(NS_MANIFEST, "version", ODF_VERSION);
        manifestEntry(w, "/", OdsSource.MIME_TYPE, true);
        manifestEntry(w, "content.xml", "text/xml", false);
        manifestEntry(w, "styles.xml", "text/xml", false);
        manifestEntry(w, "meta.xml", "text/xml", false);
        w.writeEndElement();
        w.writeEndDocument();
        w.flush();
        w.close();
        zip.closeEntry();
    }

    private static void manifestEntry(XMLStreamWriter w, String path, String type, boolean version)
            throws XMLStreamException {
        w.writeEmptyElement(NS_MANIFEST, "file-entry");
        w.writeAttribute(NS_MANIFEST, "full-path", path);
        if (version) {
            w.writeAttribute(NS_MANIFEST, "version", ODF_VERSION);
        }
        w.writeAttribute(NS_MANIFEST, "media-type", type);
    }

    @Override
    public void close() {
        if (xw != null) {
            try {
                xw.close();
            } catch (XMLStreamException e) {
                // nothing to release
            }
            xw = null;
        }
        try {
            zip.close();
        } catch (IOException | RuntimeException e) {
            // the archive is in memory; an unfinished one is discarded
        }
    }

    // a stream that the XML writer of a part cannot close, so the archive stays open
    private static final class NonClosingStream extends FilterOutputStream {
        NonClosingStream(OutputStream out) {
            super(out);
        }

        @Override
        public void write(byte[] b, int off, int len) throws IOException {
            out.write(b, off, len);
        }

        @Override
        public void close() throws IOException {
            flush();
        }
    }
}

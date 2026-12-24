/*  OdsSheetReader.java Copyright 2026 Qore Technologies, s.r.o.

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

package org.qore.dataprovider.ods;

import javax.xml.stream.XMLInputFactory;
import javax.xml.stream.XMLStreamConstants;
import javax.xml.stream.XMLStreamException;
import javax.xml.stream.XMLStreamReader;

import java.io.Closeable;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.time.ZoneId;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashSet;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

import org.qore.jni.Hash;

/**
 * Streams the rows of a table (worksheet) of an ODF spreadsheet.
 *
 * The document's content.xml is pulled with StAX: a pass over a table yields its rows one row element at a time, so
 * the memory used does not depend on the number of rows.  A row element repeated with table:number-rows-repeated
 * and a cell repeated with table:number-columns-repeated are kept as one row run and one cell run, so the runs of
 * empty rows and columns that spreadsheet applications write to the end of a sheet are not expanded.
 *
 * The tables, rows, cells, and cell values have the semantics of the ODFDOM document model that the record reader
 * used before it streamed (see OdsCell).
 *
 * The document is read from a file; an input stream is first copied to a temporary file, which the platform deletes
 * when it is opened or, where open files cannot be deleted, when the reader is closed.
 */
final class OdsSheetReader implements Closeable {
    static final String NS_OFFICE = "urn:oasis:names:tc:opendocument:xmlns:office:1.0";
    static final String NS_TABLE = "urn:oasis:names:tc:opendocument:xmlns:table:1.0";
    static final String NS_TEXT = "urn:oasis:names:tc:opendocument:xmlns:text:1.0";
    static final String NS_MANIFEST = "urn:oasis:names:tc:opendocument:xmlns:manifest:1.0";
    static final String NS_STYLE = "urn:oasis:names:tc:opendocument:xmlns:style:1.0";
    // LibreOffice's extension namespace, whose value-type attribute marks error cells
    static final String NS_CALCEXT = "urn:org:documentfoundation:names:experimental:calc:xmlns:calcext:1.0";

    private static final String CONTENT = "content.xml";
    private static final String TEMP_PREFIX = "qore-ods-";

    // the document; null once closed
    private ZipFile zip;
    private final XMLInputFactory factory = newXMLInputFactory();
    // the 0-based position of the selected table among the tables of the spreadsheet
    private int table_index = -1;
    // the number of columns of the selected table, as OdfTable.getColumnCount() gives it
    private int column_count = 0;
    // the name of the selected table
    private String table_name = null;

    private OdsSheetReader(ZipFile zip) {
        this.zip = zip;
    }

    /**
     * Opens the given table of a spreadsheet in an input stream; the stream is read to its end
     *
     * @param in the document data
     * @param sheet_name the table name or 0-based index as a string; null or empty for the first table
     */
    static OdsSheetReader open(InputStream in, String sheet_name) throws IOException, XMLStreamException {
        return open(openZip(in), sheet_name);
    }

    /**
     * Opens the given table of a spreadsheet file
     *
     * @param file the document file
     * @param sheet_name the table name or 0-based index as a string; null or empty for the first table
     */
    static OdsSheetReader open(File file, String sheet_name) throws IOException, XMLStreamException {
        return open(new ZipFile(file), sheet_name);
    }

    private static OdsSheetReader open(ZipFile zip, String sheet_name) throws IOException, XMLStreamException {
        OdsSheetReader rv = new OdsSheetReader(zip);
        try {
            rv.checkMediaType();
            rv.selectTable(sheet_name);
            return rv;
        } catch (Throwable t) {
            try {
                rv.close();
            } catch (Throwable t1) {
                t.addSuppressed(t1);
            }
            throw t;
        }
    }

    /**
     * Returns the names of the tables of a spreadsheet in an input stream; the stream is read to its end
     */
    static ArrayList<String> getSheetNames(InputStream in) throws IOException, XMLStreamException {
        try (OdsSheetReader reader = new OdsSheetReader(openZip(in))) {
            reader.checkMediaType();
            return reader.getTableNames();
        }
    }

    /**
     * Returns the names of the tables of a spreadsheet file
     */
    static ArrayList<String> getSheetNames(File file) throws IOException, XMLStreamException {
        try (OdsSheetReader reader = new OdsSheetReader(new ZipFile(file))) {
            reader.checkMediaType();
            return reader.getTableNames();
        }
    }

    /**
     * Returns the tables of a spreadsheet file in document order: a hash for each with its name, its 0-based index,
     * and whether it is hidden: its table style does not display it (table:display="false"), as the profile reads it
     */
    static ArrayList<Hash> getWorksheetInfo(File file) throws IOException, XMLStreamException {
        try (OdsSheetReader reader = new OdsSheetReader(new ZipFile(file))) {
            reader.checkMediaType();
            return reader.getTableInfo();
        }
    }

    /**
     * Copies an input stream to a temporary file and opens it; the file is deleted when it is opened or, on
     * platforms where open files cannot be deleted, when it is closed
     */
    private static ZipFile openZip(InputStream in) throws IOException {
        Path tmp = Files.createTempFile(TEMP_PREFIX, ".ods");
        try {
            try (OutputStream out = Files.newOutputStream(tmp)) {
                in.transferTo(out);
            }
            return new ZipFile(tmp.toFile(), ZipFile.OPEN_READ | ZipFile.OPEN_DELETE);
        } catch (Throwable t) {
            try {
                Files.deleteIfExists(tmp);
            } catch (Throwable t1) {
                t.addSuppressed(t1);
            }
            throw t;
        }
    }

    private static XMLInputFactory newXMLInputFactory() {
        XMLInputFactory factory = XMLInputFactory.newInstance();
        factory.setProperty(XMLInputFactory.IS_NAMESPACE_AWARE, true);
        factory.setProperty(XMLInputFactory.IS_VALIDATING, false);
        factory.setProperty(XMLInputFactory.SUPPORT_DTD, false);
        factory.setProperty(XMLInputFactory.IS_SUPPORTING_EXTERNAL_ENTITIES, false);
        // the JDK (since release 24) allows 100,000 characters from entities in a document, and counts character
        // entities such as "&amp;" as well; no DTD is read, so there are no entities that expand
        for (String limit : new String[] {"jdk.xml.maxGeneralEntitySizeLimit", "jdk.xml.totalEntitySizeLimit",
                "jdk.xml.entityExpansionLimit"}) {
            if (factory.isPropertySupported(limit)) {
                factory.setProperty(limit, "0");
            }
        }
        return factory;
    }

    /**
     * Returns the number of columns of the selected table, as OdfTable.getColumnCount() gives it
     */
    int getColumnCount() {
        return column_count;
    }

    /**
     * Returns the name of the selected table
     */
    String getTableName() {
        return table_name;
    }

    /**
     * Ensures that the document is a spreadsheet, as loading it as an OdfSpreadsheetDocument does: its media type is
     * that of the "mimetype" file, or that of the root document in the manifest if there is no such file
     */
    private void checkMediaType() throws IOException, XMLStreamException {
        String media_type = null;
        ZipEntry entry = zip.getEntry("mimetype");
        if (entry != null) {
            try (InputStream in = zip.getInputStream(entry)) {
                media_type = new String(in.readAllBytes(), StandardCharsets.UTF_8);
            }
        }
        if (media_type == null || media_type.isEmpty()) {
            media_type = getManifestMediaType();
        }
        if (!"application/vnd.oasis.opendocument.spreadsheet".equals(media_type)
                && !"application/vnd.oasis.opendocument.spreadsheet-template".equals(media_type)) {
            throw new IllegalArgumentException(String.format("the document is not an ODF spreadsheet; its media "
                + "type is %s", media_type == null ? "unknown" : "\"" + media_type + "\""));
        }
    }

    private String getManifestMediaType() throws IOException, XMLStreamException {
        ZipEntry entry = zip.getEntry("META-INF/manifest.xml");
        if (entry == null) {
            return null;
        }
        try (InputStream in = zip.getInputStream(entry)) {
            XMLStreamReader xr = factory.createXMLStreamReader(in);
            try {
                while (xr.hasNext()) {
                    if (xr.next() == XMLStreamConstants.START_ELEMENT && NS_MANIFEST.equals(xr.getNamespaceURI())
                            && "file-entry".equals(xr.getLocalName())
                            && "/".equals(xr.getAttributeValue(NS_MANIFEST, "full-path"))) {
                        return xr.getAttributeValue(NS_MANIFEST, "media-type");
                    }
                }
                return null;
            } finally {
                xr.close();
            }
        }
    }

    /**
     * Selects the table as OdfDocument.getTableByName() and getTableList() do: by name, else by 0-based index
     */
    private void selectTable(String sheet_name) throws IOException, XMLStreamException {
        int wanted_index = -1;
        boolean first = sheet_name == null || sheet_name.isEmpty();
        if (!first) {
            try {
                wanted_index = Integer.parseInt(sheet_name);
            } catch (NumberFormatException e) {
                // ignore
            }
        }
        // the table at the wanted index and its column count, used if no table has the name
        int index_match = -1;
        int index_match_columns = 0;
        String index_match_name = null;
        int count = 0;
        try (Content content = openContent()) {
            if (content.xr != null) {
                while (content.nextTable()) {
                    XMLStreamReader xr = content.xr;
                    int idx = count++;
                    String name = xr.getAttributeValue(NS_TABLE, "name");
                    if (first || sheet_name.equals(name)) {
                        table_index = idx;
                        table_name = name;
                        column_count = countColumns(xr);
                        return;
                    }
                    if (idx == wanted_index) {
                        index_match = idx;
                        index_match_name = name;
                        index_match_columns = countColumns(xr);
                    } else {
                        skipElement(xr);
                    }
                }
            }
        }
        if (count == 0) {
            throw new RuntimeException("the spreadsheet has no worksheets");
        }
        if (index_match == -1) {
            throw new RuntimeException(String.format("sheet %s is unknown", sheet_name));
        }
        table_index = index_match;
        table_name = index_match_name;
        column_count = index_match_columns;
    }

    private ArrayList<String> getTableNames() throws IOException, XMLStreamException {
        ArrayList<String> rv = new ArrayList<String>();
        try (Content content = openContent()) {
            if (content.xr != null) {
                while (content.nextTable()) {
                    rv.add(content.xr.getAttributeValue(NS_TABLE, "name"));
                    skipElement(content.xr);
                }
            }
        }
        return rv;
    }

    private ArrayList<Hash> getTableInfo() throws IOException, XMLStreamException {
        ArrayList<Hash> rv = new ArrayList<Hash>();
        try (Content content = openContent(true)) {
            if (content.xr != null) {
                while (content.nextTable()) {
                    String style = content.xr.getAttributeValue(NS_TABLE, "style-name");
                    Hash h = new Hash();
                    h.put("name", content.xr.getAttributeValue(NS_TABLE, "name"));
                    h.put("index", rv.size());
                    h.put("hidden", style != null && content.hidden_table_styles.contains(style));
                    rv.add(h);
                    skipElement(content.xr);
                }
            }
        }
        return rv;
    }

    /**
     * Counts the columns of a table as OdfTable.getColumnCount() does, reading the table to its end tag: the column
     * elements before and in the first row that is a child of the table, at any depth
     *
     * @param xr the reader, at the start of the table element
     */
    private static int countColumns(XMLStreamReader xr) throws XMLStreamException {
        int rv = 0;
        int depth = 0;
        while (true) {
            int ev = xr.next();
            if (ev == XMLStreamConstants.START_ELEMENT) {
                ++depth;
                if (NS_TABLE.equals(xr.getNamespaceURI()) && "table-column".equals(xr.getLocalName())) {
                    String repeated = xr.getAttributeValue(NS_TABLE, "number-columns-repeated");
                    rv += (repeated != null && !repeated.isEmpty()) ? Integer.parseInt(repeated) : 1;
                }
            } else if (ev == XMLStreamConstants.END_ELEMENT) {
                if (depth == 0) {
                    // the end of the table
                    return rv;
                }
                if (--depth == 0 && NS_TABLE.equals(xr.getNamespaceURI())
                        && "table-row".equals(xr.getLocalName())) {
                    // the end of the first row that is a child of the table
                    skipElement(xr);
                    return rv;
                }
            }
        }
    }

    /**
     * Skips the current element, which has just been started, up to and including its end tag
     */
    static void skipElement(XMLStreamReader xr) throws XMLStreamException {
        int depth = 1;
        while (depth > 0) {
            int ev = xr.next();
            if (ev == XMLStreamConstants.START_ELEMENT) {
                ++depth;
            } else if (ev == XMLStreamConstants.END_ELEMENT) {
                --depth;
            }
        }
    }

    private Content openContent() throws IOException, XMLStreamException {
        return openContent(false);
    }

    /**
     * Opens a pass over content.xml
     *
     * @param table_styles true to read the names of the automatic styles that hide a table
     */
    private Content openContent(boolean table_styles) throws IOException, XMLStreamException {
        if (zip == null) {
            throw new IOException("the spreadsheet is closed");
        }
        ZipEntry entry = zip.getEntry(CONTENT);
        if (entry == null) {
            throw new IOException("the spreadsheet has no content.xml");
        }
        return new Content(zip.getInputStream(entry), table_styles);
    }

    /**
     * Starts a new pass over the rows of the selected table; the caller must close it
     */
    RowPass openRows() throws IOException {
        try {
            Content content = openContent();
            try {
                int idx = 0;
                while (content.xr != null && content.nextTable()) {
                    if (idx++ == table_index) {
                        return new RowPass(content);
                    }
                    skipElement(content.xr);
                }
                throw new IOException("the spreadsheet's table has disappeared");
            } catch (Throwable t) {
                try {
                    content.close();
                } catch (Throwable t1) {
                    t.addSuppressed(t1);
                }
                throw t;
            }
        } catch (XMLStreamException e) {
            throw new IOException("invalid spreadsheet XML: " + e.getMessage(), e);
        }
    }

    @Override
    public void close() throws IOException {
        if (zip != null) {
            ZipFile z = zip;
            zip = null;
            z.close();
        }
    }

    /**
     * A pass over content.xml, positioned at the content of the spreadsheet (the first child element of office:body)
     */
    private final class Content implements Closeable {
        private InputStream in;
        // null if the document has no spreadsheet content
        XMLStreamReader xr;
        // the names of the automatic styles that hide a table, if requested, otherwise null
        final HashSet<String> hidden_table_styles;

        /**
         * Opens a pass over content.xml
         *
         * @param in the content
         * @param table_styles true to read the names of the automatic styles that hide a table: styles with a
         * style:table-properties element whose table:display is "false"
         */
        Content(InputStream in, boolean table_styles) throws XMLStreamException, IOException {
            this.in = in;
            hidden_table_styles = table_styles ? new HashSet<String>() : null;
            try {
                xr = factory.createXMLStreamReader(in);
                if (!toSpreadsheet()) {
                    xr.close();
                    xr = null;
                }
            } catch (Throwable t) {
                try {
                    close();
                } catch (Throwable t1) {
                    t.addSuppressed(t1);
                }
                throw t;
            }
        }

        /**
         * Moves to the start of the first child element of office:body, the first child of the root element with
         * that name, as OdfDocument does; returns false if there is none
         */
        private boolean toSpreadsheet() throws XMLStreamException {
            // the root element
            if (!toChildElement()) {
                return false;
            }
            while (true) {
                if (!toChildElement()) {
                    return false;
                }
                if (NS_OFFICE.equals(xr.getNamespaceURI()) && "body".equals(xr.getLocalName())) {
                    return toChildElement();
                }
                if (hidden_table_styles != null && NS_OFFICE.equals(xr.getNamespaceURI())
                    && "automatic-styles".equals(xr.getLocalName())) {
                    readHiddenTableStyles();
                    continue;
                }
                skipElement(xr);
            }
        }

        /**
         * Reads office:automatic-styles to its end tag, adding the names of the styles that hide a table
         */
        private void readHiddenTableStyles() throws XMLStreamException {
            while (toChildElement()) {
                if (NS_STYLE.equals(xr.getNamespaceURI()) && "style".equals(xr.getLocalName())) {
                    String name = xr.getAttributeValue(NS_STYLE, "name");
                    // reads the style to its end tag
                    boolean hides = hidesTable();
                    if (hides && name != null) {
                        hidden_table_styles.add(name);
                    }
                } else {
                    skipElement(xr);
                }
            }
        }

        /**
         * Reads a style:style element to its end tag; returns true if it has a style:table-properties element whose
         * table:display is "false"
         */
        private boolean hidesTable() throws XMLStreamException {
            boolean rv = false;
            int depth = 1;
            while (depth > 0) {
                int ev = xr.next();
                if (ev == XMLStreamConstants.START_ELEMENT) {
                    ++depth;
                    if (NS_STYLE.equals(xr.getNamespaceURI()) && "table-properties".equals(xr.getLocalName())
                        && "false".equals(xr.getAttributeValue(NS_TABLE, "display"))) {
                        rv = true;
                    }
                } else if (ev == XMLStreamConstants.END_ELEMENT) {
                    --depth;
                }
            }
            return rv;
        }

        /**
         * Moves to the start of the next child element of the current element; returns false at the end of the
         * current element
         */
        private boolean toChildElement() throws XMLStreamException {
            while (xr.hasNext()) {
                int ev = xr.next();
                if (ev == XMLStreamConstants.START_ELEMENT) {
                    return true;
                }
                if (ev == XMLStreamConstants.END_ELEMENT) {
                    return false;
                }
            }
            return false;
        }

        /**
         * Moves to the start of the next table:table child of the spreadsheet content, skipping other elements;
         * returns false at the end of the content
         */
        boolean nextTable() throws XMLStreamException {
            while (toChildElement()) {
                if (NS_TABLE.equals(xr.getNamespaceURI()) && "table".equals(xr.getLocalName())) {
                    return true;
                }
                skipElement(xr);
            }
            return false;
        }

        @Override
        public void close() throws IOException {
            Throwable error = null;
            if (xr != null) {
                try {
                    xr.close();
                } catch (Throwable t) {
                    error = t;
                }
                xr = null;
            }
            if (in != null) {
                try {
                    in.close();
                } catch (Throwable t) {
                    if (error == null) {
                        error = t;
                    } else {
                        error.addSuppressed(t);
                    }
                }
                in = null;
            }
            if (error != null) {
                if (error instanceof IOException) {
                    throw (IOException)error;
                }
                if (error instanceof RuntimeException) {
                    throw (RuntimeException)error;
                }
                if (error instanceof Error) {
                    throw (Error)error;
                }
                throw new IOException(error);
            }
        }
    }

    /**
     * A run of identical rows: a row element and the number of rows it represents
     */
    static final class RowRun {
        // the 0-based number of the first row of the run
        final int start;
        // the number of rows in the run
        final int count;
        // true if a table:table-cell of the row has content, as the record reader determined it with the DOM
        boolean has_content = false;
        // true if any cell of the row (table:table-cell or table:covered-table-cell) has content
        boolean has_cell_content = false;
        // the cell runs of the row: the 0-based column of each and the number of columns it covers
        private int[] col_starts = new int[8];
        private int[] col_counts = new int[8];
        // the cell of each cell run; null for a cell without content
        private OdsCell[] cells = new OdsCell[8];
        private int size = 0;

        RowRun(int start, int count) {
            this.start = start;
            this.count = count;
        }

        void addCells(int col_start, int col_count, OdsCell cell) {
            if (size == cells.length) {
                int n = size * 2;
                col_starts = Arrays.copyOf(col_starts, n);
                col_counts = Arrays.copyOf(col_counts, n);
                cells = Arrays.copyOf(cells, n);
            }
            col_starts[size] = col_start;
            col_counts[size] = col_count;
            cells[size] = cell;
            ++size;
        }

        /**
         * Returns the number of cell runs of the row
         */
        int getCellRunCount() {
            return size;
        }

        /**
         * Returns the 0-based first column of the given cell run
         */
        int getCellRunStart(int i) {
            return col_starts[i];
        }

        /**
         * Returns the number of columns of the given cell run
         */
        int getCellRunColumns(int i) {
            return col_counts[i];
        }

        /**
         * Returns the cell of the given cell run, or null if it has no content
         */
        OdsCell getCellRunCell(int i) {
            return cells[i];
        }

        /**
         * Returns the 0-based first column of the cell run covering the given 0-based column, or -1 if no cell
         * run covers it
         */
        int getCellRunStartOf(int col) {
            int found = findCellRun(col);
            return found == -1 ? -1 : col_starts[found];
        }

        /**
         * Returns the cell in the given 0-based column, or null if the row has no cell with content there
         */
        OdsCell getCell(int col) {
            int found = findCellRun(col);
            return found == -1 ? null : cells[found];
        }

        /**
         * Returns the index of the cell run covering the given 0-based column, or -1 if no cell run covers it
         */
        private int findCellRun(int col) {
            // the last cell run starting at or before the column
            int lo = 0;
            int hi = size - 1;
            int found = -1;
            while (lo <= hi) {
                int mid = (lo + hi) >>> 1;
                if (col_starts[mid] <= col) {
                    found = mid;
                    lo = mid + 1;
                } else {
                    hi = mid - 1;
                }
            }
            if (found == -1 || col >= col_starts[found] + col_counts[found]) {
                return -1;
            }
            return found;
        }
    }

    /**
     * One pass over the rows of the selected table, as row runs in order
     */
    final class RowPass implements Closeable {
        private Content content;
        // true if the pass closes the content at the end of the table
        private final boolean owns_content;
        // the named ranges of the table (table:named-range elements in it), by name, if they are read
        private final Hash named_ranges;
        // the 0-based number of the first row of the next run
        private int next_start = 0;
        // the depth of the reader in the table: in row groups, header rows, and other container elements
        private int depth = 0;

        private RowPass(Content content) {
            this(content, true, null);
        }

        /**
         * Creates a pass over the rows of the table at whose start the content is
         *
         * @param content the content
         * @param owns_content true to close the content at the end of the table; if false, the content is at the end
         * tag of the table at the end of the pass
         * @param named_ranges if not null, the named ranges of the table are added to it by name
         */
        private RowPass(Content content, boolean owns_content, Hash named_ranges) {
            this.content = content;
            this.owns_content = owns_content;
            this.named_ranges = named_ranges;
        }

        /**
         * Returns the next row run of the table, or null at the end of the table
         *
         * The rows of the table are its table:table-row elements at any depth (in row groups and header rows), but
         * not those of tables nested in it, as the record reader determined them with the DOM.
         */
        RowRun next() throws IOException {
            if (content == null) {
                return null;
            }
            XMLStreamReader xr = content.xr;
            try {
                while (true) {
                    int ev = xr.next();
                    if (ev == XMLStreamConstants.START_ELEMENT) {
                        if (NS_TABLE.equals(xr.getNamespaceURI())) {
                            String ln = xr.getLocalName();
                            if ("table-row".equals(ln)) {
                                return readRow(xr);
                            }
                            if ("table".equals(ln)) {
                                // the rows of a nested table are not rows of this table
                                skipElement(xr);
                                continue;
                            }
                            if (named_ranges != null && "named-range".equals(ln)) {
                                addNamedRange(xr, named_ranges);
                            }
                        }
                        // descend into row groups, header rows, and other elements of the table
                        ++depth;
                    } else if (ev == XMLStreamConstants.END_ELEMENT) {
                        if (depth == 0) {
                            // the end of the table
                            if (owns_content) {
                                close();
                            } else {
                                content = null;
                            }
                            return null;
                        }
                        --depth;
                    }
                }
            } catch (XMLStreamException e) {
                throw new IOException("invalid spreadsheet XML: " + e.getMessage(), e);
            }
        }

        /**
         * Reads a row element, at whose start the reader is, up to and including its end tag
         */
        private RowRun readRow(XMLStreamReader xr) throws XMLStreamException {
            String repeated = xr.getAttributeValue(NS_TABLE, "number-rows-repeated");
            int n = 1;
            if (repeated != null && !repeated.isEmpty()) {
                try {
                    long parsed = Long.parseLong(repeated.trim());
                    if (parsed > Integer.MAX_VALUE) {
                        n = Integer.MAX_VALUE;
                    } else if (parsed >= 1) {
                        n = (int)parsed;
                    }
                } catch (NumberFormatException e) {
                    n = 1;
                }
            }
            RowRun run = new RowRun(next_start, n);
            next_start = n > Integer.MAX_VALUE - next_start ? Integer.MAX_VALUE : next_start + n;

            int col = 0;
            while (true) {
                int ev = xr.next();
                if (ev == XMLStreamConstants.START_ELEMENT) {
                    String ns = xr.getNamespaceURI();
                    String ln = xr.getLocalName();
                    boolean table_ns = NS_TABLE.equals(ns);
                    // the cells of the row: table:table-cell and table:covered-table-cell
                    boolean cell = table_ns && ("table-cell".equals(ln) || "covered-table-cell".equals(ln));
                    // the content of the row was determined from its table-cell elements in any namespace
                    boolean content_cell = "table-cell".equals(ln);
                    if (!cell && !content_cell) {
                        skipElement(xr);
                        continue;
                    }
                    int cols = 1;
                    if (cell) {
                        String c_repeated = xr.getAttributeValue(NS_TABLE, "number-columns-repeated");
                        if (c_repeated != null && !c_repeated.isEmpty()) {
                            try {
                                cols = Math.max(1, Integer.parseInt(c_repeated));
                            } catch (NumberFormatException e) {
                                cols = 1;
                            }
                        }
                    }
                    OdsCell c = OdsCell.read(xr);
                    if (cell) {
                        boolean has_val = c.hasContent();
                        run.addCells(col, cols, has_val ? c : null);
                        if (has_val) {
                            run.has_cell_content = true;
                        }
                        col += cols;
                    }
                    if (content_cell && c.hasContent()) {
                        run.has_content = true;
                    }
                } else if (ev == XMLStreamConstants.END_ELEMENT) {
                    return run;
                }
            }
        }

        @Override
        public void close() throws IOException {
            if (content != null) {
                Content c = content;
                content = null;
                if (owns_content) {
                    c.close();
                }
            }
        }
    }

    /**
     * Adds the named range of a table:named-range element, at whose start the reader is, to the named ranges: its
     * table:cell-range-address by its table:name, if both are set
     */
    private static void addNamedRange(XMLStreamReader xr, Hash named_ranges) {
        String name = xr.getAttributeValue(NS_TABLE, "name");
        String address = xr.getAttributeValue(NS_TABLE, "cell-range-address");
        if (name != null && !name.isEmpty() && address != null && !address.isEmpty()) {
            named_ranges.put(name, address);
        }
    }

    /**
     * Reads every table of a spreadsheet in an input stream as a raw grid for profiling, in one pass over its
     * content; the stream is read to its end
     *
     * The grid is that of OdsGridReader: the cell values of each table row by row up to the last row with content
     * and at most the given number of rows, the rows after it being counted only; repeated rows and cells are
     * expanded up to the last cell with content; merged ranges and formulas of the rows read; whether the table is
     * hidden; and the named ranges of the document.
     *
     * @param in the document data
     * @param max_rows the maximum number of rows read per table; a table with more rows reports its row count
     * @param zone the zone that date and time cells are read in
     */
    static Hash readGrid(InputStream in, int max_rows, ZoneId zone) throws IOException, XMLStreamException {
        try (OdsSheetReader reader = new OdsSheetReader(openZip(in))) {
            reader.checkMediaType();
            return reader.readGrid(max_rows, zone);
        }
    }

    private Hash readGrid(int max_rows, ZoneId zone) throws IOException, XMLStreamException {
        ArrayList<Hash> sheets = new ArrayList<Hash>();
        Hash named_ranges = new Hash();
        try (Content content = openContent(true)) {
            if (content.xr != null) {
                // the children of the spreadsheet content: tables and the named expressions of the document
                while (content.toChildElement()) {
                    XMLStreamReader xr = content.xr;
                    if (NS_TABLE.equals(xr.getNamespaceURI()) && "table".equals(xr.getLocalName())) {
                        sheets.add(readTableGrid(content, max_rows, zone, named_ranges));
                    } else {
                        readNamedRanges(xr, named_ranges);
                    }
                }
            }
        }

        Hash rv = new Hash();
        rv.put("format", "ods");
        rv.put("sheets", sheets);
        rv.put("named_ranges", named_ranges);
        return rv;
    }

    /**
     * Reads an element, at whose start the reader is, up to and including its end tag, adding the named ranges in it
     */
    private static void readNamedRanges(XMLStreamReader xr, Hash named_ranges) throws XMLStreamException {
        if (NS_TABLE.equals(xr.getNamespaceURI()) && "named-range".equals(xr.getLocalName())) {
            addNamedRange(xr, named_ranges);
        }
        int depth = 1;
        while (depth > 0) {
            int ev = xr.next();
            if (ev == XMLStreamConstants.START_ELEMENT) {
                ++depth;
                if (NS_TABLE.equals(xr.getNamespaceURI()) && "named-range".equals(xr.getLocalName())) {
                    addNamedRange(xr, named_ranges);
                }
            } else if (ev == XMLStreamConstants.END_ELEMENT) {
                --depth;
            }
        }
    }

    /**
     * Reads a table, at whose start the content is, to its end tag as a raw grid
     */
    private Hash readTableGrid(Content content, int max_rows, ZoneId zone, Hash named_ranges)
            throws IOException, XMLStreamException {
        XMLStreamReader xr = content.xr;
        String name = xr.getAttributeValue(NS_TABLE, "name");
        String style = xr.getAttributeValue(NS_TABLE, "style-name");
        boolean hidden = style != null && !style.isEmpty() && content.hidden_table_styles.contains(style);

        // the rows read, the merged ranges and formulas of the rows read by their 0-based row, and the 0-based index
        // after the last row with content
        ArrayList<ArrayList<Object>> rows = new ArrayList<ArrayList<Object>>();
        ArrayList<Object[]> merged = new ArrayList<Object[]>();
        ArrayList<Object[]> formulas = new ArrayList<Object[]>();
        int row_count = 0;
        try (RowPass pass = new RowPass(content, false, named_ranges)) {
            for (RowRun run = pass.next(); run != null; run = pass.next()) {
                if (run.has_content) {
                    row_count = run.start + run.count;
                }
                if (run.start >= max_rows) {
                    continue;
                }
                ArrayList<Object> values = readRowValues(run, merged, formulas, zone);
                for (int r = run.start; r < run.start + run.count && r < max_rows; ++r) {
                    rows.add(values);
                }
            }
        }

        // the rows up to the last row with content
        int read_rows = Math.min(row_count, max_rows);
        while (rows.size() > read_rows) {
            rows.remove(rows.size() - 1);
        }
        ArrayList<Hash> merged_ranges = new ArrayList<Hash>();
        for (Object[] m : merged) {
            if ((Integer)m[0] < read_rows) {
                merged_ranges.add((Hash)m[1]);
            }
        }
        Hash formula_text = new Hash();
        for (Object[] f : formulas) {
            if ((Integer)f[0] < read_rows) {
                formula_text.put((String)f[1], f[2]);
            }
        }

        Hash rv = new Hash();
        rv.put("name", name);
        rv.put("hidden", hidden);
        rv.put("rows", rows);
        if (row_count > max_rows) {
            rv.put("row_count", row_count);
        }
        rv.put("merged", merged_ranges);
        rv.put("formulas", formula_text);
        return rv;
    }

    /**
     * Returns the cell values of the rows of a row run, and adds the merged ranges and formulas of its first row
     *
     * Empty cells are added only when a later cell has content.
     */
    private static ArrayList<Object> readRowValues(RowRun run, ArrayList<Object[]> merged,
            ArrayList<Object[]> formulas, ZoneId zone) {
        ArrayList<Object> values = new ArrayList<Object>();
        int pending_empty = 0;
        int row = run.start;
        for (int i = 0, e = run.getCellRunCount(); i < e; ++i) {
            OdsCell cell = run.getCellRunCell(i);
            int n = run.getCellRunColumns(i);
            if (cell == null) {
                pending_empty += n;
                continue;
            }
            for (; pending_empty > 0; --pending_empty) {
                values.add(null);
            }
            Object value = gridValue(cell, zone);
            for (int c = 0; c < n; ++c) {
                values.add(value);
            }
            int col = run.getCellRunStart(i);
            int rows_spanned = cell.getRowsSpanned();
            int cols_spanned = cell.getColumnsSpanned();
            if (rows_spanned > 1 || cols_spanned > 1) {
                Hash range = new Hash();
                range.put("first_row", row);
                range.put("last_row", row + rows_spanned - 1);
                range.put("first_col", col);
                range.put("last_col", col + cols_spanned - 1);
                merged.add(new Object[]{row, range});
            }
            String formula = cell.getFormula();
            if (formula != null) {
                formulas.add(new Object[]{row, OdsGridReader.formulaReference(row, col), OdsGridReader.toA1(formula)});
            }
        }
        return values;
    }

    /**
     * Returns the value of a cell with content in the grid, as OdfTableCell gives it: a cell without a value type is
     * its text, a string cell its text, a float, currency, or percentage cell its number, a boolean cell its value,
     * a date or time cell its clock time in the zone, and a cell of another value type its text
     */
    private static Object gridValue(OdsCell cell, ZoneId zone) {
        String value_type = cell.getValueType();
        if (value_type == null || value_type.isEmpty()) {
            String text = cell.getDisplayText();
            return text == null || text.isEmpty() ? null : text;
        }
        switch (value_type) {
            case "string":
                return cell.getStringValue();
            case "float":
            case "currency":
            case "percentage":
                return cell.getDoubleValue();
            case "boolean":
                return cell.getBooleanValue();
            case "date":
                return cell.getDateValue(zone);
            case "time":
                return cell.getTimeValue(zone);
            default:
                return cell.getDisplayText();
        }
    }
}

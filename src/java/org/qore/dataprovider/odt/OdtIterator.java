/*  OdtIterator.java Copyright 2026 Qore Technologies, s.r.o.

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

package org.qore.dataprovider.odt;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;

import java.util.ArrayList;

import org.qore.dataprovider.format.OdfArchive;
import org.qore.dataprovider.format.OdfPart;
import org.qore.dataprovider.format.OdfTable;
import org.qore.dataprovider.format.OdfText;

import org.qore.jni.Hash;
import org.qore.jni.InputLimits;
import org.qore.jni.QoreException;

/**
 * Iterator for reading ODT (OpenDocument Text) documents.
 * Supports reading paragraphs/headings or table data.
 * Implements Closeable to ensure proper resource cleanup.
 */
public class OdtIterator extends qore.Qore.AbstractIterator implements java.io.Closeable {
    // the package, and its content, which is read as the iterator advances
    private OdfArchive archive;
    private OdfPart part;
    private String mode;
    private int tableIndex;
    private ArrayList<String> headers = new ArrayList<String>();
    private boolean headerRow;
    private Hash currentRecord = null;
    private long count = 0;

    // For table mode; null if there is no such table
    private OdfTable table;
    private boolean firstRowSkipped;

    /**
     * Creates an OdtIterator from a Java InputStream with the largest limits.
     *
     * @param stream The input stream containing ODT document data
     * @param mode The read mode: "paragraphs" or "table"
     * @param tableIndex The index of the table to read (0-based, for table mode)
     */
    public OdtIterator(java.io.InputStream stream, String mode, int tableIndex) throws Throwable {
        this(stream, mode, tableIndex, new InputLimits());
    }

    /**
     * Creates an OdtIterator from a Java InputStream.
     *
     * @param stream The input stream containing ODT document data
     * @param mode The read mode: "paragraphs" or "table"
     * @param tableIndex The index of the table to read (0-based, for table mode)
     * @param limits The limits of the document
     */
    public OdtIterator(java.io.InputStream stream, String mode, int tableIndex, InputLimits limits)
            throws Throwable {
        this.mode = mode != null ? mode : "paragraphs";
        this.tableIndex = tableIndex;
        this.headerRow = false;
        this.firstRowSkipped = false;
        try (stream) {
            archive = new OdfArchive(stream, limits);
        }
        try {
            part = archive.openContent("text");
            if (this.mode.equals("table") && tableIndex >= 0 && findTable(tableIndex)) {
                table = new OdfTable(part);
            }
        } catch (Throwable t) {
            close();
            throw t;
        }
    }

    /**
     * Creates an OdtIterator from a Qore InputStream with the largest limits.
     *
     * @param stream The Qore input stream containing ODT document data
     * @param mode The read mode: "paragraphs" or "table"
     * @param tableIndex The index of the table to read (0-based, for table mode)
     */
    public OdtIterator(qore.Qore.InputStream stream, String mode, int tableIndex) throws Throwable {
        this(new org.qore.jni.QoreInputStreamWrapper(stream), mode, tableIndex);
    }

    /**
     * Creates an OdtIterator from a Qore InputStream.
     *
     * @param stream The Qore input stream containing ODT document data
     * @param mode The read mode: "paragraphs" or "table"
     * @param tableIndex The index of the table to read (0-based, for table mode)
     * @param maxSize The largest document read, in bytes
     * @param maxUncompressedSize The most bytes that the parts read may expand to, and the most characters of the text
     * @param maxItems The most XML tags, attributes and namespaces read, and cells with their repetitions
     */
    public OdtIterator(qore.Qore.InputStream stream, String mode, int tableIndex, long maxSize,
            long maxUncompressedSize, long maxItems) throws Throwable {
        this(new org.qore.jni.QoreInputStreamWrapper(stream), mode, tableIndex,
            new InputLimits(maxSize, maxUncompressedSize, maxItems));
    }

    /**
     * Creates an OdtIterator from a file path with the largest limits.
     *
     * @param path The path to the ODT document
     * @param mode The read mode: "paragraphs" or "table"
     * @param tableIndex The index of the table to read (0-based, for table mode)
     */
    public OdtIterator(String path, String mode, int tableIndex) throws Throwable {
        this(new FileInputStream(new File(path)), mode, tableIndex);
    }

    // moves to a table of the text; false if there is none with this index
    private boolean findTable(int index) {
        for (int i = 0; part.nextChild(OdfPart.TABLE, "table"); ++i) {
            if (i == index) {
                return true;
            }
            part.skip();
        }
        return false;
    }

    /**
     * Sets whether the first row of a table contains headers.
     *
     * @param hasHeader True if first row contains headers
     */
    public void setHeaderRow(boolean hasHeader) {
        this.headerRow = hasHeader;
    }

    /**
     * Sets explicit headers for table mode.
     *
     * @param headers ArrayList of header names
     */
    public void setHeaders(ArrayList<String> headers) {
        this.headers = new ArrayList<String>(headers);
    }

    /**
     * Sets explicit headers for table mode.
     *
     * @param headers Array of header names
     */
    public void setHeaders(String[] headers) {
        this.headers.clear();
        for (String h : headers) {
            this.headers.add(h);
        }
    }

    /**
     * Gets the current headers.
     *
     * @return The list of headers
     */
    public ArrayList<String> getHeaders() {
        return headers;
    }

    /**
     * Returns the number of records read.
     */
    public long getCount() {
        return count;
    }

    /**
     * Advances to the next record.
     *
     * @return True if there is another record, false otherwise
     */
    public boolean next() {
        if (mode.equals("paragraphs")) {
            return nextParagraph();
        } else if (mode.equals("table")) {
            return nextTableRow();
        }
        return false;
    }

    private boolean nextParagraph() {
        while (part != null && part.nextChild()) {
            String style;
            if (part.is(OdfPart.TEXT, "h")) {
                String level = part.getAttribute(OdfPart.TEXT, "outline-level");
                style = "Heading" + (level != null && !level.isEmpty() ? level : "1");
            } else if (part.is(OdfPart.TEXT, "p")) {
                style = "Normal";
            } else {
                part.skip();
                continue;
            }

            OdfText text = new OdfText(archive);
            text.addParagraph(part);
            // Skip empty paragraphs
            if (text.isBlank(0)) {
                continue;
            }

            currentRecord = new Hash();
            currentRecord.put("text", text.toString());
            currentRecord.put("style", style);
            ++count;
            return true;
        }

        currentRecord = null;
        return false;
    }

    private boolean nextTableRow() {
        // Handle header row if needed
        if (table != null && headerRow && !firstRowSkipped) {
            firstRowSkipped = true;
            if (table.nextRow() && headers.isEmpty()) {
                for (int i = 0, e = table.getCellCount(); i < e; ++i) {
                    headers.add(table.getCell(i).trim());
                }
            }
        }

        if (table == null || !table.nextRow()) {
            currentRecord = null;
            return false;
        }

        currentRecord = new Hash();
        for (int i = 0, e = table.getCellCount(); i < e; ++i) {
            currentRecord.put(i < headers.size() ? headers.get(i) : "Column" + (i + 1), table.getCell(i));
        }
        ++count;
        return true;
    }

    /**
     * Returns the current record.
     *
     * @return The current record as a Hash
     * @throws QoreException if the iterator is not valid
     */
    public Hash getValue() throws QoreException {
        if (currentRecord == null) {
            throw new QoreException("INVALID-ITERATOR", "iterator is not valid; next() must return true before " +
                "calling this method");
        }
        return currentRecord;
    }

    /**
     * Checks if the iterator is in a valid state.
     *
     * @return True if the iterator is valid
     */
    public boolean valid() {
        return currentRecord != null;
    }

    /**
     * Returns the number of tables in the document; with the largest limits.
     *
     * @param stream The input stream containing ODT document data
     * @return The number of tables
     */
    public static int getTableCount(java.io.InputStream stream) throws Exception {
        return getTableCount(stream, new InputLimits());
    }

    /**
     * Returns the number of tables in the document.
     *
     * @param stream The input stream containing ODT document data
     * @param limits The limits of the document
     * @return The number of tables
     */
    public static int getTableCount(java.io.InputStream stream, InputLimits limits)
            throws Exception {
        try (OdfArchive archive = new OdfArchive(stream, limits);
                OdfPart part = archive.openContent("text")) {
            int rv = 0;
            while (part.nextChild(OdfPart.TABLE, "table")) {
                ++rv;
                part.skip();
            }
            return rv;
        }
    }

    /**
     * Returns the number of tables in the document.
     *
     * @param stream The Qore input stream containing ODT document data
     * @return The number of tables
     */
    public static int getTableCount(qore.Qore.InputStream stream) throws Exception {
        return getTableCount(new org.qore.jni.QoreInputStreamWrapper(stream));
    }

    /**
     * Returns the number of tables in the document.
     *
     * @param stream The Qore input stream containing ODT document data
     * @param maxSize The largest document read, in bytes
     * @param maxUncompressedSize The most bytes that the parts read may expand to, and the most characters of the text
     * @param maxItems The most XML tags, attributes and namespaces read, and cells with their repetitions
     * @return The number of tables
     */
    public static int getTableCount(qore.Qore.InputStream stream, long maxSize, long maxUncompressedSize,
            long maxItems) throws Exception {
        return getTableCount(new org.qore.jni.QoreInputStreamWrapper(stream),
            new InputLimits(maxSize, maxUncompressedSize, maxItems));
    }

    /**
     * Returns the number of tables in the document.
     *
     * @param path The path to the ODT document
     * @return The number of tables
     */
    public static int getTableCount(String path) throws Exception {
        try (FileInputStream fis = new FileInputStream(new File(path))) {
            return getTableCount(fis);
        }
    }

    /**
     * Extracts all text from an ODT document; with the largest limits.
     *
     * @param stream The input stream containing ODT document data
     * @return The full text content
     */
    public static String getFullText(java.io.InputStream stream) throws Exception {
        return getFullText(stream, new InputLimits());
    }

    /**
     * Extracts all text from an ODT document.
     *
     * @param stream The input stream containing ODT document data
     * @param limits The limits of the document
     * @return The full text content
     */
    public static String getFullText(java.io.InputStream stream, InputLimits limits)
            throws Exception {
        try (OdfArchive archive = new OdfArchive(stream, limits);
                OdfPart part = archive.openContent("text")) {
            OdfText text = new OdfText(archive);
            text.addDocument(part);
            return text.toString();
        }
    }

    /**
     * Extracts all text from an ODT document.
     *
     * @param stream The Qore input stream containing ODT document data
     * @return The full text content
     */
    public static String getFullText(qore.Qore.InputStream stream) throws Exception {
        return getFullText(new org.qore.jni.QoreInputStreamWrapper(stream));
    }

    /**
     * Extracts all text from an ODT document.
     *
     * @param stream The Qore input stream containing ODT document data
     * @param maxSize The largest document read, in bytes
     * @param maxUncompressedSize The most bytes that the parts read may expand to, and the most characters of the text
     * @param maxItems The most XML tags, attributes and namespaces read, and cells with their repetitions
     * @return The full text content
     */
    public static String getFullText(qore.Qore.InputStream stream, long maxSize, long maxUncompressedSize,
            long maxItems) throws Exception {
        return getFullText(new org.qore.jni.QoreInputStreamWrapper(stream),
            new InputLimits(maxSize, maxUncompressedSize, maxItems));
    }

    /**
     * Extracts all text from an ODT document.
     *
     * @param path The path to the ODT document
     * @return The full text content
     */
    public static String getFullText(String path) throws Exception {
        try (FileInputStream fis = new FileInputStream(new File(path))) {
            return getFullText(fis);
        }
    }

    /**
     * Closes the document and releases resources.
     */
    @Override
    public void close() throws IOException {
        currentRecord = null;
        table = null;
        if (part != null) {
            part.close();
            part = null;
        }
        if (archive != null) {
            archive.close();
            archive = null;
        }
    }
}

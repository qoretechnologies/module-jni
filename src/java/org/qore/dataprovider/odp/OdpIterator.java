/*  OdpIterator.java Copyright 2026 Qore Technologies, s.r.o.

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

package org.qore.dataprovider.odp;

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
 * Iterator for reading ODP (LibreOffice Impress) presentations.
 * Supports reading slides or table data.
 * Implements Closeable to ensure proper resource cleanup.
 */
public class OdpIterator extends qore.Qore.AbstractIterator implements java.io.Closeable {
    // the package, and its content, which is read as the iterator advances
    private OdfArchive archive;
    private OdfPart part;
    private String mode;
    private int slideIndex;
    private int tableIndex;
    private ArrayList<String> headers = new ArrayList<String>();
    private boolean headerRow;
    private Hash currentRecord = null;
    private long count = 0;

    // For slides mode
    private int currentSlideNumber = 0;

    // For table mode; null if there is no such table
    private OdfTable table;
    private boolean firstRowSkipped;

    /**
     * Creates an OdpIterator from a Java InputStream with the largest limits.
     *
     * @param stream The input stream containing ODP data
     * @param mode The read mode: "slides" or "table"
     * @param slideIndex The index of the slide for table mode (0-based)
     * @param tableIndex The index of the table to read (0-based, for table mode)
     */
    public OdpIterator(java.io.InputStream stream, String mode, int slideIndex, int tableIndex) throws Throwable {
        this(stream, mode, slideIndex, tableIndex, new InputLimits());
    }

    /**
     * Creates an OdpIterator from a Java InputStream.
     *
     * @param stream The input stream containing ODP data
     * @param mode The read mode: "slides" or "table"
     * @param slideIndex The index of the slide for table mode (0-based)
     * @param tableIndex The index of the table to read (0-based, for table mode)
     * @param limits The limits of the document
     */
    public OdpIterator(java.io.InputStream stream, String mode, int slideIndex, int tableIndex, InputLimits limits)
            throws Throwable {
        this.mode = mode != null ? mode : "slides";
        this.slideIndex = slideIndex;
        this.tableIndex = tableIndex;
        this.headerRow = false;
        this.firstRowSkipped = false;
        try (stream) {
            archive = new OdfArchive(stream, limits);
        }
        try {
            part = archive.openContent("presentation");
            if (this.mode.equals("table") && slideIndex >= 0 && tableIndex >= 0 && findSlide(part, slideIndex)
                    && findTable(tableIndex)) {
                table = new OdfTable(part);
            }
        } catch (Throwable t) {
            close();
            throw t;
        }
    }

    /**
     * Creates an OdpIterator from a Qore InputStream with the largest limits.
     *
     * @param stream The Qore input stream containing ODP data
     * @param mode The read mode: "slides" or "table"
     * @param slideIndex The index of the slide for table mode (0-based)
     * @param tableIndex The index of the table to read (0-based, for table mode)
     */
    public OdpIterator(qore.Qore.InputStream stream, String mode, int slideIndex, int tableIndex) throws Throwable {
        this(new org.qore.jni.QoreInputStreamWrapper(stream), mode, slideIndex, tableIndex);
    }

    /**
     * Creates an OdpIterator from a Qore InputStream.
     *
     * @param stream The Qore input stream containing ODP data
     * @param mode The read mode: "slides" or "table"
     * @param slideIndex The index of the slide for table mode (0-based)
     * @param tableIndex The index of the table to read (0-based, for table mode)
     * @param maxSize The largest document read, in bytes
     * @param maxUncompressedSize The most bytes that the parts read may expand to, and the most characters of the text
     * @param maxItems The most XML tags, attributes and namespaces read, and cells with their repetitions
     */
    public OdpIterator(qore.Qore.InputStream stream, String mode, int slideIndex, int tableIndex, long maxSize,
            long maxUncompressedSize, long maxItems) throws Throwable {
        this(new org.qore.jni.QoreInputStreamWrapper(stream), mode, slideIndex, tableIndex,
            new InputLimits(maxSize, maxUncompressedSize, maxItems));
    }

    /**
     * Creates an OdpIterator from a file path with the largest limits.
     *
     * @param path The path to the ODP document
     * @param mode The read mode: "slides" or "table"
     * @param slideIndex The index of the slide for table mode (0-based)
     * @param tableIndex The index of the table to read (0-based, for table mode)
     */
    public OdpIterator(String path, String mode, int slideIndex, int tableIndex) throws Throwable {
        this(new FileInputStream(new File(path)), mode, slideIndex, tableIndex);
    }

    // moves to a slide; false if there is none with this index
    private static boolean findSlide(OdfPart part, int index) {
        for (int i = 0; part.nextChild(OdfPart.DRAW, "page"); ++i) {
            if (i == index) {
                return true;
            }
            part.skip();
        }
        return false;
    }

    // moves to a table in the frames of the current slide; false if there is none with this index
    private boolean findTable(int index) {
        int i = 0;
        while (part.nextChild(OdfPart.DRAW, "frame")) {
            while (part.nextChild(OdfPart.TABLE, "table")) {
                if (i == index) {
                    return true;
                }
                ++i;
                part.skip();
            }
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
        if (mode.equals("slides")) {
            return nextSlide();
        } else if (mode.equals("table")) {
            return nextTableRow();
        }
        return false;
    }

    private boolean nextSlide() {
        if (part == null || !part.nextChild(OdfPart.DRAW, "page")) {
            currentRecord = null;
            return false;
        }
        ++currentSlideNumber;

        String layout = part.getAttribute(OdfPart.DRAW, "name");
        OdfText title = null;
        OdfText notes = null;
        OdfText body = new OdfText(archive);
        while (part.nextChild()) {
            if (part.is(OdfPart.DRAW, "frame")) {
                String type = part.getAttribute(OdfPart.PRESENTATION, "class");
                if ("title".equals(type)) {
                    // the first one is the title of the slide
                    if (title == null) {
                        title = new OdfText(archive);
                        addFrame(title);
                        continue;
                    }
                } else if (type == null || type.isEmpty() || type.equals("outline") || type.equals("subtitle")
                        || type.equals("body") || type.equals("text")) {
                    addBody(body);
                    continue;
                }
            } else if (notes == null && part.is(OdfPart.PRESENTATION, "notes")) {
                notes = new OdfText(archive);
                notes.addShape(part);
                continue;
            }
            part.skip();
        }

        currentRecord = new Hash();
        currentRecord.put("slide_number", currentSlideNumber);
        currentRecord.put("title", title != null ? title.toString() : "");
        currentRecord.put("body", body.toString());
        currentRecord.put("notes", notes != null ? notes.toString().trim() : "");
        currentRecord.put("layout", layout != null ? layout : "");
        ++count;
        return true;
    }

    // adds the text of the text boxes of the current frame, each on a line of its own
    private void addFrame(OdfText text) {
        int start = text.length();
        while (part.nextChild(OdfPart.DRAW, "text-box")) {
            text.addLine(part, start);
        }
    }

    // adds the text of the current frame to the body of the slide, on a line of its own; nothing if it is blank
    private void addBody(OdfText body) {
        int before = body.length();
        if (before > 0) {
            body.append('\n');
        }
        int start = body.length();
        addFrame(body);
        if (body.isBlank(start)) {
            body.truncate(before);
        }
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
     * Returns the number of slides in the presentation; with the largest limits.
     *
     * @param stream The input stream containing ODP data
     * @return The number of slides
     */
    public static int getSlideCount(java.io.InputStream stream) throws Exception {
        return getSlideCount(stream, new InputLimits());
    }

    /**
     * Returns the number of slides in the presentation.
     *
     * @param stream The input stream containing ODP data
     * @param limits The limits of the document
     * @return The number of slides
     */
    public static int getSlideCount(java.io.InputStream stream, InputLimits limits)
            throws Exception {
        try (OdfArchive archive = new OdfArchive(stream, limits);
                OdfPart part = archive.openContent("presentation")) {
            int rv = 0;
            while (part.nextChild(OdfPart.DRAW, "page")) {
                ++rv;
                part.skip();
            }
            return rv;
        }
    }

    /**
     * Returns the number of slides in the presentation.
     *
     * @param stream The Qore input stream containing ODP data
     * @return The number of slides
     */
    public static int getSlideCount(qore.Qore.InputStream stream) throws Exception {
        return getSlideCount(new org.qore.jni.QoreInputStreamWrapper(stream));
    }

    /**
     * Returns the number of slides in the presentation.
     *
     * @param stream The Qore input stream containing ODP data
     * @param maxSize The largest document read, in bytes
     * @param maxUncompressedSize The most bytes that the parts read may expand to, and the most characters of the text
     * @param maxItems The most XML tags, attributes and namespaces read, and cells with their repetitions
     * @return The number of slides
     */
    public static int getSlideCount(qore.Qore.InputStream stream, long maxSize, long maxUncompressedSize,
            long maxItems) throws Exception {
        return getSlideCount(new org.qore.jni.QoreInputStreamWrapper(stream),
            new InputLimits(maxSize, maxUncompressedSize, maxItems));
    }

    /**
     * Returns the number of slides in the presentation.
     *
     * @param path The path to the ODP file
     * @return The number of slides
     */
    public static int getSlideCount(String path) throws Exception {
        try (FileInputStream fis = new FileInputStream(new File(path))) {
            return getSlideCount(fis);
        }
    }

    /**
     * Returns the number of tables on a specific slide; with the largest limits.
     *
     * @param stream The input stream containing ODP data
     * @param slideIndex The 0-based index of the slide
     * @return The number of tables on the slide
     */
    public static int getTableCount(java.io.InputStream stream, int slideIndex) throws Exception {
        return getTableCount(stream, slideIndex, new InputLimits());
    }

    /**
     * Returns the number of tables on a specific slide.
     *
     * @param stream The input stream containing ODP data
     * @param slideIndex The 0-based index of the slide
     * @param limits The limits of the document
     * @return The number of tables on the slide
     */
    public static int getTableCount(java.io.InputStream stream, int slideIndex, InputLimits limits)
            throws Exception {
        try (OdfArchive archive = new OdfArchive(stream, limits);
                OdfPart part = archive.openContent("presentation")) {
            int rv = 0;
            if (slideIndex >= 0 && findSlide(part, slideIndex)) {
                while (part.nextChild(OdfPart.DRAW, "frame")) {
                    while (part.nextChild(OdfPart.TABLE, "table")) {
                        ++rv;
                        part.skip();
                    }
                }
            }
            return rv;
        }
    }

    /**
     * Returns the number of tables on a specific slide.
     *
     * @param stream The Qore input stream containing ODP data
     * @param slideIndex The 0-based index of the slide
     * @return The number of tables on the slide
     */
    public static int getTableCount(qore.Qore.InputStream stream, int slideIndex) throws Exception {
        return getTableCount(new org.qore.jni.QoreInputStreamWrapper(stream), slideIndex);
    }

    /**
     * Returns the number of tables on a specific slide.
     *
     * @param stream The Qore input stream containing ODP data
     * @param slideIndex The 0-based index of the slide
     * @param maxSize The largest document read, in bytes
     * @param maxUncompressedSize The most bytes that the parts read may expand to, and the most characters of the text
     * @param maxItems The most XML tags, attributes and namespaces read, and cells with their repetitions
     * @return The number of tables on the slide
     */
    public static int getTableCount(qore.Qore.InputStream stream, int slideIndex, long maxSize,
            long maxUncompressedSize, long maxItems) throws Exception {
        return getTableCount(new org.qore.jni.QoreInputStreamWrapper(stream), slideIndex,
            new InputLimits(maxSize, maxUncompressedSize, maxItems));
    }

    /**
     * Returns the number of tables on a specific slide.
     *
     * @param path The path to the ODP file
     * @param slideIndex The 0-based index of the slide
     * @return The number of tables on the slide
     */
    public static int getTableCount(String path, int slideIndex) throws Exception {
        try (FileInputStream fis = new FileInputStream(new File(path))) {
            return getTableCount(fis, slideIndex);
        }
    }

    /**
     * Extracts all text from an ODP presentation; with the largest limits.
     *
     * @param stream The input stream containing ODP data
     * @return The full text content
     */
    public static String getFullText(java.io.InputStream stream) throws Exception {
        return getFullText(stream, new InputLimits());
    }

    /**
     * Extracts all text from an ODP presentation.
     *
     * @param stream The input stream containing ODP data
     * @param limits The limits of the document
     * @return The full text content
     */
    public static String getFullText(java.io.InputStream stream, InputLimits limits)
            throws Exception {
        try (OdfArchive archive = new OdfArchive(stream, limits);
                OdfPart part = archive.openContent("presentation")) {
            OdfText text = new OdfText(archive);
            text.addDocument(part);
            return text.toString();
        }
    }

    /**
     * Extracts all text from an ODP presentation.
     *
     * @param stream The Qore input stream containing ODP data
     * @return The full text content
     */
    public static String getFullText(qore.Qore.InputStream stream) throws Exception {
        return getFullText(new org.qore.jni.QoreInputStreamWrapper(stream));
    }

    /**
     * Extracts all text from an ODP presentation.
     *
     * @param stream The Qore input stream containing ODP data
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
     * Extracts all text from an ODP presentation.
     *
     * @param path The path to the ODP file
     * @return The full text content
     */
    public static String getFullText(String path) throws Exception {
        try (FileInputStream fis = new FileInputStream(new File(path))) {
            return getFullText(fis);
        }
    }

    /**
     * Closes the presentation and releases resources.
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

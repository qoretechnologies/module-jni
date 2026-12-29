/*  OdfTable.java Copyright 2026 Qore Technologies, s.r.o.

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

package org.qore.dataprovider.format;

import java.util.ArrayList;

/**
 * The rows of a table of an OpenDocument package, one at a time
 *
 * The cells of a row, and all rows that are repetitions of it, are paid for when the row is read, before a value is
 * made for any of them.
 */
public final class OdfTable {
    private final OdfPart part;
    // the columns that the table declares; 0 if it declares none
    private long columns = 0;
    // the open elements that hold rows, with the table itself
    private int level = 1;
    // true if the part is at the start of a row
    private boolean at_row = false;

    // the texts of the row, each with the position after its last repetition
    private final ArrayList<String> texts = new ArrayList<String>();
    private final ArrayList<Integer> ends = new ArrayList<Integer>();
    private int cell_count = 0;
    // where the last cell was found
    private int current = 0;
    // the repetitions of the row that are still to be returned
    private long repeat = 0;

    /**
     * Reads the declarations of a table up to its first row
     *
     * @param part the part at the start of the table
     */
    public OdfTable(OdfPart part) {
        this.part = part;
        findRow();
    }

    // reads on to the start of the next row; there is none if the table ends
    private void findRow() {
        at_row = false;
        while (level > 0) {
            if (!part.nextChild()) {
                --level;
                continue;
            }
            if (part.is(OdfPart.TABLE, "table-row")) {
                at_row = true;
                return;
            }
            if (part.is(OdfPart.TABLE, "table-column")) {
                // each value is an int
                columns += part.getRepeat(OdfPart.TABLE, "number-columns-repeated");
            } else if (OdfPart.TABLE.equals(part.getNamespace())) {
                switch (part.getLocalName()) {
                    case "table-header-columns":
                    case "table-columns":
                    case "table-column-group":
                    case "table-header-rows":
                    case "table-rows":
                    case "table-row-group":
                        ++level;
                        continue;
                    default:
                        break;
                }
            }
            part.skip();
        }
    }

    /**
     * Moves to the next row
     *
     * @return true if there is one; false at the end of the table, where its element was read to its end
     */
    public boolean nextRow() {
        if (repeat == 0) {
            if (!at_row) {
                return false;
            }
            readRow();
            findRow();
        }
        --repeat;
        current = 0;
        return true;
    }

    private void readRow() {
        texts.clear();
        ends.clear();
        repeat = part.getRepeat(OdfPart.TABLE, "number-rows-repeated");
        // the row itself with its repetitions
        part.archive.payItems(repeat);
        long count = 0;
        while (part.nextChild()) {
            // the cells under a merged cell are cells of the row as well
            if ((!part.is(OdfPart.TABLE, "table-cell") && !part.is(OdfPart.TABLE, "covered-table-cell"))
                    || (columns > 0 && count == columns)) {
                part.skip();
                continue;
            }
            long n = part.getRepeat(OdfPart.TABLE, "number-columns-repeated");
            if (columns > 0) {
                n = Math.min(n, columns - count);
            }
            OdfText text = new OdfText(part.archive);
            text.addCell(part);
            add(text.toString(), n);
            count += n;
        }
        // all rows of a table have the same columns
        if (count < columns) {
            add("", columns - count);
        }
    }

    private void add(String text, long n) {
        long all = OdfArchive.multiply(n, repeat);
        part.archive.payItems(all);
        part.archive.payCharacters(OdfArchive.multiply(all, text.length()));
        texts.add(text);
        // the cells were paid for, so that their number is an int
        cell_count = (texts.size() == 1 ? 0 : cell_count) + (int)n;
        ends.add(cell_count);
    }

    /**
     * Returns the number of cells of the row
     *
     * @return the number
     */
    public int getCellCount() {
        return texts.isEmpty() ? 0 : cell_count;
    }

    /**
     * Returns the text of a cell of the row
     *
     * @param i the position of the cell; they are asked for in ascending order
     * @return the text
     */
    public String getCell(int i) {
        while (i >= ends.get(current)) {
            ++current;
        }
        return texts.get(current);
    }
}

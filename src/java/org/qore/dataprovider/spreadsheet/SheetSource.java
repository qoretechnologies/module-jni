/*  SheetSource.java Copyright 2026 Qore Technologies, s.r.o.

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

import java.io.Closeable;
import java.io.IOException;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/**
 * The worksheets of a workbook of one format, read row by row
 *
 * The values of the cells are {@code null} (no value), {@code String}, {@code Double}, {@code Boolean},
 * {@code java.time.LocalDateTime} (a date, which has no time zone in a workbook) or {@link CellError}; a formula cell
 * has the value that the workbook holds for it (the value cached when it was last calculated).
 */
abstract class SheetSource implements Closeable {
    /** A worksheet of the workbook */
    static final class SheetInfo {
        final String name;
        final int index;
        final boolean hidden;

        SheetInfo(String name, int index, boolean hidden) {
            this.name = name;
            this.index = index;
            this.hidden = hidden;
        }
    }

    /** A row of a worksheet */
    static final class Row {
        // the 1-based row number in the worksheet
        final long number;
        // the values by 0-based column; trailing columns without a value may be missing
        final ArrayList<Object> cells;
        // the formula text of the cells by 0-based column (A1 notation without the leading =), if formulas are read
        // and the row has one; null otherwise
        final ArrayList<String> formulas;

        Row(long number, ArrayList<Object> cells) {
            this(number, cells, null);
        }

        Row(long number, ArrayList<Object> cells, ArrayList<String> formulas) {
            this.number = number;
            this.cells = cells;
            this.formulas = formulas;
        }

        /** Returns the formula of a cell, or null if it has none */
        String formula(int col) {
            return formulas == null || col >= formulas.size() ? null : formulas.get(col);
        }

        /** Returns true if no cell of the row has a value (an empty string is no value) */
        boolean isEmpty() {
            for (Object v : cells) {
                if (v != null && !(v instanceof String && ((String)v).isEmpty())) {
                    return false;
                }
            }
            return true;
        }
    }

    /** The value of a cell whose formula's result is an error, such as {@code #DIV/0!} */
    static final class CellError {
        final String text;

        CellError(String text) {
            this.text = text;
        }

        @Override
        public String toString() {
            return text;
        }
    }

    // the most merged ranges kept for a worksheet
    protected static final int MAX_MERGED = 100000;
    // the limits
    protected final SpreadsheetLimits limits;
    // true if the formula text of the cells is read
    protected boolean read_formulas;
    // true if stored empty rows (including trailing ones) should be returned
    protected boolean preserve_empty_rows;
    // the merged ranges of the worksheet being read, 0-based {first row, last row, first column, last column}, once
    // its rows have been read to its end
    protected final ArrayList<int[]> merged = new ArrayList<int[]>();
    // the named ranges of the workbook: the reference of each by name
    protected final Map<String, String> named_ranges = new LinkedHashMap<String, String>();

    protected SheetSource(SpreadsheetLimits limits) {
        this.limits = limits;
    }

    /** Reads the formula text of the cells of the rows read afterwards */
    void enableFormulas() {
        read_formulas = true;
    }

    /** Controls whether stored empty rows (including trailing ones) are returned */
    void setPreserveEmptyRows(boolean preserve) {
        preserve_empty_rows = preserve;
    }

    /**
     * Sets the formula of a cell in a row's formulas, which are created if needed
     *
     * @param formulas the formulas of the row, or null if it has none yet
     * @param col the 0-based column
     * @param formula the formula
     * @return the formulas of the row
     */
    static ArrayList<String> setFormula(ArrayList<String> formulas, int col, String formula) {
        if (formulas == null) {
            formulas = new ArrayList<String>();
        }
        while (formulas.size() <= col) {
            formulas.add(null);
        }
        formulas.set(col, formula);
        return formulas;
    }

    /**
     * Records a merged range of the worksheet being read, 0-based {first row, last row, first column, last column}
     */
    protected void addMerged(int[] range) {
        if (range != null && merged.size() < MAX_MERGED) {
            merged.add(range);
        }
    }

    /**
     * Returns the merged ranges of the worksheet being read, 0-based {first row, last row, first column, last
     * column}; complete once its rows have been read to its end
     */
    List<int[]> getMerged() {
        return merged;
    }

    /** Returns the named ranges of the workbook by name, as references such as {@code Sheet1!$A$1:$D$20} */
    Map<String, String> getNamedRanges() {
        return named_ranges;
    }

    /** Returns the worksheets in workbook order */
    abstract List<SheetInfo> getSheets() throws IOException;

    /**
     * Starts reading the given worksheet; any worksheet that was being read is no longer read
     *
     * @param index the 0-based index of the worksheet in {@link #getSheets()}
     */
    abstract void openSheet(int index) throws IOException;

    /**
     * Returns the next row of the worksheet that is being read, or null at its end; rows without cells may be left out
     */
    abstract Row nextRow() throws IOException;

    /**
     * Sets the value of a cell in a row, checking the column limit
     *
     * @param cells the cells of the row
     * @param col the 0-based column
     * @param value the value
     * @param row the 1-based row number, for the error message
     */
    protected final void setCell(ArrayList<Object> cells, int col, Object value, long row) {
        if (col >= limits.max_columns) {
            throw SpreadsheetLimits.limitError(String.format("row %d has a value in column %d, beyond the limit of %d "
                + "columns (max_columns)", row, col + 1, limits.max_columns));
        }
        while (cells.size() <= col) {
            cells.add(null);
        }
        cells.set(col, value);
    }

    /**
     * Returns the 0-based column index of a cell reference such as {@code "AB12"}, or -1 if it has no column letters
     *
     * @param ref the cell reference
     */
    static int getColumnIndex(String ref) {
        int col = 0;
        int i = 0;
        for (; i < ref.length(); ++i) {
            char c = ref.charAt(i);
            if (c >= 'A' && c <= 'Z') {
                col = col * 26 + (c - 'A' + 1);
            } else if (c >= 'a' && c <= 'z') {
                col = col * 26 + (c - 'a' + 1);
            } else {
                break;
            }
            if (col > SpreadsheetLimits.EXCEL_MAX_COLUMNS) {
                // larger than any valid column; checked against the limit by the caller
                return SpreadsheetLimits.EXCEL_MAX_COLUMNS;
            }
        }
        return i == 0 ? -1 : col - 1;
    }

    /**
     * Returns the letters of a 0-based column index, such as {@code "AB"} for 27
     *
     * @param col the 0-based column index
     */
    static String getColumnName(int col) {
        StringBuilder sb = new StringBuilder();
        int n = col + 1;
        while (n > 0) {
            int r = (n - 1) % 26;
            sb.insert(0, (char)('A' + r));
            n = (n - 1) / 26;
        }
        return sb.toString();
    }
}

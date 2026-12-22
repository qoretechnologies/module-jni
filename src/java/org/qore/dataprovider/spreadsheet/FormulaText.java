/*  FormulaText.java Copyright 2026 Qore Technologies, s.r.o.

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

import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * The text of the formulas of the cells, as the Excel and ODS data providers give it: A1 notation without the
 * leading {@code =}
 *
 * The text is only read and rewritten as text; no formula is parsed into a model, calculated or resolved, so a
 * formula that refers to another workbook or a function that does not exist reads nothing.
 */
final class FormulaText {
    // an A1 reference outside quotes and brackets: a cell, a range of whole columns or a range of whole rows; a
    // name that a ( or a ! follows is a function or a worksheet, and a reference is not part of a longer name
    private static final Pattern A1_REF = Pattern.compile(
        "(?<![A-Za-z0-9_.$])(?:"
        + "(\\$?)([A-Za-z]{1,3})(\\$?)([0-9]{1,7})"
        + "|(\\$?)([A-Za-z]{1,3}):(\\$?)([A-Za-z]{1,3})"
        + "|(\\$?)([0-9]{1,7}):(\\$?)([0-9]{1,7})"
        + ")(?![A-Za-z0-9_.(!])");

    // an ODF reference: [.B2], [$Sheet1.B2], [.B2:.B7]
    private static final Pattern ODF_REF = Pattern.compile("\\[\\$?([^\\]\\.]*)\\.\\$?([A-Z]+)\\$?([0-9]+)"
        + "(?::\\$?[^\\]\\.]*\\.\\$?([A-Z]+)\\$?([0-9]+))?\\]");

    // the reference of a cell that a moved formula refers to outside the worksheet
    private static final String REF_ERROR = "#REF!";

    private FormulaText() {
    }

    /**
     * Returns the A1 reference of a cell, such as {@code B5}
     *
     * @param row the 1-based row
     * @param col the 0-based column
     */
    static String reference(long row, int col) {
        return SheetSource.getColumnName(col) + row;
    }

    /**
     * Returns the formula of a cell of a shared formula: the formula of its first cell with each relative reference
     * moved by the cell's offset from it, as Excel moves them
     *
     * @param formula the formula of the first cell
     * @param rows the rows that the cell is below the first cell
     * @param cols the columns that the cell is right of the first cell
     */
    static String move(String formula, long rows, int cols) {
        if (rows == 0 && cols == 0) {
            return formula;
        }
        StringBuilder sb = new StringBuilder(formula.length() + 8);
        int i = 0;
        int n = formula.length();
        int seg = 0;
        while (i < n) {
            char c = formula.charAt(i);
            if (c == '"' || c == '\'' || c == '[') {
                // the text before the literal is moved; the literal is copied as it is
                moveSegment(sb, formula.substring(seg, i), rows, cols);
                int end = literalEnd(formula, i);
                sb.append(formula, i, end);
                i = end;
                seg = end;
                continue;
            }
            ++i;
        }
        moveSegment(sb, formula.substring(seg), rows, cols);
        return sb.toString();
    }

    // returns the index after the end of a string literal, a quoted worksheet name or a bracketed part
    private static int literalEnd(String f, int start) {
        char open = f.charAt(start);
        char close = open == '[' ? ']' : open;
        int i = start + 1;
        int depth = 1;
        while (i < f.length()) {
            char c = f.charAt(i);
            if (open == '[' && c == '[') {
                ++depth;
            } else if (c == close) {
                if (open != '[' && i + 1 < f.length() && f.charAt(i + 1) == close) {
                    // a doubled quote is a quote
                    i += 2;
                    continue;
                }
                if (--depth == 0) {
                    return i + 1;
                }
            }
            ++i;
        }
        return f.length();
    }

    // moves the references in text without literals
    private static void moveSegment(StringBuilder sb, String s, long rows, int cols) {
        Matcher m = A1_REF.matcher(s);
        int last = 0;
        while (m.find()) {
            sb.append(s, last, m.start());
            String moved;
            if (m.group(2) != null) {
                String c = moveColumn(m.group(1), m.group(2), cols);
                String r = moveRow(m.group(3), m.group(4), rows);
                moved = c == null || r == null ? REF_ERROR : c + r;
            } else if (m.group(6) != null) {
                String c1 = moveColumn(m.group(5), m.group(6), cols);
                String c2 = moveColumn(m.group(7), m.group(8), cols);
                moved = c1 == null || c2 == null ? REF_ERROR : c1 + ":" + c2;
            } else {
                String r1 = moveRow(m.group(9), m.group(10), rows);
                String r2 = moveRow(m.group(11), m.group(12), rows);
                moved = r1 == null || r2 == null ? REF_ERROR : r1 + ":" + r2;
            }
            sb.append(moved);
            last = m.end();
        }
        sb.append(s, last, s.length());
    }

    // returns a column moved unless it is absolute, or null if it is moved outside the worksheet
    private static String moveColumn(String abs, String letters, int cols) {
        if (!abs.isEmpty()) {
            return abs + letters;
        }
        int col = SheetSource.getColumnIndex(letters.toUpperCase()) + cols;
        if (col < 0 || col >= SpreadsheetLimits.EXCEL_MAX_COLUMNS) {
            return null;
        }
        return SheetSource.getColumnName(col);
    }

    // returns a row moved unless it is absolute, or null if it is moved outside the worksheet
    private static String moveRow(String abs, String digits, long rows) {
        if (!abs.isEmpty()) {
            return abs + digits;
        }
        long row = Long.parseLong(digits) + rows;
        if (row < 1 || row > SpreadsheetLimits.EXCEL_MAX_ROWS) {
            return null;
        }
        return Long.toString(row);
    }

    /**
     * Converts an ODF formula ({@code of:=SUM([.B2:.B7])}) to A1 notation ({@code SUM(B2:B7)}), as the ODS data
     * provider gives it
     */
    static String fromOdf(String formula) {
        String f = formula;
        int prefix = f.indexOf(":=");
        if (prefix >= 0 && prefix < 6) {
            f = f.substring(prefix + 2);
        } else if (f.startsWith("=")) {
            f = f.substring(1);
        }
        Matcher m = ODF_REF.matcher(f);
        StringBuilder sb = new StringBuilder();
        while (m.find()) {
            String sheet = m.group(1);
            String ref = m.group(2) + m.group(3);
            if (m.group(4) != null) {
                ref += ":" + m.group(4) + m.group(5);
            }
            if (!sheet.isEmpty()) {
                ref = sheet + "!" + ref;
            }
            m.appendReplacement(sb, Matcher.quoteReplacement(ref));
        }
        m.appendTail(sb);
        return sb.toString();
    }
}

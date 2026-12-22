/*  XlsSource.java Copyright 2026 Qore Technologies, s.r.o.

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
import java.io.IOException;
import java.util.ArrayList;
import java.util.List;

import org.apache.poi.hssf.usermodel.HSSFCell;
import org.apache.poi.hssf.usermodel.HSSFRow;
import org.apache.poi.hssf.usermodel.HSSFSheet;
import org.apache.poi.hssf.usermodel.HSSFWorkbook;
import org.apache.poi.ss.usermodel.CellType;
import org.apache.poi.ss.usermodel.DateUtil;
import org.apache.poi.ss.usermodel.FormulaError;

/**
 * The worksheets of an Excel 97-2003 (.xls) workbook, read from memory
 *
 * The binary format is read with Apache POI's HSSF API, which holds the workbook in memory; its size is bounded by
 * the size of the input ({@code max_size}) and by the format, which holds at most 65536 rows and 256 columns per
 * worksheet.
 */
final class XlsSource extends SheetSource {
    private final HSSFWorkbook wb;
    private final List<SheetInfo> sheets = new ArrayList<SheetInfo>();
    // the worksheet being read and the next row to read
    private HSSFSheet sheet;
    private int next_row;
    private int last_row;

    /**
     * Opens the workbook in the given bytes
     *
     * @throws Exception the data is not a valid .xls workbook
     */
    XlsSource(byte[] data, SpreadsheetLimits limits) throws Exception {
        super(limits);
        wb = new HSSFWorkbook(new ByteArrayInputStream(data));
        boolean ok = false;
        try {
            for (int i = 0, e = wb.getNumberOfSheets(); i < e; ++i) {
                sheets.add(new SheetInfo(wb.getSheetName(i), i, wb.isSheetHidden(i) || wb.isSheetVeryHidden(i)));
            }
            // the named ranges: not function names, and with a reference
            for (org.apache.poi.ss.usermodel.Name n : wb.getAllNames()) {
                String ref;
                try {
                    ref = n.isFunctionName() ? null : n.getRefersToFormula();
                } catch (RuntimeException ex) {
                    ref = null;
                }
                if (n.getNameName() != null && ref != null && !ref.isEmpty()) {
                    named_ranges.put(n.getNameName(), ref);
                }
            }
            ok = true;
        } finally {
            if (!ok) {
                wb.close();
            }
        }
    }

    @Override
    List<SheetInfo> getSheets() {
        return sheets;
    }

    @Override
    void openSheet(int index) {
        sheet = wb.getSheetAt(index);
        merged.clear();
        for (int i = 0, e = sheet.getNumMergedRegions(); i < e; ++i) {
            org.apache.poi.ss.util.CellRangeAddress r = sheet.getMergedRegion(i);
            merged.add(new int[] {r.getFirstRow(), r.getLastRow(), r.getFirstColumn(), r.getLastColumn()});
        }
        next_row = Math.max(0, sheet.getFirstRowNum());
        last_row = sheet.getLastRowNum();
    }

    @Override
    Row nextRow() throws IOException {
        if (sheet == null) {
            return null;
        }
        while (next_row <= last_row) {
            HSSFRow r = sheet.getRow(next_row++);
            if (r == null) {
                continue;
            }
            long number = r.getRowNum() + 1;
            ArrayList<Object> cells = new ArrayList<Object>();
            ArrayList<String> formulas = null;
            short last = r.getLastCellNum();
            for (int c = Math.max(0, r.getFirstCellNum()); c < last; ++c) {
                HSSFCell cell = r.getCell(c);
                if (cell == null) {
                    continue;
                }
                Object v = getValue(cell, cell.getCellType());
                if (v != null) {
                    setCell(cells, c, v, number);
                }
                if (read_formulas && cell.getCellType() == CellType.FORMULA) {
                    String f;
                    try {
                        f = cell.getCellFormula();
                    } catch (RuntimeException e) {
                        // a formula that POI cannot render has no text
                        f = null;
                    }
                    if (f != null && !f.isEmpty()) {
                        formulas = setFormula(formulas, c, f);
                    }
                }
            }
            return new Row(number, cells, formulas);
        }
        sheet = null;
        return null;
    }

    // returns the value of a cell of the given type; for a formula, the cached value
    private static Object getValue(HSSFCell cell, CellType type) {
        switch (type) {
            case NUMERIC:
                if (DateUtil.isCellDateFormatted(cell)) {
                    return cell.getLocalDateTimeCellValue();
                }
                return cell.getNumericCellValue();
            case STRING:
                return cell.getStringCellValue();
            case BOOLEAN:
                return cell.getBooleanCellValue();
            case ERROR: {
                byte code = cell.getErrorCellValue();
                String text;
                try {
                    text = FormulaError.forInt(code).getString();
                } catch (IllegalArgumentException e) {
                    text = "#ERROR(" + code + ")";
                }
                return new CellError(text);
            }
            case FORMULA:
                return getValue(cell, cell.getCachedFormulaResultType());
            default:
                return null;
        }
    }

    @Override
    public void close() throws IOException {
        sheet = null;
        wb.close();
    }
}

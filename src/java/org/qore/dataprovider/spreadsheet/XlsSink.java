/*  XlsSink.java Copyright 2026 Qore Technologies, s.r.o.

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
import java.time.LocalDateTime;

import org.apache.poi.hssf.usermodel.HSSFCell;
import org.apache.poi.hssf.usermodel.HSSFRow;
import org.apache.poi.hssf.usermodel.HSSFSheet;
import org.apache.poi.hssf.usermodel.HSSFWorkbook;
import org.apache.poi.ss.usermodel.CellStyle;
import org.qore.dataprovider.format.SpreadsheetFormatCode;

/**
 * Writes an Excel 97-2003 (.xls) workbook to memory with Apache POI's HSSF API
 *
 * HSSF holds the whole workbook in memory until it is written.  The size of each value in the binary format is
 * counted as it is added, and the workbook is refused with {@code SPREADSHEET-LIMIT-ERROR} as soon as the count
 * exceeds {@code max_size}, so the memory held stays proportional to the limit.
 */
final class XlsSink extends SheetSink {
    // the counted size of a cell record without its text, and of a row record
    private static final int CELL_SIZE = 16;
    private static final int ROW_SIZE = 20;

    private final HSSFWorkbook wb;
    private final CellStyle date_style;
    private final BoundedOutputStream.Budget budget;
    private HSSFSheet sheet;
    private int rownum;
    // the format code and the cell style of each column of the current worksheet; null if it has none
    private SpreadsheetFormatCode[] codes;
    private CellStyle[] styles;
    // the cell style of each format code, which worksheets share
    private final java.util.HashMap<String, CellStyle> code_styles = new java.util.HashMap<String, CellStyle>();

    XlsSink(SpreadsheetLimits limits) {
        super(limits);
        budget = new BoundedOutputStream.Budget(limits.max_size, "Excel 97-2003 workbook");
        wb = new HSSFWorkbook();
        boolean ok = false;
        try {
            date_style = wb.createCellStyle();
            date_style.setDataFormat(wb.createDataFormat().getFormat("yyyy-mm-dd hh:mm:ss"));
            ok = true;
        } finally {
            if (!ok) {
                close();
            }
        }
    }

    @Override
    long maxRows() {
        return SpreadsheetLimits.XLS_MAX_ROWS;
    }

    @Override
    int maxColumns() {
        return SpreadsheetLimits.XLS_MAX_COLUMNS;
    }

    @Override
    void startSheet(String name, int columns, SpreadsheetFormatCode[] codes) {
        sheet = wb.createSheet(name);
        rownum = 0;
        this.codes = codes;
        styles = null;
        if (codes != null) {
            styles = new CellStyle[codes.length];
            for (int i = 0; i < codes.length; ++i) {
                SpreadsheetFormatCode code = codes[i];
                if (code == null) {
                    continue;
                }
                CellStyle style = code_styles.get(code.getCode());
                if (style == null) {
                    style = wb.createCellStyle();
                    style.setDataFormat(wb.createDataFormat().getFormat(code.getCode()));
                    code_styles.put(code.getCode(), style);
                }
                styles[i] = style;
            }
        }
    }

    @Override
    void writeRow(Object[] values) {
        budget.add(ROW_SIZE);
        HSSFRow row = sheet.createRow(rownum++);
        for (int i = 0; i < values.length; ++i) {
            Object v = values[i];
            if (v == null) {
                continue;
            }
            // a string is held as UTF-16 in the shared string table
            budget.add(CELL_SIZE + (v instanceof String ? 2L * ((String)v).length() : 0));
            HSSFCell cell = row.createCell(i);
            if (v instanceof String) {
                cell.setCellValue((String)v);
            } else if (v instanceof Long) {
                cell.setCellValue((double)(Long)v);
            } else if (v instanceof Double) {
                cell.setCellValue((Double)v);
            } else if (v instanceof Boolean) {
                cell.setCellValue((Boolean)v);
            } else {
                cell.setCellValue((LocalDateTime)v);
                cell.setCellStyle(date_style);
            }
            if (shows(code(codes, i), v)) {
                cell.setCellStyle(styles[i]);
            }
        }
    }

    @Override
    byte[] finish() throws IOException {
        BoundedOutputStream out = new BoundedOutputStream(limits.max_size, "Excel 97-2003 workbook written");
        wb.write(out);
        return out.toByteArray();
    }

    @Override
    public void close() {
        try {
            wb.close();
        } catch (IOException e) {
            // the workbook is in memory
        }
    }
}

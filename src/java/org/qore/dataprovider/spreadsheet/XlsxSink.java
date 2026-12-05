/*  XlsxSink.java Copyright 2026 Qore Technologies, s.r.o.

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
import java.io.InputStream;
import java.time.LocalDateTime;
import java.util.zip.DeflaterOutputStream;
import java.util.zip.InflaterInputStream;

import org.apache.poi.ss.usermodel.CellStyle;
import org.qore.dataprovider.format.SpreadsheetFormatCode;
import org.apache.poi.xssf.streaming.SXSSFCell;
import org.apache.poi.xssf.streaming.SXSSFRow;
import org.apache.poi.xssf.streaming.SXSSFSheet;
import org.apache.poi.xssf.streaming.SXSSFWorkbook;
import org.apache.poi.xssf.streaming.SheetDataWriter;
import org.apache.poi.xssf.streaming.StreamingSheetWriter;

/**
 * Writes an Excel 2007+ (.xlsx) workbook to memory with Apache POI's streaming API (SXSSF)
 *
 * SXSSF keeps a window of rows in memory and writes the others to each worksheet's XML; this writer keeps that XML
 * compressed in memory instead of in the temporary files that SXSSF uses by default, and writes the workbook with
 * {@code writeAvoidingTempFiles()}, so no file is created.  The compressed worksheet data and the workbook written
 * each count against {@code max_size}.
 */
final class XlsxSink extends SheetSink {
    // the rows that SXSSF keeps in memory before it writes them to the worksheet XML
    private static final int ROW_WINDOW = 100;

    private final InMemoryWorkbook wb;
    private final CellStyle date_style;
    private SXSSFSheet sheet;
    private int rownum;
    // the format code and the cell style of each column of the current worksheet; null if it has none
    private SpreadsheetFormatCode[] codes;
    private CellStyle[] styles;
    // the cell style of each format code, which worksheets share
    private final java.util.HashMap<String, CellStyle> code_styles = new java.util.HashMap<String, CellStyle>();

    XlsxSink(SpreadsheetLimits limits) {
        super(limits);
        wb = new InMemoryWorkbook(new BoundedOutputStream.Budget(limits.max_size,
            "compressed worksheet data of the Excel workbook"));
        boolean ok = false;
        try {
            date_style = wb.createCellStyle();
            date_style.setDataFormat(wb.createDataFormat().getFormat("yyyy-mm-dd hh:mm:ss"));
            ok = true;
        } finally {
            if (!ok) {
                closeQuietly();
            }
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
        SXSSFRow row = sheet.createRow(rownum++);
        for (int i = 0; i < values.length; ++i) {
            Object v = values[i];
            if (v == null) {
                continue;
            }
            SXSSFCell cell = row.createCell(i);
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
        BoundedOutputStream out = new BoundedOutputStream(limits.max_size, "Excel workbook written");
        wb.writeAvoidingTempFiles(out);
        return out.toByteArray();
    }

    private void closeQuietly() {
        try {
            wb.close();
        } catch (IOException e) {
            // the workbook is in memory
        }
    }

    @Override
    public void close() {
        closeQuietly();
    }

    /** An SXSSF workbook whose worksheet data is kept compressed in memory */
    private static final class InMemoryWorkbook extends SXSSFWorkbook {
        private final BoundedOutputStream.Budget budget;

        InMemoryWorkbook(BoundedOutputStream.Budget budget) {
            // a new workbook, the row window, no compression of temporary files (there are none), inline strings
            super(null, ROW_WINDOW, false, false);
            this.budget = budget;
        }

        @Override
        protected SheetDataWriter createSheetDataWriter() throws IOException {
            return InMemorySheetWriter.create(budget);
        }
    }

    /** The XML of a worksheet, compressed in memory */
    private static final class InMemorySheetWriter extends StreamingSheetWriter {
        private final BoundedOutputStream buf;
        private final DeflaterOutputStream deflater;

        static InMemorySheetWriter create(BoundedOutputStream.Budget budget) throws IOException {
            BoundedOutputStream buf = new BoundedOutputStream(budget);
            return new InMemorySheetWriter(buf, new DeflaterOutputStream(buf));
        }

        private InMemorySheetWriter(BoundedOutputStream buf, DeflaterOutputStream deflater) throws IOException {
            super(deflater);
            this.buf = buf;
            this.deflater = deflater;
        }

        /** Returns the worksheet XML written; no row is written after it is called */
        @Override
        public InputStream getWorksheetXMLInputStream() throws IOException {
            _out.flush();
            deflater.finish();
            return new InflaterInputStream(buf.getInputStream());
        }
    }
}

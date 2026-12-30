// Copyright 2026 Qore Technologies, s.r.o. MIT license.
package org.qore.dataprovider.excel;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.time.ZonedDateTime;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.Comparator;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.regex.Pattern;

import org.apache.poi.ss.SpreadsheetVersion;
import org.apache.poi.ss.usermodel.CellStyle;
import org.apache.poi.ss.usermodel.CellType;
import org.apache.poi.ss.util.AreaReference;
import org.apache.poi.ss.util.CellRangeAddress;
import org.apache.poi.ss.util.CellReference;
import org.apache.poi.xssf.usermodel.XSSFCell;
import org.apache.poi.xssf.usermodel.XSSFClientAnchor;
import org.apache.poi.xssf.usermodel.XSSFDrawing;
import org.apache.poi.xssf.usermodel.XSSFName;
import org.apache.poi.xssf.usermodel.XSSFRow;
import org.apache.poi.xssf.usermodel.XSSFShape;
import org.apache.poi.xssf.usermodel.XSSFSheet;
import org.apache.poi.xssf.usermodel.XSSFTable;
import org.apache.poi.xssf.usermodel.XSSFTableColumn;
import org.apache.poi.xssf.usermodel.XSSFWorkbook;
import org.openxmlformats.schemas.spreadsheetml.x2006.main.STCellType;
import org.qore.jni.Hash;

/** Discovers workbook names and Excel tables, and fills a private copy of a template. */
public final class ExcelTemplate {
    private static final Pattern SINGLE_CELL = Pattern.compile(
            "(?:'(?:[^']|'')+'|[^'!\\[\\]:]+)!\\$[A-Za-z]{1,3}\\$[1-9][0-9]{0,6}");
    private final Set<String> targetNames = new HashSet<>();
    private final Set<XSSFCell> namedCells = new HashSet<>();
    private final XSSFWorkbook book;
    private final Map<String, XSSFCell> cells = new LinkedHashMap<>();
    private final Map<String, XSSFTable> tables = new LinkedHashMap<>();
    private final Map<String, Object> targets = new LinkedHashMap<>();

    private ExcelTemplate(XSSFWorkbook book) {
        this.book = book;
        require("application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml"
                .equals(book.getPackagePart().getContentType()), "expected an ordinary .xlsx workbook");
        require(!book.isStructureLocked(), "protected workbook structure");
        for (int i = 0; i < book.getNumberOfSheets(); ++i) {
            XSSFSheet sheet = book.getSheetAt(i);
            for (XSSFTable table : sheet.getTables()) {
                discoverTable(sheet, table);
            }
        }
        for (XSSFName name : book.getAllNames()) {
            discoverCell(name);
        }
    }

    public static Hash inspect(byte[] data) throws IOException {
        try (XSSFWorkbook book = new XSSFWorkbook(new ByteArrayInputStream(data))) {
            ExcelTemplate template = new ExcelTemplate(book);
            Hash result = new Hash();
            result.put("targets", template.targets);
            result.put("value_types", new String[]{"string", "number", "boolean", "date", "blank"});
            return result;
        }
    }

    public static Hash fill(byte[] data, Map<String, Object> mappings) throws IOException {
        try (XSSFWorkbook book = new XSSFWorkbook(new ByteArrayInputStream(data))) {
            ExcelTemplate template = new ExcelTemplate(book);
            int count = template.apply(mappings);
            book.setForceFormulaRecalculation(true);
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            book.write(out);
            Hash result = new Hash();
            result.put("data", out.toByteArray());
            result.put("record_count", count);
            return result;
        }
    }

    private static void require(boolean ok, String message) {
        if (!ok) {
            throw new IllegalArgumentException(message);
        }
    }

    private void addTarget(String name, Hash info) {
        require(targetNames.add(name.toLowerCase(Locale.ROOT)), "ambiguous target: " + name);
        targets.put(name, info);
    }

    private static Hash describe(String kind, XSSFSheet sheet, String address) {
        Hash info = new Hash();
        info.put("kind", kind);
        info.put("sheet", sheet.getSheetName());
        info.put("address", address);
        return info;
    }

    private void discoverTable(XSSFSheet sheet, XSSFTable table) {
        String name = table.getDisplayName();
        require(name != null && !name.isEmpty(), "missing table name");
        CellRangeAddress area = CellRangeAddress.valueOf(table.getCTTable().getRef());
        require(!sheet.getProtect(), "protected target sheet: " + sheet.getSheetName());
        require(table.getHeaderRowCount() == 1 && table.getTotalsRowCount() == 0
                && area.getLastRow() > area.getFirstRow(), "expected headers and a sample data row: " + name);
        for (XSSFTable other : tables.values()) {
            require(sheet != other.getXSSFSheet() || !area.intersects(CellRangeAddress.valueOf(other.getCTTable().getRef())),
                    "overlapping tables: " + name + " and " + other.getDisplayName());
        }
        for (CellRangeAddress merged : sheet.getMergedRegions()) {
            require(!area.intersects(merged), "merged cells in table: " + name);
        }
        Set<String> unique = new HashSet<>();
        List<String> columns = new ArrayList<>();
        for (XSSFTableColumn column : table.getColumns()) {
            String label = column.getName();
            require(label != null && !label.isEmpty() && unique.add(label.toLowerCase(Locale.ROOT)),
                    "missing or ambiguous column in table " + name);
            columns.add(label);
        }
        require(columns.size() == area.getLastColumn() - area.getFirstColumn() + 1, "invalid columns: " + name);
        for (int i = area.getFirstRow() + 1; i <= area.getLastRow(); i++) {
            XSSFRow row = sheet.getRow(i);
            if (row == null) {
                continue;
            }
            for (int col = area.getFirstColumn(); col <= area.getLastColumn(); col++) {
                XSSFCell cell = row.getCell(col);
                require(cell == null || cell.getCellType() != CellType.FORMULA, "formula in writable table: " + name);
            }
        }
        for (var col : table.getCTTable().getTableColumns().getTableColumnList()) {
            require(!col.isSetCalculatedColumnFormula() && !col.isSetXmlColumnPr(),
                    "calculated or XML-mapped column in table: " + name);
        }
        Hash info = describe("table", sheet, area.formatAsString());
        info.put("columns", columns.toArray(new String[0]));
        addTarget(name, info);
        tables.put(name, table);
    }

    private void discoverCell(XSSFName name) {
        String key = name.getNameName();
        String formula = name.getRefersToFormula();
        // Keep print areas, expressions and multi-cell names in the workbook.
        if (key.startsWith("_xlnm.") || formula == null || !SINGLE_CELL.matcher(formula).matches()) {
            return;
        }
        CellReference ref = new CellReference(formula);
        XSSFSheet sheet = book.getSheet(ref.getSheetName());
        require(sheet != null, "missing worksheet for name: " + key);
        XSSFRow row = sheet.getRow(ref.getRow());
        XSSFCell cell = row == null ? null : row.getCell(ref.getCol());
        // Formula cells are calculated outputs, including a named total below a table.
        if (cell != null && cell.getCellType() == CellType.FORMULA) {
            return;
        }
        require(!sheet.getProtect(), "protected target sheet: " + sheet.getSheetName());
        for (CellRangeAddress merged : sheet.getMergedRegions()) {
            require(!merged.isInRange(ref.getRow(), ref.getCol()) ||
                    (merged.getFirstRow() == ref.getRow() && merged.getFirstColumn() == ref.getCol()),
                    "name points inside a merged cell: " + key);
        }
        for (XSSFTable table : tables.values()) {
            require(sheet != table.getXSSFSheet() || !CellRangeAddress.valueOf(table.getCTTable().getRef())
                    .isInRange(ref.getRow(), ref.getCol()), "named cell overlaps table: " + key);
        }
        if (row == null) {
            row = sheet.createRow(ref.getRow());
        }
        if (cell == null) {
            cell = row.createCell(ref.getCol());
        }
        require(namedCells.add(cell), "overlapping named cells: " + key);
        addTarget(key, describe("cell", sheet, cell.getAddress().formatAsString()));
        cells.put(key, cell);
    }

    private int apply(Map<String, Object> mappings) {
        require(mappings != null, "mappings are required");
        for (String name : targets.keySet()) {
            require(mappings.containsKey(name), "missing target: " + name);
        }
        for (String name : mappings.keySet()) {
            require(targets.containsKey(name), "unknown target: " + name);
        }
        for (Map.Entry<String, XSSFCell> entry : cells.entrySet()) {
            setValue(entry.getValue(), mappings.get(entry.getKey()), entry.getKey());
        }
        // Fill lower tables first so their original addresses remain valid until each has been written.
        List<XSSFTable> ordered = new ArrayList<>(tables.values());
        ordered.sort(Comparator.comparingInt(XSSFTable::getStartRowIndex).reversed());
        int count = 0;
        for (XSSFTable table : ordered) {
            Object value = mappings.get(table.getDisplayName());
            if (value instanceof Object[]) {
                value = Arrays.asList((Object[]) value);
            }
            require(value instanceof List, "expected a list of rows: " + table.getDisplayName());
            List<?> rows = (List<?>) value;
            writeRows(table, rows);
            count += rows.size();
        }
        return count;
    }

    private static void setValue(XSSFCell cell, Object value, String target) {
        // XSSFCell.setCellValue() keeps the type and the text of a cell with an inline string, which readers show
        // instead of the new value; a blank cell keeps only its style
        if (cell.getCTCell().getT() == STCellType.INLINE_STR || cell.getCTCell().isSetIs()) {
            cell.setBlank();
        }
        if (value == null) {
            cell.setBlank();
        } else if (value instanceof String) {
            cell.setCellValue((String) value);
        } else if (value instanceof Boolean) {
            cell.setCellValue((Boolean) value);
        } else if (value instanceof Number && Double.isFinite(((Number) value).doubleValue())) {
            cell.setCellValue(((Number) value).doubleValue());
        } else if (value instanceof ZonedDateTime) {
            cell.setCellValue(((ZonedDateTime) value).toLocalDateTime());
        } else {
            throw new IllegalArgumentException("expected text, a number, boolean, date or null for " + target);
        }
    }

    private void writeRows(XSSFTable table, List<?> records) {
        XSSFSheet sheet = table.getXSSFSheet();
        int header = table.getStartRowIndex(), oldEnd = table.getEndRowIndex();
        int firstCol = table.getStartColIndex(), lastCol = table.getEndColIndex();
        int newEnd = Math.addExact(header, Math.max(1, records.size()));
        XSSFRow sample = sheet.getRow(header + 1);
        List<CellStyle> styles = new ArrayList<>();
        for (int c = firstCol; c <= lastCol; c++) {
            XSSFCell cell = sample == null ? null : sample.getCell(c);
            styles.add(cell == null ? null : cell.getCellStyle());
        }
        if (newEnd > oldEnd) {
            grow(sheet, oldEnd, newEnd - oldEnd);
        }
        List<XSSFTableColumn> columns = table.getColumns();
        for (int i = header + 1; i <= Math.max(oldEnd, newEnd); i++) {
            XSSFRow row = sheet.getRow(i);
            if (row == null) {
                row = sheet.createRow(i);
            }
            if (i > oldEnd && sample != null) {
                row.setHeight(sample.getHeight());
            }
            Map<?, ?> record = Collections.emptyMap();
            boolean hasRecord = i - header <= records.size();
            if (hasRecord) {
                Object obj = records.get(i - header - 1);
                require(obj instanceof Map, "expected a row mapping in " + table.getDisplayName());
                record = (Map<?, ?>) obj;
                require(record.size() == columns.size(), "wrong columns in " + table.getDisplayName() + " row " + (i - header));
            }
            for (int c = firstCol; c <= lastCol; c++) {
                String label = columns.get(c - firstCol).getName();
                require(!hasRecord || record.containsKey(label), "missing column " + label + " in " + table.getDisplayName());
                XSSFCell cell = row.getCell(c);
                if (cell == null) {
                    cell = row.createCell(c);
                }
                if (i > oldEnd) {
                    cell.setCellStyle(styles.get(c - firstCol));
                }
                setValue(cell, record.get(label), table.getDisplayName() + "." + label);
            }
        }
        resize(table, header, newEnd);
    }

    private static void resize(XSSFTable table, int header, int end) {
        table.setArea(new AreaReference(new CellReference(header, table.getStartColIndex()),
                new CellReference(end, table.getEndColIndex()), SpreadsheetVersion.EXCEL2007));
    }

    private static void grow(XSSFSheet sheet, int oldEnd, int extra) {
        int last = sheet.getLastRowNum();
        require((long) Math.max(last, oldEnd) + extra < SpreadsheetVersion.EXCEL2007.getMaxRows(),
                "table growth exceeds the worksheet row limit");
        for (CellRangeAddress m : sheet.getMergedRegions()) {
            require(!(m.getFirstRow() <= oldEnd && oldEnd < m.getLastRow()), "table growth splits a merged region");
        }
        for (XSSFTable t : sheet.getTables()) {
            require(!(t.getStartRowIndex() <= oldEnd && oldEnd < t.getEndRowIndex()), "table growth splits another table");
        }
        // POI's row shifter does not update data-validation formulas or worksheet filters.
        require(sheet.getDataValidations().isEmpty() && !sheet.getCTWorksheet().isSetAutoFilter()
                && sheet.getPivotTables().isEmpty(), "table growth on a sheet with validation, filters or pivots");
        XSSFDrawing drawing = sheet.getDrawingPatriarch();
        if (drawing != null) {
            for (XSSFShape shape : drawing.getShapes()) {
                if (shape.getAnchor() instanceof XSSFClientAnchor) {
                    XSSFClientAnchor anchor = (XSSFClientAnchor) shape.getAnchor();
                    require(anchor.getRow2() <= oldEnd, "table growth would move a drawing");
                }
            }
        }
        // References and merged regions can point below the last populated row.
        // POI iterates the existing rows and updates formulas and names across the workbook.
        int lastMovable = SpreadsheetVersion.EXCEL2007.getLastRowIndex() - extra;
        if (oldEnd < lastMovable) {
            sheet.shiftRows(oldEnd + 1, lastMovable, extra);
            for (XSSFTable t : sheet.getTables()) {
                if (t.getStartRowIndex() > oldEnd) {
                    resize(t, t.getStartRowIndex() + extra, t.getEndRowIndex() + extra);
                }
            }
        }
    }
}

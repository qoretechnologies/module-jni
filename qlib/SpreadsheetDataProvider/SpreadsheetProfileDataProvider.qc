# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore SpreadsheetProfileDataProvider class definition

/*  SpreadsheetProfileDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Contains all public definitions in the SpreadsheetDataProvider module
public namespace SpreadsheetDataProvider {
#! A worksheet read by @ref SpreadsheetProfileDataProvider::readStrictSheetGrid()
/** All positions are counted from 0.

    @since SpreadsheetDataProvider 1.6
*/
public hashdecl StrictSheetGrid {
    #! The format: \c "xlsx" or \c "ods"
    string format;

    #! The name of the worksheet
    string name;

    #! The number of columns up to the last one with a value or an error
    int column_count;

    #! The number of rows after the header row up to the last one with a value or an error, blank rows included
    int row_count;

    #! The rows from the header row on; blank rows are left out
    /** Each row has \c row, its position, and \c cells, the list of its cells; empty cells are left out.  Each cell has
        \c col, its position, and either \c value or \c error; a cell with an \c error can have \c text and
        \c cached_value, see @ref spreadsheetdataprovider_strict; if asked for, also what its number format tells, see
        @ref spreadsheetdataprovider_strict_formats
    */
    list<hash<auto>> rows;

    #! The positions of the hidden rows from the header row to the last row
    list<int> hidden_rows;

    #! The positions of the hidden columns up to the last column
    list<int> hidden_columns;

    #! The first 1000 merged ranges that touch the header row or the data, in the order of their positions
    list<hash<TabularCellRange>> merged;

    #! @ref True if there are more merged ranges than the list has
    bool more_merged;

    #! With chosen columns, the other ones that have a value, a formula or an error after the header row
    /** The ranges are in the order of their positions and do not touch each other; the list is empty if there are none.
        @ref nothing "NOTHING" if all columns are read; see @ref spreadsheetdataprovider_strict_wide
    */
    *list<hash<StrictSheetRange>> other_columns;
}

#! The header row of a worksheet read by @ref SpreadsheetProfileDataProvider::readSheetHeadings()
/** All positions are counted from 0.

    @since SpreadsheetDataProvider 1.6
*/
public hashdecl StrictSheetHeadings {
    #! The format: \c "xlsx" or \c "ods"
    string format;

    #! The name of the worksheet
    string name;

    #! The position of the header row
    int row;

    #! The number of columns up to the last one with a value or an error in the header row
    int column_count;

    #! The cells of the header row, as those of @ref StrictSheetGrid::rows
    list<hash<auto>> cells;
}

#! Rows or columns next to each other
/** @since SpreadsheetDataProvider 1.6
*/
public hashdecl StrictSheetRange {
    #! The position of the first one, from 0
    int first;

    #! The position of the last one
    int last;
}

#! Where the cells of a worksheet are, as given by @ref SpreadsheetProfileDataProvider::readSheetLayout()
/** All positions are counted from 0.  Each list has at most 1000 entries in the order of the positions.

    @since SpreadsheetDataProvider 1.6
*/
public hashdecl StrictSheetLayout {
    #! The format: \c "xlsx" or \c "ods"
    string format;

    #! The name of the worksheet
    string name;

    #! The number of rows from the first row of the worksheet up to the last one with a value or an error
    int row_count;

    #! The number of columns up to the last one with a value or an error
    int column_count;

    #! The hidden rows up to the last row with a value or an error
    list<hash<StrictSheetRange>> hidden_rows;

    #! @ref True if there are more hidden rows than the list has
    bool more_hidden_rows;

    #! The hidden columns up to the last column with a value or an error
    list<hash<StrictSheetRange>> hidden_columns;

    #! @ref True if there are more hidden columns than the list has
    bool more_hidden_columns;

    #! The merged ranges that start in the rows and columns with values or errors
    list<hash<TabularCellRange>> merged;

    #! @ref True if there are more merged ranges than the list has
    bool more_merged;
}

#! Profiles a spreadsheet given as data: describes each worksheet's layout and column types
/** Reads every worksheet of an \c .xlsx, \c .xls or \c .ods spreadsheet given as data as raw cells, including hidden
    worksheets, merged ranges, formula text and named ranges, and profiles it with
    @ref DataProvider::TabularProfiler "TabularProfiler", as the ExcelDataProvider module's \c profile action does.

    The spreadsheet is given as data only: the \c path option of the request is refused with
    \c SPREADSHEET-OPTION-ERROR, as the provider reads no file or location.  The spreadsheet is read with the default
    limits (see @ref spreadsheetdataprovider_limits), and the cells kept for all worksheets (the first \c max_rows
    rows of each) are at most 10000000; more raise \c SPREADSHEET-LIMIT-ERROR.
*/
public class SpreadsheetProfileDataProvider inherits AbstractTabularProfileDataProvider {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "profile",
            "desc": "Profiles a spreadsheet given as data: describes each worksheet's header, data region, totals "
                "rows, and column types",
            "type": "SpreadsheetProfileDataProvider",
            "supports_request": True,
        };
    }

    #! Creates the object
    constructor(*hash<auto> options) : AbstractTabularProfileDataProvider(options) {
    }

    #! Returns data provider static info
    hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Reads a spreadsheet as a raw grid of cells
    /** @param content the spreadsheet content
        @param max_rows the maximum number of rows read per worksheet

        @return the raw grid of every worksheet

        @throw SPREADSHEET-OPTION-ERROR \a max_rows is not positive
        @throw SPREADSHEET-FORMAT-ERROR \a content is not a valid spreadsheet
        @throw SPREADSHEET-LIMIT-ERROR the spreadsheet exceeds the configured limits

        @since SpreadsheetDataProvider 1.2
    */
    static hash<TabularWorkbookGrid> readWorkbookGrid(binary content, int max_rows) {
        string reader = SpreadsheetBridge::call("open-reader", NOTHING, {
            "data": content,
            "limits": SpreadsheetOptions::getLimits({}),
        });
        on_exit SpreadsheetBridge::call("close-reader", reader);
        return TabularProfiler::gridFromHash(SpreadsheetBridge::call("grid", reader, {"max_rows": max_rows}));
    }

    #! Reads one worksheet for a program that processes its values, and marks each value that cannot be taken as it is
    /** @par Example:
        @code{.py}
hash<StrictSheetGrid> grid = SpreadsheetProfileDataProvider::readStrictSheetGrid(content, "Orders", {
    "max_size": 5 * 1024 * 1024,
});
if (grid.hidden_rows || grid.hidden_columns || grid.merged) {
    throw "ORDER-ERROR", "the worksheet has hidden or merged cells";
}
foreach hash<auto> row in (grid.rows) {
    foreach hash<auto> cell in (row.cells) {
        if (exists cell.error) {
            printf("row %d, column %d: %s\n", row.row + 1, cell.col + 1, cell.error);
        }
    }
}
        @endcode

        See @ref spreadsheetdataprovider_strict for the errors of cells, the limits and the reasons of a refusal.

        @param content the \c .xlsx or \c .ods spreadsheet
        @param sheet the name of the worksheet; if not given, the spreadsheet must have exactly one visible worksheet
        @param limits the limits and the header row:
        - \c max_size: the largest spreadsheet in bytes (default and maximum: 32 MiB)
        - \c max_uncompressed_size: the most bytes of all unpacked parts together, with the repeated cells of an
          \c .ods worksheet (default: 32 MiB, maximum: 128 MiB)
        - \c max_rows: the most rows after the header row (default and maximum: 10000)
        - \c max_columns: the most columns (default and maximum: 100)
        - \c max_cells: the most cells after the header row that are not empty (default and maximum: 1000000)
        - \c header_row: the position of the header row from 0 (default: 0); the rows before it are not returned
        @param formats if @ref True, each cell with a number, a date or a time also tells how its number format shows it;
        see @ref spreadsheetdataprovider_strict_formats
        @param columns the columns to read, if not all: positions from 0 to 511, and hashes with the positions \c first
        and \c last; together at most \c max_columns; see @ref spreadsheetdataprovider_strict_wide

        @return the worksheet; the caller must check \c hidden_rows, \c hidden_columns and \c merged, as cells of
        hidden and merged ranges are returned like all others; with \a columns, also \c other_columns, as the content of
        the other columns is left out without an error

        @throw SPREADSHEET-STRICT-ERROR the spreadsheet is refused; the exception's argument is a hash with the
        \c reason
        @throw SPREADSHEET-FORMAT-ERROR \a content is not a valid \c .xlsx or \c .ods spreadsheet
        @throw SPREADSHEET-OPTION-ERROR a limit is unknown or not valid, or the choice of columns is not valid

        @since SpreadsheetDataProvider 1.6
    */
    static hash<StrictSheetGrid> readStrictSheetGrid(binary content, *string sheet, *hash<auto> limits,
            bool formats = False, *list<auto> columns) {
        hash<auto> grid = SpreadsheetBridge::call("strict-sheet", NOTHING, {
            "data": content,
            "sheet": sheet,
            "limits": limits,
            "formats": formats,
            "columns": columns,
        });
        *list<auto> chosen = remove grid.columns;
        grid.rows = (map ("row": $1.row, "cells": SpreadsheetProfileDataProvider::getStrictCells($1, chosen)),
            grid.rows);
        return new hash<StrictSheetGrid>(grid);
    }

    #! Reads the header row of one worksheet, which can have up to 512 columns
    /** @par Example:
        @code{.py}
hash<StrictSheetHeadings> h = SpreadsheetProfileDataProvider::readSheetHeadings(content, "Orders");
list<int> columns = map $1.col, h.cells, $1.value == "Order" || $1.value == "Amount";
hash<StrictSheetGrid> grid = SpreadsheetProfileDataProvider::readStrictSheetGrid(content, "Orders", NOTHING, False,
    columns);
        @endcode

        The names are given as the file has them: nothing is trimmed, compared or made unique.  See
        @ref spreadsheetdataprovider_strict_wide.

        @param content the \c .xlsx or \c .ods spreadsheet
        @param sheet the name of the worksheet; if not given, the spreadsheet must have exactly one visible worksheet
        @param limits \c max_size, \c max_uncompressed_size and \c header_row as for @ref readStrictSheetGrid(), and:
        - \c max_columns: the most columns (default and maximum: 512)
        - \c max_heading_size: the most bytes of all texts in the row together, in UTF-8 (default and maximum: 65536)

        @return the header row

        @throw SPREADSHEET-STRICT-ERROR the spreadsheet is refused; the exception's argument is a hash with the
        \c reason
        @throw SPREADSHEET-FORMAT-ERROR \a content is not a valid \c .xlsx or \c .ods spreadsheet
        @throw SPREADSHEET-OPTION-ERROR a limit is unknown or not valid

        @since SpreadsheetDataProvider 1.6
    */
    static hash<StrictSheetHeadings> readSheetHeadings(binary content, *string sheet, *hash<auto> limits) {
        hash<auto> h = SpreadsheetBridge::call("strict-headings", NOTHING, {
            "data": content,
            "sheet": sheet,
            "limits": limits,
        });
        return <StrictSheetHeadings>{
            "format": h.format,
            "name": h.name,
            "row": limits.header_row ?? 0,
            "column_count": h.column_count,
            "cells": h.rows ? SpreadsheetProfileDataProvider::getStrictCells(h.rows[0]) : (),
        };
    }

    #! Tells where one worksheet has cells, hidden rows and columns and merged ranges, without the values of the cells
    /** @par Example:
        @code{.py}
hash<StrictSheetLayout> l = SpreadsheetProfileDataProvider::readSheetLayout(content, "Orders");
printf("%d rows, %d columns, hidden: %y, merged: %y\n", l.row_count, l.column_count,
    l.hidden_rows || l.hidden_columns, exists l.merged[0]);
        @endcode

        See @ref spreadsheetdataprovider_strict_wide.

        @param content the \c .xlsx or \c .ods spreadsheet
        @param sheet the name of the worksheet; if not given, the spreadsheet must have exactly one visible worksheet
        @param limits \c max_size and \c max_uncompressed_size as for @ref readStrictSheetGrid()

        @return the layout

        @throw SPREADSHEET-STRICT-ERROR the spreadsheet is refused; the exception's argument is a hash with the
        \c reason
        @throw SPREADSHEET-FORMAT-ERROR \a content is not a valid \c .xlsx or \c .ods spreadsheet
        @throw SPREADSHEET-OPTION-ERROR a limit is unknown or not valid

        @since SpreadsheetDataProvider 1.6
    */
    static hash<StrictSheetLayout> readSheetLayout(binary content, *string sheet, *hash<auto> limits) {
        return new hash<StrictSheetLayout>(SpreadsheetBridge::call("strict-layout", NOTHING, {
            "data": content,
            "sheet": sheet,
            "limits": limits,
        }));
    }

    #! Returns the cells of a row of a strict grid from its values by column, or by chosen column if these are given
    private:internal static list<hash<auto>> getStrictCells(hash<auto> row, *list<auto> chosen) {
        list<hash<auto>> rv = ();
        # what is told of the formats: lists by column, each only if a cell of the row has it
        hash<auto> info = row - ("row", "values");
        foreach auto v in (row.values) {
            int place = $#;
            int col = chosen ? chosen[place] : place;
            if (v.typeCode() == NT_HASH) {
                # an error
                push rv, {"col": col} + v;
            } else if (exists v) {
                push rv, {"col": col, "value": v};
            } else {
                continue;
            }
            foreach hash<auto> i in (info.pairIterator()) {
                auto told = i.value[place];
                if (exists told) {
                    rv[rv.size() - 1]{i.key} = told;
                }
            }
        }
        return rv;
    }

    #! Reads a spreadsheet as a raw grid of cells
    /** @param content the spreadsheet
        @param max_rows the maximum number of rows read per worksheet

        @return the raw grid of every worksheet
    */
    private hash<TabularWorkbookGrid> readGrid(binary content, int max_rows) {
        string reader = bridge("open-reader", NOTHING, {
            "data": content,
            "limits": SpreadsheetOptions::getLimits({}),
        });
        on_exit bridge("close-reader", reader);
        return TabularProfiler::gridFromHash(bridge("grid", reader, {"max_rows": max_rows}));
    }

    #! Refuses a location: the provider reads data only
    /** @throw SPREADSHEET-OPTION-ERROR always
    */
    private binary readLocation(string location) {
        throw "SPREADSHEET-OPTION-ERROR", "the spreadsheet profile action reads a spreadsheet given as \"data\" "
            "only; \"path\" is not supported";
    }

    #! Runs a Java operation of the module; a spreadsheet refused for a limit is logged as well
    private auto bridge(string op, *string handle, *hash<auto> args) {
        return SpreadsheetBridge::callLogged(\logCaughtError(), self.className(), op, handle, args);
    }
}
}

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
        \c cached_value, see @ref spreadsheetdataprovider_strict
    */
    list<hash<auto>> rows;

    #! The positions of the hidden rows from the header row to the last row
    list<int> hidden_rows;

    #! The positions of the hidden columns up to the last column
    list<int> hidden_columns;

    #! The merged ranges that touch the header row or the data
    list<hash<TabularCellRange>> merged;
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
        @param limits the limits, which can only be lowered, and the header row:
        - \c max_size: the largest spreadsheet in bytes (default and maximum: 32 MiB)
        - \c max_uncompressed_size: the most bytes of all unpacked parts together, with the repeated cells of an
          \c .ods worksheet (default and maximum: 32 MiB)
        - \c max_rows: the most rows after the header row (default and maximum: 10000)
        - \c max_columns: the most columns (default and maximum: 100)
        - \c header_row: the position of the header row from 0 (default: 0); the rows before it are not returned

        @return the worksheet; the caller must check \c hidden_rows, \c hidden_columns and \c merged, as the cells of
        hidden and merged ranges are returned like all others

        @throw SPREADSHEET-STRICT-ERROR the spreadsheet is refused; the exception's argument is a hash with the
        \c reason
        @throw SPREADSHEET-FORMAT-ERROR \a content is not a valid \c .xlsx or \c .ods spreadsheet
        @throw SPREADSHEET-OPTION-ERROR a limit is unknown or not valid

        @since SpreadsheetDataProvider 1.6
    */
    static hash<StrictSheetGrid> readStrictSheetGrid(binary content, *string sheet, *hash<auto> limits) {
        hash<auto> grid = SpreadsheetBridge::call("strict-sheet", NOTHING, {
            "data": content,
            "sheet": sheet,
            "limits": limits,
        });
        grid.rows = (map ("row": $1.row, "cells": SpreadsheetProfileDataProvider::getStrictCells($1.values)),
            grid.rows);
        return new hash<StrictSheetGrid>(grid);
    }

    #! Returns the cells of a row of a strict grid from its values by column
    private:internal static list<hash<auto>> getStrictCells(list<auto> values) {
        list<hash<auto>> rv = ();
        foreach auto v in (values) {
            if (v.typeCode() == NT_HASH) {
                # an error
                push rv, {"col": $#} + v;
            } else if (exists v) {
                push rv, {"col": $#, "value": v};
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

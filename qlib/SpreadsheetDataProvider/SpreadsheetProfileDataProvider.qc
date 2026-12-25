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

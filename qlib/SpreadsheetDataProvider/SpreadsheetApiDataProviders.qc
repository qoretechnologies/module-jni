# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore SpreadsheetDataProvider API data provider definitions

/*  SpreadsheetApiDataProviders.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! The request of the \c list-worksheets action
public class SpreadsheetWorksheetListRequestDataType inherits HashDataType {
    public {
        #! Field descriptions
        const Fields = {
            "data": {
                "display_name": "Spreadsheet Data",
                "short_desc": "The spreadsheet whose worksheets are listed",
                "type": AbstractDataProviderTypeMap."base64binary",
                "desc": "The Excel (`.xlsx`, `.xls`) or OpenDocument (`.ods`) spreadsheet whose worksheets are "
                    "listed, as bytes or as a Base64 string",
            },
            "format": {
                "display_name": "Spreadsheet Format",
                "short_desc": "The format of the spreadsheet; detected from the data if not set",
                "type": StringOrNothingType,
                "desc": "The format of the spreadsheet: `xlsx`, `xls` or `ods`; detected from the data if not set.  "
                    "Data of another format is refused with `SPREADSHEET-FORMAT-ERROR`.",
                "allowed_values": SpreadsheetReadDataProvider::FormatValues,
            },
            "max_size": {
                "display_name": "Maximum Size",
                "short_desc": "The largest spreadsheet read, in bytes",
                "type": IntOrNothingType,
                "desc": "The largest spreadsheet read, in bytes (default 32 MiB; at most its ceiling, which is the default unless the host raises it); a larger one is "
                    "refused with `SPREADSHEET-LIMIT-ERROR`",
                "example_value": 33554432,
            },
            "max_uncompressed_size": {
                "display_name": "Maximum Uncompressed Size",
                "short_desc": "The most bytes a compressed part of a spreadsheet may expand to",
                "type": IntOrNothingType,
                "desc": "The most bytes that each compressed part of an `.xlsx` or `.ods` spreadsheet may expand "
                    "to when it is read (default 256 MiB; at most its ceiling, which is the default unless the host raises it); a spreadsheet that expands to more is "
                    "refused with `SPREADSHEET-LIMIT-ERROR`",
                "example_value": 268435456,
            },
        };
    }

    #! Creates the type
    constructor() : HashDataType(AutoHashType, "SpreadsheetWorksheetListRequest") {
        addQoreFields(Fields);
    }
}

#! Describes a worksheet listed by the \c list-worksheets action
public class SpreadsheetWorksheetInfoDataType inherits HashDataType {
    private {
        #! Field descriptions
        const Fields = {
            "name": {
                "display_name": "Name",
                "type": StringType,
                "desc": "The worksheet name",
                "example_value": "Orders",
            },
            "index": {
                "display_name": "Index",
                "type": IntType,
                "desc": "The 0-based position of the worksheet in the workbook; the `worksheet_index` read option "
                    "accepts it",
                "example_value": 0,
            },
            "hidden": {
                "display_name": "Hidden",
                "type": BoolType,
                "desc": "`True` if the worksheet is hidden",
                "example_value": False,
            },
        };
    }

    #! Creates the type
    constructor() : HashDataType(AutoHashType, "SpreadsheetWorksheetInfo") {
        addQoreFields(Fields);
    }
}

#! The response of the \c list-worksheets action
public class SpreadsheetWorksheetListDataType inherits HashDataType {
    private {
        #! Field descriptions
        const Fields = {
            "format": {
                "display_name": "Format",
                "type": StringType,
                "desc": "The format of the spreadsheet: `xlsx`, `xls` or `ods`",
                "example_value": "xlsx",
            },
            "worksheets": {
                "display_name": "Worksheets",
                "type": new ListDataType("SpreadsheetWorksheetInfoList", SpreadsheetWorksheetInfoDataType),
                "desc": "The worksheets in workbook order, hidden worksheets included",
            },
        };
    }

    #! Creates the type
    constructor() : HashDataType(AutoHashType, "SpreadsheetWorksheetList") {
        addQoreFields(Fields);
    }
}

#! A worksheet written by the \c write-workbook action
public class SpreadsheetWorkbookSheetDataType inherits HashDataType {
    public {
        #! Field descriptions
        const Fields = {
            "name": {
                "display_name": "Worksheet Name",
                "type": StringType,
                "desc": "The name of the worksheet; an Excel worksheet name has at most 31 characters and none of "
                    "`: \\ / ? * [ ]`",
                "example_value": "Orders",
            },
            "headers": {
                "display_name": "Column Names",
                "type": new Type("*softlist<string>"),
                "desc": "The names of the columns, in order; the fields of the first record if not set",
                "example_value": ("Order No", "Item", "Quantity"),
            },
            "records": {
                "display_name": "Records",
                "type": new Type("*softlist<hash<auto>>"),
                "desc": "The records written to the worksheet, in order; each field must be a column",
                "example_value": ({"Order No": "PO-1001", "Item": "A-100", "Quantity": 5},),
            },
            "column_formats": {
                "display_name": "Column Display Formats",
                "type": new Type("*hash<string, string>"),
                "desc": "The display format codes of the worksheet's columns, as the `column_formats` option of the "
                    "`write` action",
                "example_value": {"Date": "dd.mm.yyyy", "Amount": "#,##0.00"},
            },
            "column_masks": {
                "display_name": "Column Masks",
                "type": new Type("*hash<string, string>"),
                "desc": "The display format of the worksheet's columns as masks, as the `column_masks` option of "
                    "the `write` action",
                "example_value": {"Date": "DD.MM.YYYY", "Amount": "#.##0,00 €"},
            },
            "column_headers": {
                "display_name": "Column Header Text",
                "type": new Type("*hash<string, string>"),
                "desc": "The header text of the worksheet's columns whose header is not their name, as the "
                    "`column_headers` option of the `write` action",
                "example_value": {"order_id": "Order No."},
            },
            "header_row": {
                "display_name": "Header Row Number",
                "type": IntOrNothingType,
                "desc": "The 1-based row of the worksheet's header row (default 1), as the `header_row` option of "
                    "the `write` action",
                "example_value": 3,
            },
        };
    }

    #! Creates the type
    constructor() : HashDataType(AutoHashType, "SpreadsheetWorkbookSheet") {
        addQoreFields(Fields);
    }
}

#! The request of the \c write-workbook action
public class SpreadsheetWriteWorkbookRequestDataType inherits HashDataType {
    public {
        #! Field descriptions
        const Fields = {
            "sheets": {
                "display_name": "Worksheets",
                "short_desc": "The worksheets written, in order",
                "type": new ListDataType("SpreadsheetWorkbookSheetList", SpreadsheetWorkbookSheetDataType),
                "desc": "The worksheets written, in order: each with its `name`, its `records`, and optionally its "
                    "column names (`headers`)",
            },
            "format": {
                "display_name": "Spreadsheet Format",
                "short_desc": "The format of the spreadsheet written",
                "type": StringOrNothingType,
                "desc": "The format of the spreadsheet written: `xlsx` (the default), `xls` or `ods`",
                "allowed_values": SpreadsheetReadDataProvider::FormatValues,
            },
            "write_headers": {
                "display_name": "Write Column Names",
                "short_desc": "Whether the column names are written as the first row of each worksheet",
                "type": SoftBoolOrNothingType,
                "desc": "If `True` (the default), the column names are written as the first row of each worksheet",
            },
            "timezone": {
                "display_name": "Time Zone",
                "short_desc": "The time zone whose wall-clock time dates are written in",
                "type": StringOrNothingType,
                "desc": "The time zone region (such as `Europe/Prague`) whose wall-clock time dates are written in; "
                    "if not given, a date is written as its own wall-clock time",
                "example_value": "Europe/Prague",
            },
            "max_size": {
                "display_name": "Maximum Size",
                "short_desc": "The largest spreadsheet written, in bytes",
                "type": IntOrNothingType,
                "desc": "The largest spreadsheet written, in bytes (default 32 MiB; at most its ceiling, which is the default unless the host raises it); writing a "
                    "larger one raises `SPREADSHEET-LIMIT-ERROR`",
                "example_value": 33554432,
            },
            "max_rows": {
                "display_name": "Maximum Rows",
                "short_desc": "The most data rows written to a worksheet",
                "type": IntOrNothingType,
                "desc": "The most data rows written to a worksheet (default and most 1048576); writing more raises "
                    "`SPREADSHEET-LIMIT-ERROR`",
                "example_value": 100000,
            },
        };
    }

    #! Creates the type
    constructor() : HashDataType(AutoHashType, "SpreadsheetWriteWorkbookRequest") {
        addQoreFields(Fields);
    }
}

#! The spreadsheet written by the \c write-workbook action
public hashdecl SpreadsheetWorkbookInfo inherits DataProvider::GeneratedDataInfo {
    #! The number of records written to each worksheet, by worksheet name in workbook order
    hash<string, int> sheet_counts;
}

#! The response of the \c write-workbook action
public class SpreadsheetWorkbookOutputDataType inherits GeneratedDataOutputDataType {
    private {
        #! The fields added to the generated data output fields
        const Fields = {
            "sheet_counts": {
                "display_name": "Worksheet Record Counts",
                "short_desc": "The number of records written to each worksheet",
                "type": new Type("hash<string, int>"),
                "desc": "The number of records written to each worksheet, by worksheet name in workbook order",
                "example_value": {"Orders": 2, "Lines": 5},
            },
        };
    }

    #! Creates the type
    constructor() : GeneratedDataOutputDataType("SpreadsheetWorkbookOutput") {
        addQoreFields(Fields);
    }
}

#! The request of the \c list-worksheets action
public const SpreadsheetWorksheetListRequestDataType = new SpreadsheetWorksheetListRequestDataType();

#! A worksheet listed by the \c list-worksheets action
public const SpreadsheetWorksheetInfoDataType = new SpreadsheetWorksheetInfoDataType();

#! The response of the \c list-worksheets action
public const SpreadsheetWorksheetListDataType = new SpreadsheetWorksheetListDataType();

#! A worksheet written by the \c write-workbook action
public const SpreadsheetWorkbookSheetDataType = new SpreadsheetWorkbookSheetDataType();

#! The request of the \c write-workbook action
public const SpreadsheetWriteWorkbookRequestDataType = new SpreadsheetWriteWorkbookRequestDataType();

#! The response of the \c write-workbook action
public const SpreadsheetWorkbookOutputDataType = new SpreadsheetWorkbookOutputDataType();

#! Lists the worksheets of an Excel (.xlsx, .xls) or OpenDocument (.ods) spreadsheet given as data
/** Lists the worksheets in workbook order, with each worksheet's 0-based index and whether it is hidden, and the
    format of the spreadsheet.  An \c .xlsx workbook's worksheet list is read without reading its worksheets.

    @par Example
    @code{.py}
SpreadsheetListWorksheetsDataProvider lister();
hash<auto> rv = lister.doRequest({"data": data});
*hash<auto> sheet = (select rv.worksheets, !$1.hidden && $1.name =~ /confirm/i)[0];
    @endcode
*/
public class SpreadsheetListWorksheetsDataProvider inherits AbstractDataProvider {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "list-worksheets",
            "desc": "Lists the worksheets of a spreadsheet given as data, with their position and whether they are "
                "hidden",
            "type": "SpreadsheetListWorksheetsDataProvider",
            "supports_request": True,
        };

        #! Request type
        const RequestType = SpreadsheetWorksheetListRequestDataType;

        #! Response type
        const ResponseType = SpreadsheetWorksheetListDataType;
    }

    #! Creates the object
    constructor(*hash<auto> options) {
    }

    #! Returns the data provider name
    string getName() {
        return ProviderInfo.name;
    }

    #! Returns data provider static info
    hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Lists the worksheets of a spreadsheet
    /** @param req the request; see @ref SpreadsheetWorksheetListRequestDataType
        @param request_options request options

        @return the format and the worksheets; see @ref SpreadsheetWorksheetListDataType

        @throw SPREADSHEET-OPTION-ERROR an option is not valid
        @throw SPREADSHEET-FORMAT-ERROR the data is not a spreadsheet of a supported format, or not of the format
        given
        @throw SPREADSHEET-LIMIT-ERROR the spreadsheet exceeds a limit
    */
    private hash<auto> doRequestImpl(auto req, *hash<auto> request_options) {
        SpreadsheetOptions::checkFormat(req.format);
        hash<auto> limits = SpreadsheetOptions::getLimits(req);
        string reader = bridge("open-reader", NOTHING, {
            "data": SpreadsheetOptions::getData(req.data),
            "format": req.format,
            "limits": limits,
        });
        on_exit bridge("close-reader", reader);
        return bridge("worksheets", reader);
    }

    #! Returns the request type
    private *AbstractDataProviderType getRequestTypeImpl() {
        return RequestType;
    }

    #! Returns the response type
    private *AbstractDataProviderType getResponseTypeImpl() {
        return ResponseType;
    }

    #! Runs a Java operation of the module; a spreadsheet refused for a limit is logged as well
    private auto bridge(string op, *string handle, *hash<auto> args) {
        return SpreadsheetBridge::callLogged(\logCaughtError(), self.className(), op, handle, args);
    }
}

#! Writes an Excel (.xlsx, .xls) or OpenDocument (.ods) spreadsheet with one or more worksheets, returned as data
/** See @ref spreadsheetdataprovider_writing.

    @par Example
    @code{.py}
SpreadsheetWriteWorkbookDataProvider dp();
hash<auto> rv = dp.doRequest({
    "format": "ods",
    "sheets": (
        {"name": "Orders", "records": orders},
        {"name": "Lines", "records": lines},
    ),
});
    @endcode
*/
public class SpreadsheetWriteWorkbookDataProvider inherits AbstractDataProvider {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "name": "write-workbook",
            "desc": "Writes a spreadsheet with one or more worksheets and returns it as data",
            "type": "SpreadsheetWriteWorkbookDataProvider",
            "supports_request": True,
        };

        #! Request type
        const RequestType = SpreadsheetWriteWorkbookRequestDataType;

        #! Response type
        const ResponseType = SpreadsheetWorkbookOutputDataType;
    }

    #! Creates the object
    constructor(*hash<auto> options) {
    }

    #! Returns the data provider name
    string getName() {
        return ProviderInfo.name;
    }

    #! Returns data provider static info
    hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Writes the spreadsheet
    /** @param req the request; see @ref SpreadsheetWriteWorkbookRequestDataType
        @param request_options request options

        @return the spreadsheet, the number of records written, and the number written to each worksheet; see
        @ref SpreadsheetWorkbookInfo

        @throw SPREADSHEET-OPTION-ERROR an option is not valid
        @throw SPREADSHEET-WRITE-ERROR no worksheet is given, a worksheet name is not valid in the format or is
        repeated, a worksheet has no columns, or a value cannot be written
        @throw SPREADSHEET-LIMIT-ERROR a limit is exceeded
    */
    private hash<SpreadsheetWorkbookInfo> doRequestImpl(auto req, *hash<auto> request_options) {
        string format = SpreadsheetOptions::checkFormat(req.format ?? "xlsx");
        hash<auto> limits = SpreadsheetOptions::getLimits(req);
        if (!req.sheets) {
            throw "SPREADSHEET-WRITE-ERROR", "no worksheet is given in \"sheets\"";
        }
        bool write_headers = req.write_headers ?? True;
        *TimeZone timezone = SpreadsheetWriteDataProvider::getTimeZone(req.timezone);
        # the options of every worksheet are checked before anything is written
        foreach hash<auto> sheet in (req.sheets) {
            SpreadsheetWriteDataProvider::getFormats(sheet.column_formats, sheet.column_masks, sheet.name);
            SpreadsheetWriteDataProvider::checkHeaderRow(sheet.header_row, write_headers, format, sheet.name);
        }
        string writer = bridge("open-writer", NOTHING, {
            "format": format,
            "limits": limits,
        });
        on_exit bridge("close-writer", writer);
        hash<string, int> sheet_counts = {};
        int count = 0;
        foreach hash<auto> sheet in (req.sheets) {
            *list<string> headers = sheet.headers;
            if (!headers) {
                if (!sheet.records || !sheet.records[0]) {
                    throw "SPREADSHEET-WRITE-ERROR", sprintf("worksheet %y has no \"headers\" and no record with "
                        "fields, so it has no columns", sheet.name), {"worksheet": sheet.name};
                }
                headers = keys sheet.records[0];
            }
            SpreadsheetWriteDataProvider::checkColumns(sheet{"column_formats", "column_masks", "column_headers"},
                headers, sheet.name);
            bridge("add-worksheet", writer, {
                "name": sheet.name,
                "headers": headers,
                "write_headers": write_headers,
                "column_headers": sheet.column_headers,
                "column_formats": SpreadsheetWriteDataProvider::getFormats(sheet.column_formats,
                    sheet.column_masks, sheet.name),
                "header_row": sheet.header_row,
            });
            list<list<auto>> rows = ();
            int n = 0;
            foreach hash<auto> rec in (sheet.records) {
                rows += (SpreadsheetWriteDataProvider::getRow(headers, rec, ++n, timezone),);
                if (rows.size() >= SpreadsheetWriteDataProvider::BatchSize) {
                    bridge("write-rows", writer, {"rows": rows});
                    rows = ();
                }
            }
            if (rows) {
                bridge("write-rows", writer, {"rows": rows});
            }
            sheet_counts{sheet.name} = n;
            count += n;
        }
        return <SpreadsheetWorkbookInfo>{
            "data": bridge("finish", writer),
            "record_count": count,
            "sheet_counts": sheet_counts,
        };
    }

    #! Returns the request type
    private *AbstractDataProviderType getRequestTypeImpl() {
        return RequestType;
    }

    #! Returns the response type
    private *AbstractDataProviderType getResponseTypeImpl() {
        return ResponseType;
    }

    #! Runs a Java operation of the module; a spreadsheet refused for a limit is logged as well
    private auto bridge(string op, *string handle, *hash<auto> args) {
        return SpreadsheetBridge::callLogged(\logCaughtError(), self.className(), op, handle, args);
    }
}
}

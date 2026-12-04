# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore SpreadsheetWriteDataProvider class definition

/*  SpreadsheetWriteDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! Writes records to an Excel (.xlsx, .xls) or OpenDocument (.ods) spreadsheet with one worksheet, returned as data
/** The records created are written to the worksheet as they are created, and
    @ref DataProvider::AbstractDataProvider::finishCreate() "finishCreate()" returns the spreadsheet and the number of
    records written (@ref DataProvider::GeneratedDataInfo "GeneratedDataInfo").  See
    @ref spreadsheetdataprovider_writing.

    @par Example
    @code{.py}
SpreadsheetWriteDataProvider dp({"format": "xlsx", "worksheet": "Prices"});
map dp.createRecord($1), prices;
binary xlsx = dp.finishCreate().data;
    @endcode
*/
public class SpreadsheetWriteDataProvider inherits DataProvider::AbstractDataProvider {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "type": "SpreadsheetWriteDataProvider",
            "supports_create": True,
            "has_record": True,
            "constructor_options": ConstructorOptions,
        };

        #! The number of rows written to the workbook at a time
        const BatchSize = 500;

        #! Constructor options
        const ConstructorOptions = {
            "format": <DataProviderOptionInfo>{
                "display_name": "Spreadsheet Format",
                "short_desc": "The format of the spreadsheet written",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The format of the spreadsheet written: `xlsx` (the default), `xls` or `ods`",
                "default_value": "xlsx",
                "allowed_values": SpreadsheetReadDataProvider::FormatValues,
            },
            "worksheet": <DataProviderOptionInfo>{
                "display_name": "Worksheet",
                "short_desc": "The name of the worksheet written",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The name of the worksheet written; default `Sheet1`.  An Excel worksheet name has at most "
                    "31 characters and none of `: \\ / ? * [ ]`.",
                "default_value": "Sheet1",
            },
            "headers": <DataProviderOptionInfo>{
                "display_name": "Column Names",
                "short_desc": "The names of the columns, in order",
                "type": AbstractDataProviderType::get(new Type("*softlist<string>")),
                "desc": "The names of the columns, in order; the fields of the first record if not set.  A record "
                    "field that is not a column raises `SPREADSHEET-WRITE-ERROR`, and a column that a record does "
                    "not have is an empty cell.",
                "example_value": ("Item", "Price", "Valid From"),
            },
            "write_headers": <DataProviderOptionInfo>{
                "display_name": "Write Column Names",
                "short_desc": "Whether the column names are written as the first row",
                "type": AbstractDataProviderType::get(SoftBoolType),
                "desc": "If `True` (the default), the column names are written as the first row",
                "default_value": True,
            },
        } + SpreadsheetWriteDataProvider::WriteLimitOptions;

        #! The limit options of writing a workbook
        const WriteLimitOptions = {
            "max_size": <DataProviderOptionInfo>{
                "display_name": "Maximum Size",
                "short_desc": "The largest spreadsheet written, in bytes",
                "type": AbstractDataProviderType::get(IntOrNothingType),
                "desc": "The largest spreadsheet written, in bytes (default 32 MiB; at most its ceiling, which is the default unless the host raises it); writing a "
                    "larger one raises `SPREADSHEET-LIMIT-ERROR`",
                "example_value": 33554432,
            },
            "max_rows": <DataProviderOptionInfo>{
                "display_name": "Maximum Rows",
                "short_desc": "The most data rows written to a worksheet",
                "type": AbstractDataProviderType::get(IntOrNothingType),
                "desc": "The most data rows written to a worksheet (default and most 1048576); writing more raises "
                    "`SPREADSHEET-LIMIT-ERROR`",
                "example_value": 100000,
            },
        };
    }

    private {
        #! The options
        hash<auto> opts;

        #! The Java writer; no value once the spreadsheet has been written or failed
        *object writer;

        #! The column names; set by the first record if not given
        *list<string> headers;

        #! The rows not yet written
        list<list<auto>> rows = ();

        #! The number of records created
        int count = 0;

        #! The error that ended the writer, if any
        *hash<ExceptionInfo> error;
    }

    #! Creates the provider
    /** @param options the options; see @ref spreadsheetdataprovider_writing

        @throw SPREADSHEET-OPTION-ERROR an option is not valid
        @throw SPREADSHEET-WRITE-ERROR the worksheet name is not valid in the format
    */
    constructor(*hash<auto> options) {
        opts = checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options) ?? {};
        opts.format = SpreadsheetOptions::checkFormat(opts.format ?? "xlsx");
        opts.worksheet = opts.worksheet ?? "Sheet1";
        opts.write_headers = opts.write_headers ?? True;
        SpreadsheetOptions::getLimits(opts);
        headers = opts.headers;
        writer = bridge("open-writer", NOTHING, {
            "format": opts.format,
            "limits": SpreadsheetOptions::getLimits(opts),
        });
        if (headers) {
            startWorksheet();
        }
    }

    #! Releases the writer
    destructor() {
        closeWriter();
    }

    #! Returns the data provider name
    string getName() {
        return opts.worksheet;
    }

    #! Writes a record
    /** @param rec the record
        @param create_options ignored

        @return the record written

        @throw SPREADSHEET-WRITE-ERROR the record has a field that is not a column, or a value that cannot be
        written, or the spreadsheet has already been written
        @throw SPREADSHEET-LIMIT-ERROR a limit is exceeded
    */
    private *hash<auto> createRecordImpl(hash<auto> rec, *hash<auto> create_options) {
        checkWriter();
        if (!headers) {
            if (!rec) {
                throw "SPREADSHEET-WRITE-ERROR", "the first record has no fields, so the worksheet has no columns";
            }
            headers = keys rec;
            startWorksheet();
        }
        rows += (SpreadsheetWriteDataProvider::getRow(headers, rec, count + 1),);
        ++count;
        if (rows.size() >= BatchSize) {
            flush();
        }
        return rec;
    }

    #! Writes the spreadsheet and returns it
    /** @return the spreadsheet and the number of records written

        @throw SPREADSHEET-WRITE-ERROR no record was written and no \c headers were given, or the spreadsheet has
        already been written
        @throw SPREADSHEET-LIMIT-ERROR the spreadsheet is larger than \c max_size
    */
    private *hash<GeneratedDataInfo> finishCreateImpl() {
        checkWriter();
        if (!headers) {
            throw "SPREADSHEET-WRITE-ERROR", "no record was written and no \"headers\" were given, so the worksheet "
                "has no columns";
        }
        flush();
        binary data;
        try {
            data = bridge("finish", writer);
        } catch (hash<ExceptionInfo> ex) {
            fail(ex);
            rethrow;
        }
        closeWriter();
        return <GeneratedDataInfo>{
            "data": data,
            "record_count": count,
        };
    }

    #! Returns the record type: the \c headers columns, or no record type if the columns are taken from the first record
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return map {
            $1: new QoreDataField($1, "Spreadsheet column " + $1, AbstractDataProviderType::anyDataType)
        }, opts.headers;
    }

    #! Returns data provider static info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Runs a Java operation of the module; a spreadsheet refused for a limit is logged as well
    private auto bridge(string op, *object obj, *hash<auto> args) {
        return SpreadsheetBridge::callLogged(\logCaughtError(), self.className(), op, obj, args);
    }

    #! Returns the values of a record in the order of the headers
    /** @param headers the column names
        @param rec the record
        @param n the 1-based number of the record, for the error message

        @throw SPREADSHEET-WRITE-ERROR the record has a field that is not a column
    */
    static list<auto> getRow(list<string> headers, hash<auto> rec, int n) {
        if (*hash<auto> extra = rec - headers) {
            throw "SPREADSHEET-WRITE-ERROR", sprintf("record %d has field(s) %y, which are not columns of the "
                "worksheet; the columns are: %y", n, keys extra, headers);
        }
        return map rec{$1}, headers;
    }

    # starts the worksheet
    private startWorksheet() {
        try {
            bridge("add-worksheet", writer, {
                "name": opts.worksheet,
                "headers": headers,
                "write_headers": opts.write_headers,
            });
        } catch (hash<ExceptionInfo> ex) {
            fail(ex);
            rethrow;
        }
    }

    # writes the rows not yet written
    private flush() {
        if (!rows) {
            return;
        }
        list<list<auto>> r = rows;
        rows = ();
        try {
            bridge("write-rows", writer, {"rows": r});
        } catch (hash<ExceptionInfo> ex) {
            fail(ex);
            rethrow;
        }
    }

    # checks that the writer can be used
    private checkWriter() {
        if (error) {
            throw "SPREADSHEET-WRITE-ERROR", sprintf("the spreadsheet cannot be written after an earlier error: "
                "%s: %s", error.err, error.desc);
        }
        if (!writer) {
            throw "SPREADSHEET-WRITE-ERROR", "the spreadsheet has already been written";
        }
    }

    # ends the writer after an error
    private fail(hash<ExceptionInfo> ex) {
        error = ex;
        closeWriter();
    }

    # releases the writer
    private closeWriter() {
        if (writer) {
            object w = remove writer;
            rows = ();
            bridge("close-writer", w);
        }
    }
}
}

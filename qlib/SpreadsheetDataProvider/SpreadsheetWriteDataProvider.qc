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

    The data of the records stay in memory until the spreadsheet is written; trusted code can limit them with
    @ref DataProvider::AbstractDataProcessor::setKeepLimit() "setKeepLimit()".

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
                "display_name": "Column Headers",
                "short_desc": "List of header / column names for the data",
                "type": AbstractDataProviderType::get(new Type("softlist<string>")),
                "desc": "List of header / column names for the data; if not provided, headers will be "
                    "auto-detected from the first record",
            },
            "write_headers": <DataProviderOptionInfo>{
                "display_name": "Write Header Row",
                "short_desc": "Write the column headers as the first row",
                "type": AbstractDataProviderType::get(SoftBoolType),
                "desc": "Set to `false` to write no header row: the first record is written in the first row of "
                    "the worksheet; the default is `true`",
                "default_value": True,
            },
        } + SpreadsheetWriteDataProvider::ColumnOptions + SpreadsheetWriteDataProvider::WriteLimitOptions;

        #! The column and header options of writing a worksheet, as the ExcelDataProvider module has them
        const ColumnOptions = {
            "column_formats": <DataProviderOptionInfo>{
                "display_name": "Column Display Formats",
                "short_desc": "The display format of each column, such as dd.mm.yyyy or #,##0.00",
                "type": AbstractDataProviderType::get(new Type("hash<string, string>")),
                "desc": "The display format of columns by their header name, so that whoever opens the file sees "
                    "each value as intended: a date as `dd.mm.yyyy`, an amount as `#,##0.00`, or a share as "
                    "`0.0%`.  The cells keep their real values (a date stays a date and a number a number); only "
                    "the way they are shown changes.  A column without a format is written as without this "
                    "option: dates as `yyyy-mm-dd hh:mm:ss` and numbers without a format.\n\n"
                    "Format codes are written as in Excel and LibreOffice:\n"
                    "- **numbers**: `0` (a digit that is always shown), `#` (a digit shown when significant), `,` "
                    "between digits (thousands grouping), `,` after the last digit (divide by 1000), `.` (the "
                    "decimal point), and `E+00` (scientific notation); up to three sections for positive, negative "
                    "and zero values separated by `;`, such as `#,##0.00;(#,##0.00)` or `#,##0.00;#,##0.00-`\n"
                    "- **percentages**: a `%` in each section, such as `0.0%`; the value is a fraction, so `0.25` "
                    "is shown as `25.0%`\n"
                    "- **dates and times**: `yy` or `yyyy` (year), `m`, `mm`, `mmm` or `mmmm` (month as a number "
                    "or a name), `d` or `dd` (day), `ddd` or `dddd` (weekday name), `h` or `hh` (hour), `m` or "
                    "`mm` directly after an hour or before a second (minute), `s` or `ss` (second), `.0` to "
                    "`.000` after the second (fractions of a second), and `AM/PM`, such as `dd.mm.yyyy hh:mm`\n"
                    "- **text**: `@`\n\n"
                    "Text in a code is written in double quotes (`\"EUR\"`), escaped with a backslash (`\\x`), as "
                    "a currency symbol in brackets (`[$€-407]`), or as itself for `$ - + / ( ) :`, spaces and "
                    "symbols such as `€`; a section can start with a color such as `[Red]`.\n\n"
                    "A value that its column's code does not show, such as a string in a number column, is "
                    "written without the format.  An invalid or unsupported code (`General`, fractions, fill "
                    "characters, conditions, or elapsed times), or a column that is not written, raises "
                    "`SPREADSHEET-OPTION-ERROR` naming the column and the problem",
                "example_value": {"Date": "dd.mm.yyyy", "Amount": "#,##0.00;(#,##0.00)", "Share": "0.0%"},
            },
            "column_masks": <DataProviderOptionInfo>{
                "display_name": "Column Masks",
                "short_desc": "The display format of each column as a mask, such as DD.MM.YYYY or #.##0,00 €",
                "type": AbstractDataProviderType::get(new Type("hash<string, string>")),
                "desc": "The display format of columns by column name as masks of the "
                    "[ValueMask](https://qoretechnologies.com/manual/qorus/current/qore/modules/ValueMask/html/"
                    "index.html) module, the masks that CSV files and sheet "
                    "contracts are read and written with: a date as `DD.MM.YYYY`, a time as `hh:mm AM`, an amount "
                    "as `#.##0,00 €` or a share as `0.#%`.  Each mask becomes the display format code of its column "
                    "(`DD.MM.YYYY` is `dd\\.mm\\.yyyy`, `#.##0,00 €` is `#,##0.00\" €\"`), so the cells keep their "
                    "real values (a date stays a date and a number a number) and are shown as the mask describes, "
                    "with these differences from text:\n"
                    "- the group separator and decimal mark are shown as the language of whoever opens the file "
                    "uses them; the mask's separators only say whether digits are grouped and how many decimals "
                    "are shown\n"
                    "- `Mon` shows the month name in the language of whoever opens the file\n"
                    "- a final `#` shows at most 10 decimals, and a whole number with the decimal mark after it "
                    "(`12.`)\n\n"
                    "A mask without a display format raises `SPREADSHEET-OPTION-ERROR` naming the column and the "
                    "reason: `ZZ` (a cell holds no UTC offset), `MON` (there is no upper-case month name), `sss` "
                    "not directly after `SS.`, a minute that is not directly after an hour or before the seconds, "
                    "and a numeric month that is.  A column cannot have both a mask and a format code in "
                    "`column_formats`",
                "example_value": {"Date": "DD.MM.YYYY", "Amount": "#.##0,00 €", "Share": "0.#%"},
            },
            "column_headers": <DataProviderOptionInfo>{
                "display_name": "Column Header Text",
                "short_desc": "The header text of each column whose header is not its name",
                "type": AbstractDataProviderType::get(new Type("hash<string, string>")),
                "desc": "The header text of columns by column name, for columns whose header is not their name.  "
                    "The records are written by column name, so `headers` and the other column options name the "
                    "columns as the records do; this option only changes the text of the header row",
                "example_value": {"order_id": "Order No.", "amount": "Amount (EUR)"},
            },
            "header_row": <DataProviderOptionInfo>{
                "display_name": "Header Row Number",
                "short_desc": "The row containing the column headers",
                "type": AbstractDataProviderType::get(IntType),
                "desc": "The 1-based row containing the column headers; `1` by default. Earlier rows are blank, "
                    "and records follow the header row. A value after row `1` requires `write_headers` to be `true`.",
                "example_value": 3,
            },
            "timezone": <DataProviderOptionInfo>{
                "display_name": "Time Zone",
                "short_desc": "The time zone whose wall-clock time dates are written in",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The time zone region (such as `Europe/Prague` or `America/New_York`) whose wall-clock "
                    "time dates are written in, as a cell holds a date and time without a time zone; if not given, "
                    "a date is written as its own wall-clock time",
                "example_value": "Europe/Prague",
            },
        };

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
        *string writer;

        #! The column names; set by the first record if not given
        *list<string> headers;

        #! The rows not yet written
        list<list<auto>> rows = ();

        #! The number of records created
        int count = 0;

        #! The error that ended the writer, if any
        *hash<ExceptionInfo> error;

        #! The time zone whose wall-clock time dates are written in, if given
        *TimeZone timezone;

        #! The display format code of each masked column
        *hash<string, string> formats;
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
        timezone = SpreadsheetWriteDataProvider::getTimeZone(opts.timezone);
        formats = SpreadsheetWriteDataProvider::getFormats(opts.column_formats, opts.column_masks);
        SpreadsheetWriteDataProvider::checkHeaderRow(opts.header_row, opts.write_headers, opts.format);
        headers = opts.headers;
        if (headers) {
            SpreadsheetWriteDataProvider::checkColumns(opts{"column_formats", "column_masks", "column_headers"},
                headers);
        }
        writer = bridge("open-writer", NOTHING, {
            "format": opts.format,
            "limits": SpreadsheetOptions::getLimits(opts),
        });
        if (headers) {
            startWorksheet();
        }
    }

    private:internal {
        #! The unique hash of the object that made the writer, and releases it
        /** Copied with the other members, and set for a deserialized object: a copy, also one whose copy() was refused
            or ended by a limit before it started, is not this object, and its destructor leaves what the original holds
        */
        transient string owner = self.uniqueHash();
    }

    #! Releases the writer
    destructor() {
        if (owner != self.uniqueHash()) {
            return;
        }
        closeWriter();
    }

    #! Refused: its output has a single owner
    /** @throw SPREADSHEET-WRITE-ERROR the provider cannot be copied
    */
    copy() {
        throw "SPREADSHEET-WRITE-ERROR", sprintf("a %s cannot be copied: its output has a single owner",
            self.className());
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
        if (!keep_limited) {
            return writeRecord(rec);
        }
        keepValue("spreadsheet-write", rec);
        on_error cancelKeptRecord();
        hash<auto> rv = writeRecord(rec);
        acceptKeptRecord();
        return rv;
    }

    #! Adds a record to the rows of the worksheet
    private:internal hash<auto> writeRecord(hash<auto> rec) {
        if (!headers) {
            if (!rec) {
                throw "SPREADSHEET-WRITE-ERROR", "the first record has no fields, so the worksheet has no columns";
            }
            headers = keys rec;
            SpreadsheetWriteDataProvider::checkColumns(opts{"column_formats", "column_masks", "column_headers"},
                headers);
            startWorksheet();
        }
        rows += (SpreadsheetWriteDataProvider::getRow(headers, rec, count + 1, timezone),);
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
    private auto bridge(string op, *string handle, *hash<auto> args) {
        return SpreadsheetBridge::callLogged(\logCaughtError(), self.className(), op, handle, args);
    }

    #! Returns the values of a record in the order of the headers
    /** @param headers the column names
        @param rec the record
        @param n the 1-based number of the record, for the error message
        @param timezone the time zone whose wall-clock time absolute dates are written in, if any

        @throw SPREADSHEET-WRITE-ERROR the record has a field that is not a column
    */
    static list<auto> getRow(list<string> headers, hash<auto> rec, int n, *TimeZone timezone) {
        if (*hash<auto> extra = rec - headers) {
            throw "SPREADSHEET-WRITE-ERROR", sprintf("record %d has field(s) %y, which are not columns of the "
                "worksheet; the columns are: %y", n, keys extra, headers);
        }
        if (timezone) {
            list<auto> rv = ();
            foreach string h in (headers) {
                auto v = rec{h};
                push rv, (v.typeCode() == NT_DATE && v.absolute()) ? timezone.date(v) : v;
            }
            return rv;
        }
        return map rec{$1}, headers;
    }

    #! Returns the time zone of the \c timezone option, if given
    /** @throw SPREADSHEET-OPTION-ERROR the time zone is not valid
    */
    static *TimeZone getTimeZone(*string tz) {
        if (!exists tz) {
            return;
        }
        try {
            return new TimeZone(tz);
        } catch (hash<ExceptionInfo> ex) {
            throw "SPREADSHEET-OPTION-ERROR", sprintf("invalid \"timezone\" option %y: %s: %s", tz, ex.err,
                ex.desc);
        }
    }

    #! Returns the display format codes of the columns: the format codes and the codes of the masks
    /** @throw SPREADSHEET-OPTION-ERROR an invalid format code, a mask without a display format, or a column with both
    */
    static *hash<string, string> getFormats(*hash<auto> formats, *hash<auto> masks, *string label) {
        foreach hash<auto> i in (formats.pairIterator()) {
            if (*string issue = SpreadsheetJavaBridge::SpreadsheetJavaBridge::formatCodeIssue(i.value)) {
                throw "SPREADSHEET-OPTION-ERROR", sprintf("invalid \"column_formats\" option%s: column %y: %s",
                    label ? sprintf(" of worksheet %y", label) : "", i.key, issue);
            }
            if (exists masks{i.key}) {
                throw "SPREADSHEET-OPTION-ERROR", sprintf("invalid \"column_masks\" option%s: column %y also has a "
                    "format code in \"column_formats\"; a column can have one or the other",
                    label ? sprintf(" of worksheet %y", label) : "", i.key);
            }
        }
        *hash<string, string> rv = SpreadsheetWriteDataProvider::getMaskFormats(masks, label);
        return formats || rv ? (formats ?? {}) + (rv ?? {}) : NOTHING;
    }

    #! Returns the display format codes of column masks
    /** @throw SPREADSHEET-OPTION-ERROR a mask without a display format
    */
    static *hash<string, string> getMaskFormats(*hash<auto> masks, *string label) {
        if (!masks) {
            return;
        }
        hash<string, string> rv = {};
        foreach hash<auto> i in (masks.pairIterator()) {
            if (*string issue = ValueMask::spreadsheetFormatIssue(i.value)) {
                throw "SPREADSHEET-OPTION-ERROR", sprintf("invalid \"column_masks\" option%s: column %y: %s",
                    label ? sprintf(" of worksheet %y", label) : "", i.key, issue);
            }
            rv{i.key} = ValueMask::toSpreadsheetFormat(i.value);
        }
        return rv;
    }

    #! Checks the header row
    /** @throw SPREADSHEET-OPTION-ERROR the row is not a row of a worksheet of the format, or is after row 1 without
        a header row
    */
    static checkHeaderRow(*int row, bool write_headers, string format, *string label) {
        if (!exists row) {
            return;
        }
        int maximum = format == "xls" ? 65536 : 1048576;
        if (row < 1 || row > maximum || (!write_headers && row != 1)) {
            throw "SPREADSHEET-OPTION-ERROR", sprintf("invalid header_row %d%s: expected a row from 1 to %d; a "
                "header row after row 1 requires write_headers", row, label ? sprintf(" of worksheet %y", label) : "",
                maximum), {"header_row": row} + (label ? {"worksheet": label} : {});
        }
    }

    #! Checks that each column in the \c column_masks and \c column_headers options is written
    /** @throw SPREADSHEET-OPTION-ERROR a column option for a column that is not written
    */
    static checkColumns(*hash<auto> column_opts, list<string> columns, *string label) {
        hash<string, bool> written = map {$1: True}, columns;
        foreach hash<auto> i in ({
                "column_formats": "a format",
                "column_masks": "a mask",
                "column_headers": "a header",
            }.pairIterator()) {
            *list<string> unknown = select keys column_opts{i.key}, !written{$1};
            if (unknown) {
                throw "SPREADSHEET-OPTION-ERROR", sprintf("invalid %y option%s: %s is given for %s %y, which %s not "
                    "written; the columns written are: %y", i.key, label ? sprintf(" of worksheet %y", label) : "",
                    i.value, unknown.size() == 1 ? "column" : "columns", unknown.size() == 1 ? unknown[0] : unknown,
                    unknown.size() == 1 ? "is" : "are", columns);
            }
        }
    }

    # starts the worksheet
    private startWorksheet() {
        try {
            bridge("add-worksheet", writer, {
                "name": opts.worksheet,
                "headers": headers,
                "write_headers": opts.write_headers,
                "column_headers": opts.column_headers,
                "column_formats": formats,
                "header_row": opts.header_row,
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
            on_exit releaseAllKept();
            string w = remove writer;
            rows = ();
            bridge("close-writer", w);
        }
    }
}
}

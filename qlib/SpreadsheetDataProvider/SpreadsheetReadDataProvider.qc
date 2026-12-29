# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore SpreadsheetReadDataProvider class definition

/*  SpreadsheetReadDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! Reads the records of a worksheet of an Excel (.xlsx, .xls) or OpenDocument (.ods) spreadsheet given as data
/** The record type has a field for each column of the worksheet, with the type inferred from its first values (see
    @ref spreadsheetdataprovider_reading_types); the worksheets of the workbook are the provider's children.

    The workbook is read in memory only; see @ref spreadsheetdataprovider_sandbox and
    @ref spreadsheetdataprovider_limits.

    @par Example
    @code{.py}
SpreadsheetReadDataProvider dp({"data": data, "worksheet": "Orders"});
list<hash<auto>> orders = map $1, dp.searchRecords();
    @endcode
*/
public class SpreadsheetReadDataProvider inherits DataProvider::AbstractDataProvider {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "type": "SpreadsheetReadDataProvider",
            "supports_read": True,
            "has_record": True,
            "supports_children": True,
            "constructor_options": ConstructorOptions,
            "search_options": SearchOptions,
            "children_can_support_records": True,
        };

        #! Search options
        const SearchOptions = GenericRecordSearchOptions{"requires_result", "max_records"} + {
            "limit": <DataProviderOptionInfo>{
                "display_name": "Record Limit",
                "short_desc": "The maximum number of records to return",
                "type": AbstractDataProviderType::get(IntType),
                "desc": "The maximum number of records to return",
            },
        };

        #! The field type of each column type
        const ColumnTypes = {
            "string": AbstractDataProviderType::get(StringOrNothingType),
            "int": AbstractDataProviderType::get(IntOrNothingType),
            "float": AbstractDataProviderType::get(FloatOrNothingType),
            "number": AbstractDataProviderType::get(NumberOrNothingType),
            "bool": AbstractDataProviderType::get(BoolOrNothingType),
            "date": AbstractDataProviderType::get(DateOrNothingType),
            "any": AbstractDataProviderType::anyDataType,
        };

        #! The number of records read from the workbook at a time
        const BatchSize = 500;

        #! Constructor options
        const ConstructorOptions = {
            "data": <DataProviderOptionInfo>{
                "display_name": "Spreadsheet Data",
                "short_desc": "The spreadsheet to read",
                "type": AbstractDataProviderTypeMap."*base64binary",
                "desc": "The Excel (`.xlsx`, `.xls`) or OpenDocument (`.ods`) spreadsheet to read, as bytes or as "
                    "a Base64 string",
            },
            "format": <DataProviderOptionInfo>{
                "display_name": "Spreadsheet Format",
                "short_desc": "The format of the spreadsheet; detected from the data if not set",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "The format of the spreadsheet; detected from the data if not set.  Data of another format "
                    "is refused with `SPREADSHEET-FORMAT-ERROR`.",
                "allowed_values": SpreadsheetReadDataProvider::FormatValues,
            },
            "worksheet": <DataProviderOptionInfo>{
                "display_name": "Worksheet Name",
                "short_desc": "The name of the worksheet to iterate",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The name of the worksheet to iterate, matched without regard to case; a name only, also "
                    "a name such as `0` or `2024` (a position is given with `worksheet_index`); if missing, the first "
                    "worksheet is processed; conflicts with `worksheet_pattern` and `worksheet_index`.  An unknown "
                    "worksheet raises `SPREADSHEET-WORKSHEET-ERROR`, which lists the worksheets of the spreadsheet",
                "metadata": {
                    OptionInteractionsKey: (<DataProviderOptionInteraction>{
                        "kind": OI_Conflicts,
                        "option": "worksheet_pattern",
                        "desc": "a worksheet is chosen either by name or by pattern",
                    },),
                },
            },
            "worksheet_index": <DataProviderOptionInfo>{
                "display_name": "Worksheet Index",
                "short_desc": "The 0-based index of the worksheet to read",
                "type": AbstractDataProviderType::get(IntOrNothingType),
                "desc": "The 0-based index of the worksheet to read, in workbook order; conflicts with `worksheet` "
                    "and `worksheet_pattern`.  An index that is not a worksheet raises "
                    "`SPREADSHEET-WORKSHEET-ERROR`",
                "example_value": 0,
            },
            "worksheet_pattern": <DataProviderOptionInfo>{
                "display_name": "Worksheet Name Pattern",
                "short_desc": "A regular expression matching the name of the worksheet to iterate",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "A regular expression that the name of exactly one worksheet must match, for files whose "
                    "worksheet name changes from file to file, such as `Jan 2026` and `Feb 2026`: use `^\\w+ \\d{4}$`, "
                    "or `(?i)^export` to match without regard to case; the pattern is searched in the name, so "
                    "anchor it with `^` and `$` to match the whole name.  No match raises "
                    "`SPREADSHEET-WORKSHEET-ERROR` and more than one match raises "
                    "`SPREADSHEET-WORKSHEET-AMBIGUOUS`, both "
                    "listing the worksheets of the spreadsheet; conflicts with `worksheet`",
                "example_value": "^Export_\\d{8}$",
                "metadata": {
                    OptionInteractionsKey: (<DataProviderOptionInteraction>{
                        "kind": OI_Conflicts,
                        "option": "worksheet",
                        "desc": "a worksheet is chosen either by name or by pattern",
                    },),
                },
            },
            "header_names": <DataProviderOptionInfo>{
                "display_name": "Header Names?",
                "short_desc": "Should header rows be used as output field names?",
                "type": AbstractDataProviderType::get(SoftBoolType),
                "desc": "If `True` then the object will parse the header names from the first header row, in this "
                    "case if `header_cells` is not set explicitly, it will be assumed to be the first row",
            },
            "header_cells": <DataProviderOptionInfo>{
                "display_name": "Header Cells",
                "short_desc": "The range of cells for headers or a row number",
                "type": AbstractDataProviderType::get(SoftStringType),
                "desc": "The range of cells for headers or a row number",
                "example_value": "a1:f10",
            },
            "headers": <DataProviderOptionInfo>{
                "display_name": "Output Headers",
                "short_desc": "List of header / column names for the data iterated",
                "type": AbstractDataProviderType::get(new Type("softlist<string>")),
                "desc": "List of header / column names for the data iterated; if this is present, then "
                    "`header_names` must be `False`",
            },
            "data_cells": <DataProviderOptionInfo>{
                "display_name": "Data Cells",
                "short_desc": "The range of cells for data to process",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The range of cells for data to process",
                "example_value": "b2:f10",
            },
            "ignore_empty": <DataProviderOptionInfo>{
                "display_name": "Ignore Empty Rows",
                "short_desc": "Skip empty rows instead of stopping at the first one",
                "type": AbstractDataProviderType::get(SoftBoolType),
                "desc": "If `True`, empty rows are skipped and reading continues to the end of `data_cells` or the "
                    "last row of the worksheet; if `False` (the default), reading stops at the first empty row",
                "default_value": False,
                "metadata": {
                    # what each value does with an empty row: with the default, an empty row ends the data
                    "empty_row_handling": {
                        "false": "stop",
                        "true": "skip",
                    },
                },
            },
            "preserve_empty_rows": <DataProviderOptionInfo>{
                "display_name": "Preserve Empty Rows",
                "short_desc": "Return empty rows as records",
                "type": AbstractDataProviderType::get(SoftBoolType),
                "desc": "If `True`, return empty rows through the last stored worksheet row, within `data_cells`. "
                    "Use this to verify exports containing records whose fields are all empty. Takes precedence "
                    "over `ignore_empty`; `False` by default.",
                "default_value": False,
            },
            "formula_field": <DataProviderOptionInfo>{
                "display_name": "Formula Field",
                "short_desc": "Return the formulas of each row's cells in a field with this name",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The name of an extra field added to every record with the formulas of the row's cells, "
                    "so the process reading the file can tell rows calculated by formulas from rows of data.  The "
                    "most common use is recognizing a **totals row made only of `SUM` formulas**, with no "
                    "`Total` label, at run time in the same way as the spreadsheet profile does at design time: "
                    "pass the field's value to `DataProvider::TabularProfiler::hasTotalsFormula()`.\n\n"
                    "**Value:** a hash of the formula text (as Excel shows it, without the leading `=`) by the "
                    "cell's reference in the worksheet (for example `{\"B5\": \"SUM(B2:B4)\"}`), with one "
                    "entry for each cell of the record that holds a formula; `NOTHING` if none of the record's "
                    "cells holds a formula.  References are those of the worksheet, whatever the `data_cells` "
                    "range.\n\n"
                    "Values of formula cells are still returned as their calculated results.  The name must not "
                    "be the name of a column of the worksheet; a name that is raises "
                    "`SPREADSHEET-FORMULA-FIELD-ERROR`.  If not set, records have no formula field and formulas are "
                    "not read.",
                "example_value": "_formulas",
            },
            "column_types": <DataProviderOptionInfo>{
                "display_name": "Column Types",
                "short_desc": "The type of columns whose type is not inferred from their values",
                "type": AbstractDataProviderType::get(AutoHashOrNothingType),
                "desc": "The type of each column whose type is set rather than inferred from the first rows (see "
                    "`type_sample_rows`), by column name: `string`, `int`, `float`, `number`, `bool`, `date` or "
                    "`any`.  Values are converted to the column's type: `string` converts numbers, booleans and "
                    "dates to text; `any` returns every value as stored.  A value that the type does not accept "
                    "raises `SPREADSHEET-COLUMN-TYPE-ERROR`.",
                "example_value": {"Order No": "string", "Amount": "number"},
            },
            "type_sample_rows": <DataProviderOptionInfo>{
                "display_name": "Type Sample Rows",
                "short_desc": "The number of data rows read to infer the type of each column",
                "type": AbstractDataProviderType::get(IntOrNothingType),
                "desc": "The number of data rows read to infer the type of each column (default 100, at most "
                    "10000); `0` reads every value as stored",
                "example_value": 100,
            },
            "error_cells": <DataProviderOptionInfo>{
                "display_name": "Error Cells",
                "short_desc": "How cells with an error such as #DIV/0! are read",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "How cells with an error, such as `#DIV/0!` or `#N/A`, are read: `fail` (the default) "
                    "raises `SPREADSHEET-CELL-ERROR`, `null` reads no value, and `text` reads the error's text",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "fail", "display_name": "Fail",
                        "short_desc": "Raise an error"},
                    <AllowedValueInfo>{"value": "null", "display_name": "No Value",
                        "short_desc": "Read no value"},
                    <AllowedValueInfo>{"value": "text", "display_name": "Error Text",
                        "short_desc": "Read the text of the error"},
                ),
            },
            "merged_cells": <DataProviderOptionInfo>{
                "display_name": "Merged Cells",
                "short_desc": "How the cells of merged ranges are read",
                "type": AbstractDataProviderType::get(StringOrNothingType),
                "desc": "How the cells of a merged range are read, in the header row and in the data:\n\n"
                    "- `first` (the default): a merged range's value is in its first cell only, as the file stores it, "
                    "and its other cells are empty\n"
                    "- `fill_right`: each cell of the range's first row has the range's value, so that a group name "
                    "merged over several columns names each of them; the rows of the range below its first are empty\n"
                    "- `fill`: each cell of the range has the range's value\n\n"
                    "Only the rows that the worksheet holds are read: an empty row under a merged range is not added.  "
                    "Overlapping merged ranges are refused with `SPREADSHEET-FORMAT-ERROR`.  For `.xlsx` and `.ods` "
                    "workbooks, `fill_right` and `fill` read the worksheet in an extra pass to collect merged ranges, "
                    "which counts against the reader's `4 * max_uncompressed_size` uncompressed-bytes budget.",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "first", "display_name": "First Cell Only",
                        "short_desc": "Value in the first cell of the range only"},
                    <AllowedValueInfo>{"value": "fill_right", "display_name": "Fill Right (First Row)",
                        "short_desc": "Repeat the value across the first row of the merged range"},
                    <AllowedValueInfo>{"value": "fill", "display_name": "Fill All Cells",
                        "short_desc": "Repeat the value across every cell of the merged range"},
                ),
            },
            "source_row": <DataProviderOptionInfo>{
                "display_name": "Include Source Row",
                "short_desc": "Include the physical 1-based worksheet row number in each record",
                "type": AbstractDataProviderType::get(SoftBoolType),
                "desc": "If `True`, adds an integer field `source_row` to every returned record (and to the "
                    "provider's record type when the worksheet has columns) containing the physical 1-based row "
                    "number in the worksheet, counting title rows, header rows, and blank rows (skipped or "
                    "preserved).\n\n"
                    "If `False` (the default), records and the record type are unchanged.\n\n"
                    "If the worksheet already has a column named `source_row`, or if `headers` or `formula_field` "
                    "uses the name `source_row`, the provider raises `SPREADSHEET-OPTION-ERROR`.",
            },
            "timezone": <DataProviderOptionInfo>{
                "display_name": "Timezone Region",
                "short_desc": "The timezone region to use when parsing dates",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The timezone region to use when parsing dates",
                "example_value": "Europe/Prague",
            },
        } + SpreadsheetReadDataProvider::ReadLimitOptions;

        #! The values of a format option
        const FormatValues = (
            <AllowedValueInfo>{"value": "xlsx", "display_name": "Excel (.xlsx)",
                "short_desc": "Excel 2007 and later"},
            <AllowedValueInfo>{"value": "xls", "display_name": "Excel 97-2003 (.xls)",
                "short_desc": "Excel 97-2003; at most 65536 rows and 256 columns per worksheet"},
            <AllowedValueInfo>{"value": "ods", "display_name": "OpenDocument (.ods)",
                "short_desc": "OpenDocument Spreadsheet"},
        );

        #! The limit options of reading a workbook
        const ReadLimitOptions = {
            "max_size": <DataProviderOptionInfo>{
                "display_name": "Maximum Size",
                "short_desc": "The largest spreadsheet read, in bytes",
                "type": AbstractDataProviderType::get(IntOrNothingType),
                "desc": "The largest spreadsheet read, in bytes (default 32 MiB; at most its ceiling, which is the default unless the host raises it); a larger one is "
                    "refused with `SPREADSHEET-LIMIT-ERROR`",
                "example_value": 33554432,
            },
            "max_uncompressed_size": <DataProviderOptionInfo>{
                "display_name": "Maximum Uncompressed Size",
                "short_desc": "The most bytes a compressed part of a spreadsheet may expand to",
                "type": AbstractDataProviderType::get(IntOrNothingType),
                "desc": "The most bytes that each compressed part of an `.xlsx` or `.ods` spreadsheet may expand "
                    "to when it is read (default 256 MiB; at most its ceiling, which is the default unless the host raises it); all parts together may expand to four "
                    "times the value.  A spreadsheet that expands to more is refused with `SPREADSHEET-LIMIT-ERROR`.",
                "example_value": 268435456,
            },
            "max_rows": <DataProviderOptionInfo>{
                "display_name": "Maximum Rows",
                "short_desc": "The most data rows read from a worksheet",
                "type": AbstractDataProviderType::get(IntOrNothingType),
                "desc": "The most data rows read from a worksheet (default and most 1048576); reading a worksheet "
                    "with more raises `SPREADSHEET-LIMIT-ERROR` when the next row is read",
                "example_value": 100000,
            },
        };
    }

    private {
        #! The options
        hash<auto> opts;

        #! The spreadsheet data; no value for a provider that only describes itself
        *binary data;

        #! The name of the worksheet read
        string worksheet;

        #! The columns of the worksheet: name, column letters, type and example
        list<hash<auto>> columns = ();

        #! The worksheet names, read when first needed
        *list<string> worksheet_names;
    }

    #! Creates the provider
    /** @param options the options; see @ref spreadsheetdataprovider_reading_options

        @throw SPREADSHEET-OPTION-ERROR an option is not valid
        @throw SPREADSHEET-FORMAT-ERROR the data is not a spreadsheet of a supported format, or not of the format
        given
        @throw SPREADSHEET-LIMIT-ERROR the spreadsheet exceeds a limit
        @throw SPREADSHEET-WORKSHEET-ERROR the spreadsheet has no such worksheet
        @throw SPREADSHEET-READ-ERROR the spreadsheet cannot be read
    */
    constructor(*hash<auto> options) {
        opts = checkOptions("CONSTRUCTOR-ERROR", ConstructorOptions, options) ?? {};
        if (opts.worksheet.val() && exists opts.worksheet_pattern) {
            throw "SPREADSHEET-OPTION-ERROR", "cannot provide both \"worksheet\" and \"worksheet_pattern\" "
                "options; use either one or the other";
        }
        if (exists opts.worksheet_index && (opts.worksheet.val() || exists opts.worksheet_pattern)) {
            throw "SPREADSHEET-OPTION-ERROR", "the \"worksheet_index\" option conflicts with \"worksheet\" and "
                "\"worksheet_pattern\"; give only one of them";
        }
        if (opts.headers && opts.header_names) {
            throw "SPREADSHEET-OPTION-ERROR", "cannot provide both \"headers\" and \"header_names\" options; use "
                "either one or the other";
        }
        if (exists opts.formula_field && !opts.formula_field.val()) {
            throw "SPREADSHEET-FORMULA-FIELD-ERROR", "the \"formula_field\" option must not be empty";
        }
        if (exists opts.merged_cells && !inlist(opts.merged_cells, ("first", "fill_right", "fill"))) {
            throw "SPREADSHEET-OPTION-ERROR", sprintf("invalid \"merged_cells\" option %y; expecting \"first\", "
                "\"fill_right\", or \"fill\"", opts.merged_cells);
        }
        if (opts.source_row) {
            if (opts.headers) {
                foreach string h in (opts.headers) {
                    if (trim(h) == "source_row") {
                        throw "SPREADSHEET-OPTION-ERROR", sprintf("the \"source_row\" option cannot be enabled "
                            "because \"headers\" already contains a column named %y; rename the column or disable "
                            "\"source_row\"", h);
                    }
                }
            }
            if (opts.formula_field == "source_row") {
                throw "SPREADSHEET-OPTION-ERROR", "the \"source_row\" option conflicts with \"formula_field\" set to "
                    "\"source_row\"; choose another name for \"formula_field\"";
            }
        }
        SpreadsheetOptions::checkFormat(opts.format);
        # check the limits before the data is read
        SpreadsheetOptions::getLimits(opts);
        if (!exists opts.data) {
            # a provider that describes itself
            return;
        }
        data = SpreadsheetOptions::getData(opts.data);
        remove opts.data;
        hash<auto> info = openWorksheet(\columns);
        worksheet = info.worksheet;
    }

    #! Returns the data provider name
    string getName() {
        return worksheet ?? "spreadsheet";
    }

    #! Opens a reader of the worksheet of the options
    /** @param columns returns the columns of the worksheet

        @return the reader and the name of the worksheet: \c reader and \c worksheet; the reader is closed if
        \a columns is given
    */
    private hash<auto> openWorksheet(*reference<list<hash<auto>>> columns) {
        string reader = bridge("open-reader", NOTHING, {
            "data": data,
            "format": opts.format,
            "limits": SpreadsheetOptions::getLimits(opts),
        });
        bool ok;
        on_exit if (!ok || exists columns) {
            bridge("close-reader", reader);
        }
        int index = opts.worksheet_index ?? 0;
        if (opts.worksheet.val() || exists opts.worksheet_pattern) {
            list<string> names = map $1.name, bridge("worksheets", reader).worksheets;
            index = SpreadsheetReadDataProvider::resolveWorksheet(names, opts.worksheet, opts.worksheet_pattern);
        }
        hash<auto> info = bridge("open-worksheet", reader, {
            "worksheet_index": index,
            "header_names": opts.header_names,
            "headers": opts.headers,
            "header_cells": opts.header_cells,
            "data_cells": opts.data_cells,
            "ignore_empty": opts.ignore_empty,
            "preserve_empty_rows": opts.preserve_empty_rows,
            "formula_field": opts.formula_field,
            "column_types": opts.column_types,
            "type_sample_rows": opts.type_sample_rows,
            "error_cells": opts.error_cells,
            "source_row": opts.source_row,
            "merged_cells": opts.merged_cells,
            "timezone": opts.timezone ?? TimeZone::get().region(),
        });
        if (exists columns) {
            columns = info.columns;
        }
        ok = True;
        return info + {"reader": reader};
    }

    #! Returns the 0-based index of the worksheet to read, given the worksheets of a spreadsheet
    /** @param names the names of the worksheets, in order
        @param sheet the worksheet option: a name, matched exactly or else without regard to case; a name only, never
        a position
        @param pattern a regular expression that the name of exactly one worksheet must match, if any

        @throw SPREADSHEET-WORKSHEET-ERROR no worksheet has the name or position, or matches the pattern; \c arg has
        the \c worksheet or \c worksheet_pattern and the \c available worksheet names
        @throw SPREADSHEET-OPTION-ERROR the pattern is not a valid regular expression
        @throw SPREADSHEET-WORKSHEET-AMBIGUOUS more than one worksheet matches the pattern; \c arg has the
        \c worksheet_pattern, the \c matches, and the \c available worksheet names
    */
    static int resolveWorksheet(list<string> names, *string sheet, *string pattern) {
        if (!exists pattern && !sheet.val()) {
            return 0;
        }
        if (exists pattern) {
            list<int> matches = ();
            try {
                for (int i = 0; i < names.size(); ++i) {
                    if (regex(names[i], pattern)) {
                        matches += i;
                    }
                }
            } catch (hash<ExceptionInfo> ex) {
                throw "SPREADSHEET-OPTION-ERROR", sprintf("invalid \"worksheet_pattern\" regular expression %y: "
                    "%s", pattern, ex.desc);
            }
            if (!matches) {
                throw "SPREADSHEET-WORKSHEET-ERROR", sprintf("no worksheet name matches %y; the worksheets of the "
                    "spreadsheet are: %y", pattern, names), {"worksheet_pattern": pattern, "available": names};
            }
            if (matches.size() > 1) {
                list<string> matched = map names[$1], matches;
                throw "SPREADSHEET-WORKSHEET-AMBIGUOUS", sprintf("%d worksheet names match %y: %y; the pattern must "
                    "match exactly one of the worksheets of the spreadsheet: %y", matches.size(), pattern, matched,
                    names), {"worksheet_pattern": pattern, "matches": matched, "available": names};
            }
            return matches[0];
        }
        for (int i = 0; i < names.size(); ++i) {
            if (names[i] == sheet) {
                return i;
            }
        }
        for (int i = 0; i < names.size(); ++i) {
            if (names[i].lwr() == sheet.lwr()) {
                return i;
            }
        }
        throw "SPREADSHEET-WORKSHEET-ERROR", sprintf("the spreadsheet has no worksheet %y; its worksheets are: %y",
            sheet, names), {"worksheet": sheet, "available": names};
    }

    #! Returns the names of the worksheets of the spreadsheet
    /** @return the names of the worksheets in workbook order
    */
    list<string> getWorksheetNames() {
        if (!data) {
            return ();
        }
        if (!exists worksheet_names) {
            string reader = bridge("open-reader", NOTHING, {
                "data": data,
                "format": opts.format,
                "limits": SpreadsheetOptions::getLimits(opts),
            });
            on_exit bridge("close-reader", reader);
            hash<auto> info = bridge("worksheets", reader);
            worksheet_names = map $1.name, info.worksheets;
        }
        return worksheet_names;
    }

    #! Returns an iterator for zero or more records matching the search options
    /** Each call reads the worksheet from its start.

        @param where_cond the search criteria
        @param search_options the search options after processing by validateSearchOptions()
    */
    private AbstractDataProviderRecordIterator searchRecordsImpl(*hash<auto> where_cond, *hash<auto> search_options) {
        AbstractIterator i = data
            ? new SpreadsheetRecordIterator(openWorksheet().reader, self, \logCaughtError())
            : new ListIterator();
        return new DefaultRecordIterator(i, where_cond, search_options, getRecordType());
    }

    #! Returns the description of the record type: a field for each column of the worksheet
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        hash<string, AbstractDataField> rv = {};
        foreach hash<auto> col in (columns) {
            hash<auto> field = {
                "name": col.name,
                "display_name": col.name,
                "desc": sprintf("Column %s (%y) of worksheet %y; type %s", col.column, col.name, worksheet,
                    col.type),
                "type": ColumnTypes{col.type},
            };
            if (exists col.example) {
                field.example_value = col.example;
            }
            rv{col.name} = new QoreDataField(field);
        }
        if (rv && exists opts.formula_field) {
            rv{opts.formula_field} = new QoreDataField(opts.formula_field, "The formulas of the cells of the row "
                "by their references, or no value if none of them has a formula",
                AbstractDataProviderType::get(new Type("*hash<string, string>")));
        }
        if (rv && opts.source_row) {
            rv.source_row = new QoreDataField("source_row", "The 1-based physical row number in the worksheet",
                AbstractDataProviderType::get(IntType));
        }
        return rv;
    }

    #! Returns the names of the worksheets of the spreadsheet as the names of the child providers
    private *list<string> getChildProviderNamesImpl() {
        return getWorksheetNames();
    }

    #! Returns a provider that reads the given worksheet, or @ref nothing if the spreadsheet has no such worksheet
    private *AbstractDataProvider getChildProviderImpl(string child_name) {
        if (!inlist(child_name, getWorksheetNames())) {
            return;
        }
        return new SpreadsheetReadDataProvider(opts - ("worksheet_pattern", "worksheet_index") + {
            "data": data,
            "worksheet": child_name,
        });
    }

    #! Returns data provider static info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }

    #! Runs a Java operation of the module; a spreadsheet refused for a limit is logged as well
    private auto bridge(string op, *string handle, *hash<auto> args) {
        return SpreadsheetBridge::callLogged(\logCaughtError(), self.className(), op, handle, args);
    }
}

# Iterates the records of a worksheet, read from the Java reader in batches; not exported
class SpreadsheetRecordIterator inherits AbstractIterator {
    private {
        # the handle of the Java reader; no value once the worksheet has been read
        *string reader;
        # the current batch and the position in it
        list<hash<auto>> batch = ();
        int pos = -1;
        # the provider, which is kept as its logCaughtError() method is called for an error, and that method: a method
        # reference does not keep its object
        SpreadsheetReadDataProvider provider;
        code log;
    }

    constructor(string reader, SpreadsheetReadDataProvider provider, code log) {
        self.reader = reader;
        self.provider = provider;
        self.log = log;
    }

    private:internal {
        #! The unique hash of the object that made the reader, and closes it
        /** Copied with the other members, and set for a deserialized object: a copy, also one whose copy() was refused
            or ended by a limit before it started, is not this object, and its destructor leaves what the original holds
        */
        transient string owner = self.uniqueHash();
    }

    destructor() {
        if (owner != self.uniqueHash()) {
            return;
        }
        close();
    }

    #! Refused: its reader has a single owner
    /** @throw ITERATOR-ERROR the iterator cannot be copied
    */
    copy() {
        throw "ITERATOR-ERROR", sprintf("a %s cannot be copied: its reader has a single owner", self.className());
    }

    # moves to the next record; returns False at the end of the worksheet
    bool next() {
        if (++pos < batch.size()) {
            return True;
        }
        batch = ();
        pos = -1;
        if (!reader) {
            return False;
        }
        bool ok;
        on_exit if (!ok) {
            close();
        }
        batch = SpreadsheetBridge::callLogged(log, provider.className(), "next", reader,
            {"count": SpreadsheetReadDataProvider::BatchSize});
        ok = True;
        if (!batch) {
            close();
            return False;
        }
        pos = 0;
        return True;
    }

    # returns the current record
    hash<auto> getValue() {
        if (pos < 0 || pos >= batch.size()) {
            throw "ITERATOR-ERROR", sprintf("the %s is not on a valid record", self.className());
        }
        return batch[pos];
    }

    # returns True if the iterator is on a record
    bool valid() {
        return pos >= 0 && pos < batch.size();
    }

    # closes the Java reader of the handle
    private close() {
        if (reader) {
            string r = remove reader;
            SpreadsheetBridge::callLogged(log, provider.className(), "close-reader", r);
        }
    }
}
}

# -*- mode: qore; indent-tabs-mode: nil -*-
# Qore ExcelReadDataProvider class definition

/*  ExcelReadDataProvider.qc Copyright 2021 - 2026 Qore Technologies, s.r.o.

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

#! the ExcelDataProvider namespace. All classes used in the ExcelDataProvider module should be inside this namespace
public namespace ExcelDataProvider {
#! Designates a cell location in a worksheet
public hashdecl CellLocationInfo {
    #! The column name
    string column;
    #! The row number
    int row;
}

#! Designates a range of cells
public hashdecl CellRangeInfo {
    #! The start cell
    hash<CellLocationInfo> start;
    #! The end cell
    hash<CellLocationInfo> end;
}

#! Provides a data provider for reading EXCEL files
public class ExcelReadDataProvider inherits DataProvider::AbstractDataProvider {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "type": "ExcelReadDataProvider",
            "supports_read": True,
            "supports_search_expressions": True,
            "expressions": AbstractDataProvider::GenericExpressions,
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

        #! The default number of data rows sampled to infer the types of the columns
        const DefaultTypeSampleRows = 100;

        #! The column type of each kind of value of TabularProfiler::classify()
        const InferredTypes = {
            "int": "int",
            "number": "float",
            "bool": "bool",
            "date": "date",
            "string": "string",
        };

        #! The column types of the \c column_types option
        const ColumnTypes = {
            "string": AbstractDataProviderType::get(StringOrNothingType),
            "int": AbstractDataProviderType::get(IntOrNothingType),
            "float": AbstractDataProviderType::get(FloatOrNothingType),
            "number": AbstractDataProviderType::get(NumberOrNothingType),
            "bool": AbstractDataProviderType::get(BoolOrNothingType),
            "date": AbstractDataProviderType::get(DateOrNothingType),
            "any": AbstractDataProviderType::anyDataType,
        };

        #! Constructor options
        const ConstructorOptions = {
            "column_types": <DataProviderOptionInfo>{
                "display_name": "Column Types",
                "short_desc": "The type of columns whose type is not inferred from their values",
                "type": AbstractDataProviderType::get(AutoHashOrNothingType),
                "desc": "The type of each column whose type is given rather than inferred from the first rows "
                    "(see `type_sample_rows`), by column name: `string`, `int`, `float`, `number`, `bool`, `date`, or "
                    "`any`.\n\n"
                    "Values are converted to the column's type: `string` converts numbers, booleans and dates to "
                    "text (for example identifiers stored as numbers); `int` accepts numbers without a fraction; "
                    "`float` and `number` accept numbers; `bool` accepts booleans; `date` accepts dates; `any` "
                    "returns every value as stored.  A value that the type does not accept raises "
                    "`EXCEL-COLUMN-TYPE-ERROR`.  A column that is not a column of the worksheet, or an unknown type, "
                    "raises `EXCEL-READ-OPTION-ERROR`.  Columns are only typed when the worksheet has headers.",
                "example_value": {"Order No": "string", "Amount": "number"},
            },
            "data": <DataProviderOptionInfo>{
                "display_name": "Input Data",
                "short_desc": "Excel data to process",
                "type": AbstractDataProviderTypeMap."data",
                "desc": "Excel data to process; conflicts with `stream` and `path`",
            },
            "data_cells": <DataProviderOptionInfo>{
                "display_name": "Data Cells",
                "short_desc": "The range of cells for data to process",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The range of cells for data to process",
                "example_value": "b2:f10",
            },
            "error_cells": <DataProviderOptionInfo>{
                "display_name": "Error Cells",
                "short_desc": "How cells with an error such as #DIV/0! or #N/A are read",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "How cells with an error, such as `#DIV/0!`, `#N/A` or `#VALUE!`, and formulas whose result is "
                    "an error are read:\n\n"
                    "- `fail` (the default): the read fails with `EXCEL-CELL-ERROR`, naming the worksheet, cell, "
                    "column and error, unless `error_field` is set\n"
                    "- `null`: the cell has no value\n"
                    "- `text`: the cell's value is the error's text, such as `#DIV/0!`, in any column\n\n"
                    "With `error_field`, the errors of each record are also returned in a field of their own, and "
                    "error cells are read as no value unless this option is `text`.",
                "default_value": "fail",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "value": "fail",
                        "display_name": "Fail",
                        "short_desc": "The read fails at the first error cell",
                        "desc": "The read fails with `EXCEL-CELL-ERROR` at the first error cell, unless `error_field` "
                            "is set",
                    },
                    <AllowedValueInfo>{
                        "value": "null",
                        "display_name": "No Value",
                        "short_desc": "Error cells have no value",
                        "desc": "Error cells are read as no value",
                    },
                    <AllowedValueInfo>{
                        "value": "text",
                        "display_name": "Error Text",
                        "short_desc": "Error cells are read as the error's text",
                        "desc": "Error cells are read as the error's text, such as `#DIV/0!`, in any column",
                    },
                ),
            },
            "merged_cells": <DataProviderOptionInfo>{
                "display_name": "Merged Cells",
                "short_desc": "How the cells of merged ranges are read",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "How the cells of a merged range are read, in the header row and in the data:\n\n"
                    "- `first` (the default): a merged range's value is in its first cell only, as the file stores "
                    "it, and its other cells are empty\n"
                    "- `fill_right`: each cell of the range's first row has the range's value, so that a group name "
                    "merged over several columns names each of them; the rows of the range below its first are "
                    "empty\n"
                    "- `fill`: each cell of the range has the range's value\n\n"
                    "Only the rows that the file holds are read: an empty row under a merged range is not added.",
                "default_value": "first",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "value": "first",
                        "display_name": "First Cell",
                        "short_desc": "The value is in the range's first cell only",
                    },
                    <AllowedValueInfo>{
                        "value": "fill_right",
                        "display_name": "Fill Right",
                        "short_desc": "Each cell of the range's first row has its value",
                    },
                    <AllowedValueInfo>{
                        "value": "fill",
                        "display_name": "Fill",
                        "short_desc": "Each cell of the range has its value",
                    },
                ),
            },
            "error_field": <DataProviderOptionInfo>{
                "display_name": "Error Field",
                "short_desc": "Return the errors of each row's cells in a field with this name",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The name of an extra field added to every record with the errors of the row's cells: a "
                    "hash of the error text (such as `#DIV/0!`) by column name, or `NOTHING` if none of the "
                    "record's cells is an error.  Error cells are then accepted: they are read as no value, or as "
                    "their text if `error_cells` is `text`.  The name must not be the name of a column of the "
                    "worksheet or of the `formula_field`; a name that is raises `EXCEL-READ-OPTION-ERROR`.",
                "example_value": "_errors",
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
                    "`EXCEL-FORMULA-FIELD-ERROR`.  If not set, records have no formula field and formulas are "
                    "not read.",
                "example_value": "_formulas",
            },
            "header_cells": <DataProviderOptionInfo>{
                "display_name": "Header Cells",
                "short_desc": "The range of cells for headers or a row number",
                "type": AbstractDataProviderType::get(SoftStringType),
                "desc": "The range of cells for headers or a row number",
                "example_value": "a1:f10",
            },
            "header_names": <DataProviderOptionInfo>{
                "display_name": "Header Names?",
                "short_desc": "Should header rows be used as output field names?",
                "type": AbstractDataProviderType::get(SoftBoolType),
                "desc": "If `True` then the object will parse the header names from the first header row, in this "
                    "case if `header_cells` is not set explicitly, it will be assumed to be the first row",
            },
            "headers": <DataProviderOptionInfo>{
                "display_name": "Output Headers",
                "short_desc": "List of header / column names for the data iterated",
                "type": AbstractDataProviderType::get(new Type("softlist<string>")),
                "desc": "List of header / column names for the data iterated; if this is present, then "
                    "`header_names` must be `False`",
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
            "path": <DataProviderOptionInfo>{
                "display_name": "Excel Input Path",
                "short_desc": "The location of the Excel data",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The location of the Excel data; mutually exclusive with `data` and `stream`; "
                    "resolved with a call to "
                    "[FileLocationHandler::getBinaryStreamFromLocation()](https://qoretechnologies.com/"
                    "manual/qorus/current/qore/modules/FileLocationHandler/html/"
                    "class_file_location_handler_1_1_file_location_handler.html"
                    "#a29c2338efc901a6b8f24542505e2a094)",
            },
            "source_row": <DataProviderOptionInfo>{
                "display_name": "Include Source Row",
                "short_desc": "Include the physical 1-based worksheet row number in each record",
                "type": AbstractDataProviderType::get(SoftBoolType),
                "desc": "If `True`, adds an integer field `source_row` to every returned record (and to the "
                    "provider's record type when the worksheet has headers) containing the physical 1-based row "
                    "number in the worksheet — the row number shown in Excel, counting title rows, header rows, "
                    "and blank rows (skipped or preserved).  In a multi-sheet workbook, numbering restarts at `1` "
                    "for each worksheet.\n\n"
                    "If `False` (the default), records and the record type are unchanged.\n\n"
                    "If the input already has a column named `source_row`, or if `headers`, `formula_field`, or "
                    "`error_field` uses the name `source_row`, the provider raises `EXCEL-READ-OPTION-ERROR` rather "
                    "than overwriting or silently renaming the column: at construction for `headers`, "
                    "`formula_field`, and `error_field` collisions, and at the first `getRecordType()` or read "
                    "(`searchRecords()`) when headers are read from the worksheet via `header_names` or "
                    "`header_cells`.  The collision check is case-sensitive unless `tolwr` is `True` (`Source_Row` "
                    "without `tolwr` is not a collision).",
                "default_value": False,
            },
            "stream": <DataProviderOptionInfo>{
                "display_name": "Excel Input Stream",
                "short_desc": "An input stream for Excel data",
                "type": AbstractDataProviderType::get(new Type("InputStream")),
                "desc": "An input stream for Excel data; mutually exclusive with `data` and `path`",
            },
            "timezone": <DataProviderOptionInfo>{
                "display_name": "Timezone Region",
                "short_desc": "The timezone region to use when parsing dates",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The timezone region to use when parsing dates",
                "example_value": "Europe/Prague",
            },
            "tolwr": <DataProviderOptionInfo>{
                "display_name": "Convert Headers to Lower Case",
                "short_desc": "Convert all header names to lower case",
                "type": AbstractDataProviderType::get(SoftBoolType),
                "desc": "If `True` (default `False`), all automatically-detected header names will be converted to "
                    "lower case letters",
            },
            "type_sample_rows": <DataProviderOptionInfo>{
                "display_name": "Type Sample Rows",
                "short_desc": "The number of rows read to infer the type of each column",
                "type": AbstractDataProviderType::get(SoftIntType),
                "desc": "The number of data rows read to infer the type of each column from its values; `0` reads "
                    "every value as stored, with columns of any type.\n\n"
                    "A column whose values in these rows are all whole numbers is an `int` column, numbers a "
                    "`float` column, booleans a `bool` column, dates a `date` column, and text a `string` column; "
                    "a column with values of different kinds, or with no values, is returned as stored (`any`).  "
                    "Empty cells and error cells are not counted.  The types are those of the spreadsheet profile.  "
                    "A later value that its column's type does not accept raises `EXCEL-COLUMN-TYPE-ERROR`, which "
                    "names the remedies: giving the column's type with `column_types`, or sampling more rows.  "
                    "Columns are only typed when the worksheet has headers.",
                "default_value": DefaultTypeSampleRows,
            },
            "worksheet": <DataProviderOptionInfo>{
                "display_name": "Worksheet Name",
                "short_desc": "The name of the worksheet to iterate",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The name of the worksheet to iterate, matched without regard to case, or its 0-based position as a string; if missing, the first worksheet is processed; conflicts with `worksheet_pattern`.  An unknown worksheet raises `EXCEL-WORKSHEET-NOT-FOUND`, which lists the worksheets of the file",
                "metadata": {
                    OptionInteractionsKey: (<DataProviderOptionInteraction>{
                        "kind": OI_Conflicts,
                        "option": "worksheet_pattern",
                        "desc": "a worksheet is chosen either by name or by pattern",
                    },),
                },
            },
            "worksheet_pattern": <DataProviderOptionInfo>{
                "display_name": "Worksheet Name Pattern",
                "short_desc": "A regular expression matching the name of the worksheet to iterate",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "A regular expression that the name of exactly one worksheet must match, for files whose "
                    "worksheet name changes from file to file, such as `Jan 2026` and `Feb 2026`: use `^\\w+ \\d{4}$`, "
                    "or `(?i)^export` to match without regard to case; the pattern is searched in the name, so "
                    "anchor it with `^` and `$` to match the whole name.  No match raises "
                    "`EXCEL-WORKSHEET-NOT-FOUND` and more than one match raises `EXCEL-WORKSHEET-AMBIGUOUS`, both "
                    "listing the worksheets of the file; conflicts with `worksheet`",
                "example_value": "^Export_\\d{8}$",
                "metadata": {
                    OptionInteractionsKey: (<DataProviderOptionInteraction>{
                        "kind": OI_Conflicts,
                        "option": "worksheet",
                        "desc": "a worksheet is chosen either by name or by pattern",
                    },),
                },
            },
        };
    }

    private {
        #! The input stream for the Excel data; copied to a temporary file on first use, then released
        *InputStream i;

        #! Only a stream opened here belongs to the provider and can be handed to the first reader
        bool path_stream;

        #! The Excel data given with the \c data option; copied to a temporary file on first use, then released
        *binary data;

        #! The Excel data in a temporary file, created on first use
        /** The workbook is opened once for each use (record type and records, worksheet names, worksheet providers),
            and an input stream can only be read once, so it is copied to a file, in bounded memory, and opened from
            there
        */
        *Priv::ExcelFileHolder file;

        #! Serializes copying the input on first use
        Mutex data_lock();

        #! Serializes resolution of the worksheet name
        Mutex sheet_lock();

        #! The name of the object
        string name;

        #! the name of the worksheet
        string sheet;

        #! the regular expression that the name of the worksheet to iterate must match, if any
        *string sheet_pattern;

        #! True once the worksheet to iterate has been resolved against the worksheets of the file
        bool sheet_resolved;

        #! dummy iterator
        bool dummy;

        #! Excel iteration options
        *hash<auto> opts;
    }

    #! Creates the ExcelReadDataProvider with the input data path and optionally an option hash
    /** @param path the location of the input file; resolved with a call to
        @ref FileLocationHandler::FileLocationHandler::getBinaryStreamFromLocation()
        @param opts a hash of optional options

        @throw EXCEL-READ-OPTION-ERROR invalid or unknown option; invalid data type for option; \c "header_names"
        is @ref True "True" and \c "headers" is also present; unknown field type
        @throw EXCEL-INVALID-LOCATION invalid excel location or range string
    */
    constructor(string path, *hash<auto> opts) {
        # uncontrolled Java calls (QDOM_UNCONTROLLED_API): sandboxed code is refused up front (qore#5741)
        DataProviderActionCatalog::checkSandboxAccess(ExcelDataProvider::AppName);
        openPath(path);
        name = path;
        self.opts = processCellOptions(checkOptions("EXCEL-READ-OPTION-ERROR", ConstructorOptions, opts));
        sheet = self.opts.worksheet ?? "";
        sheet_pattern = self.opts.worksheet_pattern;
    }

    #! Creates the ExcelReadDataProvider with the input data stream and optionally an option hash
    /** @param stream the input stream to iterate
        @param opts a hash of optional options

        @throw EXCEL-READ-OPTION-ERROR invalid or unknown option; invalid data type for option; \c "header_names"
        is @ref True "True" and \c "headers" is also present; unknown field type
        @throw EXCEL-INVALID-LOCATION invalid excel location or range string
    */
    constructor(InputStream stream, *hash<auto> opts) {
        # uncontrolled Java calls (QDOM_UNCONTROLLED_API): sandboxed code is refused up front (qore#5741)
        DataProviderActionCatalog::checkSandboxAccess(ExcelDataProvider::AppName);
        i = stream;
        self.opts = processCellOptions(checkOptions("EXCEL-READ-OPTION-ERROR", ConstructorOptions, opts));
        name = sprintf("stream=%s", stream.uniqueHash());
        sheet = self.opts.worksheet ?? "";
        sheet_pattern = self.opts.worksheet_pattern;
    }

    #! Creates the object from constructor options
    /**
        @throw EXCEL-READ-OPTION-ERROR invalid or unknown option; invalid data type for option; \c "header_names"
        is @ref True "True" and \c "headers" is also present; unknown field type
        @throw EXCEL-INVALID-LOCATION invalid excel location or range string
    */
    constructor(*hash<auto> options) {
        # uncontrolled Java calls (QDOM_UNCONTROLLED_API): sandboxed code is refused up front (qore#5741)
        DataProviderActionCatalog::checkSandboxAccess(ExcelDataProvider::AppName);
        @debug {
            LoggerWrapper::debug("ExcelReadDataProvider::constructor() options: %y", options);
        }
        *hash<auto> copts = processCellOptions(checkOptions("EXCEL-READ-OPTION-ERROR", ConstructorOptions, options));
        sheet = copts.worksheet ?? "";
        sheet_pattern = copts.worksheet_pattern;
        if (copts.path) {
            if (copts.stream) {
                error("EXCEL-READ-OPTION-ERROR", "cannot provide both \"stream\" and \"path\" options; use either "
                    "one or the other");
            }
            if (copts.data) {
                error("EXCEL-READ-OPTION-ERROR", "cannot provide both \"data\" and \"path\" options; use either "
                    "one or the other");
            }
            openPath(copts.path);
            name = copts.path;
        } else if (copts.stream) {
            if (copts.data) {
                error("EXCEL-READ-OPTION-ERROR", "cannot provide both \"data\" and \"stream\" options; use either "
                    "one or the other");
            }
            i = copts.stream;
            name = sprintf("excel-stream=%s", i.uniqueHash());
        } else if (exists copts.data) {
            # Handle binary data input
            data = binary(copts.data);
            name = sprintf("excel-data=%s", self.uniqueHash());
        }
        self.opts = copts - ("stream", "path", "worksheet", "worksheet_pattern", "data");
        if (!i && !exists data) {
            # no input: a provider without worksheets or records
            data = binary();
            name = "excel";
            dummy = True;
        }
    }

    #! Returns the object name
    string getName() {
        return name;
    }

    #! Validates option combinations and parses cell range options
    /** @throw EXCEL-READ-OPTION-ERROR \c "headers" and \c "header_names" are both given, \c type_sample_rows is
        negative, \c error_cells is not \c fail, \c null, or \c text, \c column_types gives an unknown type, or
        \c source_row collides with \c headers, \c formula_field, or \c error_field
        @throw EXCEL-INVALID-LOCATION invalid excel location or range string
        @throw EXCEL-FORMULA-FIELD-ERROR the \c formula_field option is an empty string
    */
    static *hash<auto> processCellOptions(*hash<auto> opts) {
        if (opts) {
            # parsed ranges replace the range strings, so the hash must accept any value type
            opts = {} + opts;
        }
        if (opts.worksheet.val() && exists opts.worksheet_pattern) {
            throw "EXCEL-READ-OPTION-ERROR", "cannot provide both \"worksheet\" and \"worksheet_pattern\" "
                "options; use either one or the other";
        }
        if (exists opts.formula_field && !opts.formula_field.val()) {
            throw "EXCEL-FORMULA-FIELD-ERROR", "the \"formula_field\" option must not be empty";
        }
        if (exists opts.type_sample_rows && opts.type_sample_rows < 0) {
            throw "EXCEL-READ-OPTION-ERROR", sprintf("the \"type_sample_rows\" option must be 0 or more; got %d",
                opts.type_sample_rows);
        }
        if (exists opts.error_cells && !inlist(opts.error_cells, ("fail", "null", "text"))) {
            throw "EXCEL-READ-OPTION-ERROR", sprintf("invalid \"error_cells\" option %y; expecting \"fail\", "
                "\"null\", or \"text\"", opts.error_cells);
        }
        foreach hash<auto> i in (opts.column_types.pairIterator()) {
            if (!ColumnTypes{i.value}) {
                throw "EXCEL-READ-OPTION-ERROR", sprintf("the \"column_types\" option gives column %y the type %y; "
                    "expecting one of: %y", i.key, i.value, keys ColumnTypes);
            }
        }
        if (opts.headers && opts.header_names) {
            throw "EXCEL-READ-OPTION-ERROR", "cannot provide both \"headers\" and \"header_names\" options; use "
                "either one or the other";
        }
        if (opts.source_row) {
            if (opts.headers) {
                foreach string h in (opts.headers) {
                    string effective = opts.tolwr ? h.lwr() : h;
                    if (effective == "source_row") {
                        throw "EXCEL-READ-OPTION-ERROR", sprintf("the \"source_row\" option cannot be enabled "
                            "because \"headers\" already contains a column named %y; rename the column or disable "
                            "\"source_row\"", h);
                    }
                }
            }
            if (opts.formula_field == "source_row") {
                throw "EXCEL-READ-OPTION-ERROR", "the \"source_row\" option conflicts with \"formula_field\" set to "
                    "\"source_row\"; choose another name for \"formula_field\"";
            }
            if (opts.error_field == "source_row") {
                throw "EXCEL-READ-OPTION-ERROR", "the \"source_row\" option conflicts with \"error_field\" set to "
                    "\"source_row\"; choose another name for \"error_field\"";
            }
        }
        if (opts.header_cells) {
            opts.header_cells = ExcelReadDataProvider::parseRange(opts.header_cells);
        }
        if (opts.data_cells) {
            opts.data_cells = ExcelReadDataProvider::parseRange(opts.data_cells);
            if (opts.header_cells) {
                if (ExcelReadDataProvider::getColumnIndex(opts.header_cells.start.column)
                        > ExcelReadDataProvider::getColumnIndex(opts.data_cells.start.column)) {
                    throw "EXCEL-INVALID-LOCATION", sprintf("start column for header cells (%y) is after the start "
                        "column for data cells (%y)", opts.header_cells.start, opts.data_cells.start);
                }
                if (opts.header_cells.start.row > opts.data_cells.start.row) {
                    throw "EXCEL-INVALID-LOCATION", sprintf("start row for header cells (%y) is after the start row "
                        "for data cells  (%y)", opts.header_cells.start, opts.data_cells.start);
                }
            }
        }
        return opts;
    }

    #! Parses a string that designates a range of cells (ex: \c "a1:e10")
    /** @throw EXCEL-INVALID-LOCATION invalid excel location or range string
    */
    static hash<CellRangeInfo> parseRange(string range) {
        (*string start, *string end) = (range =~ x/^((?:[a-z]+)?[0-9]+)(?::((?:[a-z]+)?[0-9]+))?$/i);
        if (!start) {
            throw "EXCEL-INVALID-LOCATION", sprintf("range %y does not have the format [a-z]+[0-9]+:[a-z]+[0-9]+", range);
        }
        hash<CellRangeInfo> rv = <CellRangeInfo>{
            "start": ExcelReadDataProvider::parseCellLocation(start),
        };
        if (end) {
            rv.end = ExcelReadDataProvider::parseCellLocation(end);
            if (ExcelReadDataProvider::getColumnIndex(rv.start.column)
                    > ExcelReadDataProvider::getColumnIndex(rv.end.column)) {
                throw "EXCEL-INVALID-LOCATION", sprintf("start column (%y) is after the end column (%y)", start, end);
            }
            if (rv.start.row > rv.end.row) {
                throw "EXCEL-INVALID-LOCATION", sprintf("start row (%y) is after the end row (%y)", start, end);
            }
        } else {
            rv.end = <CellLocationInfo>{
                "column": "-",
                "row": -1,
            };
        }
        return rv;
    }

    #! Returns the zero-based index of a column name (ex: \c "a" -> 0, \c "z" -> 25, \c "aa" -> 26)
    /** Column names are case-insensitive; \c "-" (no column given) is the first column
    */
    static int getColumnIndex(string column) {
        if (column == "-") {
            return 0;
        }
        string col = column.upr();
        int rv = 0;
        for (int n = 0; n < col.length(); ++n) {
            rv = rv * 26 + (ord(col[n]) - ord("A") + 1);
        }
        return rv - 1;
    }

    #! Parses a string that designates a cell location (ex: \c "a1")
    /** @throw EXCEL-INVALID-LOCATION invalid excel location or range string
    */
    static hash<CellLocationInfo> parseCellLocation(string location) {
        *list<*string> row_values = (location =~ x/^(?:[a-z]+)?([0-9]+)$/i);
        hash<CellLocationInfo> rv = <CellLocationInfo>{
            "column": (location =~ x/^([a-z]+)[0-9]+/i)[0] ?? "-",
            "row": (row_values[1] ?? row_values[0] ?? -1).toInt(),
        };
        if (rv.row < 1) {
            throw "EXCEL-INVALID-LOCATION", sprintf("row %y is invalid, rows numbers must be >= 1", rv.row);
        }
        return rv;
    }

    #! Open in the constructor as before, but let the first reader claim the stream under data_lock
    private openPath(string path) {
        i = FileLocationHandler::getBinaryStreamFromLocation(path);
        i.unassignThread();
        path_stream = True;
    }

    #! Returns the workbook file, copying the input to it on first use
    /** The input is copied once and released; every later use of the workbook opens the file, so the record type,
        the records, the worksheet names, and the worksheet providers can be acquired in any order

        @return the workbook file
    */
    private ExcelFile getWorkbookFile() {
        return getFileHolder().getFile();
    }

    #! Returns the holder of the workbook file, copying the input to the file on first use
    private:internal Priv::ExcelFileHolder getFileHolder() {
        AutoLock al(data_lock);
        if (!file) {
            if (path_stream) {
                i.reassignThread();
            }
            on_error if (path_stream) {
                i.unassignThread();
            }
            file = new Priv::ExcelFileHolder(new ExcelFile(exists data ? new BinaryInputStream(data) : i));
            remove i;
            remove data;
        }
        return file;
    }

    #! A copy has the file together with the original
    /** An input stream can only be read once: if it was not read yet, it is copied to the file now, for both
    */
    copy(ExcelReadDataProvider old) {
        if (i) {
            remove i;
            file = old.getFileHolder();
        }
    }

    #! Resolves the worksheet to iterate against the worksheets of the file
    /** @throw EXCEL-WORKSHEET-NOT-FOUND no worksheet has the name or position, or matches the pattern
        @throw EXCEL-WORKSHEET-AMBIGUOUS more than one worksheet matches the pattern
    */
    private resolveSheet() {
        AutoLock al(sheet_lock);
        if (sheet_resolved) {
            return;
        }
        sheet = ExcelReadDataProvider::resolveWorksheet(getChildProviderNamesImpl() ?? (), sheet, sheet_pattern);
        sheet_resolved = True;
    }

    #! Returns the name of the worksheet to read, given the worksheets of a file
    /** @param names the names of the worksheets of the file, in order
        @param sheet the worksheet option: a name, matched without regard to case, or a 0-based position
        as a string; an empty string means the first worksheet
        @param pattern a regular expression that the name of exactly one worksheet must match, if any

        @return the name of the worksheet to read, or an empty string for the first worksheet

        @throw EXCEL-WORKSHEET-NOT-FOUND no worksheet has the name or position, or matches the pattern; \c arg has
        the \c worksheet or \c worksheet_pattern and the \c available worksheet names
        @throw EXCEL-READ-OPTION-ERROR the pattern is not a valid regular expression
        @throw EXCEL-WORKSHEET-AMBIGUOUS more than one worksheet matches the pattern; \c arg has the
        \c worksheet_pattern, the \c matches, and the \c available worksheet names
    */
    static string resolveWorksheet(list<string> names, string sheet, *string pattern) {
        if (exists pattern) {
            list<string> matches;
            try {
                matches = select names, regex($1, pattern);
            } catch (hash<ExceptionInfo> ex) {
                throw "EXCEL-READ-OPTION-ERROR", sprintf("invalid \"worksheet_pattern\" regular expression %y: "
                    "%s", pattern, ex.desc);
            }
            if (!matches) {
                throw "EXCEL-WORKSHEET-NOT-FOUND", sprintf("no worksheet name matches %y; the worksheets of the file "
                    "are: %y", pattern, names), {"worksheet_pattern": pattern, "available": names};
            }
            if (matches.size() > 1) {
                throw "EXCEL-WORKSHEET-AMBIGUOUS", sprintf("%d worksheet names match %y: %y; the pattern must match "
                    "exactly one of the worksheets of the file: %y", matches.size(), pattern, matches, names),
                    {"worksheet_pattern": pattern, "matches": matches, "available": names};
            }
            return matches[0];
        }
        if (!sheet.val()) {
            return sheet;
        }
        foreach string name in (names) {
            if (name.lwr() == sheet.lwr()) {
                return name;
            }
        }
        # a 0-based position
        if (sheet =~ /^[0-9]+$/ && sheet.toInt() < names.size()) {
            return names[sheet.toInt()];
        }
        throw "EXCEL-WORKSHEET-NOT-FOUND", sprintf("worksheet %y does not exist; the worksheets of the file are: %y",
            sheet, names), {"worksheet": sheet, "available": names};
    }

    #! Each search owns its position and the resources of a separate workbook reader
    private ExcelIterator getIterator() {
        resolveSheet();
        ExcelIterator i = new ExcelIterator(getWorkbookFile().getPath(), sheet);
        on_error i.close();
        ExcelReadDataProvider::configureIterator(i, opts);
        return i;
    }

    #! Configures an iterator from processed options
    /** When the iterator has headers, the types of its columns are set: those of the \c column_types option, and the
        others inferred from the first \c type_sample_rows data rows, which are read for that

        @param it the iterator to configure
        @param opts options already processed by processCellOptions()

        @throw EXCEL-READ-OPTION-ERROR \c column_types names a column that is not a column of the sheet,
        \c error_field is the name of a column or of another extra field, or \c source_row collides with an existing
        column or extra field
    */
    static configureIterator(ExcelIterator it, *hash<auto> opts) {
        # set first: the header row is read with the merged cells as set (qore#7751)
        if (opts.merged_cells && opts.merged_cells != "first") {
            it.setMergedCells(opts.merged_cells);
        }
        if (opts.header_cells) {
            it.setHeaderCells(opts.header_cells.start.column, opts.header_cells.start.row,
                opts.header_cells.end.column, opts.header_cells.end.row);
        } else if (opts.header_names) {
            # Default to row 1 for headers when header_names is true and no header_cells specified
            it.setHeaderCells("-", 1, "-", 1);
        } else if (opts.headers) {
            it.setHeaders(opts.headers);
        }
        if (opts.tolwr) {
            it.setHeadersToLower();
        }
        if (opts.timezone) {
            it.setZone(opts.timezone);
        }
        if (opts.data_cells) {
            it.setDataCells(opts.data_cells.start.column, opts.data_cells.start.row, opts.data_cells.end.column,
                opts.data_cells.end.row);
        }
        if (opts.ignore_empty) {
            it.setIgnoreEmpty(True);
        }
        it.setPreserveEmptyRows(opts.preserve_empty_rows ?? False);
        # set last: the name is checked against the headers
        if (exists opts.formula_field) {
            it.setFormulaField(opts.formula_field);
        }
        it.setErrorCells(opts.error_cells ?? "fail");
        if (exists opts.error_field) {
            it.setErrorField(opts.error_field);
        }
        if (opts.source_row) {
            it.setSourceRow(True);
        }
        ExcelReadDataProvider::setColumnTypes(it, opts);
    }

    #! Returns the type of each column inferred from the values of sample records
    /** The values are classified as the spreadsheet profile classifies them
        (@ref DataProvider::TabularProfiler::classify() "TabularProfiler::classify()"); text is not parsed: a value
        of text is text.  A column whose values are all whole numbers is an \c int column, numbers a \c float
        column, booleans a \c bool column, dates a \c date column, and text a \c string column; a column with
        values of different kinds, or with no values, is an \c any column.

        @param recs the sample records
        @param columns the columns

        @return the type of each column
    */
    static hash<string, string> inferColumnTypes(*softlist<auto> recs, list<string> columns) {
        hash<string, string> rv;
        foreach string col in (columns) {
            hash<string, bool> kinds;
            foreach hash<auto> rec in (recs) {
                auto v = rec{col};
                switch (v.typeCode()) {
                    case NT_NOTHING:
                    case NT_NULL:
                        break;
                    case NT_STRING:
                        kinds.string = True;
                        break;
                    default:
                        kinds{TabularProfiler::classify(v).type} = True;
                        break;
                }
            }
            string type = "any";
            if (kinds.size() == 1) {
                type = InferredTypes{kinds.firstKey()} ?? "any";
            } else if (kinds.size() == 2 && kinds.int && kinds.number) {
                type = "float";
            }
            rv{col} = type;
        }
        return rv;
    }

    #! Sets the types of the columns of an iterator: those of the \c column_types option, and the others inferred
    #! from the first data rows
    /** @throw EXCEL-READ-OPTION-ERROR \c column_types names a column that is not a column of the worksheet
    */
    static setColumnTypes(ExcelIterator it, *hash<auto> opts) {
        list<string> headers = it.getHeaders() ?? ();
        if (!headers) {
            # without headers, the fields of each record are named by their cells, so columns have no type
            return;
        }
        hash<string, string> types;
        foreach hash<auto> i in (opts.column_types.pairIterator()) {
            if (!inlist(i.key, headers)) {
                throw "EXCEL-READ-OPTION-ERROR", sprintf("the \"column_types\" option names column %y, which is not "
                    "a column of the worksheet; the columns are: %y", i.key, headers);
            }
            types{i.key} = i.value;
        }
        int sample_rows = opts.type_sample_rows ?? DefaultTypeSampleRows;
        if (sample_rows) {
            # the given types win over the inferred ones
            types = ExcelReadDataProvider::inferColumnTypes(it.sample(sample_rows), headers) + types;
        }
        if (types) {
            it.setColumnTypes(types, keys opts.column_types, sample_rows);
        }
    }

    #! Returns the record type of an iterator configured from processed options
    /** @param it the configured iterator
        @param sheet the name of the worksheet
        @param opts options already processed by processCellOptions()

        @return the fields of the records: the columns, and the formula, error, and \c source_row fields if the
        corresponding options are set
    */
    static hash<string, AbstractDataField> getIteratorRecordType(ExcelIterator it, string sheet, *hash<auto> opts) {
        *hash<auto> types = it.getColumnTypes();
        hash<string, AbstractDataField> rv = map {
            $1: new QoreDataField($1, "Excel sheet " + sheet + " column " + $1,
                ColumnTypes{types{$1}} ?? AbstractDataProviderType::anyDataType)
        }, it.getHeaders();
        if (rv && exists opts.formula_field) {
            rv{opts.formula_field} = new QoreDataField(opts.formula_field, "The formulas of the cells of the row "
                "by cell reference, or NOTHING if none of them holds a formula",
                AbstractDataProviderType::get(AutoHashOrNothingType));
        }
        if (rv && exists opts.error_field) {
            rv{opts.error_field} = new QoreDataField(opts.error_field, "The errors of the cells of the row by column, "
                "or NOTHING if none of them is an error", AbstractDataProviderType::get(AutoHashOrNothingType));
        }
        if (rv && opts.source_row) {
            rv.source_row = new QoreDataField("source_row", "The physical 1-based row number in the worksheet",
                AbstractDataProviderType::get(IntType));
        }
        return rv;
    }

    #! Returns an iterator for zero or more records matching the search options
    /** @param where_cond the search criteria
        @param search_options the search options after processing by validateSearchOptions()
    */
    private AbstractDataProviderRecordIterator searchRecordsImpl(*hash<auto> where_cond, *hash<auto> search_options) {
        if (dummy) {
            return new DefaultRecordIterator(new ListIterator(), where_cond, search_options, {});
        }
        ExcelIterator it = getIterator();
        ExcelSearchIterator rows(it);
        return new DefaultRecordIterator(rows, where_cond, search_options,
            ExcelReadDataProvider::getIteratorRecordType(it, sheet, opts));
    }

    #! Returns the description of the record type, if any
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        if (dummy) {
            return {};
        }
        ExcelIterator it = getIterator();
        on_exit it.close();
        return ExcelReadDataProvider::getIteratorRecordType(it, sheet, opts);
    }

    #! Returns a list of child data provider names, if any
    /** @return a list of child data provider names, if any
    */
    private *list<string> getChildProviderNamesImpl() {
        if (dummy) {
            return;
        }
        return ExcelIterator::getWorksheets(getWorkbookFile().getPath());
    }

    #! Returns the given child provider or @ref nothing if the given child is unknown
    /** @return the given child provider or @ref nothing if the given child is unknown
    */
    private *AbstractDataProvider getChildProviderImpl(string child_name) {
        *hash<string, bool> sheets = map {$1: True}, getChildProviderNamesImpl();
        if (sheets{child_name}) {
            return new ExcelWorksheetReadDataProvider(getWorkbookFile(), name, child_name,
                opts);
        }
    }

    #! Returns data provider static info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}

#! Owns the Java reader until DefaultRecordIterator releases its input, including at a search limit
class ExcelSearchIterator inherits AbstractIterator {
    private {
        ExcelIterator reader;
    }

    constructor(ExcelIterator reader) {
        self.reader = reader;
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
        Priv::JavaObjectCloser::close(reader);
    }

    #! Refused: its reader has a single owner
    /** @throw ITERATOR-ERROR the iterator cannot be copied
    */
    copy() {
        throw "ITERATOR-ERROR", sprintf("a %s cannot be copied: its reader has a single owner", self.className());
    }

    bool next() {
        return reader.next();
    }

    bool valid() {
        return reader.valid();
    }

    hash<auto> getValue() {
        return reader.getValue();
    }
}

} # ExcelDataProvider namespace

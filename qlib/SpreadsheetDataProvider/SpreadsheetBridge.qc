# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore SpreadsheetBridge class definition

/*  SpreadsheetBridge.qc Copyright 2026 Qore Technologies, s.r.o.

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
# Runs the module's Java operations; not exported
/*  The Java operations are the fixed operations of the SpreadsheetJavaBridge module, which declares the
    UNCONTROLLED_API functional domain, and so is relieved of a caller's restriction from uncontrolled APIs for its
    own code (qore#8523), and runs each operation in a system-policy capability; this module declares no such
    domain, so none of its own code is relieved.
    The operation is chosen by this module's code; the handles of the Java readers and writers are random strings
    that name objects held by the bridge module.
*/
final class SpreadsheetBridge {
    # runs a Java operation
    /*  @param op the operation
        @param handle the handle of the Java reader or writer of the operation, as an earlier operation returned it
        @param args the arguments of the operation
    */
    static auto call(string op, *string handle, *hash<auto> args) {
        switch (op) {
            case "open-reader":
                return SpreadsheetJavaBridge::SpreadsheetJavaBridge::openReader(args.data, args.format, args.limits);
            case "worksheets":
                return SpreadsheetJavaBridge::SpreadsheetJavaBridge::worksheets(handle);
            case "open-worksheet":
                return SpreadsheetJavaBridge::SpreadsheetJavaBridge::openWorksheet(handle, args);
            case "next":
                return SpreadsheetJavaBridge::SpreadsheetJavaBridge::next(handle, args.count);
            case "grid":
                return SpreadsheetJavaBridge::SpreadsheetJavaBridge::grid(handle, args.max_rows);
            case "strict-sheet":
                return SpreadsheetJavaBridge::SpreadsheetJavaBridge::strictSheet(args.data, args.sheet, args.limits,
                    args.formats, args.columns);
            case "strict-headings":
                return SpreadsheetJavaBridge::SpreadsheetJavaBridge::strictHeadings(args.data, args.sheet, args.limits);
            case "strict-layout":
                return SpreadsheetJavaBridge::SpreadsheetJavaBridge::strictLayout(args.data, args.sheet, args.limits);
            case "close-reader":
                SpreadsheetJavaBridge::SpreadsheetJavaBridge::closeReader(handle);
                return;
            case "open-writer":
                return SpreadsheetJavaBridge::SpreadsheetJavaBridge::openWriter(args.format, args.limits);
            case "add-worksheet":
                SpreadsheetJavaBridge::SpreadsheetJavaBridge::addWorksheet(handle, args);
                return;
            case "write-rows":
                SpreadsheetJavaBridge::SpreadsheetJavaBridge::writeRows(handle, args.rows);
                return;
            case "finish":
                return SpreadsheetJavaBridge::SpreadsheetJavaBridge::finish(handle);
            case "close-writer":
                SpreadsheetJavaBridge::SpreadsheetJavaBridge::closeWriter(handle);
                return;
        }
        throw "SPREADSHEET-BRIDGE-ERROR", sprintf("unknown spreadsheet operation %y", op);
    }

    # runs a Java operation for a provider, and logs a workbook refused for a limit with the provider's logger
    /*  The refusal is raised as SPREADSHEET-LIMIT-ERROR, and logged at error level so that the host sees it also when
        the caller handles the exception; the message names the provider class, the operation and the limit only, as
        the exception's description can hold values of the workbook.

        @param log the provider's logCaughtError() method
        @param cls the provider's class name
        @param op the operation
        @param handle the handle of the Java reader or writer of the operation
        @param args the arguments of the operation
    */
    static auto callLogged(code log, string cls, string op, *string handle, *hash<auto> args) {
        try {
            return SpreadsheetBridge::call(op, handle, args);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "SPREADSHEET-LIMIT-ERROR") {
                *string limit = (ex.desc =~ x/\((max_[a-z_]+)/)[0];
                call_function(log, "%s: a spreadsheet was refused in operation %y because it exceeds the %s limit "
                    "(SPREADSHEET-LIMIT-ERROR)", cls, op, limit ?? "format's");
            }
            rethrow;
        }
    }
}

class SpreadsheetOptions {
    # returns the limits of the options, checked: the defaults for those that are not set
    /*  @throw SPREADSHEET-OPTION-ERROR a limit is less than 1 or more than its ceiling
    */
    static hash<auto> getLimits(*hash<auto> opts) {
        hash<auto> c = SpreadsheetJavaBridge::SpreadsheetJavaBridge::getLimitCeilings();
        return {
            "max_size": SpreadsheetOptions::getLimit(opts, "max_size", DefaultMaxSize, c.max_size),
            "max_uncompressed_size": SpreadsheetOptions::getLimit(opts, "max_uncompressed_size",
                DefaultMaxUncompressedSize, c.max_uncompressed_size),
            "max_rows": SpreadsheetOptions::getLimit(opts, "max_rows", MaxRowsLimit, c.max_rows),
        };
    }

    # returns a limit; the default is the ceiling if the ceiling is lower
    private static int getLimit(*hash<auto> opts, string name, int default_value, int ceiling) {
        if (!exists opts{name}) {
            return min(default_value, ceiling);
        }
        int v = opts{name};
        if (v < 1 || v > ceiling) {
            throw "SPREADSHEET-OPTION-ERROR", sprintf("option %y must be between 1 and %d; got %d", name, ceiling,
                v);
        }
        return v;
    }

    # checks a format option
    /*  @throw SPREADSHEET-OPTION-ERROR the format is not supported
    */
    static *string checkFormat(*string format) {
        if (exists format && !inlist(format, Formats)) {
            throw "SPREADSHEET-OPTION-ERROR", sprintf("unsupported spreadsheet format %y; expecting one of %y",
                format, Formats);
        }
        return format;
    }

    # returns the binary data of a data option
    /*  @throw SPREADSHEET-OPTION-ERROR the value is not binary data or a Base64 string
    */
    static binary getData(auto data) {
        switch (data.typeCode()) {
            case NT_BINARY:
                return data;
            case NT_STRING:
                try {
                    return parse_base64_string(data);
                } catch (hash<ExceptionInfo> ex) {
                    throw "SPREADSHEET-OPTION-ERROR", sprintf("the spreadsheet data is a string that is not valid "
                        "Base64: %s", ex.desc);
                }
        }
        throw "SPREADSHEET-OPTION-ERROR", sprintf("the spreadsheet data must be binary data or a Base64 string; got "
            "type %y", data.type());
    }
}
}

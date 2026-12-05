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
# Runs the module's Java operations; not exported, so only the module's own code can use it
/*  Java classes are uncontrolled APIs, which a sandbox that refuses them refuses to the code that it governs, also
    when the module's code calls them for that code.  Every Java call of the module is therefore made in run(), which
    the module's initialization, which no sandbox governs, registers as a system-policy capability
    (SandboxManager::createSystemPolicyCall()), with the declared capability-domain relief of qore#8624 where the
    Qore library has it (HAVE_SYSTEM_POLICY_CALL_RELIEF), so that a caller restricted from uncontrolled APIs can use
    it while the generic Java classes stay refused to that caller.

    The capability is a fixed operation: it reads a workbook given as data or writes one to data, with the module's
    Java classes, which open no file and no connection, start no thread and load no class by a name from the data.
    It checks that its arguments are plain data.  Nothing of the module's Program leaves it: the Java readers and
    writers stay in a registry of the capability and the module's code holds only their integer handles, its results
    are checked to be plain data, and every error is raised again with a string description and plain data only,
    outside the handler, so that no Java exception object reaches the caller.  The capability is kept in a
    private:internal member, which neither subclasses nor sandboxed code can read, and the class is final and not
    exported.
*/
final class SpreadsheetBridge {
    private:internal {
        # the capability that runs run()
        static code cap;

        # the Java readers and writers by handle, the next handle, and the lock of both
        static hash<string, object> handles = {};
        static int next_handle = 1;
        static Mutex handle_lck();
    }

    # registers the capability; called once, by the module's initialization
    static init() {
        if (cap) {
            throw "SPREADSHEET-BRIDGE-ERROR", "the spreadsheet capability is already registered";
        }
        # the only place where the capability is created; the relief of qore#8624 lifts a caller's
        # PO_NO_UNCONTROLLED_APIS for the capability's own code, and the restriction classes that qore#7832 step 1
        # implies for the Java classes that it calls; the class bits relieve nothing on a Qore without step 1
%ifdef HAVE_SYSTEM_POLICY_CALL_RELIEF
        cap = SandboxManager::createSystemPolicyCall(\SpreadsheetBridge::run(), QDOM_UNCONTROLLED_API
            | QDOM_FILESYSTEM | QDOM_NETWORK | QDOM_EXTERNAL_PROCESS);
%else
        cap = SandboxManager::createSystemPolicyCall(\SpreadsheetBridge::run());
%endif
    }

    # runs a Java operation
    /*  @param op the operation
        @param handle the handle of the Java reader or writer of the operation, as an earlier operation returned it
        @param args the arguments of the operation
    */
    static auto call(string op, *int handle, *hash<auto> args) {
        SpreadsheetBridge::checkData(args, op);
        return call_function(cap, op, handle, args);
    }

    # checks that a value is plain data, so that no object or callback of the caller runs in the capability
    /*  @throw SPREADSHEET-OPTION-ERROR the value is or holds a value that is not plain data
    */
    static checkData(auto v, string op) {
        switch (v.typeCode()) {
            case NT_LIST:
                map SpreadsheetBridge::checkData($1, op), v;
                return;
            case NT_HASH:
                map SpreadsheetBridge::checkData($1, op), v.iterator();
                return;
        }
        if (SpreadsheetBridge::isPlainData(v)) {
            return;
        }
        throw "SPREADSHEET-OPTION-ERROR", sprintf("a value of type %y cannot be given to spreadsheet operation %y; "
            "only strings, numbers, booleans, dates, binary data, and lists and hashes of them are accepted",
            v.type(), op);
    }

    # returns True if a value is plain data: strings, numbers, booleans, dates, binary, and lists and hashes of them
    static bool isPlainData(auto v) {
        switch (v.typeCode()) {
            case NT_NOTHING:
            case NT_NULL:
            case NT_STRING:
            case NT_INT:
            case NT_FLOAT:
            case NT_NUMBER:
            case NT_BOOLEAN:
            case NT_DATE:
            case NT_BINARY:
                return True;
            case NT_LIST:
                foreach auto e in (v) {
                    if (!SpreadsheetBridge::isPlainData(e)) {
                        return False;
                    }
                }
                return True;
            case NT_HASH:
                foreach auto e in (v.iterator()) {
                    if (!SpreadsheetBridge::isPlainData(e)) {
                        return False;
                    }
                }
                return True;
        }
        return False;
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
    static auto callLogged(code log, string cls, string op, *int handle, *hash<auto> args) {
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

    # the capability: runs an operation; nothing but plain data leaves it, in its result or in an error
    private:internal static auto run(string op, *int handle, *hash<auto> args) {
        hash<ExceptionInfo> err;
        try {
            auto rv = SpreadsheetBridge::runOp(op, handle, args);
            if (!SpreadsheetBridge::isPlainData(rv)) {
                throw "SPREADSHEET-BRIDGE-ERROR", sprintf("spreadsheet operation %y returned a value that is not "
                    "plain data", op);
            }
            return rv;
        } catch (hash<ExceptionInfo> ex) {
            err = ex;
        }
        # raised outside the handler, so that the error does not chain the original one, which can hold Java objects
        string errcode = (err.err.typeCode() == NT_STRING && err.err =~ /^SPREADSHEET-/)
            ? err.err
            : "SPREADSHEET-ERROR";
        string desc = err.desc.typeCode() == NT_STRING ? err.desc : "";
        if (errcode != err.err) {
            desc = sprintf("%s: %s", err.err.typeCode() == NT_STRING ? err.err : "error", desc);
        }
        throw errcode, desc, SpreadsheetBridge::isPlainData(err.arg) ? err.arg : NOTHING;
    }

    # runs an operation
    private:internal static auto runOp(string op, *int handle, *hash<auto> args) {
        switch (op) {
            case "open-reader": {
                SpreadsheetLimits limits = SpreadsheetBridge::getLimits(args.limits);
                return SpreadsheetBridge::addHandle(new SpreadsheetReader(args.data, args.format, limits));
            }
            case "worksheets": {
                SpreadsheetReader r = SpreadsheetBridge::reader(handle);
                return {
                    "format": r.getFormat(),
                    "worksheets": r.getSheets() ?? (),
                };
            }
            case "open-worksheet": {
                SpreadsheetReader r = SpreadsheetBridge::reader(handle);
                if (exists args.timezone) {
                    r.setTimeZone(args.timezone);
                }
                r.setHeaderRow(args.header_row);
                if (args.headers) {
                    r.setHeaders(args.headers);
                }
                if (exists args.start_row) {
                    r.setStartRow(args.start_row);
                }
                if (exists args.error_cells) {
                    r.setErrorCells(args.error_cells);
                }
                if (args.column_types) {
                    r.setColumnTypes(args.column_types);
                }
                if (exists args.type_sample_rows) {
                    r.setTypeSampleRows(args.type_sample_rows);
                }
                if (exists args.worksheet_index) {
                    r.openSheetIndex(args.worksheet_index);
                } else {
                    r.openSheet(args.worksheet);
                }
                return {
                    "worksheet": r.getSheetName(),
                    "columns": r.getColumns() ?? (),
                };
            }
            case "next": {
                SpreadsheetReader r = SpreadsheetBridge::reader(handle);
                return r.next(args.count) ?? ();
            }
            case "close-reader": {
                SpreadsheetReader r = SpreadsheetBridge::reader(handle);
                SpreadsheetBridge::removeHandle(handle);
                r.close();
                return;
            }
            case "open-writer": {
                SpreadsheetLimits limits = SpreadsheetBridge::getLimits(args.limits);
                return SpreadsheetBridge::addHandle(new SpreadsheetWriter(args.format, limits));
            }
            case "add-worksheet": {
                SpreadsheetWriter w = SpreadsheetBridge::writer(handle);
                w.addSheet(args.name, args.headers, args.write_headers);
                return;
            }
            case "write-rows": {
                SpreadsheetWriter w = SpreadsheetBridge::writer(handle);
                w.writeRows(args.rows);
                return;
            }
            case "finish": {
                SpreadsheetWriter w = SpreadsheetBridge::writer(handle);
                return w.finish();
            }
            case "close-writer": {
                SpreadsheetWriter w = SpreadsheetBridge::writer(handle);
                SpreadsheetBridge::removeHandle(handle);
                w.close();
                return;
            }
        }
        throw "SPREADSHEET-BRIDGE-ERROR", sprintf("unknown spreadsheet operation %y", op);
    }

    # registers a Java reader or writer and returns its handle
    private:internal static int addHandle(object obj) {
        handle_lck.lock();
        on_exit handle_lck.unlock();
        int h = next_handle++;
        handles{h} = obj;
        return h;
    }

    # removes a handle
    private:internal static removeHandle(int handle) {
        handle_lck.lock();
        on_exit handle_lck.unlock();
        remove handles{handle};
    }

    # returns the Java object of a handle, or nothing if there is none
    private:internal static *object getHandle(*int handle) {
        if (!exists handle) {
            return;
        }
        handle_lck.lock();
        on_exit handle_lck.unlock();
        return handles{handle};
    }

    # returns the Java reader of an operation
    private:internal static SpreadsheetReader reader(*int handle) {
        *object obj = SpreadsheetBridge::getHandle(handle);
        if (!(obj instanceof SpreadsheetReader)) {
            throw "SPREADSHEET-BRIDGE-ERROR", "the operation needs a spreadsheet reader";
        }
        return obj;
    }

    # returns the Java writer of an operation
    private:internal static SpreadsheetWriter writer(*int handle) {
        *object obj = SpreadsheetBridge::getHandle(handle);
        if (!(obj instanceof SpreadsheetWriter)) {
            throw "SPREADSHEET-BRIDGE-ERROR", "the operation needs a spreadsheet writer";
        }
        return obj;
    }

    # returns the Java limits of the checked limit values
    private:internal static SpreadsheetLimits getLimits(hash<auto> limits) {
        return new SpreadsheetLimits(limits.max_size, limits.max_uncompressed_size, limits.max_rows, MaxColumns);
    }
}

# The ceilings of the limit options, which only trusted code may change; not exported
class SpreadsheetCeilings {
    private:internal {
        # the ceilings
        static hash<SpreadsheetLimitInfo> ceilings = <SpreadsheetLimitInfo>{
            "max_size": DefaultMaxSize,
            "max_uncompressed_size": DefaultMaxUncompressedSize,
            "max_rows": MaxRowsLimit,
        };
        static Mutex lck();
    }

    # returns the ceilings
    static hash<SpreadsheetLimitInfo> get() {
        lck.lock();
        on_exit lck.unlock();
        return ceilings;
    }

    # sets the ceilings; the caller has checked the values and that the calling code may
    static set(hash<SpreadsheetLimitInfo> h) {
        lck.lock();
        on_exit lck.unlock();
        ceilings = h;
    }
}

# The limits and options of the module's providers; not exported
class SpreadsheetOptions {
    # returns the limits of the options, checked: the defaults for those that are not set
    /*  @throw SPREADSHEET-OPTION-ERROR a limit is less than 1 or more than its ceiling
    */
    static hash<auto> getLimits(*hash<auto> opts) {
        hash<SpreadsheetLimitInfo> c = SpreadsheetCeilings::get();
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

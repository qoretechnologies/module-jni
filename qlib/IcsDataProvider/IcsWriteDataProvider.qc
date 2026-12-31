# -*- mode: qore; indent-tabs-mode: nil -*-
# Qore IcsWriteDataProvider class definition

/*  IcsWriteDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! the IcsDataProvider namespace
public namespace IcsDataProvider {
#! Provides a data provider for writing ICS (iCalendar) files
/** The file or stream is written only with commit() or
    @ref DataProvider::AbstractDataProvider::finishCreate() "finishCreate()"; a provider that is released with records that
    were neither written nor given up with rollback() raises an exception

    The records stay in memory until they are written or given up; trusted code can limit them with
    @ref DataProvider::AbstractDataProcessor::setKeepLimit() "setKeepLimit()".
*/
public class IcsWriteDataProvider inherits DataProvider::AbstractDataProvider {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "type": "IcsWriteDataProvider",
            "supports_create": True,
            "has_record": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = {
            "path": <DataProviderOptionInfo>{
                "display_name": "ICS Output Path",
                "short_desc": "The location to write the ICS file",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The location for the output ICS data file; mutually exclusive with `stream`.\n\n"
                    "The output location is handled by a call to "
                    "[FileLocationHandler::getOutputStreamForLocation()](https://qoretechnologies.com/"
                    "manual/qorus/current/qore/modules/FileLocationHandler/html/"
                    "class_file_location_handler_1_1_file_location_handler.html"
                    "#a46f7e9cc0e76e0d7e30cae79513cd35)",
                "example_value": "file:///path/to/output.ics",
            },
            "stream": <DataProviderOptionInfo>{
                "display_name": "ICS Output Stream",
                "short_desc": "An output stream for ICS data",
                "type": AbstractDataProviderType::get(new Type("OutputStream")),
                "desc": "An output stream for ICS data; mutually exclusive with `path`",
            },
            "content_type": <DataProviderOptionInfo>{
                "display_name": "Content Type",
                "short_desc": "Type of calendar component to write",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The type of iCalendar component to write: \"events\" (default) or \"todos\"",
                "default_value": "events",
                "allowed_values": (
                    <AllowedValueInfo>{
                        "value": "events",
                        "display_name": "Events",
                        "short_desc": "Write VEVENT components",
                        "desc": "Write VEVENT (calendar event) components with fields for dates, "
                            "location, attendees, recurrence, categories, and alarms",
                    },
                    <AllowedValueInfo>{
                        "value": "todos",
                        "display_name": "To-dos",
                        "short_desc": "Write VTODO components",
                        "desc": "Write VTODO (task/to-do) components with fields for due date, "
                            "completion status, priority, percent complete, and categories",
                    },
                ),
            },
        };
    }

    private:internal {
        # private:internal: a subclass, which code restricted from the file system can declare, cannot read or
        # change them (qore#7811)
        #! The output: the path, the stream, or neither
        Priv::WriteProviderOutput output;

        #! The name of the object
        string name;

        #! The ICS writer object
        IcsWriter writer;

        #! Records created count
        int created = 0;

        #! The content type to write: "events" or "todos"
        string content_type = "events";
    }

    #! Creates the IcsWriteDataProvider with the output path and optionally an option hash
    constructor(string path, *hash<auto> opts) {
        # uncontrolled Java calls (QDOM_UNCONTROLLED_API): sandboxed code is refused up front (qore#5741)
        DataProviderActionCatalog::checkSandboxAccess(IcsDataProvider::AppName);
        *hash<auto> copts = checkOptions("ICS-WRITE-OPTION-ERROR", ConstructorOptions, opts);
        if (copts.stream) {
            error("ICS-WRITE-OPTION-ERROR", "cannot provide \"stream\" option when path is given as first "
                "argument; use either one or the other");
        }
        if (copts.path) {
            error("ICS-WRITE-OPTION-ERROR", "cannot provide \"path\" option when path is given as first "
                "argument");
        }
        output = new Priv::WriteProviderOutput(path);
        name = path;
        content_type = copts.content_type ?? "events";
        writer = new IcsWriter(content_type);
    }

    #! Creates the IcsWriteDataProvider with an output stream and optionally an option hash
    constructor(OutputStream stream, *hash<auto> opts) {
        # uncontrolled Java calls (QDOM_UNCONTROLLED_API): sandboxed code is refused up front (qore#5741)
        DataProviderActionCatalog::checkSandboxAccess(IcsDataProvider::AppName);
        *hash<auto> copts = checkOptions("ICS-WRITE-OPTION-ERROR", ConstructorOptions, opts);
        if (copts.path) {
            error("ICS-WRITE-OPTION-ERROR", "cannot provide \"path\" option when stream is given as first "
                "argument; use either one or the other");
        }
        if (copts.stream) {
            error("ICS-WRITE-OPTION-ERROR", "cannot provide \"stream\" option when stream is given as first "
                "argument");
        }
        output = new Priv::WriteProviderOutput(NOTHING, stream);
        name = sprintf("ics-stream=%s", stream.uniqueHash());
        content_type = copts.content_type ?? "events";
        writer = new IcsWriter(content_type);
    }

    #! Creates the object from constructor options
    constructor(*hash<auto> options) {
        # uncontrolled Java calls (QDOM_UNCONTROLLED_API): sandboxed code is refused up front (qore#5741)
        DataProviderActionCatalog::checkSandboxAccess(IcsDataProvider::AppName);
        *hash<auto> copts = checkOptions("ICS-WRITE-OPTION-ERROR", ConstructorOptions, options);
        content_type = copts.content_type ?? "events";
        if (copts.path) {
            if (copts.stream) {
                error("ICS-WRITE-OPTION-ERROR", "cannot provide both \"stream\" and \"path\" options; use either "
                    "one or the other");
            }
            output = new Priv::WriteProviderOutput(copts.path);
            name = copts.path;
        } else if (copts.stream) {
            output = new Priv::WriteProviderOutput(NOTHING, copts.stream);
            name = sprintf("ics-stream=%s", copts.stream.uniqueHash());
        } else {
            output = new Priv::WriteProviderOutput();
            name = "ics-data";
        }
        writer = new IcsWriter(content_type);
    }

    #! Returns the object name
    string getName() {
        return name;
    }

    #! Destroys the provider; nothing is written
    /** The file or stream stays as it was, unless commit() or
        @ref DataProvider::AbstractDataProvider::finishCreate() "finishCreate()" was called

        @throw ICS-WRITE-ERROR there is an output path or stream, and records were created that were neither written
        nor returned by a call, and that were not given up with rollback(); not raised for an object of a derived
        class, nor if an exception raised after the creation of the provider ends its scope
    */
    destructor() {
        # the writer holds only memory, so it is not closed: the code that the provider was lent to may be refused Java
        # calls
        remove writer;
        if (output && Class::getClass(self).getPathName() == "IcsDataProvider::IcsWriteDataProvider") {
            output.checkLost("ICS-WRITE-ERROR", name);
        }
    }

    #! Refused: its output has a single owner
    /** @throw ICS-WRITE-ERROR the provider cannot be copied
    */
    copy() {
        throw "ICS-WRITE-ERROR", sprintf("a %s cannot be copied: its output has a single owner", self.className());
    }

    #! Creates a single record (event or todo) in the data provider
    private *hash<auto> createRecordImpl(hash<auto> rec, *hash<auto> create_options) {
        if (keep_limited) {
            keepValue("ics-write", rec);
            on_error cancelKeptRecord();
            writer.writeRecord(rec);
            acceptKeptRecord();
        } else {
            writer.writeRecord(rec);
        }
        ++created;
        output.recordCreated();
        return rec;
    }

    #! Commits (writes) the ICS file
    /** Call this method when all records were created; without it or
        @ref DataProvider::AbstractDataProvider::finishCreate() "finishCreate()", nothing is written.  All errors of the
        output are raised, also those of a transfer in the background; if the call fails, a remote location does not
        get a part of the data as complete data, while a local file, which is replaced when it is opened, keeps the
        part that was written.  No more records can be created after the call.

        If the call fails, each further call raises the same error, until rollback() is called; to try again, create a
        new provider.

        Without an output path and stream, nothing is written.
    */
    commit() {
        output.checkWritten();
        if (!writer) {
            return;
        }
        # taken out first: the writer is not used again if it cannot be closed, or if code of the output calls this
        # provider
        IcsWriter w = remove writer;
        # after the writer is gone
        on_exit releaseAllKept();
        on_exit {
            w.close();
            delete w;
        }
        output.write(sub (OutputStream os) { w.writeToStream(os); });
    }

    #! Gives up the records: nothing is written
    /** No more records can be created after the call
    */
    rollback() {
        output.setDone();
        if (writer) {
            # taken out first: the records are given up even if the writer cannot be closed
            on_exit releaseAllKept();
            IcsWriter w = remove writer;
            w.close();
            delete w;
        }
    }

    #! Completes the create operations: writes the ICS data to its path or stream, if any
    /** @return the generated ICS data and the number of records in it, if there is no output path or stream;
        otherwise no value is returned
    */
    private *hash<GeneratedDataInfo> finishCreateImpl() {
        if (output.hasOutput()) {
            commit();
            return;
        }
        # the data must be read before commit() closes the writer
        on_exit commit();
        return <GeneratedDataInfo>{
            "data": getData(),
            "record_count": created,
        };
    }

    #! Returns the data as binary
    binary getData() {
        if (!writer) {
            throw "ICS-WRITE-ERROR", "writer has already been committed";
        }
        binary rv = writer.getBytes();
        output.setDone();
        return rv;
    }

    #! Returns the number of records created
    int getCreatedCount() {
        return created;
    }

    #! Returns the description of the record type, if any
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        if (content_type == "todos") {
            return IcsDataProvider::getIcsTodoRecordType();
        }
        return IcsDataProvider::getIcsRecordType();
    }

    #! Returns data provider static info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}
} # IcsDataProvider namespace

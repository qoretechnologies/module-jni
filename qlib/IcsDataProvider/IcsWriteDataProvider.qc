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
        #! The output path
        *string path;

        #! The output stream
        *OutputStream stream;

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
        self.path = path;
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
        self.stream = stream;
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
            path = copts.path;
            name = path;
        } else if (copts.stream) {
            stream = copts.stream;
            name = sprintf("ics-stream=%s", stream.uniqueHash());
        } else {
            name = "ics-data";
        }
        writer = new IcsWriter(content_type);
    }

    #! Returns the object name
    string getName() {
        return name;
    }

    #! Releases the writer
    /** A provider that created no record does not change its file or stream: it may have been made to get information;
        call commit() to write a file without records
    */
    destructor() {
        if (created) {
            commit();
        } else if (writer) {
            writer.close();
            delete writer;
        }
    }

    #! Creates a single record (event or todo) in the data provider
    private *hash<auto> createRecordImpl(hash<auto> rec, *hash<auto> create_options) {
        writer.writeRecord(rec);
        ++created;
        return rec;
    }

    #! Commits (writes) the ICS file
    commit() {
        if (!writer) {
            return;
        }
        on_exit {
            writer.close();
            delete writer;
        }
        if (path) {
            OutputStreamWrapper os = FileLocationHandler::getOutputStreamForLocation(path);
            on_exit {
                os.close();
                os.waitForIo();
            }
            writer.writeToStream(os);
        } else if (stream) {
            writer.writeToStream(stream);
        }
    }

    #! Completes the create operations: writes the ICS data to its path or stream, if any
    /** @return the generated ICS data and the number of records in it, if there is no output path or stream;
        otherwise no value is returned
    */
    private *hash<GeneratedDataInfo> finishCreateImpl() {
        if (path || stream) {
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
        return writer.getBytes();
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

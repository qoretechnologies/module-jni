# -*- mode: qore; indent-tabs-mode: nil -*-
# Qore OdtWriteDataProvider class definition

/*  OdtWriteDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! the OdtDataProvider namespace. All classes used in the OdtDataProvider module should be inside this namespace
public namespace OdtDataProvider {
#! Provides a data provider for writing ODT documents (.odt format)
/** The file or stream is written only with commit() or
    @ref DataProvider::AbstractDataProvider::finishCreate() "finishCreate()"; a provider that is released with records that
    were neither written nor given up with rollback() raises an exception

    The records stay in memory until they are written or given up; trusted code can limit them with
    @ref DataProvider::AbstractDataProcessor::setKeepLimit() "setKeepLimit()".
*/
public class OdtWriteDataProvider inherits DataProvider::AbstractDataProvider {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "type": "OdtWriteDataProvider",
            "supports_create": True,
            "has_record": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = {
            "path": <DataProviderOptionInfo>{
                "display_name": "ODT Output Path",
                "short_desc": "The location to write the ODT document",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The location for the output ODT document data file; mutually exclusive with "
                    "`stream`.\n\n"
                    "The output location is handled by a call to "
                    "[FileLocationHandler::getOutputStreamForLocation()](https://qoretechnologies.com/"
                    "manual/qorus/current/qore/modules/FileLocationHandler/html/"
                    "class_file_location_handler_1_1_file_location_handler.html"
                    "#a46f7e9cc0e76e0d7e30cae79513cd35)",
                "example_value": "document.odt",
            },
            "stream": <DataProviderOptionInfo>{
                "display_name": "ODT Output Stream",
                "short_desc": "An output stream for ODT data",
                "type": AbstractDataProviderType::get(new Type("OutputStream")),
                "desc": "An output stream for ODT data; mutually exclusive with `path`",
            },
            "content_type": <DataProviderOptionInfo>{
                "display_name": "Content Type",
                "short_desc": "Type of content to write",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The type of content to write to the ODT document.\n\n"
                    "- `\"paragraphs\"` — writes styled paragraphs with text and heading styles\n"
                    "- `\"table\"` — writes structured tabular data with column headers",
                "default_value": "paragraphs",
                "example_value": "paragraphs",
                "allowed_values": (
                    <AllowedValueInfo>{"value": "paragraphs", "display_name": "Paragraphs",
                        "short_desc": "Write styled paragraphs with text and heading styles",
                        "desc": "Write styled paragraphs with text and heading styles"},
                    <AllowedValueInfo>{"value": "table", "display_name": "Table",
                        "short_desc": "Write structured tabular data",
                        "desc": "Write structured tabular data"},
                ),
            },
            "headers": <DataProviderOptionInfo>{
                "display_name": "Column Headers",
                "short_desc": "List of column headers for table mode",
                "type": AbstractDataProviderType::get(new Type("softlist<string>")),
                "desc": "List of column header names for `\"table\"` mode. If not provided, headers "
                    "will be auto-detected from the keys of the first record",
            },
            "title": <DataProviderOptionInfo>{
                "display_name": "Document Title",
                "short_desc": "Title to add at the beginning",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "Optional title to add as a `Heading1` at the beginning of the document",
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

        #! The ODT writer object
        OdtWriter writer;

        #! The options
        *hash<auto> opts;

        #! Records created count
        int created = 0;
    }

    #! Creates the OdtWriteDataProvider with the output path and optionally an option hash
    /** @param path the output file path
        @param opts a hash of optional options

        @throw ODT-WRITE-OPTION-ERROR invalid or unknown option; conflicting options
    */
    constructor(string path, *hash<auto> opts) {
        # uncontrolled Java calls (QDOM_UNCONTROLLED_API): sandboxed code is refused up front (qore#5741)
        DataProviderActionCatalog::checkSandboxAccess(OdtDataProvider::AppName);
        *hash<auto> copts = checkOptions("ODT-WRITE-OPTION-ERROR", ConstructorOptions, opts);
        if (copts.stream) {
            error("ODT-WRITE-OPTION-ERROR", "cannot provide \"stream\" option when path is given as first "
                "argument; use either one or the other");
        }
        if (copts.path) {
            error("ODT-WRITE-OPTION-ERROR", "cannot provide \"path\" option when path is given as first "
                "argument");
        }
        output = new Priv::WriteProviderOutput(path);
        name = path;
        self.opts = copts - ("path", "stream");
        setupWriter();
    }

    #! Creates the OdtWriteDataProvider with an output stream and optionally an option hash
    /** @param stream the output stream to write to
        @param opts a hash of optional options

        @throw ODT-WRITE-OPTION-ERROR invalid or unknown option; conflicting options
    */
    constructor(OutputStream stream, *hash<auto> opts) {
        # uncontrolled Java calls (QDOM_UNCONTROLLED_API): sandboxed code is refused up front (qore#5741)
        DataProviderActionCatalog::checkSandboxAccess(OdtDataProvider::AppName);
        *hash<auto> copts = checkOptions("ODT-WRITE-OPTION-ERROR", ConstructorOptions, opts);
        if (copts.path) {
            error("ODT-WRITE-OPTION-ERROR", "cannot provide \"path\" option when stream is given as first "
                "argument; use either one or the other");
        }
        if (copts.stream) {
            error("ODT-WRITE-OPTION-ERROR", "cannot provide \"stream\" option when stream is given as first "
                "argument");
        }
        output = new Priv::WriteProviderOutput(NOTHING, stream);
        name = sprintf("odt-stream=%s", stream.uniqueHash());
        self.opts = copts - ("path", "stream");
        setupWriter();
    }

    #! Creates the object from constructor options
    /**
        @throw ODT-WRITE-OPTION-ERROR invalid or unknown option

        @note If neither \c path nor \c stream is provided, use getData() to retrieve the ODT data as binary
    */
    constructor(*hash<auto> options) {
        # uncontrolled Java calls (QDOM_UNCONTROLLED_API): sandboxed code is refused up front (qore#5741)
        DataProviderActionCatalog::checkSandboxAccess(OdtDataProvider::AppName);
        *hash<auto> copts = checkOptions("ODT-WRITE-OPTION-ERROR", ConstructorOptions, options);
        if (copts.path) {
            if (copts.stream) {
                error("ODT-WRITE-OPTION-ERROR", "cannot provide both \"stream\" and \"path\" options; use either "
                    "one or the other");
            }
            output = new Priv::WriteProviderOutput(copts.path);
            name = copts.path;
        } else if (copts.stream) {
            output = new Priv::WriteProviderOutput(NOTHING, copts.stream);
            name = sprintf("odt-stream=%s", copts.stream.uniqueHash());
        } else {
            # No path or stream - user will use getData() to retrieve binary data
            output = new Priv::WriteProviderOutput();
            name = "odt-data";
        }
        self.opts = copts - ("path", "stream");
        setupWriter();
    }

    #! Sets up the writer
    private setupWriter() {
        writer = new OdtWriter(opts.content_type ?? "paragraphs");
        if (opts.headers) {
            writer.setHeaders(opts.headers);
        }
        if (opts.title) {
            writer.writeTitle(opts.title);
        }
    }

    #! Returns the object name
    string getName() {
        return name;
    }

    #! Destroys the provider; nothing is written
    /** The file or stream stays as it was, unless commit() or
        @ref DataProvider::AbstractDataProvider::finishCreate() "finishCreate()" was called

        @throw ODT-WRITE-ERROR there is an output path or stream, and records were created that were neither written
        nor returned by a call, and that were not given up with rollback(); not raised for an object of a derived
        class, nor if an exception raised after the creation of the provider ends its scope
    */
    destructor() {
        # the writer holds only memory, so it is not closed: the code that the provider was lent to may be refused Java
        # calls
        remove writer;
        if (output && Class::getClass(self).getPathName() == "OdtDataProvider::OdtWriteDataProvider") {
            output.checkLost("ODT-WRITE-ERROR", name);
        }
    }

    #! Refused: its output has a single owner
    /** @throw ODT-WRITE-ERROR the provider cannot be copied
    */
    copy() {
        throw "ODT-WRITE-ERROR", sprintf("a %s cannot be copied: its output has a single owner", self.className());
    }

    #! Creates a single record in the data provider
    /** @param rec the record to create
        @param create_options no options are currently supported

        @return the record created (echoes back the input)

        @note For paragraphs mode, the record should have "text" and optionally "style" keys.
        For table mode, the record should have key-value pairs matching the table columns.
    */
    private *hash<auto> createRecordImpl(hash<auto> rec, *hash<auto> create_options) {
        if (keep_limited) {
            keepValue("odt-write", rec);
            on_error cancelKeptRecord();
            writeRecord(rec);
            acceptKeptRecord();
        } else {
            writeRecord(rec);
        }
        ++created;
        output.recordCreated();
        return rec;
    }

    #! Writes a record in the form of the content type
    private:internal writeRecord(hash<auto> rec) {
        string content_type = opts.content_type ?? "paragraphs";
        if (content_type == "paragraphs") {
            writer.writeParagraph(rec.text ?? "", rec.style ?? "Normal");
        } else {
            writer.writeRow(rec);
        }
    }

    #! Commits (writes) the ODT file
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
        OdtWriter w = remove writer;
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
            OdtWriter w = remove writer;
            w.close();
            delete w;
        }
    }

    #! Completes the create operations: writes the ODT data to its path or stream, if any
    /** @return the generated ODT data and the number of records in it, if there is no output path or stream;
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
    /** @return the ODT document contents as binary data

        @note This is an alternative to using path or stream - get the data directly
    */
    binary getData() {
        if (!writer) {
            throw "ODT-WRITE-ERROR", "writer has already been committed";
        }
        binary rv = writer.getBytes();
        output.setDone();
        return rv;
    }

    #! Returns the number of records created
    int getCreatedCount() {
        return created;
    }

    #! Returns an open record type because the record fields depend on the ODT document content type
    /** @param search_options ignored

        @return @ref NOTHING to represent an open record shape
    */
    private *hash<string, AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
        return NOTHING;
    }

    #! Returns data provider static info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}
} # OdtDataProvider namespace

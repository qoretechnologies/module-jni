# -*- mode: qore; indent-tabs-mode: nil -*-
# Qore EmlWriteDataProvider class definition

/*  EmlWriteDataProvider.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! the EmailDataProvider namespace. All classes used in the EmailDataProvider module should be inside this namespace
public namespace EmailDataProvider {
#! Provides a data provider for writing EML (RFC 822 / MIME) email files
/** An EML file holds one message, so one record can be created; a second one is refused, and the first message stays as
    it is.  To write another message, create a new provider.

    The file or stream is written only with commit() or
    @ref DataProvider::AbstractDataProvider::finishCreate() "finishCreate()"; a provider that is released with records that
    were neither written nor given up with rollback() raises an exception

    The message stays in memory until it is written or given up; trusted code can limit what is kept with
    @ref DataProvider::AbstractDataProcessor::setKeepLimit() "setKeepLimit()".
*/
public class EmlWriteDataProvider inherits DataProvider::AbstractDataProvider {
    public {
        #! Provider info
        const ProviderInfo = <DataProviderInfo>{
            "type": "EmlWriteDataProvider",
            "supports_create": True,
            "has_record": True,
            "constructor_options": ConstructorOptions,
        };

        #! Constructor options
        const ConstructorOptions = {
            "path": <DataProviderOptionInfo>{
                "display_name": "EML Output Path",
                "short_desc": "The location to write the EML file",
                "type": AbstractDataProviderType::get(StringType),
                "desc": "The location for the output EML data file; mutually exclusive with `stream`; "
                    "the output location is handled by a call to "
                    "[FileLocationHandler::getOutputStreamForLocation()](https://qoretechnologies.com/"
                    "manual/qorus/current/qore/modules/FileLocationHandler/html/"
                    "class_file_location_handler_1_1_file_location_handler.html"
                    "#a46f7e9cc0e76e0d7e30cae79513cd35); an EML file holds one message",
            },
            "stream": <DataProviderOptionInfo>{
                "display_name": "EML Output Stream",
                "short_desc": "An output stream for EML data",
                "type": AbstractDataProviderType::get(new Type("OutputStream")),
                "desc": "An output stream for EML data; mutually exclusive with `path`",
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

        #! The EML writer object
        EmlWriter writer;

        #! Records created count
        int created = 0;
    }

    #! Creates the EmlWriteDataProvider with the output path and optionally an option hash
    /** @param path the output file path
        @param opts a hash of optional options

        @throw EML-WRITE-OPTION-ERROR invalid or unknown option; conflicting options
    */
    constructor(string path, *hash<auto> opts) {
        # uncontrolled Java calls (QDOM_UNCONTROLLED_API): sandboxed code is refused up front (qore#5741)
        DataProviderActionCatalog::checkSandboxAccess(EmailDataProvider::AppName);
        *hash<auto> copts = checkOptions("EML-WRITE-OPTION-ERROR", ConstructorOptions, opts);
        if (copts.stream) {
            error("EML-WRITE-OPTION-ERROR", "cannot provide \"stream\" option when path is given as first "
                "argument; use either one or the other");
        }
        if (copts.path) {
            error("EML-WRITE-OPTION-ERROR", "cannot provide \"path\" option when path is given as first "
                "argument");
        }
        output = new Priv::WriteProviderOutput(path);
        name = path;
        setupWriter();
    }

    #! Creates the EmlWriteDataProvider with an output stream and optionally an option hash
    /** @param stream the output stream to write to
        @param opts a hash of optional options

        @throw EML-WRITE-OPTION-ERROR invalid or unknown option; conflicting options
    */
    constructor(OutputStream stream, *hash<auto> opts) {
        # uncontrolled Java calls (QDOM_UNCONTROLLED_API): sandboxed code is refused up front (qore#5741)
        DataProviderActionCatalog::checkSandboxAccess(EmailDataProvider::AppName);
        *hash<auto> copts = checkOptions("EML-WRITE-OPTION-ERROR", ConstructorOptions, opts);
        if (copts.path) {
            error("EML-WRITE-OPTION-ERROR", "cannot provide \"path\" option when stream is given as first "
                "argument; use either one or the other");
        }
        if (copts.stream) {
            error("EML-WRITE-OPTION-ERROR", "cannot provide \"stream\" option when stream is given as first "
                "argument");
        }
        output = new Priv::WriteProviderOutput(NOTHING, stream);
        name = sprintf("eml-stream=%s", stream.uniqueHash());
        setupWriter();
    }

    #! Creates the object from constructor options
    /**
        @throw EML-WRITE-OPTION-ERROR invalid or unknown option

        @note If neither \c path nor \c stream is provided, use getData() to retrieve the EML data as binary
    */
    constructor(*hash<auto> options) {
        # uncontrolled Java calls (QDOM_UNCONTROLLED_API): sandboxed code is refused up front (qore#5741)
        DataProviderActionCatalog::checkSandboxAccess(EmailDataProvider::AppName);
        *hash<auto> copts = checkOptions("EML-WRITE-OPTION-ERROR", ConstructorOptions, options);
        if (copts.path) {
            if (copts.stream) {
                error("EML-WRITE-OPTION-ERROR", "cannot provide both \"stream\" and \"path\" options; use either "
                    "one or the other");
            }
            output = new Priv::WriteProviderOutput(copts.path);
            name = copts.path;
        } else if (copts.stream) {
            output = new Priv::WriteProviderOutput(NOTHING, copts.stream);
            name = sprintf("eml-stream=%s", copts.stream.uniqueHash());
        } else {
            # No path or stream - user will use getData() to retrieve binary data
            output = new Priv::WriteProviderOutput();
            name = "eml-data";
        }
        setupWriter();
    }

    #! Sets up the writer
    private setupWriter() {
        writer = new EmlWriter();
    }

    #! Returns the object name
    string getName() {
        return name;
    }

    #! Destroys the provider; nothing is written
    /** The file or stream stays as it was, unless commit() or
        @ref DataProvider::AbstractDataProvider::finishCreate() "finishCreate()" was called

        @throw EML-WRITE-ERROR there is an output path or stream, and records were created that were neither written
        nor returned by a call, and that were not given up with rollback(); not raised for an object of a derived
        class, nor if an exception raised after the creation of the provider ends its scope
    */
    destructor() {
        # the writer holds only memory, so it is not closed: the code that the provider was lent to may be refused Java
        # calls
        remove writer;
        if (output && Class::getClass(self).getPathName() == "EmailDataProvider::EmlWriteDataProvider") {
            output.checkLost("EML-WRITE-ERROR", name);
        }
    }

    #! Refused: its output has a single owner
    /** @throw EML-WRITE-ERROR the provider cannot be copied
    */
    copy() {
        throw "EML-WRITE-ERROR", sprintf("a %s cannot be copied: its output has a single owner", self.className());
    }

    #! Creates the message of the EML file
    /** @param rec the record to create; should contain email fields such as \c from, \c to,
        \c cc, \c bcc, \c subject, \c date, \c body_text, \c body_html, \c attachments,
        \c message_id, \c in_reply_to, \c reply_to, \c references
        @param create_options no options are currently supported

        @return the record created (echoes back the input)

        @throw EML-WRITE-ERROR there is a message already, which stays as it is, or the message was already written or
        given up
    */
    private *hash<auto> createRecordImpl(hash<auto> rec, *hash<auto> create_options) {
        if (!writer) {
            throw "EML-WRITE-ERROR", "the message was already written or given up; create a new provider to write "
                "another message";
        }
        if (created) {
            throw "EML-WRITE-ERROR", "an EML file holds one message, and there is one already; create a new provider "
                "to write another message";
        }
        if (keep_limited) {
            keepValue("eml-write", rec);
            on_error cancelKeptRecord();
            writer.writeMessage(rec);
            acceptKeptRecord();
        } else {
            writer.writeMessage(rec);
        }
        ++created;
        output.recordCreated();
        return rec;
    }

    #! Commits (writes) the EML file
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
        EmlWriter w = remove writer;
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
            EmlWriter w = remove writer;
            w.close();
            delete w;
        }
    }

    #! Completes the create operations: writes the EML data to its path or stream, if any
    /** @return the generated EML data and the number of records in it, if there is no output path or stream;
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
    /** @return the EML file contents as binary data

        @note This is an alternative to using path or stream - get the data directly
    */
    binary getData() {
        if (!writer) {
            throw "EML-WRITE-ERROR", "writer has already been committed";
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
        return EmailDataProvider::getEmailRecordType();
    }

    #! Returns data provider static info
    private hash<DataProviderInfo> getStaticInfoImpl() {
        return ProviderInfo;
    }
}
} # EmailDataProvider namespace

# -*- mode: qore; indent-tabs-mode: nil -*-
#! The output of a write data provider; the same file is used by several modules

/** WriteProviderOutput.qc Copyright 2026 Qore Technologies, s.r.o.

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

namespace Priv {
#! The output of a write data provider that writes its data as a whole when it is completed
/** The output is a location, a stream, or neither, if the data are only returned.

    - A location belongs to the code that creates the provider: its access is checked then, the directory in force then
      applies to a relative path, and the location is opened with this access, also if the provider was lent to other
      code; see FileLocationHandler::ProviderOutputStream.
    - Only write() writes to the output. A provider that is given up, after an error or with a load that was cancelled,
      writes nothing. An existing local file is replaced when its output is opened: when write() is called, or when the
      provider is created if a file system policy confines its creator.
    - If writing fails, the location is cancelled: a remote location does not get a part of the data as complete data,
      while a local file keeps the part that was written.

    This file is the same in each module that has it.
*/
class WriteProviderOutput {
    private:internal {
        #! The location, if any
        *ProviderOutputStream location;

        #! The stream, if any
        *OutputStream stream;

        #! If there is a location or a stream
        bool has_output;

        #! The number of records that were neither written, returned nor given up
        int pending = 0;

        #! The error of write(), if it failed
        *hash<ExceptionInfo> error;

        #! The number of exceptions that were active when the provider was created and still are
        /** They do not lead to its destruction: it is created and destroyed while they unwind
        */
        int exception_count = active_exception_count();

        #! The thread that created the provider; @ref exception_count applies only to it
        int exception_tid = gettid();
    }

    #! Creates the output
    /** @param path the location, if any; the access of the calling code to it is checked
        @param stream the stream, if any
    */
    constructor(*string path, *OutputStream stream) {
        if (exists path) {
            location = new ProviderOutputStream(path);
        }
        self.stream = stream;
        has_output = location || stream;
    }

    #! Returns @ref True if there is a location or a stream
    bool hasOutput() {
        return has_output;
    }

    #! Records that a record was created
    recordCreated() {
        if (exception_count) {
            updateExceptionCount();
        }
        ++pending;
    }

    #! Records that the data were returned or given up
    setDone() {
        pending = 0;
        remove error;
    }

    #! Raises the error of write() again if it failed: the data are lost, so a further call must not look successful
    checkWritten() {
        if (error) {
            throw error.err, error.desc, error.arg;
        }
    }

    #! Writes the data, if there is a location or a stream
    /** All errors of the output are raised, also those of a transfer in the background

        @param write_to writes the data to the stream that it is called with
    */
    write(code<nothing (OutputStream)> write_to) {
        # an error of the output is raised here, so that the destructor does not report the records again
        pending = 0;
        on_error {
            error = $1;
        }
        if (location) {
            ProviderOutputStream os = remove location;
            # a location that cannot be opened is reported before the data are made
            os.open();
            # if the data cannot be written, the object is deleted before it is complete, which cancels the location
            write_to(os);
            os.finish();
        } else if (stream) {
            write_to(stream);
        }
    }

    #! Raises an exception if there is an output and records were lost
    /** Called by the destructor of the provider; an exception that ends the scope of the provider reaches the caller alone

        @param err the error code
        @param name the location or name of the provider for the description
    */
    checkLost(string err, string name) {
        if (!pending || !has_output
            || active_exception_count() > (gettid() == exception_tid ? exception_count : 0)) {
            return;
        }
        throw err, sprintf("%d record%s created with data provider %y %s lost: the provider was destroyed without a "
            "call to commit() or finishCreate() after the last record was created; call rollback() to discard records",
            pending, pending == 1 ? "" : "s", get_masked_url(name), pending == 1 ? "is" : "are");
    }

    #! An exception that was active when the provider was created has been handled
    private:internal updateExceptionCount() {
        if (gettid() == exception_tid) {
            exception_count = min(exception_count, active_exception_count());
        }
    }
}
}

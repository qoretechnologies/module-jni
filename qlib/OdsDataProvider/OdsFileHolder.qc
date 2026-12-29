# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore OdsFileHolder class definition

/*  OdsFileHolder.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! A share of the temporary file of a document, which a data provider and its copies have together
/** It releases the share when the last of them is deleted, so a copy needs no Java call: code whose sandbox refuses them
    can copy a provider and drop the copy, and a copy that a limit ends half-way leaves nothing behind
*/
class OdsFileHolder {
    private:internal {
        #! The file
        transient OdsFile file;
    }

    #! Creates the object with a share of the file, which it releases
    constructor(OdsFile file) {
        self.file = file;
    }

    #! Releases the share; the file is deleted with the last one
    destructor() {
        JavaObjectCloser::close(file);
    }

    #! Refused: the share has a single owner
    copy() {
        throw "ODS-COPY-ERROR", "the share of a file cannot be copied";
    }

    #! Returns the file
    OdsFile getFile() {
        return file;
    }
}
}

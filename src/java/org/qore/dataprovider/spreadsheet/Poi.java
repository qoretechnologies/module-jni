/*  Poi.java Copyright 2026 Qore Technologies, s.r.o.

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

package org.qore.dataprovider.spreadsheet;

import java.io.File;
import java.io.IOException;

import org.apache.poi.util.TempFile;
import org.apache.poi.util.TempFileCreationStrategy;
import org.qore.jni.QoreException;

/**
 * Runs workbook operations with Apache POI's temporary files refused, and maps their errors to Qore exceptions
 *
 * Every operation of the readers and writers runs through {@link #call(Action, String)}: while it runs, the calling
 * thread's POI temporary file strategy refuses to create a file or a directory, so an operation that would write a
 * temporary file fails with {@code SPREADSHEET-TEMP-FILE-ERROR} instead.  The strategy is POI's thread-local one, so
 * other code that uses POI on other threads is not affected.
 */
final class Poi {
    /** An operation */
    interface Action<T> {
        T run() throws Exception;
    }

    /** The error code of an operation that would have created a temporary file */
    static final String TEMP_FILE_ERROR = "SPREADSHEET-TEMP-FILE-ERROR";

    // refuses every temporary file and directory
    private static final TempFileCreationStrategy REFUSE = new TempFileCreationStrategy() {
        @Override
        public File createTempFile(String prefix, String suffix) throws IOException {
            throw new QoreException(TEMP_FILE_ERROR, "a spreadsheet operation tried to create a temporary file, "
                + "which the spreadsheet data provider does not allow");
        }

        @Override
        public File createTempDirectory(String prefix) throws IOException {
            throw new QoreException(TEMP_FILE_ERROR, "a spreadsheet operation tried to create a temporary "
                + "directory, which the spreadsheet data provider does not allow");
        }
    };

    private Poi() {
    }

    /**
     * Runs an operation with temporary files refused
     *
     * @param action the operation
     * @param desc what failed, for the message of an error that is not already a Qore exception
     * @return the result of the operation
     *
     * @throws QoreException the Qore exception that the operation raised, also when a library wrapped it; otherwise
     * {@code SPREADSHEET-FORMAT-ERROR} if the data is not a workbook of its format, and {@code SPREADSHEET-READ-ERROR}
     * for any other error
     */
    static <T> T call(Action<T> action, String desc) {
        return call(action, "SPREADSHEET-READ-ERROR", desc);
    }

    /**
     * Runs an operation with temporary files refused
     *
     * @param action the operation
     * @param code the error code of an error that is not already a Qore exception
     * @param desc what failed, for the message of such an error
     * @return the result of the operation
     */
    static <T> T call(Action<T> action, String code, String desc) {
        TempFile.setThreadLocalTempFileCreationStrategy(REFUSE);
        try {
            return action.run();
        } catch (QoreException e) {
            throw e;
        } catch (Exception e) {
            // a Qore exception that a library wrapped is raised as it is
            for (Throwable t = e.getCause(); t != null && t != t.getCause(); t = t.getCause()) {
                if (t instanceof QoreException) {
                    throw (QoreException)t;
                }
            }
            String msg = e.getMessage();
            if (msg == null || msg.isEmpty()) {
                msg = e.getClass().getSimpleName();
            }
            throw new QoreException(isFormatError(e) ? "SPREADSHEET-FORMAT-ERROR" : code, desc + ": " + msg);
        } finally {
            TempFile.setThreadLocalTempFileCreationStrategy(null);
        }
    }

    // returns true if the error means that the data is not a workbook of its format
    private static boolean isFormatError(Throwable e) {
        for (Throwable t = e; t != null; t = t.getCause()) {
            String n = t.getClass().getName();
            if (t instanceof org.apache.poi.openxml4j.exceptions.InvalidFormatException
                    || t instanceof org.apache.poi.openxml4j.exceptions.NotOfficeXmlFileException
                    || t instanceof org.apache.poi.openxml4j.exceptions.OLE2NotOfficeXmlFileException
                    || t instanceof org.apache.poi.poifs.filesystem.NotOLE2FileException
                    || t instanceof org.apache.poi.poifs.filesystem.OfficeXmlFileException
                    || t instanceof org.apache.poi.hssf.OldExcelFormatException
                    || t instanceof org.apache.poi.EncryptedDocumentException
                    || t instanceof org.apache.poi.EmptyFileException
                    || t instanceof java.util.zip.ZipException
                    || n.startsWith("org.apache.commons.compress.archivers.")) {
                return true;
            }
            if (t == t.getCause()) {
                break;
            }
        }
        return false;
    }
}

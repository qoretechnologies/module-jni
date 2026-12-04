/*  BoundedOutputStream.java Copyright 2026 Qore Technologies, s.r.o.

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

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.InputStream;

/**
 * An in-memory output stream whose bytes count against a byte budget
 *
 * Several streams can share one budget.  A write that would exceed the budget raises {@code SPREADSHEET-LIMIT-ERROR}
 * before the memory is used.
 */
final class BoundedOutputStream extends ByteArrayOutputStream {
    /** A number of bytes that one or more streams may hold together */
    static final class Budget {
        private final long max;
        private final String what;
        private long used;

        /**
         * Creates the budget
         *
         * @param max the most bytes held
         * @param what what is written, for the error message
         */
        Budget(long max, String what) {
            this.max = max;
            this.what = what;
        }

        synchronized void add(long n) {
            if (used + n > max) {
                throw SpreadsheetLimits.limitError(String.format("the %s is larger than the limit of %d bytes "
                    + "(max_size)", what, max));
            }
            used += n;
        }
    }

    private final Budget budget;

    /**
     * Creates a stream with a budget of its own
     *
     * @param max the most bytes held
     * @param what what is written, for the error message
     */
    BoundedOutputStream(long max, String what) {
        this(new Budget(max, what));
    }

    /** Creates a stream that counts against the given budget */
    BoundedOutputStream(Budget budget) {
        super(8192);
        this.budget = budget;
    }

    @Override
    public synchronized void write(int b) {
        budget.add(1);
        super.write(b);
    }

    @Override
    public synchronized void write(byte[] b, int off, int len) {
        budget.add(len);
        super.write(b, off, len);
    }

    /** Returns a stream of the bytes written, without copying them */
    synchronized InputStream getInputStream() {
        return new ByteArrayInputStream(buf, 0, count);
    }
}

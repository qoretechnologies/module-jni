/* -*- mode: java; indent-tabs-mode: nil -*- */
/** Copyright (C) 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
    documentation files (the "Software"), to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to
    permit persons to whom the Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in all copies or substantial portions of
    the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO
    THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
    TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
    SOFTWARE.
*/

package org.qore.jni.test;

import java.util.AbstractMap;
import java.util.Collections;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.atomic.AtomicBoolean;

/** The value of CycleBase.VALUE: the first time its entries are read, it waits until the test releases it
    (qore#7985)

*/
public class CycleMap extends AbstractMap<String, Object> {
    private static final AtomicBoolean first = new AtomicBoolean(true);
    private static final CountDownLatch entered = new CountDownLatch(1);
    private static final CountDownLatch released = new CountDownLatch(1);

    public CycleMap() {
    }

    @Override
    public Set<Map.Entry<String, Object>> entrySet() {
        if (first.compareAndSet(true, false)) {
            entered.countDown();
            try {
                released.await();
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
                throw new IllegalStateException(e);
            }
        }
        return Collections.<String, Object>singletonMap("key", "value").entrySet();
    }

    //! Waits until the entries are read for the first time
    public static void awaitEntered() throws InterruptedException {
        entered.await();
    }

    //! Lets the first read of the entries go on
    public static void release() {
        released.countDown();
    }
}

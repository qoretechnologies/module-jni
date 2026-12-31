/*  OdfContent.java Copyright 2026 Qore Technologies, s.r.o.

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

package org.qore.dataprovider.format;

import org.odftoolkit.odfdom.doc.OdfDocument;
import org.odftoolkit.odfdom.pkg.OdfPackage;

import org.w3c.dom.Document;

import java.io.ByteArrayOutputStream;
import java.io.OutputStream;

/**
 * Saves an ODF document whose texts can have characters outside the Basic Multilingual Plane, such as emojis
 *
 * ODFDOM serializes a document with the serializer of Xalan, whose last release (2.7.3) writes such a character as two
 * references, one for each half of its surrogate pair (XALANJ-2419: "&#55357;&#56832;"), and no XML parser accepts
 * them.  They are written as one reference to the character here.
 */
public final class OdfContent {
    /** The part with the texts of a document */
    private static final String CONTENT = "content.xml";

    private static final String MEDIA_TYPE = "text/xml";

    /** The length of a reference to a surrogate, which always has five digits */
    private static final int REFERENCE_LENGTH = 8;

    private interface Save {
        void run() throws Exception;
    }

    private OdfContent() {
    }

    /**
     * Saves a document to a file
     */
    public static void save(OdfDocument document, String path) throws Exception {
        save(document.getPackage(), () -> document.save(path));
    }

    /**
     * Saves a document to a stream
     */
    public static void save(OdfDocument document, OutputStream stream) throws Exception {
        save(document.getPackage(), () -> document.save(stream));
    }

    private static void save(OdfPackage pkg, Save save) throws Exception {
        Document dom = pkg.getDom(CONTENT);
        // the package writes the bytes of a part if it has them, and drops the DOM
        pkg.insert(joinSurrogates(pkg.getBytes(CONTENT)), CONTENT, MEDIA_TYPE);
        try {
            save.run();
        } finally {
            // the document can be changed and saved again
            pkg.insert(dom, CONTENT, MEDIA_TYPE);
        }
    }

    /**
     * Returns serialized XML with one reference in place of each pair of references to the halves of a character
     *
     * The text of a document cannot be mistaken for a reference, as its "&" is written as "&amp;".
     */
    static byte[] joinSurrogates(byte[] xml) {
        ByteArrayOutputStream out = null;
        int start = 0;
        for (int i = 0; i + 2 * REFERENCE_LENGTH <= xml.length; ++i) {
            if (xml[i] != '&') {
                continue;
            }
            int high = getReference(xml, i);
            int low = getReference(xml, i + REFERENCE_LENGTH);
            if (high < Character.MIN_HIGH_SURROGATE || high > Character.MAX_HIGH_SURROGATE
                || low < Character.MIN_LOW_SURROGATE || low > Character.MAX_LOW_SURROGATE) {
                continue;
            }
            if (out == null) {
                out = new ByteArrayOutputStream(xml.length);
            }
            out.write(xml, start, i - start);
            String reference = "&#" + Character.toCodePoint((char)high, (char)low) + ";";
            for (int j = 0; j < reference.length(); ++j) {
                out.write(reference.charAt(j));
            }
            start = i + 2 * REFERENCE_LENGTH;
            i = start - 1;
        }
        if (out == null) {
            return xml;
        }
        out.write(xml, start, xml.length - start);
        return out.toByteArray();
    }

    /**
     * Returns the number of a decimal reference with five digits, or -1 if there is none at the position
     */
    private static int getReference(byte[] xml, int pos) {
        if (xml[pos] != '&' || xml[pos + 1] != '#' || xml[pos + REFERENCE_LENGTH - 1] != ';') {
            return -1;
        }
        int number = 0;
        for (int i = pos + 2; i < pos + REFERENCE_LENGTH - 1; ++i) {
            if (xml[i] < '0' || xml[i] > '9') {
                return -1;
            }
            number = number * 10 + xml[i] - '0';
        }
        return number;
    }
}

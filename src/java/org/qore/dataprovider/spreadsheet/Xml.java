/*  Xml.java Copyright 2026 Qore Technologies, s.r.o.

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

import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;

import javax.xml.stream.XMLInputFactory;
import javax.xml.stream.XMLOutputFactory;
import javax.xml.stream.XMLStreamConstants;
import javax.xml.stream.XMLStreamException;
import javax.xml.stream.XMLStreamReader;
import javax.xml.stream.XMLStreamWriter;

import org.xml.sax.SAXException;
import org.xml.sax.XMLReader;

/**
 * The XML readers and writers of the workbook parts
 *
 * The readers are the JDK's own StAX implementation, which reads a part as a stream, and they read no DTD and resolve
 * no external entity, so a part can make the parser open no file or URL.
 */
final class Xml {
    // the JDK (since release 24) allows 100,000 characters from entities in a document, and counts character
    // entities such as "&amp;" as well; no DTD is read, so there are no entities that expand
    private static final String[] ENTITY_LIMITS = {"jdk.xml.maxGeneralEntitySizeLimit", "jdk.xml.totalEntitySizeLimit",
        "jdk.xml.entityExpansionLimit"};
    private static final XMLInputFactory IN;
    private static final XMLOutputFactory OUT;

    static {
        IN = XMLInputFactory.newDefaultFactory();
        IN.setProperty(XMLInputFactory.SUPPORT_DTD, Boolean.FALSE);
        IN.setProperty(XMLInputFactory.IS_SUPPORTING_EXTERNAL_ENTITIES, Boolean.FALSE);
        IN.setProperty(XMLInputFactory.IS_NAMESPACE_AWARE, Boolean.TRUE);
        IN.setProperty(XMLInputFactory.IS_COALESCING, Boolean.TRUE);
        for (String limit : ENTITY_LIMITS) {
            IN.setProperty(limit, "0");
        }
        IN.setXMLResolver((publicID, systemID, baseURI, namespace) -> {
            throw new XMLStreamException("external entities are not resolved");
        });
        OUT = XMLOutputFactory.newDefaultFactory();
    }

    private Xml() {
    }

    /** Returns a reader of the given stream */
    static XMLStreamReader reader(InputStream in) throws XMLStreamException {
        synchronized (IN) {
            return IN.createXMLStreamReader(in);
        }
    }

    /** Removes the limits of the JDK for text with character entities from a parser that refuses a DTD */
    static void allowCharacterEntities(XMLReader parser) {
        for (String limit : ENTITY_LIMITS) {
            try {
                parser.setProperty(limit, "0");
            } catch (SAXException e) {
                // a parser of another library, which does not have the limit
            }
        }
    }

    /** Returns a writer to the given stream in UTF-8 */
    static XMLStreamWriter writer(OutputStream out) throws XMLStreamException {
        synchronized (OUT) {
            return OUT.createXMLStreamWriter(out, StandardCharsets.UTF_8.name());
        }
    }

    /** Skips the element at whose start the reader is, up to and including its end tag */
    static void skipElement(XMLStreamReader xr) throws XMLStreamException {
        int depth = 1;
        while (depth > 0) {
            int ev = xr.next();
            if (ev == XMLStreamConstants.START_ELEMENT) {
                ++depth;
            } else if (ev == XMLStreamConstants.END_ELEMENT) {
                --depth;
            }
        }
    }

    /** Returns the value of the attribute with the given local name in any namespace, or null if there is none */
    static String attr(XMLStreamReader xr, String local_name) {
        for (int i = 0, e = xr.getAttributeCount(); i < e; ++i) {
            if (local_name.equals(xr.getAttributeLocalName(i))) {
                return xr.getAttributeValue(i);
            }
        }
        return null;
    }

    /**
     * Returns the text of a string, with each character that XML 1.0 cannot hold replaced by {@code ?}, as Apache
     * POI writes them
     */
    static String xmlText(String s) {
        StringBuilder sb = null;
        for (int i = 0; i < s.length(); ++i) {
            char c = s.charAt(i);
            boolean ok;
            if (c < 0x20) {
                ok = c == '\t' || c == '\n' || c == '\r';
            } else if (Character.isHighSurrogate(c)) {
                ok = i + 1 < s.length() && Character.isLowSurrogate(s.charAt(i + 1));
                if (ok) {
                    if (sb != null) {
                        sb.append(c).append(s.charAt(i + 1));
                    }
                    ++i;
                    continue;
                }
            } else if (Character.isLowSurrogate(c)) {
                ok = false;
            } else {
                ok = c != 0xfffe && c != 0xffff;
            }
            if (!ok && sb == null) {
                sb = new StringBuilder(s.length());
                sb.append(s, 0, i);
            }
            if (sb != null) {
                sb.append(ok ? c : '?');
            }
        }
        return sb == null ? s : sb.toString();
    }
}

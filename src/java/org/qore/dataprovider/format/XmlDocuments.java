/*  XmlDocuments.java Copyright 2026 Qore Technologies, s.r.o.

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

import java.io.InputStream;

import javax.xml.stream.Location;
import javax.xml.stream.XMLInputFactory;
import javax.xml.stream.XMLStreamConstants;
import javax.xml.stream.XMLStreamException;
import javax.xml.stream.XMLStreamReader;
import javax.xml.stream.util.StreamReaderDelegate;

import org.qore.jni.InputLimits;

/**
 * Opens the XML parts of spreadsheets
 *
 * No part may have a document type declaration: a parser that loads no DTD ignores it, and it is refused here.
 */
public final class XmlDocuments {
    /**
     * The most characters that the character entities of a part may give, as the value of a limit of the JDK's parser
     *
     * Since release 24 the JDK allows 100,000 by default, and counts entities such as "&amp;amp;" as well.  A part
     * cannot have more characters than its bytes, whose hard maximum is used here.
     */
    public static final String MAX_ENTITY_SIZE = String.valueOf(InputLimits.HARD_MAX_UNCOMPRESSED_SIZE);

    // the limits of the JDK that count the characters of character entities; the number of the entities that a document
    // type declares keeps its own limit, jdk.xml.entityExpansionLimit
    private static final String[] ENTITY_LIMITS = {"jdk.xml.maxGeneralEntitySizeLimit",
        "jdk.xml.totalEntitySizeLimit"};

    /** Thrown at a document type declaration; a caller that reads on without a part that is not valid must not catch it */
    public static final class DocumentTypeException extends XMLStreamException {
        private static final long serialVersionUID = 1L;

        DocumentTypeException(Location location) {
            super("the XML has a document type declaration (DOCTYPE), which is not allowed", location);
        }
    }

    private XmlDocuments() {
    }

    /** Sets the limits of a parser for the characters of character entities, if it has them */
    public static void allowCharacterEntities(XMLInputFactory factory) {
        for (String limit : ENTITY_LIMITS) {
            if (factory.isPropertySupported(limit)) {
                factory.setProperty(limit, MAX_ENTITY_SIZE);
            }
        }
    }

    /**
     * Returns a reader of the given stream, which throws a {@link DocumentTypeException} at a document type declaration
     *
     * @param factory the factory of the parser, which must load no DTD
     * @param in the stream, which is not closed by the reader
     */
    public static XMLStreamReader reader(XMLInputFactory factory, InputStream in) throws XMLStreamException {
        return new StreamReaderDelegate(factory.createXMLStreamReader(in)) {
            @Override
            public int next() throws XMLStreamException {
                int event = super.next();
                if (event == XMLStreamConstants.DTD) {
                    throw new DocumentTypeException(getLocation());
                }
                return event;
            }
        };
    }
}

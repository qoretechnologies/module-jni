/*  OdfPart.java Copyright 2026 Qore Technologies, s.r.o.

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

import java.io.Closeable;
import java.io.IOException;
import java.io.InputStream;

import javax.xml.stream.XMLInputFactory;
import javax.xml.stream.XMLStreamConstants;
import javax.xml.stream.XMLStreamException;
import javax.xml.stream.XMLStreamReader;

import org.qore.jni.InputLimits;
import org.qore.jni.QoreException;

/**
 * An XML part of an OpenDocument package, read as a stream
 *
 * Every tag, attribute and namespace is paid for when it is read.  A document type is refused, and nothing is read from
 * outside of the part.
 */
public final class OdfPart implements Closeable {
    /** The namespace of the document structure */
    public static final String OFFICE = "urn:oasis:names:tc:opendocument:xmlns:office:1.0";
    /** The namespace of text */
    public static final String TEXT = "urn:oasis:names:tc:opendocument:xmlns:text:1.0";
    /** The namespace of tables */
    public static final String TABLE = "urn:oasis:names:tc:opendocument:xmlns:table:1.0";
    /** The namespace of drawings */
    public static final String DRAW = "urn:oasis:names:tc:opendocument:xmlns:drawing:1.0";
    /** The namespace of presentations */
    public static final String PRESENTATION = "urn:oasis:names:tc:opendocument:xmlns:presentation:1.0";
    /** The namespace of styles */
    public static final String STYLE = "urn:oasis:names:tc:opendocument:xmlns:style:1.0";
    /** The namespace of properties */
    public static final String META = "urn:oasis:names:tc:opendocument:xmlns:meta:1.0";
    /** The namespace of the Dublin Core properties */
    public static final String DC = "http://purl.org/dc/elements/1.1/";
    /** The namespace of links */
    public static final String XLINK = "http://www.w3.org/1999/xlink";

    /** What next() found */
    public enum Event {
        /** the start of an element */
        START,
        /** the end of an element */
        END,
        /** characters */
        CHARACTERS,
        /** the end of the part */
        EOF
    }

    private static final XMLInputFactory FACTORY;

    static {
        // the parser of the JDK, whatever other libraries offer
        FACTORY = XMLInputFactory.newDefaultFactory();
        FACTORY.setProperty(XMLInputFactory.SUPPORT_DTD, Boolean.FALSE);
        FACTORY.setProperty(XMLInputFactory.IS_SUPPORTING_EXTERNAL_ENTITIES, Boolean.FALSE);
        FACTORY.setProperty(XMLInputFactory.IS_NAMESPACE_AWARE, Boolean.TRUE);
        FACTORY.setProperty(XMLInputFactory.IS_COALESCING, Boolean.FALSE);
        // the levels are limited by the archive, before the parser's limit; its defaults differ between the releases of
        // Java
        FACTORY.setProperty("jdk.xml.maxElementDepth", String.valueOf(OdfArchive.MAX_DEPTH + 1));
        FACTORY.setProperty("jdk.xml.elementAttributeLimit", "10000");
        // these count character entities such as "&amp;" as well; a document type is refused, so there are no others
        String max_entity_size = String.valueOf(InputLimits.HARD_MAX_UNCOMPRESSED_SIZE);
        FACTORY.setProperty("jdk.xml.maxGeneralEntitySizeLimit", max_entity_size);
        FACTORY.setProperty("jdk.xml.totalEntitySizeLimit", max_entity_size);
        FACTORY.setXMLResolver((public_id, system_id, base_uri, namespace) -> {
            throw new XMLStreamException("external entities are not resolved");
        });
    }

    final OdfArchive archive;
    private final String name;
    private final InputStream in;
    private final XMLStreamReader xr;
    // the open elements of this part
    private int depth = 0;

    OdfPart(OdfArchive archive, String name, InputStream in) {
        this.archive = archive;
        this.name = name;
        this.in = in;
        try {
            synchronized (FACTORY) {
                xr = FACTORY.createXMLStreamReader(in);
            }
        } catch (XMLStreamException e) {
            closeStream();
            throw error(e);
        } catch (Throwable t) {
            closeStream();
            throw t;
        }
    }

    private QoreException error(Exception e) {
        // the parser may wrap the error of a limit
        for (Throwable t = e; t != null; t = t.getCause()) {
            if (t instanceof QoreException) {
                return (QoreException)t;
            }
        }
        return OdfArchive.formatError(String.format("part \"%s\" cannot be read as XML; the document is damaged or "
            + "encrypted: %s", name, e.getMessage()));
    }

    /**
     * Reads on to the next tag or text
     *
     * @return what was found
     */
    public Event next() {
        try {
            while (true) {
                if (!xr.hasNext()) {
                    return Event.EOF;
                }
                switch (xr.next()) {
                    case XMLStreamConstants.START_ELEMENT:
                        archive.payItems(1L + xr.getAttributeCount() + xr.getNamespaceCount());
                        archive.enter();
                        ++depth;
                        return Event.START;
                    case XMLStreamConstants.END_ELEMENT:
                        archive.leave(1);
                        --depth;
                        return Event.END;
                    case XMLStreamConstants.CHARACTERS:
                    case XMLStreamConstants.CDATA:
                    case XMLStreamConstants.SPACE:
                        return Event.CHARACTERS;
                    case XMLStreamConstants.END_DOCUMENT:
                        return Event.EOF;
                    case XMLStreamConstants.DTD:
                    case XMLStreamConstants.ENTITY_REFERENCE:
                        throw OdfArchive.formatError(String.format("part \"%s\" has a document type or an entity, "
                            + "which OpenDocument does not allow", name));
                    default:
                        // comments and processing instructions
                        break;
                }
            }
        } catch (QoreException e) {
            throw e;
        } catch (XMLStreamException | RuntimeException e) {
            throw error(e);
        }
    }

    /**
     * Returns true if the current tag is the given element
     *
     * @param ns the namespace
     * @param local_name the local name
     * @return true if it is
     */
    public boolean is(String ns, String local_name) {
        return local_name.equals(xr.getLocalName()) && ns.equals(xr.getNamespaceURI());
    }

    /**
     * Returns the local name of the current element
     *
     * @return the name
     */
    public String getLocalName() {
        return xr.getLocalName();
    }

    /**
     * Returns the namespace of the current element
     *
     * @return the namespace; empty if there is none
     */
    public String getNamespace() {
        String ns = xr.getNamespaceURI();
        return ns == null ? "" : ns;
    }

    /**
     * Returns an attribute of the start tag
     *
     * @param ns the namespace
     * @param local_name the local name
     * @return the value; null if there is no such attribute
     */
    public String getAttribute(String ns, String local_name) {
        return xr.getAttributeValue(ns, local_name);
    }

    /**
     * Returns the value of an attribute with a number of repetitions
     *
     * @param ns the namespace
     * @param local_name the local name
     * @return the number; 1 if there is none or it is not valid
     */
    long getRepeat(String ns, String local_name) {
        String value = getAttribute(ns, local_name);
        if (value == null) {
            return 1;
        }
        try {
            return Math.max(1, Integer.parseInt(value.trim()));
        } catch (NumberFormatException e) {
            return 1;
        }
    }

    /**
     * Adds the characters found to a text
     *
     * @param out the text
     */
    void addCharacters(OdfText out) {
        out.append(xr.getTextCharacters(), xr.getTextStart(), xr.getTextLength());
    }

    /** Reads on to the end of the element at whose start the part is */
    public void skip() {
        int level = 1;
        while (level > 0) {
            switch (next()) {
                case START:
                    ++level;
                    break;
                case END:
                    --level;
                    break;
                case CHARACTERS:
                    break;
                default:
                    throw OdfArchive.formatError(String.format("part \"%s\" ends in an element", name));
            }
        }
    }

    /**
     * Reads on to the next child element; everything between is passed over
     *
     * @return true at the start of a child, which must be read to its end or skipped; false at the end of the element
     */
    public boolean nextChild() {
        while (true) {
            switch (next()) {
                case START:
                    return true;
                case CHARACTERS:
                    break;
                default:
                    return false;
            }
        }
    }

    /**
     * Reads on to the next child element with the given name, passing over all others
     *
     * @param ns the namespace
     * @param local_name the local name
     * @return true at the start of the child; false at the end of the element
     */
    public boolean nextChild(String ns, String local_name) {
        while (nextChild()) {
            if (is(ns, local_name)) {
                return true;
            }
            skip();
        }
        return false;
    }

    /**
     * Reads on from the start of the part to the first element of its body
     *
     * @return true at the start of the element; false if there is none
     */
    boolean findBody() {
        return nextChild() && nextChild(OFFICE, "body") && nextChild();
    }

    /**
     * Reads on to the first element with the given name at any level
     *
     * @param ns the namespace
     * @param local_name the local name
     * @return true at the start of the element; false if there is none
     */
    boolean find(String ns, String local_name) {
        while (true) {
            switch (next()) {
                case START:
                    if (is(ns, local_name)) {
                        return true;
                    }
                    break;
                case EOF:
                    return false;
                default:
                    break;
            }
        }
    }

    private void closeStream() {
        try {
            in.close();
        } catch (IOException e) {
            // the part was only read
        }
    }

    @Override
    public void close() {
        archive.leave(depth);
        depth = 0;
        try {
            xr.close();
        } catch (XMLStreamException e) {
            // the part was only read
        }
        closeStream();
    }
}

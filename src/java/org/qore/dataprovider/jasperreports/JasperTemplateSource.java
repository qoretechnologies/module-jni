/*  JasperTemplateSource.java Copyright 2026 Qore Technologies, s.r.o.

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

package org.qore.dataprovider.jasperreports;

import java.io.ByteArrayInputStream;
import java.io.IOException;
import java.io.StringReader;

import javax.xml.parsers.ParserConfigurationException;
import javax.xml.parsers.SAXParserFactory;

import org.xml.sax.Attributes;
import org.xml.sax.InputSource;
import org.xml.sax.SAXException;
import org.xml.sax.helpers.DefaultHandler;

/**
 * Recognizes report template source (JRXML) by its content.
 *
 * A compiled template is a serialized Java object, so loading one would create the objects that it describes.  Only
 * data that an XML parser reads as a document whose root element is "jasperReport" is accepted, in any encoding that
 * the parser detects; anything else is refused, whatever it is: compiled templates, also compressed or wrapped ones,
 * other XML documents, and data that is not XML.
 */
final class JasperTemplateSource {
    /** The root element of a JRXML document. */
    private static final String ROOT_ELEMENT = "jasperReport";

    private JasperTemplateSource() {
    }

    /**
     * Refuses template data that is not JRXML source.
     *
     * The data is only read as XML, up to the start of its root element; no external entity is loaded.
     *
     * @param templateData the template data
     * @throws JasperTemplateException if the data is not JRXML source
     */
    static void check(byte[] templateData) {
        if (templateData.length >= 2
                && (templateData[0] & 0xFF) == 0xAC
                && (templateData[1] & 0xFF) == 0xED) {
            throw new JasperTemplateException("the report template is a compiled template (.jasper), which is refused "
                + "because it is a serialized Java object; use the template's JRXML source (.jrxml)");
        }
        String root;
        try {
            root = getRootElement(templateData);
        } catch (SAXException | IOException e) {
            throw new JasperTemplateException("the report template is not JRXML source (.jrxml), the only format "
                + "accepted: " + e.getMessage());
        }
        if (!ROOT_ELEMENT.equals(root)) {
            throw new JasperTemplateException("the report template is not JRXML source (.jrxml), the only format "
                + "accepted: the root element of the XML document is \"" + root + "\" instead of \"" + ROOT_ELEMENT
                + "\"");
        }
    }

    /**
     * Returns the local name of the root element of an XML document.
     */
    private static String getRootElement(byte[] data) throws SAXException, IOException {
        RootElementHandler handler = new RootElementHandler();
        try {
            // the parser of the JDK, not one that the class path provides
            SAXParserFactory factory = SAXParserFactory.newDefaultInstance();
            factory.setNamespaceAware(true);
            factory.newSAXParser().parse(new ByteArrayInputStream(data), handler);
        } catch (RootElementFound e) {
            return handler.root;
        } catch (ParserConfigurationException e) {
            throw new SAXException(e);
        }
        // a document that ends without an error has a root element, which ends the parsing
        throw new SAXException("no root element");
    }

    /** Ends the parsing at the root element. */
    private static final class RootElementFound extends SAXException {
        private static final long serialVersionUID = 1L;
    }

    /** Records the root element's name and loads no external entity. */
    private static final class RootElementHandler extends DefaultHandler {
        private String root;

        @Override
        public void startElement(String uri, String localName, String qName, Attributes attributes)
                throws SAXException {
            root = localName;
            throw new RootElementFound();
        }

        @Override
        public InputSource resolveEntity(String publicId, String systemId) {
            // the DTD that older templates name is read as an empty document
            return new InputSource(new StringReader(""));
        }
    }
}

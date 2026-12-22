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
import javax.xml.parsers.SAXParser;
import javax.xml.parsers.SAXParserFactory;

import org.xml.sax.Attributes;
import org.xml.sax.InputSource;
import org.xml.sax.SAXException;
import org.xml.sax.ext.DefaultHandler2;

/**
 * Recognizes report template source (JRXML) by its content.
 *
 * A compiled template is a serialized Java object, so loading one would create the objects that it describes.  Only
 * data that an XML parser reads as a document whose root element is "jasperReport" is accepted, in any encoding that
 * the parser detects; anything else is refused, whatever it is: compiled templates, also compressed or wrapped ones,
 * other XML documents, and data that is not XML.
 *
 * JRXML source in the format of JasperReports 6 or earlier is refused too, as JasperReports 7 cannot load it and its
 * error does not say what is wrong.
 *
 * A document type declaration is refused in any template: the current format has none, and it can name external files.
 */
final class JasperTemplateSource {
    /** The root element of a JRXML document. */
    private static final String ROOT_ELEMENT = "jasperReport";

    /** The XML namespace of JRXML documents up to JasperReports 6; later ones have no namespace. */
    private static final String OLD_NAMESPACE = "http://jasperreports.sourceforge.net/jasperreports";

    /** The element with the position of a report element up to JasperReports 6; later ones have attributes for it. */
    private static final String OLD_ELEMENT = "reportElement";

    private JasperTemplateSource() {
    }

    /**
     * Refuses template data that is not JRXML source in the current format.
     *
     * The data is only read as XML; no external entity is loaded.  An error after the start of the root element is left
     * to JasperReports, which reports it.
     *
     * @param templateData the template data
     * @throws JasperTemplateException if the data is not JRXML source, has the format of JasperReports 6 or earlier, or
     * has a document type declaration
     */
    static void check(byte[] templateData) {
        if (templateData.length >= 2
                && (templateData[0] & 0xFF) == 0xAC
                && (templateData[1] & 0xFF) == 0xED) {
            throw new JasperTemplateException("the report template is a compiled template (.jasper), which is refused "
                + "because it is a serialized Java object; use the template's JRXML source (.jrxml)");
        }
        SourceHandler handler = new SourceHandler();
        try {
            // the parser of the JDK, not one that the class path provides
            SAXParserFactory factory = SAXParserFactory.newDefaultInstance();
            factory.setNamespaceAware(true);
            SAXParser parser = factory.newSAXParser();
            parser.setProperty("http://xml.org/sax/properties/lexical-handler", handler);
            parser.parse(new ByteArrayInputStream(templateData), handler);
        } catch (ParsingDone e) {
            // the handler has the result
        } catch (ParserConfigurationException | SAXException | IOException e) {
            if (handler.root == null) {
                throw new JasperTemplateException("the report template is not JRXML source (.jrxml), the only format "
                    + "accepted: " + e.getMessage());
            }
        }
        if (!ROOT_ELEMENT.equals(handler.root)) {
            throw new JasperTemplateException("the report template is not JRXML source (.jrxml), the only format "
                + "accepted: the root element of the XML document is \"" + handler.root + "\" instead of \""
                + ROOT_ELEMENT + "\"");
        }
        if (handler.old) {
            throw new JasperTemplateException("the report template has the JRXML format of JasperReports 6 or "
                + "earlier, which JasperReports 7 cannot load; open the template in Jaspersoft Studio 7 or later and "
                + "save it to convert it to the current format");
        }
        if (handler.dtd) {
            throw new JasperTemplateException("the report template has a document type declaration (<!DOCTYPE ...>), "
                + "which the JRXML format of JasperReports 7 does not have; remove it");
        }
    }

    /** Ends the parsing when the handler has the result. */
    private static final class ParsingDone extends SAXException {
        private static final long serialVersionUID = 1L;
    }

    /** Records the root element's name and looks for what only the old format has; it loads no external entity. */
    private static final class SourceHandler extends DefaultHandler2 {
        private String root;
        private boolean old;
        private boolean dtd;

        @Override
        public void startDTD(String name, String publicId, String systemId) {
            dtd = true;
        }

        @Override
        public void startElement(String uri, String localName, String qName, Attributes attributes)
                throws SAXException {
            if (root == null) {
                root = localName;
            }
            old = OLD_NAMESPACE.equals(uri) || OLD_ELEMENT.equals(localName);
            if (old || !ROOT_ELEMENT.equals(root)) {
                throw new ParsingDone();
            }
        }

        @Override
        public InputSource resolveEntity(String name, String publicId, String baseUri, String systemId) {
            // the DTD that older templates name is read as an empty document
            return new InputSource(new StringReader(""));
        }
    }
}

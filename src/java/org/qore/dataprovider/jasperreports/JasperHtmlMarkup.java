/*  JasperHtmlMarkup.java Copyright 2026 Qore Technologies, s.r.o.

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

import java.net.URL;

import javax.swing.text.Document;
import javax.swing.text.EditorKit;
import javax.swing.text.html.HTMLDocument;
import javax.swing.text.html.HTMLEditorKit;
import javax.swing.text.html.StyleSheet;

import net.sf.jasperreports.engine.util.HtmlEditorKitMarkupProcessor;
import net.sf.jasperreports.engine.util.MarkupProcessor;
import net.sf.jasperreports.engine.util.MarkupProcessorFactory;

/**
 * Converts text with HTML markup without the external style sheets that it names.
 *
 * Styles in the text itself are used.  JasperReports creates this class by its name.
 */
public final class JasperHtmlMarkup implements MarkupProcessorFactory {
    /** The property of JasperReports that names the class for text with HTML markup. */
    static final String PROPERTY = MarkupProcessorFactory.PROPERTY_MARKUP_PROCESSOR_FACTORY_PREFIX + "html";

    @Override
    public MarkupProcessor createMarkupProcessor() {
        return new HtmlEditorKitMarkupProcessor() {
            @Override
            protected EditorKit getEditorKit() {
                return new PlainEditorKit();
            }
        };
    }

    /**
     * An editor kit whose documents load no style sheets.
     */
    private static final class PlainEditorKit extends HTMLEditorKit {
        private static final long serialVersionUID = 1L;

        @Override
        public Document createDefaultDocument() {
            // as in the superclass, but with another class for the style sheet
            StyleSheet styles = new PlainStyleSheet();
            styles.addStyleSheet(getStyleSheet());
            HTMLDocument document = new HTMLDocument(styles);
            document.setParser(getParser());
            document.setAsynchronousLoadPriority(-1);
            return document;
        }
    }

    /**
     * A style sheet that loads no others.
     */
    private static final class PlainStyleSheet extends StyleSheet {
        private static final long serialVersionUID = 1L;

        @Override
        public void importStyleSheet(URL url) {
        }
    }
}

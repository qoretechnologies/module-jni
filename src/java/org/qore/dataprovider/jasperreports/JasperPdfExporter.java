/*  JasperPdfExporter.java Copyright 2026 Qore Technologies, s.r.o.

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

import java.awt.Color;
import java.text.AttributedCharacterIterator.Attribute;

import java.util.Locale;
import java.util.Map;

import com.lowagie.text.FontFactory;

import net.sf.jasperreports.engine.JasperReportsContext;
import net.sf.jasperreports.pdf.JRPdfExporter;
import net.sf.jasperreports.pdf.common.FontRecipient;
import net.sf.jasperreports.pdf.common.PdfFontStyle;

/**
 * Exports a report as PDF with the fonts that the repository service of the report allows.
 *
 * The PDF library gets the names of the fonts that it has itself, and the locations that the repository service allows.
 * JasperReports asks the repository service for every other name.
 */
final class JasperPdfExporter extends JRPdfExporter {
    private final JasperRepository repository;

    JasperPdfExporter(JasperReportsContext context, JasperRepository repository) {
        super(context);
        this.repository = repository;
    }

    @Override
    protected void setFont(Map<Attribute, Object> attributes, Locale locale, boolean setFontLines,
            FontRecipient recipient) {
        super.setFont(attributes, locale, setFontLines, new FontRecipient() {
            @Override
            public boolean hasFont() {
                return recipient.hasFont();
            }

            @Override
            public void setFont(String name, String encoding, boolean embedded, float size, PdfFontStyle style,
                    Color color) {
                if (name == null || !isFile(name) || repository.isAllowed(name, getJasperReportsContext())) {
                    recipient.setFont(name, encoding, embedded, size, style, color);
                }
            }

            @Override
            public void setFont(String name, String encoding, boolean embedded, float size, PdfFontStyle style,
                    Color color, byte[] data) {
                recipient.setFont(name, encoding, embedded, size, style, color, data);
            }
        });
    }

    /**
     * Returns true if the name can be the location of a font file; the fonts that the PDF library has itself have no
     * dot in their names.
     */
    private static boolean isFile(String name) {
        return name.indexOf('.') >= 0 && !FontFactory.isRegistered(name);
    }
}

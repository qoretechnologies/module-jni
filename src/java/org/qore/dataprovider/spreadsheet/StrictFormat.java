/*  StrictFormat.java Copyright 2026 Qore Technologies, s.r.o.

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

import java.util.HashMap;
import java.util.HashSet;
import java.util.Map;
import java.util.Set;
import java.util.regex.Pattern;

import javax.xml.stream.XMLStreamConstants;
import javax.xml.stream.XMLStreamException;
import javax.xml.stream.XMLStreamReader;

import org.apache.poi.ss.usermodel.BuiltinFormats;

/**
 * What the number format of a cell shows, as {@link StrictSheetReader} reports it
 *
 * A format that is not known exactly is {@code other} or {@code unknown}; nothing is guessed.
 */
final class StrictFormat {
    static final String PLAIN = "plain";
    static final String ZERO_PAD = "zero_pad";
    static final String OTHER = "other";
    static final String UNKNOWN = "unknown";

    /** A format that shows a number as it is */
    static final StrictFormat NUMBER = new StrictFormat(PLAIN, null, false, false, false);
    /** A format that the workbook does not tell */
    static final StrictFormat NONE = new StrictFormat(UNKNOWN, null, false, false, false);
    private static final StrictFormat SPECIAL = new StrictFormat(OTHER, null, false, false, false);

    private static final Pattern ZEROS = Pattern.compile("0+");

    /** How a number is shown: one of the names above */
    final String number_format;
    /** The number of digits that are always shown, for {@link #ZERO_PAD} only */
    final Integer digits;
    /** True for a format of dates or times */
    final boolean is_date;
    /** True if it shows a time */
    final boolean shows_time;
    /** True if it shows a number of hours, minutes or seconds, which can be more than a day */
    final boolean elapsed;

    private StrictFormat(String number_format, Integer digits, boolean is_date, boolean shows_time,
            boolean elapsed) {
        this.number_format = number_format;
        this.digits = digits;
        this.is_date = is_date;
        this.shows_time = shows_time;
        this.elapsed = elapsed;
    }

    private static StrictFormat date(boolean shows_time, boolean elapsed) {
        return new StrictFormat(OTHER, null, true, shows_time, elapsed);
    }

    private static StrictFormat zeros(int digits) {
        return new StrictFormat(ZERO_PAD, digits, false, false, false);
    }

    /** Returns the format of an .xlsx cell; {@link #NONE} if it cannot be told from one of dates
     *
     * @param id the id of the format
     * @param code the format code that the workbook defines for it; null if it defines none
     */
    static StrictFormat ofXlsx(int id, String code) {
        FormatCode f = FormatCode.of(id, code);
        switch (f.kind) {
            case UNKNOWN:
                return NONE;
            case DATE:
                return date(f.shows_time, f.elapsed);
            default:
                break;
        }
        String s = code == null ? BuiltinFormats.getBuiltinFormat(id) : code;
        if ("General".equalsIgnoreCase(s) || "@".equals(s)) {
            return NUMBER;
        }
        return ZEROS.matcher(s).matches() ? zeros(s.length()) : SPECIAL;
    }

    /** The cell styles of an .ods workbook with their formats */
    static final class OdsStyles {
        private static final String NS_NUMBER = "urn:oasis:names:tc:opendocument:xmlns:datastyle:1.0";
        // LibreOffice writes attributes in this namespace before they are part of the standard
        private static final String NS_EXTENSION =
            "urn:org:documentfoundation:names:experimental:office:xmlns:loext:1.0";
        private static final String DEFAULT = "Default";

        // a cell style: the name of its data style and that of its parent, or null
        private static final class CellStyle {
            String data;
            String parent;
        }

        // the styles of one part
        private static final class Part {
            final Map<String, CellStyle> cells = new HashMap<String, CellStyle>();
            final Map<String, StrictFormat> data = new HashMap<String, StrictFormat>();
            // the style of the cells whose styles name no data style
            CellStyle base;
        }

        // the styles of styles.xml, and those of content.xml, which apply to its cells first
        private final Part common = new Part();
        private final Part automatic = new Part();
        // the data styles of the headers and footers in styles.xml; LibreOffice does not write one of them again for the
        // cells that have it
        private final Part page = new Part();
        private final Map<String, StrictFormat> formats = new HashMap<String, StrictFormat>();

        /** Reads the styles of styles.xml */
        void readCommon(XMLStreamReader x) throws XMLStreamException {
            // the styles that the reader is in
            Part part = null;
            while (x.hasNext()) {
                int ev = x.next();
                if (ev == XMLStreamConstants.END_ELEMENT) {
                    if (part == page) {
                        return;
                    }
                    part = null;
                } else if (ev == XMLStreamConstants.START_ELEMENT) {
                    if (part != null) {
                        read(x, part);
                    } else if (OdsSource.NS_OFFICE.equals(x.getNamespaceURI())) {
                        String ln = x.getLocalName();
                        part = "styles".equals(ln) ? common : "automatic-styles".equals(ln) ? page : null;
                    }
                }
            }
        }

        /** Reads a child of the automatic styles of content.xml, at whose start the reader is */
        void readAutomatic(XMLStreamReader x) throws XMLStreamException {
            read(x, automatic);
        }

        private static void read(XMLStreamReader x, Part part) throws XMLStreamException {
            String ln = x.getLocalName();
            if (OdsSource.NS_STYLE.equals(x.getNamespaceURI())) {
                if ("table-cell".equals(x.getAttributeValue(OdsSource.NS_STYLE, "family"))) {
                    CellStyle s = new CellStyle();
                    s.data = x.getAttributeValue(OdsSource.NS_STYLE, "data-style-name");
                    s.parent = x.getAttributeValue(OdsSource.NS_STYLE, "parent-style-name");
                    if ("default-style".equals(ln)) {
                        part.base = s;
                    } else if ("style".equals(ln)) {
                        part.cells.put(x.getAttributeValue(OdsSource.NS_STYLE, "name"), s);
                    }
                }
                Xml.skipElement(x);
            } else if (NS_NUMBER.equals(x.getNamespaceURI())) {
                String name = x.getAttributeValue(OdsSource.NS_STYLE, "name");
                part.data.put(name, readData(x, ln));
            } else {
                Xml.skipElement(x);
            }
        }

        // reads a data style element, at whose start the reader is
        private static StrictFormat readData(XMLStreamReader x, String type) throws XMLStreamException {
            boolean elapsed = "false".equals(x.getAttributeValue(NS_NUMBER, "truncate-on-overflow"));
            boolean special = false;
            for (int i = 0; i < x.getAttributeCount(); ++i) {
                // digits of another script
                special |= x.getAttributeLocalName(i).startsWith("transliteration-");
            }
            boolean clock = false;
            // the format of the only child
            StrictFormat only = null;
            while (x.next() != XMLStreamConstants.END_ELEMENT) {
                int ev = x.getEventType();
                if (ev == XMLStreamConstants.CHARACTERS || ev == XMLStreamConstants.CDATA) {
                    special |= !x.isWhiteSpace();
                }
                if (ev != XMLStreamConstants.START_ELEMENT) {
                    continue;
                }
                String ln = NS_NUMBER.equals(x.getNamespaceURI()) ? x.getLocalName() : "";
                switch (ln) {
                    case "hours":
                    case "minutes":
                    case "seconds":
                    case "am-pm":
                        clock = true;
                        Xml.skipElement(x);
                        break;
                    case "number":
                    case "text-content":
                        special |= only != null;
                        only = "number".equals(ln) ? readNumber(x) : NUMBER;
                        if ("text-content".equals(ln)) {
                            Xml.skipElement(x);
                        }
                        break;
                    case "text":
                        // text beside the number; some programs write it without content
                        special |= !x.getElementText().isEmpty();
                        break;
                    default:
                        // such as a condition, a color or a scientific number
                        special = true;
                        Xml.skipElement(x);
                        break;
                }
            }
            switch (type) {
                case "date-style":
                    return date(clock, false);
                case "time-style":
                    return date(true, elapsed);
                case "number-style":
                case "text-style":
                    return special || only == null ? SPECIAL : only;
                default:
                    return SPECIAL;
            }
        }

        // reads a number element, at whose start the reader is
        private static StrictFormat readNumber(XMLStreamReader x) throws XMLStreamException {
            String digits = null;
            String decimals = null;
            String min_decimals = null;
            boolean special = false;
            boolean known = true;
            for (int i = 0; i < x.getAttributeCount(); ++i) {
                String ns = x.getAttributeNamespace(i);
                String v = x.getAttributeValue(i).trim();
                switch (NS_NUMBER.equals(ns) || NS_EXTENSION.equals(ns) ? x.getAttributeLocalName(i) : "") {
                    case "min-integer-digits":
                        digits = v;
                        break;
                    case "decimal-places":
                        decimals = v;
                        break;
                    case "min-decimal-places":
                        min_decimals = v;
                        break;
                    case "grouping":
                        special |= !"false".equals(v);
                        break;
                    case "display-factor":
                        special |= !"1".equals(v);
                        break;
                    case "decimal-replacement":
                    case "max-blank-integer-digits":
                        // digits that are not always shown, and spaces in place of zeros
                        special = true;
                        break;
                    default:
                        // it can change what is shown
                        known = false;
                        break;
                }
            }
            while (x.next() != XMLStreamConstants.END_ELEMENT) {
                if (x.getEventType() == XMLStreamConstants.START_ELEMENT) {
                    // text between the digits
                    special = true;
                    Xml.skipElement(x);
                }
            }
            int n = digits == null ? 0 : count(digits);
            int places = decimals == null ? 0 : count(decimals);
            int min_places = min_decimals == null ? places : count(min_decimals);
            if (!known || n < 0 || places < 0 || min_places < 0) {
                return NONE;
            }
            // decimal places that are shown only if the number has them
            special |= min_places != places;
            if (special) {
                return SPECIAL;
            }
            if (decimals == null) {
                return n <= 1 ? NUMBER : SPECIAL;
            }
            return places == 0 && n > 0 ? zeros(n) : SPECIAL;
        }

        // returns the number of digits that an attribute gives, or -1 if it gives none
        private static int count(String text) {
            try {
                return Integer.parseInt(text);
            } catch (NumberFormatException e) {
                return -1;
            }
        }

        /** Returns the format of the cell style with the given name, or of a cell without a style for null */
        StrictFormat get(String name) {
            StrictFormat rv = formats.get(name);
            if (rv == null) {
                rv = find(name);
                formats.put(name, rv);
            }
            return rv;
        }

        private StrictFormat find(String name) {
            if (name == null) {
                name = common.cells.containsKey(DEFAULT) ? DEFAULT : null;
            } else {
                CellStyle s = automatic.cells.get(name);
                if (s != null) {
                    if (s.data != null) {
                        StrictFormat rv = automatic.data.get(s.data);
                        return rv != null ? rv : commonData(s.data);
                    }
                    name = s.parent;
                }
            }
            // a cell, a row or a column can name a common style as well, and does so for "Default"
            Set<String> seen = new HashSet<String>();
            while (name != null) {
                CellStyle s = common.cells.get(name);
                if (s == null || !seen.add(name)) {
                    // the workbook does not have the style, or it is its own parent
                    return NONE;
                }
                if (s.data != null) {
                    return commonData(s.data);
                }
                name = s.parent;
            }
            if (common.base != null && common.base.data != null) {
                return commonData(common.base.data);
            }
            return NUMBER;
        }

        // returns the data style with the given name in styles.xml
        private StrictFormat commonData(String name) {
            StrictFormat rv = common.data.get(name);
            return rv != null ? rv : page.data.getOrDefault(name, NONE);
        }
    }
}

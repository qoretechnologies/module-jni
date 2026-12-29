/*  OdfText.java Copyright 2026 Qore Technologies, s.r.o.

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

import java.util.ArrayDeque;

import org.qore.jni.InputLimits;

/**
 * Text that is made from the elements of an OpenDocument package
 *
 * Every character is paid for before it is added, and none is moved or copied again when the text goes on.  The methods
 * that read an element are called at its start and return at its end.  They follow the rules of ODFDOM, which these
 * data providers used before, so that the text of a document stays the same.
 */
public final class OdfText {
    private final OdfArchive archive;
    private final StringBuilder sb = new StringBuilder();

    /**
     * Creates an empty text
     *
     * @param archive the document
     */
    public OdfText(OdfArchive archive) {
        this.archive = archive;
    }

    void append(char[] c, int start, int len) {
        archive.payCharacters(len);
        sb.append(c, start, len);
    }

    void append(String s) {
        archive.payCharacters(s.length());
        sb.append(s);
    }

    /**
     * Adds a character
     *
     * @param c the character
     */
    public void append(char c) {
        archive.payCharacters(1);
        sb.append(c);
    }

    // adds the spaces of a text:s element
    private void appendSpaces(OdfPart part) {
        String value = part.getAttribute(OdfPart.TEXT, "c");
        int count = 1;
        if (value != null) {
            try {
                count = Integer.parseInt(value);
            } catch (NumberFormatException e) {
                // one space, as without a number
            }
        }
        if (count > 0) {
            archive.payCharacters(count);
            sb.repeat(' ', count);
        }
    }

    /**
     * Returns the number of characters
     *
     * @return the number
     */
    public int length() {
        return sb.length();
    }

    /**
     * Removes the characters after a position
     *
     * @param len the number of characters that stay
     */
    public void truncate(int len) {
        sb.setLength(len);
    }

    /**
     * Returns true if there is nothing but white space after a position
     *
     * @param start the position
     * @return true if there is not
     */
    public boolean isBlank(int start) {
        for (int i = start, e = sb.length(); i < e; ++i) {
            if (sb.charAt(i) > ' ') {
                return false;
            }
        }
        return true;
    }

    @Override
    public String toString() {
        return sb.toString();
    }

    /**
     * Adds the text of a paragraph or heading: its characters, spans and links, but not what is anchored in it
     *
     * @param part the part at the start of the element
     */
    public void addParagraph(OdfPart part) {
        while (true) {
            switch (part.next()) {
                case CHARACTERS:
                    part.addCharacters(this);
                    break;
                case START:
                    if (part.is(OdfPart.TEXT, "span") || part.is(OdfPart.TEXT, "a")) {
                        addParagraph(part);
                        break;
                    }
                    if (part.is(OdfPart.TEXT, "s")) {
                        appendSpaces(part);
                    } else if (part.is(OdfPart.TEXT, "tab")) {
                        append('\t');
                    } else if (part.is(OdfPart.TEXT, "line-break")) {
                        append('\n');
                    }
                    part.skip();
                    break;
                default:
                    return;
            }
        }
    }

    /**
     * Adds the text of a table cell: all characters in it, without a break between paragraphs
     *
     * @param part the part at the start of the element
     */
    void addCell(OdfPart part) {
        while (true) {
            switch (part.next()) {
                case CHARACTERS:
                    part.addCharacters(this);
                    break;
                case START:
                    switch (part.getLocalName()) {
                        case "s":
                            appendSpaces(part);
                            part.skip();
                            break;
                        case "line-break":
                            append('\n');
                            part.skip();
                            break;
                        case "tab":
                            append('\t');
                            part.skip();
                            break;
                        default:
                            addCell(part);
                            break;
                    }
                    break;
                default:
                    return;
            }
        }
    }

    /**
     * Adds the text of a shape or of the notes of a slide, with a line for each paragraph
     *
     * @param part the part at the start of the element
     */
    public void addShape(OdfPart part) {
        // a break is only added after text of the same element
        int start = sb.length();
        while (true) {
            switch (part.next()) {
                case CHARACTERS:
                    part.addCharacters(this);
                    break;
                case START:
                    switch (part.getLocalName()) {
                        case "p":
                        case "h":
                            if (sb.length() > start) {
                                append('\n');
                            }
                            addShape(part);
                            break;
                        case "line-break":
                            append('\n');
                            part.skip();
                            break;
                        case "tab":
                            append('\t');
                            part.skip();
                            break;
                        case "s":
                            append(' ');
                            part.skip();
                            break;
                        case "frame":
                        case "text-box":
                            addLine(part, start);
                            break;
                        default:
                            addShape(part);
                            break;
                    }
                    break;
                default:
                    return;
            }
        }
    }

    /**
     * Adds the text of a shape on a line of its own; nothing if it has no text
     *
     * @param part the part at the start of the element
     * @param start where the text began that the line belongs to
     */
    public void addLine(OdfPart part, int start) {
        int before = sb.length();
        if (before > start) {
            append('\n');
        }
        int line = sb.length();
        addShape(part);
        if (sb.length() == line) {
            truncate(before);
        }
    }

    /**
     * Adds all text of the document: its content, the headers and footers of the first page style, the properties, and
     * the same of each embedded document where it is used
     *
     * @param content the content at the start of the element with it
     */
    public void addDocument(OdfPart content) {
        addDocument(content, "", 0);
    }

    private void addDocument(OdfPart content, String path, int embedded) {
        addElement(content, path, embedded);
        try (OdfPart styles = archive.open(path + "styles.xml")) {
            if (styles != null && styles.find(OdfPart.STYLE, "master-page")) {
                addElement(styles, path, embedded);
            }
        }
        try (OdfPart meta = archive.open(path + "meta.xml")) {
            if (meta != null && meta.nextChild() && meta.nextChild(OdfPart.OFFICE, "meta")) {
                addElement(meta, path, embedded);
            }
        }
    }

    // adds the text in an element
    private void addElement(OdfPart part, String path, int embedded) {
        while (true) {
            switch (part.next()) {
                case CHARACTERS:
                    part.addCharacters(this);
                    break;
                case START:
                    addChild(part, path, embedded);
                    break;
                default:
                    return;
            }
        }
    }

    private void addChild(OdfPart part, String path, int embedded) {
        switch (part.getNamespace()) {
            case OdfPart.META:
            case OdfPart.DC:
                append('\r');
                break;
            case OdfPart.TEXT:
                switch (part.getLocalName()) {
                    case "p":
                    case "h":
                    case "line-break":
                        append('\r');
                        break;
                    case "s":
                        appendSpaces(part);
                        part.skip();
                        return;
                    case "tab":
                        append('\t');
                        part.skip();
                        return;
                    case "tracked-changes":
                        part.skip();
                        return;
                    case "a": {
                        String link = part.getAttribute(OdfPart.XLINK, "href");
                        if (link != null) {
                            append(link);
                        }
                        break;
                    }
                    default:
                        break;
                }
                break;
            case OdfPart.TABLE:
                if ("table".equals(part.getLocalName())) {
                    addTable(new OdfTable(part));
                    return;
                }
                break;
            case OdfPart.DRAW:
                if ("object".equals(part.getLocalName())) {
                    String link = part.getAttribute(OdfPart.XLINK, "href");
                    if (link != null) {
                        addEmbedded(path, link, embedded + 1);
                    }
                    part.skip();
                    return;
                }
                break;
            default:
                break;
        }
        addElement(part, path, embedded);
    }

    private void addTable(OdfTable table) {
        while (table.nextRow()) {
            for (int i = 0, e = table.getCellCount(); i < e; ++i) {
                append(table.getCell(i));
                append('\t');
            }
            append('\r');
        }
    }

    private void addEmbedded(String path, String link, int embedded) {
        String name = resolve(path, link);
        if (name == null) {
            return;
        }
        // also ends the text of a document that embeds itself
        if (embedded > OdfArchive.MAX_EMBEDDED_DEPTH) {
            throw InputLimits.limitError(String.format("the document has embedded documents more than %d "
                + "levels deep", OdfArchive.MAX_EMBEDDED_DEPTH));
        }
        try (OdfPart content = archive.open(name + "content.xml")) {
            // an object can be a formula, which has no text
            if (content != null && content.findBody()) {
                addDocument(content, name, embedded);
            }
        } catch (OdfArchive.FormatException e) {
            // an object that cannot be read has no text; the limits are those of the whole document
        }
    }

    // returns the directory of an embedded document in the package with "/" at its end, or an empty string for the
    // package itself; null if the link leads out of the package
    private static String resolve(String path, String link) {
        ArrayDeque<String> dirs = new ArrayDeque<String>();
        for (String dir : (path + link.replace('\\', '/')).split("/")) {
            if (dir.isEmpty() || dir.equals(".")) {
                continue;
            }
            if (!dir.equals("..")) {
                dirs.addLast(dir);
            } else if (dirs.pollLast() == null) {
                return null;
            }
        }
        return dirs.isEmpty() ? "" : String.join("/", dirs) + "/";
    }
}

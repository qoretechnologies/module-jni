/*  JasperLiterals.java Copyright 2026 Qore Technologies, s.r.o.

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

import java.util.ArrayList;
import java.util.List;

/**
 * Finds the string constants in a Java expression of a template.
 */
final class JasperLiterals {
    private final String text;
    private final List<String> constants = new ArrayList<>();
    private int pos = 0;

    /** The string literals that were read last and are joined with "+", or null. */
    private String joined = null;
    /** True if the joined literals are a part of a longer sum. */
    private boolean partial = false;
    /** True if the last token is a "+". */
    private boolean plus = false;

    private JasperLiterals(String text) {
        this.text = text;
    }

    /**
     * Returns the values of the string literals in the expression; literals that are joined with "+" are one value, and
     * those that are joined with anything else are none.
     *
     * For example, <tt>$F{ok} ? "a.png" : "dir/" + "b.png"</tt> has the values <tt>a.png</tt> and <tt>dir/b.png</tt>.
     */
    static List<String> get(String expression) {
        return new JasperLiterals(translateUnicode(expression)).read();
    }

    private List<String> read() {
        while (pos < text.length()) {
            char c = text.charAt(pos);
            if (Character.isWhitespace(c)) {
                ++pos;
            } else if (text.startsWith("//", pos)) {
                skipTo("\n");
            } else if (text.startsWith("/*", pos)) {
                pos += 2;
                skipTo("*/");
            } else if (text.startsWith("\"\"\"", pos)) {
                pos += 3;
                skipTo("\"\"\"");
                addToken();
            } else if (c == '"') {
                addLiteral(readQuoted());
            } else if (c == '\'') {
                readQuoted();
                addToken();
            } else if (c == '$' && pos + 2 < text.length() && text.charAt(pos + 2) == '{') {
                // a field, a parameter, a variable or a message, whose name can have any character
                skipTo("}");
                addToken();
            } else if (c == '+') {
                ++pos;
                if (joined != null && plus) {
                    partial = true;
                }
                plus = true;
            } else {
                ++pos;
                addToken();
            }
        }
        finish();
        return constants;
    }

    private void skipTo(String end) {
        int i = text.indexOf(end, pos);
        pos = i < 0 ? text.length() : i + end.length();
    }

    /**
     * Reads a string or character literal; returns null if it has no value.
     */
    private String readQuoted() {
        char quote = text.charAt(pos);
        int start = ++pos;
        while (pos < text.length() && text.charAt(pos) != quote) {
            pos += text.charAt(pos) == '\\' ? 2 : 1;
        }
        if (pos >= text.length()) {
            pos = text.length();
            return null;
        }
        try {
            return text.substring(start, pos++).translateEscapes();
        } catch (IllegalArgumentException e) {
            return null;
        }
    }

    private void addLiteral(String value) {
        if (value == null) {
            addToken();
        } else if (joined != null && plus) {
            joined += value;
        } else {
            finish();
            joined = value;
            partial = plus;
        }
        plus = false;
    }

    /** Called for a token that is no string literal and no "+". */
    private void addToken() {
        finish();
        plus = false;
    }

    private void finish() {
        if (joined != null && !partial && !plus) {
            constants.add(joined);
        }
        joined = null;
        partial = false;
    }

    /**
     * Replaces the Unicode escapes, as the Java compiler does before it reads the source.
     */
    private static String translateUnicode(String source) {
        StringBuilder rv = new StringBuilder(source.length());
        int i = 0;
        while (i < source.length()) {
            char c = source.charAt(i++);
            if (c != '\\' || i == source.length()) {
                rv.append(c);
            } else if (source.charAt(i) != 'u') {
                rv.append(c).append(source.charAt(i++));
            } else {
                int digits = i;
                while (digits < source.length() && source.charAt(digits) == 'u') {
                    ++digits;
                }
                try {
                    rv.append((char) Integer.parseInt(source, digits, digits + 4, 16));
                    i = digits + 4;
                } catch (IndexOutOfBoundsException | NumberFormatException e) {
                    // the compiler refuses the expression
                    rv.append(c);
                }
            }
        }
        return rv.toString();
    }
}

/*  FormatCode.java Copyright 2026 Qore Technologies, s.r.o.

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

import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** What the number format of an .xlsx cell makes of a number: a date or time, or a number
 *
 * A date is a number in the file, so only the format tells it. A format that can be neither recognized as one of dates
 * and times nor as one of numbers is {@link Kind#UNKNOWN}, so that no date is taken as a number.
 */
final class FormatCode {
    enum Kind { NUMBER, DATE, UNKNOWN }

    // text in quotes, a character after a backslash, the width of a character, a repeated one, and what is in brackets:
    // a color, a language, a condition or a number of hours, minutes or seconds
    private static final Pattern TOKEN = Pattern.compile("\"[^\"]*(?:\"|$)|\\\\.?|[_*].?|\\[([^\\]]*)(?:\\]|$)",
        Pattern.DOTALL);
    private static final Pattern ELAPSED = Pattern.compile("h+|m+|s+", Pattern.CASE_INSENSITIVE);
    // stands for a number of hours, minutes or seconds
    private static final char ELAPSED_MARK = '\u0001';

    private static final Pattern GENERAL = Pattern.compile("general", Pattern.CASE_INSENSITIVE);
    // "g/" and the name of the general format in another language is a number in some programs and a date of an era in
    // others; an era has no slash after it
    private static final Pattern ERA_SLASH = Pattern.compile("g/", Pattern.CASE_INSENSITIVE);
    private static final Pattern EXPONENT = Pattern.compile("([0#?.])e[+-]", Pattern.CASE_INSENSITIVE);
    private static final Pattern HALF_DAY = Pattern.compile("am/pm|a/p", Pattern.CASE_INSENSITIVE);
    private static final Pattern FRACTION = Pattern.compile("([s\u0001])[.,]0+", Pattern.CASE_INSENSITIVE);

    private static final Pattern CLOCK = Pattern.compile("[hs\u0001]", Pattern.CASE_INSENSITIVE);
    private static final Pattern SEPARATOR = Pattern.compile("\\\\[.,]|\"[.,]\"");

    private static final Pattern DIGIT = Pattern.compile("[0#?]");
    // the parts of a date or time: also the year of an era (e, r), the era (g), the Buddhist year or a calendar (b) and
    // the day of the week (a)
    private static final Pattern PART = Pattern.compile("[ymdhsegrba\u0001]", Pattern.CASE_INSENSITIVE);
    // letters that are no part of a date and no separator, as T and Z are.  Of the other scripts, only the characters
    // that stand for the units of dates and times and for the halves of a day are no such letters: in Chinese and
    // Japanese, in Korean, and the Cyrillic one for "year"
    private static final Pattern OTHER = Pattern.compile("[\\p{L}&&[^ymdhsegrbatzYMDHSEGRBATZ"
        + "\u5e74\u6708\u65e5\u6642\u65f6\u9ede\u70b9\u5206\u79d2\u4e0a\u4e0b\u5348\u524d\u5f8c"
        + "\ub144\uc6d4\uc77c\uc2dc\ubd84\ucd08\uc624\uc804\ud6c4\u0433]]");

    final Kind kind;
    /** True if it shows a number of hours, minutes or seconds, which can be more than a day, as [h]:mm does */
    final boolean elapsed;
    /** True for a date or time if the format shows a time; false if that depends on the language */
    final boolean shows_time;

    private FormatCode(Kind kind, boolean elapsed, boolean shows_time) {
        this.kind = kind;
        this.elapsed = elapsed;
        this.shows_time = shows_time;
    }

    /** Returns the format with the given id
     *
     * @param id the id of the format
     * @param code the format code that the workbook defines for it; null if it defines none
     */
    static FormatCode of(int id, String code) {
        return code == null ? builtin(id) : parse(code);
    }

    /*  The formats that a workbook uses without a definition (ECMA-376 part 1, 18.8.30). 27 - 36 and 50 - 58 depend on
        the language of the program that wrote the file, which the file does not tell: in each of the languages that
        have them they are dates or times. 59 - 81 are numbers and dates of the Thai version. No language
        defines 23 - 26.
    */
    private static FormatCode builtin(int id) {
        if ((id >= 14 && id <= 22) || (id >= 27 && id <= 36) || (id >= 45 && id <= 47) || (id >= 50 && id <= 58)) {
            return new FormatCode(Kind.DATE, id == 46, (id >= 18 && id <= 22) || id == 32 || id == 33
                || (id >= 45 && id <= 47));
        }
        return new FormatCode((id >= 0 && id <= 13) || (id >= 37 && id <= 49) ? Kind.NUMBER : Kind.UNKNOWN, false,
            false);
    }

    private static FormatCode parse(String code) {
        boolean elapsed = false;
        boolean condition = false;
        StringBuilder sb = new StringBuilder();
        Matcher m = TOKEN.matcher(code);
        int pos = 0;
        while (m.find()) {
            sb.append(code, pos, m.start());
            pos = m.end();
            String s = m.group(1);
            if (s != null && ELAPSED.matcher(s).matches()) {
                elapsed = true;
                sb.append(ELAPSED_MARK);
            } else {
                condition |= s != null && !s.isEmpty() && "<>=".indexOf(s.charAt(0)) >= 0;
                // the separator of a fraction of a second can be written as text
                sb.append(SEPARATOR.matcher(m.group()).matches() ? m.group().charAt(1) : ' ');
            }
        }
        sb.append(code, pos, code.length());
        if (ERA_SLASH.matcher(sb).find()) {
            return new FormatCode(Kind.UNKNOWN, false, false);
        }

        // the first section is that of positive numbers, unless there are conditions
        String[] sections = sb.toString().split(";", -1);
        Kind rv = section(sections[0]);
        for (int i = 1; condition && i < sections.length; ++i) {
            // text has no part in this
            if (!"@".equals(sections[i].trim()) && section(sections[i]) != rv) {
                rv = Kind.UNKNOWN;
            }
        }
        return new FormatCode(rv, elapsed, rv == Kind.DATE && (elapsed || CLOCK.matcher(sections[0]).find()));
    }

    // returns what a section shows, whose text and brackets are replaced
    private static Kind section(String s) {
        s = GENERAL.matcher(s).replaceAll("0");
        s = EXPONENT.matcher(s).replaceAll("$1");
        s = HALF_DAY.matcher(s).replaceAll("h");
        s = FRACTION.matcher(s).replaceAll("$1");
        boolean digit = DIGIT.matcher(s).find();
        boolean part = PART.matcher(s).find();
        if (OTHER.matcher(s).find()) {
            // a currency without quotes, such as 0 kn, has no part of a date
            return digit && !part && s.codePoints().noneMatch(c -> c >= 0x0e00 && c < 0x0e80) ? Kind.NUMBER
                : Kind.UNKNOWN;
        }
        return !part ? Kind.NUMBER : digit ? Kind.UNKNOWN : Kind.DATE;
    }
}

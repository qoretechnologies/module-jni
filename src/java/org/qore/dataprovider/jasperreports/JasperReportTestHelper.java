/*  JasperReportTestHelper.java Copyright 2026 Qore Technologies, s.r.o.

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
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.ObjectInputStream;
import java.io.ObjectOutputStream;
import java.io.Serializable;
import java.lang.reflect.InvocationHandler;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;
import java.util.ArrayList;
import java.util.List;

import java.nio.charset.StandardCharsets;

/**
 * Helper class for creating test JRXML templates for JasperReports data provider tests.
 */
public class JasperReportTestHelper {

    /**
     * Returns a simple JRXML template string with three fields: name (String),
     * age (Integer), and email (String).
     * The template includes a title band and a detail band for rendering data.
     *
     * @return A valid JRXML template string
     */
    public static String getSimpleJrxml() {
        return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            + "<jasperReport name=\"TestReport\" pageWidth=\"595\" pageHeight=\"842\" columnWidth=\"555\"\n"
            + "    leftMargin=\"20\" rightMargin=\"20\" topMargin=\"20\" bottomMargin=\"20\">\n"
            + "    <field name=\"name\" class=\"java.lang.String\"/>\n"
            + "    <field name=\"age\" class=\"java.lang.Integer\"/>\n"
            + "    <field name=\"email\" class=\"java.lang.String\"/>\n"
            + "    <title height=\"30\">\n"
            + "        <element kind=\"staticText\" x=\"0\" y=\"0\" width=\"555\" height=\"30\"\n"
            + "            fontSize=\"16\" bold=\"true\" hTextAlign=\"Center\">\n"
            + "            <text><![CDATA[Test Report]]></text>\n"
            + "        </element>\n"
            + "    </title>\n"
            + "    <detail>\n"
            + "        <band height=\"20\">\n"
            + "            <element kind=\"textField\" x=\"0\" y=\"0\" width=\"185\" height=\"20\">\n"
            + "                <expression><![CDATA[$F{name}]]></expression>\n"
            + "            </element>\n"
            + "            <element kind=\"textField\" x=\"185\" y=\"0\" width=\"185\" height=\"20\">\n"
            + "                <expression><![CDATA[$F{age}]]></expression>\n"
            + "            </element>\n"
            + "            <element kind=\"textField\" x=\"370\" y=\"0\" width=\"185\" height=\"20\">\n"
            + "                <expression><![CDATA[$F{email}]]></expression>\n"
            + "            </element>\n"
            + "        </band>\n"
            + "    </detail>\n"
            + "</jasperReport>\n";
    }

    /**
     * Returns the simple JRXML template as UTF-8 encoded bytes.
     *
     * @return The JRXML template as a byte array
     */
    public static byte[] getSimpleJrxmlBytes() {
        return getSimpleJrxml().getBytes(StandardCharsets.UTF_8);
    }

    /** The system property that counts the reads of markers; it is shared by all class loaders. */
    private static final String MARKER_PROPERTY = "org.qore.dataprovider.jasperreports.test.marker-reads";

    /** An object that does nothing but count how often it is created from serialized data. */
    public static final class Marker implements Serializable, Comparable<Marker> {
        private static final long serialVersionUID = 1L;

        @Override
        public int compareTo(Marker other) {
            return 0;
        }

        private void readObject(ObjectInputStream in) throws IOException, ClassNotFoundException {
            in.defaultReadObject();
            countRead();
        }
    }

    /** The handler of a proxy object; like Marker, it only counts how often it is created from serialized data. */
    public static final class MarkerHandler implements InvocationHandler, Serializable {
        private static final long serialVersionUID = 1L;

        @Override
        public Object invoke(Object proxy, Method method, Object[] args) {
            return null;
        }

        private void readObject(ObjectInputStream in) throws IOException, ClassNotFoundException {
            in.defaultReadObject();
            countRead();
        }
    }

    private static synchronized void countRead() {
        System.setProperty(MARKER_PROPERTY, String.valueOf(Integer.getInteger(MARKER_PROPERTY, 0) + 1));
    }

    /**
     * Returns the number of markers created from serialized data since the last call.
     */
    public static synchronized int takeMarkerReads() {
        int reads = Integer.getInteger(MARKER_PROPERTY, 0);
        System.clearProperty(MARKER_PROPERTY);
        return reads;
    }

    /**
     * Returns a serialized marker.
     *
     * @param form "object", "list", "array" or "proxy"
     */
    public static byte[] getSerializedMarker(String form) throws IOException {
        Object marker;
        switch (form) {
            case "object":
                marker = new Marker();
                break;
            case "list":
                marker = new ArrayList<>(List.of(new Marker()));
                break;
            case "array":
                marker = new Marker[] {new Marker()};
                break;
            case "proxy":
                marker = Proxy.newProxyInstance(JasperReportTestHelper.class.getClassLoader(),
                    new Class<?>[] {Runnable.class}, new MarkerHandler());
                break;
            default:
                throw new IllegalArgumentException(form);
        }
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        try (ObjectOutputStream stream = new ObjectOutputStream(out)) {
            stream.writeObject(marker);
        }
        return out.toByteArray();
    }

    /**
     * Returns the class name that a report gives with a serialized marker.
     */
    public static String getMarkerClass(String form) {
        switch (form) {
            case "object":
                return Marker.class.getName();
            case "list":
                return ArrayList.class.getName();
            case "array":
                return Marker[].class.getName();
            default:
                return Runnable.class.getName();
        }
    }

    /**
     * Reads a serialized object with no filter, to check that a marker is counted.
     */
    public static void readUnfiltered(byte[] data) throws IOException, ClassNotFoundException {
        try (ObjectInputStream in = new ObjectInputStream(new ByteArrayInputStream(data))) {
            in.readObject();
        }
    }
}

/*  JasperReportGenerator.java Copyright 2026 Qore Technologies, s.r.o.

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

import net.sf.jasperreports.engine.DefaultJasperReportsContext;
import net.sf.jasperreports.engine.JRDataSource;
import net.sf.jasperreports.engine.JRException;
import net.sf.jasperreports.engine.JRField;
import net.sf.jasperreports.engine.JRRuntimeException;
import net.sf.jasperreports.engine.JasperFillManager;
import net.sf.jasperreports.engine.JasperPrint;
import net.sf.jasperreports.engine.JasperReport;
import net.sf.jasperreports.engine.SimpleJasperReportsContext;
import net.sf.jasperreports.engine.design.JasperDesign;
import net.sf.jasperreports.engine.export.HtmlExporter;
import net.sf.jasperreports.engine.export.JRCsvExporter;
import net.sf.jasperreports.export.SimpleExporterInput;
import net.sf.jasperreports.export.SimpleHtmlExporterOutput;
import net.sf.jasperreports.export.SimpleOutputStreamExporterOutput;
import net.sf.jasperreports.export.SimpleWriterExporterOutput;
import net.sf.jasperreports.engine.export.ooxml.JRXlsxExporter;
import net.sf.jasperreports.engine.scriptlets.ScriptletFactory;
import net.sf.jasperreports.engine.util.AbstractClassFilter;
import net.sf.jasperreports.engine.util.DeserializationClassFilter;
import net.sf.jasperreports.engine.util.ValueClassFilter;
import net.sf.jasperreports.engine.xml.JRXmlLoader;
import net.sf.jasperreports.repo.RepositoryService;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.Closeable;
import java.io.IOException;
import java.io.OutputStream;
import java.io.StringWriter;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

import org.qore.jni.Hash;

/**
 * Wraps JasperReports to compile templates and generate reports in various formats.
 * Accepts JRXML source only and produces output as PDF, XLSX, HTML, or CSV.
 * Implements Closeable to ensure proper resource cleanup.
 */
public class JasperReportGenerator implements Closeable {
    private volatile JasperReport jasperReport;
    private ArrayList<Hash> records = new ArrayList<>();
    private HashMap<String, Object> parameters = new HashMap<>();

    /**
     * What the contexts of all generators share, created when the first generator is created.
     *
     * JasperReports keeps objects in a context that take longer to create than a small report, such as its XML mapper.
     */
    static final class SharedContext {
        static final SimpleJasperReportsContext CONTEXT = new SimpleJasperReportsContext();

        static {
            CONTEXT.setProperty(JasperHtmlMarkup.PROPERTY, JasperHtmlMarkup.class.getName());
        }
    }

    /** The JasperReports context of the reports: the default context, but what a report can load is limited. */
    private final SimpleJasperReportsContext context = new SimpleJasperReportsContext(SharedContext.CONTEXT);

    /** Decides which resources the reports load. */
    private final JasperRepository repository;

    /**
     * Creates a generator without a template, whose reports load resources only from the locations that are constants
     * of the template; see {@link #setTemplate(byte[])}.
     */
    public JasperReportGenerator() {
        this(false);
    }

    /**
     * Creates a generator without a template; see {@link #setTemplate(byte[])}.
     *
     * @param allowResourceLocations true if reports can load images and fonts from locations that are not constants of
     * the template
     */
    public JasperReportGenerator(boolean allowResourceLocations) {
        repository = new JasperRepository(allowResourceLocations);
        context.setExtensions(RepositoryService.class, List.of(repository));
        context.setExtensions(ScriptletFactory.class, List.of(repository));
    }

    /**
     * Compiles the template of the report; must be called before a report is generated.
     *
     * @param templateData JRXML source
     * @throws JasperTemplateException if the data is not JRXML source; compiled templates are refused
     */
    public void setTemplate(byte[] templateData) {
        JasperTemplateSource.check(templateData);
        try (ByteArrayInputStream bais = new ByteArrayInputStream(templateData)) {
            JasperDesign design = JRXmlLoader.load(SharedContext.CONTEXT, bais);
            jasperReport = new JasperSourceCompiler(context).compileReport(design);
        } catch (JRException | JRRuntimeException | IOException e) {
            // Print full stack trace to stderr for debugging
            System.err.println("=== JasperReports JRXML compilation error ===");
            e.printStackTrace(System.err);
            System.err.println("=== End JasperReports error ===");
            throw new RuntimeException("Failed to compile JRXML template ("
                + templateData.length + " bytes): " + e.getMessage(), e);
        }
    }

    /**
     * Adds a data record to the internal list for report filling.
     *
     * @param data The record data as a Hash
     */
    public synchronized void addRecord(Hash data) {
        records.add(data);
    }

    /**
     * Sets a report parameter.
     *
     * @param name The parameter name
     * @param value The parameter value
     */
    public synchronized void setParameter(String name, Object value) {
        parameters.put(name, value);
    }

    /**
     * Fills the report and exports it to the given format, returning the result as bytes.
     *
     * @param format The output format: "pdf", "xlsx", "html", or "csv"
     * @return The exported report as a byte array
     * @throws JRException if report filling or exporting fails
     * @throws IOException if an I/O error occurs
     * @throws IllegalArgumentException if the format is not supported
     */
    public byte[] generate(String format) throws JRException, IOException {
        try (ByteArrayOutputStream out = new ByteArrayOutputStream()) {
            generateToStream(format, out);
            return out.toByteArray();
        }
    }

    /**
     * Fills the report and exports it directly to a Java OutputStream.
     *
     * @param format The output format: "pdf", "xlsx", "html", or "csv"
     * @param stream The output stream to write to
     * @throws JRException if report filling or exporting fails
     * @throws IOException if an I/O error occurs
     * @throws IllegalArgumentException if the format is not supported
     */
    public void generateToStream(String format, OutputStream stream) throws JRException, IOException {
        try {
            export(format, stream);
        } catch (JRException | RuntimeException e) {
            // JasperReports can wrap the exception
            for (Throwable cause = e.getCause(); cause != null; cause = cause.getCause()) {
                if (cause instanceof JasperTemplateException) {
                    throw (JasperTemplateException) cause;
                }
            }
            throw e;
        }
    }

    /**
     * Fills the report and exports it to a stream.
     */
    private void export(String format, OutputStream stream) throws JRException, IOException {
        JasperPrint jasperPrint = fill();

        String fmt = format.toLowerCase();
        switch (fmt) {
            case "pdf": {
                JasperPdfExporter exporter = new JasperPdfExporter(context, repository);
                exporter.setExporterInput(new SimpleExporterInput(jasperPrint));
                exporter.setExporterOutput(new SimpleOutputStreamExporterOutput(stream));
                exporter.exportReport();
                break;
            }
            case "xlsx": {
                JRXlsxExporter exporter = new JRXlsxExporter(context);
                exporter.setExporterInput(new SimpleExporterInput(jasperPrint));
                exporter.setExporterOutput(new SimpleOutputStreamExporterOutput(stream));
                exporter.exportReport();
                break;
            }
            case "html": {
                HtmlExporter exporter = new HtmlExporter(context);
                exporter.setExporterInput(new SimpleExporterInput(jasperPrint));
                exporter.setExporterOutput(new SimpleHtmlExporterOutput(stream));
                exporter.exportReport();
                break;
            }
            case "csv": {
                JRCsvExporter exporter = new JRCsvExporter(context);
                exporter.setExporterInput(new SimpleExporterInput(jasperPrint));
                exporter.setExporterOutput(new SimpleWriterExporterOutput(stream));
                exporter.exportReport();
                break;
            }
            default:
                throw new IllegalArgumentException("Unsupported export format: " + format
                    + "; supported formats are: pdf, xlsx, html, csv");
        }
    }

    /**
     * Refuses to generate a report when the host has turned off the class filter of JasperReports.
     *
     * JasperReports reads the setting from its default context, whatever context a report has.
     */
    private static void checkClassFilter() {
        if (!new ValueClassFilter(DefaultJasperReportsContext.getInstance()).isFilteringEnabled()) {
            throw new IllegalStateException("no report can be generated, because the JasperReports property \""
                + DeserializationClassFilter.PROPERTY_CLASS_FILTER_ENABLED + "\" is set to false; remove this setting");
        }
        // a filter with a list that allows any class would also allow this one, which is never part of a report
        for (AbstractClassFilter filter : List.of(
                new ValueClassFilter(DefaultJasperReportsContext.getInstance()),
                new DeserializationClassFilter(DefaultJasperReportsContext.getInstance()))) {
            if (filter.isClassVisible(JasperReportGenerator.class.getName())) {
                throw new IllegalStateException("no report can be generated, because a JasperReports property with the "
                    + "prefix \"" + (filter instanceof ValueClassFilter
                        ? ValueClassFilter.PROPERTY_PREFIX_CLASS_WHITELIST
                        : DeserializationClassFilter.PROPERTY_PREFIX_CLASS_WHITELIST)
                    + "\" allows every class; name only the classes that reports need");
            }
        }
    }

    /**
     * Fills the report with the records added so far.
     */
    private JasperPrint fill() throws JRException {
        if (jasperReport == null) {
            throw new IllegalStateException("the report has no template");
        }
        checkClassFilter();
        // JasperReports sets the data source in the parameters, so each report has its own
        HashListDataSource dataSource;
        HashMap<String, Object> reportParameters;
        synchronized (this) {
            dataSource = new HashListDataSource(new ArrayList<>(records));
            reportParameters = new HashMap<>(parameters);
        }
        return JasperFillManager.getInstance(context).fill(jasperReport, reportParameters, dataSource);
    }

    /**
     * Fills the report and exports it directly to a Qore OutputStream.
     *
     * @param format The output format: "pdf", "xlsx", "html", or "csv"
     * @param stream The Qore output stream to write to
     * @throws JRException if report filling or exporting fails
     * @throws IOException if an I/O error occurs
     * @throws IllegalArgumentException if the format is not supported
     */
    public void generateToStream(String format, qore.Qore.OutputStream stream) throws JRException, IOException {
        generateToStream(format, new org.qore.jni.QoreOutputStreamWrapper(stream));
    }

    /**
     * Closes the generator and releases resources.
     */
    @Override
    public void close() throws IOException {
        jasperReport = null;
        records = null;
        parameters = null;
    }

    /**
     * JRDataSource implementation that iterates over an ArrayList of Hash records.
     * Each Hash represents a row of data, with keys corresponding to field names.
     */
    private static class HashListDataSource implements JRDataSource {
        private final ArrayList<Hash> data;
        private int index = -1;

        /**
         * Creates a new HashListDataSource.
         *
         * @param data The list of Hash records
         */
        HashListDataSource(ArrayList<Hash> data) {
            this.data = data;
        }

        /**
         * Advances to the next record.
         *
         * @return true if there is a next record, false otherwise
         */
        @Override
        public boolean next() {
            index++;
            return index < data.size();
        }

        /**
         * Returns the value of a field from the current record, with type coercion
         * to match the expected field type.
         *
         * @param jrField The field descriptor
         * @return The field value from the current Hash, coerced to the expected type
         */
        @Override
        public Object getFieldValue(JRField jrField) {
            Object value = data.get(index).get(jrField.getName());
            if (value == null) {
                return null;
            }
            // Coerce types to match what JasperReports expects
            Class<?> valueClass = jrField.getValueClass();
            if (valueClass == Integer.class && value instanceof Number) {
                return ((Number) value).intValue();
            } else if (valueClass == Long.class && value instanceof Number) {
                return ((Number) value).longValue();
            } else if (valueClass == Float.class && value instanceof Number) {
                return ((Number) value).floatValue();
            } else if (valueClass == Double.class && value instanceof Number) {
                return ((Number) value).doubleValue();
            } else if (valueClass == Short.class && value instanceof Number) {
                return ((Number) value).shortValue();
            } else if (valueClass == Byte.class && value instanceof Number) {
                return ((Number) value).byteValue();
            } else if (valueClass == java.math.BigDecimal.class && value instanceof Number) {
                return new java.math.BigDecimal(value.toString());
            } else if (valueClass == String.class && !(value instanceof String)) {
                return value.toString();
            }
            return value;
        }
    }
}

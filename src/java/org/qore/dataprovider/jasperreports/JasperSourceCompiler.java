/*  JasperSourceCompiler.java Copyright 2026 Qore Technologies, s.r.o.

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

import java.io.Closeable;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.Serializable;
import java.net.URL;
import java.util.Map;

import net.sf.jasperreports.engine.JRException;
import net.sf.jasperreports.engine.JRExpression;
import net.sf.jasperreports.engine.JasperReportsContext;
import net.sf.jasperreports.engine.design.JRJdtCompiler;
import net.sf.jasperreports.engine.fill.JREvaluator;
import net.sf.jasperreports.engine.fill.JRExpressionEvalException;
import net.sf.jasperreports.engine.fill.JRFillField;
import net.sf.jasperreports.engine.fill.JRFillParameter;
import net.sf.jasperreports.engine.fill.JRFillSubreport;
import net.sf.jasperreports.engine.fill.JRFillVariable;
import net.sf.jasperreports.engine.type.WhenResourceMissingTypeEnum;
import net.sf.jasperreports.parts.subreport.SubreportFillPart;

/**
 * The compiler of JasperReports for templates with Java expressions, for reports that load no compiled subreport.
 *
 * JasperReports loads a subreport whose expression gives a file, a URL or an input stream as a serialized Java object,
 * without its repository services, so such a value is refused when the expression is evaluated; JasperRepository
 * refuses a subreport that is given by a location string.  A subreport expression that gives a JasperReport object
 * (for example one that JasperCompileManager.compileReport() made from JRXML source) is not affected.
 *
 * A compiled report names the class of its compiler, which JasperReports creates again to load the report's
 * expressions when the report is filled, so the class and its constructor are public.
 */
public class JasperSourceCompiler extends JRJdtCompiler {
    /**
     * Creates the compiler.
     *
     * @param context the JasperReports context
     */
    public JasperSourceCompiler(JasperReportsContext context) {
        super(context);
    }

    /**
     * Returns the name of the class that creates the evaluators when the report is filled.
     *
     * JRJdtCompiler gives the name of another compiler here, whose evaluators do not refuse compiled subreports.
     */
    @Override
    protected String getCompilerClass() {
        return JasperSourceCompiler.class.getName();
    }

    @Override
    protected JREvaluator createEvaluator(Serializable compileData, String unitName) throws JRException {
        return new SourceEvaluator(super.createEvaluator(compileData, unitName));
    }

    /**
     * Evaluates expressions with another evaluator and refuses a compiled subreport.
     */
    private static final class SourceEvaluator extends JREvaluator {
        /** The method of JasperReports that evaluates the expression of a subreport, in both classes below. */
        private static final String SUBREPORT_METHOD = "evaluateReportSource";

        private static final StackWalker WALKER = StackWalker.getInstance(
            StackWalker.Option.RETAIN_CLASS_REFERENCE);

        private final JREvaluator evaluator;

        SourceEvaluator(JREvaluator evaluator) {
            this.evaluator = evaluator;
        }

        @Override
        public void init(Map<String, JRFillParameter> parameters, Map<String, JRFillField> fields,
                Map<String, JRFillVariable> variables, WhenResourceMissingTypeEnum resourceMissingType,
                boolean ignoreNPE) throws JRException {
            evaluator.init(parameters, fields, variables, resourceMissingType, ignoreNPE);
        }

        @Override
        public Object evaluate(JRExpression expression) throws JRExpressionEvalException {
            return check(evaluator.evaluate(expression));
        }

        @Override
        public Object evaluateOld(JRExpression expression) throws JRExpressionEvalException {
            return check(evaluator.evaluateOld(expression));
        }

        @Override
        public Object evaluateEstimated(JRExpression expression) throws JRExpressionEvalException {
            return check(evaluator.evaluateEstimated(expression));
        }

        /**
         * Refuses the value of a subreport expression that JasperReports would deserialize.
         */
        private static Object check(Object value) {
            if ((value instanceof File || value instanceof URL || value instanceof InputStream)
                    && isSubreportExpression()) {
                if (value instanceof Closeable) {
                    try {
                        ((Closeable) value).close();
                    } catch (IOException e) {
                        // the stream is not used; the subreport is refused
                    }
                }
                throw JasperRepository.refuseSubreport("given as an object of class " + value.getClass().getName());
            }
            return value;
        }

        /**
         * Returns true if JasperReports evaluates the current expression to get a subreport.
         *
         * An evaluator is not told what an expression is for, and files, URLs and streams are valid values of other
         * expressions (images, and the parameters of a subreport), so the caller is identified.
         */
        private static boolean isSubreportExpression() {
            return WALKER.walk(frames -> frames.anyMatch(frame ->
                SUBREPORT_METHOD.equals(frame.getMethodName())
                    && (frame.getDeclaringClass() == JRFillSubreport.class
                        || frame.getDeclaringClass() == SubreportFillPart.class)));
        }

        // the methods below are called only by the implementations in JREvaluator that this class overrides

        @Override
        protected void customizedInit(Map<String, JRFillParameter> parameters, Map<String, JRFillField> fields,
                Map<String, JRFillVariable> variables) {
            throw new UnsupportedOperationException();
        }

        @Override
        protected Object evaluate(int id) {
            throw new UnsupportedOperationException();
        }

        @Override
        protected Object evaluateOld(int id) {
            throw new UnsupportedOperationException();
        }

        @Override
        protected Object evaluateEstimated(int id) {
            throw new UnsupportedOperationException();
        }
    }
}

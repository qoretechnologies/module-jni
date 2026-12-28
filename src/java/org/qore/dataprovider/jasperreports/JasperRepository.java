/*  JasperRepository.java Copyright 2026 Qore Technologies, s.r.o.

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
import java.io.InputStream;

import java.util.Collection;
import java.util.Collections;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.WeakHashMap;
import java.util.concurrent.ConcurrentHashMap;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

import javax.xml.XMLConstants;
import javax.xml.parsers.DocumentBuilderFactory;
import javax.xml.parsers.ParserConfigurationException;

import net.sf.jasperreports.dataadapters.DataAdapter;
import net.sf.jasperreports.dataadapters.FileDataAdapter;
import net.sf.jasperreports.dataadapters.RepositoryDataLocation;
import net.sf.jasperreports.dataadapters.repo.DataAdapterResource;
import net.sf.jasperreports.engine.DefaultJasperReportsContext;
import net.sf.jasperreports.engine.JRAbstractScriptlet;
import net.sf.jasperreports.engine.JRConditionalStyle;
import net.sf.jasperreports.engine.JRException;
import net.sf.jasperreports.engine.JRParameter;
import net.sf.jasperreports.engine.JRPropertiesUtil;
import net.sf.jasperreports.engine.JRRuntimeException;
import net.sf.jasperreports.engine.JRStyle;
import net.sf.jasperreports.engine.JRTemplate;
import net.sf.jasperreports.engine.JRTemplateReference;
import net.sf.jasperreports.engine.JasperReport;
import net.sf.jasperreports.engine.JasperReportsContext;
import net.sf.jasperreports.engine.fonts.FontFace;
import net.sf.jasperreports.engine.fonts.FontFamily;
import net.sf.jasperreports.engine.scriptlets.ScriptletFactory;
import net.sf.jasperreports.engine.scriptlets.ScriptletFactoryContext;
import net.sf.jasperreports.engine.util.JRImageLoader;
import net.sf.jasperreports.engine.util.JRLoader;
import net.sf.jasperreports.engine.xml.JRXmlTemplateLoader;
import net.sf.jasperreports.engine.xml.JRXmlWriter;
import net.sf.jasperreports.repo.InputStreamResource;
import net.sf.jasperreports.repo.RepositoryContext;
import net.sf.jasperreports.repo.RepositoryService;
import net.sf.jasperreports.repo.Resource;
import net.sf.jasperreports.repo.ResourceBundleResource;
import net.sf.jasperreports.repo.ResourceInfo;
import net.sf.jasperreports.repo.SerializableResource;
import net.sf.jasperreports.repo.SimpleRepositoryContext;

import org.w3c.dom.Element;
import org.w3c.dom.Node;

import org.xml.sax.SAXException;

import org.qore.jni.InputLimits;

/**
 * The repository service of JasperReports that decides which resources the reports of one generator load.
 *
 * JasperReports asks its repository services in turn for each resource that has a location, when it fills a report and
 * when it exports it.  This service comes first, and has no resource of its own, so that the next service loads the
 * resources that it does not refuse.  It refuses, before the location is used:
 * - a resource that is loaded as a serialized Java object (a compiled subreport), whatever the location is
 * - a location that is not a constant of the template, unless the option of the data provider allows it
 *
 * The constants of a report are read from the report when JasperReports starts to fill it, which is also done for each
 * subreport; as a scriptlet factory, this class is told then.  The files that a data adapter or a style template names
 * are added when the template's data adapter or style template is loaded.
 */
final class JasperRepository implements RepositoryService, ScriptletFactory {
    /** The option of the data provider that allows all locations. */
    private static final String OPTION = "allow_resource_locations";

    /** The PDF font of styled text, in the text or in a Java string. */
    private static final Pattern STYLED_FONT_RE = Pattern.compile("\\bpdfFontName\\s*=\\s*\\\\?([\"'])(.*?)\\\\?\\1",
        Pattern.DOTALL);

    /** The icons that JasperReports draws itself, for example for an image that cannot be loaded. */
    private static final Set<String> ICONS = Set.of(JRImageLoader.PIXEL_IMAGE_RESOURCE,
        JRImageLoader.NO_IMAGE_RESOURCE, JRImageLoader.SUBREPORT_IMAGE_RESOURCE, JRImageLoader.CHART_IMAGE_RESOURCE,
        JRImageLoader.CROSSTAB_IMAGE_RESOURCE, JRImageLoader.COMPONENT_IMAGE_RESOURCE);

    /** A field, parameter, variable or resource in an expression. */
    private static final Pattern REFERENCE_RE = Pattern.compile("\\$[FPVR]!?\\{[^{}]*\\}");

    /** The number of names that an error gives. */
    private static final int MAX_REFERENCES = 5;

    private final boolean allowAll;

    /** The locations that can be loaded. */
    private final Set<String> locations = ConcurrentHashMap.newKeySet();

    /** The locations of style templates, which are also in the locations above. */
    private final Set<String> styleTemplates = ConcurrentHashMap.newKeySet();

    /** The fields, parameters and variables in the expressions of the templates that give a location, for the error. */
    private final Set<String> references = Collections.synchronizedSet(new LinkedHashSet<>());

    /** The reports whose constants were read; a report has no equals() of its own. */
    private final Set<JasperReport> reports = Collections.synchronizedSet(
        Collections.newSetFromMap(new WeakHashMap<>()));

    /**
     * Creates the service.
     *
     * @param allowAll true if a report can load a resource from any location
     */
    JasperRepository(boolean allowAll) {
        this.allowAll = allowAll;
    }

    /**
     * Returns the exception for a compiled subreport.
     *
     * @param source how the template gives the subreport
     */
    static JasperTemplateException refuseSubreport(String source) {
        return new JasperTemplateException("a subreport that is " + source + " is refused, because JasperReports loads "
            + "it as a compiled template (.jasper), which is a serialized Java object; compile the subreport from its "
            + "JRXML source in the subreport expression, for example with JasperCompileManager.compileReport()");
    }

    /**
     * Returns the exception for a location that is not a constant of the template.
     *
     * It names the fields, parameters and variables that the template uses for locations, and no other text of the
     * template and no value, as these can have a password.
     */
    private JasperTemplateException refuseLocation() {
        StringBuilder text = new StringBuilder("the location of an image, a font or another resource of the report is "
            + "not a constant of the template, so it is refused; set the \"" + OPTION + "\" option of the data "
            + "provider to load it");
        synchronized (references) {
            String separator = "; the template uses for locations: ";
            for (String reference : references) {
                text.append(separator).append(reference);
                separator = ", ";
            }
        }
        return new JasperTemplateException(text.toString());
    }

    @Override
    public Resource getResource(String uri) {
        if (!isAllowed(uri, DefaultJasperReportsContext.getInstance())) {
            throw refuseLocation();
        }
        return null;
    }

    @Override
    public <K extends Resource> K getResource(String uri, Class<K> resourceType) {
        return getResource(SimpleRepositoryContext.of(DefaultJasperReportsContext.getInstance()), uri, resourceType);
    }

    @Override
    public <K extends Resource> K getResource(RepositoryContext context, String uri, Class<K> resourceType) {
        if (SerializableResource.class.isAssignableFrom(resourceType)) {
            throw refuseSubreport("given by its location");
        }
        // the name of a resource bundle is an attribute of the template, never an expression
        if (allowAll || ResourceBundleResource.class.isAssignableFrom(resourceType)) {
            return null;
        }
        if (!isAllowed(uri, context.getJasperReportsContext())) {
            throw refuseLocation();
        }
        if (DataAdapterResource.class.isAssignableFrom(resourceType)) {
            K resource = load(context, uri, resourceType);
            if (resource != null) {
                addDataAdapter(((DataAdapterResource) resource).getDataAdapter());
            }
            return resource;
        }
        if (styleTemplates.contains(uri) && resourceType == InputStreamResource.class) {
            return resourceType.cast(loadStyleTemplate(context, uri));
        }
        return null;
    }

    /**
     * Resolves a location in the directory of the resource that names it.
     *
     * JasperReports loads the resource from the resolved location afterwards, so that location is allowed as well.  A
     * location that is not allowed is returned unchanged, and refused when JasperReports loads the resource.
     */
    @Override
    public ResourceInfo getResourceInfo(RepositoryContext context, String location) {
        if (allowAll) {
            return null;
        }
        if (!isAllowed(location, context.getJasperReportsContext())) {
            return new UnresolvedLocation(location);
        }
        for (RepositoryService service : getNextServices(context)) {
            ResourceInfo info = service.getResourceInfo(context, location);
            if (info != null) {
                String resolved = info.getRepositoryResourceLocation();
                if (resolved != null) {
                    if (styleTemplates.contains(location)) {
                        styleTemplates.add(resolved);
                    }
                    locations.add(resolved);
                }
                return info;
            }
        }
        return null;
    }

    @Override
    public void saveResource(String uri, Resource resource) {
        throw new UnsupportedOperationException();
    }

    /**
     * Reads the constants of a report or subreport before its first resource is loaded.
     *
     * @return null: this class makes no scriptlets
     */
    @Override
    public List<JRAbstractScriptlet> getScriplets(ScriptletFactoryContext context) throws JRException {
        if (!allowAll) {
            JasperReport report = (JasperReport) context.getParameterValues().get(JRParameter.JASPER_REPORT);
            // the report is added last: until then, another thread that generates it at the same time reads it as well
            if (report != null && !reports.contains(report)) {
                addReport(report);
                reports.add(report);
            }
        }
        return null;
    }

    /**
     * Returns true if a resource can be loaded from the location.
     */
    boolean isAllowed(String location, JasperReportsContext context) {
        return allowAll || locations.contains(location) || ICONS.contains(location)
            || isConfigured(location, context);
    }

    /**
     * Returns true if the location comes from the configuration of JasperReports in this process: a font of a font
     * extension, or the value of a property.
     */
    private static boolean isConfigured(String location, JasperReportsContext context) {
        List<FontFamily> families = context.getExtensions(FontFamily.class);
        if (families != null) {
            for (FontFamily family : families) {
                for (FontFace face : new FontFace[] { family.getNormalFace(), family.getBoldFace(),
                        family.getItalicFace(), family.getBoldItalicFace() }) {
                    if (face != null && (location.equals(face.getTtf()) || location.equals(face.getPdf())
                            || location.equals(face.getEot()) || location.equals(face.getSvg())
                            || location.equals(face.getWoff()))) {
                        return true;
                    }
                }
            }
        }
        Map<String, String> properties = context.getProperties();
        return properties != null && properties.entrySet().stream().anyMatch(entry ->
            isJasperName(entry.getKey()) && location.equals(entry.getValue()));
    }

    /** Returns true if JasperReports gives the property or the parameter its meaning. */
    private static boolean isJasperName(String name) {
        return name.startsWith(JRPropertiesUtil.PROPERTY_PREFIX);
    }

    /**
     * Returns the services that JasperReports asks after this one.
     */
    private List<RepositoryService> getNextServices(RepositoryContext context) {
        List<RepositoryService> services = context.getJasperReportsContext().getExtensions(RepositoryService.class);
        return services.subList(services.indexOf(this) + 1, services.size());
    }

    /**
     * Loads a resource with the next services; returns null if there is none.
     */
    private <K extends Resource> K load(RepositoryContext context, String uri, Class<K> resourceType) {
        for (RepositoryService service : getNextServices(context)) {
            K resource = service.getResource(context, uri, resourceType);
            if (resource != null) {
                return resource;
            }
        }
        return null;
    }

    /**
     * Allows the location of the data that a data adapter reads.
     */
    private void addDataAdapter(DataAdapter adapter) {
        if (adapter instanceof FileDataAdapter
                && ((FileDataAdapter) adapter).getDataFile() instanceof RepositoryDataLocation) {
            add(locations, ((RepositoryDataLocation) ((FileDataAdapter) adapter).getDataFile()).getLocation());
        }
    }

    /**
     * Loads a style template of the report, and allows the fonts and the style templates that it names.
     */
    private InputStreamResource loadStyleTemplate(RepositoryContext context, String uri) {
        InputStreamResource resource = load(context, uri, InputStreamResource.class);
        if (resource == null) {
            return null;
        }
        byte[] data;
        try (InputStream is = resource.getInputStream()) {
            data = JRLoader.readBytes(is);
        } catch (IOException e) {
            throw new JRRuntimeException(e);
        }
        JRTemplate template = JRXmlTemplateLoader.getInstance(context).loadTemplate(new ByteArrayInputStream(data));
        if (template.getIncludedTemplates() != null) {
            for (JRTemplateReference reference : template.getIncludedTemplates()) {
                add(styleTemplates, reference.getLocation());
                add(locations, reference.getLocation());
            }
        }
        if (template.getStyles() != null) {
            for (JRStyle style : template.getStyles()) {
                add(locations, style.getOwnPdfFontName());
                if (style.getConditionalStyles() != null) {
                    for (JRConditionalStyle conditional : style.getConditionalStyles()) {
                        add(locations, conditional.getOwnPdfFontName());
                    }
                }
            }
        }
        InputStreamResource rv = new InputStreamResource();
        rv.setInputStream(new ByteArrayInputStream(data));
        return rv;
    }

    /**
     * Allows the locations that are constants of the report.
     *
     * They are read from the JRXML source of the report, as this has each element of every component in the same form.
     */
    private void addReport(JasperReport report) throws JRException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        new JRXmlWriter(JasperReportGenerator.SharedContext.CONTEXT).write(report, out, "UTF-8");
        try {
            DocumentBuilderFactory factory = DocumentBuilderFactory.newInstance();
            factory.setFeature("http://apache.org/xml/features/disallow-doctype-decl", true);
            factory.setFeature(XMLConstants.FEATURE_SECURE_PROCESSING, true);
            // the JDK (since release 24) allows 100,000 characters from entities in a document, and counts character
            // entities such as "&amp;" as well; a DTD is refused, so there are no others
            for (String limit : new String[] {"jdk.xml.maxGeneralEntitySizeLimit", "jdk.xml.totalEntitySizeLimit"}) {
                try {
                    factory.setAttribute(limit, String.valueOf(InputLimits.HARD_MAX_UNCOMPRESSED_SIZE));
                } catch (IllegalArgumentException e) {
                    // a parser of another library, which does not have the limit
                }
            }
            addConstants(factory.newDocumentBuilder().parse(new ByteArrayInputStream(out.toByteArray()))
                .getDocumentElement());
        } catch (ParserConfigurationException | SAXException | IOException e) {
            throw new JRException(e);
        }
    }

    /**
     * Allows the locations that are constants of an element of the JRXML source and of the elements in it.
     */
    private void addConstants(Element element) {
        String name = element.getTagName();
        switch (name) {
            case "expression":
                if ("image".equals(((Element) element.getParentNode()).getAttribute("kind"))) {
                    addLiterals(locations, element);
                    addReferences(element);
                }
                break;
            case "template":
                addLiterals(styleTemplates, element);
                addLiterals(locations, element);
                addReferences(element);
                break;
            case "propertyExpression":
                if (isJasperName(element.getAttribute("name"))) {
                    addReferences(element);
                }
                break;
            case "property":
                if (isJasperName(element.getAttribute("name"))) {
                    add(locations, element.hasAttribute("value") ? element.getAttribute("value")
                        : element.getTextContent());
                }
                break;
            case "defaultValueExpression":
                // a parameter that JasperReports itself reads, for example the location of the data of a query
                if (isJasperName(((Element) element.getParentNode()).getAttribute("name"))) {
                    addLiterals(locations, element);
                }
                break;
            default:
                break;
        }
        if (element.hasAttribute("pdfFontName")) {
            add(locations, element.getAttribute("pdfFontName"));
        }
        for (Node node = element.getFirstChild(); node != null; node = node.getNextSibling()) {
            if (node instanceof Element) {
                addConstants((Element) node);
            } else if (node.getNodeValue() != null) {
                // constant styled text
                Matcher matcher = STYLED_FONT_RE.matcher(node.getNodeValue());
                while (matcher.find()) {
                    add(locations, matcher.group(2));
                }
            }
        }
    }

    /**
     * Adds the string constants of an expression.
     */
    private static void addLiterals(Collection<String> set, Element expression) {
        for (String literal : JasperLiterals.get(expression.getTextContent())) {
            add(set, literal);
        }
    }

    /**
     * Adds the fields, parameters and variables of an expression to the text of the error.
     */
    private void addReferences(Element expression) {
        Matcher matcher = REFERENCE_RE.matcher(expression.getTextContent());
        while (matcher.find()) {
            synchronized (references) {
                if (references.size() < MAX_REFERENCES) {
                    references.add(matcher.group());
                }
            }
        }
    }

    private static void add(Collection<String> set, String location) {
        if (location != null && !location.isEmpty()) {
            set.add(location);
        }
    }

    /**
     * A location that was not looked up.
     */
    private static final class UnresolvedLocation implements ResourceInfo {
        private final String location;

        UnresolvedLocation(String location) {
            this.location = location;
        }

        @Override
        public String getRepositoryResourceLocation() {
            return location;
        }

        @Override
        public String getRepositoryContextLocation() {
            return null;
        }
    }
}

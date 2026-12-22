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

import net.sf.jasperreports.repo.RepositoryService;
import net.sf.jasperreports.repo.Resource;
import net.sf.jasperreports.repo.SerializableResource;

/**
 * A repository service of JasperReports that refuses the resources that are loaded as serialized Java objects.
 *
 * JasperReports asks its repository services in turn for each resource that a template names with a location.  This
 * service comes first: it refuses a compiled report (a subreport), whatever the location is and before it is read, and
 * has no resource of its own, so that the next service loads the others (images, styles, data adapters, resource
 * bundles and data), none of which is a serialized Java object.
 */
final class JasperRepository implements RepositoryService {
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

    @Override
    public Resource getResource(String uri) {
        return null;
    }

    @Override
    public <K extends Resource> K getResource(String uri, Class<K> resourceType) {
        if (SerializableResource.class.isAssignableFrom(resourceType)) {
            throw refuseSubreport("given by its location");
        }
        return null;
    }

    @Override
    public void saveResource(String uri, Resource resource) {
        throw new UnsupportedOperationException();
    }
}

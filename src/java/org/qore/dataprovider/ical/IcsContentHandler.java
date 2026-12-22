/*  IcsContentHandler.java Copyright 2026 Qore Technologies, s.r.o.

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

package org.qore.dataprovider.ical;

import net.fortuna.ical4j.data.DefaultContentHandler;
import net.fortuna.ical4j.model.Calendar;
import net.fortuna.ical4j.model.Component;
import net.fortuna.ical4j.model.Parameter;
import net.fortuna.ical4j.model.Property;
import net.fortuna.ical4j.model.TimeZoneRegistry;

import java.util.Locale;
import java.util.Set;
import java.util.function.Consumer;
import java.util.regex.Pattern;

/**
 * Accepts calendars with a local time in a property that must have a time in UTC, as other programs write them.
 *
 * ical4j refuses the calendar if such a property has a time zone that Java does not have, and otherwise takes a local
 * time for a time in UTC.  The time zone is removed, and the local time is kept in a parameter for the reader.
 */
class IcsContentHandler extends DefaultContentHandler {
    /** The parameter with the local time of a property that must have a time in UTC */
    static final String LOCAL_VALUE = "X-QORE-LOCAL-VALUE";

    private static final Set<String> UTC_PROPERTIES = Set.of(Property.CREATED, Property.LAST_MODIFIED,
        Property.COMPLETED, Property.DTSTAMP, Property.ACKNOWLEDGED, Property.TZUNTIL);

    private static final Pattern LOCAL_FORMAT = Pattern.compile("\\d{8}(T\\d{6})?");

    private final IcsTimeZoneRegistry registry;
    private boolean utcProperty = false;
    /** The number of rules in the time zone definition that is being read, or -1 in another component */
    private int zoneRules = -1;

    IcsContentHandler(Consumer<Calendar> consumer, TimeZoneRegistry registry) {
        super(consumer, registry);
        this.registry = (IcsTimeZoneRegistry)registry;
    }

    @Override
    public void startComponent(String name) {
        // a component in a definition does not start another one: ical4j reads its rules as a part of the definition
        if (getComponentBuilder() == null) {
            zoneRules = Component.VTIMEZONE.equalsIgnoreCase(name) ? 0 : -1;
        }
        super.startComponent(name);
    }

    @Override
    public void startProperty(String name) {
        // a name can have a group in front of it, ex: "GROUP.CREATED"
        String baseName = name.substring(name.lastIndexOf('.') + 1).toUpperCase(Locale.ROOT);
        utcProperty = UTC_PROPERTIES.contains(baseName);
        // ical4j expands the rules of a definition at its end, before it registers the time zone
        if (zoneRules >= 0 && getComponentBuilder() != null && Property.RRULE.equals(baseName)) {
            registry.checkRules(++zoneRules);
        }
        super.startProperty(name);
    }

    @Override
    public void parameter(String name, String value) {
        // the parameter for the reader is never taken from the calendar
        if (LOCAL_VALUE.equalsIgnoreCase(name) || (utcProperty && Parameter.TZID.equalsIgnoreCase(name))) {
            return;
        }
        super.parameter(name, value);
    }

    @Override
    public void propertyValue(String value) {
        if (utcProperty && LOCAL_FORMAT.matcher(value).matches()) {
            super.parameter(LOCAL_VALUE, value);
        }
        super.propertyValue(value);
    }
}

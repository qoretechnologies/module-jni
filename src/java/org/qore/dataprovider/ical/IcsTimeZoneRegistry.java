/*  IcsTimeZoneRegistry.java Copyright 2026 Qore Technologies, s.r.o.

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

import net.fortuna.ical4j.model.TimeZone;
import net.fortuna.ical4j.model.TimeZoneRegistry;
import net.fortuna.ical4j.model.ZoneRulesBuilder;

import java.time.DateTimeException;
import java.time.LocalDateTime;
import java.time.ZonedDateTime;
import java.time.ZoneId;
import java.time.zone.ZoneOffsetTransition;
import java.time.zone.ZoneRules;
import java.util.Collections;
import java.util.HashMap;
import java.util.Map;

/**
 * The time zones that one calendar defines.
 *
 * The registry of ical4j gives each definition an id from a pool with a fixed size that all calendars of the JVM share,
 * and ignores the definition if there is none left, so that dates are read in another time zone without an error.  This
 * registry has no ids: the reader takes the rules of a definition from it.
 */
class IcsTimeZoneRegistry implements TimeZoneRegistry {
    private final Map<String, TimeZone> timeZones = new HashMap<>();
    private final Map<String, ZoneRules> rules = new HashMap<>();

    @Override
    public void register(final TimeZone timezone) {
        register(timezone, false);
    }

    /**
     * Adds a definition; the last one with an identifier is used.  Definitions are never updated from another source.
     *
     * @throws IllegalArgumentException if the definition has no usable rules
     */
    @Override
    public void register(final TimeZone timezone, boolean update) {
        String id = timezone.getID();
        ZoneRules zoneRules;
        try {
            zoneRules = new ZoneRulesBuilder().vTimeZone(timezone.getVTimeZone()).build();
        } catch (RuntimeException e) {
            throw new IllegalArgumentException(String.format("invalid definition of the time zone \"%s\": %s", id,
                e.getMessage()), e);
        }
        rules.put(id, zoneRules);
        timeZones.put(id, timezone);
    }

    @Override
    public void clear() {
        rules.clear();
        timeZones.clear();
    }

    /**
     * Returns the definition of the calendar, or null if it has none with this identifier.
     */
    @Override
    public TimeZone getTimeZone(final String id) {
        return timeZones.get(id);
    }

    /**
     * Returns an empty map, as the definitions have no zone ids.
     */
    @Override
    public Map<String, ZoneRules> getZoneRules() {
        return Collections.emptyMap();
    }

    /**
     * Not supported, as a ZoneId cannot have the rules of a calendar.
     *
     * @throws DateTimeException always
     */
    @Override
    public ZoneId getZoneId(String tzId) {
        throw new DateTimeException(String.format("the time zone \"%s\" has no zone id", tzId));
    }

    @Override
    public String getTzId(String zoneId) {
        return null;
    }

    /**
     * Returns the time in the time zone with the given identifier, or null if the calendar does not define it.
     *
     * As ZonedDateTime does, a time that does not exist is moved forward by the length of the gap, and the first of two
     * times is used for a time that exists twice.
     */
    ZonedDateTime getZonedDateTime(LocalDateTime local, String id) {
        ZoneRules zoneRules = rules.get(id);
        if (zoneRules == null) {
            return null;
        }
        ZoneOffsetTransition transition = zoneRules.getTransition(local);
        if (transition != null && transition.isGap()) {
            return local.plus(transition.getDuration()).atZone(transition.getOffsetAfter());
        }
        return local.atZone(zoneRules.getOffset(local));
    }
}

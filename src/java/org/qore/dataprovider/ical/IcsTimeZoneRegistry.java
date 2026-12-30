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

import net.fortuna.ical4j.model.Property;
import net.fortuna.ical4j.model.Recur;
import net.fortuna.ical4j.model.TimeZone;
import net.fortuna.ical4j.model.TimeZoneRegistry;
import net.fortuna.ical4j.model.ZoneRulesBuilder;
import net.fortuna.ical4j.model.component.Observance;
import net.fortuna.ical4j.model.component.VTimeZone;
import net.fortuna.ical4j.model.property.DtStart;
import net.fortuna.ical4j.model.property.RDate;
import net.fortuna.ical4j.model.property.RRule;
import net.fortuna.ical4j.model.property.TzOffsetFrom;

import java.time.DateTimeException;
import java.time.Instant;
import java.time.LocalDate;
import java.time.LocalDateTime;
import java.time.OffsetDateTime;
import java.time.ZonedDateTime;
import java.time.ZoneId;
import java.time.ZoneOffset;
import java.time.temporal.ChronoField;
import java.time.temporal.ChronoUnit;
import java.time.temporal.Temporal;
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
    /**
     * The most dates that the rules of the time zones of a calendar can give together; all time zones of Java have about
     * 30 000 changes of the offset.
     */
    static final int MAX_DATES = 500000;

    // ical4j keeps dates until 10 years from now
    private static final int KEPT_YEARS = 10;

    // ical4j leaves out the other parts of a definition after so many dates (ZoneRulesBuilder.MAX_TRANSITION_ONSETS)
    private static final int MAX_TRANSITIONS = 10 * Observance.MAX_RECURRENCE_ONSETS;

    private int dates = 0;
    private final Map<String, TimeZone> timeZones = new HashMap<>();
    private final Map<String, ZoneRules> rules = new HashMap<>();

    @Override
    public void register(final TimeZone timezone) {
        register(timezone, false);
    }

    /**
     * Adds a definition; the last one with an identifier is used.  Definitions are never updated from another source.
     *
     * @throws IllegalArgumentException if the definition has no usable rules, if ical4j would leave out dates of its
     * rules, or if the time zones of the calendar have too many dates
     */
    @Override
    public void register(final TimeZone timezone, boolean update) {
        String id = timezone.getID();
        ZoneRules zoneRules;
        long count;
        try {
            checkComplete(timezone.getVTimeZone());
            zoneRules = new ZoneRulesBuilder().vTimeZone(timezone.getVTimeZone()).build();
            count = Math.max(zoneRules.getTransitions().size(), getKeptDates(timezone.getVTimeZone()));
        } catch (RuntimeException e) {
            throw new IllegalArgumentException(String.format("invalid definition of the time zone \"%s\": %s", id,
                e.getMessage()), e);
        }
        if (count > MAX_DATES - dates) {
            throw new IllegalArgumentException(String.format("the definition of the time zone \"%s\" is refused: %s", id,
                getLimitError()));
        }
        dates += (int)count;
        rules.put(id, zoneRules);
        timeZones.put(id, timezone);
    }

    /**
     * Called for each rule of a definition while it is read, before any of them is expanded.
     *
     * @param count the number of rules read so far
     *
     * @throws IllegalArgumentException if the rules can give too many dates with those of the other time zones
     */
    void checkRules(int count) {
        if ((long)count * Observance.MAX_RECURRENCE_ONSETS > MAX_DATES - dates) {
            throw new IllegalArgumentException("a definition of a time zone is refused: " + getLimitError());
        }
    }

    private static String getLimitError() {
        return String.format("the rules of the time zones of the calendar can give more than %d dates", MAX_DATES);
    }

    /**
     * Returns the number of dates that ical4j keeps in the definition for its rules; they are not all changes of the
     * offset, as a rule can have no effect, or dates in the future.
     */
    private static long getKeptDates(VTimeZone definition) {
        OffsetDateTime now = OffsetDateTime.now();
        long count = 0;
        for (Observance observance : definition.getObservances()) {
            ZoneOffset offset = observance.<TzOffsetFrom>getRequiredProperty(Property.TZOFFSETFROM).getOffset();
            OffsetDateTime start = getStart(observance, offset);
            count += observance.getRecurrenceOnsets(start, now.plusYears(KEPT_YEARS)).size();
        }
        return count;
    }

    /**
     * Checks that ical4j uses all dates of the rules of the definition.
     *
     * It leaves out rules and dates above its limits and only writes a line to its log, so that times would be read
     * with a wrong offset without an error.  The time zones that programs write are far below these limits.
     *
     * @throws IllegalArgumentException if a limit is reached
     */
    private static void checkComplete(VTimeZone definition) {
        long total = 0;
        for (Observance observance : definition.getObservances()) {
            // the check of ZoneRulesBuilder before each part
            if (total >= MAX_TRANSITIONS) {
                throw new IllegalArgumentException(String.format("the parts of the definition give %d dates or more",
                    MAX_TRANSITIONS));
            }
            ZoneOffset offset = observance.<TzOffsetFrom>getRequiredProperty(Property.TZOFFSETFROM).getOffset();
            OffsetDateTime start = getStart(observance, offset);
            // ZoneRulesBuilder uses the dates up to now, or the first five years of rules that start in the future ...
            OffsetDateTime now = LocalDateTime.now().atOffset(offset);
            OffsetDateTime used = now.isBefore(start) ? start.plusYears(5) : now;
            // ... and looks for the part that is valid now with those of the next years, with the same limits
            OffsetDateTime end = now.plusYears(KEPT_YEARS);
            if (end.isBefore(used)) {
                end = used;
            }
            long work = 0;
            for (RRule<?> rule : observance.<RRule<?>>getProperties(Property.RRULE)) {
                Recur<?> recur = rule.getRecur();
                long candidates = Math.max(1, recur.getMaxCandidatesPerPeriod());
                // divided and not multiplied, as the product can be too large for a long
                if (candidates > Observance.MAX_RECURRENCE_ONSETS
                    || getPeriods(recur, start, end) > (Observance.MAX_RECURRENCE_EXPANSION - work) / candidates) {
                    throw new IllegalArgumentException(String.format("the rule \"%s\" from %s on needs too many steps",
                        recur, start.toLocalDate()));
                }
                work += getPeriods(recur, start, end) * candidates;
            }
            int count = observance.getRecurrenceOnsets(start, end).size();
            if (count >= Observance.MAX_RECURRENCE_ONSETS) {
                throw new IllegalArgumentException(String.format("the rules from %s on give %d dates or more",
                    start.toLocalDate(), Observance.MAX_RECURRENCE_ONSETS));
            }
            total += observance.getRecurrenceOnsets(start, used).size() + 1;
            for (RDate<?> rdate : observance.<RDate<?>>getProperties(Property.RDATE)) {
                total += rdate.getPeriods().isPresent() ? rdate.getPeriods().get().size() : rdate.getDates().size();
            }
        }
    }

    /**
     * Returns the number of periods of the rule between the two times as ical4j estimates it.
     */
    private static long getPeriods(Recur<?> recur, OffsetDateTime start, OffsetDateTime end) {
        ChronoUnit unit;
        switch (recur.getFrequency()) {
            case SECONDLY: unit = ChronoUnit.SECONDS; break;
            case MINUTELY: unit = ChronoUnit.MINUTES; break;
            case HOURLY: unit = ChronoUnit.HOURS; break;
            case DAILY: unit = ChronoUnit.DAYS; break;
            case WEEKLY: unit = ChronoUnit.WEEKS; break;
            case MONTHLY: unit = ChronoUnit.MONTHS; break;
            default: unit = ChronoUnit.YEARS; break;
        }
        return unit.between(start, end) / Math.max(1, recur.getInterval()) + 2;
    }

    private static OffsetDateTime getStart(Observance observance, ZoneOffset offset) {
        Temporal date = observance.<DtStart<Temporal>>getProperty(Property.DTSTART).map(DtStart::getDate).orElse(null);
        if (date == null) {
            // as ical4j does
            return Instant.EPOCH.atOffset(offset);
        }
        LocalDateTime local = date.isSupported(ChronoField.HOUR_OF_DAY) ? LocalDateTime.from(date)
            : LocalDate.from(date).atStartOfDay();
        return local.atOffset(offset);
    }

    @Override
    public void clear() {
        dates = 0;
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

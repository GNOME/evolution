/*
 * SPDX-FileCopyrightText: (C) 2026 Red Hat (www.redhat.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "evolution-config.h"

#include <glib/gi18n-lib.h>

#include "e-util/e-util.h"

#include "e-month-view-common.h"

/**
 * e_month_view_ical_day_of_week_to_gdate_weekday:
 * @ical_day_of_week: an #ICalTime day-of-week value, as returned
 *    by i_cal_time_day_of_week() (1 = Sunday .. 7 = Saturday)
 *
 * Converts an #ICalTime day-of-week value into a #GDateWeekday.
 *
 * Returns: the corresponding #GDateWeekday, or %G_DATE_BAD_WEEKDAY
 *
 * Since: 3.64
 **/
GDateWeekday
e_month_view_ical_day_of_week_to_gdate_weekday (guint ical_day_of_week)
{
	switch (ical_day_of_week) {
		case 1: return G_DATE_SUNDAY;
		case 2: return G_DATE_MONDAY;
		case 3: return G_DATE_TUESDAY;
		case 4: return G_DATE_WEDNESDAY;
		case 5: return G_DATE_THURSDAY;
		case 6: return G_DATE_FRIDAY;
		case 7: return G_DATE_SATURDAY;
	}

	return G_DATE_BAD_WEEKDAY;
}

/**
 * e_month_view_compute_day_background:
 * @is_selected: whether the day is part of the current time selection
 * @is_today: whether the day is today
 * @is_working_day: whether the day is a working day
 * @is_even_month: whether the month of the day is an even month
 * @theme_colors: an #ECalendarViewThemeColors to pick the color from
 * @out_color: (out): return location for the resulting color
 *
 * Picks the background color to use for a month view day, following
 * the same priority as #EWeekViewDayCell: selected, then today, then
 * non-working day, then even/odd month.
 *
 * Since: 3.64
 **/
void
e_month_view_compute_day_background (gboolean is_selected,
				     gboolean is_today,
				     gboolean is_working_day,
				     gboolean is_even_month,
				     const ECalendarViewThemeColors *theme_colors,
				     GdkRGBA *out_color)
{
	g_return_if_fail (theme_colors != NULL);
	g_return_if_fail (out_color != NULL);

	if (is_selected)
		*out_color = theme_colors->selected;
	else if (is_today)
		*out_color = theme_colors->today;
	else if (!is_working_day) {
		*out_color = theme_colors->background;
		out_color->red = CLAMP (out_color->red - 0.04, 0.0, 1.0);
		out_color->green = CLAMP (out_color->green - 0.04, 0.0, 1.0);
		out_color->blue = CLAMP (out_color->blue - 0.04, 0.0, 1.0);
	} else if (is_even_month) {
		*out_color = theme_colors->background;
	} else {
		*out_color = theme_colors->base;
	}
}

/**
 * e_month_view_format_day_label:
 * @day_start: start time of the day to format
 * @zone: an #ICalTimezone to use for the calculation
 * @force_show_month: whether to show the month name even
 *    when @day_start is not the first day of a month
 * @use_full_month_name: whether to use the full month name instead
 *    of the abbreviated one, when the month name is shown at all
 * @buffer: (out caller-allocates): buffer to write the result into
 * @buffer_size: size of @buffer
 *
 * Formats the day number shown in a month view day header, switching
 * to also show the month name on the first day of a month, or when
 * @force_show_month is %TRUE.
 *
 * Since: 3.64
 **/
void
e_month_view_format_day_label (time_t day_start,
			       ICalTimezone *zone,
			       gboolean force_show_month,
			       gboolean use_full_month_name,
			       gchar *buffer,
			       gsize buffer_size)
{
	ICalTime *tt;
	struct tm tm;

	g_return_if_fail (buffer != NULL);

	tt = i_cal_time_new_from_timet_with_zone (day_start, FALSE, zone);
	tm = e_cal_util_icaltime_to_tm (tt);

	if (i_cal_time_get_day (tt) == 1 || force_show_month) {
		if (use_full_month_name) {
			/* Translators: strftime format for a month view day header shown on the
			 * first day of a month: %d is the day number, %B the full month name. */
			e_utf8_strftime (buffer, buffer_size, _("%d %B"), &tm);
		} else {
			/* Translators: strftime format for a month view day header shown on the
			 * first day of a month: %d is the day number, %b the abbreviated month name. */
			e_utf8_strftime (buffer, buffer_size, _("%d %b"), &tm);
		}
	} else {
		e_utf8_strftime (buffer, buffer_size, "%d", &tm);
	}

	g_clear_object (&tt);
}

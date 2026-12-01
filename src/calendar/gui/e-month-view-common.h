/*
 * SPDX-FileCopyrightText: (C) 2026 Red Hat (www.redhat.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef E_MONTH_VIEW_COMMON_H
#define E_MONTH_VIEW_COMMON_H

#include <gtk/gtk.h>
#include <libecal/libecal.h>

#include "e-calendar-view.h"

G_BEGIN_DECLS

GDateWeekday	e_month_view_ical_day_of_week_to_gdate_weekday
							(guint ical_day_of_week);
void		e_month_view_compute_day_background
							(gboolean is_selected,
							 gboolean is_today,
							 gboolean is_working_day,
							 gboolean is_even_month,
							 const ECalendarViewThemeColors *theme_colors,
							 GdkRGBA *out_color);
void		e_month_view_format_day_label		(time_t day_start,
							 ICalTimezone *zone,
							 gboolean force_show_month,
							 gboolean use_full_month_name,
							 gchar *buffer,
							 gsize buffer_size);

G_END_DECLS

#endif /* E_MONTH_VIEW_COMMON_H */

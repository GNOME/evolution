/*
 * SPDX-FileCopyrightText: (C) 2026 Red Hat (www.redhat.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef E_DAY_VIEW_H
#define E_DAY_VIEW_H

#include <calendar/gui/e-calendar-view.h>

G_BEGIN_DECLS

#define E_TYPE_DAY_VIEW e_day_view_get_type ()

G_DECLARE_FINAL_TYPE (EDayView, e_day_view, E, DAY_VIEW, ECalendarView)

void		e_day_view_util_format_time	(ICalTime *itt,
						 gchar *buffer,
						 gint buffer_size);
void		e_day_view_util_format_weekday_date
						(ICalTime *itt,
						 gboolean abbreviated,
						 gchar *buffer,
						 gint buffer_size);
ECalendarView *	e_day_view_new		(ECalModel *model);
gint		e_day_view_get_days_shown	(EDayView *self);
void		e_day_view_set_days_shown	(EDayView *self,
						 gint days_shown);
void		e_day_view_set_visible_start	(EDayView *self,
						 time_t start_time);
gboolean	e_day_view_get_show_marcus_bains_line
						(EDayView *self);
void		e_day_view_set_show_marcus_bains_line
						(EDayView *self,
						 gboolean show_line);
const gchar *	e_day_view_get_marcus_bains_color_dayview
						(EDayView *self);
void		e_day_view_set_marcus_bains_color_dayview
						(EDayView *self,
						 const gchar *color);
const gchar *	e_day_view_get_marcus_bains_color_timebar
						(EDayView *self);
void		e_day_view_set_marcus_bains_color_timebar
						(EDayView *self,
						 const gchar *color);
gboolean	e_day_view_get_show_week_numbers
						(EDayView *self);
void		e_day_view_set_show_week_numbers
						(EDayView *self,
						 gboolean show_week_numbers);
gboolean	e_day_view_get_skip_non_working_days
						(EDayView *self);
void		e_day_view_set_skip_non_working_days
						(EDayView *self,
						 gboolean skip_non_working_days);

G_END_DECLS

#endif /* E_DAY_VIEW_H */

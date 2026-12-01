/*
 * SPDX-FileCopyrightText: (C) 2026 Red Hat (www.redhat.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef E_WEEK_VIEW_DAY_CELL_H
#define E_WEEK_VIEW_DAY_CELL_H

#include <gtk/gtk.h>
#include <libecal/libecal.h>
#include <libedataserver/libedataserver.h>

#include <calendar/gui/e-calendar-view.h>
#include <calendar/gui/e-cal-component-widget.h>

G_BEGIN_DECLS

#define E_TYPE_WEEK_VIEW_DAY_CELL e_week_view_day_cell_get_type ()

G_DECLARE_FINAL_TYPE (EWeekViewDayCell, e_week_view_day_cell, E, WEEK_VIEW_DAY_CELL, GtkFixed)

typedef enum {
	E_WEEK_VIEW_DAY_CELL_HEADER_FULL,
	E_WEEK_VIEW_DAY_CELL_HEADER_ABBREVIATED,
	E_WEEK_VIEW_DAY_CELL_HEADER_SHORT
} EWeekViewDayCellHeaderFormat;

#define E_WEEK_VIEW_DAY_CELL_HEADER_MARGIN 4

EWeekViewDayCell *
		e_week_view_day_cell_new		(ESourceRegistry *registry);
void		e_week_view_day_cell_set_day		(EWeekViewDayCell *self,
							 time_t day_start,
							 time_t day_end,
							 ICalTimezone *zone);
time_t		e_week_view_day_cell_get_day_start	(EWeekViewDayCell *self);
void		e_week_view_day_cell_set_header_format	(EWeekViewDayCell *self,
							 EWeekViewDayCellHeaderFormat format);
void		e_week_view_day_cell_add_component	(EWeekViewDayCell *self,
							 ECalClient *client,
							 ECalComponent *comp,
							 time_t start,
							 gboolean is_whole_day);
void		e_week_view_day_cell_remove_component	(EWeekViewDayCell *self,
							 ECalClient *client,
							 const gchar *uid,
							 const gchar *rid);
void		e_week_view_day_cell_remove_all_components
							(EWeekViewDayCell *self);
void		e_week_view_day_cell_set_dnd_preview	(EWeekViewDayCell *self,
							 ECalClient *client,
							 ECalComponent *comp,
							 gboolean show_time);
void		e_week_view_day_cell_stop_dnd_preview	(EWeekViewDayCell *self);
void		e_week_view_day_cell_set_component_hidden
							(EWeekViewDayCell *self,
							 ECalComponentWidget *widget,
							 gboolean hidden);
void		e_week_view_day_cell_set_is_today	(EWeekViewDayCell *self,
							 gboolean is_today);
void		e_week_view_day_cell_set_is_working_day
							(EWeekViewDayCell *self,
							 gboolean is_working_day);
void		e_week_view_day_cell_set_theme_colors	(EWeekViewDayCell *self,
							 const ECalendarViewThemeColors *colors);
ICalTimezone *	e_week_view_day_cell_get_timezone	(EWeekViewDayCell *self);
guint		e_week_view_day_cell_get_n_components	(EWeekViewDayCell *self);
gboolean	e_week_view_day_cell_get_time_selected	(EWeekViewDayCell *self);
guint		e_week_view_day_cell_get_hidden_count	(EWeekViewDayCell *self);
gboolean	e_week_view_day_cell_is_overflow_button_focused
							(EWeekViewDayCell *self);
void		e_week_view_day_cell_pin_component	(EWeekViewDayCell *self,
							 ECalClient *client,
							 const gchar *uid,
							 const gchar *rid);
ECalComponentWidget *
		e_week_view_day_cell_find_component_widget
								(EWeekViewDayCell *self,
								 ECalClient *client,
								 const gchar *uid,
								 const gchar *rid);
ECalComponentWidget *
		e_week_view_day_cell_find_component_widget_at
								(EWeekViewDayCell *self,
								 gint xx,
								 gint yy);
void		e_week_view_day_cell_set_time_selected	(EWeekViewDayCell *self,
							 gboolean selected);
void		e_week_view_day_cell_update_selection_states
							(EWeekViewDayCell *self,
							 GHashTable *selected_events);
GHashTable *	e_week_view_day_cell_dup_overflow_selected_events
							(EWeekViewDayCell *self);
							/* ECalendarViewSelectionData * -> NULL, transfer full */

G_END_DECLS

#endif /* E_WEEK_VIEW_DAY_CELL_H */

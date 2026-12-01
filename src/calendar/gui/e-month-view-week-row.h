/*
 * SPDX-FileCopyrightText: (C) 2026 Red Hat (www.redhat.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef E_MONTH_VIEW_WEEK_ROW_H
#define E_MONTH_VIEW_WEEK_ROW_H

#include <gtk/gtk.h>
#include <libecal/libecal.h>
#include <libedataserver/libedataserver.h>

#include "e-cal-model.h"
#include "e-cal-component-widget.h"
#include "e-calendar-view.h"

G_BEGIN_DECLS

#define E_TYPE_MONTH_VIEW_WEEK_ROW e_month_view_week_row_get_type ()

G_DECLARE_FINAL_TYPE (EMonthViewWeekRow, e_month_view_week_row, E, MONTH_VIEW_WEEK_ROW, GtkFixed)

EMonthViewWeekRow *
		e_month_view_week_row_new		(ESourceRegistry *registry);
void		e_month_view_week_row_set_days		(EMonthViewWeekRow *self,
							 time_t week_start,
							 ICalTimezone *zone,
							 gboolean compress_weekend,
							 ECalModel *model);
void		e_month_view_week_row_set_month_name_format
							(EMonthViewWeekRow *self,
							 ICalTimezone *zone,
							 gboolean use_full_month_name);
time_t		e_month_view_week_row_get_day_start	(EMonthViewWeekRow *self,
							 guint day_index);
time_t		e_month_view_week_row_get_day_end	(EMonthViewWeekRow *self,
							 guint day_index);
gint		e_month_view_week_row_get_grid_col	(EMonthViewWeekRow *self,
							 guint day_index);
gint		e_month_view_week_row_get_compressed_pair_first
							(EMonthViewWeekRow *self);
void		e_month_view_week_row_set_repack_frozen(EMonthViewWeekRow *self,
							 gboolean frozen);
void		e_month_view_week_row_update_colors	(EMonthViewWeekRow *self,
							 const ECalendarViewThemeColors *theme_colors);
ECalComponentBagItem *
		e_month_view_week_row_new_bag_item	(EMonthViewWeekRow *self,
							 ECalClient *client,
							 ECalComponent *comp,
							 ICalTimezone *zone);
void		e_month_view_week_row_route_item	(EMonthViewWeekRow *self,
							 const ECalComponentBagItem *item);
void		e_month_view_week_row_remove_component	(EMonthViewWeekRow *self,
							 ECalClient *client,
							 const gchar *uid,
							 const gchar *rid);
void		e_month_view_week_row_pin_component	(EMonthViewWeekRow *self,
							 ECalClient *client,
							 const gchar *uid);
gboolean	e_month_view_week_row_is_editing	(EMonthViewWeekRow *self);
gboolean	e_month_view_week_row_is_overflow_button_focused
							(EMonthViewWeekRow *self);
void		e_month_view_week_row_set_time_selected
							(EMonthViewWeekRow *self,
							 gboolean selected_days[7]);
gboolean	e_month_view_week_row_get_day_info	(EMonthViewWeekRow *self,
							 guint day_index,
							 time_t *out_day_start,
							 ICalTimezone **out_zone,
							 gboolean *out_selected);
void		e_month_view_week_row_update_selection_states
							(EMonthViewWeekRow *self,
							 GHashTable *selected_events);
ECalComponentWidget *
		e_month_view_week_row_find_component_widget
							(EMonthViewWeekRow *self,
							 ECalClient *client,
							 const gchar *uid);
ECalComponentWidget *
		e_month_view_week_row_find_component_widget_at
							(EMonthViewWeekRow *self,
							 gint xx,
							 gint yy,
							 gint *out_day_index);
gint		e_month_view_week_row_day_index_at_point
							(EMonthViewWeekRow *self,
							 gint xx,
							 gint yy);
void		e_month_view_week_row_set_dnd_preview	(EMonthViewWeekRow *self,
							 gint day_index,
							 ECalClient *client,
							 ECalComponent *comp,
							 gboolean show_time);
void		e_month_view_week_row_stop_dnd_preview	(EMonthViewWeekRow *self);
void		e_month_view_week_row_set_component_hidden
							(EMonthViewWeekRow *self,
							 ECalComponentWidget *widget,
							 gboolean hidden);
GHashTable *	e_month_view_week_row_dup_overflow_selected_events
							(EMonthViewWeekRow *self);

G_END_DECLS

#endif /* E_MONTH_VIEW_WEEK_ROW_H */

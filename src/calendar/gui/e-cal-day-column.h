/*
 * SPDX-FileCopyrightText: (C) 2025 Red Hat (www.redhat.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef E_CAL_DAY_COLUMN_H
#define E_CAL_DAY_COLUMN_H

#include <gtk/gtk.h>
#include <libecal/libecal.h>
#include <e-util/e-util.h>
#include <calendar/gui/e-cal-range-model.h>
#include <calendar/gui/e-cal-time-column.h>

G_BEGIN_DECLS

#define E_TYPE_CAL_DAY_COLUMN e_cal_day_column_get_type ()

G_DECLARE_FINAL_TYPE (ECalDayColumn, e_cal_day_column, E, CAL_DAY_COLUMN, GtkFixed)

ECalDayColumn *	e_cal_day_column_new		(EClientCache *client_cache,
						 EAlertSink *alert_sink,
						 ECalTimeColumn *time_column,
						 ECalRangeModelSourceFilterFunc source_filter_func,
						 gpointer source_filter_user_data);
ECalDayColumn *	e_cal_day_column_new_for_model	(ESourceRegistry *registry,
						 ECalTimeColumn *time_column);
ECalTimeColumn *
		e_cal_day_column_get_time_column
						(ECalDayColumn *self);
void		e_cal_day_column_add_component	(ECalDayColumn *self,
						 ECalClient *client,
						 ECalComponent *comp);
void		e_cal_day_column_remove_component
						(ECalDayColumn *self,
						 ECalClient *client,
						 const gchar *uid,
						 const gchar *rid);
void		e_cal_day_column_set_timezone	(ECalDayColumn *self,
						 ICalTimezone *zone);
ICalTimezone *	e_cal_day_column_get_timezone	(ECalDayColumn *self);
void		e_cal_day_column_set_range	(ECalDayColumn *self,
						 time_t start,
						 time_t end);
void		e_cal_day_column_get_range	(ECalDayColumn *self,
						 time_t *out_start,
						 time_t *out_end);
void		e_cal_day_column_layout_for_width
						(ECalDayColumn *self,
						 guint min_width);
void		e_cal_day_column_highlight_time	(ECalDayColumn *self,
						 ECalClient *client,
						 const gchar *uid,
						 guint hour_start,
						 guint minute_start,
						 guint hour_end,
						 guint minute_end,
						 const GdkRGBA *bg_rgba_freetime,
						 const GdkRGBA *bg_rgba_clash);
ECalRangeModel *
		e_cal_day_column_get_range_model
						(ECalDayColumn *self);
GPtrArray *	e_cal_day_column_get_ordered_items
							(ECalDayColumn *self);
GtkWidget *	e_cal_day_column_get_item_widget
							(ECalComponentBagItem *item);
void		e_cal_day_column_update_selection_states
							(ECalDayColumn *self,
							 GHashTable *selected_events);
gboolean	e_cal_day_column_get_is_editing	(ECalDayColumn *self);
gboolean	e_cal_day_column_get_editable	(ECalDayColumn *self);
void		e_cal_day_column_set_editable	(ECalDayColumn *self,
						 gboolean editable);
gboolean	e_cal_day_column_get_show_icons	(ECalDayColumn *self);
void		e_cal_day_column_set_show_icons	(ECalDayColumn *self,
						 gboolean show_icons);
gboolean	e_cal_day_column_get_with_transparency
							(ECalDayColumn *self);
void		e_cal_day_column_set_with_transparency
							(ECalDayColumn *self,
							 gboolean with_transparency);
gboolean	e_cal_day_column_get_selection	(ECalDayColumn *self,
						 guint *out_start_minute,
						 guint *out_end_minute);
guint		e_cal_day_column_get_anchor_minute
						(ECalDayColumn *self);
void		e_cal_day_column_set_selection	(ECalDayColumn *self,
						 gboolean has_selection,
						 guint start_minute,
						 guint end_minute);
gboolean	e_cal_day_column_get_show_marcus_bains_line
							(ECalDayColumn *self);
void		e_cal_day_column_set_show_marcus_bains_line
							(ECalDayColumn *self,
							 gboolean show_line);
void		e_cal_day_column_set_marcus_bains_day_view_color
							(ECalDayColumn *self,
							 const gchar *color);
void		e_cal_day_column_set_work_day_info
							(ECalDayColumn *self,
							 gboolean is_working_day,
							 guint start_minutes,
							 guint end_minutes,
							 gboolean is_today);
void		e_cal_day_column_set_work_day_colors
							(ECalDayColumn *self,
							 const GdkRGBA *working_rgba,
							 const GdkRGBA *non_working_rgba,
							 const GdkRGBA *today_rgba);
gboolean	e_cal_day_column_get_min_column_width_enforced
							(ECalDayColumn *self);
void		e_cal_day_column_set_min_column_width_enforced
							(ECalDayColumn *self,
							 gboolean enforced);
guint		e_cal_day_column_get_min_column_width
							(ECalDayColumn *self);
void		e_cal_day_column_set_min_column_width
							(ECalDayColumn *self,
							 guint min_column_width);
void		e_cal_day_column_set_layout_frozen
							(ECalDayColumn *self,
							 gboolean frozen);

G_END_DECLS

#endif /* E_CAL_DAY_COLUMN_H */

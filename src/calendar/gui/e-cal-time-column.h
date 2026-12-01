/*
 * SPDX-FileCopyrightText: (C) 2026 Red Hat (www.redhat.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef E_CAL_TIME_COLUMN_H
#define E_CAL_TIME_COLUMN_H

#include <gtk/gtk.h>
#include <libecal/libecal.h>

G_BEGIN_DECLS

#define E_TYPE_CAL_TIME_COLUMN e_cal_time_column_get_type ()

G_DECLARE_FINAL_TYPE (ECalTimeColumn, e_cal_time_column, E, CAL_TIME_COLUMN, GtkWidget)

ECalTimeColumn *
		e_cal_time_column_new		(void);
void		e_cal_time_column_set_time_division_minutes
						(ECalTimeColumn *self,
						 guint minutes);
guint		e_cal_time_column_get_time_division_minutes
						(ECalTimeColumn *self);
void		e_cal_time_column_set_timezone	(ECalTimeColumn *self,
						 ICalTimezone *zone);
ICalTimezone *	e_cal_time_column_get_timezone	(ECalTimeColumn *self);
void		e_cal_time_column_set_use_24hour_format
						(ECalTimeColumn *self,
						 gboolean value);
gboolean	e_cal_time_column_get_use_24hour_format
						(ECalTimeColumn *self);
void		e_cal_time_column_set_reference_time
						(ECalTimeColumn *self,
						 gint64 reference_time);
gint64		e_cal_time_column_get_reference_time
						(ECalTimeColumn *self);
void		e_cal_time_column_set_show_marcus_bains_line
						(ECalTimeColumn *self,
						 gboolean show_line);
gboolean	e_cal_time_column_get_show_marcus_bains_line
						(ECalTimeColumn *self);
void		e_cal_time_column_set_marcus_bains_time_bar_color
						(ECalTimeColumn *self,
						 const gchar *color);
const gchar *	e_cal_time_column_get_marcus_bains_time_bar_color
						(ECalTimeColumn *self);
const gchar *	e_cal_time_column_get_zone_name	(ECalTimeColumn *self);
const gchar *	e_cal_time_column_get_zone_full_name
						(ECalTimeColumn *self);
const gchar *	e_cal_time_column_get_second_zone_name
						(ECalTimeColumn *self);
const gchar *	e_cal_time_column_get_second_zone_full_name
						(ECalTimeColumn *self);
gint		e_cal_time_column_get_row_height
						(ECalTimeColumn *self);
gint		e_cal_time_column_get_n_rows	(ECalTimeColumn *self);
gint		e_cal_time_column_get_time_width
						(ECalTimeColumn *self);
gint		e_cal_time_column_time_to_y	(ECalTimeColumn *self,
						 guint hour,
						 guint minute);
gboolean	e_cal_time_column_y_to_time	(ECalTimeColumn *self,
						 gint yy,
						 guint *out_hour,
						 guint *out_minute);
void		e_cal_time_column_show_popup_menu
						(ECalTimeColumn *self,
						 GdkEvent *event);

G_END_DECLS

#endif /* E_CAL_TIME_COLUMN_H */

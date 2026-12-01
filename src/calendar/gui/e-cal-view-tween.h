/*
 * SPDX-FileCopyrightText: (C) 2026 Red Hat (www.redhat.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef E_CAL_VIEW_TWEEN_H
#define E_CAL_VIEW_TWEEN_H

#include <gtk/gtk.h>

G_BEGIN_DECLS

typedef void	(*ECalViewTweenStepFunc)	(gdouble value,
						 gpointer user_data);
typedef void	(*ECalViewTweenDoneFunc)	(gpointer user_data);

gboolean	e_cal_view_tween_animations_enabled
						(GtkWidget *widget);
void		e_cal_view_tween_start		(GtkWidget *widget,
						 gdouble from_value,
						 gdouble to_value,
						 guint duration_ms,
						 ECalViewTweenStepFunc step_func,
						 ECalViewTweenDoneFunc done_func,
						 gpointer user_data);
gboolean	e_cal_view_tween_is_running	(GtkWidget *widget);
void		e_cal_view_tween_cancel		(GtkWidget *widget);

G_END_DECLS

#endif /* E_CAL_VIEW_TWEEN_H */

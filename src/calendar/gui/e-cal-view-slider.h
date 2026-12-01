/*
 * SPDX-FileCopyrightText: (C) 2026 Red Hat (www.redhat.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef E_CAL_VIEW_SLIDER_H
#define E_CAL_VIEW_SLIDER_H

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define E_TYPE_CAL_VIEW_SLIDER e_cal_view_slider_get_type ()

G_DECLARE_FINAL_TYPE (ECalViewSlider, e_cal_view_slider, E, CAL_VIEW_SLIDER, GtkBin)

GtkWidget *	e_cal_view_slider_new		(GtkOrientation orientation);
gboolean	e_cal_view_slider_prepare	(ECalViewSlider *self);
void		e_cal_view_slider_run		(ECalViewSlider *self,
						 gint direction,
						 gdouble fraction);
void		e_cal_view_slider_cancel	(ECalViewSlider *self);

G_END_DECLS

#endif /* E_CAL_VIEW_SLIDER_H */

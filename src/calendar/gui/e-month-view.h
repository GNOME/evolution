/*
 * SPDX-FileCopyrightText: (C) 2026 Red Hat (www.redhat.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef E_MONTH_VIEW_H
#define E_MONTH_VIEW_H

#include <gtk/gtk.h>
#include <libecal/libecal.h>

#include "e-cal-model.h"
#include "e-calendar-view.h"

G_BEGIN_DECLS

#define E_TYPE_MONTH_VIEW e_month_view_get_type ()

G_DECLARE_FINAL_TYPE (EMonthView, e_month_view, E, MONTH_VIEW, ECalendarView)

ECalendarView *	e_month_view_new		(ECalModel *model);
void		e_month_view_set_visible_start
						(EMonthView *self,
						 time_t start_time);
void		e_month_view_set_visible_grid_start
						(EMonthView *self,
						 time_t grid_start_time);
void		e_month_view_set_weeks_shown	(EMonthView *self,
						 gint weeks_shown);
gint		e_month_view_get_weeks_shown	(EMonthView *self);

G_END_DECLS

#endif /* E_MONTH_VIEW_H */

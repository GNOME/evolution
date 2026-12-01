/*
 * SPDX-FileCopyrightText: (C) 2026 Red Hat (www.redhat.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef E_WEEK_VIEW_H
#define E_WEEK_VIEW_H

#include <calendar/gui/e-calendar-view.h>

G_BEGIN_DECLS

#define E_TYPE_WEEK_VIEW e_week_view_get_type ()

G_DECLARE_FINAL_TYPE (EWeekView, e_week_view, E, WEEK_VIEW, ECalendarView)

ECalendarView *	e_week_view_new		(ECalModel *model);
void		e_week_view_set_visible_start
						(EWeekView *self,
						 time_t start_time);

G_END_DECLS

#endif /* E_WEEK_VIEW_H */

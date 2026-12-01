/*
 * SPDX-FileCopyrightText: (C) 1999-2008 Novell, Inc. (www.novell.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileContributor: Damon Chaplin <damon@gtk.org>
 */

#ifndef E_MEETING_TIME_SELECTOR_DISPLAY_H
#define E_MEETING_TIME_SELECTOR_DISPLAY_H

#include <gtk/gtk.h>

#include "e-meeting-time-sel.h"

G_BEGIN_DECLS

#define E_TYPE_MEETING_TIME_SELECTOR_DISPLAY \
	(e_meeting_time_selector_display_get_type ())

G_DECLARE_FINAL_TYPE (EMeetingTimeSelectorDisplay, e_meeting_time_selector_display,
	E, MEETING_TIME_SELECTOR_DISPLAY, GtkDrawingArea)

GtkWidget *	e_meeting_time_selector_display_new
						(EMeetingTimeSelector *mts);
void		e_meeting_time_selector_display_set_adjustments
						(EMeetingTimeSelectorDisplay *display,
						 GtkAdjustment *hadjustment,
						 GtkAdjustment *vadjustment);
void		e_meeting_time_selector_display_set_normal_cursor
						(EMeetingTimeSelectorDisplay *display);

G_END_DECLS

#endif /* E_MEETING_TIME_SELECTOR_DISPLAY_H */

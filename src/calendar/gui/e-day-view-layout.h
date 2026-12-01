/*
 * SPDX-FileCopyrightText: (C) 1999-2008 Novell, Inc. (www.novell.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileContributor: Damon Chaplin <damon@ximian.com>
 */

#ifndef _E_DAY_VIEW_LAYOUT_H_
#define _E_DAY_VIEW_LAYOUT_H_

#include <time.h>
#include <gtk/gtk.h>
#include <libgnomecanvas/libgnomecanvas.h>

#include "e-calendar-view.h"

G_BEGIN_DECLS

/* The maximum number of days a single EDayViewEvent array covers, ie. the
 * maximum days_shown this layout code (also used by the Day/Work-Week print
 * code) supports. */
#define E_DAY_VIEW_MAX_DAYS		10

/* This is used as a special code to signify a long event instead of the day
 * of a normal event. */
#define E_DAY_VIEW_LONG_EVENT		E_DAY_VIEW_MAX_DAYS

typedef struct _EDayViewEvent EDayViewEvent;
struct _EDayViewEvent {
	E_CALENDAR_VIEW_EVENT_FIELDS

	/* For events in the main canvas, this contains the start column.
	 * For long events in the top canvas, this is its row. */
	guint8 start_row_or_col;

	/* For events in the main canvas, this is the number of columns that
	 * it covers. For long events this is set to 1 if the event is shown.
	 * For both types of events this is set to 0 if the event is not shown,
	 * i.e. it couldn't fit into the display. Currently long events are
	 * always shown as we just increase the height of the top canvas. */
	guint8 num_columns;
};

/* I've split these functions away from EDayView so we can use them for
 * printing. */

void e_day_view_layout_long_events	(GArray	   *events,
					 gint	    days_shown,
					 time_t	   *day_starts,
					 gint	   *rows_in_top_display);

gint e_day_view_layout_day_events	(GArray	   *events,
					 gint	    rows,
					 gint	    mins_per_row,
					 guint8	   *cols_per_row,
					 gint       max_cols);

gboolean   e_day_view_find_long_event_days	(EDayViewEvent	*event,
						 gint		 days_shown,
						 time_t		*day_starts,
						 gint		*start_day,
						 gint		*end_day);

gint e_day_view_event_sort_func	(gconstpointer arg1,
				 gconstpointer arg2);

G_END_DECLS

#endif /* _E_DAY_VIEW_LAYOUT_H_ */

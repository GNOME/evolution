/*
 * SPDX-FileCopyrightText: (C) 2026 Red Hat (www.redhat.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef E_WEEK_VIEW_DAY_POPOVER_H
#define E_WEEK_VIEW_DAY_POPOVER_H

#include <gtk/gtk.h>
#include <libecal/libecal.h>
#include <libedataserver/libedataserver.h>

#include <calendar/gui/e-calendar-view.h>

G_BEGIN_DECLS

#define E_TYPE_WEEK_VIEW_DAY_POPOVER e_week_view_day_popover_get_type ()

G_DECLARE_FINAL_TYPE (EWeekViewDayPopover, e_week_view_day_popover, E, WEEK_VIEW_DAY_POPOVER, GtkPopover)

typedef struct _EWeekViewDayPopoverItem {
	ECalClient *client;
	ECalComponent *comp;
} EWeekViewDayPopoverItem;

void		e_week_view_day_popover_item_free
						(gpointer item /* EWeekViewDayPopoverItem * */);
GtkWidget *	e_week_view_day_popover_new	(GtkWidget *relative_to,
						 ESourceRegistry *registry);
void		e_week_view_day_popover_popup	(EWeekViewDayPopover *self,
						 const gchar *day_label,
						 time_t day_start,
						 GPtrArray *items /* EWeekViewDayPopoverItem *, transfer full */);
GHashTable *	e_week_view_day_popover_dup_selected_events
						(EWeekViewDayPopover *self);
						/* ECalendarViewSelectionData * -> NULL, transfer full */

G_END_DECLS

#endif /* E_WEEK_VIEW_DAY_POPOVER_H */

/*
 * SPDX-FileCopyrightText: (C) 1999-2008 Novell, Inc. (www.novell.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileContributor: Bolian Yin <bolian.yin@sun.com>
 */

#include "evolution-config.h"

#include <libgnomecanvas/libgnomecanvas.h>

#include "ea-calendar-helpers.h"
#include "ea-calendar.h"

#include "calendar/gui/ea-cal-view.h"
#include "calendar/gui/ea-cal-view-event.h"

static gboolean ea_calendar_focus_watcher (GSignalInvocationHint *ihint,
                                           guint n_param_values,
                                           const GValue *param_values,
                                           gpointer data);

static gpointer e_text_type, pixbuf_type;

void
e_calendar_a11y_init (void)
{
	/* we only add focus watcher when accessibility is enabled
	 */
	if (atk_get_root ()) {
		GtkWidget *gnome_canvas;

		/* first initialize ATK support in gnome-canvas and also gail-canvas */
		gnome_canvas = gnome_canvas_new ();
		gtk_widget_destroy (gnome_canvas);

		/* force loading some types */
		e_text_type = g_type_class_ref (E_TYPE_TEXT);
		pixbuf_type = g_type_class_ref (GNOME_TYPE_CANVAS_PIXBUF);

		/* TODO(Phase 2 item 4): the plain-GTK EDayView has no ATK support
		 * yet; hook it back up here once it does. */

		g_signal_add_emission_hook (
			g_signal_lookup ("event", E_TYPE_TEXT),
			0, ea_calendar_focus_watcher,
			NULL, (GDestroyNotify) NULL);
		g_signal_add_emission_hook (
			g_signal_lookup ("event", GNOME_TYPE_CANVAS_PIXBUF),
			0, ea_calendar_focus_watcher,
			NULL, (GDestroyNotify) NULL);
	}
}

static gboolean
ea_calendar_focus_watcher (GSignalInvocationHint *ihint,
                           guint n_param_values,
                           const GValue *param_values,
                           gpointer data)
{
	GObject *object;
	GdkEvent *event;
	AtkObject *ea_event = NULL;

	object = g_value_get_object (param_values + 0);
	event = g_value_get_boxed (param_values + 1);

	if ((E_IS_TEXT (object)) || (GNOME_IS_CANVAS_PIXBUF (object))) {
		/* "event" signal on canvas item
		 */
		GnomeCanvasItem *canvas_item;

		canvas_item = GNOME_CANVAS_ITEM (object);
		if (gdk_event_get_event_type (event) == GDK_FOCUS_CHANGE) {
			ea_event =
				ea_calendar_helpers_get_accessible_for (canvas_item);
			if (!ea_event)
				/* not canvas item we want */
				return TRUE;
			atk_object_notify_state_change (ea_event, ATK_STATE_FOCUSED, event->focus_change.in);
		}
	}
	return TRUE;
}

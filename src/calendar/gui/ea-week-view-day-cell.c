/*
 * SPDX-FileCopyrightText: (C) 2026 Red Hat (www.redhat.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "evolution-config.h"

#include <glib/gi18n-lib.h>
#include <gtk/gtk.h>

#include "e-util/e-util.h"
#include "e-day-view.h"
#include "e-week-view-day-cell.h"
#include "ea-week-view-day-cell.h"

struct _EaWeekViewDayCell {
	GtkContainerAccessible parent;
};

G_DEFINE_TYPE (EaWeekViewDayCell, ea_week_view_day_cell, GTK_TYPE_CONTAINER_ACCESSIBLE)

static EWeekViewDayCell *
ea_week_view_day_cell_get_widget (AtkObject *accessible)
{
	GtkWidget *widget = gtk_accessible_get_widget (GTK_ACCESSIBLE (accessible));

	if (!widget)
		return NULL;

	return E_WEEK_VIEW_DAY_CELL (widget);
}

static void
ea_week_view_day_cell_initialize (AtkObject *accessible,
				  gpointer data)
{
	ATK_OBJECT_CLASS (ea_week_view_day_cell_parent_class)->initialize (accessible, data);

	accessible->role = ATK_ROLE_TABLE_CELL;
}

static const gchar *
ea_week_view_day_cell_get_name (AtkObject *accessible)
{
	EWeekViewDayCell *cell = ea_week_view_day_cell_get_widget (accessible);
	ICalTimezone *zone;
	ICalTime *itt;
	gchar buffer[128];
	gchar *name;
	guint n_components;

	if (!cell)
		return ATK_OBJECT_CLASS (ea_week_view_day_cell_parent_class)->get_name (accessible);

	zone = e_week_view_day_cell_get_timezone (cell);
	if (!zone)
		return ATK_OBJECT_CLASS (ea_week_view_day_cell_parent_class)->get_name (accessible);

	itt = i_cal_time_new_from_timet_with_zone (e_week_view_day_cell_get_day_start (cell), FALSE, zone);
	e_day_view_util_format_weekday_date (itt, FALSE, buffer, sizeof (buffer));
	g_clear_object (&itt);

	n_components = e_week_view_day_cell_get_n_components (cell);

	if (n_components > 0) {
		gchar *events_text;

		events_text = g_strdup_printf (ngettext ("%u event", "%u events", n_components), n_components);
		/* Translators: this is the spoken name of a week view day cell, read out by screen
		 * readers; the first %s is a weekday and date, like "Wednesday 12 May", the second
		 * %s is the number of events in that day, like "3 events" */
		name = g_strdup_printf (C_("WeekViewA11yDayCellName", "%s, %s"), buffer, events_text);
		g_free (events_text);
	} else {
		name = g_strdup (buffer);
	}

	ATK_OBJECT_CLASS (ea_week_view_day_cell_parent_class)->set_name (accessible, name);
	g_free (name);

	return accessible->name;
}

static AtkStateSet *
ea_week_view_day_cell_ref_state_set (AtkObject *accessible)
{
	AtkStateSet *state_set = ATK_OBJECT_CLASS (ea_week_view_day_cell_parent_class)->ref_state_set (accessible);
	EWeekViewDayCell *cell = ea_week_view_day_cell_get_widget (accessible);

	if (cell) {
		atk_state_set_add_state (state_set, ATK_STATE_SELECTABLE);

		if (e_week_view_day_cell_get_time_selected (cell))
			atk_state_set_add_state (state_set, ATK_STATE_SELECTED);
	}

	return state_set;
}

static void
ea_week_view_day_cell_class_init (EaWeekViewDayCellClass *klass)
{
	AtkObjectClass *atk_class = ATK_OBJECT_CLASS (klass);

	atk_class->initialize = ea_week_view_day_cell_initialize;
	atk_class->get_name = ea_week_view_day_cell_get_name;
	atk_class->ref_state_set = ea_week_view_day_cell_ref_state_set;
}

static void
ea_week_view_day_cell_init (G_GNUC_UNUSED EaWeekViewDayCell *self)
{
}

/*
 * SPDX-FileCopyrightText: (C) 2026 Red Hat (www.redhat.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "evolution-config.h"

#include <glib/gi18n-lib.h>
#include <gtk/gtk.h>

#include "e-util/e-util.h"
#include "e-day-view.h"
#include "e-month-view.h"
#include "e-month-view-week-row.h"
#include "ea-month-view-week-row.h"

#define N_DAYS 7

#define EA_TYPE_MONTH_VIEW_WEEK_ROW_CELL (ea_month_view_week_row_cell_get_type ())

G_DECLARE_FINAL_TYPE (EaMonthViewWeekRowCell, ea_month_view_week_row_cell, EA, MONTH_VIEW_WEEK_ROW_CELL, AtkObject)

struct _EaMonthViewWeekRowCell {
	AtkObject parent;

	EMonthViewWeekRow *week_row; /* weak pointer */
	guint day_index;
};

G_DEFINE_TYPE (EaMonthViewWeekRowCell, ea_month_view_week_row_cell, ATK_TYPE_OBJECT)

struct _EaMonthViewWeekRow {
	GtkContainerAccessible parent;

	guint last_selected_mask;
	gint active_day;
	AtkObject *cells[N_DAYS];
};

static void atk_table_interface_init (AtkTableIface *iface);
static void atk_selection_interface_init (AtkSelectionIface *iface);

G_DEFINE_TYPE_WITH_CODE (EaMonthViewWeekRow, ea_month_view_week_row, GTK_TYPE_CONTAINER_ACCESSIBLE,
	G_IMPLEMENT_INTERFACE (ATK_TYPE_TABLE, atk_table_interface_init)
	G_IMPLEMENT_INTERFACE (ATK_TYPE_SELECTION, atk_selection_interface_init))

static EMonthViewWeekRow *
ea_month_view_week_row_get_widget (AtkObject *accessible)
{
	GtkWidget *widget = gtk_accessible_get_widget (GTK_ACCESSIBLE (accessible));

	if (!widget)
		return NULL;

	return E_MONTH_VIEW_WEEK_ROW (widget);
}

static AtkObject *
ea_month_view_week_row_cell_new (AtkObject *ea_week_row,
				 guint day_index)
{
	EaMonthViewWeekRowCell *cell;
	EMonthViewWeekRow *week_row = ea_month_view_week_row_get_widget (ea_week_row);

	if (!week_row)
		return NULL;

	cell = g_object_new (EA_TYPE_MONTH_VIEW_WEEK_ROW_CELL, NULL);
	cell->week_row = week_row;
	cell->day_index = day_index;

	g_object_add_weak_pointer (G_OBJECT (week_row), (gpointer *) &cell->week_row);

	ATK_OBJECT (cell)->role = ATK_ROLE_TABLE_CELL;

	return ATK_OBJECT (cell);
}

static void
ea_month_view_week_row_cell_finalize (GObject *object)
{
	EaMonthViewWeekRowCell *cell = EA_MONTH_VIEW_WEEK_ROW_CELL (object);

	if (cell->week_row)
		g_object_remove_weak_pointer (G_OBJECT (cell->week_row), (gpointer *) &cell->week_row);

	G_OBJECT_CLASS (ea_month_view_week_row_cell_parent_class)->finalize (object);
}

static const gchar *
ea_month_view_week_row_cell_get_name (AtkObject *accessible)
{
	EaMonthViewWeekRowCell *cell = EA_MONTH_VIEW_WEEK_ROW_CELL (accessible);
	time_t day_start;
	ICalTimezone *zone = NULL;
	ICalTime *itt;
	gchar buffer[128];

	if (!cell->week_row ||
	    !e_month_view_week_row_get_day_info (cell->week_row, cell->day_index, &day_start, &zone, NULL))
		return NULL;

	itt = i_cal_time_new_from_timet_with_zone (day_start, FALSE, zone);
	e_day_view_util_format_weekday_date (itt, FALSE, buffer, sizeof (buffer));
	g_clear_object (&itt);

	ATK_OBJECT_CLASS (ea_month_view_week_row_cell_parent_class)->set_name (accessible, buffer);

	return accessible->name;
}

static AtkObject *
ea_month_view_week_row_cell_get_parent (AtkObject *accessible)
{
	EaMonthViewWeekRowCell *cell = EA_MONTH_VIEW_WEEK_ROW_CELL (accessible);

	if (!cell->week_row)
		return NULL;

	return gtk_widget_get_accessible (GTK_WIDGET (cell->week_row));
}

static gint
ea_month_view_week_row_cell_get_index_in_parent (AtkObject *accessible)
{
	return (gint) EA_MONTH_VIEW_WEEK_ROW_CELL (accessible)->day_index;
}

static AtkStateSet *
ea_month_view_week_row_cell_ref_state_set (AtkObject *accessible)
{
	EaMonthViewWeekRowCell *cell = EA_MONTH_VIEW_WEEK_ROW_CELL (accessible);
	AtkStateSet *state_set = atk_state_set_new ();
	gboolean selected = FALSE;

	atk_state_set_add_state (state_set, ATK_STATE_ENABLED);
	atk_state_set_add_state (state_set, ATK_STATE_SENSITIVE);
	atk_state_set_add_state (state_set, ATK_STATE_SELECTABLE);
	atk_state_set_add_state (state_set, ATK_STATE_VISIBLE);
	atk_state_set_add_state (state_set, ATK_STATE_SHOWING);

	if (cell->week_row && e_month_view_week_row_get_day_info (cell->week_row, cell->day_index, NULL, NULL, &selected) &&
	    selected) {
		atk_state_set_add_state (state_set, ATK_STATE_SELECTED);

		if (gtk_widget_has_focus (GTK_WIDGET (cell->week_row))) {
			AtkObject *ea_week_row = gtk_widget_get_accessible (GTK_WIDGET (cell->week_row));

			atk_state_set_add_state (state_set, ATK_STATE_FOCUSABLE);

			if (EA_IS_MONTH_VIEW_WEEK_ROW (ea_week_row) &&
			    EA_MONTH_VIEW_WEEK_ROW (ea_week_row)->active_day == (gint) cell->day_index)
				atk_state_set_add_state (state_set, ATK_STATE_FOCUSED);
		}
	}

	return state_set;
}

static void
ea_month_view_week_row_cell_class_init (EaMonthViewWeekRowCellClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS (klass);
	AtkObjectClass *atk_class = ATK_OBJECT_CLASS (klass);

	object_class->finalize = ea_month_view_week_row_cell_finalize;

	atk_class->get_name = ea_month_view_week_row_cell_get_name;
	atk_class->get_parent = ea_month_view_week_row_cell_get_parent;
	atk_class->get_index_in_parent = ea_month_view_week_row_cell_get_index_in_parent;
	atk_class->ref_state_set = ea_month_view_week_row_cell_ref_state_set;
}

static void
ea_month_view_week_row_cell_init (G_GNUC_UNUSED EaMonthViewWeekRowCell *cell)
{
}

static guint
ea_month_view_week_row_get_selected_mask (AtkObject *accessible)
{
	EMonthViewWeekRow *week_row = ea_month_view_week_row_get_widget (accessible);
	guint mask = 0, ii;
	gboolean selected;

	if (!week_row)
		return 0;

	for (ii = 0; ii < N_DAYS; ii++) {
		selected = FALSE;
		if (e_month_view_week_row_get_day_info (week_row, ii, NULL, NULL, &selected) && selected)
			mask |= 1 << ii;
	}

	return mask;
}

static AtkObject *
ea_month_view_week_row_ref_child (AtkObject *accessible,
				  gint index)
{
	if (index < 0)
		return NULL;

	if (index < N_DAYS) {
		EaMonthViewWeekRow *ea_week_row = EA_MONTH_VIEW_WEEK_ROW (accessible);

		if (!ea_week_row->cells[index])
			ea_week_row->cells[index] = ea_month_view_week_row_cell_new (accessible, (guint) index);

		return ea_week_row->cells[index] ? g_object_ref (ea_week_row->cells[index]) : NULL;
	}

	return ATK_OBJECT_CLASS (ea_month_view_week_row_parent_class)->ref_child (accessible, index - N_DAYS);
}

static void
ea_month_view_week_row_announce_active_cell (EaMonthViewWeekRow *ea_week_row,
					     gboolean force)
{
	EMonthViewWeekRow *week_row = ea_month_view_week_row_get_widget (ATK_OBJECT (ea_week_row));
	guint mask, newly;
	gint active_day = -1, ii;
	AtkObject *cell;

	if (!week_row || !gtk_widget_has_focus (GTK_WIDGET (week_row)))
		return;

	mask = ea_month_view_week_row_get_selected_mask (ATK_OBJECT (ea_week_row));
	newly = mask & ~ea_week_row->last_selected_mask;
	ea_week_row->last_selected_mask = mask;

	if (!mask)
		return;

	if (newly)
		mask = newly;

	for (ii = 0; ii < N_DAYS && active_day < 0; ii++) {
		if (mask & (1 << ii))
			active_day = ii;
	}

	if (!force && active_day == ea_week_row->active_day)
		return;

	ea_week_row->active_day = active_day;

	cell = ea_month_view_week_row_ref_child (ATK_OBJECT (ea_week_row), active_day);
	if (!cell)
		return;

	g_signal_emit_by_name (ea_week_row, "active-descendant-changed", cell);
	g_signal_emit_by_name (ea_week_row, "selection_changed");

	g_object_unref (cell);
}

static void
ea_month_view_week_row_selected_time_changed_cb (G_GNUC_UNUSED EMonthView *month_view,
						 gpointer user_data)
{
	ea_month_view_week_row_announce_active_cell (EA_MONTH_VIEW_WEEK_ROW (user_data), FALSE);
}

static gboolean
ea_month_view_week_row_focus_in_cb (G_GNUC_UNUSED GtkWidget *widget,
				    G_GNUC_UNUSED GdkEventFocus *event,
				    gpointer user_data)
{
	ea_month_view_week_row_announce_active_cell (EA_MONTH_VIEW_WEEK_ROW (user_data), TRUE);

	return GDK_EVENT_PROPAGATE;
}

static void
ea_month_view_week_row_initialize (AtkObject *accessible,
				   gpointer data)
{
	GtkWidget *widget = GTK_WIDGET (data);
	GtkWidget *month_view;

	ATK_OBJECT_CLASS (ea_month_view_week_row_parent_class)->initialize (accessible, data);

	accessible->role = ATK_ROLE_TABLE;
	EA_MONTH_VIEW_WEEK_ROW (accessible)->active_day = -1;

	month_view = gtk_widget_get_ancestor (widget, E_TYPE_MONTH_VIEW);
	if (month_view)
		g_signal_connect_object (month_view, "selected-time-changed",
			G_CALLBACK (ea_month_view_week_row_selected_time_changed_cb), accessible, 0);

	g_signal_connect_object (widget, "focus-in-event",
		G_CALLBACK (ea_month_view_week_row_focus_in_cb), accessible, 0);
}

static const gchar *
ea_month_view_week_row_get_name (AtkObject *accessible)
{
	EMonthViewWeekRow *week_row = ea_month_view_week_row_get_widget (accessible);
	time_t day_start;
	ICalTimezone *zone = NULL;
	ICalTime *itt;
	gchar buffer[128];
	gchar *name;

	if (!week_row || !e_month_view_week_row_get_day_info (week_row, 0, &day_start, &zone, NULL))
		return ATK_OBJECT_CLASS (ea_month_view_week_row_parent_class)->get_name (accessible);

	itt = i_cal_time_new_from_timet_with_zone (day_start, FALSE, zone);
	e_day_view_util_format_weekday_date (itt, FALSE, buffer, sizeof (buffer));
	g_clear_object (&itt);

	/* Translators: this is the spoken name of a month view week row, read out by screen
	 * readers; the %s is the weekday and date of the first day of the row,
	 * like "Monday 10 May" */
	name = g_strdup_printf (C_("MonthViewA11yWeekRowName", "Week starting %s"), buffer);
	ATK_OBJECT_CLASS (ea_month_view_week_row_parent_class)->set_name (accessible, name);
	g_free (name);

	return accessible->name;
}

static gint
ea_month_view_week_row_get_n_children (AtkObject *accessible)
{
	gint n_real = ATK_OBJECT_CLASS (ea_month_view_week_row_parent_class)->get_n_children (accessible);

	if (n_real < 0)
		n_real = 0;

	return N_DAYS + n_real;
}

static void
ea_month_view_week_row_finalize (GObject *object)
{
	EaMonthViewWeekRow *ea_week_row = EA_MONTH_VIEW_WEEK_ROW (object);
	guint ii;

	for (ii = 0; ii < N_DAYS; ii++) {
		g_clear_object (&ea_week_row->cells[ii]);
	}

	G_OBJECT_CLASS (ea_month_view_week_row_parent_class)->finalize (object);
}

static void
ea_month_view_week_row_class_init (EaMonthViewWeekRowClass *klass)
{
	GObjectClass *gobject_class = G_OBJECT_CLASS (klass);
	AtkObjectClass *object_class = ATK_OBJECT_CLASS (klass);

	gobject_class->finalize = ea_month_view_week_row_finalize;

	object_class->initialize = ea_month_view_week_row_initialize;
	object_class->get_name = ea_month_view_week_row_get_name;
	object_class->get_n_children = ea_month_view_week_row_get_n_children;
	object_class->ref_child = ea_month_view_week_row_ref_child;
}

static void
ea_month_view_week_row_init (G_GNUC_UNUSED EaMonthViewWeekRow *self)
{
}

static AtkObject *
table_ref_at (AtkTable *table,
	      gint row,
	      gint column)
{
	if (row != 0)
		return NULL;

	return ea_month_view_week_row_ref_child (ATK_OBJECT (table), column);
}

static gint
table_get_n_rows (G_GNUC_UNUSED AtkTable *table)
{
	return 1;
}

static gint
table_get_n_columns (G_GNUC_UNUSED AtkTable *table)
{
	return N_DAYS;
}

static gint
table_get_index_at (G_GNUC_UNUSED AtkTable *table,
		    gint row,
		    gint column)
{
	if (row != 0 || column < 0 || column >= N_DAYS)
		return -1;

	return column;
}

static gint
table_get_column_at_index (G_GNUC_UNUSED AtkTable *table,
			   gint index)
{
	return index >= 0 && index < N_DAYS ? index : -1;
}

static gint
table_get_row_at_index (G_GNUC_UNUSED AtkTable *table,
			gint index)
{
	return index >= 0 && index < N_DAYS ? 0 : -1;
}

static gboolean
table_is_selected (AtkTable *table,
		   gint row,
		   gint column)
{
	if (row != 0 || column < 0 || column >= N_DAYS)
		return FALSE;

	return (ea_month_view_week_row_get_selected_mask (ATK_OBJECT (table)) & (1 << column)) != 0;
}

static gint
table_get_selected_columns (AtkTable *table,
			    gint **columns_selected)
{
	guint mask = ea_month_view_week_row_get_selected_mask (ATK_OBJECT (table));
	gint nn = 0, ii;

	*columns_selected = NULL;

	if (!mask)
		return 0;

	*columns_selected = g_new (gint, N_DAYS);
	for (ii = 0; ii < N_DAYS; ii++) {
		if (mask & (1 << ii)) {
			(*columns_selected)[nn] = ii;
			nn++;
		}
	}

	return nn;
}

static void
atk_table_interface_init (AtkTableIface *iface)
{
	iface->ref_at = table_ref_at;
	iface->get_n_rows = table_get_n_rows;
	iface->get_n_columns = table_get_n_columns;
	iface->get_index_at = table_get_index_at;
	iface->get_column_at_index = table_get_column_at_index;
	iface->get_row_at_index = table_get_row_at_index;
	iface->is_selected = table_is_selected;
	iface->get_selected_columns = table_get_selected_columns;
}

static gboolean
selection_is_child_selected (AtkSelection *selection,
			     gint index)
{
	return table_is_selected (ATK_TABLE (selection), 0, index);
}

static gint
selection_get_selection_count (AtkSelection *selection)
{
	gint *columns = NULL;
	gint nn = table_get_selected_columns (ATK_TABLE (selection), &columns);

	g_free (columns);

	return nn;
}

static AtkObject *
selection_ref_selection (AtkSelection *selection,
			 gint ii)
{
	gint *columns = NULL;
	gint nn = table_get_selected_columns (ATK_TABLE (selection), &columns);
	AtkObject *cell = NULL;

	if (ii >= 0 && ii < nn)
		cell = ea_month_view_week_row_ref_child (ATK_OBJECT (selection), columns[ii]);

	g_free (columns);

	return cell;
}

static void
atk_selection_interface_init (AtkSelectionIface *iface)
{
	iface->ref_selection = selection_ref_selection;
	iface->get_selection_count = selection_get_selection_count;
	iface->is_child_selected = selection_is_child_selected;
}

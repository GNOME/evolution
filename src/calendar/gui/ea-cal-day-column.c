/*
 * SPDX-FileCopyrightText: (C) 2026 Red Hat (www.redhat.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "evolution-config.h"

#include <glib/gi18n-lib.h>
#include <gtk/gtk.h>

#include "e-util/e-util.h"
#include "e-cal-day-column.h"
#include "e-cal-time-column.h"
#include "e-day-view.h"
#include "ea-cal-day-column.h"

/* EaCalDayColumnCell: a lightweight, on-demand, non-cached virtual
 * accessible for a single time-division row of an #ECalDayColumn. */

#define EA_TYPE_CAL_DAY_COLUMN_CELL (ea_cal_day_column_cell_get_type ())

G_DECLARE_FINAL_TYPE (EaCalDayColumnCell, ea_cal_day_column_cell, EA, CAL_DAY_COLUMN_CELL, AtkObject)

struct _EaCalDayColumnCell {
	AtkObject parent;

	ECalDayColumn *day_column; /* weak pointer */
	guint row;
};

G_DEFINE_TYPE (EaCalDayColumnCell, ea_cal_day_column_cell, ATK_TYPE_OBJECT)

static const gchar *	ea_cal_day_column_get_name (AtkObject *accessible);
static gint		ea_cal_day_column_get_n_children (AtkObject *accessible);
static AtkObject *	ea_cal_day_column_ref_child	(AtkObject *accessible,
							 gint index);
static ECalDayColumn *	ea_cal_day_column_get_widget	(AtkObject *accessible);
static gint		ea_cal_day_column_get_n_virtual_rows
							(AtkObject *accessible);

static AtkObject *
ea_cal_day_column_cell_new (AtkObject *ea_day_column,
			    guint row)
{
	EaCalDayColumnCell *cell;
	ECalDayColumn *day_column = ea_cal_day_column_get_widget (ea_day_column);

	if (!day_column)
		return NULL;

	cell = g_object_new (EA_TYPE_CAL_DAY_COLUMN_CELL, NULL);
	cell->day_column = day_column;
	cell->row = row;

	g_object_add_weak_pointer (G_OBJECT (day_column), (gpointer *) &cell->day_column);

	ATK_OBJECT (cell)->role = ATK_ROLE_TABLE_CELL;

	return ATK_OBJECT (cell);
}

static void
ea_cal_day_column_cell_finalize (GObject *object)
{
	EaCalDayColumnCell *cell = EA_CAL_DAY_COLUMN_CELL (object);

	if (cell->day_column)
		g_object_remove_weak_pointer (G_OBJECT (cell->day_column), (gpointer *) &cell->day_column);

	G_OBJECT_CLASS (ea_cal_day_column_cell_parent_class)->finalize (object);
}

static const gchar *
ea_cal_day_column_cell_get_name (AtkObject *accessible)
{
	EaCalDayColumnCell *cell = EA_CAL_DAY_COLUMN_CELL (accessible);
	ECalTimeColumn *time_column;
	guint division;
	time_t range_start, range_end, cell_time;
	ICalTimezone *zone;
	ICalTime *itt;
	gchar time_buffer[128];
	gchar date_buffer[128];
	gchar *name;

	if (!cell->day_column)
		return NULL;

	time_column = e_cal_day_column_get_time_column (cell->day_column);
	division = e_cal_time_column_get_time_division_minutes (time_column);
	e_cal_day_column_get_range (cell->day_column, &range_start, &range_end);
	zone = e_cal_day_column_get_timezone (cell->day_column);

	cell_time = range_start + ((time_t) (cell->row * division)) * 60;
	itt = i_cal_time_new_from_timet_with_zone (cell_time, FALSE, zone);

	e_day_view_util_format_time (itt, time_buffer, sizeof (time_buffer));
	e_day_view_util_format_weekday_date (itt, FALSE, date_buffer, sizeof (date_buffer));

	g_clear_object (&itt);

	/* Translators: this is the spoken name of a day view time slot cell,
	 * read out by screen readers; the first %s is a time, like "10:00",
	 * the second %s is a weekday and date, like "Wednesday 12 May" */
	name = g_strdup_printf (C_("CalDayColumnA11yCellName", "%s %s"), time_buffer, date_buffer);
	ATK_OBJECT_CLASS (ea_cal_day_column_cell_parent_class)->set_name (accessible, name);
	g_free (name);

	return accessible->name;
}

static AtkObject *
ea_cal_day_column_cell_get_parent (AtkObject *accessible)
{
	EaCalDayColumnCell *cell = EA_CAL_DAY_COLUMN_CELL (accessible);

	if (!cell->day_column)
		return NULL;

	return gtk_widget_get_accessible (GTK_WIDGET (cell->day_column));
}

static gint
ea_cal_day_column_cell_get_index_in_parent (AtkObject *accessible)
{
	return (gint) EA_CAL_DAY_COLUMN_CELL (accessible)->row;
}

static AtkStateSet *
ea_cal_day_column_cell_ref_state_set (AtkObject *accessible)
{
	EaCalDayColumnCell *cell = EA_CAL_DAY_COLUMN_CELL (accessible);
	AtkStateSet *state_set = atk_state_set_new ();
	guint division, start_minute, end_minute;

	atk_state_set_add_state (state_set, ATK_STATE_ENABLED);
	atk_state_set_add_state (state_set, ATK_STATE_SENSITIVE);
	atk_state_set_add_state (state_set, ATK_STATE_SELECTABLE);
	atk_state_set_add_state (state_set, ATK_STATE_VISIBLE);
	atk_state_set_add_state (state_set, ATK_STATE_SHOWING);

	if (cell->day_column) {
		division = e_cal_time_column_get_time_division_minutes (
			e_cal_day_column_get_time_column (cell->day_column));

		if (division > 0 &&
		    e_cal_day_column_get_selection (cell->day_column, &start_minute, &end_minute) &&
		    cell->row * division >= start_minute && cell->row * division < end_minute)
			atk_state_set_add_state (state_set, ATK_STATE_SELECTED);

		if (gtk_widget_has_focus (GTK_WIDGET (cell->day_column))) {
			AtkObject *ea_day_column = gtk_widget_get_accessible (GTK_WIDGET (cell->day_column));

			atk_state_set_add_state (state_set, ATK_STATE_FOCUSABLE);

			if (EA_IS_CAL_DAY_COLUMN (ea_day_column) &&
			    atk_selection_is_child_selected (ATK_SELECTION (ea_day_column), (gint) cell->row))
				atk_state_set_add_state (state_set, ATK_STATE_FOCUSED);
		}
	}

	return state_set;
}

static void
ea_cal_day_column_cell_class_init (EaCalDayColumnCellClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS (klass);
	AtkObjectClass *atk_class = ATK_OBJECT_CLASS (klass);

	object_class->finalize = ea_cal_day_column_cell_finalize;

	atk_class->get_name = ea_cal_day_column_cell_get_name;
	atk_class->get_parent = ea_cal_day_column_cell_get_parent;
	atk_class->get_index_in_parent = ea_cal_day_column_cell_get_index_in_parent;
	atk_class->ref_state_set = ea_cal_day_column_cell_ref_state_set;
}

static void
ea_cal_day_column_cell_init (G_GNUC_UNUSED EaCalDayColumnCell *cell)
{
}

/* EaCalDayColumn */

struct _EaCalDayColumn {
	GtkContainerAccessible parent;

	gint active_row;
	gboolean have_last_selection;
	guint last_start_minute;
	guint last_end_minute;
	gchar row_description_buffer[128];
	GPtrArray *cells;
};

static void atk_table_interface_init (AtkTableIface *iface);
static void atk_selection_interface_init (AtkSelectionIface *iface);

G_DEFINE_TYPE_WITH_CODE (EaCalDayColumn, ea_cal_day_column, GTK_TYPE_CONTAINER_ACCESSIBLE,
	G_IMPLEMENT_INTERFACE (ATK_TYPE_TABLE, atk_table_interface_init)
	G_IMPLEMENT_INTERFACE (ATK_TYPE_SELECTION, atk_selection_interface_init))

static ECalDayColumn *
ea_cal_day_column_get_widget (AtkObject *accessible)
{
	GtkWidget *widget = gtk_accessible_get_widget (GTK_ACCESSIBLE (accessible));

	if (!widget)
		return NULL;

	return E_CAL_DAY_COLUMN (widget);
}

static gint
ea_cal_day_column_get_n_virtual_rows (AtkObject *accessible)
{
	ECalDayColumn *day_column = ea_cal_day_column_get_widget (accessible);

	if (!day_column)
		return 0;

	return e_cal_time_column_get_n_rows (e_cal_day_column_get_time_column (day_column));
}

static void
ea_cal_day_column_announce_active_cell (EaCalDayColumn *ea_day_column,
					gboolean force)
{
	ECalDayColumn *day_column = ea_cal_day_column_get_widget (ATK_OBJECT (ea_day_column));
	guint division, start_minute, end_minute, active_minute;
	gint active_row;
	AtkObject *cell;

	if (!day_column || !gtk_widget_has_focus (GTK_WIDGET (day_column)))
		return;

	if (!e_cal_day_column_get_selection (day_column, &start_minute, &end_minute)) {
		ea_day_column->have_last_selection = FALSE;
		return;
	}

	division = e_cal_time_column_get_time_division_minutes (e_cal_day_column_get_time_column (day_column));
	if (division == 0)
		return;

	if (ea_day_column->have_last_selection && end_minute != ea_day_column->last_end_minute &&
	    start_minute == ea_day_column->last_start_minute)
		active_minute = end_minute - division;
	else
		active_minute = start_minute;

	ea_day_column->have_last_selection = TRUE;
	ea_day_column->last_start_minute = start_minute;
	ea_day_column->last_end_minute = end_minute;

	active_row = (gint) (active_minute / division);

	if (!force && active_row == ea_day_column->active_row)
		return;

	ea_day_column->active_row = active_row;

	cell = ea_cal_day_column_ref_child (ATK_OBJECT (ea_day_column), active_row);
	if (!cell)
		return;

	g_signal_emit_by_name (ea_day_column, "active-descendant-changed", cell);
	g_signal_emit_by_name (ea_day_column, "selection_changed");

	g_object_unref (cell);
}

static void
ea_cal_day_column_selected_time_changed_cb (G_GNUC_UNUSED EDayView *day_view,
					    gpointer user_data)
{
	ea_cal_day_column_announce_active_cell (EA_CAL_DAY_COLUMN (user_data), FALSE);
}

static gboolean
ea_cal_day_column_focus_in_cb (G_GNUC_UNUSED GtkWidget *widget,
			       G_GNUC_UNUSED GdkEventFocus *event,
			       gpointer user_data)
{
	ea_cal_day_column_announce_active_cell (EA_CAL_DAY_COLUMN (user_data), TRUE);

	return GDK_EVENT_PROPAGATE;
}

static void
ea_cal_day_column_initialize (AtkObject *accessible,
			      gpointer data)
{
	GtkWidget *widget = GTK_WIDGET (data);
	GtkWidget *day_view;

	ATK_OBJECT_CLASS (ea_cal_day_column_parent_class)->initialize (accessible, data);

	accessible->role = ATK_ROLE_TABLE;
	EA_CAL_DAY_COLUMN (accessible)->active_row = -1;

	day_view = gtk_widget_get_ancestor (widget, E_TYPE_DAY_VIEW);
	if (day_view)
		g_signal_connect_object (day_view, "selected-time-changed",
			G_CALLBACK (ea_cal_day_column_selected_time_changed_cb), accessible, 0);

	g_signal_connect_object (widget, "focus-in-event",
		G_CALLBACK (ea_cal_day_column_focus_in_cb), accessible, 0);
}

static const gchar *
ea_cal_day_column_get_name (AtkObject *accessible)
{
	ECalDayColumn *day_column = ea_cal_day_column_get_widget (accessible);
	time_t range_start, range_end;
	ICalTimezone *zone;
	ICalTime *itt;
	gchar buffer[128];

	if (!day_column)
		return ATK_OBJECT_CLASS (ea_cal_day_column_parent_class)->get_name (accessible);

	e_cal_day_column_get_range (day_column, &range_start, &range_end);
	zone = e_cal_day_column_get_timezone (day_column);
	itt = i_cal_time_new_from_timet_with_zone (range_start, FALSE, zone);

	e_day_view_util_format_weekday_date (itt, FALSE, buffer, sizeof (buffer));

	g_clear_object (&itt);

	ATK_OBJECT_CLASS (ea_cal_day_column_parent_class)->set_name (accessible, buffer);

	return accessible->name;
}

static void
ea_cal_day_column_free_cell (gpointer cell)
{
	g_clear_object (&cell);
}

static gint
ea_cal_day_column_get_n_children (AtkObject *accessible)
{
	gint n_real = ATK_OBJECT_CLASS (ea_cal_day_column_parent_class)->get_n_children (accessible);

	if (n_real < 0)
		n_real = 0;

	return ea_cal_day_column_get_n_virtual_rows (accessible) + n_real;
}

static AtkObject *
ea_cal_day_column_ref_child (AtkObject *accessible,
			     gint index)
{
	gint n_virtual = ea_cal_day_column_get_n_virtual_rows (accessible);

	if (index < 0)
		return NULL;

	if (index < n_virtual) {
		EaCalDayColumn *self = EA_CAL_DAY_COLUMN (accessible);

		if (!self->cells)
			self->cells = g_ptr_array_new_with_free_func (ea_cal_day_column_free_cell);

		if (self->cells->len != (guint) n_virtual)
			g_ptr_array_set_size (self->cells, (guint) n_virtual);

		if (!self->cells->pdata[index])
			self->cells->pdata[index] = ea_cal_day_column_cell_new (accessible, (guint) index);

		return self->cells->pdata[index] ? g_object_ref (self->cells->pdata[index]) : NULL;
	}

	return ATK_OBJECT_CLASS (ea_cal_day_column_parent_class)->ref_child (accessible, index - n_virtual);
}

static void
ea_cal_day_column_finalize (GObject *object)
{
	g_clear_pointer (&EA_CAL_DAY_COLUMN (object)->cells, g_ptr_array_unref);

	G_OBJECT_CLASS (ea_cal_day_column_parent_class)->finalize (object);
}

static void
ea_cal_day_column_class_init (EaCalDayColumnClass *klass)
{
	GObjectClass *gobject_class = G_OBJECT_CLASS (klass);
	AtkObjectClass *object_class = ATK_OBJECT_CLASS (klass);

	gobject_class->finalize = ea_cal_day_column_finalize;

	object_class->initialize = ea_cal_day_column_initialize;
	object_class->get_name = ea_cal_day_column_get_name;
	object_class->get_n_children = ea_cal_day_column_get_n_children;
	object_class->ref_child = ea_cal_day_column_ref_child;
}

static void
ea_cal_day_column_init (G_GNUC_UNUSED EaCalDayColumn *ea_day_column)
{
}

/* AtkTable */

static AtkObject *
table_ref_at (AtkTable *table,
	      gint row,
	      gint column)
{
	if (column != 0)
		return NULL;

	return ea_cal_day_column_ref_child (ATK_OBJECT (table), row);
}

static gint
table_get_n_rows (AtkTable *table)
{
	return ea_cal_day_column_get_n_virtual_rows (ATK_OBJECT (table));
}

static gint
table_get_n_columns (G_GNUC_UNUSED AtkTable *table)
{
	return 1;
}

static gint
table_get_index_at (G_GNUC_UNUSED AtkTable *table,
		    gint row,
		    gint column)
{
	if (column != 0)
		return -1;

	return row;
}

static gint
table_get_column_at_index (AtkTable *table,
			   gint index)
{
	if (index < 0 || index >= ea_cal_day_column_get_n_virtual_rows (ATK_OBJECT (table)))
		return -1;

	return 0;
}

static gint
table_get_row_at_index (AtkTable *table,
			gint index)
{
	if (index < 0 || index >= ea_cal_day_column_get_n_virtual_rows (ATK_OBJECT (table)))
		return -1;

	return index;
}

static gint
table_get_column_extent_at (G_GNUC_UNUSED AtkTable *table,
			    G_GNUC_UNUSED gint row,
			    G_GNUC_UNUSED gint column)
{
	return 1;
}

static gint
table_get_row_extent_at (G_GNUC_UNUSED AtkTable *table,
			 G_GNUC_UNUSED gint row,
			 G_GNUC_UNUSED gint column)
{
	return 1;
}

static const gchar *
table_get_row_description (AtkTable *table,
			   gint row)
{
	EaCalDayColumn *ea_day_column = EA_CAL_DAY_COLUMN (table);
	ECalDayColumn *day_column = ea_cal_day_column_get_widget (ATK_OBJECT (table));
	ECalTimeColumn *time_column;
	guint division;
	time_t range_start, range_end, cell_time;
	ICalTimezone *zone;
	ICalTime *itt;

	if (!day_column || row < 0 || row >= ea_cal_day_column_get_n_virtual_rows (ATK_OBJECT (table)))
		return NULL;

	time_column = e_cal_day_column_get_time_column (day_column);
	division = e_cal_time_column_get_time_division_minutes (time_column);
	e_cal_day_column_get_range (day_column, &range_start, &range_end);
	zone = e_cal_day_column_get_timezone (day_column);
	cell_time = range_start + ((time_t) (row * division)) * 60;
	itt = i_cal_time_new_from_timet_with_zone (cell_time, FALSE, zone);

	e_day_view_util_format_time (itt, ea_day_column->row_description_buffer,
		sizeof (ea_day_column->row_description_buffer));

	g_clear_object (&itt);

	return ea_day_column->row_description_buffer;
}

static const gchar *
table_get_column_description (G_GNUC_UNUSED AtkTable *table,
			      gint column)
{
	if (column != 0)
		return NULL;

	return _("Time");
}

static AtkObject *
table_get_row_header (G_GNUC_UNUSED AtkTable *table,
		      G_GNUC_UNUSED gint row)
{
	return NULL;
}

static AtkObject *
table_get_column_header (G_GNUC_UNUSED AtkTable *table,
			 G_GNUC_UNUSED gint column)
{
	return NULL;
}

static AtkObject *
table_get_caption (G_GNUC_UNUSED AtkTable *table)
{
	return NULL;
}

static AtkObject *
table_get_summary (G_GNUC_UNUSED AtkTable *table)
{
	return NULL;
}

static gboolean
table_is_selected (AtkTable *table,
		   gint row,
		   gint column)
{
	ECalDayColumn *day_column;
	guint division, start_minute, end_minute;

	if (column != 0)
		return FALSE;

	day_column = ea_cal_day_column_get_widget (ATK_OBJECT (table));
	if (!day_column)
		return FALSE;

	if (!e_cal_day_column_get_selection (day_column, &start_minute, &end_minute))
		return FALSE;

	division = e_cal_time_column_get_time_division_minutes (e_cal_day_column_get_time_column (day_column));
	if (division == 0)
		return FALSE;

	return (guint) row * division >= start_minute && (guint) row * division < end_minute;
}

static gboolean
table_is_row_selected (AtkTable *table,
		       gint row)
{
	return table_is_selected (table, row, 0);
}

static gboolean
table_is_column_selected (G_GNUC_UNUSED AtkTable *table,
			  G_GNUC_UNUSED gint column)
{
	return FALSE;
}

static gint
table_get_selected_rows (AtkTable *table,
			 gint **rows_selected)
{
	ECalDayColumn *day_column = ea_cal_day_column_get_widget (ATK_OBJECT (table));
	guint division, start_minute, end_minute;
	gint first_row, last_row, nn, ii;

	*rows_selected = NULL;

	if (!day_column || !e_cal_day_column_get_selection (day_column, &start_minute, &end_minute))
		return 0;

	division = e_cal_time_column_get_time_division_minutes (e_cal_day_column_get_time_column (day_column));
	if (division == 0)
		return 0;

	first_row = (gint) (start_minute / division);
	last_row = (gint) ((end_minute - 1) / division);
	nn = last_row - first_row + 1;

	if (nn <= 0)
		return 0;

	*rows_selected = g_new (gint, nn);
	for (ii = 0; ii < nn; ii++)
		(*rows_selected)[ii] = first_row + ii;

	return nn;
}

static gint
table_get_selected_columns (G_GNUC_UNUSED AtkTable *table,
			    gint **columns_selected)
{
	*columns_selected = NULL;

	return 0;
}

static gboolean
table_add_row_selection (G_GNUC_UNUSED AtkTable *table,
			 G_GNUC_UNUSED gint row)
{
	return FALSE;
}

static gboolean
table_remove_row_selection (G_GNUC_UNUSED AtkTable *table,
			    G_GNUC_UNUSED gint row)
{
	return FALSE;
}

static gboolean
table_add_column_selection (G_GNUC_UNUSED AtkTable *table,
			    G_GNUC_UNUSED gint column)
{
	return FALSE;
}

static gboolean
table_remove_column_selection (G_GNUC_UNUSED AtkTable *table,
			       G_GNUC_UNUSED gint column)
{
	return FALSE;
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
	iface->get_column_extent_at = table_get_column_extent_at;
	iface->get_row_extent_at = table_get_row_extent_at;
	iface->get_row_description = table_get_row_description;
	iface->get_column_description = table_get_column_description;
	iface->get_row_header = table_get_row_header;
	iface->get_column_header = table_get_column_header;
	iface->get_caption = table_get_caption;
	iface->get_summary = table_get_summary;
	iface->is_selected = table_is_selected;
	iface->is_row_selected = table_is_row_selected;
	iface->is_column_selected = table_is_column_selected;
	iface->get_selected_rows = table_get_selected_rows;
	iface->get_selected_columns = table_get_selected_columns;
	iface->add_row_selection = table_add_row_selection;
	iface->remove_row_selection = table_remove_row_selection;
	iface->add_column_selection = table_add_column_selection;
	iface->remove_column_selection = table_remove_column_selection;
}

/* AtkSelection */

static gboolean
selection_add_selection (AtkSelection *selection,
			 gint index)
{
	ECalDayColumn *day_column = ea_cal_day_column_get_widget (ATK_OBJECT (selection));
	guint division;

	if (!day_column || index < 0)
		return FALSE;

	division = e_cal_time_column_get_time_division_minutes (e_cal_day_column_get_time_column (day_column));
	if (division == 0)
		return FALSE;

	e_cal_day_column_set_selection (day_column, TRUE, (guint) index * division, (guint) (index + 1) * division);

	return TRUE;
}

static gboolean
selection_clear_selection (AtkSelection *selection)
{
	ECalDayColumn *day_column = ea_cal_day_column_get_widget (ATK_OBJECT (selection));

	if (!day_column)
		return FALSE;

	e_cal_day_column_set_selection (day_column, FALSE, 0, 0);

	return TRUE;
}

static gint
selection_get_selection_count (AtkSelection *selection)
{
	gint *rows = NULL;
	gint nn = table_get_selected_rows (ATK_TABLE (selection), &rows);

	g_free (rows);

	return nn;
}

static gboolean
selection_is_child_selected (AtkSelection *selection,
			     gint index)
{
	return table_is_selected (ATK_TABLE (selection), index, 0);
}

static AtkObject *
selection_ref_selection (AtkSelection *selection,
			 gint ii)
{
	gint *rows = NULL;
	gint nn = table_get_selected_rows (ATK_TABLE (selection), &rows);
	AtkObject *cell = NULL;

	if (ii >= 0 && ii < nn)
		cell = ea_cal_day_column_ref_child (ATK_OBJECT (selection), rows[ii]);

	g_free (rows);

	return cell;
}

static void
atk_selection_interface_init (AtkSelectionIface *iface)
{
	iface->add_selection = selection_add_selection;
	iface->clear_selection = selection_clear_selection;
	iface->ref_selection = selection_ref_selection;
	iface->get_selection_count = selection_get_selection_count;
	iface->is_child_selected = selection_is_child_selected;
}

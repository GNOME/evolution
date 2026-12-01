/*
 * SPDX-FileCopyrightText: (C) 2026 Red Hat (www.redhat.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "evolution-config.h"

#include <glib/gi18n-lib.h>
#include <gtk/gtk.h>

#include "e-util/e-util.h"
#include "e-day-view-all-day-area.h"
#include "e-day-view.h"
#include "ea-day-view-all-day-area.h"

/* EaDayViewAllDayAreaCell: a lightweight, on-demand, non-cached virtual
 * accessible for a single day of an #EDayViewAllDayArea. */

#define EA_TYPE_DAY_VIEW_ALL_DAY_AREA_CELL (ea_day_view_all_day_area_cell_get_type ())

G_DECLARE_FINAL_TYPE (EaDayViewAllDayAreaCell, ea_day_view_all_day_area_cell, EA, DAY_VIEW_ALL_DAY_AREA_CELL, AtkObject)

struct _EaDayViewAllDayAreaCell {
	AtkObject parent;

	EDayViewAllDayArea *all_day_area; /* weak pointer */
	guint day_index;
};

G_DEFINE_TYPE (EaDayViewAllDayAreaCell, ea_day_view_all_day_area_cell, ATK_TYPE_OBJECT)

static EDayViewAllDayArea *
			ea_day_view_all_day_area_get_widget
						(AtkObject *accessible);
static gint		ea_day_view_all_day_area_get_n_virtual_columns
						(AtkObject *accessible);
static AtkObject *	ea_day_view_all_day_area_ref_child
						(AtkObject *accessible,
						 gint index);

static AtkObject *
ea_day_view_all_day_area_cell_new (AtkObject *ea_all_day_area,
				   guint day_index)
{
	EaDayViewAllDayAreaCell *cell;
	EDayViewAllDayArea *all_day_area = ea_day_view_all_day_area_get_widget (ea_all_day_area);

	if (!all_day_area)
		return NULL;

	cell = g_object_new (EA_TYPE_DAY_VIEW_ALL_DAY_AREA_CELL, NULL);
	cell->all_day_area = all_day_area;
	cell->day_index = day_index;

	g_object_add_weak_pointer (G_OBJECT (all_day_area), (gpointer *) &cell->all_day_area);

	ATK_OBJECT (cell)->role = ATK_ROLE_TABLE_CELL;

	return ATK_OBJECT (cell);
}

static void
ea_day_view_all_day_area_cell_finalize (GObject *object)
{
	EaDayViewAllDayAreaCell *cell = EA_DAY_VIEW_ALL_DAY_AREA_CELL (object);

	if (cell->all_day_area)
		g_object_remove_weak_pointer (G_OBJECT (cell->all_day_area), (gpointer *) &cell->all_day_area);

	G_OBJECT_CLASS (ea_day_view_all_day_area_cell_parent_class)->finalize (object);
}

static const gchar *
ea_day_view_all_day_area_cell_get_name (AtkObject *accessible)
{
	EaDayViewAllDayAreaCell *cell = EA_DAY_VIEW_ALL_DAY_AREA_CELL (accessible);
	time_t day_start;
	ICalTimezone *zone = NULL;
	ICalTime *itt;
	gchar buffer[128];

	if (!cell->all_day_area)
		return NULL;

	if (!e_day_view_all_day_area_get_day_range (cell->all_day_area, (gint) cell->day_index, &day_start, NULL, &zone))
		return NULL;

	itt = i_cal_time_new_from_timet_with_zone (day_start, FALSE, zone);

	e_day_view_util_format_weekday_date (itt, FALSE, buffer, sizeof (buffer));

	g_clear_object (&itt);

	ATK_OBJECT_CLASS (ea_day_view_all_day_area_cell_parent_class)->set_name (accessible, buffer);

	return accessible->name;
}

static AtkObject *
ea_day_view_all_day_area_cell_get_parent (AtkObject *accessible)
{
	EaDayViewAllDayAreaCell *cell = EA_DAY_VIEW_ALL_DAY_AREA_CELL (accessible);

	if (!cell->all_day_area)
		return NULL;

	return gtk_widget_get_accessible (GTK_WIDGET (cell->all_day_area));
}

static gint
ea_day_view_all_day_area_cell_get_index_in_parent (AtkObject *accessible)
{
	return (gint) EA_DAY_VIEW_ALL_DAY_AREA_CELL (accessible)->day_index;
}

static AtkStateSet *
ea_day_view_all_day_area_cell_ref_state_set (AtkObject *accessible)
{
	EaDayViewAllDayAreaCell *cell = EA_DAY_VIEW_ALL_DAY_AREA_CELL (accessible);
	AtkStateSet *state_set = atk_state_set_new ();
	gint start_day_index, end_day_index;

	atk_state_set_add_state (state_set, ATK_STATE_ENABLED);
	atk_state_set_add_state (state_set, ATK_STATE_SENSITIVE);
	atk_state_set_add_state (state_set, ATK_STATE_SELECTABLE);
	atk_state_set_add_state (state_set, ATK_STATE_VISIBLE);
	atk_state_set_add_state (state_set, ATK_STATE_SHOWING);

	if (cell->all_day_area) {
		if (e_day_view_all_day_area_get_selection (cell->all_day_area, &start_day_index, &end_day_index) &&
		    (gint) cell->day_index >= start_day_index && (gint) cell->day_index <= end_day_index)
			atk_state_set_add_state (state_set, ATK_STATE_SELECTED);

		if (gtk_widget_has_focus (GTK_WIDGET (cell->all_day_area))) {
			AtkObject *ea_all_day_area = gtk_widget_get_accessible (GTK_WIDGET (cell->all_day_area));

			atk_state_set_add_state (state_set, ATK_STATE_FOCUSABLE);

			if (EA_IS_DAY_VIEW_ALL_DAY_AREA (ea_all_day_area) &&
			    atk_selection_is_child_selected (ATK_SELECTION (ea_all_day_area), (gint) cell->day_index))
				atk_state_set_add_state (state_set, ATK_STATE_FOCUSED);
		}
	}

	return state_set;
}

static void
ea_day_view_all_day_area_cell_class_init (EaDayViewAllDayAreaCellClass *klass)
{
	GObjectClass *object_class = G_OBJECT_CLASS (klass);
	AtkObjectClass *atk_class = ATK_OBJECT_CLASS (klass);

	object_class->finalize = ea_day_view_all_day_area_cell_finalize;

	atk_class->get_name = ea_day_view_all_day_area_cell_get_name;
	atk_class->get_parent = ea_day_view_all_day_area_cell_get_parent;
	atk_class->get_index_in_parent = ea_day_view_all_day_area_cell_get_index_in_parent;
	atk_class->ref_state_set = ea_day_view_all_day_area_cell_ref_state_set;
}

static void
ea_day_view_all_day_area_cell_init (G_GNUC_UNUSED EaDayViewAllDayAreaCell *cell)
{
}

/* EaDayViewAllDayArea */

struct _EaDayViewAllDayArea {
	GtkContainerAccessible parent;

	gint active_column;
	gboolean have_last_selection;
	gint last_start_day_index;
	gint last_end_day_index;
	gchar column_description_buffer[128];
	GPtrArray *cells;
};

static void atk_table_interface_init (AtkTableIface *iface);
static void atk_selection_interface_init (AtkSelectionIface *iface);

G_DEFINE_TYPE_WITH_CODE (EaDayViewAllDayArea, ea_day_view_all_day_area, GTK_TYPE_CONTAINER_ACCESSIBLE,
	G_IMPLEMENT_INTERFACE (ATK_TYPE_TABLE, atk_table_interface_init)
	G_IMPLEMENT_INTERFACE (ATK_TYPE_SELECTION, atk_selection_interface_init))

static EDayViewAllDayArea *
ea_day_view_all_day_area_get_widget (AtkObject *accessible)
{
	GtkWidget *widget = gtk_accessible_get_widget (GTK_ACCESSIBLE (accessible));

	if (!widget)
		return NULL;

	return E_DAY_VIEW_ALL_DAY_AREA (widget);
}

static gint
ea_day_view_all_day_area_get_n_virtual_columns (AtkObject *accessible)
{
	EDayViewAllDayArea *all_day_area = ea_day_view_all_day_area_get_widget (accessible);

	if (!all_day_area)
		return 0;

	return (gint) e_day_view_all_day_area_get_n_days (all_day_area);
}

static void
ea_day_view_all_day_area_announce_active_cell (EaDayViewAllDayArea *ea_all_day_area,
					       gboolean force)
{
	EDayViewAllDayArea *all_day_area = ea_day_view_all_day_area_get_widget (ATK_OBJECT (ea_all_day_area));
	gint start_day_index, end_day_index, active_column;
	AtkObject *cell;

	if (!all_day_area || !gtk_widget_has_focus (GTK_WIDGET (all_day_area)))
		return;

	if (!e_day_view_all_day_area_get_selection (all_day_area, &start_day_index, &end_day_index)) {
		ea_all_day_area->have_last_selection = FALSE;
		return;
	}

	if (ea_all_day_area->have_last_selection && end_day_index != ea_all_day_area->last_end_day_index &&
	    start_day_index == ea_all_day_area->last_start_day_index)
		active_column = end_day_index;
	else
		active_column = start_day_index;

	ea_all_day_area->have_last_selection = TRUE;
	ea_all_day_area->last_start_day_index = start_day_index;
	ea_all_day_area->last_end_day_index = end_day_index;

	if (!force && active_column == ea_all_day_area->active_column)
		return;

	ea_all_day_area->active_column = active_column;

	cell = ea_day_view_all_day_area_ref_child (ATK_OBJECT (ea_all_day_area), active_column);
	if (!cell)
		return;

	g_signal_emit_by_name (ea_all_day_area, "active-descendant-changed", cell);
	g_signal_emit_by_name (ea_all_day_area, "selection_changed");

	g_object_unref (cell);
}

static void
ea_day_view_all_day_area_selected_time_changed_cb (G_GNUC_UNUSED EDayView *day_view,
						   gpointer user_data)
{
	ea_day_view_all_day_area_announce_active_cell (EA_DAY_VIEW_ALL_DAY_AREA (user_data), FALSE);
}

static gboolean
ea_day_view_all_day_area_focus_in_cb (G_GNUC_UNUSED GtkWidget *widget,
				      G_GNUC_UNUSED GdkEventFocus *event,
				      gpointer user_data)
{
	ea_day_view_all_day_area_announce_active_cell (EA_DAY_VIEW_ALL_DAY_AREA (user_data), TRUE);

	return GDK_EVENT_PROPAGATE;
}

static void
ea_day_view_all_day_area_initialize (AtkObject *accessible,
				     gpointer data)
{
	GtkWidget *widget = GTK_WIDGET (data);
	GtkWidget *day_view;

	ATK_OBJECT_CLASS (ea_day_view_all_day_area_parent_class)->initialize (accessible, data);

	accessible->role = ATK_ROLE_TABLE;
	EA_DAY_VIEW_ALL_DAY_AREA (accessible)->active_column = -1;

	day_view = gtk_widget_get_ancestor (widget, E_TYPE_DAY_VIEW);
	if (day_view)
		g_signal_connect_object (day_view, "selected-time-changed",
			G_CALLBACK (ea_day_view_all_day_area_selected_time_changed_cb), accessible, 0);

	g_signal_connect_object (widget, "focus-in-event",
		G_CALLBACK (ea_day_view_all_day_area_focus_in_cb), accessible, 0);
}

static gint
ea_day_view_all_day_area_get_n_children (AtkObject *accessible)
{
	gint n_real = ATK_OBJECT_CLASS (ea_day_view_all_day_area_parent_class)->get_n_children (accessible);

	if (n_real < 0)
		n_real = 0;

	return ea_day_view_all_day_area_get_n_virtual_columns (accessible) + n_real;
}

static void
ea_day_view_all_day_area_free_cell (gpointer cell)
{
	g_clear_object (&cell);
}

static AtkObject *
ea_day_view_all_day_area_ref_child (AtkObject *accessible,
				    gint index)
{
	gint n_virtual = ea_day_view_all_day_area_get_n_virtual_columns (accessible);

	if (index < 0)
		return NULL;

	if (index < n_virtual) {
		EaDayViewAllDayArea *self = EA_DAY_VIEW_ALL_DAY_AREA (accessible);

		if (!self->cells)
			self->cells = g_ptr_array_new_with_free_func (ea_day_view_all_day_area_free_cell);

		if (self->cells->len != (guint) n_virtual)
			g_ptr_array_set_size (self->cells, (guint) n_virtual);

		if (!self->cells->pdata[index])
			self->cells->pdata[index] = ea_day_view_all_day_area_cell_new (accessible, (guint) index);

		return self->cells->pdata[index] ? g_object_ref (self->cells->pdata[index]) : NULL;
	}

	return ATK_OBJECT_CLASS (ea_day_view_all_day_area_parent_class)->ref_child (accessible, index - n_virtual);
}

static void
ea_day_view_all_day_area_finalize (GObject *object)
{
	g_clear_pointer (&EA_DAY_VIEW_ALL_DAY_AREA (object)->cells, g_ptr_array_unref);

	G_OBJECT_CLASS (ea_day_view_all_day_area_parent_class)->finalize (object);
}

static void
ea_day_view_all_day_area_class_init (EaDayViewAllDayAreaClass *klass)
{
	GObjectClass *gobject_class = G_OBJECT_CLASS (klass);
	AtkObjectClass *object_class = ATK_OBJECT_CLASS (klass);

	gobject_class->finalize = ea_day_view_all_day_area_finalize;

	object_class->initialize = ea_day_view_all_day_area_initialize;
	object_class->get_n_children = ea_day_view_all_day_area_get_n_children;
	object_class->ref_child = ea_day_view_all_day_area_ref_child;
}

static void
ea_day_view_all_day_area_init (G_GNUC_UNUSED EaDayViewAllDayArea *ea_all_day_area)
{
}

/* AtkTable */

static AtkObject *
table_ref_at (AtkTable *table,
	      gint row,
	      gint column)
{
	if (row != 0)
		return NULL;

	return ea_day_view_all_day_area_ref_child (ATK_OBJECT (table), column);
}

static gint
table_get_n_rows (G_GNUC_UNUSED AtkTable *table)
{
	return 1;
}

static gint
table_get_n_columns (AtkTable *table)
{
	return ea_day_view_all_day_area_get_n_virtual_columns (ATK_OBJECT (table));
}

static gint
table_get_index_at (G_GNUC_UNUSED AtkTable *table,
		    gint row,
		    gint column)
{
	if (row != 0)
		return -1;

	return column;
}

static gint
table_get_column_at_index (AtkTable *table,
			   gint index)
{
	if (index < 0 || index >= ea_day_view_all_day_area_get_n_virtual_columns (ATK_OBJECT (table)))
		return -1;

	return index;
}

static gint
table_get_row_at_index (AtkTable *table,
			gint index)
{
	if (index < 0 || index >= ea_day_view_all_day_area_get_n_virtual_columns (ATK_OBJECT (table)))
		return -1;

	return 0;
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
table_get_column_description (AtkTable *table,
			      gint column)
{
	EaDayViewAllDayArea *ea_all_day_area = EA_DAY_VIEW_ALL_DAY_AREA (table);
	EDayViewAllDayArea *all_day_area = ea_day_view_all_day_area_get_widget (ATK_OBJECT (table));
	time_t day_start;
	ICalTimezone *zone = NULL;
	ICalTime *itt;

	if (!all_day_area || !e_day_view_all_day_area_get_day_range (all_day_area, column, &day_start, NULL, &zone))
		return NULL;

	itt = i_cal_time_new_from_timet_with_zone (day_start, FALSE, zone);

	e_day_view_util_format_weekday_date (itt, FALSE, ea_all_day_area->column_description_buffer,
		sizeof (ea_all_day_area->column_description_buffer));

	g_clear_object (&itt);

	return ea_all_day_area->column_description_buffer;
}

static const gchar *
table_get_row_description (G_GNUC_UNUSED AtkTable *table,
			   gint row)
{
	if (row != 0)
		return NULL;

	return _("All Day");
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
	EDayViewAllDayArea *all_day_area;
	gint start_day_index, end_day_index;

	if (row != 0)
		return FALSE;

	all_day_area = ea_day_view_all_day_area_get_widget (ATK_OBJECT (table));
	if (!all_day_area)
		return FALSE;

	if (!e_day_view_all_day_area_get_selection (all_day_area, &start_day_index, &end_day_index))
		return FALSE;

	return column >= start_day_index && column <= end_day_index;
}

static gboolean
table_is_row_selected (AtkTable *table,
		       gint row)
{
	EDayViewAllDayArea *all_day_area;
	gint start_day_index, end_day_index;

	if (row != 0)
		return FALSE;

	all_day_area = ea_day_view_all_day_area_get_widget (ATK_OBJECT (table));
	if (!all_day_area)
		return FALSE;

	return e_day_view_all_day_area_get_selection (all_day_area, &start_day_index, &end_day_index);
}

static gboolean
table_is_column_selected (AtkTable *table,
			  gint column)
{
	return table_is_selected (table, 0, column);
}

static gint
table_get_selected_rows (AtkTable *table,
			 gint **rows_selected)
{
	EDayViewAllDayArea *all_day_area = ea_day_view_all_day_area_get_widget (ATK_OBJECT (table));
	gint start_day_index, end_day_index;

	*rows_selected = NULL;

	if (!all_day_area || !e_day_view_all_day_area_get_selection (all_day_area, &start_day_index, &end_day_index))
		return 0;

	*rows_selected = g_new (gint, 1);
	(*rows_selected)[0] = 0;

	return 1;
}

static gint
table_get_selected_columns (AtkTable *table,
			    gint **columns_selected)
{
	EDayViewAllDayArea *all_day_area = ea_day_view_all_day_area_get_widget (ATK_OBJECT (table));
	gint start_day_index, end_day_index, nn, ii;

	*columns_selected = NULL;

	if (!all_day_area || !e_day_view_all_day_area_get_selection (all_day_area, &start_day_index, &end_day_index))
		return 0;

	nn = end_day_index - start_day_index + 1;
	if (nn <= 0)
		return 0;

	*columns_selected = g_new (gint, nn);
	for (ii = 0; ii < nn; ii++)
		(*columns_selected)[ii] = start_day_index + ii;

	return nn;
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
	EDayViewAllDayArea *all_day_area = ea_day_view_all_day_area_get_widget (ATK_OBJECT (selection));

	if (!all_day_area || index < 0)
		return FALSE;

	e_day_view_all_day_area_set_selection (all_day_area, TRUE, index, index);

	return TRUE;
}

static gboolean
selection_clear_selection (AtkSelection *selection)
{
	EDayViewAllDayArea *all_day_area = ea_day_view_all_day_area_get_widget (ATK_OBJECT (selection));

	if (!all_day_area)
		return FALSE;

	e_day_view_all_day_area_set_selection (all_day_area, FALSE, 0, 0);

	return TRUE;
}

static gint
selection_get_selection_count (AtkSelection *selection)
{
	gint *columns = NULL;
	gint nn = table_get_selected_columns (ATK_TABLE (selection), &columns);

	g_free (columns);

	return nn;
}

static gboolean
selection_is_child_selected (AtkSelection *selection,
			     gint index)
{
	return table_is_selected (ATK_TABLE (selection), 0, index);
}

static AtkObject *
selection_ref_selection (AtkSelection *selection,
			 gint ii)
{
	gint *columns = NULL;
	gint nn = table_get_selected_columns (ATK_TABLE (selection), &columns);
	AtkObject *cell = NULL;

	if (ii >= 0 && ii < nn)
		cell = ea_day_view_all_day_area_ref_child (ATK_OBJECT (selection), columns[ii]);

	g_free (columns);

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

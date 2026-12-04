/*
 * SPDX-FileCopyrightText: (C) 2026 Red Hat (www.redhat.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "evolution-config.h"

#include <glib/gi18n-lib.h>
#include <gtk/gtk.h>

#include "e-util/e-util.h"
#include "comp-util.h"
#include "e-cal-component-widget.h"
#include "e-day-view.h"
#include "e-week-view-day-popover.h"

#include "ea-week-view-day-cell.h"
#include "e-week-view-day-cell.h"

#define E_WEEK_VIEW_DAY_CELL_PADDING 2

typedef struct _DayCellItem {
	ECalClient *client;
	ECalComponent *comp;
	GtkWidget *widget;
	gchar *uid;
	gchar *rid;
	time_t start;
	gboolean is_whole_day;
	gboolean is_preview;
	gboolean dnd_hidden;
	gboolean pinned;
} DayCellItem;

struct _EWeekViewDayCell {
	GtkFixed parent;

	ESourceRegistry *registry;

	GtkWidget *overlay;
	GtkWidget *inner_fixed;
	GtkWidget *header;
	GtkWidget *week_number_label;
	GtkWidget *overflow_button;
	GtkWidget *overflow_popover;

	GPtrArray *items; /* DayCellItem * */

	time_t day_start;
	time_t day_end;
	ICalTimezone *zone;
	EWeekViewDayCellHeaderFormat header_format;

	gboolean is_today;
	gboolean is_working_day;
	gboolean is_time_selected;

	gboolean have_theme_colors;
	ECalendarViewThemeColors theme_colors;

	guint hidden_count;

	gboolean show_end_time;
	gboolean editable;
	gboolean show_icons;
	gboolean with_transparency;
	gboolean show_week_numbers;
};

enum {
	SIGNAL_SWITCH_TO_DAY_VIEW,
	SIGNAL_OVERFLOW_SELECTION_CHANGED,
	SIGNAL_OVERFLOW_POPOVER_CLOSED,
	SIGNAL_ITEM_FOCUSED,
	SIGNAL_SUMMARY_EDITED,
	N_SIGNALS
};

static guint signals[N_SIGNALS] = { 0, };

enum {
	PROP_0,
	PROP_SHOW_END_TIME,
	PROP_EDITABLE,
	PROP_SHOW_ICONS,
	PROP_WITH_TRANSPARENCY,
	PROP_SHOW_WEEK_NUMBERS
};

static void	day_cell_popover_switch_to_day_view_cb
						(EWeekViewDayPopover *popover,
						 gpointer user_data);
static void	day_cell_popover_selection_changed_cb
						(EWeekViewDayPopover *popover,
						 gpointer user_data);
static void	day_cell_popover_closed_cb	(GtkPopover *popover,
						 gpointer user_data);
static void	day_cell_overflow_button_clicked_cb
						(GtkButton *button,
						 gpointer user_data);
static gboolean	day_cell_overflow_button_key_press_cb
						(GtkWidget *button,
						 GdkEventKey *event,
						 gpointer user_data);

G_DEFINE_TYPE (EWeekViewDayCell, e_week_view_day_cell, GTK_TYPE_FIXED)

static void
day_cell_comp_widget_summary_edited_cb (ECalComponentWidget *comp_widget,
					const gchar *new_summary,
					gpointer user_data)
{
	EWeekViewDayCell *self = user_data;

	g_signal_emit (self, signals[SIGNAL_SUMMARY_EDITED], 0,
		e_cal_component_widget_get_client (comp_widget),
		e_cal_component_widget_get_component (comp_widget),
		new_summary);
}

static void
day_cell_item_free (gpointer data)
{
	DayCellItem *item = data;

	if (!item)
		return;

	if (item->widget)
		gtk_widget_destroy (item->widget);

	g_clear_object (&item->client);
	g_clear_object (&item->comp);
	g_free (item->uid);
	g_free (item->rid);
	g_free (item);
}

static DayCellItem *
day_cell_find_item (EWeekViewDayCell *self,
		    ECalClient *client,
		    const gchar *uid,
		    const gchar *rid)
{
	guint ii;

	for (ii = 0; ii < self->items->len; ii++) {
		DayCellItem *item = g_ptr_array_index (self->items, ii);

		if (item->client == client &&
		    g_strcmp0 (item->uid, uid) == 0 &&
		    g_strcmp0 (item->rid, rid) == 0)
			return item;
	}

	return NULL;
}

static gint
day_cell_item_compare (gconstpointer aa,
		       gconstpointer bb)
{
	DayCellItem *item_a = *(DayCellItem * const *) aa;
	DayCellItem *item_b = *(DayCellItem * const *) bb;
	ICalComponent *icalcomp_a, *icalcomp_b;

	if (item_a->is_preview != item_b->is_preview)
		return item_a->is_preview ? 1 : -1;

	if (item_a->start < item_b->start)
		return -1;
	if (item_a->start > item_b->start)
		return 1;

	icalcomp_a = item_a->comp ? e_cal_component_get_icalcomponent (item_a->comp) : NULL;
	icalcomp_b = item_b->comp ? e_cal_component_get_icalcomponent (item_b->comp) : NULL;

	return cal_comp_util_compare_sort_order (icalcomp_a, item_a->uid, icalcomp_b, item_b->uid);
}

EWeekViewDayCell *
e_week_view_day_cell_new (ESourceRegistry *registry)
{
	EWeekViewDayCell *self;

	g_return_val_if_fail (E_IS_SOURCE_REGISTRY (registry), NULL);

	self = g_object_new (E_TYPE_WEEK_VIEW_DAY_CELL, NULL);
	self->registry = g_object_ref (registry);

	self->overflow_popover = e_week_view_day_popover_new (self->overflow_button, self->registry);
	e_binding_bind_property (self, "show-end-time", self->overflow_popover, "show-end-time", G_BINDING_SYNC_CREATE);
	e_binding_bind_property (self, "show-icons", self->overflow_popover, "show-icons", G_BINDING_SYNC_CREATE);
	e_binding_bind_property (self, "with-transparency", self->overflow_popover, "with-transparency", G_BINDING_SYNC_CREATE);
	g_signal_connect (self->overflow_popover, "switch-to-day-view",
		G_CALLBACK (day_cell_popover_switch_to_day_view_cb), self);
	g_signal_connect (self->overflow_popover, "selection-changed",
		G_CALLBACK (day_cell_popover_selection_changed_cb), self);
	g_signal_connect (self->overflow_popover, "closed",
		G_CALLBACK (day_cell_popover_closed_cb), self);

	return self;
}

time_t
e_week_view_day_cell_get_day_start (EWeekViewDayCell *self)
{
	g_return_val_if_fail (E_IS_WEEK_VIEW_DAY_CELL (self), (time_t) 0);

	return self->day_start;
}

static void
week_view_day_cell_format_header_text (time_t day_start,
				       ICalTimezone *zone,
				       EWeekViewDayCellHeaderFormat format,
				       gchar *buffer,
				       gsize buffer_size)
{
	ICalTime *tt;

	tt = i_cal_time_new_from_timet_with_zone (day_start, FALSE, zone);

	if (format == E_WEEK_VIEW_DAY_CELL_HEADER_SHORT) {
		struct tm tm;

		tm = e_cal_util_icaltime_to_tm (tt);

		/* Translators: strftime format %d = day of month, %b = abbreviated
		 * month name. Don't use any other specifiers.
		 * xgettext:no-c-format */
		e_utf8_strftime (buffer, buffer_size, _("%d %b"), &tm);
	} else {
		e_day_view_util_format_weekday_date (tt,
			format == E_WEEK_VIEW_DAY_CELL_HEADER_ABBREVIATED,
			buffer, (gint) buffer_size);
	}

	g_clear_object (&tt);
}

static void
week_view_day_cell_update_header_text (EWeekViewDayCell *self)
{
	gchar buffer[128];

	week_view_day_cell_format_header_text (self->day_start, self->zone, self->header_format, buffer, sizeof (buffer));

	gtk_label_set_text (GTK_LABEL (self->header), buffer);
}

static void
week_view_day_cell_update_week_number (EWeekViewDayCell *self)
{
	ICalTime *tt;
	struct tm tm;
	GDate date;
	gchar buffer[16];

	if (!self->week_number_label)
		return;

	tt = i_cal_time_new_from_timet_with_zone (self->day_start, FALSE, self->zone);
	tm = e_cal_util_icaltime_to_tm (tt);
	g_clear_object (&tt);

	g_date_clear (&date, 1);
	g_date_set_dmy (&date, tm.tm_mday, tm.tm_mon + 1, tm.tm_year + 1900);

	g_snprintf (buffer, sizeof (buffer), "%d", g_date_get_iso8601_week_of_year (&date));
	gtk_label_set_text (GTK_LABEL (self->week_number_label), buffer);
}

void
e_week_view_day_cell_set_day (EWeekViewDayCell *self,
			      time_t day_start,
			      time_t day_end,
			      ICalTimezone *zone)
{
	g_return_if_fail (E_IS_WEEK_VIEW_DAY_CELL (self));

	self->day_start = day_start;
	self->day_end = day_end;

	g_set_object (&self->zone, zone);

	week_view_day_cell_update_header_text (self);
	week_view_day_cell_update_week_number (self);
}

void
e_week_view_day_cell_set_header_format (EWeekViewDayCell *self,
					EWeekViewDayCellHeaderFormat format)
{
	g_return_if_fail (E_IS_WEEK_VIEW_DAY_CELL (self));

	if (self->header_format == format)
		return;

	self->header_format = format;

	week_view_day_cell_update_header_text (self);
}

void
e_week_view_day_cell_add_component (EWeekViewDayCell *self,
				    ECalClient *client,
				    ECalComponent *comp,
				    time_t start,
				    gboolean is_whole_day)
{
	DayCellItem *item;
	const gchar *uid;
	gchar *rid;

	g_return_if_fail (E_IS_WEEK_VIEW_DAY_CELL (self));
	g_return_if_fail (E_IS_CAL_CLIENT (client));
	g_return_if_fail (E_IS_CAL_COMPONENT (comp));

	uid = e_cal_component_get_uid (comp);
	rid = e_cal_component_get_recurid_as_string (comp);

	item = day_cell_find_item (self, client, uid, rid);

	if (item) {
		e_cal_component_widget_update_component (E_CAL_COMPONENT_WIDGET (item->widget), client, comp);
		g_set_object (&item->comp, comp);
	} else {
		item = g_new0 (DayCellItem, 1);
		item->client = g_object_ref (client);
		item->comp = g_object_ref (comp);
		item->uid = g_strdup (uid);
		item->rid = g_strdup (rid);
		item->widget = e_cal_component_widget_new (client, comp, self->registry);
		e_cal_component_widget_set_max_lines (E_CAL_COMPONENT_WIDGET (item->widget), 3);
		e_binding_bind_property (self, "show-end-time", item->widget, "show-end-time", G_BINDING_SYNC_CREATE);
		e_binding_bind_property (self, "editable", item->widget, "editable", G_BINDING_SYNC_CREATE);
		e_binding_bind_property (self, "show-icons", item->widget, "show-icons", G_BINDING_SYNC_CREATE);
		e_binding_bind_property (self, "with-transparency", item->widget, "with-transparency", G_BINDING_SYNC_CREATE);
		g_signal_connect_object (item->widget, "summary-edited",
			G_CALLBACK (day_cell_comp_widget_summary_edited_cb), self, 0);

		gtk_widget_set_visible (item->widget, TRUE);
		gtk_fixed_put (GTK_FIXED (self->inner_fixed), item->widget, 0, 0);

		g_ptr_array_add (self->items, item);
	}

	item->start = start;
	item->is_whole_day = is_whole_day;

	e_cal_component_widget_set_time_visible (E_CAL_COMPONENT_WIDGET (item->widget), !is_whole_day);

	g_ptr_array_sort (self->items, day_cell_item_compare);

	g_free (rid);

	gtk_widget_queue_resize (GTK_WIDGET (self));
}

void
e_week_view_day_cell_remove_component (EWeekViewDayCell *self,
				       ECalClient *client,
				       const gchar *uid,
				       const gchar *rid)
{
	DayCellItem *item;

	g_return_if_fail (E_IS_WEEK_VIEW_DAY_CELL (self));

	item = day_cell_find_item (self, client, uid, rid);

	if (!item)
		return;

	g_ptr_array_remove (self->items, item);

	gtk_widget_queue_resize (GTK_WIDGET (self));
}

/**
 * e_week_view_day_cell_set_dnd_preview:
 * @self: an #EWeekViewDayCell
 * @client: an #ECalClient
 * @comp: an #ECalComponent
 * @show_time: whether to show the time in the preview
 *
 * Shows a preview of the @comp being dragged over the cell. Any previous
 * preview is replaced.
 *
 * Since: 3.64
 **/
void
e_week_view_day_cell_set_dnd_preview (EWeekViewDayCell *self,
				      ECalClient *client,
				      ECalComponent *comp,
				      gboolean show_time)
{
	DayCellItem *item;

	g_return_if_fail (E_IS_WEEK_VIEW_DAY_CELL (self));
	g_return_if_fail (E_IS_CAL_CLIENT (client));
	g_return_if_fail (E_IS_CAL_COMPONENT (comp));

	e_week_view_day_cell_stop_dnd_preview (self);

	item = g_new0 (DayCellItem, 1);
	item->client = g_object_ref (client);
	item->comp = g_object_ref (comp);
	item->is_whole_day = TRUE;
	item->is_preview = TRUE;
	item->widget = e_cal_component_widget_new (client, comp, self->registry);
	e_cal_component_widget_set_max_lines (E_CAL_COMPONENT_WIDGET (item->widget), 3);
	e_cal_component_widget_set_time_visible (E_CAL_COMPONENT_WIDGET (item->widget), show_time);
	e_cal_component_widget_set_dragging (E_CAL_COMPONENT_WIDGET (item->widget), TRUE);
	e_cal_component_widget_set_selected (E_CAL_COMPONENT_WIDGET (item->widget), TRUE);
	gtk_widget_set_has_tooltip (item->widget, FALSE);
	e_binding_bind_property (self, "show-end-time", item->widget, "show-end-time", G_BINDING_SYNC_CREATE);
	e_binding_bind_property (self, "show-icons", item->widget, "show-icons", G_BINDING_SYNC_CREATE);
	e_binding_bind_property (self, "with-transparency", item->widget, "with-transparency", G_BINDING_SYNC_CREATE);

	gtk_widget_set_visible (item->widget, TRUE);
	gtk_fixed_put (GTK_FIXED (self->inner_fixed), item->widget, 0, 0);

	g_ptr_array_add (self->items, item);
	g_ptr_array_sort (self->items, day_cell_item_compare);

	gtk_widget_queue_resize (GTK_WIDGET (self));
}

/**
 * e_week_view_day_cell_stop_dnd_preview:
 * @self: an #EWeekViewDayCell
 *
 * Removes the preview set by e_week_view_day_cell_set_dnd_preview(), if any.
 *
 * Since: 3.64
 **/
void
e_week_view_day_cell_stop_dnd_preview (EWeekViewDayCell *self)
{
	guint ii;

	g_return_if_fail (E_IS_WEEK_VIEW_DAY_CELL (self));

	for (ii = 0; ii < self->items->len; ii++) {
		DayCellItem *item = g_ptr_array_index (self->items, ii);

		if (item->is_preview) {
			g_ptr_array_remove_index (self->items, ii);
			gtk_widget_queue_resize (GTK_WIDGET (self));
			break;
		}
	}
}

/**
 * e_week_view_day_cell_set_component_hidden:
 * @self: an #EWeekViewDayCell
 * @widget: an #ECalComponentWidget placed in the @self
 * @hidden: whether to hide it
 *
 * Hides or shows the @widget, without counting it as overflowed.
 *
 * Since: 3.64
 **/
void
e_week_view_day_cell_set_component_hidden (EWeekViewDayCell *self,
					   ECalComponentWidget *widget,
					   gboolean hidden)
{
	guint ii;

	g_return_if_fail (E_IS_WEEK_VIEW_DAY_CELL (self));

	for (ii = 0; ii < self->items->len; ii++) {
		DayCellItem *item = g_ptr_array_index (self->items, ii);

		if (item->widget == GTK_WIDGET (widget)) {
			if ((!item->dnd_hidden) != (!hidden)) {
				item->dnd_hidden = hidden;
				gtk_widget_queue_resize (GTK_WIDGET (self));
			}

			break;
		}
	}
}

void
e_week_view_day_cell_remove_all_components (EWeekViewDayCell *self)
{
	g_return_if_fail (E_IS_WEEK_VIEW_DAY_CELL (self));

	if (self->items->len == 0)
		return;

	g_ptr_array_set_size (self->items, 0);

	gtk_widget_queue_resize (GTK_WIDGET (self));
}

void
e_week_view_day_cell_set_is_today (EWeekViewDayCell *self,
				   gboolean is_today)
{
	g_return_if_fail (E_IS_WEEK_VIEW_DAY_CELL (self));

	is_today = !!is_today;

	if (self->is_today == is_today)
		return;

	self->is_today = is_today;

	gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
e_week_view_day_cell_set_is_working_day (EWeekViewDayCell *self,
					 gboolean is_working_day)
{
	g_return_if_fail (E_IS_WEEK_VIEW_DAY_CELL (self));

	is_working_day = !!is_working_day;

	if (self->is_working_day == is_working_day)
		return;

	self->is_working_day = is_working_day;

	gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
e_week_view_day_cell_set_theme_colors (EWeekViewDayCell *self,
				       const ECalendarViewThemeColors *colors)
{
	g_return_if_fail (E_IS_WEEK_VIEW_DAY_CELL (self));
	g_return_if_fail (colors != NULL);

	self->theme_colors = *colors;
	self->have_theme_colors = TRUE;

	gtk_widget_queue_draw (GTK_WIDGET (self));
}

guint
e_week_view_day_cell_get_hidden_count (EWeekViewDayCell *self)
{
	g_return_val_if_fail (E_IS_WEEK_VIEW_DAY_CELL (self), 0);

	return self->hidden_count;
}

gboolean
e_week_view_day_cell_is_overflow_button_focused (EWeekViewDayCell *self)
{
	GtkWidget *toplevel, *focus_widget;

	g_return_val_if_fail (E_IS_WEEK_VIEW_DAY_CELL (self), FALSE);

	if (!self->overflow_button)
		return FALSE;

	toplevel = gtk_widget_get_toplevel (GTK_WIDGET (self));
	focus_widget = GTK_IS_WINDOW (toplevel) ? gtk_window_get_focus (GTK_WINDOW (toplevel)) : NULL;

	return focus_widget == self->overflow_button;
}

/**
 * e_week_view_day_cell_pin_component:
 * @self: an #EWeekViewDayCell
 * @client: an #ECalClient
 * @uid: a component UID
 * @rid: (nullable): a component recurrence ID, or %NULL
 *
 * Marks the given component to be moved to the first place in the
 * cell, when it would not fit there otherwise.
 *
 * Since: 3.64
 **/
void
e_week_view_day_cell_pin_component (EWeekViewDayCell *self,
				    ECalClient *client,
				    const gchar *uid,
				    const gchar *rid)
{
	DayCellItem *item;

	g_return_if_fail (E_IS_WEEK_VIEW_DAY_CELL (self));

	item = day_cell_find_item (self, client, uid, rid);

	if (!item)
		return;

	item->pinned = TRUE;

	gtk_widget_queue_resize (GTK_WIDGET (self));
}

/**
 * e_week_view_day_cell_find_component_widget:
 * @self: an #EWeekViewDayCell
 * @client: an #ECalClient
 * @uid: a component UID
 * @rid: (nullable): a component recurrence ID, or %NULL
 *
 * Returns: (transfer none) (nullable): the #ECalComponentWidget
 *    for the given component, or %NULL, when not found
 *
 * Since: 3.64
 **/
ECalComponentWidget *
e_week_view_day_cell_find_component_widget (EWeekViewDayCell *self,
					    ECalClient *client,
					    const gchar *uid,
					    const gchar *rid)
{
	DayCellItem *item;

	g_return_val_if_fail (E_IS_WEEK_VIEW_DAY_CELL (self), NULL);

	item = day_cell_find_item (self, client, uid, rid);

	return item ? E_CAL_COMPONENT_WIDGET (item->widget) : NULL;
}

ECalComponentWidget *
e_week_view_day_cell_find_component_widget_at (EWeekViewDayCell *self,
					       gint xx,
					       gint yy)
{
	guint ii;

	g_return_val_if_fail (E_IS_WEEK_VIEW_DAY_CELL (self), NULL);

	for (ii = 0; ii < self->items->len; ii++) {
		DayCellItem *item = g_ptr_array_index (self->items, ii);
		GtkAllocation allocation;

		if (!gtk_widget_get_visible (item->widget))
			continue;

		gtk_widget_get_allocation (item->widget, &allocation);

		if (xx >= allocation.x && xx < allocation.x + allocation.width &&
		    yy >= allocation.y && yy < allocation.y + allocation.height)
			return E_CAL_COMPONENT_WIDGET (item->widget);
	}

	return NULL;
}

/**
 * e_week_view_day_cell_get_timezone:
 * @self: an #EWeekViewDayCell
 *
 * Returns: (transfer none) (nullable): the time zone set with e_week_view_day_cell_set_day()
 *
 * Since: 3.64
 **/
ICalTimezone *
e_week_view_day_cell_get_timezone (EWeekViewDayCell *self)
{
	g_return_val_if_fail (E_IS_WEEK_VIEW_DAY_CELL (self), NULL);

	return self->zone;
}

/**
 * e_week_view_day_cell_get_n_components:
 * @self: an #EWeekViewDayCell
 *
 * Returns: how many components the day cell contains, including the hidden ones
 *
 * Since: 3.64
 **/
guint
e_week_view_day_cell_get_n_components (EWeekViewDayCell *self)
{
	g_return_val_if_fail (E_IS_WEEK_VIEW_DAY_CELL (self), 0);

	return self->items->len;
}

/**
 * e_week_view_day_cell_get_time_selected:
 * @self: an #EWeekViewDayCell
 *
 * Returns: whether the day is part of the time selection
 *
 * Since: 3.64
 **/
gboolean
e_week_view_day_cell_get_time_selected (EWeekViewDayCell *self)
{
	g_return_val_if_fail (E_IS_WEEK_VIEW_DAY_CELL (self), FALSE);

	return self->is_time_selected;
}

void
e_week_view_day_cell_set_time_selected (EWeekViewDayCell *self,
					gboolean selected)
{
	g_return_if_fail (E_IS_WEEK_VIEW_DAY_CELL (self));

	selected = !!selected;

	if (self->is_time_selected == selected)
		return;

	self->is_time_selected = selected;

	if (selected) {
		gtk_style_context_add_class (gtk_widget_get_style_context (self->header), "selected");
		gtk_style_context_add_class (gtk_widget_get_style_context (self->week_number_label), "selected");
	} else {
		gtk_style_context_remove_class (gtk_widget_get_style_context (self->header), "selected");
		gtk_style_context_remove_class (gtk_widget_get_style_context (self->week_number_label), "selected");
	}

	atk_object_notify_state_change (gtk_widget_get_accessible (GTK_WIDGET (self)), ATK_STATE_SELECTED, selected);

	gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
e_week_view_day_cell_update_selection_states (EWeekViewDayCell *self,
					      GHashTable *selected_events)
{
	guint ii;

	g_return_if_fail (E_IS_WEEK_VIEW_DAY_CELL (self));

	for (ii = 0; ii < self->items->len; ii++) {
		DayCellItem *item = g_ptr_array_index (self->items, ii);
		ECalendarViewSelectionData tmp = { item->client, NULL, item->uid, item->rid };
		gboolean selected;

		if (item->is_preview)
			continue;

		selected = selected_events && g_hash_table_contains (selected_events, &tmp);

		e_cal_component_widget_set_selected (E_CAL_COMPONENT_WIDGET (item->widget), selected);
	}
}

static void
e_week_view_day_cell_size_allocate (GtkWidget *widget,
				    GtkAllocation *allocation)
{
	EWeekViewDayCell *self = E_WEEK_VIEW_DAY_CELL (widget);
	GtkAllocation child_allocation;
	GtkRequisition header_req;
	gint item_width, yy, pinned_index;
	gint *item_heights;
	guint placed = 0;
	guint skipped = 0;
	guint ii;

	GTK_WIDGET_CLASS (e_week_view_day_cell_parent_class)->size_allocate (widget, allocation);

	gtk_widget_get_preferred_size (self->header, NULL, &header_req);

	yy = header_req.height + E_WEEK_VIEW_DAY_CELL_PADDING;
	item_width = MAX (1, allocation->width - 2 * E_WEEK_VIEW_DAY_CELL_PADDING);

	pinned_index = -1;

	for (ii = 0; ii < self->items->len; ii++) {
		DayCellItem *item = g_ptr_array_index (self->items, ii);

		if (item->pinned) {
			pinned_index = (gint) ii;
			break;
		}
	}

	if (pinned_index > 0) {
		gint sim_y = yy;
		gboolean pinned_fits = FALSE;

		for (ii = 0; ii <= (guint) pinned_index; ii++) {
			DayCellItem *item = g_ptr_array_index (self->items, ii);
			gint min_height = 0;

			if (item->dnd_hidden)
				continue;

			gtk_widget_set_visible (item->widget, TRUE);

			e_cal_component_widget_set_available_height (E_CAL_COMPONENT_WIDGET (item->widget),
				MAX (0, allocation->height - sim_y - E_WEEK_VIEW_DAY_CELL_PADDING));
			gtk_widget_get_preferred_height_for_width (item->widget, item_width, &min_height, NULL);

			if (sim_y + min_height + E_WEEK_VIEW_DAY_CELL_PADDING <= allocation->height) {
				if (ii == (guint) pinned_index)
					pinned_fits = TRUE;
				else
					sim_y += min_height;
			}
		}

		if (!pinned_fits) {
			gpointer pinned_item = g_ptr_array_index (self->items, pinned_index);

			g_ptr_array_remove_index (self->items, pinned_index);
			g_ptr_array_insert (self->items, 0, pinned_item);
		}
	}

	item_heights = g_new0 (gint, self->items->len);

	for (ii = 0; ii < self->items->len; ii++) {
		DayCellItem *item = g_ptr_array_index (self->items, ii);
		gint min_height = 0;
		gint available_height = MAX (0, allocation->height - yy - E_WEEK_VIEW_DAY_CELL_PADDING);

		if (item->dnd_hidden) {
			item_heights[ii] = -1;
			skipped++;
			gtk_widget_set_visible (item->widget, FALSE);
			continue;
		}

		gtk_widget_set_visible (item->widget, TRUE);

		e_cal_component_widget_set_available_height (E_CAL_COMPONENT_WIDGET (item->widget), available_height);
		gtk_widget_get_preferred_height_for_width (item->widget, item_width, &min_height, NULL);

		if (yy + min_height + E_WEEK_VIEW_DAY_CELL_PADDING <= allocation->height) {
			item_heights[ii] = min_height;
			yy += min_height;
			placed++;
		} else {
			item_heights[ii] = -1;
			gtk_widget_set_visible (item->widget, FALSE);
		}
	}

	if (self->items->len > 0 && item_heights[self->items->len - 1] < 0) {
		guint last = self->items->len - 1;
		DayCellItem *preview = g_ptr_array_index (self->items, last);

		if (preview->is_preview) {
			gint preview_height = 0;
			gint jj;

			gtk_widget_set_visible (preview->widget, TRUE);
			gtk_widget_get_preferred_height_for_width (preview->widget, item_width, &preview_height, NULL);

			jj = (gint) last - 1;

			while (yy + preview_height + E_WEEK_VIEW_DAY_CELL_PADDING > allocation->height && jj >= 0) {
				DayCellItem *item = g_ptr_array_index (self->items, jj);

				if (item_heights[jj] >= 0 && !item->is_preview) {
					yy -= item_heights[jj];
					item_heights[jj] = -1;
					placed--;
					skipped++;
					gtk_widget_set_visible (item->widget, FALSE);
				}

				jj--;
			}

			if (yy + preview_height + E_WEEK_VIEW_DAY_CELL_PADDING <= allocation->height) {
				item_heights[last] = preview_height;
				placed++;
			} else {
				skipped++;
				gtk_widget_set_visible (preview->widget, FALSE);
			}
		}
	}

	self->hidden_count = self->items->len - placed - skipped;

	if (self->hidden_count > 0) {
		gchar *label;

		label = g_strdup_printf (_("+%u"), self->hidden_count);
		if (g_strcmp0 (gtk_button_get_label (GTK_BUTTON (self->overflow_button)), label) != 0)
			gtk_button_set_label (GTK_BUTTON (self->overflow_button), label);
		g_free (label);

		gtk_widget_set_visible (self->overflow_button, TRUE);
	} else {
		gtk_widget_set_visible (self->overflow_button, FALSE);
	}

	child_allocation.x = 0;
	child_allocation.y = 0;
	child_allocation.width = allocation->width;
	child_allocation.height = allocation->height;

	gtk_widget_size_allocate (self->overlay, &child_allocation);
	gtk_fixed_move (GTK_FIXED (self), self->overlay, child_allocation.x, child_allocation.y);

	child_allocation.x = 0;
	child_allocation.y = 0;
	child_allocation.width = allocation->width;
	child_allocation.height = header_req.height;

	gtk_widget_size_allocate (self->header, &child_allocation);
	gtk_fixed_move (GTK_FIXED (self->inner_fixed), self->header, child_allocation.x, child_allocation.y);

	child_allocation.x = E_WEEK_VIEW_DAY_CELL_HEADER_MARGIN;
	child_allocation.y = 0;
	child_allocation.width = MAX (1, allocation->width - 2 * E_WEEK_VIEW_DAY_CELL_HEADER_MARGIN);
	child_allocation.height = header_req.height;

	gtk_widget_size_allocate (self->week_number_label, &child_allocation);
	gtk_fixed_move (GTK_FIXED (self->inner_fixed), self->week_number_label, child_allocation.x, child_allocation.y);

	yy = header_req.height + E_WEEK_VIEW_DAY_CELL_PADDING;

	for (ii = 0; ii < self->items->len; ii++) {
		DayCellItem *item = g_ptr_array_index (self->items, ii);

		if (item_heights[ii] < 0)
			continue;

		child_allocation.x = E_WEEK_VIEW_DAY_CELL_PADDING;
		child_allocation.y = yy;
		child_allocation.width = item_width;
		child_allocation.height = item_heights[ii];

		gtk_widget_size_allocate (item->widget, &child_allocation);
		gtk_fixed_move (GTK_FIXED (self->inner_fixed), item->widget, child_allocation.x, child_allocation.y);

		yy += item_heights[ii];
	}

	g_free (item_heights);
}

static void
e_week_view_day_cell_get_preferred_width (GtkWidget *widget,
					  gint *minimum,
					  gint *natural)
{
	if (minimum)
		*minimum = 1;
	if (natural)
		*natural = 1;
}

static void
e_week_view_day_cell_get_preferred_width_for_height (GtkWidget *widget,
						     gint height,
						     gint *minimum,
						     gint *natural)
{
	e_week_view_day_cell_get_preferred_width (widget, minimum, natural);
}

static void
e_week_view_day_cell_get_preferred_height (GtkWidget *widget,
					   gint *minimum,
					   gint *natural)
{
	EWeekViewDayCell *self = E_WEEK_VIEW_DAY_CELL (widget);
	GtkRequisition header_req;

	gtk_widget_get_preferred_size (self->header, NULL, &header_req);

	if (minimum)
		*minimum = header_req.height;
	if (natural)
		*natural = header_req.height;
}

static void
e_week_view_day_cell_get_preferred_height_for_width (GtkWidget *widget,
						     gint width,
						     gint *minimum,
						     gint *natural)
{
	e_week_view_day_cell_get_preferred_height (widget, minimum, natural);
}

static gboolean
e_week_view_day_cell_draw (GtkWidget *widget,
			   cairo_t *cr)
{
	EWeekViewDayCell *self = E_WEEK_VIEW_DAY_CELL (widget);
	GtkAllocation allocation;
	const GdkRGBA *color;
	gboolean chained;

	gtk_widget_get_allocation (widget, &allocation);

	if (self->have_theme_colors) {
		if (self->is_time_selected)
			color = &self->theme_colors.selected;
		else if (self->is_today)
			color = &self->theme_colors.today;
		else if (self->is_working_day)
			color = &self->theme_colors.base;
		else
			color = &self->theme_colors.background;

		gdk_cairo_set_source_rgba (cr, color);
		cairo_rectangle (cr, 0, 0, allocation.width, allocation.height);
		cairo_fill (cr);

		gdk_cairo_set_source_rgba (cr, &self->theme_colors.dark);
		cairo_set_line_width (cr, 0.5);
		cairo_move_to (cr, allocation.width - 0.5, 0);
		cairo_line_to (cr, allocation.width - 0.5, allocation.height);
		cairo_move_to (cr, 0, allocation.height - 0.5);
		cairo_line_to (cr, allocation.width, allocation.height - 0.5);
		cairo_stroke (cr);

		if (gtk_widget_get_visible (self->header)) {
			GtkAllocation header_allocation;
			gint separator_y;

			gtk_widget_get_allocation (self->header, &header_allocation);

			separator_y = header_allocation.y + header_allocation.height +
				gtk_widget_get_margin_bottom (self->header);

			gdk_cairo_set_source_rgba (cr, &self->theme_colors.dark);
			cairo_set_line_width (cr, 0.7);
			cairo_move_to (cr, 0, separator_y + 0.5);
			cairo_line_to (cr, allocation.width, separator_y + 0.5);
			cairo_stroke (cr);
		}
	}

	chained = GTK_WIDGET_CLASS (e_week_view_day_cell_parent_class)->draw (widget, cr);

	if (gtk_widget_has_focus (widget))
		gtk_render_focus (gtk_widget_get_style_context (widget), cr, 0, 0, allocation.width, allocation.height);

	return chained;
}

static void
day_cell_grab_focus_target (EWeekViewDayCell *self,
			    gint target)
{
	DayCellItem *item;

	if (target < 0 || target >= (gint) self->items->len) {
		gtk_widget_grab_focus (target < 0 ? GTK_WIDGET (self) : self->overflow_button);
		g_signal_emit (self, signals[SIGNAL_ITEM_FOCUSED], 0, NULL, NULL);
		return;
	}

	item = g_ptr_array_index (self->items, target);

	gtk_widget_grab_focus (item->widget);
	g_signal_emit (self, signals[SIGNAL_ITEM_FOCUSED], 0, item->client, item->comp);
}

static gboolean
e_week_view_day_cell_focus (GtkWidget *widget,
			    GtkDirectionType direction)
{
	EWeekViewDayCell *self = E_WEEK_VIEW_DAY_CELL (widget);
	GtkWidget *toplevel, *focus_widget = NULL;
	gboolean forward;
	gint current, target, step, count;
	guint ii;

	if (direction != GTK_DIR_TAB_FORWARD && direction != GTK_DIR_TAB_BACKWARD) {
		if (GTK_WIDGET_CLASS (e_week_view_day_cell_parent_class)->focus (widget, direction))
			return TRUE;

		if (gtk_widget_get_can_focus (widget) && !gtk_widget_has_focus (widget)) {
			gtk_widget_grab_focus (widget);
			return TRUE;
		}

		return FALSE;
	}

	forward = direction == GTK_DIR_TAB_FORWARD;
	count = (gint) self->items->len;

	toplevel = gtk_widget_get_toplevel (widget);
	if (GTK_IS_WINDOW (toplevel))
		focus_widget = gtk_window_get_focus (GTK_WINDOW (toplevel));

	current = forward ? -2 : count + 1;

	if (focus_widget == widget) {
		current = -1;
	} else if (focus_widget == self->overflow_button) {
		current = count;
	} else if (focus_widget && gtk_widget_is_ancestor (focus_widget, widget)) {
		for (ii = 0; ii < self->items->len; ii++) {
			DayCellItem *item = g_ptr_array_index (self->items, ii);

			if (item->widget == focus_widget) {
				current = (gint) ii;
				break;
			}
		}
	}

	step = forward ? 1 : -1;
	target = current + step;

	while (target >= 0 && target <= count) {
		if (target == count) {
			if (gtk_widget_get_visible (self->overflow_button))
				break;
		} else {
			DayCellItem *item = g_ptr_array_index (self->items, target);

			if (gtk_widget_get_visible (item->widget) && gtk_widget_get_child_visible (item->widget))
				break;
		}

		target += step;
	}

	if (target < -1 || target > count)
		return FALSE;

	day_cell_grab_focus_target (self, target);

	return TRUE;
}

static void
day_cell_update_items_show_icons (EWeekViewDayCell *self)
{
	guint ii;

	for (ii = 0; ii < self->items->len; ii++) {
		DayCellItem *item = g_ptr_array_index (self->items, ii);

		e_cal_component_widget_set_show_icons (E_CAL_COMPONENT_WIDGET (item->widget), self->show_icons);
	}
}

static void
e_week_view_day_cell_set_property (GObject *object,
                                   guint prop_id,
                                   const GValue *value,
                                   GParamSpec *pspec)
{
	EWeekViewDayCell *self = E_WEEK_VIEW_DAY_CELL (object);

	switch (prop_id) {
	case PROP_SHOW_END_TIME:
		if (!self->show_end_time != !g_value_get_boolean (value)) {
			self->show_end_time = g_value_get_boolean (value);
			g_object_notify (object, "show-end-time");
		}
		break;
	case PROP_EDITABLE:
		if (!self->editable != !g_value_get_boolean (value)) {
			self->editable = g_value_get_boolean (value);
			g_object_notify (object, "editable");
		}
		break;
	case PROP_SHOW_ICONS:
		if (!self->show_icons != !g_value_get_boolean (value)) {
			self->show_icons = g_value_get_boolean (value);
			day_cell_update_items_show_icons (self);
			gtk_widget_queue_resize (GTK_WIDGET (self));
			g_object_notify (object, "show-icons");
		}
		break;
	case PROP_WITH_TRANSPARENCY:
		if (!self->with_transparency != !g_value_get_boolean (value)) {
			self->with_transparency = g_value_get_boolean (value);
			g_object_notify (object, "with-transparency");
		}
		break;
	case PROP_SHOW_WEEK_NUMBERS:
		if (!self->show_week_numbers != !g_value_get_boolean (value)) {
			self->show_week_numbers = g_value_get_boolean (value);
			gtk_widget_set_visible (self->week_number_label, self->show_week_numbers);
			g_object_notify (object, "show-week-numbers");
		}
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
		break;
	}
}

static void
e_week_view_day_cell_get_property (GObject *object,
                                   guint prop_id,
                                   GValue *value,
                                   GParamSpec *pspec)
{
	EWeekViewDayCell *self = E_WEEK_VIEW_DAY_CELL (object);

	switch (prop_id) {
	case PROP_SHOW_END_TIME:
		g_value_set_boolean (value, self->show_end_time);
		break;
	case PROP_EDITABLE:
		g_value_set_boolean (value, self->editable);
		break;
	case PROP_SHOW_ICONS:
		g_value_set_boolean (value, self->show_icons);
		break;
	case PROP_WITH_TRANSPARENCY:
		g_value_set_boolean (value, self->with_transparency);
		break;
	case PROP_SHOW_WEEK_NUMBERS:
		g_value_set_boolean (value, self->show_week_numbers);
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
		break;
	}
}

static void
e_week_view_day_cell_dispose (GObject *object)
{
	EWeekViewDayCell *self = E_WEEK_VIEW_DAY_CELL (object);

	g_clear_pointer (&self->overflow_popover, gtk_widget_destroy);
	g_clear_pointer (&self->items, g_ptr_array_unref);
	g_clear_object (&self->registry);
	g_clear_object (&self->zone);

	G_OBJECT_CLASS (e_week_view_day_cell_parent_class)->dispose (object);
}

static void
e_week_view_day_cell_class_init (EWeekViewDayCellClass *klass)
{
	GObjectClass *object_class;
	GtkWidgetClass *widget_class;

	object_class = G_OBJECT_CLASS (klass);
	object_class->set_property = e_week_view_day_cell_set_property;
	object_class->get_property = e_week_view_day_cell_get_property;
	object_class->dispose = e_week_view_day_cell_dispose;

	g_object_class_install_property (object_class, PROP_SHOW_END_TIME,
		g_param_spec_boolean ("show-end-time", NULL, NULL, FALSE,
			G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));

	g_object_class_install_property (object_class, PROP_EDITABLE,
		g_param_spec_boolean ("editable", NULL, NULL, FALSE,
			G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));

	g_object_class_install_property (object_class, PROP_SHOW_ICONS,
		g_param_spec_boolean ("show-icons", NULL, NULL, FALSE,
			G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));

	g_object_class_install_property (object_class, PROP_WITH_TRANSPARENCY,
		g_param_spec_boolean ("with-transparency", NULL, NULL, TRUE,
			G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));

	g_object_class_install_property (object_class, PROP_SHOW_WEEK_NUMBERS,
		g_param_spec_boolean ("show-week-numbers", NULL, NULL, FALSE,
			G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));

	widget_class = GTK_WIDGET_CLASS (klass);
	widget_class->size_allocate = e_week_view_day_cell_size_allocate;
	widget_class->get_preferred_width = e_week_view_day_cell_get_preferred_width;
	widget_class->get_preferred_width_for_height = e_week_view_day_cell_get_preferred_width_for_height;
	widget_class->get_preferred_height = e_week_view_day_cell_get_preferred_height;
	widget_class->get_preferred_height_for_width = e_week_view_day_cell_get_preferred_height_for_width;
	widget_class->draw = e_week_view_day_cell_draw;
	widget_class->focus = e_week_view_day_cell_focus;

	gtk_widget_class_set_accessible_type (widget_class, EA_TYPE_WEEK_VIEW_DAY_CELL);

	signals[SIGNAL_SWITCH_TO_DAY_VIEW] = g_signal_new (
		"switch-to-day-view",
		G_TYPE_FROM_CLASS (klass),
		G_SIGNAL_RUN_LAST,
		0, NULL, NULL,
		g_cclosure_marshal_VOID__VOID,
		G_TYPE_NONE, 0);

	signals[SIGNAL_OVERFLOW_SELECTION_CHANGED] = g_signal_new (
		"overflow-selection-changed",
		G_TYPE_FROM_CLASS (klass),
		G_SIGNAL_RUN_LAST,
		0, NULL, NULL,
		g_cclosure_marshal_VOID__VOID,
		G_TYPE_NONE, 0);

	signals[SIGNAL_ITEM_FOCUSED] = g_signal_new (
		"item-focused",
		G_TYPE_FROM_CLASS (klass),
		G_SIGNAL_RUN_LAST,
		0, NULL, NULL, NULL,
		G_TYPE_NONE, 2,
		E_TYPE_CAL_CLIENT, E_TYPE_CAL_COMPONENT);

	signals[SIGNAL_SUMMARY_EDITED] = g_signal_new (
		"summary-edited",
		G_TYPE_FROM_CLASS (klass),
		G_SIGNAL_RUN_LAST,
		0, NULL, NULL, NULL,
		G_TYPE_NONE, 3,
		E_TYPE_CAL_CLIENT, E_TYPE_CAL_COMPONENT, G_TYPE_STRING);

	signals[SIGNAL_OVERFLOW_POPOVER_CLOSED] = g_signal_new (
		"overflow-popover-closed",
		G_TYPE_FROM_CLASS (klass),
		G_SIGNAL_RUN_LAST,
		0, NULL, NULL,
		g_cclosure_marshal_VOID__VOID,
		G_TYPE_NONE, 0);
}

static void
day_cell_popover_switch_to_day_view_cb (EWeekViewDayPopover *popover,
					gpointer user_data)
{
	EWeekViewDayCell *self = user_data;

	g_signal_emit (self, signals[SIGNAL_SWITCH_TO_DAY_VIEW], 0);
}

static void
day_cell_popover_selection_changed_cb (EWeekViewDayPopover *popover,
				       gpointer user_data)
{
	EWeekViewDayCell *self = user_data;

	g_signal_emit (self, signals[SIGNAL_OVERFLOW_SELECTION_CHANGED], 0);
}

static void
day_cell_popover_closed_cb (GtkPopover *popover,
			    gpointer user_data)
{
	EWeekViewDayCell *self = user_data;

	g_signal_emit (self, signals[SIGNAL_OVERFLOW_POPOVER_CLOSED], 0);
}

GHashTable *
e_week_view_day_cell_dup_overflow_selected_events (EWeekViewDayCell *self)
{
	g_return_val_if_fail (E_IS_WEEK_VIEW_DAY_CELL (self), NULL);

	return e_week_view_day_popover_dup_selected_events (E_WEEK_VIEW_DAY_POPOVER (self->overflow_popover));
}

static void
day_cell_overflow_button_clicked_cb (GtkButton *button,
				     gpointer user_data)
{
	EWeekViewDayCell *self = user_data;
	ECalendarView *cal_view;
	ICalTimezone *zone;
	ICalTime *tt;
	gchar day_label[128];
	GPtrArray *popover_items;
	guint ii;

	cal_view = E_CALENDAR_VIEW (gtk_widget_get_ancestor (GTK_WIDGET (self), E_TYPE_CALENDAR_VIEW));
	zone = cal_view ? e_calendar_view_get_timezone (cal_view) : NULL;

	tt = i_cal_time_new_from_timet_with_zone (self->day_start, FALSE, zone);
	e_day_view_util_format_weekday_date (tt, FALSE, day_label, sizeof (day_label));
	g_clear_object (&tt);

	popover_items = g_ptr_array_new_with_free_func (e_week_view_day_popover_item_free);

	for (ii = 0; ii < self->items->len; ii++) {
		DayCellItem *src_item = g_ptr_array_index (self->items, ii);
		EWeekViewDayPopoverItem *item;

		item = g_new0 (EWeekViewDayPopoverItem, 1);
		item->client = g_object_ref (src_item->client);
		item->comp = g_object_ref (src_item->comp);

		g_ptr_array_add (popover_items, item);
	}

	e_week_view_day_popover_popup (E_WEEK_VIEW_DAY_POPOVER (self->overflow_popover),
		day_label, self->day_start, popover_items);
}

static gboolean
day_cell_overflow_button_key_press_cb (GtkWidget *button,
				       GdkEventKey *event,
				       gpointer user_data)
{
	if (event->keyval == GDK_KEY_space || event->keyval == GDK_KEY_KP_Space ||
	    event->keyval == GDK_KEY_Return || event->keyval == GDK_KEY_KP_Enter ||
	    event->keyval == GDK_KEY_ISO_Enter) {
		gtk_button_clicked (GTK_BUTTON (button));
		return GDK_EVENT_STOP;
	}

	return GDK_EVENT_PROPAGATE;
}

static void
week_view_day_cell_add_css (GtkStyleContext *context)
{
	GtkCssProvider *provider;

	provider = gtk_css_provider_new ();
	gtk_css_provider_load_from_data (provider,
		"label.e-week-view-day-cell-header.selected { color: @theme_selected_fg_color; }"
		"label.e-week-view-day-cell-week-number.selected { color: @theme_selected_fg_color; }"
		"button.e-week-view-day-cell-overflow { padding: 4px; min-height: 0; min-width: 0; font-size: smaller; }",
		-1, NULL);
	gtk_style_context_add_provider (context,
		GTK_STYLE_PROVIDER (provider),
		GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
	g_object_unref (provider);
}

static void
e_week_view_day_cell_init (EWeekViewDayCell *self)
{
	PangoAttrList *attr_list;

	self->items = g_ptr_array_new_with_free_func (day_cell_item_free);
	self->with_transparency = TRUE;

	gtk_widget_set_has_window (GTK_WIDGET (self), TRUE);
	gtk_widget_set_can_focus (GTK_WIDGET (self), TRUE);
	gtk_widget_add_events (GTK_WIDGET (self),
		GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
		GDK_POINTER_MOTION_MASK | GDK_LEAVE_NOTIFY_MASK | GDK_KEY_PRESS_MASK |
		GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);

	self->overlay = gtk_overlay_new ();
	gtk_widget_set_visible (self->overlay, TRUE);
	gtk_fixed_put (GTK_FIXED (self), self->overlay, 0, 0);

	self->inner_fixed = gtk_fixed_new ();
	gtk_widget_set_visible (self->inner_fixed, TRUE);
	gtk_container_add (GTK_CONTAINER (self->overlay), self->inner_fixed);

	self->header = gtk_label_new (NULL);
	g_object_set (self->header,
		"visible", TRUE,
		"xalign", 1.0,
		"yalign", 0.5,
		"ellipsize", PANGO_ELLIPSIZE_END,
		"margin", E_WEEK_VIEW_DAY_CELL_HEADER_MARGIN,
		NULL);
	gtk_style_context_add_class (gtk_widget_get_style_context (self->header), "e-week-view-day-cell-header");
	week_view_day_cell_add_css (gtk_widget_get_style_context (self->header));
	gtk_fixed_put (GTK_FIXED (self->inner_fixed), self->header, 0, 0);

	self->week_number_label = gtk_label_new (NULL);

	attr_list = pango_attr_list_new ();
	pango_attr_list_insert (attr_list, pango_attr_font_features_new ("tnum=1"));

	g_object_set (self->week_number_label,
		"visible", FALSE,
		"xalign", 0.0,
		"yalign", 0.5,
		"ellipsize", PANGO_ELLIPSIZE_END,
		"attributes", attr_list,
		NULL);
	pango_attr_list_unref (attr_list);

	gtk_style_context_add_class (gtk_widget_get_style_context (self->week_number_label), "dim-label");
	gtk_style_context_add_class (gtk_widget_get_style_context (self->week_number_label), "e-week-view-day-cell-week-number");
	week_view_day_cell_add_css (gtk_widget_get_style_context (self->week_number_label));

	gtk_fixed_put (GTK_FIXED (self->inner_fixed), self->week_number_label, 0, 0);

	self->overflow_button = gtk_button_new ();
	g_object_set (self->overflow_button,
		"visible", FALSE,
		"can-focus", TRUE,
		"halign", GTK_ALIGN_END,
		"valign", GTK_ALIGN_END,
		"margin-end", 2,
		"margin-bottom", 2,
		NULL);
	gtk_style_context_add_class (gtk_widget_get_style_context (self->overflow_button), "e-week-view-day-cell-overflow");
	week_view_day_cell_add_css (gtk_widget_get_style_context (self->overflow_button));
	g_signal_connect (self->overflow_button, "clicked",
		G_CALLBACK (day_cell_overflow_button_clicked_cb), self);
	g_signal_connect (self->overflow_button, "key-press-event",
		G_CALLBACK (day_cell_overflow_button_key_press_cb), NULL);
	gtk_overlay_add_overlay (GTK_OVERLAY (self->overlay), self->overflow_button);

	gtk_widget_set_visible (GTK_WIDGET (self), TRUE);
}

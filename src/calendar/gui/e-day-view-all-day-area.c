/*
 * SPDX-FileCopyrightText: (C) 2026 Red Hat (www.redhat.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "evolution-config.h"

#include <glib/gi18n-lib.h>
#include <gtk/gtk.h>

#include "e-util/e-util.h"
#include "e-cal-component-widget.h"
#include "e-calendar-view.h"
#include "ea-day-view-all-day-area.h"

#include "comp-util.h"
#include "e-day-view-all-day-area.h"

#define ALL_DAY_VISIBLE_ROWS 7.5
#define EVENT_SIDE_MARGIN 3

/**
 * SECTION: e-day-view-all-day-area
 * @include: calendar/gui/e-day-view-all-day-area.h
 * @short_description: the all-day event area of an #EDayView
 *
 * The #EDayViewAllDayArea shows whole-day components spanning the days
 * currently shown by its owning #EDayView, placing each component into
 * a single widget spanning the grid columns of the days it covers.
 *
 * The object is not thread-safe, it's meant to be used only from
 * the main/GUI thread.
 *
 * Since: 3.64
 **/

struct _EDayViewAllDayArea {
	GtkEventBox parent;

	ESourceRegistry *registry;
	GtkAdjustment *hadjustment;
	ECalComponentBag *bag;
	GSettings *settings;
	gulong settings_changed_id;
	GtkWidget *scrolled;
	GtkWidget *background_box;
	GtkWidget *grid;
	GPtrArray *day_spacers; /* GtkWidget *, not owned */
	guint n_days;
	time_t *day_starts;
	time_t *day_ends;
	ICalTimezone *zone;
	GPtrArray *ordered_items; /* ECalComponentBagItem *, not owned */
	gboolean editable;
	gboolean show_icons;
	gboolean with_transparency;
	gboolean has_selected_event;
	gint drag_target_day_index;

	/* A transient, not-bag-tracked widget shown as the last event of a day
	 * while a timed event is being dragged over it, to preview it becoming
	 * an all-day event if dropped there. */
	GtkWidget *dnd_preview_widget;
	GtkWidget *dnd_preview_container;
	gint dnd_preview_day_index;

	struct _selection {
		gboolean active;
		gint anchor_day_index;
		gint start_day_index;
		gint end_day_index;
	} selection;
};

G_DEFINE_TYPE (EDayViewAllDayArea, e_day_view_all_day_area, GTK_TYPE_EVENT_BOX)

enum {
	PROP_0,
	PROP_HADJUSTMENT,
	PROP_EDITABLE,
	PROP_SHOW_ICONS,
	PROP_WITH_TRANSPARENCY,
	N_PROPS
};

static GParamSpec *properties[N_PROPS] = { NULL, };

enum {
	SIGNAL_SELECTION_CHANGED,
	SIGNAL_SUMMARY_EDITED,
	N_SIGNALS
};

static guint signals[N_SIGNALS] = { 0, };

#define E_TYPE_DAY_VIEW_ALL_DAY_ITEM_CLIP e_day_view_all_day_item_clip_get_type ()

G_DECLARE_FINAL_TYPE (EDayViewAllDayItemClip, e_day_view_all_day_item_clip, E, DAY_VIEW_ALL_DAY_ITEM_CLIP, GtkBin)

struct _EDayViewAllDayItemClip {
	GtkBin parent;
};

G_DEFINE_TYPE (EDayViewAllDayItemClip, e_day_view_all_day_item_clip, GTK_TYPE_BIN)

static void
e_day_view_all_day_item_clip_get_preferred_width (G_GNUC_UNUSED GtkWidget *widget,
						  gint *out_minimum,
						  gint *out_natural)
{
	*out_minimum = 0;
	*out_natural = 0;
}

static void
e_day_view_all_day_item_clip_get_preferred_width_for_height (G_GNUC_UNUSED GtkWidget *widget,
							     G_GNUC_UNUSED gint height,
							     gint *out_minimum,
							     gint *out_natural)
{
	*out_minimum = 0;
	*out_natural = 0;
}

static void
e_day_view_all_day_item_clip_class_init (EDayViewAllDayItemClipClass *klass)
{
	GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

	widget_class->get_preferred_width = e_day_view_all_day_item_clip_get_preferred_width;
	widget_class->get_preferred_width_for_height = e_day_view_all_day_item_clip_get_preferred_width_for_height;
}

static void
e_day_view_all_day_item_clip_init (G_GNUC_UNUSED EDayViewAllDayItemClip *self)
{
}

typedef struct _ItemData {
	GtkWidget *widget; /* (owned) ECalComponentWidget * */
	GtkWidget *container; /* (owned) EDayViewAllDayItemClip * */
	gboolean attached;
	gint first_day_index;
	gint n_days_span;
} ItemData;

static gpointer
item_data_copy (gpointer ptr)
{
	ItemData *src = ptr, *des = NULL;

	if (src) {
		des = g_new0 (ItemData, 1);
		des->widget = src->widget ? g_object_ref (src->widget) : NULL;
		des->container = src->container ? g_object_ref (src->container) : NULL;
		des->attached = src->attached;
		des->first_day_index = src->first_day_index;
		des->n_days_span = src->n_days_span;
	}

	return des;
}

static void
item_data_free (gpointer ptr)
{
	ItemData *idata = ptr;

	if (idata) {
		g_clear_object (&idata->container);
		g_clear_object (&idata->widget);
		g_free (idata);
	}
}

static gboolean
e_day_view_all_day_area_compute_day_range (EDayViewAllDayArea *self,
					   ECalComponentBagItem *item,
					   gint *out_first_day_index,
					   gint *out_n_days_span)
{
	GSettings *settings;
	gboolean show_partial_days;
	time_t item_end;
	gint first_day_index = -1, last_day_index = -1;
	guint ii;

	item_end = item->start + ((time_t) item->duration_minutes) * 60;

	for (ii = 0; ii < self->n_days; ii++) {
		if (item->start <= self->day_starts[ii] && item_end >= self->day_ends[ii]) {
			if (first_day_index < 0)
				first_day_index = (gint) ii;
			last_day_index = (gint) ii;
		}
	}

	if (first_day_index < 0)
		return FALSE;

	settings = e_util_ref_settings ("org.gnome.evolution.calendar");
	show_partial_days = g_settings_get_boolean (settings, "day-view-show-all-day-partial-days");
	g_clear_object (&settings);

	if (show_partial_days) {
		while (first_day_index > 0 && item->start < self->day_ends[first_day_index - 1])
			first_day_index--;

		while (last_day_index + 1 < (gint) self->n_days && item_end > self->day_starts[last_day_index + 1])
			last_day_index++;
	}

	*out_first_day_index = first_day_index;
	*out_n_days_span = last_day_index - first_day_index + 1;

	return TRUE;
}

static void
e_day_view_all_day_area_place_item (EDayViewAllDayArea *self,
				    ECalComponentBagItem *item)
{
	ItemData *idata = item->user_data;
	gint first_day_index, n_days_span;

	if (!idata || !idata->container)
		return;

	if (!e_day_view_all_day_area_compute_day_range (self, item, &first_day_index, &n_days_span)) {
		if (idata->attached) {
			gtk_container_remove (GTK_CONTAINER (self->grid), idata->container);
			idata->attached = FALSE;
		}

		idata->first_day_index = -1;
		idata->n_days_span = 0;

		return;
	}

	if (!idata->attached) {
		gtk_grid_attach (GTK_GRID (self->grid), idata->container,
			first_day_index, (gint) (1 + item->span_index), n_days_span, 1);
		gtk_widget_show (idata->container);
		idata->attached = TRUE;
	} else {
		gtk_container_child_set (GTK_CONTAINER (self->grid), idata->container,
			"left-attach", first_day_index,
			"top-attach", (gint) (1 + item->span_index),
			"width", n_days_span,
			"height", 1,
			NULL);
	}

	idata->first_day_index = first_day_index;
	idata->n_days_span = n_days_span;
}

static gint
e_day_view_all_day_area_compare_items (gconstpointer aa,
				       gconstpointer bb)
{
	ECalComponentBagItem *item_a = *(ECalComponentBagItem * const *) aa;
	ECalComponentBagItem *item_b = *(ECalComponentBagItem * const *) bb;

	if (item_a->start != item_b->start)
		return item_a->start < item_b->start ? -1 : 1;

	if (item_a->span_index != item_b->span_index)
		return item_a->span_index < item_b->span_index ? -1 : 1;

	return g_strcmp0 (item_a->uid, item_b->uid);
}

static gboolean
e_day_view_all_day_area_collect_items_cb (ECalComponentBag *bag,
					  ECalComponentBagItem *item,
					  gpointer user_data)
{
	GPtrArray *all_items = user_data;

	g_ptr_array_add (all_items, item);

	return TRUE;
}

static void
e_day_view_all_day_area_rebuild_ordered_items (EDayViewAllDayArea *self)
{
	if (!self->ordered_items)
		self->ordered_items = g_ptr_array_new ();
	else
		g_ptr_array_set_size (self->ordered_items, 0);

	e_cal_component_bag_foreach (self->bag, e_day_view_all_day_area_collect_items_cb, self->ordered_items);

	g_ptr_array_sort (self->ordered_items, e_day_view_all_day_area_compare_items);
}

static void
e_day_view_all_day_area_comp_widget_summary_edited_cb (ECalComponentWidget *comp_widget,
						       const gchar *new_summary,
						       gpointer user_data)
{
	EDayViewAllDayArea *self = user_data;

	g_signal_emit (self, signals[SIGNAL_SUMMARY_EDITED], 0,
		e_cal_component_widget_get_client (comp_widget),
		e_cal_component_widget_get_component (comp_widget),
		new_summary);
}

static gint
e_day_view_all_day_area_get_row_height (EDayViewAllDayArea *self)
{
	gint row_height = 0;
	guint ii;

	if (!self->ordered_items)
		return row_height;

	for (ii = 0; ii < self->ordered_items->len; ii++) {
		ECalComponentBagItem *item = g_ptr_array_index (self->ordered_items, ii);
		ItemData *idata = item->user_data;
		gint height = 0;

		if (!idata || !idata->attached || !idata->widget)
			continue;

		gtk_widget_get_preferred_height (idata->widget, NULL, &height);

		if (height > row_height)
			row_height = height;
	}

	return row_height;
}

/* leave some breathing room below the last row, instead of hugging it tight */
static void
e_day_view_all_day_area_update_spacing (EDayViewAllDayArea *self)
{
	gint row_height, max_height, margin_bottom = 0;

	gtk_widget_set_margin_bottom (self->grid, 0);

	row_height = e_day_view_all_day_area_get_row_height (self);

	if (row_height > 0) {
		max_height = (gint) (row_height * ALL_DAY_VISIBLE_ROWS);
		margin_bottom = row_height / 2;

		gtk_scrolled_window_set_max_content_height (GTK_SCROLLED_WINDOW (self->scrolled), max_height);
	}

	gtk_widget_set_margin_bottom (self->grid, margin_bottom);
}

static void
e_day_view_all_day_area_bag_added_cb (ECalComponentBag *bag,
				      ECalComponentBagItem *item,
				      gpointer user_data)
{
	EDayViewAllDayArea *self = user_data;
	ItemData *idata;

	idata = g_new0 (ItemData, 1);
	idata->widget = g_object_ref_sink (e_cal_component_widget_new (item->client, item->comp, self->registry));
	e_cal_component_widget_set_time_visible (E_CAL_COMPONENT_WIDGET (idata->widget), FALSE);
	e_cal_component_widget_set_editable (E_CAL_COMPONENT_WIDGET (idata->widget), self->editable);
	e_cal_component_widget_set_show_icons (E_CAL_COMPONENT_WIDGET (idata->widget), self->show_icons);
	e_cal_component_widget_set_with_transparency (E_CAL_COMPONENT_WIDGET (idata->widget), self->with_transparency);
	g_signal_connect_object (idata->widget, "summary-edited",
		G_CALLBACK (e_day_view_all_day_area_comp_widget_summary_edited_cb), self, 0);
	g_object_set (idata->widget,
		"valign", GTK_ALIGN_START,
		"vexpand", FALSE,
		NULL);
	gtk_widget_set_margin_start (idata->widget, EVENT_SIDE_MARGIN);
	gtk_widget_set_margin_end (idata->widget, EVENT_SIDE_MARGIN);

	idata->container = g_object_ref_sink (g_object_new (E_TYPE_DAY_VIEW_ALL_DAY_ITEM_CLIP, NULL));
	gtk_widget_show (idata->widget);
	gtk_container_add (GTK_CONTAINER (idata->container), idata->widget);
	gtk_widget_show (idata->container);

	e_cal_component_bag_item_set_user_data (item, idata, item_data_copy, item_data_free);

	e_day_view_all_day_area_place_item (self, item);

	e_day_view_all_day_area_rebuild_ordered_items (self);

	e_day_view_all_day_area_update_spacing (self);
}

static void
e_day_view_all_day_area_bag_removed_cb (ECalComponentBag *bag,
					GPtrArray *items, /* ECalComponentBagItem * */
					gpointer user_data)
{
	EDayViewAllDayArea *self = user_data;
	guint ii;

	for (ii = 0; ii < items->len; ii++) {
		ECalComponentBagItem *item = g_ptr_array_index (items, ii);
		ItemData *idata = item->user_data;

		if (idata) {
			if (idata->widget && e_cal_component_widget_is_editing (E_CAL_COMPONENT_WIDGET (idata->widget)))
				e_cal_component_widget_cancel_editing (E_CAL_COMPONENT_WIDGET (idata->widget));

			if (idata->container)
				gtk_widget_destroy (idata->container);
			g_clear_object (&idata->container);
			g_clear_object (&idata->widget);
			idata->attached = FALSE;
		}
	}

	e_day_view_all_day_area_rebuild_ordered_items (self);

	e_day_view_all_day_area_update_spacing (self);
}

static void
e_day_view_all_day_area_bag_item_changed_cb (ECalComponentBag *bag,
					     ECalComponentBagItem *item,
					     gpointer user_data)
{
	EDayViewAllDayArea *self = user_data;
	ItemData *idata = item->user_data;

	g_return_if_fail (idata != NULL);

	if (e_cal_component_widget_is_editing (E_CAL_COMPONENT_WIDGET (idata->widget)))
		e_cal_component_widget_cancel_editing (E_CAL_COMPONENT_WIDGET (idata->widget));

	e_cal_component_widget_update_component (E_CAL_COMPONENT_WIDGET (idata->widget), item->client, item->comp);

	e_day_view_all_day_area_place_item (self, item);

	e_day_view_all_day_area_rebuild_ordered_items (self);

	e_day_view_all_day_area_update_spacing (self);
}

static void
e_day_view_all_day_area_bag_span_changed_cb (ECalComponentBag *bag,
					     GPtrArray *items, /* ECalComponentBagItem * */
					     gpointer user_data)
{
	EDayViewAllDayArea *self = user_data;
	guint ii;

	for (ii = 0; ii < items->len; ii++) {
		ECalComponentBagItem *item = g_ptr_array_index (items, ii);

		e_day_view_all_day_area_place_item (self, item);
	}

	e_day_view_all_day_area_update_spacing (self);
}

static gboolean
e_day_view_all_day_area_reflow_foreach_cb (ECalComponentBag *bag,
					   ECalComponentBagItem *item,
					   gpointer user_data)
{
	EDayViewAllDayArea *self = user_data;

	e_day_view_all_day_area_place_item (self, item);

	return TRUE;
}

static void
e_day_view_all_day_area_settings_changed_cb (GSettings *settings,
					     const gchar *key,
					     gpointer user_data)
{
	EDayViewAllDayArea *self = user_data;

	e_cal_component_bag_foreach (self->bag, e_day_view_all_day_area_reflow_foreach_cb, self);

	e_day_view_all_day_area_update_spacing (self);
}

static gboolean
e_day_view_all_day_area_apply_editable_cb (ECalComponentBag *bag,
					   ECalComponentBagItem *item,
					   gpointer user_data)
{
	EDayViewAllDayArea *self = user_data;
	ItemData *idata = item->user_data;

	if (idata && idata->widget)
		e_cal_component_widget_set_editable (E_CAL_COMPONENT_WIDGET (idata->widget), self->editable);

	return TRUE;
}

static GtkWidget *
e_day_view_all_day_area_child_widget_at (GtkContainer *container,
					 gint xx,
					 gint yy)
{
	GList *children, *link;
	GtkWidget *found = NULL;

	children = gtk_container_get_children (container);

	for (link = children; link; link = g_list_next (link)) {
		GtkWidget *child = link->data;
		GtkWidget *comp_widget;
		GtkAllocation allocation;

		comp_widget = E_IS_DAY_VIEW_ALL_DAY_ITEM_CLIP (child) ? gtk_bin_get_child (GTK_BIN (child)) : child;

		if (!E_IS_CAL_COMPONENT_WIDGET (comp_widget))
			continue;

		gtk_widget_get_allocation (child, &allocation);

		if (xx >= allocation.x && xx < allocation.x + allocation.width &&
		    yy >= allocation.y && yy < allocation.y + allocation.height) {
			found = comp_widget;
			break;
		}
	}

	/* the ".selected" indication is drawn outside the widget's own
	 * allocation; let it still count as hitting the widget */
	if (!found) {
		for (link = children; link; link = g_list_next (link)) {
			GtkWidget *child = link->data;
			GtkWidget *comp_widget;
			GtkAllocation allocation;

			comp_widget = E_IS_DAY_VIEW_ALL_DAY_ITEM_CLIP (child) ? gtk_bin_get_child (GTK_BIN (child)) : child;

			if (!E_IS_CAL_COMPONENT_WIDGET (comp_widget) ||
			    !e_cal_component_widget_get_selected (E_CAL_COMPONENT_WIDGET (comp_widget)))
				continue;

			gtk_widget_get_allocation (child, &allocation);

			if (xx >= allocation.x && xx < allocation.x + allocation.width &&
			    yy >= allocation.y - E_CAL_COMPONENT_WIDGET_SELECTION_SHADOW_SIZE &&
			    yy < allocation.y + allocation.height + E_CAL_COMPONENT_WIDGET_SELECTION_SHADOW_SIZE) {
				found = comp_widget;
				break;
			}
		}
	}

	g_list_free (children);

	return found;
}

static void
e_day_view_all_day_area_step_selection (EDayViewAllDayArea *self,
					gint sign,
					gboolean extend)
{
	gint last_day_index = (gint) self->n_days - 1;
	gint anchor, cursor, new_cursor, new_anchor;

	if (last_day_index < 0)
		return;

	if (!self->selection.active) {
		self->selection.active = TRUE;
		self->selection.anchor_day_index = 0;
		self->selection.start_day_index = 0;
		self->selection.end_day_index = 0;
	}

	anchor = self->selection.anchor_day_index;
	cursor = (anchor == self->selection.start_day_index) ?
		self->selection.end_day_index : self->selection.start_day_index;

	new_cursor = CLAMP (cursor + sign, 0, last_day_index);
	new_anchor = extend ? anchor : new_cursor;

	self->selection.anchor_day_index = new_anchor;
	self->selection.start_day_index = MIN (new_anchor, new_cursor);
	self->selection.end_day_index = MAX (new_anchor, new_cursor);

	gtk_widget_queue_draw (GTK_WIDGET (self));
	g_signal_emit (self, signals[SIGNAL_SELECTION_CHANGED], 0);
}

static void
e_day_view_all_day_area_jump_selection (EDayViewAllDayArea *self,
					gboolean to_end,
					gboolean extend)
{
	gint last_day_index = (gint) self->n_days - 1;
	gint anchor, new_cursor, new_anchor;

	if (last_day_index < 0)
		return;

	if (!self->selection.active) {
		self->selection.active = TRUE;
		self->selection.anchor_day_index = 0;
		self->selection.start_day_index = 0;
		self->selection.end_day_index = 0;
	}

	anchor = self->selection.anchor_day_index;
	new_cursor = to_end ? last_day_index : 0;
	new_anchor = extend ? anchor : new_cursor;

	self->selection.anchor_day_index = new_anchor;
	self->selection.start_day_index = MIN (new_anchor, new_cursor);
	self->selection.end_day_index = MAX (new_anchor, new_cursor);

	gtk_widget_queue_draw (GTK_WIDGET (self));
	g_signal_emit (self, signals[SIGNAL_SELECTION_CHANGED], 0);
}

static gboolean
e_day_view_all_day_area_key_press_event (GtkWidget *widget,
					 GdkEventKey *event)
{
	EDayViewAllDayArea *self = E_DAY_VIEW_ALL_DAY_AREA (widget);
	gboolean extend = (event->state & GDK_SHIFT_MASK) != 0;

	if (gtk_container_get_focus_child (GTK_CONTAINER (self)) == NULL) {
		switch (event->keyval) {
		case GDK_KEY_Left:
			e_day_view_all_day_area_step_selection (self, gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL ? 1 : -1, extend);
			return GDK_EVENT_STOP;
		case GDK_KEY_Right:
			e_day_view_all_day_area_step_selection (self, gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL ? -1 : 1, extend);
			return GDK_EVENT_STOP;
		case GDK_KEY_Home:
			e_day_view_all_day_area_jump_selection (self, FALSE, extend);
			return GDK_EVENT_STOP;
		case GDK_KEY_End:
			e_day_view_all_day_area_jump_selection (self, TRUE, extend);
			return GDK_EVENT_STOP;
		default:
			break;
		}
	}

	return GTK_WIDGET_CLASS (e_day_view_all_day_area_parent_class)->key_press_event (widget, event);
}

static gboolean
e_day_view_all_day_area_draw (GtkWidget *widget,
			      cairo_t *cr)
{
	EDayViewAllDayArea *self = E_DAY_VIEW_ALL_DAY_AREA (widget);
	GdkRGBA bg_rgba, dark_rgba;
	gint width, height;

	width = gtk_widget_get_allocated_width (widget);
	height = gtk_widget_get_allocated_height (widget);

	e_utils_get_theme_color (widget, "theme_bg_color", E_UTILS_DEFAULT_THEME_BG_COLOR, &bg_rgba);
	e_utils_shade_color (&bg_rgba, &dark_rgba, E_UTILS_DARKNESS_MULT);

	cairo_save (cr);
	gdk_cairo_set_source_rgba (cr, &dark_rgba);
	cairo_rectangle (cr, 0, 0, width, height);
	cairo_fill (cr);
	cairo_restore (cr);

	if (self->selection.active && self->day_spacers &&
	    self->selection.start_day_index >= 0 &&
	    (guint) self->selection.end_day_index < self->day_spacers->len) {
		GtkWidget *start_spacer = g_ptr_array_index (self->day_spacers, self->selection.start_day_index);
		GtkWidget *end_spacer = g_ptr_array_index (self->day_spacers, self->selection.end_day_index);
		GtkAllocation end_alloc;
		gint start_x = 0, start_y = 0, end_x = 0, end_y = 0;

		gtk_widget_get_allocation (end_spacer, &end_alloc);

		if (gtk_widget_translate_coordinates (start_spacer, widget, 0, 0, &start_x, &start_y) &&
		    gtk_widget_translate_coordinates (end_spacer, widget, end_alloc.width, 0, &end_x, &end_y) &&
		    end_x > start_x) {
			GdkRGBA sel_rgba;

			e_utils_get_selected_bg_color (widget,
				gtk_widget_has_focus (widget) && !self->has_selected_event, &sel_rgba);

			cairo_save (cr);
			gdk_cairo_set_source_rgba (cr, &sel_rgba);
			cairo_rectangle (cr, start_x, 0, end_x - start_x, height);
			cairo_fill (cr);
			cairo_restore (cr);
		}
	}

	if (self->drag_target_day_index >= 0 && self->day_spacers &&
	    (guint) self->drag_target_day_index < self->day_spacers->len) {
		GtkWidget *spacer = g_ptr_array_index (self->day_spacers, self->drag_target_day_index);
		GtkAllocation allocation;
		gint tx = 0, ty = 0;

		gtk_widget_get_allocation (spacer, &allocation);

		if (gtk_widget_translate_coordinates (spacer, widget, 0, 0, &tx, &ty)) {
			GtkStyleContext *style_context = gtk_widget_get_style_context (widget);

			cairo_save (cr);
			gtk_render_focus (style_context, cr, tx, 0, allocation.width, height);
			cairo_restore (cr);
		}
	}

	return GTK_WIDGET_CLASS (e_day_view_all_day_area_parent_class)->draw (widget, cr);
}

static gboolean
e_day_view_all_day_area_scroll_event (GtkWidget *widget,
				      GdkEventScroll *event)
{
	EDayViewAllDayArea *self = E_DAY_VIEW_ALL_DAY_AREA (widget);

	return gtk_widget_event (self->scrolled, (GdkEvent *) event);
}

static void
e_day_view_all_day_area_set_property (GObject *object,
				      guint prop_id,
				      const GValue *value,
				      GParamSpec *pspec)
{
	EDayViewAllDayArea *self = E_DAY_VIEW_ALL_DAY_AREA (object);

	switch (prop_id) {
	case PROP_HADJUSTMENT:
		self->hadjustment = g_value_dup_object (value);
		break;
	case PROP_EDITABLE:
		e_day_view_all_day_area_set_editable (self, g_value_get_boolean (value));
		break;
	case PROP_SHOW_ICONS:
		e_day_view_all_day_area_set_show_icons (self, g_value_get_boolean (value));
		break;
	case PROP_WITH_TRANSPARENCY:
		e_day_view_all_day_area_set_with_transparency (self, g_value_get_boolean (value));
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
		break;
	}
}

static void
e_day_view_all_day_area_get_property (GObject *object,
				      guint prop_id,
				      GValue *value,
				      GParamSpec *pspec)
{
	EDayViewAllDayArea *self = E_DAY_VIEW_ALL_DAY_AREA (object);

	switch (prop_id) {
	case PROP_HADJUSTMENT:
		g_value_set_object (value, self->hadjustment);
		break;
	case PROP_EDITABLE:
		g_value_set_boolean (value, e_day_view_all_day_area_get_editable (self));
		break;
	case PROP_SHOW_ICONS:
		g_value_set_boolean (value, e_day_view_all_day_area_get_show_icons (self));
		break;
	case PROP_WITH_TRANSPARENCY:
		g_value_set_boolean (value, e_day_view_all_day_area_get_with_transparency (self));
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
		break;
	}
}

static void
e_day_view_all_day_area_dispose (GObject *object)
{
	EDayViewAllDayArea *self = E_DAY_VIEW_ALL_DAY_AREA (object);

	if (self->dnd_preview_container)
		gtk_widget_destroy (self->dnd_preview_container);
	g_clear_object (&self->dnd_preview_container);
	g_clear_object (&self->dnd_preview_widget);
	g_clear_object (&self->bag);

	if (self->settings_changed_id) {
		g_signal_handler_disconnect (self->settings, self->settings_changed_id);
		self->settings_changed_id = 0;
	}
	g_clear_object (&self->settings);

	g_clear_object (&self->hadjustment);
	g_clear_object (&self->registry);
	g_clear_object (&self->zone);
	g_clear_pointer (&self->ordered_items, g_ptr_array_unref);
	g_clear_pointer (&self->day_spacers, g_ptr_array_unref);

	G_OBJECT_CLASS (e_day_view_all_day_area_parent_class)->dispose (object);
}

static void
e_day_view_all_day_area_finalize (GObject *object)
{
	EDayViewAllDayArea *self = E_DAY_VIEW_ALL_DAY_AREA (object);

	g_clear_pointer (&self->day_starts, g_free);
	g_clear_pointer (&self->day_ends, g_free);

	G_OBJECT_CLASS (e_day_view_all_day_area_parent_class)->finalize (object);
}

static void
e_day_view_all_day_area_constructed (GObject *object)
{
	EDayViewAllDayArea *self = E_DAY_VIEW_ALL_DAY_AREA (object);

	G_OBJECT_CLASS (e_day_view_all_day_area_parent_class)->constructed (object);

	self->background_box = gtk_event_box_new ();
	gtk_container_add (GTK_CONTAINER (self->background_box), self->grid);
	gtk_widget_show (self->background_box);

	self->scrolled = gtk_scrolled_window_new (self->hadjustment, NULL);
	gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (self->scrolled), GTK_POLICY_EXTERNAL, GTK_POLICY_AUTOMATIC);
	gtk_scrolled_window_set_propagate_natural_height (GTK_SCROLLED_WINDOW (self->scrolled), TRUE);
	gtk_container_add (GTK_CONTAINER (self->scrolled), self->background_box);
	gtk_widget_show (self->scrolled);

	gtk_container_add (GTK_CONTAINER (self), self->scrolled);
}

static void
e_day_view_all_day_area_class_init (EDayViewAllDayAreaClass *klass)
{
	GObjectClass *object_class;
	GtkWidgetClass *widget_class;

	object_class = G_OBJECT_CLASS (klass);
	object_class->constructed = e_day_view_all_day_area_constructed;
	object_class->set_property = e_day_view_all_day_area_set_property;
	object_class->get_property = e_day_view_all_day_area_get_property;
	object_class->dispose = e_day_view_all_day_area_dispose;
	object_class->finalize = e_day_view_all_day_area_finalize;

	widget_class = GTK_WIDGET_CLASS (klass);
	widget_class->key_press_event = e_day_view_all_day_area_key_press_event;
	widget_class->draw = e_day_view_all_day_area_draw;
	widget_class->scroll_event = e_day_view_all_day_area_scroll_event;

	/**
	 * EDayViewAllDayArea:hadjustment:
	 *
	 * The #GtkAdjustment to use for horizontal scrolling, shared with
	 * the day columns of the owning #EDayView, so both stay in sync.
	 *
	 * Since: 3.64
	 **/
	properties[PROP_HADJUSTMENT] = g_param_spec_object ("hadjustment", NULL, NULL,
		GTK_TYPE_ADJUSTMENT,
		G_PARAM_READWRITE |
		G_PARAM_CONSTRUCT_ONLY |
		G_PARAM_STATIC_STRINGS);

	/**
	 * EDayViewAllDayArea:editable:
	 *
	 * Whether a click on an already-selected/focused component shown
	 * in the @self can turn it into direct editing of its summary.
	 *
	 * Since: 3.64
	 **/
	properties[PROP_EDITABLE] = g_param_spec_boolean ("editable", NULL, NULL,
		FALSE,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	/**
	 * EDayViewAllDayArea:show-icons:
	 *
	 * Whether the component widgets shown in the @self should display
	 * icons with the component properties.
	 *
	 * Since: 3.64
	 **/
	properties[PROP_SHOW_ICONS] = g_param_spec_boolean ("show-icons", NULL, NULL,
		FALSE,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	/**
	 * EDayViewAllDayArea:with-transparency:
	 *
	 * Whether to draw components marked as free with transparency.
	 *
	 * Since: 3.64
	 **/
	properties[PROP_WITH_TRANSPARENCY] = g_param_spec_boolean ("with-transparency", NULL, NULL,
		TRUE,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	g_object_class_install_properties (object_class, N_PROPS, properties);

	/**
	 * EDayViewAllDayArea::selection-changed:
	 * @self: an #EDayViewAllDayArea
	 *
	 * Emitted when the user changes the selected day range with
	 * the mouse or the keyboard. Not emitted for
	 * e_day_view_all_day_area_set_selection().
	 *
	 * Since: 3.64
	 **/
	signals[SIGNAL_SELECTION_CHANGED] = g_signal_new ("selection-changed",
		G_TYPE_FROM_CLASS (klass),
		G_SIGNAL_RUN_LAST,
		0, NULL, NULL, NULL,
		G_TYPE_NONE, 0);

	/**
	 * EDayViewAllDayArea::summary-edited:
	 * @self: an #EDayViewAllDayArea
	 * @client: an #ECalClient of the edited component
	 * @comp: an #ECalComponent being edited
	 * @new_summary: the new summary text
	 *
	 * Emitted when the user finishes direct editing of a component
	 * summary with a non-empty, changed value. The @self does not save
	 * the change itself, it's up to the caller to do so.
	 *
	 * Since: 3.64
	 **/
	signals[SIGNAL_SUMMARY_EDITED] = g_signal_new ("summary-edited",
		G_TYPE_FROM_CLASS (klass),
		G_SIGNAL_RUN_LAST,
		0, NULL, NULL, NULL,
		G_TYPE_NONE, 3, E_TYPE_CAL_CLIENT, E_TYPE_CAL_COMPONENT, G_TYPE_STRING);

	gtk_widget_class_set_css_name (widget_class, "EDayViewAllDayArea");
	gtk_widget_class_set_accessible_type (widget_class, EA_TYPE_DAY_VIEW_ALL_DAY_AREA);
}

static void
e_day_view_all_day_area_init (EDayViewAllDayArea *self)
{
	gtk_widget_set_can_focus (GTK_WIDGET (self), TRUE);
	gtk_widget_add_events (GTK_WIDGET (self),
		GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK | GDK_LEAVE_NOTIFY_MASK);

	self->selection.anchor_day_index = -1;
	self->selection.start_day_index = -1;
	self->selection.end_day_index = -1;
	self->drag_target_day_index = -1;
	self->dnd_preview_day_index = -1;
	self->with_transparency = TRUE;

	self->grid = gtk_grid_new ();
	gtk_grid_set_row_spacing (GTK_GRID (self->grid), 0);
	gtk_grid_set_column_spacing (GTK_GRID (self->grid), 5);
	gtk_grid_set_column_homogeneous (GTK_GRID (self->grid), TRUE);
	gtk_widget_show (self->grid);

	self->bag = e_cal_component_bag_new ();
	e_cal_component_bag_set_use_whole_day (self->bag, TRUE);
	e_cal_component_bag_set_sort_func (self->bag,
		cal_comp_util_compare_bag_items, self->bag, NULL);
	g_signal_connect (self->bag, "added",
		G_CALLBACK (e_day_view_all_day_area_bag_added_cb), self);
	g_signal_connect (self->bag, "removed",
		G_CALLBACK (e_day_view_all_day_area_bag_removed_cb), self);
	g_signal_connect (self->bag, "item-changed",
		G_CALLBACK (e_day_view_all_day_area_bag_item_changed_cb), self);
	g_signal_connect (self->bag, "span-changed",
		G_CALLBACK (e_day_view_all_day_area_bag_span_changed_cb), self);

	self->settings = e_util_ref_settings ("org.gnome.evolution.calendar");
	self->settings_changed_id = g_signal_connect (self->settings, "changed::day-view-show-all-day-partial-days",
		G_CALLBACK (e_day_view_all_day_area_settings_changed_cb), self);
}

/**
 * e_day_view_all_day_area_new:
 * @registry: an #ESourceRegistry
 * @hadjustment: (nullable): a #GtkAdjustment to use for horizontal scrolling, or %NULL
 *
 * Creates a new #EDayViewAllDayArea.
 *
 * Returns: (transfer full): a new #EDayViewAllDayArea
 *
 * Since: 3.64
 **/
EDayViewAllDayArea *
e_day_view_all_day_area_new (ESourceRegistry *registry,
			     GtkAdjustment *hadjustment)
{
	EDayViewAllDayArea *self;

	g_return_val_if_fail (E_IS_SOURCE_REGISTRY (registry), NULL);

	self = g_object_new (E_TYPE_DAY_VIEW_ALL_DAY_AREA,
		"hadjustment", hadjustment,
		NULL);

	self->registry = g_object_ref (registry);

	return self;
}

/**
 * e_day_view_all_day_area_get_n_days:
 * @self: an #EDayViewAllDayArea
 *
 * Returns: how many days are currently shown by the @self, as
 *    previously set with e_day_view_all_day_area_set_days()
 *
 * Since: 3.64
 **/
guint
e_day_view_all_day_area_get_n_days (EDayViewAllDayArea *self)
{
	g_return_val_if_fail (E_IS_DAY_VIEW_ALL_DAY_AREA (self), 0);

	return self->n_days;
}

/**
 * e_day_view_all_day_area_set_days:
 * @self: an #EDayViewAllDayArea
 * @n_days: how many days are shown
 * @day_starts: (array length=n_days): the start time of each shown day
 * @day_ends: (array length=n_days): the end time of each shown day
 * @zone: (nullable): an #ICalTimezone to use for the time calculations
 *
 * Reconfigures the @self for the currently shown days. The @day_starts
 * and @day_ends do not need to be consecutive calendar days (eg. for a
 * work week with some days hidden); an item spanning a hidden day still
 * visually connects across the gap, because placement only ever looks
 * at the given, currently shown, days.
 *
 * Since: 3.64
 **/
void
e_day_view_all_day_area_set_days (EDayViewAllDayArea *self,
				  guint n_days,
				  const time_t *day_starts,
				  const time_t *day_ends,
				  ICalTimezone *zone)
{
	guint ii;

	g_return_if_fail (E_IS_DAY_VIEW_ALL_DAY_AREA (self));
	g_return_if_fail (n_days == 0 || (day_starts != NULL && day_ends != NULL));

	if (self->day_spacers) {
		for (ii = 0; ii < self->day_spacers->len; ii++)
			gtk_widget_destroy (g_ptr_array_index (self->day_spacers, ii));
		g_ptr_array_set_size (self->day_spacers, 0);
	} else {
		self->day_spacers = g_ptr_array_new ();
	}

	g_free (self->day_starts);
	g_free (self->day_ends);
	self->day_starts = g_new0 (time_t, n_days);
	self->day_ends = g_new0 (time_t, n_days);

	for (ii = 0; ii < n_days; ii++) {
		self->day_starts[ii] = day_starts[ii];
		self->day_ends[ii] = day_ends[ii];
	}

	self->n_days = n_days;

	for (ii = 0; ii < n_days; ii++) {
		GtkWidget *spacer = gtk_drawing_area_new ();

		gtk_widget_set_hexpand (spacer, TRUE);
		gtk_widget_set_size_request (spacer, -1, 0);
		gtk_widget_show (spacer);
		gtk_grid_attach (GTK_GRID (self->grid), spacer, (gint) ii, 0, 1, 1);
		g_ptr_array_add (self->day_spacers, spacer);
	}

	g_set_object (&self->zone, zone);
	e_cal_component_bag_set_timezone (self->bag, zone);

	e_cal_component_bag_foreach (self->bag, e_day_view_all_day_area_reflow_foreach_cb, self);

	if (self->selection.active) {
		gint last_day_index = (gint) n_days - 1;

		if (last_day_index < 0) {
			self->selection.active = FALSE;
		} else {
			self->selection.start_day_index = CLAMP (self->selection.start_day_index, 0, last_day_index);
			self->selection.end_day_index = CLAMP (self->selection.end_day_index, 0, last_day_index);
			self->selection.anchor_day_index = CLAMP (self->selection.anchor_day_index, 0, last_day_index);
		}
	}

	gtk_widget_queue_draw (GTK_WIDGET (self));
}

/**
 * e_day_view_all_day_area_bind_column_size_group:
 * @self: an #EDayViewAllDayArea
 * @day_index: index of the day to bind, within the range last set with e_day_view_all_day_area_set_days()
 * @size_group: a #GtkSizeGroup to add the day's spacer widget into
 *
 * Adds the internal spacer widget tracking the width of the @day_index-th
 * shown day into @size_group, so the @self stays width-synchronized with
 * whatever else shares the @size_group (eg. the day's header and hourly
 * column).
 *
 * Since: 3.64
 **/
void
e_day_view_all_day_area_bind_column_size_group (EDayViewAllDayArea *self,
						guint day_index,
						GtkSizeGroup *size_group)
{
	g_return_if_fail (E_IS_DAY_VIEW_ALL_DAY_AREA (self));
	g_return_if_fail (GTK_IS_SIZE_GROUP (size_group));
	g_return_if_fail (self->day_spacers != NULL);
	g_return_if_fail (day_index < self->day_spacers->len);

	gtk_size_group_add_widget (size_group, g_ptr_array_index (self->day_spacers, day_index));
}

/**
 * e_day_view_all_day_area_set_column_margin:
 * @self: an #EDayViewAllDayArea
 * @margin: a margin to set at the end of the day columns, in pixels
 *
 * Sets the margin at the end of the internal day columns, to keep
 * the columns aligned with a day view doing the same with them.
 *
 * Since: 3.64
 **/
void
e_day_view_all_day_area_set_column_margin (EDayViewAllDayArea *self,
					   gint margin)
{
	g_return_if_fail (E_IS_DAY_VIEW_ALL_DAY_AREA (self));

	gtk_widget_set_margin_end (self->grid, margin);
}

/**
 * e_day_view_all_day_area_add_component:
 * @self: an #EDayViewAllDayArea
 * @client: an #ECalClient the @comp belongs to
 * @comp: an #ECalComponent to add
 *
 * Adds or updates a whole-day @comp in the @self.
 *
 * Since: 3.64
 **/
void
e_day_view_all_day_area_add_component (EDayViewAllDayArea *self,
				       ECalClient *client,
				       ECalComponent *comp)
{
	g_return_if_fail (E_IS_DAY_VIEW_ALL_DAY_AREA (self));

	e_cal_component_bag_add (self->bag, client, comp);
}

/**
 * e_day_view_all_day_area_remove_component:
 * @self: an #EDayViewAllDayArea
 * @client: an #ECalClient the component belongs to
 * @uid: a UID of the component to remove
 * @rid: (nullable): an optional recurrence ID of the component to remove
 *
 * Removes a component from the @self, if it's shown there at all.
 *
 * Since: 3.64
 **/
void
e_day_view_all_day_area_remove_component (EDayViewAllDayArea *self,
					  ECalClient *client,
					  const gchar *uid,
					  const gchar *rid)
{
	g_return_if_fail (E_IS_DAY_VIEW_ALL_DAY_AREA (self));

	e_cal_component_bag_remove (self->bag, client, uid, rid);
}

/**
 * e_day_view_all_day_area_get_ordered_items:
 * @self: an #EDayViewAllDayArea
 *
 * Gets the components shown in the @self, in their chronological order.
 *
 * Returns: (transfer none) (element-type ECalComponentBagItem): an array
 *    of the ordered items currently shown in the @self; it is valid only
 *    until the next main loop iteration, the @self can change it on any
 *    component add/remove/change
 *
 * Since: 3.64
 **/
GPtrArray *
e_day_view_all_day_area_get_ordered_items (EDayViewAllDayArea *self)
{
	g_return_val_if_fail (E_IS_DAY_VIEW_ALL_DAY_AREA (self), NULL);

	if (!self->ordered_items)
		e_day_view_all_day_area_rebuild_ordered_items (self);

	return self->ordered_items;
}

/**
 * e_day_view_all_day_area_dup_day_items:
 * @self: an #EDayViewAllDayArea
 * @day_index: index of the day to get the items for
 *
 * Gets the components shown at the @day_index-th shown day, in their
 * chronological order. A component spanning multiple days is included
 * in the result of each of the days it spans.
 *
 * Returns: (transfer container) (element-type ECalComponentBagItem): an array
 *    of the ordered items shown at the @day_index-th shown day; free with
 *    g_ptr_array_unref() when no longer needed
 *
 * Since: 3.64
 **/
GPtrArray *
e_day_view_all_day_area_dup_day_items (EDayViewAllDayArea *self,
				       gint day_index)
{
	GPtrArray *all_items, *day_items;
	guint ii;

	g_return_val_if_fail (E_IS_DAY_VIEW_ALL_DAY_AREA (self), NULL);

	all_items = e_day_view_all_day_area_get_ordered_items (self);
	day_items = g_ptr_array_new ();

	for (ii = 0; all_items && ii < all_items->len; ii++) {
		ECalComponentBagItem *item = g_ptr_array_index (all_items, ii);
		ItemData *idata = item->user_data;

		if (idata && idata->attached && day_index >= idata->first_day_index &&
		    day_index < idata->first_day_index + idata->n_days_span)
			g_ptr_array_add (day_items, item);
	}

	return day_items;
}

/**
 * e_day_view_all_day_area_get_item_widget:
 * @item: an #ECalComponentBagItem, as returned by e_day_view_all_day_area_get_ordered_items()
 *
 * Gets the #ECalComponentWidget showing the @item.
 *
 * Returns: (transfer none) (nullable): the widget showing the @item, or %NULL
 *
 * Since: 3.64
 **/
GtkWidget *
e_day_view_all_day_area_get_item_widget (ECalComponentBagItem *item)
{
	ItemData *idata;

	g_return_val_if_fail (item != NULL, NULL);

	idata = item->user_data;

	return idata ? idata->widget : NULL;
}

/**
 * e_day_view_all_day_area_get_editable:
 * @self: an #EDayViewAllDayArea
 *
 * Returns: whether the @self is editable
 *
 * Since: 3.64
 **/
gboolean
e_day_view_all_day_area_get_editable (EDayViewAllDayArea *self)
{
	g_return_val_if_fail (E_IS_DAY_VIEW_ALL_DAY_AREA (self), FALSE);

	return self->editable;
}

/**
 * e_day_view_all_day_area_set_editable:
 * @self: an #EDayViewAllDayArea
 * @editable: whether the @self should be editable
 *
 * Sets whether a click on an already-selected/focused component shown
 * in the @self can turn it into direct editing of its summary. This has
 * no effect on the day-range selection, which is always available.
 *
 * Since: 3.64
 **/
void
e_day_view_all_day_area_set_editable (EDayViewAllDayArea *self,
				      gboolean editable)
{
	g_return_if_fail (E_IS_DAY_VIEW_ALL_DAY_AREA (self));

	editable = !!editable;

	if (self->editable == editable)
		return;

	self->editable = editable;

	e_cal_component_bag_foreach (self->bag, e_day_view_all_day_area_apply_editable_cb, self);

	g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_EDITABLE]);
}

/**
 * e_day_view_all_day_area_get_show_icons:
 * @self: an #EDayViewAllDayArea
 *
 * Returns: whether the component widgets shown in the @self display icons
 *
 * Since: 3.64
 **/
gboolean
e_day_view_all_day_area_get_show_icons (EDayViewAllDayArea *self)
{
	g_return_val_if_fail (E_IS_DAY_VIEW_ALL_DAY_AREA (self), FALSE);

	return self->show_icons;
}

static gboolean
e_day_view_all_day_area_apply_show_icons_cb (ECalComponentBag *bag,
					     ECalComponentBagItem *item,
					     gpointer user_data)
{
	EDayViewAllDayArea *self = user_data;
	ItemData *idata = item->user_data;

	if (idata && idata->widget)
		e_cal_component_widget_set_show_icons (E_CAL_COMPONENT_WIDGET (idata->widget), self->show_icons);

	return TRUE;
}

/**
 * e_day_view_all_day_area_set_show_icons:
 * @self: an #EDayViewAllDayArea
 * @show_icons: whether to show icons
 *
 * Sets whether the component widgets shown in the @self should display
 * icons with the component properties.
 *
 * Since: 3.64
 **/
void
e_day_view_all_day_area_set_show_icons (EDayViewAllDayArea *self,
					gboolean show_icons)
{
	g_return_if_fail (E_IS_DAY_VIEW_ALL_DAY_AREA (self));

	show_icons = !!show_icons;

	if (self->show_icons == show_icons)
		return;

	self->show_icons = show_icons;

	e_cal_component_bag_foreach (self->bag, e_day_view_all_day_area_apply_show_icons_cb, self);
	e_day_view_all_day_area_update_spacing (self);
	gtk_widget_queue_resize (GTK_WIDGET (self));

	g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_SHOW_ICONS]);
}

/**
 * e_day_view_all_day_area_get_with_transparency:
 * @self: an #EDayViewAllDayArea
 *
 * Returns: whether the component widgets shown in the @self are drawn with
 *    transparency when marked as free
 *
 * Since: 3.64
 **/
gboolean
e_day_view_all_day_area_get_with_transparency (EDayViewAllDayArea *self)
{
	g_return_val_if_fail (E_IS_DAY_VIEW_ALL_DAY_AREA (self), TRUE);

	return self->with_transparency;
}

static gboolean
e_day_view_all_day_area_apply_with_transparency_cb (ECalComponentBag *bag,
						    ECalComponentBagItem *item,
						    gpointer user_data)
{
	EDayViewAllDayArea *self = user_data;
	ItemData *idata = item->user_data;

	if (idata && idata->widget)
		e_cal_component_widget_set_with_transparency (E_CAL_COMPONENT_WIDGET (idata->widget), self->with_transparency);

	return TRUE;
}

/**
 * e_day_view_all_day_area_set_with_transparency:
 * @self: an #EDayViewAllDayArea
 * @with_transparency: whether to draw transparent components with transparency
 *
 * Sets whether the component widgets shown in the @self are drawn with
 * transparency when marked as free.
 *
 * Since: 3.64
 **/
void
e_day_view_all_day_area_set_with_transparency (EDayViewAllDayArea *self,
					       gboolean with_transparency)
{
	g_return_if_fail (E_IS_DAY_VIEW_ALL_DAY_AREA (self));

	with_transparency = !!with_transparency;

	if (self->with_transparency == with_transparency)
		return;

	self->with_transparency = with_transparency;

	e_cal_component_bag_foreach (self->bag, e_day_view_all_day_area_apply_with_transparency_cb, self);

	if (self->dnd_preview_widget)
		e_cal_component_widget_set_with_transparency (E_CAL_COMPONENT_WIDGET (self->dnd_preview_widget), self->with_transparency);

	g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_WITH_TRANSPARENCY]);
}

/**
 * e_day_view_all_day_area_get_is_editing:
 * @self: an #EDayViewAllDayArea
 *
 * Returns: whether any component widget shown in the @self currently
 *    shows direct editing of the component summary
 *
 * Since: 3.64
 **/
gboolean
e_day_view_all_day_area_get_is_editing (EDayViewAllDayArea *self)
{
	GPtrArray *items;
	guint ii;

	g_return_val_if_fail (E_IS_DAY_VIEW_ALL_DAY_AREA (self), FALSE);

	items = e_day_view_all_day_area_get_ordered_items (self);

	for (ii = 0; items && ii < items->len; ii++) {
		ECalComponentBagItem *item = g_ptr_array_index (items, ii);
		GtkWidget *widget = e_day_view_all_day_area_get_item_widget (item);

		if (widget && e_cal_component_widget_is_editing (E_CAL_COMPONENT_WIDGET (widget)))
			return TRUE;
	}

	return FALSE;
}

/**
 * e_day_view_all_day_area_update_selection_states:
 * @self: an #EDayViewAllDayArea
 * @selected_events: (element-type ECalendarViewSelectionData) (nullable): a hash
 *    table of currently selected events, or %NULL for none
 *
 * Updates the #ECalComponentWidget:selected property of every component
 * widget shown in the @self, according to whether it is contained within
 * the @selected_events.
 *
 * Since: 3.64
 **/
void
e_day_view_all_day_area_update_selection_states (EDayViewAllDayArea *self,
						 GHashTable *selected_events)
{
	GPtrArray *items;
	guint ii;
	gboolean has_selected_event = FALSE;

	g_return_if_fail (E_IS_DAY_VIEW_ALL_DAY_AREA (self));

	items = e_day_view_all_day_area_get_ordered_items (self);

	for (ii = 0; items && ii < items->len; ii++) {
		ECalComponentBagItem *item = g_ptr_array_index (items, ii);
		ItemData *idata = item->user_data;
		ECalendarViewSelectionData tmp = { item->client, NULL, (gchar *) item->uid, (gchar *) item->rid };
		gboolean selected = selected_events && g_hash_table_contains (selected_events, &tmp);

		has_selected_event = has_selected_event || selected;

		if (idata && idata->widget)
			e_cal_component_widget_set_selected (E_CAL_COMPONENT_WIDGET (idata->widget), selected);
	}

	if (self->has_selected_event != has_selected_event) {
		self->has_selected_event = has_selected_event;
		gtk_widget_queue_draw (GTK_WIDGET (self));
	}
}

/**
 * e_day_view_all_day_area_get_selection:
 * @self: an #EDayViewAllDayArea
 * @out_start_day_index: (out) (optional): return location for the selection start day index
 * @out_end_day_index: (out) (optional): return location for the selection end day index
 *
 * Returns: %TRUE if the @self has an active selection, %FALSE otherwise
 *
 * Since: 3.64
 **/
gboolean
e_day_view_all_day_area_get_selection (EDayViewAllDayArea *self,
				       gint *out_start_day_index,
				       gint *out_end_day_index)
{
	g_return_val_if_fail (E_IS_DAY_VIEW_ALL_DAY_AREA (self), FALSE);

	if (!self->selection.active)
		return FALSE;

	if (out_start_day_index)
		*out_start_day_index = self->selection.start_day_index;
	if (out_end_day_index)
		*out_end_day_index = self->selection.end_day_index;

	return TRUE;
}

/**
 * e_day_view_all_day_area_get_anchor_day_index:
 * @self: an #EDayViewAllDayArea
 *
 * Gets the day index where the current selection was anchored, that is,
 * the end which does not move while the selection is being extended by
 * dragging or by the keyboard. Only meaningful while
 * e_day_view_all_day_area_get_selection() returns %TRUE.
 *
 * Returns: the anchor day index of the current selection, or -1 if none
 *
 * Since: 3.64
 **/
gint
e_day_view_all_day_area_get_anchor_day_index (EDayViewAllDayArea *self)
{
	g_return_val_if_fail (E_IS_DAY_VIEW_ALL_DAY_AREA (self), -1);

	return self->selection.anchor_day_index;
}

/**
 * e_day_view_all_day_area_get_day_range:
 * @self: an #EDayViewAllDayArea
 * @day_index: the day index to get the range of
 * @out_start: (out) (optional): return location for the day start time
 * @out_end: (out) (optional): return location for the day end time
 * @out_zone: (out) (optional) (transfer none) (nullable): return location for the timezone
 *
 * Gets the start/end time and timezone of the day at @day_index, as
 * previously set with e_day_view_all_day_area_set_days().
 *
 * Returns: %TRUE if @day_index is valid, %FALSE otherwise
 *
 * Since: 3.64
 **/
gboolean
e_day_view_all_day_area_get_day_range (EDayViewAllDayArea *self,
				       gint day_index,
				       time_t *out_start,
				       time_t *out_end,
				       ICalTimezone **out_zone)
{
	g_return_val_if_fail (E_IS_DAY_VIEW_ALL_DAY_AREA (self), FALSE);

	if (day_index < 0 || day_index >= (gint) self->n_days)
		return FALSE;

	if (out_start)
		*out_start = self->day_starts[day_index];
	if (out_end)
		*out_end = self->day_ends[day_index];
	if (out_zone)
		*out_zone = self->zone;

	return TRUE;
}

/**
 * e_day_view_all_day_area_set_selection:
 * @self: an #EDayViewAllDayArea
 * @has_selection: whether the @self should have an active selection
 * @start_day_index: the selection start day index
 * @end_day_index: the selection end day index
 *
 * Sets the selected day range of the @self programmatically, without
 * emitting #EDayViewAllDayArea::selection-changed.
 *
 * Since: 3.64
 **/
void
e_day_view_all_day_area_set_selection (EDayViewAllDayArea *self,
				       gboolean has_selection,
				       gint start_day_index,
				       gint end_day_index)
{
	g_return_if_fail (E_IS_DAY_VIEW_ALL_DAY_AREA (self));

	if (has_selection) {
		g_return_if_fail (start_day_index <= end_day_index);
		g_return_if_fail (start_day_index >= 0);
		g_return_if_fail (end_day_index < (gint) self->n_days);
	}

	self->selection.active = has_selection;

	if (has_selection) {
		self->selection.start_day_index = start_day_index;
		self->selection.end_day_index = end_day_index;
		self->selection.anchor_day_index = start_day_index;
	}

	gtk_widget_queue_draw (GTK_WIDGET (self));
}

/**
 * e_day_view_all_day_area_begin_drag_selection:
 * @self: an #EDayViewAllDayArea
 * @day_index: the day index the drag started at
 *
 * Starts a mouse-driven day-range selection anchored at @day_index.
 * Unlike e_day_view_all_day_area_set_selection(), this emits
 * #EDayViewAllDayArea::selection-changed.
 *
 * Since: 3.64
 **/
void
e_day_view_all_day_area_begin_drag_selection (EDayViewAllDayArea *self,
					      gint day_index)
{
	g_return_if_fail (E_IS_DAY_VIEW_ALL_DAY_AREA (self));
	g_return_if_fail (day_index >= 0 && day_index < (gint) self->n_days);

	self->selection.active = TRUE;
	self->selection.anchor_day_index = day_index;
	self->selection.start_day_index = day_index;
	self->selection.end_day_index = day_index;

	gtk_widget_queue_draw (GTK_WIDGET (self));
	g_signal_emit (self, signals[SIGNAL_SELECTION_CHANGED], 0);
}

/**
 * e_day_view_all_day_area_extend_drag_selection:
 * @self: an #EDayViewAllDayArea
 * @day_index: the day index the drag currently points at
 *
 * Extends a mouse-driven day-range selection previously started with
 * e_day_view_all_day_area_begin_drag_selection(), keeping its anchor day
 * fixed. Emits #EDayViewAllDayArea::selection-changed.
 *
 * Since: 3.64
 **/
void
e_day_view_all_day_area_extend_drag_selection (EDayViewAllDayArea *self,
					       gint day_index)
{
	gint anchor;

	g_return_if_fail (E_IS_DAY_VIEW_ALL_DAY_AREA (self));

	if (!self->selection.active || self->n_days == 0)
		return;

	day_index = CLAMP (day_index, 0, (gint) self->n_days - 1);
	anchor = self->selection.anchor_day_index;

	self->selection.start_day_index = MIN (anchor, day_index);
	self->selection.end_day_index = MAX (anchor, day_index);

	gtk_widget_queue_draw (GTK_WIDGET (self));
	g_signal_emit (self, signals[SIGNAL_SELECTION_CHANGED], 0);
}

/**
 * e_day_view_all_day_area_get_day_index_at_x:
 * @self: an #EDayViewAllDayArea
 * @xx: an x coordinate, relative to the @self
 *
 * Returns: the index of the day column at @xx, or -1 if the @self
 *    currently shows no days
 *
 * Since: 3.64
 **/
gint
e_day_view_all_day_area_get_day_index_at_x (EDayViewAllDayArea *self,
					    gint xx)
{
	guint ii;

	g_return_val_if_fail (E_IS_DAY_VIEW_ALL_DAY_AREA (self), -1);

	if (!self->day_spacers || self->day_spacers->len == 0)
		return -1;

	for (ii = 0; ii < self->day_spacers->len; ii++) {
		GtkWidget *spacer = g_ptr_array_index (self->day_spacers, ii);
		GtkAllocation allocation;
		gint rel_x = 0, rel_y = 0;

		gtk_widget_get_allocation (spacer, &allocation);

		if (!gtk_widget_translate_coordinates (GTK_WIDGET (self), spacer, xx, 0, &rel_x, &rel_y))
			continue;

		if (rel_x >= 0 && rel_x < allocation.width)
			return (gint) ii;
	}

	return xx <= 0 ? 0 : (gint) self->day_spacers->len - 1;
}

/**
 * e_day_view_all_day_area_find_item_widget_at:
 * @self: an #EDayViewAllDayArea
 * @xx: an x coordinate, relative to the @self
 * @yy: a y coordinate, relative to the @self
 * @out_day_index: (out) (optional): return location for the day index at @xx
 *
 * Returns: (transfer none) (nullable): the #ECalComponentWidget at the
 *    given coordinates, or %NULL if none is there
 *
 * Since: 3.64
 **/
GtkWidget *
e_day_view_all_day_area_find_item_widget_at (EDayViewAllDayArea *self,
					     gint xx,
					     gint yy,
					     gint *out_day_index)
{
	gint grid_x = 0, grid_y = 0;

	g_return_val_if_fail (E_IS_DAY_VIEW_ALL_DAY_AREA (self), NULL);

	if (out_day_index)
		*out_day_index = e_day_view_all_day_area_get_day_index_at_x (self, xx);

	if (!gtk_widget_translate_coordinates (GTK_WIDGET (self), self->grid, xx, yy, &grid_x, &grid_y))
		return NULL;

	return e_day_view_all_day_area_child_widget_at (GTK_CONTAINER (self->grid), grid_x, grid_y);
}

/**
 * e_day_view_all_day_area_set_drag_target_day:
 * @self: an #EDayViewAllDayArea
 * @day_index: the day index to highlight as the current drag-and-drop
 *    target, or -1 to clear the highlight
 *
 * Highlights the @day_index-th shown day as the current drop target of
 * an in-progress drag-and-drop operation, instead of the whole @self
 * getting highlighted as a single drop target.
 *
 * Since: 3.64
 **/
void
e_day_view_all_day_area_set_drag_target_day (EDayViewAllDayArea *self,
					     gint day_index)
{
	g_return_if_fail (E_IS_DAY_VIEW_ALL_DAY_AREA (self));

	if (self->drag_target_day_index == day_index)
		return;

	self->drag_target_day_index = day_index;

	gtk_widget_queue_draw (GTK_WIDGET (self));
}

/**
 * e_day_view_all_day_area_set_dnd_preview:
 * @self: an #EDayViewAllDayArea
 * @client: an #ECalClient the @comp belongs to
 * @comp: an #ECalComponent being dragged over the @self
 * @day_index: the day index to preview the @comp landing on
 *
 * Shows a transient preview of @comp becoming an all-day event of the
 * @day_index-th shown day, as the last event in its list, without actually
 * adding it to the @self.
 *
 * Since: 3.64
 **/
void
e_day_view_all_day_area_set_dnd_preview (EDayViewAllDayArea *self,
					 ECalClient *client,
					 ECalComponent *comp,
					 gint day_index)
{
	g_return_if_fail (E_IS_DAY_VIEW_ALL_DAY_AREA (self));
	g_return_if_fail (E_IS_CAL_CLIENT (client));
	g_return_if_fail (E_IS_CAL_COMPONENT (comp));

	if (self->dnd_preview_widget && self->dnd_preview_day_index != day_index)
		e_day_view_all_day_area_stop_dnd_preview (self);

	if (!self->dnd_preview_widget) {
		self->dnd_preview_widget = g_object_ref_sink (e_cal_component_widget_new (client, comp, self->registry));
		self->dnd_preview_day_index = day_index;

		e_cal_component_widget_set_time_visible (E_CAL_COMPONENT_WIDGET (self->dnd_preview_widget), FALSE);
		e_cal_component_widget_set_editable (E_CAL_COMPONENT_WIDGET (self->dnd_preview_widget), FALSE);
		e_cal_component_widget_set_show_icons (E_CAL_COMPONENT_WIDGET (self->dnd_preview_widget), self->show_icons);
		e_cal_component_widget_set_with_transparency (E_CAL_COMPONENT_WIDGET (self->dnd_preview_widget), self->with_transparency);
		e_cal_component_widget_set_dragging (E_CAL_COMPONENT_WIDGET (self->dnd_preview_widget), TRUE);
		e_cal_component_widget_set_selected (E_CAL_COMPONENT_WIDGET (self->dnd_preview_widget), TRUE);
		gtk_widget_set_has_tooltip (self->dnd_preview_widget, FALSE);

		g_object_set (self->dnd_preview_widget,
			"valign", GTK_ALIGN_START,
			"vexpand", FALSE,
			NULL);
		gtk_widget_set_margin_start (self->dnd_preview_widget, EVENT_SIDE_MARGIN);
		gtk_widget_set_margin_end (self->dnd_preview_widget, EVENT_SIDE_MARGIN);

		self->dnd_preview_container = g_object_ref_sink (g_object_new (E_TYPE_DAY_VIEW_ALL_DAY_ITEM_CLIP, NULL));
		gtk_widget_show (self->dnd_preview_widget);
		gtk_container_add (GTK_CONTAINER (self->dnd_preview_container), self->dnd_preview_widget);
		gtk_widget_show (self->dnd_preview_container);

		gtk_grid_attach (GTK_GRID (self->grid), self->dnd_preview_container,
			day_index, (gint) (1 + e_cal_component_bag_get_n_spans (self->bag)), 1, 1);
	}

	e_day_view_all_day_area_update_spacing (self);
}

/**
 * e_day_view_all_day_area_stop_dnd_preview:
 * @self: an #EDayViewAllDayArea
 *
 * Hides the preview widget shown by e_day_view_all_day_area_set_dnd_preview(),
 * if any.
 *
 * Since: 3.64
 **/
void
e_day_view_all_day_area_stop_dnd_preview (EDayViewAllDayArea *self)
{
	g_return_if_fail (E_IS_DAY_VIEW_ALL_DAY_AREA (self));

	if (!self->dnd_preview_widget)
		return;

	if (self->dnd_preview_container)
		gtk_widget_destroy (self->dnd_preview_container);
	g_clear_object (&self->dnd_preview_container);
	g_clear_object (&self->dnd_preview_widget);
	self->dnd_preview_day_index = -1;

	e_day_view_all_day_area_update_spacing (self);
}

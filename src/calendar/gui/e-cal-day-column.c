/*
 * SPDX-FileCopyrightText: (C) 2025 Red Hat (www.redhat.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "evolution-config.h"

#include <glib/gi18n-lib.h>
#include <gtk/gtk.h>

#include "e-util/e-util.h"
#include "calendar-config.h"
#include "comp-util.h"
#include "e-cal-component-widget.h"
#include "e-calendar-view.h"
#include "ea-cal-day-column.h"

#include "e-cal-day-column.h"

/* the column width will not get below this number */
#define MIN_COLUMN_WIDTH 120

/* gap between two consecutive event columns */
#define COLUMNS_GAP 4

#define BORDER_SIZE 3

/* extra left margin for events while a time range is highlighted, so the highlight's border stays visible */
#define EVENT_LEFT_MARGIN 6

/**
 * SECTION: e-cal-day-column
 * @include: calendar/gui/e-cal-day-column.h
 * @short_description: a widget representing a single day view
 *
 * The #ECalDayColumn shows components for a single day.
 *
 * The object is not thread-safe, it's meant to be used only from
 * the main/GUI thread.
 *
 * Since: 3.64
 **/

struct _ECalDayColumn {
	GtkFixed parent;

	ECalRangeModelSourceFilterFunc source_filter_func;
	gpointer source_filter_user_data;
	ESourceRegistry *registry;
	ICalTimezone *zone;
	ECalComponentBag *bag;
	ECalRangeModel *range_model;
	time_t ext_range_start;
	time_t ext_range_end;
	ECalTimeColumn *time_column; /* owned */
	guint last_time_division_minutes;

	GPtrArray *ordered_hourly_items; /* ECalComponentBagItem *, not owned, not NULL-terminated */

	struct _highlight {
		gboolean active;
		gboolean clashes;
		guint start_minutes;
		guint end_minutes;
		GdkRGBA bg_rgba_freetime;
		GdkRGBA fg_rgba_freetime;
		GdkRGBA bg_rgba_clash;
		GdkRGBA fg_rgba_clash;
		ECalClient *client; /* only for pointer comparison */
		gchar *uid;
	} highlight;

	struct _selection {
		gboolean active;
		guint anchor_minute;
		guint start_minutes;
		guint end_minutes;
	} selection;

	gboolean has_selected_event;

	struct _work_day {
		gboolean is_working_day;
		gboolean is_today;
		guint start_minutes;
		guint end_minutes;
		GdkRGBA working_rgba;
		GdkRGBA non_working_rgba;
		GdkRGBA today_rgba;
	} work_day;

	gboolean editable;
	gboolean show_icons;
	gboolean with_transparency;
	gboolean show_marcus_bains_line;
	gchar *marcus_bains_day_view_color;
	guint marcus_bains_timer_id;
	gboolean min_column_width_enforced;
	guint min_column_width;
	gboolean layout_frozen;
};

G_DEFINE_TYPE (ECalDayColumn, e_cal_day_column, GTK_TYPE_FIXED)

enum {
	PROP_0,
	PROP_TIME_COLUMN,
	PROP_TIMEZONE,
	PROP_EDITABLE,
	PROP_SHOW_ICONS,
	PROP_WITH_TRANSPARENCY,
	PROP_SHOW_MARCUS_BAINS_LINE,
	PROP_MIN_COLUMN_WIDTH_ENFORCED,
	PROP_MIN_COLUMN_WIDTH,
	N_PROPS
};

static GParamSpec *properties[N_PROPS] = { NULL, };

enum {
	SIGNAL_SELECTION_CHANGED,
	SIGNAL_MARCUS_BAINS_TICK,
	SIGNAL_SUMMARY_EDITED,
	N_SIGNALS
};

static guint signals[N_SIGNALS] = { 0, };

typedef struct _CompData {
	GtkWidget *widget; /* (owned) ECalComponentWidget * */
	guint start_minute; /* up to 24 * 60, not within an hour */
	guint duration_minutes;
} CompData;

static gpointer
comp_data_copy (gpointer ptr)
{
	CompData *src = ptr, *des = NULL;

	if (src) {
		des = g_new0 (CompData, 1);
		des->widget = g_object_ref (src->widget);
		des->start_minute = src->start_minute;
		des->duration_minutes = src->duration_minutes;
	}

	return des;
}

static void
comp_data_free (gpointer ptr)
{
	CompData *cd = ptr;

	if (cd) {
		g_clear_object (&cd->widget);
		g_free (cd);
	}
}

static gboolean
e_cal_day_column_check_highlight_clashes_item (ECalDayColumn *self,
					       ECalComponentBagItem *item)
{
	CompData *comp_data = item->user_data;

	if (!comp_data)
		return FALSE;

	if (comp_data->start_minute < self->highlight.end_minutes &&
	    comp_data->start_minute + comp_data->duration_minutes > self->highlight.start_minutes) {
		ECalComponentWidget *comp_widget = E_CAL_COMPONENT_WIDGET (comp_data->widget);
		ECalClient *existing_client;
		ECalComponent *comp;

		comp = e_cal_component_widget_get_component (comp_widget);

		if (e_cal_component_get_transparency (comp) == E_CAL_COMPONENT_TRANSP_TRANSPARENT)
			return FALSE;

		existing_client = e_cal_component_widget_get_client (comp_widget);

		if (existing_client != self->highlight.client ||
		    g_strcmp0 (self->highlight.uid, e_cal_component_get_uid (comp)) != 0) {
			return TRUE;
		}
	}

	return FALSE;
}

typedef struct _HighlightClashesData {
	ECalDayColumn *self;
	gboolean clashes;
} HighlightClashesData;

static gboolean
e_cal_day_column_check_highlight_clashes_foreach_cb (ECalComponentBag *bag,
						     ECalComponentBagItem *item,
						     gpointer user_data)
{
	HighlightClashesData *hcd = user_data;

	hcd->clashes = e_cal_day_column_check_highlight_clashes_item (hcd->self, item);

	return !hcd->clashes;
}

static gboolean
e_cal_day_column_check_highlight_clashes (ECalDayColumn *self)
{
	HighlightClashesData hcd;

	if (!self->highlight.active)
		return FALSE;

	hcd.self = self;
	hcd.clashes = FALSE;

	e_cal_component_bag_foreach (self->bag, e_cal_day_column_check_highlight_clashes_foreach_cb, &hcd);

	return hcd.clashes;
}

static gint
e_cal_day_column_get_event_left_margin (ECalDayColumn *self)
{
	return BORDER_SIZE + (self->highlight.active ? EVENT_LEFT_MARGIN : 0);
}

static gint
e_cal_day_column_get_required_width (ECalDayColumn *self,
				     gint *out_first_col_offset)
{
	guint n_spans;
	gint for_width;
	gint first_col_offset = e_cal_day_column_get_event_left_margin (self);

	n_spans = self->min_column_width_enforced ? e_cal_component_bag_get_n_spans (self->bag) : 1;
	for_width = MAX (1, n_spans) * (COLUMNS_GAP + self->min_column_width);
	for_width += BORDER_SIZE - COLUMNS_GAP + first_col_offset;

	if (out_first_col_offset)
		*out_first_col_offset = first_col_offset;

	return for_width;
}

static gboolean
e_cal_day_column_clamp_to_minutes (ECalDayColumn *self,
				   time_t start_tt,
				   guint duration_minutes,
				   guint *out_start_minute,
				   guint *out_duration_minutes)
{
	time_t range_start, range_end, clamp_start, clamp_end;

	if (self->range_model) {
		return e_cal_range_model_clamp_to_minutes (self->range_model, start_tt, duration_minutes,
			out_start_minute, out_duration_minutes);
	}

	range_start = self->ext_range_start;
	range_end = self->ext_range_end;

	if (start_tt + (60 * duration_minutes) < range_start || start_tt >= range_end)
		return FALSE;

	if (start_tt < range_start)
		clamp_start = range_start;
	else
		clamp_start = start_tt;

	clamp_end = start_tt + (duration_minutes * 60);

	if (clamp_end > range_end)
		clamp_end = range_end;

	g_warn_if_fail (clamp_end >= clamp_start);

	*out_start_minute = (clamp_start - range_start) / 60;
	*out_duration_minutes = (clamp_end - clamp_start) / 60;

	return TRUE;
}

static gboolean
e_cal_day_column_bag_items_overlap (const ECalComponentBagItem *aa,
				    const ECalComponentBagItem *bb)
{
	const CompData *data_a = aa->user_data;
	const CompData *data_b = bb->user_data;

	if (!data_a || !data_b)
		return FALSE;

	return data_a->start_minute < data_b->start_minute + data_b->duration_minutes &&
	       data_b->start_minute < data_a->start_minute + data_a->duration_minutes;
}

static gint
e_cal_day_column_compare_cluster_items (gconstpointer aa,
					gconstpointer bb)
{
	ECalComponentBagItem *item_a = *(ECalComponentBagItem * const *) aa;
	ECalComponentBagItem *item_b = *(ECalComponentBagItem * const *) bb;
	const CompData *data_a = item_a->user_data;
	const CompData *data_b = item_b->user_data;
	ICalComponent *icalcomp_a, *icalcomp_b;

	if (!data_a && !data_b)
		return 0;

	if (!data_a)
		return -1;

	if (!data_b)
		return 1;

	if (data_a->start_minute != data_b->start_minute)
		return data_a->start_minute < data_b->start_minute ? -1 : 1;

	if (data_a->duration_minutes != data_b->duration_minutes)
		return data_a->duration_minutes < data_b->duration_minutes ? -1 : 1;

	icalcomp_a = item_a->comp ? e_cal_component_get_icalcomponent (item_a->comp) : NULL;
	icalcomp_b = item_b->comp ? e_cal_component_get_icalcomponent (item_b->comp) : NULL;

	return cal_comp_util_compare_sort_order (icalcomp_a, item_a->uid, icalcomp_b, item_b->uid);
}

static gboolean
e_cal_day_column_collect_items_cb (ECalComponentBag *bag,
				   ECalComponentBagItem *item,
				   gpointer user_data)
{
	GPtrArray *all_items = user_data;

	g_ptr_array_add (all_items, item);

	return TRUE;
}

static void
e_cal_day_column_compute_cluster (ECalDayColumn *self,
				  ECalComponentBagItem *item,
				  guint *out_index,
				  guint *out_size)
{
	GPtrArray *all_items;
	GPtrArray *cluster;
	gboolean changed;
	guint ii;

	all_items = g_ptr_array_new ();
	e_cal_component_bag_foreach (self->bag, e_cal_day_column_collect_items_cb, all_items);

	cluster = g_ptr_array_new ();
	g_ptr_array_add (cluster, item);

	do {
		changed = FALSE;

		for (ii = 0; ii < all_items->len; ii++) {
			ECalComponentBagItem *candidate = g_ptr_array_index (all_items, ii);
			gboolean already_in = FALSE;
			gboolean overlaps = FALSE;
			guint jj;

			for (jj = 0; jj < cluster->len && !already_in; jj++)
				already_in = g_ptr_array_index (cluster, jj) == candidate;

			if (already_in)
				continue;

			for (jj = 0; jj < cluster->len && !overlaps; jj++)
				overlaps = e_cal_day_column_bag_items_overlap (candidate, g_ptr_array_index (cluster, jj));

			if (overlaps) {
				g_ptr_array_add (cluster, candidate);
				changed = TRUE;
			}
		}
	} while (changed);

	g_ptr_array_sort (cluster, e_cal_day_column_compare_cluster_items);

	*out_size = cluster->len;
	*out_index = 0;

	for (ii = 0; ii < cluster->len; ii++) {
		if (g_ptr_array_index (cluster, ii) == item) {
			*out_index = ii;
			break;
		}
	}

	g_ptr_array_unref (cluster);
	g_ptr_array_unref (all_items);
}

static void
e_cal_day_column_place_component (ECalDayColumn *self,
				  ECalComponentBagItem *item,
				  gboolean is_existing,
				  gint prefer_width)
{
	GtkAllocation allocation = { 0, };
	GtkWidget *widget = GTK_WIDGET (self);
	CompData *comp_data = item->user_data;
	gdouble one_minute_height;
	guint n_spans, cluster_index, cluster_size;
	gint for_width, target_width;
	gint first_col_offset = 0;
	gint one_column_width, content_width, item_width;
	gint min_height, natural_height;
	gint row_height = e_cal_time_column_get_row_height (self->time_column);
	gint total_height = row_height * e_cal_time_column_get_n_rows (self->time_column);

	g_return_if_fail (comp_data != NULL);

	if (!comp_data->start_minute && !comp_data->duration_minutes && item->start &&
	    !e_cal_day_column_clamp_to_minutes (self, item->start, item->duration_minutes,
	    &comp_data->start_minute, &comp_data->duration_minutes)) {
		return;
	}

	n_spans = MAX (1, e_cal_component_bag_get_n_spans (self->bag));

	/* consider allocated width only once the widget has actually been given one */
	if (prefer_width < 0 && gtk_widget_get_realized (widget))
		target_width = gtk_widget_get_allocated_width (widget);
	else
		target_width = prefer_width;
	for_width = MAX (target_width, e_cal_day_column_get_required_width (self, &first_col_offset));

	one_minute_height = ((gdouble) total_height) / (24.0 * 60.0);
	one_column_width = ((for_width - first_col_offset - ((n_spans - 1) * COLUMNS_GAP) - BORDER_SIZE) / n_spans);

	if (self->min_column_width_enforced && one_column_width < self->min_column_width)
		one_column_width = self->min_column_width;

	e_cal_day_column_compute_cluster (self, item, &cluster_index, &cluster_size);

	content_width = (one_column_width * n_spans) + (COLUMNS_GAP * (n_spans - 1));
	item_width = (content_width - ((cluster_size - 1) * COLUMNS_GAP)) / cluster_size;

	if (cluster_index == ((gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL) ? 0 : cluster_size - 1))
		item_width += content_width - ((item_width * cluster_size) + (COLUMNS_GAP * (cluster_size - 1)));

	natural_height = one_minute_height * comp_data->duration_minutes;

	e_cal_component_widget_set_available_height (E_CAL_COMPONENT_WIDGET (comp_data->widget), natural_height);
	gtk_widget_set_size_request (comp_data->widget, -1, -1);
	gtk_widget_get_preferred_height_for_width (comp_data->widget, item_width, &min_height, NULL);

	allocation.y = one_minute_height * comp_data->start_minute;
	allocation.height = natural_height;

	if (allocation.height < min_height)
		allocation.height = min_height;

	if (allocation.y + min_height > total_height)
		allocation.y = total_height - min_height;

	if (allocation.y + allocation.height > total_height) {
		if (allocation.height > min_height &&
		    allocation.y + min_height <= total_height)
			allocation.height = total_height - allocation.y;

		if (allocation.y + allocation.height > total_height)
			allocation.y = total_height - allocation.height;
	}

	if (gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL)
		allocation.x = first_col_offset + (cluster_size - cluster_index - 1) * (item_width + COLUMNS_GAP);
	else
		allocation.x = first_col_offset + (cluster_index * (item_width + COLUMNS_GAP));
	allocation.width = item_width;

	gtk_widget_size_allocate (comp_data->widget, &allocation);
	gtk_widget_set_size_request (comp_data->widget, allocation.width, allocation.height);

	if (is_existing)
		gtk_fixed_move (GTK_FIXED (self), GTK_WIDGET (comp_data->widget), allocation.x, allocation.y);
	else
		gtk_fixed_put (GTK_FIXED (self), GTK_WIDGET (comp_data->widget), allocation.x, allocation.y);
}

typedef struct _RePlaceData {
	ECalDayColumn *self;
	gint prefer_width;
	gboolean with_durations;
} RePlaceData;

static gboolean
e_cal_day_column_re_place_foreach_cb (ECalComponentBag *bag,
				      ECalComponentBagItem *item,
				      gpointer user_data)
{
	RePlaceData *rpd = user_data;

	if (rpd->with_durations && item->start) {
		CompData *comp_data = item->user_data;

		if (comp_data) {
			e_cal_day_column_clamp_to_minutes (rpd->self, item->start, item->duration_minutes,
				&comp_data->start_minute, &comp_data->duration_minutes);
		}
	}

	e_cal_day_column_place_component (rpd->self, item, TRUE, rpd->prefer_width);

	return TRUE;
}

static void
e_cal_day_column_layout_all (ECalDayColumn *self,
			     gint prefer_width,
			     gboolean with_durations)
{
	RePlaceData rpd;

	rpd.self = self;
	rpd.prefer_width = prefer_width;
	rpd.with_durations = with_durations;

	e_cal_component_bag_foreach (self->bag, e_cal_day_column_re_place_foreach_cb, &rpd);
}

static void
e_cal_day_column_rebuild_ordered_hourly_items (ECalDayColumn *self)
{
	if (!self->ordered_hourly_items)
		self->ordered_hourly_items = g_ptr_array_new ();
	else
		g_ptr_array_set_size (self->ordered_hourly_items, 0);

	e_cal_component_bag_foreach (self->bag, e_cal_day_column_collect_items_cb, self->ordered_hourly_items);

	g_ptr_array_sort (self->ordered_hourly_items, e_cal_day_column_compare_cluster_items);
}

static void
e_cal_day_column_repack_bag (ECalDayColumn *self)
{
	e_cal_component_bag_rebuild (self->bag);

	e_cal_day_column_layout_all (self, -1, FALSE);

	self->highlight.clashes = e_cal_day_column_check_highlight_clashes (self);

	e_cal_day_column_rebuild_ordered_hourly_items (self);
}

static void
e_cal_day_column_add_component_internal (ECalDayColumn *self,
					 ECalClient *client,
					 ECalComponent *comp)
{
	const ECalComponentBagItem *existing;
	const gchar *uid;
	gchar *rid;
	time_t old_start = 0;
	guint old_duration_minutes = 0;
	gboolean had_item;

	uid = e_cal_component_get_uid (comp);

	rid = e_cal_component_get_recurid_as_string (comp);
	if (rid && !*rid)
		g_clear_pointer (&rid, g_free);

	existing = e_cal_component_bag_get_item (self->bag, client, uid, rid);
	had_item = existing != NULL;

	if (existing) {
		old_start = existing->start;
		old_duration_minutes = existing->duration_minutes;
	}

	e_cal_component_bag_add (self->bag, client, comp);

	if (had_item) {
		existing = e_cal_component_bag_get_item (self->bag, client, uid, rid);

		if (!existing ||
		    existing->start != old_start ||
		    existing->duration_minutes != old_duration_minutes)
			e_cal_day_column_repack_bag (self);
	}

	g_free (rid);
}

static void
e_cal_day_column_remove_component_internal (ECalDayColumn *self,
					    ECalClient *client,
					    const gchar *uid,
					    const gchar *rid)
{
	guint n_items;

	if (rid && !*rid)
		rid = NULL;

	n_items = e_cal_component_bag_get_n_items (self->bag);

	e_cal_component_bag_remove (self->bag, client, uid, rid);

	if (e_cal_component_bag_get_n_items (self->bag) < n_items)
		e_cal_day_column_repack_bag (self);
}

static void
e_cal_day_column_relayout (ECalDayColumn *self)
{
	GtkWidget *widget = GTK_WIDGET (self);
	guint division = e_cal_time_column_get_time_division_minutes (self->time_column);
	gint row_height = e_cal_time_column_get_row_height (self->time_column);
	gint n_rows = e_cal_time_column_get_n_rows (self->time_column);

	e_cal_component_bag_set_min_duration_minutes (self->bag, division);

	if (self->last_time_division_minutes != division) {
		self->last_time_division_minutes = division;
		e_cal_component_bag_rebuild (self->bag);

		e_cal_day_column_rebuild_ordered_hourly_items (self);
	}

	e_cal_day_column_layout_all (self, -1, TRUE);

	gtk_widget_set_size_request (widget, -1, row_height * n_rows);
	gtk_widget_queue_resize (widget);
	gtk_widget_queue_draw (widget);
}

static void
e_cal_day_column_time_column_layout_changed_cb (ECalTimeColumn *time_column,
						gpointer user_data)
{
	ECalDayColumn *self = user_data;
	guint division, new_start, new_end;

	if (self->selection.active) {
		division = e_cal_time_column_get_time_division_minutes (self->time_column);
		new_start = (self->selection.start_minutes / division) * division;
		new_end = MIN (((self->selection.end_minutes + division - 1) / division) * division, 24 * 60);

		if (new_start != self->selection.start_minutes || new_end != self->selection.end_minutes) {
			self->selection.start_minutes = new_start;
			self->selection.end_minutes = new_end;
			self->selection.anchor_minute = new_start;

			g_signal_emit (self, signals[SIGNAL_SELECTION_CHANGED], 0);
		}
	}

	e_cal_day_column_relayout (self);
}

static void
e_cal_day_column_comp_widget_summary_edited_cb (ECalComponentWidget *comp_widget,
						const gchar *new_summary,
						gpointer user_data)
{
	ECalDayColumn *self = user_data;

	g_signal_emit (self, signals[SIGNAL_SUMMARY_EDITED], 0,
		e_cal_component_widget_get_client (comp_widget),
		e_cal_component_widget_get_component (comp_widget),
		new_summary);
}

static void
e_cal_day_column_bag_added_cb (ECalComponentBag *bag,
			       ECalComponentBagItem *item,
			       gpointer user_data)
{
	ECalDayColumn *self = user_data;
	CompData *comp_data;
	guint start_minute, duration_minutes;
	gboolean is_existing;

	if (!e_cal_day_column_clamp_to_minutes (self, item->start, item->duration_minutes,
	    &start_minute, &duration_minutes)) {
		e_cal_component_bag_remove (bag, item->client, item->uid, item->rid);
		return;
	}

	if (start_minute == 0 && duration_minutes >= 24 * 60) {
		e_cal_component_bag_remove (bag, item->client, item->uid, item->rid);
		return;
	}

	comp_data = item->user_data;
	is_existing = comp_data != NULL;

	if (!is_existing) {
		comp_data = g_new0 (CompData, 1);
		e_cal_component_bag_item_set_user_data (item, comp_data, comp_data_copy, comp_data_free);
	}

	if (!comp_data->widget) {
		comp_data->widget = g_object_ref_sink (e_cal_component_widget_new (item->client, item->comp, self->registry));
		e_cal_component_widget_set_editable (E_CAL_COMPONENT_WIDGET (comp_data->widget), self->editable);
		e_cal_component_widget_set_show_icons (E_CAL_COMPONENT_WIDGET (comp_data->widget), self->show_icons);
		e_cal_component_widget_set_with_transparency (E_CAL_COMPONENT_WIDGET (comp_data->widget), self->with_transparency);
		g_signal_connect_object (comp_data->widget, "summary-edited",
			G_CALLBACK (e_cal_day_column_comp_widget_summary_edited_cb), self, 0);
	}

	comp_data->start_minute = start_minute;
	comp_data->duration_minutes = duration_minutes;

	e_cal_day_column_place_component (self, item, is_existing, -1);

	e_cal_day_column_layout_all (self, -1, FALSE);

	self->highlight.clashes = e_cal_day_column_check_highlight_clashes (self);

	e_cal_day_column_rebuild_ordered_hourly_items (self);
}

static void
e_cal_day_column_bag_removed_cb (ECalComponentBag *bag,
				 GPtrArray *items, /* ECalComponentBagItem * */
				 gpointer user_data)
{
	ECalDayColumn *self = user_data;
	guint ii;

	for (ii = 0; ii < items->len; ii++) {
		ECalComponentBagItem *item = g_ptr_array_index (items, ii);
		CompData *cd = item->user_data;

		if (cd) {
			if (cd->widget && e_cal_component_widget_is_editing (E_CAL_COMPONENT_WIDGET (cd->widget)))
				e_cal_component_widget_cancel_editing (E_CAL_COMPONENT_WIDGET (cd->widget));

			g_clear_pointer (&cd->widget, gtk_widget_destroy);
		}
	}

	e_cal_day_column_layout_all (self, -1, FALSE);

	self->highlight.clashes = e_cal_day_column_check_highlight_clashes (self);

	e_cal_day_column_rebuild_ordered_hourly_items (self);
}

static void
e_cal_day_column_bag_item_changed_cb (ECalComponentBag *bag,
				      ECalComponentBagItem *item,
				      gpointer user_data)
{
	ECalDayColumn *self = user_data;
	CompData *comp_data = item->user_data;
	guint start_minute, duration_minutes;

	g_return_if_fail (comp_data != NULL);

	if (!e_cal_day_column_clamp_to_minutes (self, item->start, item->duration_minutes, &start_minute, &duration_minutes))
		return;

	if (start_minute == 0 && duration_minutes >= 24 * 60) {
		e_cal_component_bag_remove (bag, item->client, item->uid, item->rid);
		return;
	}

	if (e_cal_component_widget_is_editing (E_CAL_COMPONENT_WIDGET (comp_data->widget)))
		e_cal_component_widget_cancel_editing (E_CAL_COMPONENT_WIDGET (comp_data->widget));

	e_cal_component_widget_update_component (E_CAL_COMPONENT_WIDGET (comp_data->widget), item->client, item->comp);

	comp_data->start_minute = start_minute;
	comp_data->duration_minutes = duration_minutes;

	e_cal_day_column_place_component (self, item, TRUE, -1);

	e_cal_day_column_layout_all (self, -1, FALSE);

	self->highlight.clashes = e_cal_day_column_check_highlight_clashes (self);

	e_cal_day_column_rebuild_ordered_hourly_items (self);
}

static void
e_cal_day_column_bag_span_changed_cb (ECalComponentBag *bag,
				      GPtrArray *items, /* ECalComponentBagItem */
				      gpointer user_data)
{
	ECalDayColumn *self = user_data;
	guint ii;

	for (ii = 0; ii < items->len; ii++) {
		ECalComponentBagItem *item = g_ptr_array_index (items, ii);

		e_cal_day_column_place_component (self, item, TRUE, -1);
	}

	self->highlight.clashes = e_cal_day_column_check_highlight_clashes (self);
}

static void
e_cal_day_column_bag_notify_n_items_cb (ECalComponentBag *bag,
					GParamSpec *param,
					gpointer user_data)
{
	ECalDayColumn *self = user_data;

	if (!e_cal_component_bag_get_n_items (bag)) {
		GtkContainer *container = GTK_CONTAINER (self);
		GList *children, *link;

		children = gtk_container_get_children (container);

		for (link = children; link; link = g_list_next (link)) {
			GtkWidget *child = link->data;

			gtk_widget_destroy (child);
		}

		g_list_free (children);
	}
}

static void
e_cal_day_column_bag_notify_n_spans_cb (ECalComponentBag *bag,
					GParamSpec *param,
					gpointer user_data)
{
	ECalDayColumn *self = user_data;

	if (e_cal_component_bag_get_n_spans (bag) > 0)
		e_cal_day_column_layout_all (self, -1, FALSE);
}

static gboolean
e_cal_day_column_rectangle_intersects (const GdkRectangle *clip_rect,
				       gint xx,
				       gint yy,
				       gint width,
				       gint height)
{
	GdkRectangle rect;

	rect.x = xx;
	rect.y = yy;
	rect.width = width;
	rect.height = height;

	return gdk_rectangle_intersect (clip_rect, &rect, NULL);
}

static void
cal_day_column_marcus_bains_reschedule (ECalDayColumn *self);

static gboolean
cal_day_column_marcus_bains_timeout_cb (gpointer user_data)
{
	ECalDayColumn *self = user_data;

	self->marcus_bains_timer_id = 0;

	gtk_widget_queue_draw (GTK_WIDGET (self));
	g_signal_emit (self, signals[SIGNAL_MARCUS_BAINS_TICK], 0);
	cal_day_column_marcus_bains_reschedule (self);

	return G_SOURCE_REMOVE;
}

static void
cal_day_column_marcus_bains_reschedule (ECalDayColumn *self)
{
	GDateTime *now;
	guint msec;

	g_clear_handle_id (&self->marcus_bains_timer_id, g_source_remove);

	if (!self->show_marcus_bains_line || !gtk_widget_get_mapped (GTK_WIDGET (self)))
		return;

	now = g_date_time_new_now_local ();
	msec = (guint) (60 - g_date_time_get_second (now)) * 1000;
	g_date_time_unref (now);

	self->marcus_bains_timer_id = e_named_timeout_add (msec, cal_day_column_marcus_bains_timeout_cb, self);
}

static gboolean
e_cal_day_column_draw (GtkWidget *widget,
		       cairo_t *cr)
{
	ECalDayColumn *self = E_CAL_DAY_COLUMN (widget);
	GdkRectangle clip_rect;
	gint width, height;
	gint row_height = e_cal_time_column_get_row_height (self->time_column);
	gint n_rows = e_cal_time_column_get_n_rows (self->time_column);
	guint division = e_cal_time_column_get_time_division_minutes (self->time_column);
	gboolean res;

	if (!gdk_cairo_get_clip_rectangle (cr, &clip_rect))
		return GTK_WIDGET_CLASS (e_cal_day_column_parent_class)->draw (widget, cr);

	cairo_save (cr);

	width = gtk_widget_get_allocated_width (widget);
	height = gtk_widget_get_allocated_height (widget);

	cairo_save (cr);
	gdk_cairo_set_source_rgba (cr, &self->work_day.non_working_rgba);
	cairo_rectangle (cr, 0, 0, width, height);
	cairo_fill (cr);
	cairo_restore (cr);

	if (self->work_day.is_working_day) {
		gint work_start_y = self->work_day.start_minutes * n_rows * row_height / (24.0 * 60.0);
		gint work_end_y = self->work_day.end_minutes * n_rows * row_height / (24.0 * 60.0);

		cairo_save (cr);
		gdk_cairo_set_source_rgba (cr, self->work_day.is_today ? &self->work_day.today_rgba : &self->work_day.working_rgba);
		cairo_rectangle (cr, 0, work_start_y, width, work_end_y - work_start_y);
		cairo_fill (cr);
		cairo_restore (cr);
	}

	if (division > 0) {
		GdkRGBA dark_rgba;
		guint minute_pos;

		e_utils_get_theme_color (widget, "theme_base_color", E_UTILS_DEFAULT_THEME_BASE_COLOR, &dark_rgba);
		e_utils_shade_color (&dark_rgba, &dark_rgba, 0.8);

		cairo_save (cr);
		cairo_set_line_width (cr, 0.7);
		gdk_cairo_set_source_rgba (cr, &dark_rgba);

		for (minute_pos = 0; minute_pos < 24 * 60; minute_pos += division) {
			guint hour = minute_pos / 60;
			guint minute = minute_pos % 60;
			gint yy = e_cal_time_column_time_to_y (self->time_column, hour, minute);

			if (!e_cal_day_column_rectangle_intersects (&clip_rect, 0, yy, width, 2))
				continue;

			cairo_move_to (cr, 0, yy + 0.5);
			cairo_line_to (cr, width, yy + 0.5);
			cairo_stroke (cr);
		}

		cairo_restore (cr);
	}

	if (self->selection.active) {
		guint yy_start, yy_end;

		yy_start = self->selection.start_minutes * n_rows * row_height / (24.0 * 60.0);
		yy_end = self->selection.end_minutes * n_rows * row_height / (24.0 * 60.0);

		if (e_cal_day_column_rectangle_intersects (&clip_rect, 0, yy_start, width, yy_end - yy_start)) {
			GdkRGBA sel_rgba;

			e_utils_get_selected_bg_color (widget,
				gtk_widget_has_focus (widget) && !self->has_selected_event, &sel_rgba);

			cairo_save (cr);
			gdk_cairo_set_source_rgba (cr, &sel_rgba);
			cairo_rectangle (cr, 0, yy_start, width, yy_end - yy_start);
			cairo_fill (cr);
			cairo_restore (cr);
		}
	}

	cairo_restore (cr);

	res = GTK_WIDGET_CLASS (e_cal_day_column_parent_class)->draw (widget, cr);

	if (self->highlight.active) {
		guint yy_start, yy_end;

		yy_start = self->highlight.start_minutes * n_rows * row_height / (24.0 * 60.0);
		yy_end = self->highlight.end_minutes * n_rows * row_height / (24.0 * 60.0);

		if (e_cal_day_column_rectangle_intersects (&clip_rect, 0, yy_start, width, yy_end - yy_start)) {
			gint offset_x, for_width;
			GdkRGBA bg_rgba;

			offset_x = BORDER_SIZE;
			for_width = width - offset_x - BORDER_SIZE;

			if (for_width <= 0)
				for_width = width;

			if (self->highlight.clashes)
				bg_rgba = self->highlight.bg_rgba_clash;
			else
				bg_rgba = self->highlight.bg_rgba_freetime;

			cairo_save (cr);
			gdk_cairo_set_source_rgba (cr, &bg_rgba);
			cairo_rectangle (cr, offset_x, yy_start, for_width, yy_end - yy_start);
			cairo_fill (cr);
			cairo_restore (cr);

			e_utils_shade_color (&bg_rgba, &bg_rgba, 0.8);

			cairo_save (cr);
			gdk_cairo_set_source_rgba (cr, &bg_rgba);
			cairo_rectangle (cr, offset_x, yy_start + 1, for_width, yy_end - yy_start - 2);
			cairo_stroke (cr);
			cairo_restore (cr);
		}
	}

	if (self->show_marcus_bains_line) {
		ICalTime *time_now;
		GdkRGBA mb_rgba;
		const gchar *mb_color;
		gint marcus_bains_y;

		mb_color = self->marcus_bains_day_view_color;

		if (!mb_color || !gdk_rgba_parse (&mb_rgba, mb_color)) {
			mb_rgba.red = 0.878;
			mb_rgba.green = 0.106;
			mb_rgba.blue = 0.141;
			mb_rgba.alpha = 1.0;
		}

		time_now = i_cal_time_new_current_with_zone (self->zone);
		marcus_bains_y = e_cal_time_column_time_to_y (self->time_column,
			i_cal_time_get_hour (time_now), i_cal_time_get_minute (time_now));
		g_clear_object (&time_now);

		if (e_cal_day_column_rectangle_intersects (&clip_rect, 0, marcus_bains_y - 1, width, 3)) {
			cairo_save (cr);
			gdk_cairo_set_source_rgba (cr, &mb_rgba);
			cairo_set_line_width (cr, 1.5);
			cairo_move_to (cr, 0, marcus_bains_y + 0.5);
			cairo_line_to (cr, width, marcus_bains_y + 0.5);
			cairo_stroke (cr);
			cairo_restore (cr);
		}
	}

	return res;
}

static void
e_cal_day_column_get_preferred_width (GtkWidget *widget,
				      gint *out_minimum,
				      gint *out_natural)
{
	ECalDayColumn *self = E_CAL_DAY_COLUMN (widget);
	gint required_width;

	GTK_WIDGET_CLASS (e_cal_day_column_parent_class)->get_preferred_width (widget, out_minimum, out_natural);

	required_width = e_cal_day_column_get_required_width (self, NULL);

	*out_minimum = required_width;
	*out_natural = required_width;
}

static gboolean
e_cal_day_column_source_filter_cb (ESource *source,
				   gpointer user_data)
{
	ECalDayColumn *self = user_data;

	if (!e_source_has_extension (source, E_SOURCE_EXTENSION_CALENDAR) &&
	    !e_source_has_extension (source, E_SOURCE_EXTENSION_TASK_LIST))
		return FALSE;

	return !self->source_filter_func || self->source_filter_func (source, self->source_filter_user_data);
}

static void
e_cal_day_column_component_added_or_modified_cb (ECalRangeModel *model,
						 ECalClient *client,
						 ECalComponent *component,
						 gpointer user_data)
{
	ECalDayColumn *self = user_data;

	e_cal_day_column_add_component_internal (self, client, component);
}

static void
e_cal_day_column_component_removed_cb (ECalRangeModel *model,
				       ECalClient *client,
				       const gchar *uid,
				       const gchar *rid,
				       gpointer user_data)
{
	ECalDayColumn *self = user_data;

	e_cal_day_column_remove_component_internal (self, client, uid, rid);
}

static gboolean
e_cal_day_column_apply_with_transparency_cb (ECalComponentBag *bag,
					     ECalComponentBagItem *item,
					     gpointer user_data)
{
	ECalDayColumn *self = user_data;
	CompData *comp_data = item->user_data;

	if (comp_data && comp_data->widget)
		e_cal_component_widget_set_with_transparency (E_CAL_COMPONENT_WIDGET (comp_data->widget), self->with_transparency);

	return TRUE;
}

static void
e_cal_day_column_set_property (GObject *object,
			       guint prop_id,
			       const GValue *value,
			       GParamSpec *pspec)
{
	ECalDayColumn *self = E_CAL_DAY_COLUMN (object);

	switch (prop_id) {
	case PROP_TIME_COLUMN:
		self->time_column = g_value_dup_object (value);
		break;
	case PROP_TIMEZONE:
		e_cal_day_column_set_timezone (self, g_value_get_object (value));
		break;
	case PROP_EDITABLE:
		e_cal_day_column_set_editable (self, g_value_get_boolean (value));
		break;
	case PROP_SHOW_ICONS:
		e_cal_day_column_set_show_icons (self, g_value_get_boolean (value));
		break;
	case PROP_WITH_TRANSPARENCY:
		e_cal_day_column_set_with_transparency (self, g_value_get_boolean (value));
		break;
	case PROP_SHOW_MARCUS_BAINS_LINE:
		e_cal_day_column_set_show_marcus_bains_line (self, g_value_get_boolean (value));
		break;
	case PROP_MIN_COLUMN_WIDTH_ENFORCED:
		e_cal_day_column_set_min_column_width_enforced (self, g_value_get_boolean (value));
		break;
	case PROP_MIN_COLUMN_WIDTH:
		e_cal_day_column_set_min_column_width (self, g_value_get_uint (value));
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
		break;
	}
}

static void
e_cal_day_column_get_property (GObject *object,
			       guint prop_id,
			       GValue *value,
			       GParamSpec *pspec)
{
	ECalDayColumn *self = E_CAL_DAY_COLUMN (object);

	switch (prop_id) {
	case PROP_TIME_COLUMN:
		g_value_set_object (value, self->time_column);
		break;
	case PROP_TIMEZONE:
		g_value_set_object (value, e_cal_day_column_get_timezone (self));
		break;
	case PROP_EDITABLE:
		g_value_set_boolean (value, e_cal_day_column_get_editable (self));
		break;
	case PROP_SHOW_ICONS:
		g_value_set_boolean (value, e_cal_day_column_get_show_icons (self));
		break;
	case PROP_WITH_TRANSPARENCY:
		g_value_set_boolean (value, e_cal_day_column_get_with_transparency (self));
		break;
	case PROP_SHOW_MARCUS_BAINS_LINE:
		g_value_set_boolean (value, e_cal_day_column_get_show_marcus_bains_line (self));
		break;
	case PROP_MIN_COLUMN_WIDTH_ENFORCED:
		g_value_set_boolean (value, e_cal_day_column_get_min_column_width_enforced (self));
		break;
	case PROP_MIN_COLUMN_WIDTH:
		g_value_set_uint (value, e_cal_day_column_get_min_column_width (self));
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
		break;
	}
}

static void
e_cal_day_column_dispose (GObject *object)
{
	ECalDayColumn *self = E_CAL_DAY_COLUMN (object);

	g_clear_handle_id (&self->marcus_bains_timer_id, g_source_remove);

	if (self->time_column)
		g_signal_handlers_disconnect_by_func (self->time_column,
			G_CALLBACK (e_cal_day_column_time_column_layout_changed_cb), self);
	g_clear_object (&self->time_column);

	if (self->range_model)
		e_cal_range_model_prepare_dispose (self->range_model);
	g_clear_object (&self->range_model);
	g_clear_pointer (&self->ordered_hourly_items, g_ptr_array_unref);
	g_clear_object (&self->bag);

	G_OBJECT_CLASS (e_cal_day_column_parent_class)->dispose (object);
}

static void
e_cal_day_column_finalize (GObject *object)
{
	ECalDayColumn *self = E_CAL_DAY_COLUMN (object);

	g_clear_pointer (&self->highlight.uid, g_free);
	g_clear_pointer (&self->marcus_bains_day_view_color, g_free);
	g_clear_object (&self->zone);
	g_clear_object (&self->registry);

	G_OBJECT_CLASS (e_cal_day_column_parent_class)->finalize (object);
}

static void
e_cal_day_column_constructed (GObject *object)
{
	ECalDayColumn *self = E_CAL_DAY_COLUMN (object);

	G_OBJECT_CLASS (e_cal_day_column_parent_class)->constructed (object);

	g_signal_connect (self->time_column, "layout-changed",
		G_CALLBACK (e_cal_day_column_time_column_layout_changed_cb), self);

	e_cal_day_column_relayout (self);
}

static gboolean
e_cal_day_column_key_press_event (GtkWidget *widget,
				  GdkEventKey *event)
{
	ECalDayColumn *self = E_CAL_DAY_COLUMN (widget);
	guint step = e_cal_time_column_get_time_division_minutes (self->time_column);
	gboolean extend = (event->state & GDK_SHIFT_MASK) != 0;
	guint day_minutes = 24 * 60;
	guint work_start_minutes = 0;
	guint work_end_minutes = day_minutes;
	gboolean has_work_hours = FALSE;
	guint target;

	if (event->keyval != GDK_KEY_Home && event->keyval != GDK_KEY_End)
		return GTK_WIDGET_CLASS (e_cal_day_column_parent_class)->key_press_event (widget, event);

	if (self->work_day.is_working_day &&
	    self->work_day.start_minutes < self->work_day.end_minutes) {
		work_start_minutes = (self->work_day.start_minutes / step) * step;
		work_end_minutes = (self->work_day.end_minutes / step) * step;
		has_work_hours = work_start_minutes < work_end_minutes;
	}

	if (!self->selection.active) {
		self->selection.active = TRUE;
		self->selection.start_minutes = 0;
		self->selection.end_minutes = step;
	}

	switch (event->keyval) {
	case GDK_KEY_Home:
		if (has_work_hours && self->selection.start_minutes != work_start_minutes)
			target = work_start_minutes;
		else
			target = 0;

		if (extend && target > self->selection.end_minutes)
			target = 0;

		self->selection.start_minutes = target;
		if (!extend)
			self->selection.end_minutes = MIN (target + step, day_minutes);
		break;
	case GDK_KEY_End:
		if (has_work_hours && self->selection.end_minutes != work_end_minutes)
			target = work_end_minutes;
		else
			target = day_minutes;

		if (extend && target < self->selection.start_minutes)
			target = day_minutes;

		self->selection.end_minutes = target;
		if (!extend)
			self->selection.start_minutes = target > step ? target - step : 0;
		break;
	}

	self->selection.anchor_minute = self->selection.start_minutes;

	gtk_widget_queue_draw (widget);
	g_signal_emit (self, signals[SIGNAL_SELECTION_CHANGED], 0);

	return GDK_EVENT_STOP;
}

static void
e_cal_day_column_size_allocate (GtkWidget *widget,
				GtkAllocation *allocation)
{
	ECalDayColumn *self = E_CAL_DAY_COLUMN (widget);

	GTK_WIDGET_CLASS (e_cal_day_column_parent_class)->size_allocate (widget, allocation);

	if (!self->layout_frozen)
		e_cal_day_column_layout_all (self, -1, FALSE);
}

/**
 * e_cal_day_column_set_layout_frozen:
 * @self: an #ECalDayColumn
 * @frozen: whether to freeze the automatic item layout
 *
 * While @frozen, the @self no longer re-lays out its items from their
 * stored data whenever it is reallocated, letting a caller (#EDayView)
 * keep a manual geometry override on one of the item widgets alive
 * (eg. for the live preview of an edge-drag resize) without it being
 * undone by an unrelated resize elsewhere in the widget tree.
 *
 * Since: 3.64
 **/
void
e_cal_day_column_set_layout_frozen (ECalDayColumn *self,
				    gboolean frozen)
{
	g_return_if_fail (E_IS_CAL_DAY_COLUMN (self));

	self->layout_frozen = frozen;
}

static void
e_cal_day_column_map (GtkWidget *widget)
{
	GTK_WIDGET_CLASS (e_cal_day_column_parent_class)->map (widget);

	cal_day_column_marcus_bains_reschedule (E_CAL_DAY_COLUMN (widget));
}

static void
e_cal_day_column_unmap (GtkWidget *widget)
{
	ECalDayColumn *self = E_CAL_DAY_COLUMN (widget);

	g_clear_handle_id (&self->marcus_bains_timer_id, g_source_remove);

	GTK_WIDGET_CLASS (e_cal_day_column_parent_class)->unmap (widget);
}

static void
e_cal_day_column_class_init (ECalDayColumnClass *klass)
{
	GObjectClass *object_class;
	GtkWidgetClass *widget_class;

	object_class = G_OBJECT_CLASS (klass);
	object_class->constructed = e_cal_day_column_constructed;
	object_class->set_property = e_cal_day_column_set_property;
	object_class->get_property = e_cal_day_column_get_property;
	object_class->dispose = e_cal_day_column_dispose;
	object_class->finalize = e_cal_day_column_finalize;

	widget_class = GTK_WIDGET_CLASS (klass);
	widget_class->draw = e_cal_day_column_draw;
	widget_class->get_preferred_width = e_cal_day_column_get_preferred_width;
	widget_class->key_press_event = e_cal_day_column_key_press_event;
	widget_class->size_allocate = e_cal_day_column_size_allocate;
	widget_class->map = e_cal_day_column_map;
	widget_class->unmap = e_cal_day_column_unmap;

	/**
	 * ECalDayColumn:time-column:
	 *
	 * The #ECalTimeColumn providing the row layout for this day column.
	 *
	 * Since: 3.64
	 **/
	properties[PROP_TIME_COLUMN] = g_param_spec_object ("time-column", NULL, NULL,
		E_TYPE_CAL_TIME_COLUMN,
		G_PARAM_READWRITE |
		G_PARAM_CONSTRUCT_ONLY |
		G_PARAM_STATIC_STRINGS);

	/**
	 * ECalDayColumn:timezone:
	 *
	 * The timezone to be used for time calculations.
	 *
	 * Since: 3.64
	 **/
	properties[PROP_TIMEZONE] = g_param_spec_object ("timezone", NULL, NULL,
		I_CAL_TYPE_TIMEZONE,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	/**
	 * ECalDayColumn:editable:
	 *
	 * Whether the user can select a time range in the column with
	 * the mouse or the keyboard, and whether a click on an already-
	 * selected/focused component shown in the column can turn it
	 * into direct editing of its summary.
	 *
	 * Since: 3.64
	 **/
	properties[PROP_EDITABLE] = g_param_spec_boolean ("editable", NULL, NULL,
		FALSE,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	/**
	 * ECalDayColumn:show-icons:
	 *
	 * Whether to show icons with the components, indicating their
	 * properties, such as whether they have a reminder.
	 *
	 * Since: 3.64
	 **/
	properties[PROP_SHOW_ICONS] = g_param_spec_boolean ("show-icons", NULL, NULL,
		FALSE,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	/**
	 * ECalDayColumn:with-transparency:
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

	/**
	 * ECalDayColumn:show-marcus-bains-line:
	 *
	 * Whether to draw a "Marcus Bains" line at the current time.
	 *
	 * Since: 3.64
	 **/
	properties[PROP_SHOW_MARCUS_BAINS_LINE] = g_param_spec_boolean ("show-marcus-bains-line", NULL, NULL,
		FALSE,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	/**
	 * ECalDayColumn:min-column-width-enforced:
	 *
	 * Whether clashing events are kept at least %MIN_COLUMN_WIDTH wide,
	 * making the column request more space (and scroll) instead of
	 * squeezing columns proportionally to whatever width is available.
	 * Meant to be disabled when several #ECalDayColumn are shown
	 * side by side, so one day's clashes do not widen the whole view.
	 *
	 * Since: 3.64
	 **/
	properties[PROP_MIN_COLUMN_WIDTH_ENFORCED] = g_param_spec_boolean ("min-column-width-enforced", NULL, NULL,
		TRUE,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	/**
	 * ECalDayColumn:min-column-width:
	 *
	 * The minimum width, in pixels, a clashing event column is allowed
	 * to shrink to when #ECalDayColumn:min-column-width-enforced is %TRUE.
	 *
	 * Since: 3.64
	 **/
	properties[PROP_MIN_COLUMN_WIDTH] = g_param_spec_uint ("min-column-width", NULL, NULL,
		1, G_MAXUINT, MIN_COLUMN_WIDTH,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	g_object_class_install_properties (object_class, N_PROPS, properties);

	/**
	 * ECalDayColumn::selection-changed:
	 * @self: an #ECalDayColumn
	 *
	 * Emitted when the user changes the selected time range with
	 * the mouse or the keyboard. Not emitted for
	 * e_cal_day_column_set_selection().
	 *
	 * Since: 3.64
	 **/
	signals[SIGNAL_SELECTION_CHANGED] = g_signal_new ("selection-changed",
		G_TYPE_FROM_CLASS (klass),
		G_SIGNAL_RUN_LAST,
		0, NULL, NULL, NULL,
		G_TYPE_NONE, 0);

	/**
	 * ECalDayColumn::marcus-bains-tick:
	 * @self: an #ECalDayColumn
	 *
	 * Emitted once a minute, whenever the "Marcus Bains" line is shown,
	 * right after it had been moved to the current time. Can be used to
	 * notice a midnight rollover and re-evaluate which day is "today".
	 *
	 * Since: 3.64
	 **/
	signals[SIGNAL_MARCUS_BAINS_TICK] = g_signal_new ("marcus-bains-tick",
		G_TYPE_FROM_CLASS (klass),
		G_SIGNAL_RUN_LAST,
		0, NULL, NULL, NULL,
		G_TYPE_NONE, 0);

	/**
	 * ECalDayColumn::summary-edited:
	 * @self: an #ECalDayColumn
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

	gtk_widget_class_set_css_name (widget_class, "ECalDayColumn");
	gtk_widget_class_set_accessible_type (widget_class, EA_TYPE_CAL_DAY_COLUMN);
}

static void
e_cal_day_column_init (ECalDayColumn *self)
{
	/* GtkFixed is windowless by default, which means button/motion events
	 * landing on this widget are only ever delivered to whichever windowed
	 * ancestor they fall within (eg. the scrolled window's viewport), never
	 * to this specific column -- gtk_widget_add_events() alone is not
	 * enough to receive them here. */
	gtk_widget_set_has_window (GTK_WIDGET (self), TRUE);
	gtk_widget_set_can_focus (GTK_WIDGET (self), TRUE);
	gtk_widget_add_events (GTK_WIDGET (self),
		GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK | GDK_LEAVE_NOTIFY_MASK);

	self->min_column_width_enforced = TRUE;
	self->min_column_width = MIN_COLUMN_WIDTH;
	self->with_transparency = TRUE;

	self->work_day.is_working_day = TRUE;
	self->work_day.end_minutes = 24 * 60;
	e_utils_get_theme_color (GTK_WIDGET (self), "theme_base_color", E_UTILS_DEFAULT_THEME_BASE_COLOR, &self->work_day.working_rgba);
	self->work_day.non_working_rgba = self->work_day.working_rgba;
	self->work_day.today_rgba = self->work_day.working_rgba;

	self->bag = e_cal_component_bag_new ();
	g_signal_connect (self->bag, "added",
		G_CALLBACK (e_cal_day_column_bag_added_cb), self);
	g_signal_connect (self->bag, "removed",
		G_CALLBACK (e_cal_day_column_bag_removed_cb), self);
	g_signal_connect (self->bag, "item-changed",
		G_CALLBACK (e_cal_day_column_bag_item_changed_cb), self);
	g_signal_connect (self->bag, "span-changed",
		G_CALLBACK (e_cal_day_column_bag_span_changed_cb), self);
	g_signal_connect (self->bag, "notify::n-items",
		G_CALLBACK (e_cal_day_column_bag_notify_n_items_cb), self);
	g_signal_connect (self->bag, "notify::n-spans",
		G_CALLBACK (e_cal_day_column_bag_notify_n_spans_cb), self);
}

/**
 * e_cal_day_column_new:
 * @client_cache: an #EClientCache
 * @alert_sink: an #EAlertSink
 * @time_column: an #ECalTimeColumn to use for the row layout
 * @source_filter_func: (optional): optional filtering callback to allow/disallow chosen sources; can be %NULL
 * @source_filter_user_data: (optional): user data for the @source_filter_func
 *
 * Creates a new #ECalDayColumn. The @client_cache is used to get the #ECalClient-s from.
 * The @alert_sink is used to run operations in a dedicated thread.
 *
 * Returns: (transfer full): a new #ECalDayColumn
 *
 * Since: 3.64
 **/
ECalDayColumn *
e_cal_day_column_new (EClientCache *client_cache,
		      EAlertSink *alert_sink,
		      ECalTimeColumn *time_column,
		      ECalRangeModelSourceFilterFunc source_filter_func,
		      gpointer source_filter_user_data)
{
	ECalDayColumn *self;

	g_return_val_if_fail (E_IS_CLIENT_CACHE (client_cache), NULL);
	g_return_val_if_fail (E_IS_ALERT_SINK (alert_sink), NULL);
	g_return_val_if_fail (E_IS_CAL_TIME_COLUMN (time_column), NULL);

	self = g_object_new (E_TYPE_CAL_DAY_COLUMN,
		"width-request", 50,
		"time-column", time_column,
		NULL);

	self->source_filter_func = source_filter_func;
	self->source_filter_user_data = source_filter_user_data;

	self->registry = e_client_cache_ref_registry (client_cache);
	self->range_model = e_cal_range_model_new (client_cache, alert_sink,
		e_cal_day_column_source_filter_cb, self);

	g_signal_connect (self->range_model, "component-added",
		G_CALLBACK (e_cal_day_column_component_added_or_modified_cb), self);
	g_signal_connect (self->range_model, "component-modified",
		G_CALLBACK (e_cal_day_column_component_added_or_modified_cb), self);
	g_signal_connect (self->range_model, "component-removed",
		G_CALLBACK (e_cal_day_column_component_removed_cb), self);

	return self;
}

/**
 * e_cal_day_column_new_for_model:
 * @registry: an #ESourceRegistry
 * @time_column: an #ECalTimeColumn to use for the row layout
 *
 * Creates a new #ECalDayColumn which does not run its own query against
 * the data server. The caller is responsible for feeding it components
 * with e_cal_day_column_add_component() and e_cal_day_column_remove_component(),
 * and for setting the shown range with e_cal_day_column_set_range() before
 * adding any component.
 *
 * Returns: (transfer full): a new #ECalDayColumn
 *
 * Since: 3.64
 **/
ECalDayColumn *
e_cal_day_column_new_for_model (ESourceRegistry *registry,
				ECalTimeColumn *time_column)
{
	ECalDayColumn *self;

	g_return_val_if_fail (E_IS_SOURCE_REGISTRY (registry), NULL);
	g_return_val_if_fail (E_IS_CAL_TIME_COLUMN (time_column), NULL);

	self = g_object_new (E_TYPE_CAL_DAY_COLUMN,
		"width-request", 50,
		"time-column", time_column,
		NULL);

	self->registry = g_object_ref (registry);

	return self;
}

/**
 * e_cal_day_column_get_time_column:
 * @self: an #ECalDayColumn
 *
 * Returns: (transfer none): the #ECalTimeColumn the @self uses for row layout
 *
 * Since: 3.64
 **/
ECalTimeColumn *
e_cal_day_column_get_time_column (ECalDayColumn *self)
{
	g_return_val_if_fail (E_IS_CAL_DAY_COLUMN (self), NULL);

	return self->time_column;
}

/**
 * e_cal_day_column_add_component:
 * @self: an #ECalDayColumn
 * @client: an #ECalClient the @comp belongs to
 * @comp: an #ECalComponent to add
 *
 * Adds a @comp into the @self. This can be called only when the @self
 * had been created with e_cal_day_column_new_for_model().
 *
 * Since: 3.64
 **/
void
e_cal_day_column_add_component (ECalDayColumn *self,
				ECalClient *client,
				ECalComponent *comp)
{
	g_return_if_fail (E_IS_CAL_DAY_COLUMN (self));
	g_return_if_fail (self->range_model == NULL);

	e_cal_day_column_add_component_internal (self, client, comp);
}

/**
 * e_cal_day_column_remove_component:
 * @self: an #ECalDayColumn
 * @client: an #ECalClient the component belongs to
 * @uid: a UID of the component to remove
 * @rid: (nullable): an optional recurrence ID of the component to remove
 *
 * Removes a component from the @self. This can be called only when
 * the @self had been created with e_cal_day_column_new_for_model().
 *
 * Since: 3.64
 **/
void
e_cal_day_column_remove_component (ECalDayColumn *self,
				   ECalClient *client,
				   const gchar *uid,
				   const gchar *rid)
{
	g_return_if_fail (E_IS_CAL_DAY_COLUMN (self));
	g_return_if_fail (self->range_model == NULL);

	e_cal_day_column_remove_component_internal (self, client, uid, rid);
}

/**
 * e_cal_day_column_set_timezone:
 * @self: an #ECalDayColumn
 * @zone: (nullable): an #ICalTimezone
 *
 * Sets an #ICalTimezone to be used for the time calculations.
 * If @zone is %NULL, uses the current configured user time zone.
 *
 * Since: 3.64
 **/
void
e_cal_day_column_set_timezone (ECalDayColumn *self,
			       ICalTimezone *zone)
{
	g_return_if_fail (E_IS_CAL_DAY_COLUMN (self));
	if (zone)
		g_return_if_fail (I_CAL_IS_TIMEZONE (zone));

	if (!zone) {
		zone = calendar_config_get_icaltimezone ();
		if (!zone)
			zone = i_cal_timezone_get_utc_timezone ();
	}

	if (g_set_object (&self->zone, zone)) {
		g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_TIMEZONE]);

		if (self->range_model)
			e_cal_range_model_set_timezone (self->range_model, zone);
		e_cal_component_bag_set_timezone (self->bag, zone);
	}
}

/**
 * e_cal_day_column_get_timezone:
 * @self: an #ECalDayColumn
 *
 * Gets an #ICalTimezone for the time calculations.
 *
 * Returns: (transfer none): a timezone to use for the time calculations.
 *
 * Since: 3.64
 **/
ICalTimezone *
e_cal_day_column_get_timezone (ECalDayColumn *self)
{
	g_return_val_if_fail (E_IS_CAL_DAY_COLUMN (self), NULL);

	return self->zone;
}

/**
 * e_cal_day_column_set_range:
 * @self: an #ECalDayColumn
 * @start: the range start
 * @start: the range end
 *
 * Set the range to be shown in the @self. It should be 24 hours long.
 *
 * Since: 3.64
 **/
void
e_cal_day_column_set_range (ECalDayColumn *self,
			    time_t start,
			    time_t end)
{
	g_return_if_fail (E_IS_CAL_DAY_COLUMN (self));

	if (self->range_model) {
		e_cal_range_model_set_range (self->range_model, start, end);
	} else {
		self->ext_range_start = start;
		self->ext_range_end = end;
	}
}

/**
 * e_cal_day_column_get_range:
 * @self: an #ECalDayColumn
 * @out_start: (out): location to set the range start to
 * @out_end: (out): location to set the range end to
 *
 * Get currently used range for the @self.
 *
 * Since: 3.64
 **/
void
e_cal_day_column_get_range (ECalDayColumn *self,
			    time_t *out_start,
			    time_t *out_end)
{
	g_return_if_fail (E_IS_CAL_DAY_COLUMN (self));

	if (self->range_model) {
		e_cal_range_model_get_range (self->range_model, out_start, out_end);
	} else {
		if (out_start)
			*out_start = self->ext_range_start;
		if (out_end)
			*out_end = self->ext_range_end;
	}
}

/**
 * e_cal_day_column_layout_for_width:
 * @self: an #ECalDayColumn
 * @min_width: minimum width to allocate and layout the @self for
 *
 * Layout the components in the @self in a way to use at least @min_width width.
 * It can use more, when the @min_width is too small to cover all spans.
 *
 * Since: 3.64
 **/
void
e_cal_day_column_layout_for_width (ECalDayColumn *self,
				   guint min_width)
{
	g_return_if_fail (E_IS_CAL_DAY_COLUMN (self));

	e_cal_day_column_layout_all (self, min_width, FALSE);
}

/**
 * e_cal_day_column_highlight_time:
 * @self: an #ECalDayColumn
 * @client: (nullable): an optional #ECalClient, or %NULL
 * @uid: (nullable): an optional UID of the component the range corresponds to
 * @hour_start: hour of the highlight start within the @self day range
 * @minute_start: minute of the highlight start within the @self day range
 * @hour_end: hour of the highlight end within the @self day range
 * @minute_end: minute of the highlight end within the @self day range
 * @bg_rgba_freetime: (nullable): a #GdkRGBA for the background when the time range does not clash with other components, or %NULL
 * @bg_rgba_clash: (nullable): a #GdkRGBA for the background when the time range does not clash with other components, or %NULL
 *
 * Sets a time range to be highlighted in the day column with a background @bg_rgba_freetime
 * or @bg_rgba_clash, depending whether the time range is or is not occupied by other components.
 * The @client and @uid provide a reference to an existing component this range references,
 * use %NULL for a new range. The hour/minute are within the day the @self shows. Using
 * hour 23 and minute 60 is a valid use case.
 *
 * When the times are out of range or the @bg_rgba_freetime or @bg_rgba_clash
 * are %NULL, then any previous highlight area is unset.
 *
 * Since: 3.64
 **/
void
e_cal_day_column_highlight_time (ECalDayColumn *self,
				 ECalClient *client,
				 const gchar *uid,
				 guint hour_start,
				 guint minute_start,
				 guint hour_end,
				 guint minute_end,
				 const GdkRGBA *bg_rgba_freetime,
				 const GdkRGBA *bg_rgba_clash)
{
	gboolean changed;
	gboolean was_active;

	g_return_if_fail (E_IS_CAL_DAY_COLUMN (self));

	was_active = self->highlight.active;

	if (hour_start < 24 && minute_start <= 60 && hour_end < 24 && minute_end <= 60 &&
	    bg_rgba_freetime && bg_rgba_clash) {
		guint start_minutes = 60 * hour_start + minute_start;
		guint end_minutes = 60 * hour_end + minute_end;

		changed = !self->highlight.active ||
			client != self->highlight.client ||
			g_strcmp0 (uid, self->highlight.uid) != 0 ||
			start_minutes != self->highlight.start_minutes ||
			end_minutes != self->highlight.end_minutes ||
			!gdk_rgba_equal (bg_rgba_freetime, &self->highlight.bg_rgba_freetime) ||
			!gdk_rgba_equal (bg_rgba_clash, &self->highlight.bg_rgba_clash);

		if (changed) {
			self->highlight.active = TRUE;

			if (start_minutes <= end_minutes) {
				self->highlight.start_minutes = start_minutes;
				self->highlight.end_minutes = end_minutes;
			} else {
				self->highlight.start_minutes = end_minutes;
				self->highlight.end_minutes = start_minutes;
			}

			self->highlight.bg_rgba_freetime = *bg_rgba_freetime;
			self->highlight.fg_rgba_freetime = e_utils_get_text_color_for_background (bg_rgba_freetime);
			self->highlight.bg_rgba_clash = *bg_rgba_clash;
			self->highlight.fg_rgba_clash = e_utils_get_text_color_for_background (bg_rgba_clash);
			self->highlight.fg_rgba_freetime.alpha = self->highlight.bg_rgba_freetime.alpha;
			self->highlight.fg_rgba_clash.alpha = self->highlight.bg_rgba_clash.alpha;

			self->highlight.client = client;
			if (g_strcmp0 (self->highlight.uid, uid) != 0) {
				g_clear_pointer (&self->highlight.uid, g_free);
				self->highlight.uid = g_strdup (uid);
			}

			self->highlight.clashes = e_cal_day_column_check_highlight_clashes (self);
		}
	} else {
		changed = self->highlight.active;

		self->highlight.active = FALSE;
		g_clear_pointer (&self->highlight.uid, g_free);
	}

	if (changed) {
		if (self->highlight.active != was_active) {
			e_cal_day_column_relayout (self);
		} else {
			gtk_widget_queue_draw (GTK_WIDGET (self));
		}
	}
}

/**
 * e_cal_day_column_get_editable:
 * @self: an #ECalDayColumn
 *
 * Returns: whether the @self is editable, that is, whether the user
 *    can select a time range in it with the mouse or the keyboard
 *
 * Since: 3.64
 **/
gboolean
e_cal_day_column_get_editable (ECalDayColumn *self)
{
	g_return_val_if_fail (E_IS_CAL_DAY_COLUMN (self), FALSE);

	return self->editable;
}

static gboolean
e_cal_day_column_apply_editable_cb (ECalComponentBag *bag,
				    ECalComponentBagItem *item,
				    gpointer user_data)
{
	ECalDayColumn *self = user_data;
	CompData *comp_data = item->user_data;

	if (comp_data && comp_data->widget)
		e_cal_component_widget_set_editable (E_CAL_COMPONENT_WIDGET (comp_data->widget), self->editable);

	return TRUE;
}

/**
 * e_cal_day_column_set_editable:
 * @self: an #ECalDayColumn
 * @editable: whether the @self should be editable
 *
 * Sets whether a click on an already-selected/focused component
 * shown in the @self can turn it into direct editing of its summary.
 * This has no effect on the mouse/keyboard time range selection,
 * which is always available.
 *
 * Since: 3.64
 **/
void
e_cal_day_column_set_editable (ECalDayColumn *self,
			       gboolean editable)
{
	g_return_if_fail (E_IS_CAL_DAY_COLUMN (self));

	editable = !!editable;

	if (self->editable == editable)
		return;

	self->editable = editable;

	e_cal_component_bag_foreach (self->bag, e_cal_day_column_apply_editable_cb, self);

	g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_EDITABLE]);
}

/**
 * e_cal_day_column_get_show_icons:
 * @self: an #ECalDayColumn
 *
 * Returns: whether the components shown in the @self have icons
 *
 * Since: 3.64
 **/
gboolean
e_cal_day_column_get_show_icons (ECalDayColumn *self)
{
	g_return_val_if_fail (E_IS_CAL_DAY_COLUMN (self), FALSE);

	return self->show_icons;
}

static gboolean
e_cal_day_column_apply_show_icons_cb (ECalComponentBag *bag,
				      ECalComponentBagItem *item,
				      gpointer user_data)
{
	ECalDayColumn *self = user_data;
	CompData *comp_data = item->user_data;

	if (comp_data && comp_data->widget)
		e_cal_component_widget_set_show_icons (E_CAL_COMPONENT_WIDGET (comp_data->widget), self->show_icons);

	return TRUE;
}

/**
 * e_cal_day_column_set_show_icons:
 * @self: an #ECalDayColumn
 * @show_icons: whether the components shown in the @self should have icons
 *
 * Sets whether the components shown in the @self have icons indicating
 * their properties.
 *
 * Since: 3.64
 **/
void
e_cal_day_column_set_show_icons (ECalDayColumn *self,
				 gboolean show_icons)
{
	g_return_if_fail (E_IS_CAL_DAY_COLUMN (self));

	show_icons = !!show_icons;

	if (self->show_icons == show_icons)
		return;

	self->show_icons = show_icons;

	e_cal_component_bag_foreach (self->bag, e_cal_day_column_apply_show_icons_cb, self);
	gtk_widget_queue_resize (GTK_WIDGET (self));

	g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_SHOW_ICONS]);
}

/**
 * e_cal_day_column_get_with_transparency:
 * @self: an #ECalDayColumn
 *
 * Returns: whether the components shown in the @self are drawn with
 *    transparency when marked as free
 *
 * Since: 3.64
 **/
gboolean
e_cal_day_column_get_with_transparency (ECalDayColumn *self)
{
	g_return_val_if_fail (E_IS_CAL_DAY_COLUMN (self), TRUE);

	return self->with_transparency;
}

/**
 * e_cal_day_column_set_with_transparency:
 * @self: an #ECalDayColumn
 * @with_transparency: whether the components shown in the @self should
 *    be drawn with transparency when marked as free
 *
 * Sets whether the components shown in the @self are drawn with
 * transparency when marked as free.
 *
 * Since: 3.64
 **/
void
e_cal_day_column_set_with_transparency (ECalDayColumn *self,
					gboolean with_transparency)
{
	g_return_if_fail (E_IS_CAL_DAY_COLUMN (self));

	with_transparency = !!with_transparency;

	if (self->with_transparency == with_transparency)
		return;

	self->with_transparency = with_transparency;

	e_cal_component_bag_foreach (self->bag, e_cal_day_column_apply_with_transparency_cb, self);

	g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_WITH_TRANSPARENCY]);
}

/**
 * e_cal_day_column_get_show_marcus_bains_line:
 * @self: an #ECalDayColumn
 *
 * Returns: whether the @self draws a "Marcus Bains" line at the
 *    current time
 *
 * Since: 3.64
 **/
gboolean
e_cal_day_column_get_show_marcus_bains_line (ECalDayColumn *self)
{
	g_return_val_if_fail (E_IS_CAL_DAY_COLUMN (self), FALSE);

	return self->show_marcus_bains_line;
}

/**
 * e_cal_day_column_set_show_marcus_bains_line:
 * @self: an #ECalDayColumn
 * @show_line: whether to show the line
 *
 * Sets whether the @self should draw a "Marcus Bains" line at the
 * current time.
 *
 * Since: 3.64
 **/
void
e_cal_day_column_set_show_marcus_bains_line (ECalDayColumn *self,
					     gboolean show_line)
{
	g_return_if_fail (E_IS_CAL_DAY_COLUMN (self));

	show_line = !!show_line;

	if (self->show_marcus_bains_line == show_line)
		return;

	self->show_marcus_bains_line = show_line;

	cal_day_column_marcus_bains_reschedule (self);
	gtk_widget_queue_draw (GTK_WIDGET (self));

	g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_SHOW_MARCUS_BAINS_LINE]);
}

/**
 * e_cal_day_column_set_marcus_bains_day_view_color:
 * @self: an #ECalDayColumn
 * @color: (nullable): a color to paint the "Marcus Bains" line with, as a
 *    string parseable by gdk_rgba_parse(), or %NULL to use the built-in
 *    default
 *
 * Sets the color to paint the "Marcus Bains" line with, when the @self
 * shows it. See e_cal_day_column_set_show_marcus_bains_line().
 *
 * Since: 3.64
 **/
void
e_cal_day_column_set_marcus_bains_day_view_color (ECalDayColumn *self,
						  const gchar *color)
{
	g_return_if_fail (E_IS_CAL_DAY_COLUMN (self));

	if (g_strcmp0 (self->marcus_bains_day_view_color, color) == 0)
		return;

	g_free (self->marcus_bains_day_view_color);
	self->marcus_bains_day_view_color = g_strdup (color);

	if (self->show_marcus_bains_line)
		gtk_widget_queue_draw (GTK_WIDGET (self));
}

/**
 * e_cal_day_column_set_work_day_info:
 * @self: an #ECalDayColumn
 * @is_working_day: whether the day the @self shows is a working day
 * @start_minutes: start of the working hours, in minutes since midnight
 * @end_minutes: end of the working hours, in minutes since midnight
 * @is_today: whether the day the @self shows is "today"
 *
 * Sets which part of the day, if any, are the working hours, and whether
 * the shown day is "today", to paint the background accordingly.
 *
 * Since: 3.64
 **/
void
e_cal_day_column_set_work_day_info (ECalDayColumn *self,
				    gboolean is_working_day,
				    guint start_minutes,
				    guint end_minutes,
				    gboolean is_today)
{
	g_return_if_fail (E_IS_CAL_DAY_COLUMN (self));

	is_working_day = !!is_working_day;
	is_today = !!is_today;

	if (self->work_day.is_working_day == is_working_day &&
	    self->work_day.start_minutes == start_minutes &&
	    self->work_day.end_minutes == end_minutes &&
	    self->work_day.is_today == is_today)
		return;

	self->work_day.is_working_day = is_working_day;
	self->work_day.start_minutes = start_minutes;
	self->work_day.end_minutes = end_minutes;
	self->work_day.is_today = is_today;

	gtk_widget_queue_draw (GTK_WIDGET (self));
}

/**
 * e_cal_day_column_set_work_day_colors:
 * @self: an #ECalDayColumn
 * @working_rgba: background color to use for the working hours
 * @non_working_rgba: background color to use for the non-working hours
 * @today_rgba: background color to use for the working hours of "today"
 *
 * Sets the theme-derived colors to paint the working/non-working hours
 * background with. See e_calendar_view_get_theme_colors().
 *
 * Since: 3.64
 **/
void
e_cal_day_column_set_work_day_colors (ECalDayColumn *self,
				      const GdkRGBA *working_rgba,
				      const GdkRGBA *non_working_rgba,
				      const GdkRGBA *today_rgba)
{
	g_return_if_fail (E_IS_CAL_DAY_COLUMN (self));
	g_return_if_fail (working_rgba != NULL);
	g_return_if_fail (non_working_rgba != NULL);
	g_return_if_fail (today_rgba != NULL);

	self->work_day.working_rgba = *working_rgba;
	self->work_day.non_working_rgba = *non_working_rgba;
	self->work_day.today_rgba = *today_rgba;

	gtk_widget_queue_draw (GTK_WIDGET (self));
}

/**
 * e_cal_day_column_get_min_column_width_enforced:
 * @self: an #ECalDayColumn
 *
 * Returns: whether clashing events are kept at least %MIN_COLUMN_WIDTH
 *    wide, triggering scrolling, instead of being squeezed proportionally
 *
 * Since: 3.64
 **/
gboolean
e_cal_day_column_get_min_column_width_enforced (ECalDayColumn *self)
{
	g_return_val_if_fail (E_IS_CAL_DAY_COLUMN (self), FALSE);

	return self->min_column_width_enforced;
}

/**
 * e_cal_day_column_set_min_column_width_enforced:
 * @self: an #ECalDayColumn
 * @enforced: whether to enforce %MIN_COLUMN_WIDTH
 *
 * Sets whether clashing events are kept at least %MIN_COLUMN_WIDTH wide,
 * triggering scrolling, instead of being squeezed proportionally to fit
 * whatever width @self is given. Disable this when several #ECalDayColumn
 * are shown side by side, so one day's clashes do not widen the whole view.
 *
 * Since: 3.64
 **/
void
e_cal_day_column_set_min_column_width_enforced (ECalDayColumn *self,
						gboolean enforced)
{
	g_return_if_fail (E_IS_CAL_DAY_COLUMN (self));

	enforced = !!enforced;

	if (self->min_column_width_enforced == enforced)
		return;

	self->min_column_width_enforced = enforced;

	e_cal_day_column_relayout (self);

	g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_MIN_COLUMN_WIDTH_ENFORCED]);
}

/**
 * e_cal_day_column_get_min_column_width:
 * @self: an #ECalDayColumn
 *
 * Returns: the minimum width, in pixels, a clashing event column is
 *    allowed to shrink to when #ECalDayColumn:min-column-width-enforced
 *    is %TRUE
 *
 * Since: 3.64
 **/
guint
e_cal_day_column_get_min_column_width (ECalDayColumn *self)
{
	g_return_val_if_fail (E_IS_CAL_DAY_COLUMN (self), MIN_COLUMN_WIDTH);

	return self->min_column_width;
}

/**
 * e_cal_day_column_set_min_column_width:
 * @self: an #ECalDayColumn
 * @min_column_width: the minimum column width to set, in pixels
 *
 * Sets the minimum width, in pixels, a clashing event column is allowed
 * to shrink to when #ECalDayColumn:min-column-width-enforced is %TRUE.
 *
 * Since: 3.64
 **/
void
e_cal_day_column_set_min_column_width (ECalDayColumn *self,
				       guint min_column_width)
{
	g_return_if_fail (E_IS_CAL_DAY_COLUMN (self));
	g_return_if_fail (min_column_width > 0);

	if (self->min_column_width == min_column_width)
		return;

	self->min_column_width = min_column_width;

	e_cal_day_column_relayout (self);

	g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_MIN_COLUMN_WIDTH]);
}

/**
 * e_cal_day_column_get_selection:
 * @self: an #ECalDayColumn
 * @out_start_minute: (out) (optional): return location for the selection
 *    start, as minutes since midnight
 * @out_end_minute: (out) (optional): return location for the selection
 *    end, as minutes since midnight
 *
 * Returns: %TRUE if the @self has an active selection, %FALSE otherwise
 *
 * Since: 3.64
 **/
gboolean
e_cal_day_column_get_selection (ECalDayColumn *self,
				guint *out_start_minute,
				guint *out_end_minute)
{
	g_return_val_if_fail (E_IS_CAL_DAY_COLUMN (self), FALSE);

	if (!self->selection.active)
		return FALSE;

	if (out_start_minute)
		*out_start_minute = self->selection.start_minutes;
	if (out_end_minute)
		*out_end_minute = self->selection.end_minutes;

	return TRUE;
}

/**
 * e_cal_day_column_get_anchor_minute:
 * @self: an #ECalDayColumn
 *
 * Gets the minute since midnight where the current selection was
 * anchored, that is, the end which does not move while the selection
 * is being extended by dragging or by the keyboard. Only meaningful
 * while e_cal_day_column_get_selection() returns %TRUE.
 *
 * Returns: the anchor minute of the current selection
 *
 * Since: 3.64
 **/
guint
e_cal_day_column_get_anchor_minute (ECalDayColumn *self)
{
	g_return_val_if_fail (E_IS_CAL_DAY_COLUMN (self), 0);

	return self->selection.anchor_minute;
}

/**
 * e_cal_day_column_set_selection:
 * @self: an #ECalDayColumn
 * @has_selection: whether the @self should have an active selection
 * @start_minute: the selection start, as minutes since midnight
 * @end_minute: the selection end, as minutes since midnight
 *
 * Sets the selected time range of the @self programmatically, without
 * emitting #ECalDayColumn::selection-changed. This is meant for a
 * container coordinating selection across several day columns, such
 * as moving the selection into this column from a neighboring one.
 *
 * Since: 3.64
 **/
void
e_cal_day_column_set_selection (ECalDayColumn *self,
				gboolean has_selection,
				guint start_minute,
				guint end_minute)
{
	g_return_if_fail (E_IS_CAL_DAY_COLUMN (self));

	if (has_selection) {
		g_return_if_fail (start_minute <= end_minute);
		g_return_if_fail (end_minute <= 24 * 60);
	}

	self->selection.active = has_selection;

	if (has_selection) {
		self->selection.start_minutes = start_minute;
		self->selection.end_minutes = end_minute;
		self->selection.anchor_minute = start_minute;
	}

	gtk_widget_queue_draw (GTK_WIDGET (self));
}

/**
 * e_cal_day_column_get_range_model:
 * @self: an #ECalDayColumn
 *
 * Gets the #ECalRangeModel the @self uses to query its own components,
 * so an external owner can independently subscribe to the same live
 * feed (eg. to build its own, separate display of some of the same
 * components). Only non-%NULL for a @self created with e_cal_day_column_new();
 * a @self created with e_cal_day_column_new_for_model() has no range model
 * of its own.
 *
 * Returns: (transfer none) (nullable): the #ECalRangeModel of the @self, or %NULL
 *
 * Since: 3.64
 **/
ECalRangeModel *
e_cal_day_column_get_range_model (ECalDayColumn *self)
{
	g_return_val_if_fail (E_IS_CAL_DAY_COLUMN (self), NULL);

	return self->range_model;
}

/**
 * e_cal_day_column_get_ordered_items:
 * @self: an #ECalDayColumn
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
e_cal_day_column_get_ordered_items (ECalDayColumn *self)
{
	g_return_val_if_fail (E_IS_CAL_DAY_COLUMN (self), NULL);

	if (!self->ordered_hourly_items)
		e_cal_day_column_rebuild_ordered_hourly_items (self);

	return self->ordered_hourly_items;
}

/**
 * e_cal_day_column_get_item_widget:
 * @item: an #ECalComponentBagItem, as returned by e_cal_day_column_get_ordered_items()
 *
 * Gets the #ECalComponentWidget showing the @item.
 *
 * Returns: (transfer none) (nullable): the widget showing the @item, or %NULL
 *
 * Since: 3.64
 **/
GtkWidget *
e_cal_day_column_get_item_widget (ECalComponentBagItem *item)
{
	CompData *comp_data;

	g_return_val_if_fail (item != NULL, NULL);

	comp_data = item->user_data;

	return comp_data ? comp_data->widget : NULL;
}

/**
 * e_cal_day_column_update_selection_states:
 * @self: an #ECalDayColumn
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
e_cal_day_column_update_selection_states (ECalDayColumn *self,
					  GHashTable *selected_events)
{
	GPtrArray *items;
	guint ii;
	gboolean has_selected_event = FALSE;

	g_return_if_fail (E_IS_CAL_DAY_COLUMN (self));

	items = e_cal_day_column_get_ordered_items (self);

	for (ii = 0; items && ii < items->len; ii++) {
		ECalComponentBagItem *item = g_ptr_array_index (items, ii);
		CompData *comp_data = item->user_data;
		ECalendarViewSelectionData tmp = { item->client, NULL, (gchar *) item->uid, (gchar *) item->rid };
		gboolean selected = selected_events && g_hash_table_contains (selected_events, &tmp);

		has_selected_event = has_selected_event || selected;

		if (comp_data && comp_data->widget)
			e_cal_component_widget_set_selected (E_CAL_COMPONENT_WIDGET (comp_data->widget), selected);
	}

	if (self->has_selected_event != has_selected_event) {
		self->has_selected_event = has_selected_event;
		gtk_widget_queue_draw (GTK_WIDGET (self));
	}
}

/**
 * e_cal_day_column_get_is_editing:
 * @self: an #ECalDayColumn
 *
 * Returns: whether any component widget shown in the @self currently
 *    shows direct editing of the component summary
 *
 * Since: 3.64
 **/
gboolean
e_cal_day_column_get_is_editing (ECalDayColumn *self)
{
	GPtrArray *items;
	guint ii;

	g_return_val_if_fail (E_IS_CAL_DAY_COLUMN (self), FALSE);

	items = e_cal_day_column_get_ordered_items (self);

	for (ii = 0; items && ii < items->len; ii++) {
		ECalComponentBagItem *item = g_ptr_array_index (items, ii);
		GtkWidget *widget = e_cal_day_column_get_item_widget (item);

		if (widget && e_cal_component_widget_is_editing (E_CAL_COMPONENT_WIDGET (widget)))
			return TRUE;
	}

	return FALSE;
}

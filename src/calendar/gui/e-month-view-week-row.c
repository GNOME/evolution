/*
 * SPDX-FileCopyrightText: (C) 2026 Red Hat (www.redhat.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "evolution-config.h"

#include <gtk/gtk.h>
#include <libecal/libecal.h>

#include "e-util/e-util.h"
#include "comp-util.h"
#include "e-cal-component-widget.h"
#include "e-cal-model.h"
#include "e-week-view-day-popover.h"
#include "e-month-view-common.h"

#include "ea-month-view-week-row.h"
#include "e-month-view-week-row.h"

#define MONTH_VIEW_OVERFLOW_MARGIN 2
#define MONTH_VIEW_HEADER_MARGIN 4

enum {
	PROP_0,
	PROP_SHOW_END_TIME,
	PROP_EDITABLE,
	PROP_SHOW_ICONS,
	PROP_WITH_TRANSPARENCY,
	PROP_SHOW_WEEK_NUMBERS
};

typedef enum {
	ROW_GROUP_NORMAL,
	ROW_GROUP_COMPRESSED_FIRST,
	ROW_GROUP_COMPRESSED_SECOND
} RowGroup;

typedef struct _RowItemData {
	GtkWidget *widget;
	gboolean attached;
	gint day_first;
	gint day_last;
	gboolean dnd_hidden;
	gboolean pinned;
} RowItemData;

struct _EMonthViewWeekRow {
	GtkFixed parent;

	ESourceRegistry *registry;

	gboolean show_end_time;
	gboolean editable;
	gboolean show_icons;
	gboolean with_transparency;
	gboolean show_week_numbers;

	ICalTimezone *zone;
	time_t day_starts[8]; /* 7 entries + 1 end sentinel */
	time_t day_ends[7];

	gint grid_col_for_day[7];
	gint compressed_pair_first; /* -1 when the weekend is not compressed */

	GtkWidget *overlay;
	GtkWidget *inner_fixed;

	GtkWidget *header_area[7]; /* GtkDrawingArea, created once, repositioned/updated in place */
	GtkWidget *week_number_label;
	gint header_height;
	gchar day_label[7][32];
	gboolean day_is_today[7];
	gboolean day_is_working[7];
	gboolean day_is_even_month[7];
	gboolean day_is_selected[7];
	gboolean use_full_month_name;

	GtkWidget *overflow_button[7]; /* created lazily, one per calendar day */
	guint day_hidden_count[7];
	gint day_content_bottom[7];
	GtkWidget *overflow_popover; /* EWeekViewDayPopover, created lazily, shared by all 7 days */

	GtkWidget *dnd_preview_widget; /* ECalComponentWidget, a child of inner_fixed, NULL when no preview is shown */
	gint dnd_preview_day;
	gint dnd_preview_height;

	ECalendarViewThemeColors theme_colors;

	ECalComponentBag *bag; /* events that only touch non-compressed days */
	ECalComponentBag *compressed_bag_first; /* events that touch only the first compressed day */
	ECalComponentBag *compressed_bag_second; /* events that touch only the second compressed day */
};

enum {
	SIGNAL_ITEM_FOCUSED,
	SIGNAL_SUMMARY_EDITED,
	N_SIGNALS
};

static guint signals[N_SIGNALS] = { 0, };

G_DEFINE_TYPE (EMonthViewWeekRow, e_month_view_week_row, GTK_TYPE_FIXED)

static gpointer
row_item_data_copy (gpointer data)
{
	RowItemData *src = data;
	RowItemData *dst;

	dst = g_new0 (RowItemData, 1);
	*dst = *src;

	return dst;
}

static void
row_item_data_free (gpointer data)
{
	g_free (data);
}

static RowGroup
month_view_week_row_group_for_bag (EMonthViewWeekRow *self,
				   ECalComponentBag *bag)
{
	if (bag == self->compressed_bag_first)
		return ROW_GROUP_COMPRESSED_FIRST;

	if (bag == self->compressed_bag_second)
		return ROW_GROUP_COMPRESSED_SECOND;

	return ROW_GROUP_NORMAL;
}

static void
month_view_week_row_header_draw_day (EMonthViewWeekRow *self,
				     cairo_t *cr,
				     GtkWidget *widget,
				     gint day_index)
{
	GtkStyleContext *style_context;
	GdkRGBA bg_color, fg_color;
	PangoLayout *layout;
	gint width, height, layout_width, layout_height;

	width = gtk_widget_get_allocated_width (widget);
	height = gtk_widget_get_allocated_height (widget);

	e_month_view_compute_day_background (self->day_is_selected[day_index], self->day_is_today[day_index],
		self->day_is_working[day_index], self->day_is_even_month[day_index], &self->theme_colors, &bg_color);

	gdk_cairo_set_source_rgba (cr, &bg_color);
	cairo_rectangle (cr, 0, 0, width, height);
	cairo_fill (cr);

	if (self->day_is_selected[day_index]) {
		fg_color = e_utils_get_text_color_for_background (&bg_color);
	} else {
		style_context = gtk_widget_get_style_context (widget);
		gtk_style_context_get_color (style_context, gtk_style_context_get_state (style_context), &fg_color);
	}

	layout = gtk_widget_create_pango_layout (widget, self->day_label[day_index]);
	pango_layout_get_pixel_size (layout, &layout_width, &layout_height);

	gdk_cairo_set_source_rgba (cr, &fg_color);
	cairo_move_to (cr, width - layout_width - 4, (height - layout_height) / 2);
	pango_cairo_show_layout (cr, layout);

	g_object_unref (layout);

	gdk_cairo_set_source_rgba (cr, &self->theme_colors.dark);
	cairo_set_line_width (cr, 0.5);
	cairo_move_to (cr, width - 0.5, 0);
	cairo_line_to (cr, width - 0.5, height);
	cairo_stroke (cr);
}

static gboolean
month_view_week_row_header_draw_cb (GtkWidget *widget,
				    cairo_t *cr,
				    gpointer user_data)
{
	EMonthViewWeekRow *self = user_data;
	gint day_index;

	day_index = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (widget), "day-index"));

	month_view_week_row_header_draw_day (self, cr, widget, day_index);

	return GDK_EVENT_STOP;
}

static void
month_view_week_row_ensure_header_area (EMonthViewWeekRow *self,
					gint day_index)
{
	GtkWidget *area;

	if (self->header_area[day_index])
		return;

	area = gtk_drawing_area_new ();
	g_object_set_data (G_OBJECT (area), "day-index", GINT_TO_POINTER (day_index));
	g_object_set (area,
		"visible", TRUE,
		NULL);

	g_signal_connect (area, "draw", G_CALLBACK (month_view_week_row_header_draw_cb), self);

	self->header_area[day_index] = area;

	gtk_fixed_put (GTK_FIXED (self->inner_fixed), area, 0, 0);
}

static void
month_view_week_row_ensure_week_number_css (GtkStyleContext *context)
{
	GtkCssProvider *provider;

	provider = gtk_css_provider_new ();
	gtk_css_provider_load_from_data (provider,
		"label.e-month-view-week-row-week-number.selected { color: @theme_selected_fg_color; }",
		-1, NULL);
	gtk_style_context_add_provider (context,
		GTK_STYLE_PROVIDER (provider),
		GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
	g_object_unref (provider);
}

static void
month_view_week_row_ensure_week_number_label (EMonthViewWeekRow *self)
{
	PangoAttrList *attr_list;
	GtkWidget *label;

	if (self->week_number_label)
		return;

	label = gtk_label_new (NULL);

	attr_list = pango_attr_list_new ();
	pango_attr_list_insert (attr_list, pango_attr_font_features_new ("tnum=1"));

	g_object_set (label,
		"visible", self->show_week_numbers,
		"xalign", 0.0,
		"attributes", attr_list,
		NULL);
	pango_attr_list_unref (attr_list);

	gtk_style_context_add_class (gtk_widget_get_style_context (label), "dim-label");
	gtk_style_context_add_class (gtk_widget_get_style_context (label), "e-month-view-week-row-week-number");
	month_view_week_row_ensure_week_number_css (gtk_widget_get_style_context (label));

	if (self->day_is_selected[0])
		gtk_style_context_add_class (gtk_widget_get_style_context (label), "selected");

	self->week_number_label = label;

	gtk_fixed_put (GTK_FIXED (self->inner_fixed), label, 0, 0);
}

static void
month_view_week_row_update_week_number (EMonthViewWeekRow *self,
					ICalTimezone *zone)
{
	ICalTime *tt;
	struct tm tm;
	GDate date;
	gchar buffer[16];

	if (!self->week_number_label)
		return;

	tt = i_cal_time_new_from_timet_with_zone (self->day_starts[0], FALSE, zone);
	tm = e_cal_util_icaltime_to_tm (tt);
	g_clear_object (&tt);

	g_date_clear (&date, 1);
	g_date_set_dmy (&date, tm.tm_mday, tm.tm_mon + 1, tm.tm_year + 1900);

	g_snprintf (buffer, sizeof (buffer), "%d", g_date_get_iso8601_week_of_year (&date));
	gtk_label_set_text (GTK_LABEL (self->week_number_label), buffer);
}

static void
e_month_view_week_row_update_headers (EMonthViewWeekRow *self,
				      ECalModel *model,
				      ICalTimezone *zone)
{
	ICalTime *today_tt;
	gint dd;

	today_tt = i_cal_time_new_current_with_zone (zone);

	for (dd = 0; dd < 7; dd++) {
		ICalTime *day_tt;
		GDateWeekday weekday;

		month_view_week_row_ensure_header_area (self, dd);

		day_tt = i_cal_time_new_from_timet_with_zone (self->day_starts[dd], FALSE, zone);
		weekday = e_month_view_ical_day_of_week_to_gdate_weekday (i_cal_time_day_of_week (day_tt));

		self->day_is_working[dd] = e_cal_model_get_work_day (model, weekday);
		self->day_is_even_month[dd] = (i_cal_time_get_month (day_tt) % 2) == 0;
		self->day_is_today[dd] = i_cal_time_compare_date_only_tz (day_tt, today_tt, zone) == 0;

		g_clear_object (&day_tt);

		e_month_view_format_day_label (self->day_starts[dd], zone, dd == 0, self->use_full_month_name,
			self->day_label[dd], sizeof (self->day_label[dd]));

		gtk_widget_queue_draw (self->header_area[dd]);
	}

	g_clear_object (&today_tt);

	month_view_week_row_ensure_week_number_label (self);
	month_view_week_row_update_week_number (self, zone);

	gtk_widget_queue_resize (GTK_WIDGET (self));
}

static void
e_month_view_week_row_compute_columns (EMonthViewWeekRow *self,
				       ECalModel *model,
				       ICalTimezone *zone,
				       gboolean compress_weekend)
{
	gboolean is_working_day[7];
	gint merge_index = -1;
	gint dd, col;

	for (dd = 0; dd < 7; dd++) {
		ICalTime *tt;
		GDateWeekday weekday;

		tt = i_cal_time_new_from_timet_with_zone (self->day_starts[dd], FALSE, zone);
		weekday = e_month_view_ical_day_of_week_to_gdate_weekday (i_cal_time_day_of_week (tt));
		g_clear_object (&tt);

		is_working_day[dd] = e_cal_model_get_work_day (model, weekday);
	}

	if (compress_weekend) {
		for (dd = 0; dd < 6; dd++) {
			if (!is_working_day[dd] && !is_working_day[dd + 1]) {
				merge_index = dd;
				break;
			}
		}

		if (merge_index < 0)
			merge_index = 5;
	}

	self->compressed_pair_first = merge_index;

	col = 0;

	for (dd = 0; dd < 7; dd++) {
		self->grid_col_for_day[dd] = col;

		if (dd != merge_index)
			col++;
	}
}

static gboolean
month_view_week_row_compute_day_range (EMonthViewWeekRow *self,
				       time_t item_start,
				       time_t item_end,
				       gint *out_first_day,
				       gint *out_last_day)
{
	gint first = -1, last = -1;
	gint dd;

	for (dd = 0; dd < 7; dd++) {
		if (self->compressed_pair_first >= 0 &&
		    (dd == self->compressed_pair_first || dd == self->compressed_pair_first + 1))
			continue;

		if (item_start < self->day_ends[dd] && item_end > self->day_starts[dd]) {
			if (first < 0)
				first = dd;

			last = dd;
		}
	}

	if (first < 0)
		return FALSE;

	*out_first_day = first;
	*out_last_day = last;

	return TRUE;
}

static void
month_view_week_row_place_bag_item (EMonthViewWeekRow *self,
				    ECalComponentBagItem *item,
				    RowGroup group)
{
	RowItemData *idata = item->user_data;
	time_t item_end;
	gint day_first = -1, day_last = -1;

	if (!idata || !idata->widget)
		return;

	if (group == ROW_GROUP_NORMAL) {
		item_end = item->start + (time_t) (item->duration_minutes * 60);

		if (!month_view_week_row_compute_day_range (self, item->start, item_end, &day_first, &day_last)) {
			if (idata->attached) {
				gtk_container_remove (GTK_CONTAINER (self->inner_fixed), idata->widget);
				idata->widget = NULL;
				idata->attached = FALSE;
			}

			idata->day_first = -1;
			idata->day_last = -1;

			return;
		}

		idata->day_first = day_first;
		idata->day_last = day_last;
	} else {
		gint day_index = group == ROW_GROUP_COMPRESSED_FIRST ?
			self->compressed_pair_first : self->compressed_pair_first + 1;

		idata->day_first = day_index;
		idata->day_last = day_index;
	}

	if (!idata->attached) {
		gtk_fixed_put (GTK_FIXED (self->inner_fixed), idata->widget, 0, 0);
		gtk_widget_show (idata->widget);
		idata->attached = TRUE;
	}

	gtk_widget_queue_resize (GTK_WIDGET (self));
}

static void
month_view_week_row_replace_items_in_bag (EMonthViewWeekRow *self,
					  ECalComponentBag *bag,
					  RowGroup group)
{
	guint n_spans, span_index;

	n_spans = e_cal_component_bag_get_n_spans (bag);

	for (span_index = 0; span_index < n_spans; span_index++) {
		const GPtrArray *span_items = e_cal_component_bag_get_span (bag, span_index);
		guint ii;

		for (ii = 0; span_items && ii < span_items->len; ii++) {
			ECalComponentBagItem *item = g_ptr_array_index (span_items, ii);

			month_view_week_row_place_bag_item (self, item, group);
		}
	}
}

static void
e_month_view_week_row_replace_all_items (EMonthViewWeekRow *self)
{
	month_view_week_row_replace_items_in_bag (self, self->bag, ROW_GROUP_NORMAL);
	month_view_week_row_replace_items_in_bag (self, self->compressed_bag_first, ROW_GROUP_COMPRESSED_FIRST);
	month_view_week_row_replace_items_in_bag (self, self->compressed_bag_second, ROW_GROUP_COMPRESSED_SECOND);
}

static void
month_view_week_row_overflow_button_clicked_cb (GtkButton *button,
						gpointer user_data);
static gboolean
month_view_week_row_overflow_button_key_press_cb
						(GtkWidget *button,
						 GdkEventKey *event,
						 gpointer user_data);

static void
month_view_week_row_ensure_overflow_css (GtkStyleContext *context)
{
	GtkCssProvider *provider;

	provider = gtk_css_provider_new ();
	gtk_css_provider_load_from_data (provider,
		"button.e-month-view-week-row-overflow { padding: 4px; min-height: 0; min-width: 0; font-size: smaller; }",
		-1, NULL);
	gtk_style_context_add_provider (context,
		GTK_STYLE_PROVIDER (provider),
		GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
	g_object_unref (provider);
}

static void
month_view_week_row_ensure_overflow_button (EMonthViewWeekRow *self,
					    gint day_index)
{
	GtkWidget *button;

	if (self->overflow_button[day_index])
		return;

	button = gtk_button_new ();
	g_object_set_data (G_OBJECT (button), "day-index", GINT_TO_POINTER (day_index));
	g_object_set (button,
		"visible", FALSE,
		"can-focus", TRUE,
		NULL);
	month_view_week_row_ensure_overflow_css (gtk_widget_get_style_context (button));
	gtk_style_context_add_class (gtk_widget_get_style_context (button), "e-month-view-week-row-overflow");

	g_signal_connect (button, "clicked", G_CALLBACK (month_view_week_row_overflow_button_clicked_cb), self);
	g_signal_connect (button, "key-press-event", G_CALLBACK (month_view_week_row_overflow_button_key_press_cb), NULL);

	self->overflow_button[day_index] = button;

	gtk_overlay_add_overlay (GTK_OVERLAY (self->overlay), button);
}

static gint
month_view_week_row_get_header_height (EMonthViewWeekRow *self)
{
	if (self->header_height <= 0) {
		PangoLayout *layout;
		gint height = 0;

		layout = gtk_widget_create_pango_layout (GTK_WIDGET (self), NULL);
		pango_layout_set_text (layout, "Řjgm", -1);
		pango_layout_get_pixel_size (layout, NULL, &height);
		g_clear_object (&layout);

		self->header_height = height + 2 * MONTH_VIEW_HEADER_MARGIN;
	}

	return self->header_height;
}

static void
month_view_week_row_compute_col_x (EMonthViewWeekRow *self,
				   gint width,
				   gint col_x[8],
				   gint *out_num_columns)
{
	gint num_columns = self->compressed_pair_first >= 0 ? 6 : 7;
	gint cc;

	for (cc = 0; cc <= num_columns; cc++)
		col_x[cc] = width * cc / num_columns;

	*out_num_columns = num_columns;
}

static void
month_view_week_row_compute_cell_bounds (EMonthViewWeekRow *self,
					 GtkAllocation *allocation,
					 gint col_x[8],
					 gint dd,
					 gint *out_cell_x0,
					 gint *out_cell_x1,
					 gint *out_cell_y0,
					 gint *out_cell_y1,
					 gint *out_header_bottom)
{
	gint col = self->grid_col_for_day[dd];

	*out_cell_x0 = col_x[col];
	*out_cell_x1 = col_x[col + 1];

	if (self->compressed_pair_first == dd) {
		*out_cell_y0 = 0;
		*out_cell_y1 = allocation->height / 2;
	} else if (self->compressed_pair_first >= 0 && dd == self->compressed_pair_first + 1) {
		*out_cell_y0 = allocation->height / 2;
		*out_cell_y1 = allocation->height;
	} else {
		*out_cell_y0 = 0;
		*out_cell_y1 = allocation->height;
	}

	*out_header_bottom = *out_cell_y0 + month_view_week_row_get_header_height (self);
}

static gboolean
e_month_view_week_row_draw (GtkWidget *widget,
			    cairo_t *cr)
{
	EMonthViewWeekRow *self = E_MONTH_VIEW_WEEK_ROW (widget);
	GtkAllocation allocation;
	gint col_x[8];
	gint num_columns;
	gint dd;
	gboolean chain_result;

	gtk_widget_get_allocation (widget, &allocation);

	month_view_week_row_compute_col_x (self, allocation.width, col_x, &num_columns);

	for (dd = 0; dd < 7; dd++) {
		GdkRGBA bg_color;
		gint cell_x0, cell_x1, cell_y0, cell_y1, header_bottom;

		month_view_week_row_compute_cell_bounds (self, &allocation, col_x, dd,
			&cell_x0, &cell_x1, &cell_y0, &cell_y1, &header_bottom);

		e_month_view_compute_day_background (self->day_is_selected[dd], self->day_is_today[dd],
			self->day_is_working[dd], self->day_is_even_month[dd], &self->theme_colors, &bg_color);

		gdk_cairo_set_source_rgba (cr, &bg_color);
		cairo_rectangle (cr, cell_x0, header_bottom, cell_x1 - cell_x0, cell_y1 - header_bottom);
		cairo_fill (cr);
	}

	for (dd = 0; dd < 7; dd++) {
		gint cell_x0, cell_x1, cell_y0, cell_y1, header_bottom;

		month_view_week_row_compute_cell_bounds (self, &allocation, col_x, dd,
			&cell_x0, &cell_x1, &cell_y0, &cell_y1, &header_bottom);

		gdk_cairo_set_source_rgba (cr, &self->theme_colors.dark);
		cairo_set_line_width (cr, 0.5);
		cairo_move_to (cr, cell_x1 - 0.5, cell_y0);
		cairo_line_to (cr, cell_x1 - 0.5, cell_y1);
		cairo_move_to (cr, cell_x0, cell_y1 - 0.5);
		cairo_line_to (cr, cell_x1, cell_y1 - 0.5);
		cairo_stroke (cr);

		cairo_set_line_width (cr, 0.7);
		cairo_move_to (cr, cell_x0, header_bottom + 0.5);
		cairo_line_to (cr, cell_x1, header_bottom + 0.5);
		cairo_stroke (cr);
	}

	chain_result = GTK_WIDGET_CLASS (e_month_view_week_row_parent_class)->draw (widget, cr);

	return chain_result;
}

static void
month_view_week_row_size_allocate_child (GtkFixed *fixed_container,
					 GtkWidget *child,
					 GtkAllocation *local_allocation)
{
	GtkAllocation current_allocation;

	gtk_widget_get_allocation (child, &current_allocation);

	if (current_allocation.x == local_allocation->x &&
	    current_allocation.y == local_allocation->y &&
	    current_allocation.width == local_allocation->width &&
	    current_allocation.height == local_allocation->height)
		return;

	gtk_widget_size_allocate (child, local_allocation);
	gtk_fixed_move (fixed_container, child, local_allocation->x, local_allocation->y);
}

static void
month_view_week_row_place_header (EMonthViewWeekRow *self,
				  gint col_x[8],
				  gint row_height,
				  gint dd)
{
	GtkAllocation child_allocation;
	gint header_height = month_view_week_row_get_header_height (self);

	child_allocation.x = col_x[self->grid_col_for_day[dd]];
	child_allocation.width = col_x[self->grid_col_for_day[dd] + 1] - child_allocation.x;

	if (self->compressed_pair_first >= 0 && dd == self->compressed_pair_first + 1)
		child_allocation.y = row_height / 2;
	else
		child_allocation.y = 0;

	child_allocation.height = header_height;

	month_view_week_row_size_allocate_child (GTK_FIXED (self->inner_fixed), self->header_area[dd], &child_allocation);

	if (dd == 0 && self->week_number_label) {
		GtkAllocation label_allocation;

		label_allocation.x = child_allocation.x + MONTH_VIEW_HEADER_MARGIN;
		label_allocation.y = child_allocation.y;
		label_allocation.width = MAX (1, child_allocation.width - 2 * MONTH_VIEW_HEADER_MARGIN);
		label_allocation.height = child_allocation.height;

		month_view_week_row_size_allocate_child (GTK_FIXED (self->inner_fixed), self->week_number_label, &label_allocation);
	}
}

static gboolean
month_view_week_row_compute_item_rect (EMonthViewWeekRow *self,
				       gint col_x[8],
				       gint row_height,
				       RowGroup group,
				       gint day_first,
				       gint day_last,
				       guint span_index,
				       const gint level_heights[],
				       GtkAllocation *out_rect)
{
	gint header_height;
	gint yy;
	guint ii;

	if (day_first < 0 || day_last < 0)
		return FALSE;

	header_height = month_view_week_row_get_header_height (self);

	yy = header_height;

	if (group == ROW_GROUP_COMPRESSED_SECOND)
		yy += row_height / 2;

	for (ii = 0; ii < span_index; ii++)
		yy += level_heights[ii];

	out_rect->x = col_x[self->grid_col_for_day[day_first]];
	out_rect->width = col_x[self->grid_col_for_day[day_last] + 1] - out_rect->x;
	out_rect->y = yy;
	out_rect->height = level_heights[span_index];

	return TRUE;
}

static RowGroup
month_view_week_row_group_for_day (EMonthViewWeekRow *self,
				   gint dd)
{
	if (self->compressed_pair_first == dd)
		return ROW_GROUP_COMPRESSED_FIRST;

	if (self->compressed_pair_first >= 0 && dd == self->compressed_pair_first + 1)
		return ROW_GROUP_COMPRESSED_SECOND;

	return ROW_GROUP_NORMAL;
}

static void
month_view_week_row_compute_overflow_button_rect (EMonthViewWeekRow *self,
						   gint col_x[8],
						   gint row_height,
						   gint dd,
						   RowGroup group,
						   GdkRectangle *out_rect)
{
	GtkRequisition button_req;
	gint col, cell_x0, cell_x1, cell_y0, cell_y1;

	col = self->grid_col_for_day[dd];
	cell_x0 = col_x[col];
	cell_x1 = col_x[col + 1];

	if (group == ROW_GROUP_COMPRESSED_SECOND) {
		cell_y0 = row_height / 2;
		cell_y1 = row_height;
	} else if (group == ROW_GROUP_COMPRESSED_FIRST) {
		cell_y0 = 0;
		cell_y1 = row_height / 2;
	} else {
		cell_y0 = 0;
		cell_y1 = row_height;
	}

	gtk_widget_get_preferred_size (self->overflow_button[dd], NULL, &button_req);

	out_rect->width = MIN (button_req.width, cell_x1 - cell_x0);
	out_rect->height = MIN (button_req.height, cell_y1 - cell_y0);
	out_rect->x = cell_x1 - out_rect->width - MONTH_VIEW_OVERFLOW_MARGIN;
	out_rect->y = cell_y1 - out_rect->height - MONTH_VIEW_OVERFLOW_MARGIN;
}

static gboolean
month_view_week_row_overlay_get_child_position_cb (GtkOverlay *overlay,
						    GtkWidget *widget,
						    GdkRectangle *out_allocation,
						    gpointer user_data)
{
	EMonthViewWeekRow *self = user_data;
	GtkAllocation self_allocation;
	gint col_x[8];
	gint num_columns;
	gint dd;

	dd = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (widget), "day-index"));

	if (dd < 0 || dd >= 7)
		return FALSE;

	gtk_widget_get_allocation (GTK_WIDGET (self), &self_allocation);

	month_view_week_row_compute_col_x (self, self_allocation.width, col_x, &num_columns);

	month_view_week_row_compute_overflow_button_rect (self, col_x, self_allocation.height, dd,
		month_view_week_row_group_for_day (self, dd), out_allocation);

	return TRUE;
}

static guint
month_view_week_row_get_pinned_span (ECalComponentBag *bag)
{
	guint n_spans, span_index;

	n_spans = e_cal_component_bag_get_n_spans (bag);

	for (span_index = 0; span_index < n_spans; span_index++) {
		const GPtrArray *span_items = e_cal_component_bag_get_span (bag, span_index);
		guint ii;

		for (ii = 0; span_items && ii < span_items->len; ii++) {
			ECalComponentBagItem *item = g_ptr_array_index (span_items, ii);
			RowItemData *idata = item->user_data;

			if (idata && idata->pinned)
				return span_index;
		}
	}

	return G_MAXUINT;
}

static void
month_view_week_row_compute_level_heights (EMonthViewWeekRow *self,
					   gint col_x[8],
					   ECalComponentBag *bag,
					   guint n_levels,
					   const guint *level_spans,
					   gint level_heights[])
{
	guint level;

	for (level = 0; level < n_levels; level++)
		level_heights[level] = 0;

	for (level = 0; level < n_levels; level++) {
		const GPtrArray *span_items = e_cal_component_bag_get_span (bag, level_spans[level]);
		guint ii;

		for (ii = 0; span_items && ii < span_items->len; ii++) {
			ECalComponentBagItem *item = g_ptr_array_index (span_items, ii);
			RowItemData *idata = item->user_data;
			gint item_width, natural_height = 0;

			if (!idata || !idata->widget || idata->dnd_hidden)
				continue;

			item_width = col_x[self->grid_col_for_day[idata->day_last] + 1] -
				col_x[self->grid_col_for_day[idata->day_first]];
			item_width = MAX (1, item_width);

			gtk_widget_set_visible (idata->widget, TRUE);
			gtk_widget_get_preferred_height_for_width (idata->widget, item_width, NULL, &natural_height);

			if (natural_height > level_heights[level])
				level_heights[level] = natural_height;
		}
	}
}

static guint
month_view_week_row_compute_max_visible_levels (gint available_height,
						guint n_levels,
						const gint level_heights[])
{
	gint used = 0;
	guint level;

	for (level = 0; level < n_levels; level++) {
		if (used + level_heights[level] > available_height)
			break;

		used += level_heights[level];
	}

	return level;
}

static void
month_view_week_row_relayout_bag (EMonthViewWeekRow *self,
				  gint col_x[8],
				  gint row_height,
				  ECalComponentBag *bag,
				  RowGroup group,
				  gint available_height)
{
	gint level_heights[32];
	guint level_spans[32];
	guint n_levels, max_visible, max_visible_with_preview, level, pinned_span, jj;

	n_levels = MIN (e_cal_component_bag_get_n_spans (bag), G_N_ELEMENTS (level_heights));
	pinned_span = month_view_week_row_get_pinned_span (bag);

	for (level = 0; level < n_levels; level++)
		level_spans[level] = level;

	month_view_week_row_compute_level_heights (self, col_x, bag, n_levels, level_spans, level_heights);

	max_visible = month_view_week_row_compute_max_visible_levels (available_height, n_levels, level_heights);

	if (pinned_span < n_levels && pinned_span >= max_visible) {
		jj = 0;
		level_spans[jj++] = pinned_span;

		for (level = 0; level < n_levels; level++) {
			if (level != pinned_span)
				level_spans[jj++] = level;
		}

		month_view_week_row_compute_level_heights (self, col_x, bag, n_levels, level_spans, level_heights);

		max_visible = month_view_week_row_compute_max_visible_levels (available_height, n_levels, level_heights);
	}

	max_visible_with_preview = max_visible;

	if (self->dnd_preview_widget && self->dnd_preview_height > 0 &&
	    month_view_week_row_group_for_day (self, self->dnd_preview_day) == group)
		max_visible_with_preview = month_view_week_row_compute_max_visible_levels (
			available_height - self->dnd_preview_height, n_levels, level_heights);

	for (level = 0; level < n_levels; level++) {
		const GPtrArray *span_items = e_cal_component_bag_get_span (bag, level_spans[level]);
		guint ii;

		for (ii = 0; span_items && ii < span_items->len; ii++) {
			ECalComponentBagItem *item = g_ptr_array_index (span_items, ii);
			RowItemData *idata = item->user_data;
			GtkAllocation child_allocation;
			gint dd;

			if (!idata || !idata->widget)
				continue;

			if (idata->dnd_hidden) {
				gtk_widget_set_visible (idata->widget, FALSE);
				continue;
			}

			if (level >= max_visible_with_preview && level < max_visible &&
			    idata->day_first <= self->dnd_preview_day && idata->day_last >= self->dnd_preview_day) {
				gtk_widget_set_visible (idata->widget, FALSE);
				continue;
			}

			if (level >= max_visible) {
				gtk_widget_set_visible (idata->widget, FALSE);

				for (dd = idata->day_first; dd <= idata->day_last; dd++) {
					if (dd >= 0 && dd < 7)
						self->day_hidden_count[dd]++;
				}

				continue;
			}

			if (!month_view_week_row_compute_item_rect (self, col_x, row_height, group,
			    idata->day_first, idata->day_last, level, level_heights, &child_allocation)) {
				gtk_widget_set_visible (idata->widget, FALSE);
				continue;
			}

			gtk_widget_set_visible (idata->widget, TRUE);
			month_view_week_row_size_allocate_child (GTK_FIXED (self->inner_fixed), idata->widget, &child_allocation);

			for (dd = idata->day_first; dd <= idata->day_last; dd++) {
				if (dd >= 0 && dd < 7)
					self->day_content_bottom[dd] = MAX (self->day_content_bottom[dd], child_allocation.y + child_allocation.height);
			}
		}
	}
}

static void
month_view_week_row_place_dnd_preview (EMonthViewWeekRow *self,
				       GtkAllocation *allocation,
				       gint col_x[8])
{
	GtkAllocation child_allocation;
	gint cell_x0, cell_x1, cell_y0, cell_y1, header_bottom, width, height = 0;

	if (!self->dnd_preview_widget)
		return;

	month_view_week_row_compute_cell_bounds (self, allocation, col_x, self->dnd_preview_day,
		&cell_x0, &cell_x1, &cell_y0, &cell_y1, &header_bottom);

	width = MAX (1, cell_x1 - cell_x0);

	gtk_widget_get_preferred_height_for_width (self->dnd_preview_widget, width, NULL, &height);

	child_allocation.x = cell_x0;
	child_allocation.y = MAX (header_bottom, self->day_content_bottom[self->dnd_preview_day]);
	child_allocation.width = width;
	child_allocation.height = MAX (1, height);

	if (child_allocation.y + child_allocation.height > cell_y1)
		child_allocation.y = MAX (header_bottom, cell_y1 - child_allocation.height);

	gtk_widget_set_visible (self->dnd_preview_widget, TRUE);
	gtk_widget_size_allocate (self->dnd_preview_widget, &child_allocation);
	gtk_fixed_move (GTK_FIXED (self->inner_fixed), self->dnd_preview_widget, child_allocation.x, child_allocation.y);
}

static void
month_view_week_row_relayout (EMonthViewWeekRow *self,
			      GtkAllocation *allocation)
{
	GtkAllocation overlay_allocation;
	gint col_x[8];
	gint num_columns;
	gint dd;
	gint header_height = month_view_week_row_get_header_height (self);
	gint available_full, available_compressed;

	overlay_allocation.x = 0;
	overlay_allocation.y = 0;
	overlay_allocation.width = allocation->width;
	overlay_allocation.height = allocation->height;

	gtk_widget_size_allocate (self->overlay, &overlay_allocation);
	gtk_fixed_move (GTK_FIXED (self), self->overlay, 0, 0);

	month_view_week_row_compute_col_x (self, allocation->width, col_x, &num_columns);

	available_full = MAX (0, allocation->height - header_height);
	available_compressed = MAX (0, allocation->height / 2 - header_height);

	self->dnd_preview_height = 0;

	if (self->dnd_preview_widget) {
		gint pv_width = MAX (1, col_x[self->grid_col_for_day[self->dnd_preview_day] + 1] - col_x[self->grid_col_for_day[self->dnd_preview_day]]);

		gtk_widget_get_preferred_height_for_width (self->dnd_preview_widget, pv_width, NULL, &self->dnd_preview_height);
	}

	for (dd = 0; dd < 7; dd++) {
		if (self->header_area[dd])
			month_view_week_row_place_header (self, col_x, allocation->height, dd);

		self->day_hidden_count[dd] = 0;
		self->day_content_bottom[dd] = 0;
	}

	month_view_week_row_relayout_bag (self, col_x, allocation->height, self->bag, ROW_GROUP_NORMAL, available_full);
	month_view_week_row_relayout_bag (self, col_x, allocation->height, self->compressed_bag_first, ROW_GROUP_COMPRESSED_FIRST, available_compressed);
	month_view_week_row_relayout_bag (self, col_x, allocation->height, self->compressed_bag_second, ROW_GROUP_COMPRESSED_SECOND, available_compressed);

	for (dd = 0; dd < 7; dd++) {
		gchar label_text[16];

		if (self->day_hidden_count[dd] == 0) {
			if (self->overflow_button[dd])
				gtk_widget_set_visible (self->overflow_button[dd], FALSE);

			continue;
		}

		month_view_week_row_ensure_overflow_button (self, dd);

		g_snprintf (label_text, sizeof (label_text), "+%u", self->day_hidden_count[dd]);
		if (g_strcmp0 (gtk_button_get_label (GTK_BUTTON (self->overflow_button[dd])), label_text) != 0)
			gtk_button_set_label (GTK_BUTTON (self->overflow_button[dd]), label_text);

		gtk_widget_set_visible (self->overflow_button[dd], TRUE);
	}

	gtk_widget_size_allocate (self->overlay, &overlay_allocation);

	for (dd = 0; dd < 7; dd++) {
		if (self->header_area[dd])
			month_view_week_row_place_header (self, col_x, allocation->height, dd);

		self->day_hidden_count[dd] = 0;
		self->day_content_bottom[dd] = 0;
	}

	month_view_week_row_relayout_bag (self, col_x, allocation->height, self->bag, ROW_GROUP_NORMAL, available_full);
	month_view_week_row_relayout_bag (self, col_x, allocation->height, self->compressed_bag_first, ROW_GROUP_COMPRESSED_FIRST, available_compressed);
	month_view_week_row_relayout_bag (self, col_x, allocation->height, self->compressed_bag_second, ROW_GROUP_COMPRESSED_SECOND, available_compressed);

	month_view_week_row_place_dnd_preview (self, allocation, col_x);
}

static void
month_view_week_row_collect_bag_items (ECalComponentBag *bag,
				       GPtrArray *result)
{
	guint n_spans, span_index;

	n_spans = e_cal_component_bag_get_n_spans (bag);

	for (span_index = 0; span_index < n_spans; span_index++) {
		const GPtrArray *span_items = e_cal_component_bag_get_span (bag, span_index);
		guint ii;

		for (ii = 0; span_items && ii < span_items->len; ii++) {
			ECalComponentBagItem *item = g_ptr_array_index (span_items, ii);
			EWeekViewDayPopoverItem *popover_item;

			popover_item = g_new0 (EWeekViewDayPopoverItem, 1);
			popover_item->client = g_object_ref (item->client);
			popover_item->comp = g_object_ref (item->comp);

			g_ptr_array_add (result, popover_item);
		}
	}
}

static void
month_view_week_row_collect_bag_items_for_day (ECalComponentBag *bag,
					       gint day_index,
					       GPtrArray *result)
{
	guint n_spans, span_index;

	n_spans = e_cal_component_bag_get_n_spans (bag);

	for (span_index = 0; span_index < n_spans; span_index++) {
		const GPtrArray *span_items = e_cal_component_bag_get_span (bag, span_index);
		guint ii;

		for (ii = 0; span_items && ii < span_items->len; ii++) {
			ECalComponentBagItem *item = g_ptr_array_index (span_items, ii);
			RowItemData *idata = item->user_data;
			EWeekViewDayPopoverItem *popover_item;

			if (!idata || !idata->attached || day_index < idata->day_first || day_index > idata->day_last)
				continue;

			popover_item = g_new0 (EWeekViewDayPopoverItem, 1);
			popover_item->client = g_object_ref (item->client);
			popover_item->comp = g_object_ref (item->comp);

			g_ptr_array_add (result, popover_item);
		}
	}
}

static void
month_view_week_row_popover_closed_cb (GtkWidget *popover_widget,
				       gpointer user_data)
{
	EMonthViewWeekRow *self = user_data;

	g_signal_emit_by_name (self, "overflow-popover-closed");
}

static void
month_view_week_row_popover_switch_to_day_view_cb (GtkWidget *popover_widget,
						   gpointer user_data)
{
	EMonthViewWeekRow *self = user_data;
	gint day_index;

	day_index = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (popover_widget), "current-day-index"));

	g_signal_emit_by_name (self, "switch-to-day-view", day_index);
}

static void
month_view_week_row_popover_selection_changed_cb (GtkWidget *popover_widget,
						  gpointer user_data)
{
	EMonthViewWeekRow *self = user_data;

	g_signal_emit_by_name (self, "overflow-selection-changed");
}

static void
month_view_week_row_ensure_popover (EMonthViewWeekRow *self,
				    GtkWidget *relative_to)
{
	if (self->overflow_popover) {
		g_object_set (self->overflow_popover, "relative-to", relative_to, NULL);
		return;
	}

	self->overflow_popover = e_week_view_day_popover_new (relative_to, self->registry);
	e_binding_bind_property (self, "show-end-time", self->overflow_popover, "show-end-time", G_BINDING_SYNC_CREATE);
	e_binding_bind_property (self, "show-icons", self->overflow_popover, "show-icons", G_BINDING_SYNC_CREATE);
	e_binding_bind_property (self, "with-transparency", self->overflow_popover, "with-transparency", G_BINDING_SYNC_CREATE);

	g_signal_connect (self->overflow_popover, "switch-to-day-view",
		G_CALLBACK (month_view_week_row_popover_switch_to_day_view_cb), self);
	g_signal_connect (self->overflow_popover, "selection-changed",
		G_CALLBACK (month_view_week_row_popover_selection_changed_cb), self);
	g_signal_connect (self->overflow_popover, "closed",
		G_CALLBACK (month_view_week_row_popover_closed_cb), self);
}

static void
month_view_week_row_overflow_button_clicked_cb (GtkButton *button,
						gpointer user_data)
{
	EMonthViewWeekRow *self = user_data;
	GPtrArray *items;
	gchar *caption;
	gint day_index;

	day_index = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (button), "day-index"));

	items = g_ptr_array_new_with_free_func (e_week_view_day_popover_item_free);

	if (self->compressed_pair_first == day_index)
		month_view_week_row_collect_bag_items (self->compressed_bag_first, items);
	else if (self->compressed_pair_first >= 0 && day_index == self->compressed_pair_first + 1)
		month_view_week_row_collect_bag_items (self->compressed_bag_second, items);
	else
		month_view_week_row_collect_bag_items_for_day (self->bag, day_index, items);

	month_view_week_row_ensure_popover (self, GTK_WIDGET (button));
	g_object_set_data (G_OBJECT (self->overflow_popover), "current-day-index", GINT_TO_POINTER (day_index));

	caption = e_datetime_format_format ("calendar", "table", DTFormatKindDate, self->day_starts[day_index]);

	e_week_view_day_popover_popup (E_WEEK_VIEW_DAY_POPOVER (self->overflow_popover), caption, self->day_starts[day_index], items);

	g_free (caption);
}

static gboolean
month_view_week_row_overflow_button_key_press_cb (GtkWidget *button,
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
month_view_week_row_comp_widget_summary_edited_cb (ECalComponentWidget *comp_widget,
						   const gchar *new_summary,
						   gpointer user_data)
{
	EMonthViewWeekRow *self = user_data;

	g_signal_emit (self, signals[SIGNAL_SUMMARY_EDITED], 0,
		e_cal_component_widget_get_client (comp_widget),
		e_cal_component_widget_get_component (comp_widget),
		new_summary);
}

static void
month_view_week_row_bag_added_cb (ECalComponentBag *bag,
				  ECalComponentBagItem *item,
				  gpointer user_data)
{
	EMonthViewWeekRow *self = user_data;
	RowGroup group;
	RowItemData *idata;
	gboolean is_whole_day;

	group = month_view_week_row_group_for_bag (self, bag);

	idata = g_new0 (RowItemData, 1);
	idata->widget = e_cal_component_widget_new (item->client, item->comp, self->registry);
	e_binding_bind_property (self, "show-end-time", idata->widget, "show-end-time", G_BINDING_SYNC_CREATE);
	e_binding_bind_property (self, "editable", idata->widget, "editable", G_BINDING_SYNC_CREATE);
	e_binding_bind_property (self, "show-icons", idata->widget, "show-icons", G_BINDING_SYNC_CREATE);
	e_binding_bind_property (self, "with-transparency", idata->widget, "with-transparency", G_BINDING_SYNC_CREATE);
	g_signal_connect_object (idata->widget, "summary-edited",
		G_CALLBACK (month_view_week_row_comp_widget_summary_edited_cb), self, 0);

	is_whole_day = cal_comp_util_is_whole_day (e_cal_component_get_icalcomponent (item->comp),
		e_cal_component_bag_get_timezone (bag), E_TIMEZONE_CACHE (item->client));

	e_cal_component_widget_set_max_lines (E_CAL_COMPONENT_WIDGET (idata->widget), 1);
	e_cal_component_widget_set_time_visible (E_CAL_COMPONENT_WIDGET (idata->widget), !is_whole_day);
	g_object_set (idata->widget,
		"valign", GTK_ALIGN_START,
		"vexpand", FALSE,
		"halign", GTK_ALIGN_FILL,
		"hexpand", FALSE,
		NULL);

	e_cal_component_bag_item_set_user_data (item, idata, row_item_data_copy, row_item_data_free);

	month_view_week_row_place_bag_item (self, item, group);
}

static void
month_view_week_row_bag_removed_cb (ECalComponentBag *bag,
				    GPtrArray *items,
				    gpointer user_data)
{
	EMonthViewWeekRow *self = user_data;
	guint ii;

	for (ii = 0; ii < items->len; ii++) {
		ECalComponentBagItem *item = g_ptr_array_index (items, ii);
		RowItemData *idata = item->user_data;

		if (idata && idata->widget) {
			gtk_container_remove (GTK_CONTAINER (self->inner_fixed), idata->widget);
			idata->widget = NULL;
			idata->attached = FALSE;
		}
	}

	gtk_widget_queue_resize (GTK_WIDGET (self));
}

static void
month_view_week_row_bag_item_changed_cb (ECalComponentBag *bag,
					 ECalComponentBagItem *item,
					 gpointer user_data)
{
	EMonthViewWeekRow *self = user_data;
	RowItemData *idata = item->user_data;
	RowGroup group;
	gboolean is_whole_day;

	if (!idata || !idata->widget)
		return;

	e_cal_component_widget_update_component (E_CAL_COMPONENT_WIDGET (idata->widget), item->client, item->comp);

	is_whole_day = cal_comp_util_is_whole_day (e_cal_component_get_icalcomponent (item->comp),
		e_cal_component_bag_get_timezone (bag), E_TIMEZONE_CACHE (item->client));

	e_cal_component_widget_set_time_visible (E_CAL_COMPONENT_WIDGET (idata->widget), !is_whole_day);

	group = month_view_week_row_group_for_bag (self, bag);

	month_view_week_row_place_bag_item (self, item, group);
}

static void
month_view_week_row_bag_span_changed_cb (ECalComponentBag *bag,
					 GPtrArray *items,
					 gpointer user_data)
{
	EMonthViewWeekRow *self = user_data;

	gtk_widget_queue_resize (GTK_WIDGET (self));
}

static gboolean
month_view_week_row_bag_has_editing_widget (ECalComponentBag *bag)
{
	guint n_spans, span_index;

	n_spans = e_cal_component_bag_get_n_spans (bag);

	for (span_index = 0; span_index < n_spans; span_index++) {
		const GPtrArray *span_items = e_cal_component_bag_get_span (bag, span_index);
		guint ii;

		for (ii = 0; span_items && ii < span_items->len; ii++) {
			ECalComponentBagItem *item = g_ptr_array_index (span_items, ii);
			RowItemData *idata = item->user_data;

			if (idata && idata->widget && e_cal_component_widget_is_editing (E_CAL_COMPONENT_WIDGET (idata->widget)))
				return TRUE;
		}
	}

	return FALSE;
}

static void
month_view_week_row_update_selection_states_for_bag (ECalComponentBag *bag,
						     GHashTable *selected_events)
{
	guint n_spans, span_index;

	n_spans = e_cal_component_bag_get_n_spans (bag);

	for (span_index = 0; span_index < n_spans; span_index++) {
		const GPtrArray *span_items = e_cal_component_bag_get_span (bag, span_index);
		guint ii;

		for (ii = 0; span_items && ii < span_items->len; ii++) {
			ECalComponentBagItem *item = g_ptr_array_index (span_items, ii);
			RowItemData *idata = item->user_data;
			ECalendarViewSelectionData lookup_key;
			gboolean selected;

			if (!idata || !idata->widget)
				continue;

			lookup_key.client = item->client;
			lookup_key.icalcomp = e_cal_component_get_icalcomponent (item->comp);
			lookup_key.uid = item->uid;
			lookup_key.rid = item->rid;

			selected = g_hash_table_contains (selected_events, &lookup_key);

			e_cal_component_widget_set_selected (E_CAL_COMPONENT_WIDGET (idata->widget), selected);
		}
	}
}

void
e_month_view_week_row_set_days (EMonthViewWeekRow *self,
				time_t week_start,
				ICalTimezone *zone,
				gboolean compress_weekend,
				ECalModel *model)
{
	gint ii;

	g_return_if_fail (E_IS_MONTH_VIEW_WEEK_ROW (self));
	g_return_if_fail (E_IS_CAL_MODEL (model));

	g_set_object (&self->zone, zone);

	for (ii = 0; ii < 8; ii++)
		self->day_starts[ii] = time_add_day_with_zone (week_start, ii, zone);

	for (ii = 0; ii < 7; ii++)
		self->day_ends[ii] = self->day_starts[ii + 1];

	e_cal_component_bag_set_timezone (self->bag, zone);
	e_cal_component_bag_set_timezone (self->compressed_bag_first, zone);
	e_cal_component_bag_set_timezone (self->compressed_bag_second, zone);

	e_month_view_week_row_compute_columns (self, model, zone, compress_weekend);
	e_month_view_week_row_update_headers (self, model, zone);
	e_month_view_week_row_replace_all_items (self);
}

void
e_month_view_week_row_set_month_name_format (EMonthViewWeekRow *self,
					     ICalTimezone *zone,
					     gboolean use_full_month_name)
{
	gint dd;

	g_return_if_fail (E_IS_MONTH_VIEW_WEEK_ROW (self));

	if (self->use_full_month_name == use_full_month_name)
		return;

	self->use_full_month_name = use_full_month_name;

	for (dd = 0; dd < 7; dd++) {
		ICalTime *day_tt;
		gboolean shows_month_name;

		if (!self->header_area[dd])
			continue;

		day_tt = i_cal_time_new_from_timet_with_zone (self->day_starts[dd], FALSE, zone);
		shows_month_name = dd == 0 || i_cal_time_get_day (day_tt) == 1;
		g_clear_object (&day_tt);

		if (!shows_month_name)
			continue;

		e_month_view_format_day_label (self->day_starts[dd], zone, dd == 0, use_full_month_name,
			self->day_label[dd], sizeof (self->day_label[dd]));

		gtk_widget_queue_draw (self->header_area[dd]);
	}
}

time_t
e_month_view_week_row_get_day_start (EMonthViewWeekRow *self,
				     guint day_index)
{
	g_return_val_if_fail (E_IS_MONTH_VIEW_WEEK_ROW (self), 0);
	g_return_val_if_fail (day_index < 7, 0);

	return self->day_starts[day_index];
}

time_t
e_month_view_week_row_get_day_end (EMonthViewWeekRow *self,
				   guint day_index)
{
	g_return_val_if_fail (E_IS_MONTH_VIEW_WEEK_ROW (self), 0);
	g_return_val_if_fail (day_index < 7, 0);

	return self->day_ends[day_index];
}

gint
e_month_view_week_row_get_grid_col (EMonthViewWeekRow *self,
				    guint day_index)
{
	g_return_val_if_fail (E_IS_MONTH_VIEW_WEEK_ROW (self), -1);
	g_return_val_if_fail (day_index < 7, -1);

	return self->grid_col_for_day[day_index];
}

gint
e_month_view_week_row_get_compressed_pair_first (EMonthViewWeekRow *self)
{
	g_return_val_if_fail (E_IS_MONTH_VIEW_WEEK_ROW (self), -1);

	return self->compressed_pair_first;
}

void
e_month_view_week_row_set_repack_frozen (EMonthViewWeekRow *self,
					 gboolean frozen)
{
	ECalComponentBag *bags[3];
	gint bb;

	g_return_if_fail (E_IS_MONTH_VIEW_WEEK_ROW (self));

	bags[0] = self->bag;
	bags[1] = self->compressed_bag_first;
	bags[2] = self->compressed_bag_second;

	for (bb = 0; bb < 3; bb++) {
		if (frozen) {
			e_cal_component_bag_set_sort_func (bags[bb], NULL, NULL, NULL);
		} else {
			e_cal_component_bag_set_sort_func (bags[bb],
				cal_comp_util_compare_bag_items, bags[bb], NULL);
		}
	}
}

void
e_month_view_week_row_update_colors (EMonthViewWeekRow *self,
				     const ECalendarViewThemeColors *theme_colors)
{
	gint dd;

	g_return_if_fail (E_IS_MONTH_VIEW_WEEK_ROW (self));
	g_return_if_fail (theme_colors != NULL);

	self->theme_colors = *theme_colors;

	for (dd = 0; dd < 7; dd++) {
		if (self->header_area[dd])
			gtk_widget_queue_draw (self->header_area[dd]);
	}

	gtk_widget_queue_draw (GTK_WIDGET (self));
}

ECalComponentBagItem *
e_month_view_week_row_new_bag_item (EMonthViewWeekRow *self,
				    ECalClient *client,
				    ECalComponent *comp,
				    ICalTimezone *zone)
{
	g_return_val_if_fail (E_IS_MONTH_VIEW_WEEK_ROW (self), NULL);
	g_return_val_if_fail (E_IS_CAL_CLIENT (client), NULL);
	g_return_val_if_fail (E_IS_CAL_COMPONENT (comp), NULL);

	return e_cal_component_bag_item_new (client, comp,
		e_cal_component_bag_get_min_duration_minutes (self->bag),
		e_cal_component_bag_get_use_whole_day (self->bag),
		zone);
}

void
e_month_view_week_row_route_item (EMonthViewWeekRow *self,
				  const ECalComponentBagItem *item)
{
	ECalComponentBag *bags[3];
	gboolean overlaps[3];
	time_t item_end;
	gint dd, bb;

	g_return_if_fail (E_IS_MONTH_VIEW_WEEK_ROW (self));
	g_return_if_fail (item != NULL);

	bags[0] = self->bag;
	bags[1] = self->compressed_bag_first;
	bags[2] = self->compressed_bag_second;

	overlaps[0] = FALSE;
	overlaps[1] = FALSE;
	overlaps[2] = FALSE;

	item_end = item->start + (time_t) (item->duration_minutes * 60);

	for (dd = 0; dd < 7; dd++) {
		if (item->start >= self->day_ends[dd] || item_end <= self->day_starts[dd])
			continue;

		if (self->compressed_pair_first == dd)
			overlaps[1] = TRUE;
		else if (self->compressed_pair_first >= 0 && dd == self->compressed_pair_first + 1)
			overlaps[2] = TRUE;
		else
			overlaps[0] = TRUE;
	}

	for (bb = 0; bb < 3; bb++) {
		if (overlaps[bb])
			e_cal_component_bag_add (bags[bb], item->client, item->comp);
		else if (e_cal_component_bag_get_item (bags[bb], item->client, item->uid, item->rid))
			e_cal_component_bag_remove (bags[bb], item->client, item->uid, item->rid);
	}
}

void
e_month_view_week_row_remove_component (EMonthViewWeekRow *self,
					ECalClient *client,
					const gchar *uid,
					const gchar *rid)
{
	ECalComponentBag *bags[3];
	gint bb;

	g_return_if_fail (E_IS_MONTH_VIEW_WEEK_ROW (self));

	bags[0] = self->bag;
	bags[1] = self->compressed_bag_first;
	bags[2] = self->compressed_bag_second;

	for (bb = 0; bb < 3; bb++) {
		if (e_cal_component_bag_get_item (bags[bb], client, uid, rid))
			e_cal_component_bag_remove (bags[bb], client, uid, rid);
	}
}

void
e_month_view_week_row_pin_component (EMonthViewWeekRow *self,
				     ECalClient *client,
				     const gchar *uid)
{
	ECalComponentBag *bags[3];
	guint ii;

	g_return_if_fail (E_IS_MONTH_VIEW_WEEK_ROW (self));

	bags[0] = self->bag;
	bags[1] = self->compressed_bag_first;
	bags[2] = self->compressed_bag_second;

	for (ii = 0; ii < G_N_ELEMENTS (bags); ii++) {
		const ECalComponentBagItem *item = e_cal_component_bag_get_item (bags[ii], client, uid, NULL);
		RowItemData *idata = item ? item->user_data : NULL;

		if (idata)
			idata->pinned = TRUE;
	}

	gtk_widget_queue_resize (GTK_WIDGET (self));
}

gboolean
e_month_view_week_row_is_editing (EMonthViewWeekRow *self)
{
	g_return_val_if_fail (E_IS_MONTH_VIEW_WEEK_ROW (self), FALSE);

	return month_view_week_row_bag_has_editing_widget (self->bag) ||
		month_view_week_row_bag_has_editing_widget (self->compressed_bag_first) ||
		month_view_week_row_bag_has_editing_widget (self->compressed_bag_second);
}

gboolean
e_month_view_week_row_is_overflow_button_focused (EMonthViewWeekRow *self)
{
	GtkWidget *toplevel, *focus_widget;
	gint ii;

	g_return_val_if_fail (E_IS_MONTH_VIEW_WEEK_ROW (self), FALSE);

	toplevel = gtk_widget_get_toplevel (GTK_WIDGET (self));
	focus_widget = GTK_IS_WINDOW (toplevel) ? gtk_window_get_focus (GTK_WINDOW (toplevel)) : NULL;

	if (!focus_widget)
		return FALSE;

	for (ii = 0; ii < 7; ii++) {
		if (self->overflow_button[ii] == focus_widget)
			return TRUE;
	}

	return FALSE;
}

void
e_month_view_week_row_set_time_selected (EMonthViewWeekRow *self,
					 gboolean selected_days[7])
{
	gint dd;

	g_return_if_fail (E_IS_MONTH_VIEW_WEEK_ROW (self));

	for (dd = 0; dd < 7; dd++) {
		self->day_is_selected[dd] = selected_days[dd];

		if (self->header_area[dd])
			gtk_widget_queue_draw (self->header_area[dd]);
	}

	if (self->week_number_label) {
		if (selected_days[0])
			gtk_style_context_add_class (gtk_widget_get_style_context (self->week_number_label), "selected");
		else
			gtk_style_context_remove_class (gtk_widget_get_style_context (self->week_number_label), "selected");
	}

	gtk_widget_queue_draw (GTK_WIDGET (self));
}

/**
 * e_month_view_week_row_get_day_info:
 * @self: an #EMonthViewWeekRow
 * @day_index: day index within the row, 0..6
 * @out_day_start: (out) (optional): return location for the day start
 * @out_zone: (out) (optional) (transfer none): return location for the time zone
 * @out_selected: (out) (optional): return location for whether the day is selected
 *
 * Returns: whether the row has the day information set
 *
 * Since: 3.64
 **/
gboolean
e_month_view_week_row_get_day_info (EMonthViewWeekRow *self,
				    guint day_index,
				    time_t *out_day_start,
				    ICalTimezone **out_zone,
				    gboolean *out_selected)
{
	g_return_val_if_fail (E_IS_MONTH_VIEW_WEEK_ROW (self), FALSE);
	g_return_val_if_fail (day_index < 7, FALSE);

	if (!self->zone)
		return FALSE;

	if (out_day_start)
		*out_day_start = self->day_starts[day_index];

	if (out_zone)
		*out_zone = self->zone;

	if (out_selected)
		*out_selected = self->day_is_selected[day_index];

	return TRUE;
}

void
e_month_view_week_row_update_selection_states (EMonthViewWeekRow *self,
					       GHashTable *selected_events)
{
	g_return_if_fail (E_IS_MONTH_VIEW_WEEK_ROW (self));

	month_view_week_row_update_selection_states_for_bag (self->bag, selected_events);
	month_view_week_row_update_selection_states_for_bag (self->compressed_bag_first, selected_events);
	month_view_week_row_update_selection_states_for_bag (self->compressed_bag_second, selected_events);
}

/**
 * e_month_view_week_row_find_component_widget:
 * @self: an #EMonthViewWeekRow
 * @client: an #ECalClient
 * @uid: a component UID
 *
 * Returns: (transfer none) (nullable): the #ECalComponentWidget
 *    for the given component, or %NULL, when not found
 *
 * Since: 3.64
 **/
ECalComponentWidget *
e_month_view_week_row_find_component_widget (EMonthViewWeekRow *self,
					     ECalClient *client,
					     const gchar *uid)
{
	GList *children, *link;
	ECalComponentWidget *found = NULL;

	g_return_val_if_fail (E_IS_MONTH_VIEW_WEEK_ROW (self), NULL);

	children = gtk_container_get_children (GTK_CONTAINER (self->inner_fixed));

	for (link = children; link && !found; link = g_list_next (link)) {
		GtkWidget *child = link->data;
		ECalComponent *comp;

		if (!E_IS_CAL_COMPONENT_WIDGET (child) ||
		    e_cal_component_widget_get_client (E_CAL_COMPONENT_WIDGET (child)) != client)
			continue;

		comp = e_cal_component_widget_get_component (E_CAL_COMPONENT_WIDGET (child));

		if (comp && g_strcmp0 (e_cal_component_get_uid (comp), uid) == 0)
			found = E_CAL_COMPONENT_WIDGET (child);
	}

	g_list_free (children);

	return found;
}

ECalComponentWidget *
e_month_view_week_row_find_component_widget_at (EMonthViewWeekRow *self,
						gint xx,
						gint yy,
						gint *out_day_index)
{
	GList *children, *link;
	ECalComponentWidget *found = NULL;

	g_return_val_if_fail (E_IS_MONTH_VIEW_WEEK_ROW (self), NULL);

	children = gtk_container_get_children (GTK_CONTAINER (self->inner_fixed));

	for (link = children; link; link = g_list_next (link)) {
		GtkWidget *child = link->data;
		GtkAllocation allocation;

		if (!E_IS_CAL_COMPONENT_WIDGET (child) || !gtk_widget_get_visible (child))
			continue;

		gtk_widget_get_allocation (child, &allocation);

		if (xx >= allocation.x && xx < allocation.x + allocation.width &&
		    yy >= allocation.y && yy < allocation.y + allocation.height) {
			found = E_CAL_COMPONENT_WIDGET (child);
			break;
		}
	}

	g_list_free (children);

	if (found && out_day_index)
		*out_day_index = e_month_view_week_row_day_index_at_point (self, xx, yy);

	return found;
}

static void
month_view_week_row_set_bag_component_hidden (ECalComponentBag *bag,
					      ECalComponentWidget *widget,
					      gboolean hidden,
					      gboolean *out_found)
{
	guint n_spans, span_index;

	n_spans = e_cal_component_bag_get_n_spans (bag);

	for (span_index = 0; span_index < n_spans && !*out_found; span_index++) {
		const GPtrArray *span_items = e_cal_component_bag_get_span (bag, span_index);
		guint ii;

		for (ii = 0; span_items && ii < span_items->len; ii++) {
			ECalComponentBagItem *item = g_ptr_array_index (span_items, ii);
			RowItemData *idata = item->user_data;

			if (idata && idata->widget == GTK_WIDGET (widget)) {
				idata->dnd_hidden = hidden;
				*out_found = TRUE;
				break;
			}
		}
	}
}

/**
 * e_month_view_week_row_set_component_hidden:
 * @self: an #EMonthViewWeekRow
 * @widget: an #ECalComponentWidget placed in the @self
 * @hidden: whether to hide it
 *
 * Hides or shows the @widget, without counting it as overflowed.
 *
 * Since: 3.64
 **/
void
e_month_view_week_row_set_component_hidden (EMonthViewWeekRow *self,
					    ECalComponentWidget *widget,
					    gboolean hidden)
{
	gboolean found = FALSE;

	g_return_if_fail (E_IS_MONTH_VIEW_WEEK_ROW (self));

	month_view_week_row_set_bag_component_hidden (self->bag, widget, hidden, &found);

	if (!found)
		month_view_week_row_set_bag_component_hidden (self->compressed_bag_first, widget, hidden, &found);

	if (!found)
		month_view_week_row_set_bag_component_hidden (self->compressed_bag_second, widget, hidden, &found);

	if (found)
		gtk_widget_queue_resize (GTK_WIDGET (self));
}

/**
 * e_month_view_week_row_set_dnd_preview:
 * @self: an #EMonthViewWeekRow
 * @day_index: day index within the row, 0..6
 * @client: an #ECalClient
 * @comp: an #ECalComponent
 * @show_time: whether to show the time in the preview
 *
 * Shows a preview of the @comp being dragged over the day @day_index.
 * Any previous preview is replaced.
 *
 * Since: 3.64
 **/
void
e_month_view_week_row_set_dnd_preview (EMonthViewWeekRow *self,
				       gint day_index,
				       ECalClient *client,
				       ECalComponent *comp,
				       gboolean show_time)
{
	g_return_if_fail (E_IS_MONTH_VIEW_WEEK_ROW (self));
	g_return_if_fail (day_index >= 0 && day_index < 7);
	g_return_if_fail (E_IS_CAL_CLIENT (client));
	g_return_if_fail (E_IS_CAL_COMPONENT (comp));

	e_month_view_week_row_stop_dnd_preview (self);

	self->dnd_preview_widget = e_cal_component_widget_new (client, comp, self->registry);
	g_object_add_weak_pointer (G_OBJECT (self->dnd_preview_widget), (gpointer *) &self->dnd_preview_widget);
	e_cal_component_widget_set_time_visible (E_CAL_COMPONENT_WIDGET (self->dnd_preview_widget), show_time);
	e_cal_component_widget_set_dragging (E_CAL_COMPONENT_WIDGET (self->dnd_preview_widget), TRUE);
	e_cal_component_widget_set_selected (E_CAL_COMPONENT_WIDGET (self->dnd_preview_widget), TRUE);
	gtk_widget_set_has_tooltip (self->dnd_preview_widget, FALSE);
	e_binding_bind_property (self, "show-end-time", self->dnd_preview_widget, "show-end-time", G_BINDING_SYNC_CREATE);
	e_binding_bind_property (self, "show-icons", self->dnd_preview_widget, "show-icons", G_BINDING_SYNC_CREATE);
	e_binding_bind_property (self, "with-transparency", self->dnd_preview_widget, "with-transparency", G_BINDING_SYNC_CREATE);
	self->dnd_preview_day = day_index;

	gtk_widget_set_visible (self->dnd_preview_widget, TRUE);
	gtk_fixed_put (GTK_FIXED (self->inner_fixed), self->dnd_preview_widget, 0, 0);

	gtk_widget_queue_resize (GTK_WIDGET (self));
}

/**
 * e_month_view_week_row_stop_dnd_preview:
 * @self: an #EMonthViewWeekRow
 *
 * Removes the preview set by e_month_view_week_row_set_dnd_preview(), if any.
 *
 * Since: 3.64
 **/
void
e_month_view_week_row_stop_dnd_preview (EMonthViewWeekRow *self)
{
	g_return_if_fail (E_IS_MONTH_VIEW_WEEK_ROW (self));

	if (self->dnd_preview_widget)
		gtk_widget_destroy (self->dnd_preview_widget);
}

gint
e_month_view_week_row_day_index_at_point (EMonthViewWeekRow *self,
					  gint xx,
					  gint yy)
{
	gint dd;

	g_return_val_if_fail (E_IS_MONTH_VIEW_WEEK_ROW (self), -1);

	for (dd = 0; dd < 7; dd++) {
		GtkAllocation allocation;

		if (!self->header_area[dd])
			continue;

		gtk_widget_get_allocation (self->header_area[dd], &allocation);

		if (xx < allocation.x || xx >= allocation.x + allocation.width)
			continue;

		if (self->compressed_pair_first == dd ||
		    (self->compressed_pair_first >= 0 && dd == self->compressed_pair_first + 1)) {
			GtkAllocation self_allocation;

			gtk_widget_get_allocation (GTK_WIDGET (self), &self_allocation);

			if (dd == self->compressed_pair_first && yy >= self_allocation.height / 2)
				continue;

			if (dd == self->compressed_pair_first + 1 && yy < self_allocation.height / 2)
				continue;
		}

		return dd;
	}

	return -1;
}

GHashTable *
e_month_view_week_row_dup_overflow_selected_events (EMonthViewWeekRow *self)
{
	g_return_val_if_fail (E_IS_MONTH_VIEW_WEEK_ROW (self), NULL);

	if (!self->overflow_popover)
		return NULL;

	return e_week_view_day_popover_dup_selected_events (E_WEEK_VIEW_DAY_POPOVER (self->overflow_popover));
}

static void
e_month_view_week_row_size_allocate (GtkWidget *widget,
				     GtkAllocation *allocation)
{
	EMonthViewWeekRow *self = E_MONTH_VIEW_WEEK_ROW (widget);

	GTK_WIDGET_CLASS (e_month_view_week_row_parent_class)->size_allocate (widget, allocation);

	month_view_week_row_relayout (self, allocation);
}

static void
e_month_view_week_row_style_updated (GtkWidget *widget)
{
	EMonthViewWeekRow *self = E_MONTH_VIEW_WEEK_ROW (widget);

	GTK_WIDGET_CLASS (e_month_view_week_row_parent_class)->style_updated (widget);

	self->header_height = 0;

	gtk_widget_queue_resize (widget);
}

static void
e_month_view_week_row_get_preferred_width (GtkWidget *widget,
					   gint *minimum,
					   gint *natural)
{
	if (minimum)
		*minimum = 1;
	if (natural)
		*natural = 1;
}

static void
e_month_view_week_row_get_preferred_width_for_height (GtkWidget *widget,
						       gint height,
						       gint *minimum,
						       gint *natural)
{
	e_month_view_week_row_get_preferred_width (widget, minimum, natural);
}

static void
e_month_view_week_row_get_preferred_height (GtkWidget *widget,
					    gint *minimum,
					    gint *natural)
{
	gint header_height = month_view_week_row_get_header_height (E_MONTH_VIEW_WEEK_ROW (widget));
	gint height = 3 * header_height;

	if (minimum)
		*minimum = height;
	if (natural)
		*natural = height;
}

static void
e_month_view_week_row_get_preferred_height_for_width (GtkWidget *widget,
						       gint width,
						       gint *minimum,
						       gint *natural)
{
	e_month_view_week_row_get_preferred_height (widget, minimum, natural);
}

static void
month_view_week_row_apply_show_icons_cb (GtkWidget *widget,
					 gpointer user_data)
{
	EMonthViewWeekRow *self = user_data;

	if (E_IS_CAL_COMPONENT_WIDGET (widget))
		e_cal_component_widget_set_show_icons (E_CAL_COMPONENT_WIDGET (widget), self->show_icons);
}

static void
e_month_view_week_row_set_property (GObject *object,
                                    guint prop_id,
                                    const GValue *value,
                                    GParamSpec *pspec)
{
	EMonthViewWeekRow *self = E_MONTH_VIEW_WEEK_ROW (object);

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
			gtk_container_foreach (GTK_CONTAINER (self->inner_fixed),
				month_view_week_row_apply_show_icons_cb, self);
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
			if (self->week_number_label)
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
e_month_view_week_row_get_property (GObject *object,
                                    guint prop_id,
                                    GValue *value,
                                    GParamSpec *pspec)
{
	EMonthViewWeekRow *self = E_MONTH_VIEW_WEEK_ROW (object);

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
e_month_view_week_row_dispose (GObject *object)
{
	EMonthViewWeekRow *self = E_MONTH_VIEW_WEEK_ROW (object);

	g_clear_object (&self->bag);
	g_clear_object (&self->compressed_bag_first);
	g_clear_object (&self->compressed_bag_second);
	g_clear_object (&self->registry);
	g_clear_object (&self->zone);

	G_OBJECT_CLASS (e_month_view_week_row_parent_class)->dispose (object);
}

static gboolean	e_month_view_week_row_focus	(GtkWidget *widget,
						 GtkDirectionType direction);

static void
e_month_view_week_row_class_init (EMonthViewWeekRowClass *klass)
{
	GObjectClass *object_class;
	GtkWidgetClass *widget_class;

	object_class = G_OBJECT_CLASS (klass);
	object_class->set_property = e_month_view_week_row_set_property;
	object_class->get_property = e_month_view_week_row_get_property;
	object_class->dispose = e_month_view_week_row_dispose;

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
	widget_class->size_allocate = e_month_view_week_row_size_allocate;
	widget_class->style_updated = e_month_view_week_row_style_updated;
	widget_class->draw = e_month_view_week_row_draw;
	widget_class->focus = e_month_view_week_row_focus;

	gtk_widget_class_set_accessible_type (widget_class, EA_TYPE_MONTH_VIEW_WEEK_ROW);
	widget_class->get_preferred_width = e_month_view_week_row_get_preferred_width;
	widget_class->get_preferred_width_for_height = e_month_view_week_row_get_preferred_width_for_height;
	widget_class->get_preferred_height = e_month_view_week_row_get_preferred_height;
	widget_class->get_preferred_height_for_width = e_month_view_week_row_get_preferred_height_for_width;

	g_signal_new ("switch-to-day-view",
		G_TYPE_FROM_CLASS (klass),
		G_SIGNAL_RUN_LAST,
		0, NULL, NULL,
		NULL,
		G_TYPE_NONE, 1, G_TYPE_INT);

	g_signal_new ("overflow-selection-changed",
		G_TYPE_FROM_CLASS (klass),
		G_SIGNAL_RUN_LAST,
		0, NULL, NULL,
		NULL,
		G_TYPE_NONE, 0);

	g_signal_new ("overflow-popover-closed",
		G_TYPE_FROM_CLASS (klass),
		G_SIGNAL_RUN_LAST,
		0, NULL, NULL,
		NULL,
		G_TYPE_NONE, 0);

	signals[SIGNAL_ITEM_FOCUSED] = g_signal_new (
		"item-focused",
		G_TYPE_FROM_CLASS (klass),
		G_SIGNAL_RUN_LAST,
		0, NULL, NULL, NULL,
		G_TYPE_NONE, 3,
		E_TYPE_CAL_CLIENT, E_TYPE_CAL_COMPONENT, G_TYPE_INT);

	signals[SIGNAL_SUMMARY_EDITED] = g_signal_new (
		"summary-edited",
		G_TYPE_FROM_CLASS (klass),
		G_SIGNAL_RUN_LAST,
		0, NULL, NULL, NULL,
		G_TYPE_NONE, 3,
		E_TYPE_CAL_CLIENT, E_TYPE_CAL_COMPONENT, G_TYPE_STRING);
}

typedef struct _FocusTarget {
	GtkWidget *widget;
	gint day;
	gint is_overflow;
	gint yy;
	gint xx;
} FocusTarget;

static void
month_view_week_row_collect_bag_targets (ECalComponentBag *bag,
					 GArray *targets)
{
	guint n_spans, span_index;

	n_spans = e_cal_component_bag_get_n_spans (bag);

	for (span_index = 0; span_index < n_spans; span_index++) {
		const GPtrArray *span_items = e_cal_component_bag_get_span (bag, span_index);
		guint ii;

		for (ii = 0; span_items && ii < span_items->len; ii++) {
			ECalComponentBagItem *item = g_ptr_array_index (span_items, ii);
			RowItemData *idata = item->user_data;
			FocusTarget target;
			GtkAllocation allocation;

			if (!idata || !idata->widget || !idata->attached ||
			    !gtk_widget_get_visible (idata->widget) || !gtk_widget_get_child_visible (idata->widget))
				continue;

			gtk_widget_get_allocation (idata->widget, &allocation);

			target.widget = idata->widget;
			target.day = idata->day_first;
			target.is_overflow = 0;
			target.yy = allocation.y;
			target.xx = allocation.x;

			g_array_append_val (targets, target);
		}
	}
}

static gint
month_view_week_row_focus_target_compare (gconstpointer ptr1,
					  gconstpointer ptr2)
{
	const FocusTarget *tgt1 = ptr1;
	const FocusTarget *tgt2 = ptr2;

	if (tgt1->day != tgt2->day)
		return tgt1->day - tgt2->day;

	if (tgt1->is_overflow != tgt2->is_overflow)
		return tgt1->is_overflow - tgt2->is_overflow;

	if (tgt1->yy != tgt2->yy)
		return tgt1->yy - tgt2->yy;

	return tgt1->xx - tgt2->xx;
}

static GArray *
month_view_week_row_collect_focus_targets (EMonthViewWeekRow *self)
{
	GArray *targets;
	gint dd;

	targets = g_array_new (FALSE, FALSE, sizeof (FocusTarget));

	month_view_week_row_collect_bag_targets (self->bag, targets);
	month_view_week_row_collect_bag_targets (self->compressed_bag_first, targets);
	month_view_week_row_collect_bag_targets (self->compressed_bag_second, targets);

	for (dd = 0; dd < 7; dd++) {
		FocusTarget target;

		if (!self->overflow_button[dd] || !gtk_widget_get_visible (self->overflow_button[dd]))
			continue;

		target.widget = self->overflow_button[dd];
		target.day = dd;
		target.is_overflow = 1;
		target.yy = 0;
		target.xx = 0;

		g_array_append_val (targets, target);
	}

	g_array_sort (targets, month_view_week_row_focus_target_compare);

	return targets;
}

static gboolean
e_month_view_week_row_focus (GtkWidget *widget,
			     GtkDirectionType direction)
{
	EMonthViewWeekRow *self = E_MONTH_VIEW_WEEK_ROW (widget);
	GtkWidget *toplevel, *focus_widget = NULL;
	GArray *targets;
	FocusTarget *target = NULL;
	gint current, next, count, ii;

	if (direction != GTK_DIR_TAB_FORWARD && direction != GTK_DIR_TAB_BACKWARD) {
		if (GTK_WIDGET_CLASS (e_month_view_week_row_parent_class)->focus (widget, direction))
			return TRUE;

		if (gtk_widget_get_can_focus (widget) && !gtk_widget_has_focus (widget)) {
			gtk_widget_grab_focus (widget);
			return TRUE;
		}

		return FALSE;
	}

	targets = month_view_week_row_collect_focus_targets (self);
	count = (gint) targets->len;

	toplevel = gtk_widget_get_toplevel (widget);
	if (GTK_IS_WINDOW (toplevel))
		focus_widget = gtk_window_get_focus (GTK_WINDOW (toplevel));

	current = direction == GTK_DIR_TAB_FORWARD ? -2 : count;

	if (focus_widget == widget) {
		current = -1;
	} else if (focus_widget && gtk_widget_is_ancestor (focus_widget, widget)) {
		for (ii = 0; ii < count; ii++) {
			FocusTarget *tgt = &g_array_index (targets, FocusTarget, ii);

			if (tgt->widget == focus_widget || gtk_widget_is_ancestor (focus_widget, tgt->widget)) {
				current = ii;
				break;
			}
		}
	}

	next = current + (direction == GTK_DIR_TAB_FORWARD ? 1 : -1);

	if (next < -1 || next >= count) {
		g_array_unref (targets);
		return FALSE;
	}

	if (next >= 0)
		target = &g_array_index (targets, FocusTarget, next);

	if (!target) {
		gtk_widget_grab_focus (widget);
		g_signal_emit (self, signals[SIGNAL_ITEM_FOCUSED], 0, NULL, NULL, -1);
	} else if (target->is_overflow) {
		gtk_widget_grab_focus (target->widget);
		g_signal_emit (self, signals[SIGNAL_ITEM_FOCUSED], 0, NULL, NULL, target->day);
	} else {
		ECalComponentWidget *comp_widget = E_CAL_COMPONENT_WIDGET (target->widget);

		gtk_widget_grab_focus (target->widget);
		g_signal_emit (self, signals[SIGNAL_ITEM_FOCUSED], 0,
			e_cal_component_widget_get_client (comp_widget),
			e_cal_component_widget_get_component (comp_widget), -1);
	}

	g_array_unref (targets);

	return TRUE;
}

static void
e_month_view_week_row_init (EMonthViewWeekRow *self)
{
	self->compressed_pair_first = -1;
	self->with_transparency = TRUE;

	self->bag = e_cal_component_bag_new ();
	self->compressed_bag_first = e_cal_component_bag_new ();
	self->compressed_bag_second = e_cal_component_bag_new ();

	e_cal_component_bag_set_use_whole_day (self->bag, TRUE);
	e_cal_component_bag_set_use_whole_day (self->compressed_bag_first, TRUE);
	e_cal_component_bag_set_use_whole_day (self->compressed_bag_second, TRUE);

	e_cal_component_bag_set_min_duration_minutes (self->bag, 1);
	e_cal_component_bag_set_min_duration_minutes (self->compressed_bag_first, 1);
	e_cal_component_bag_set_min_duration_minutes (self->compressed_bag_second, 1);

	e_cal_component_bag_set_sort_func (self->bag,
		cal_comp_util_compare_bag_items, self->bag, NULL);
	e_cal_component_bag_set_sort_func (self->compressed_bag_first,
		cal_comp_util_compare_bag_items, self->compressed_bag_first, NULL);
	e_cal_component_bag_set_sort_func (self->compressed_bag_second,
		cal_comp_util_compare_bag_items, self->compressed_bag_second, NULL);

	g_signal_connect (self->bag, "added", G_CALLBACK (month_view_week_row_bag_added_cb), self);
	g_signal_connect (self->bag, "removed", G_CALLBACK (month_view_week_row_bag_removed_cb), self);
	g_signal_connect (self->bag, "item-changed", G_CALLBACK (month_view_week_row_bag_item_changed_cb), self);
	g_signal_connect (self->bag, "span-changed", G_CALLBACK (month_view_week_row_bag_span_changed_cb), self);

	g_signal_connect (self->compressed_bag_first, "added", G_CALLBACK (month_view_week_row_bag_added_cb), self);
	g_signal_connect (self->compressed_bag_first, "removed", G_CALLBACK (month_view_week_row_bag_removed_cb), self);
	g_signal_connect (self->compressed_bag_first, "item-changed", G_CALLBACK (month_view_week_row_bag_item_changed_cb), self);
	g_signal_connect (self->compressed_bag_first, "span-changed", G_CALLBACK (month_view_week_row_bag_span_changed_cb), self);

	g_signal_connect (self->compressed_bag_second, "added", G_CALLBACK (month_view_week_row_bag_added_cb), self);
	g_signal_connect (self->compressed_bag_second, "removed", G_CALLBACK (month_view_week_row_bag_removed_cb), self);
	g_signal_connect (self->compressed_bag_second, "item-changed", G_CALLBACK (month_view_week_row_bag_item_changed_cb), self);
	g_signal_connect (self->compressed_bag_second, "span-changed", G_CALLBACK (month_view_week_row_bag_span_changed_cb), self);

	gtk_widget_set_has_window (GTK_WIDGET (self), TRUE);

	gtk_widget_add_events (GTK_WIDGET (self),
		GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
		GDK_POINTER_MOTION_MASK | GDK_KEY_PRESS_MASK |
		GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
	gtk_widget_set_can_focus (GTK_WIDGET (self), TRUE);

	self->overlay = gtk_overlay_new ();
	gtk_widget_set_visible (self->overlay, TRUE);
	gtk_fixed_put (GTK_FIXED (self), self->overlay, 0, 0);

	self->inner_fixed = gtk_fixed_new ();
	gtk_widget_set_visible (self->inner_fixed, TRUE);
	gtk_container_add (GTK_CONTAINER (self->overlay), self->inner_fixed);

	g_signal_connect (self->overlay, "get-child-position",
		G_CALLBACK (month_view_week_row_overlay_get_child_position_cb), self);

	gtk_widget_set_visible (GTK_WIDGET (self), TRUE);
}

EMonthViewWeekRow *
e_month_view_week_row_new (ESourceRegistry *registry)
{
	EMonthViewWeekRow *self;

	g_return_val_if_fail (E_IS_SOURCE_REGISTRY (registry), NULL);

	self = g_object_new (E_TYPE_MONTH_VIEW_WEEK_ROW, NULL);
	self->registry = g_object_ref (registry);

	return self;
}

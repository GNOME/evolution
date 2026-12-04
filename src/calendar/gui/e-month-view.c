/*
 * SPDX-FileCopyrightText: (C) 2026 Red Hat (www.redhat.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "evolution-config.h"

#include <math.h>
#include <glib/gi18n-lib.h>
#include <gtk/gtk.h>
#include <libecal/libecal.h>

#include "e-util/e-util.h"
#include "calendar-config.h"
#include "comp-util.h"
#include "e-cal-data-model.h"
#include "e-cal-ops.h"
#include "e-cal-data-model-subscriber.h"
#include "e-cal-model.h"
#include "e-cal-view-slider.h"
#include "e-month-view-common.h"
#include "e-month-view-week-row.h"

#include "e-month-view.h"

#define MONTH_VIEW_HEADER_TEXT_MARGIN 4

struct _EMonthView {
	ECalendarView parent;

	GtkWidget *banner_grid; /* created once in init */
	GtkWidget *banner_label[7]; /* created lazily */
	GtkWidget *weeks_slider; /* created once in init, holds weeks_grid */
	gboolean selection_hidden;
	GtkWidget *weeks_grid; /* created once in init, holds week_rows */
	GtkWidget *vscrollbar; /* created once in init */

	EMonthViewWeekRow *week_rows[6]; /* created once, on the first rebuild */

	time_t grid_start; /* first visible day, always a week-start-aligned date */
	time_t base_grid_start; /* grid_start corresponding to scrollbar value 0 */
	time_t requested_start_time;
	gboolean requested_start_is_exact_grid_start;

	gint weeks_shown; /* 2..6 */
	gdouble scroll_accumulator;

	gboolean subscribed;
	time_t subscribed_range_start;
	time_t subscribed_range_end;
	gint bags_frozen; /* depth of week row bag repack deferral */
	gboolean compress_weekend;
	gboolean show_event_end_times;
	gboolean show_week_numbers;

	GHashTable *known_components; /* gchar * -> KnownComponent *; everything currently in the subscribed range */

	gboolean has_selection;
	gint anchor_day_abs; /* 0..41, fixed end of a drag/Shift+click day-range selection */
	gint cursor_day_abs; /* 0..41, moving end */
	gboolean dragging;
	GHashTable *selected_events; /* ECalendarViewSelectionData * -> NULL */
	GHashTable *popover_selected_events; /* ECalendarViewSelectionData * -> NULL; overrides selected_events while a week row's overflow popover is open */

	gint dnd_press_x;
	gint dnd_press_y;
	gint dnd_from_day_abs;
	gint dnd_preview_day_abs;
	gboolean dnd_foreign;
	time_t dnd_foreign_from_time;
	gboolean dnd_started;
	gboolean dnd_edit_candidate;
	ECalComponentWidget *dnd_widget; /* weak pointer */
	GPtrArray *dnd_events; /* DndEvent * */

	PangoFontDescription *header_font_desc;
	gint month_format_widths[2]; /* indexed by use_full_month_name; worst-case pixel width needed for that format */
	gint week_number_width;
	gboolean month_format_widths_valid;
	gint month_header_last_width; /* day-cell width the current month_use_full_name was picked for, -1 when unknown */
	gboolean month_use_full_name;
};

typedef struct _KnownComponent {
	ECalClient *client;
	ECalComponent *comp;
	ECalComponentBagItem *item; /* cached routing data, invalidated with the display timezone */
} KnownComponent;

typedef ECalendarViewDndEvent DndEvent;

#define E_MONTH_VIEW_DND_GAP_TOLERANCE 1

static GtkTargetEntry dnd_target_table[] = {
	{ (gchar *) "application/x-e-calendar-event", 0, 0 }
};

enum {
	PROP_0,
	PROP_COMPRESS_WEEKEND,
	PROP_SHOW_EVENT_END_TIMES,
	PROP_SHOW_WEEK_NUMBERS,
	PROP_IS_EDITING,
	N_PROPS
};

static GParamSpec *properties[N_PROPS] = { NULL, };

static void	e_month_view_subscriber_init			(ECalDataModelSubscriberInterface *iface);
static void	e_month_view_apply_grid				(EMonthView *self);
static void	e_month_view_scrollbar_value_changed_cb		(GtkAdjustment *adjustment,
								 gpointer user_data);
static void	e_month_view_scrollbar_recenter			(EMonthView *self);
static void	e_month_view_month_scroll_by_week_changed_cb	(GSettings *settings,
								 const gchar *key,
								 gpointer user_data);
static void	e_month_view_finish_event_selection_change	(EMonthView *self,
								 gboolean changed);
static void	e_month_view_size_allocate			(GtkWidget *widget,
								 GtkAllocation *allocation);
static void	e_month_view_style_updated			(GtkWidget *widget);

G_DEFINE_TYPE_WITH_CODE (EMonthView, e_month_view, E_TYPE_CALENDAR_VIEW,
	G_IMPLEMENT_INTERFACE (E_TYPE_CAL_DATA_MODEL_SUBSCRIBER, e_month_view_subscriber_init))

static void
known_component_free (gpointer data)
{
	KnownComponent *known = data;

	if (!known)
		return;

	g_clear_object (&known->client);
	g_clear_object (&known->comp);
	if (known->item)
		e_cal_component_bag_item_free (known->item);
	g_free (known);
}

static time_t
e_month_view_calc_grid_start (EMonthView *self,
			      time_t near_time,
			      ICalTimezone *zone)
{
	ECalModel *model;
	GDateWeekday week_start_day;
	ICalTime *tt;
	time_t month_start;
	guint ical_weekday;
	gint shift;

	model = e_calendar_view_get_model (E_CALENDAR_VIEW (self));
	week_start_day = e_cal_model_get_week_start_day (model);

	tt = i_cal_time_new_from_timet_with_zone (near_time, FALSE, zone);

	if (!calendar_config_get_month_start_with_current_week ())
		i_cal_time_set_day (tt, 1);

	month_start = i_cal_time_as_timet_with_zone (tt, zone);
	ical_weekday = i_cal_time_day_of_week (tt);

	g_clear_object (&tt);

	shift = (gint) e_month_view_ical_day_of_week_to_gdate_weekday (ical_weekday) - (gint) week_start_day;
	if (shift < 0)
		shift += 7;

	return time_add_day_with_zone (time_day_begin_with_zone (month_start, zone), -shift, zone);
}

static time_t
e_month_view_shift_months (time_t near_time,
			   gint delta_months,
			   ICalTimezone *zone)
{
	ICalTime *tt;
	time_t result;
	gint month, year;

	tt = i_cal_time_new_from_timet_with_zone (near_time, FALSE, zone);

	month = i_cal_time_get_month (tt) - 1 + delta_months;
	year = i_cal_time_get_year (tt);

	year += month / 12;
	month = month % 12;

	if (month < 0) {
		month += 12;
		year--;
	}

	i_cal_time_set_month (tt, month + 1);
	i_cal_time_set_year (tt, year);

	result = i_cal_time_as_timet_with_zone (tt, zone);

	g_clear_object (&tt);

	return result;
}

static gchar *
e_month_view_build_key (ECalClient *client,
			const gchar *uid,
			const gchar *rid)
{
	return g_strdup_printf ("%p\x01%s\x01%s", (gpointer) client, uid, rid ? rid : "");
}

static void
e_month_view_route_component (EMonthView *self,
			      KnownComponent *known)
{
	ICalTimezone *zone;
	gint ii;

	if (!self->week_rows[0])
		return;

	if (!known->item) {
		zone = e_calendar_view_get_timezone (E_CALENDAR_VIEW (self));

		known->item = e_month_view_week_row_new_bag_item (self->week_rows[0], known->client, known->comp, zone);
		if (!known->item)
			return;
	}

	for (ii = 0; ii < 6; ii++) {
		e_month_view_week_row_route_item (self->week_rows[ii], known->item);
	}
}

static void
e_month_view_track_component (EMonthView *self,
			      ECalClient *client,
			      ECalComponent *comp)
{
	ECalComponentId *id;
	KnownComponent *known;
	gchar *key;
	gint ii;

	id = e_cal_component_get_id (comp);
	key = e_month_view_build_key (client, e_cal_component_id_get_uid (id), e_cal_component_id_get_rid (id));
	e_cal_component_id_free (id);

	known = g_new0 (KnownComponent, 1);
	known->client = g_object_ref (client);
	known->comp = g_object_ref (comp);

	g_hash_table_replace (self->known_components, key, known);

	e_month_view_route_component (self, known);

	if (g_hash_table_size (self->selected_events) > 0) {
		ECalendarViewSelectionData *sel_key = e_calendar_view_selection_data_new (client, e_cal_component_get_icalcomponent (comp));

		if (g_hash_table_contains (self->selected_events, sel_key))
			g_hash_table_replace (self->selected_events, sel_key, NULL);
		else
			e_calendar_view_selection_data_free (sel_key);

		for (ii = 0; ii < 6; ii++)
			e_month_view_week_row_update_selection_states (self->week_rows[ii], self->selected_events);
	}
}

static void
e_month_view_freeze_bags (EMonthView *self)
{
	gint ii;

	self->bags_frozen++;
	if (self->bags_frozen == 1) {
		for (ii = 0; ii < 6; ii++) {
			if (self->week_rows[ii])
				e_month_view_week_row_set_repack_frozen (self->week_rows[ii], TRUE);
		}
	}
}

static void
e_month_view_thaw_bags (EMonthView *self)
{
	gint ii;

	g_return_if_fail (self->bags_frozen > 0);

	self->bags_frozen--;
	if (self->bags_frozen == 0) {
		for (ii = 0; ii < 6; ii++) {
			if (self->week_rows[ii])
				e_month_view_week_row_set_repack_frozen (self->week_rows[ii], FALSE);
		}
	}
}

static void
e_month_view_reroute_all_known (EMonthView *self)
{
	GHashTableIter iter;
	gpointer value;

	e_month_view_freeze_bags (self);

	g_hash_table_iter_init (&iter, self->known_components);

	while (g_hash_table_iter_next (&iter, NULL, &value)) {
		KnownComponent *known = value;

		e_month_view_route_component (self, known);
	}

	e_month_view_thaw_bags (self);
}

static void
month_view_banner_ensure_label (EMonthView *self,
				gint day_index)
{
	if (self->banner_label[day_index])
		return;

	self->banner_label[day_index] = gtk_label_new (NULL);
	g_object_set (self->banner_label[day_index],
		"visible", TRUE,
		"halign", GTK_ALIGN_CENTER,
		"hexpand", TRUE,
		"margin", 4,
		NULL);
}

static void
e_month_view_update_banner (EMonthView *self)
{
	EMonthViewWeekRow *first_row = self->week_rows[0];
	ICalTimezone *zone = e_calendar_view_get_timezone (E_CALENDAR_VIEW (self));
	gint compressed_pair_first;
	gint dd;

	compressed_pair_first = e_month_view_week_row_get_compressed_pair_first (first_row);

	for (dd = 0; dd < 7; dd++) {
		ICalTime *tt;
		struct tm tm;
		gchar buffer[64];
		gint grid_col;

		if (compressed_pair_first >= 0 && dd == compressed_pair_first + 1) {
			if (self->banner_label[dd])
				gtk_widget_set_visible (self->banner_label[dd], FALSE);

			continue;
		}

		month_view_banner_ensure_label (self, dd);

		tt = i_cal_time_new_from_timet_with_zone (e_month_view_week_row_get_day_start (first_row, dd), FALSE, zone);
		tm = e_cal_util_icaltime_to_tm (tt);
		g_clear_object (&tt);

		if (compressed_pair_first == dd) {
			ICalTime *second_tt;
			struct tm second_tm;
			gchar second_buffer[32];

			e_utf8_strftime (buffer, sizeof (buffer), "%a", &tm);

			second_tt = i_cal_time_new_from_timet_with_zone (
				e_month_view_week_row_get_day_start (first_row, dd + 1), FALSE, zone);
			second_tm = e_cal_util_icaltime_to_tm (second_tt);
			g_clear_object (&second_tt);

			e_utf8_strftime (second_buffer, sizeof (second_buffer), "%a", &second_tm);

			g_strlcat (buffer, "/", sizeof (buffer));
			g_strlcat (buffer, second_buffer, sizeof (buffer));
		} else {
			e_utf8_strftime (buffer, sizeof (buffer), "%A", &tm);
		}

		gtk_label_set_text (GTK_LABEL (self->banner_label[dd]), buffer);

		grid_col = e_month_view_week_row_get_grid_col (first_row, dd);

		if (!gtk_widget_get_parent (self->banner_label[dd])) {
			gtk_grid_attach (GTK_GRID (self->banner_grid), self->banner_label[dd], grid_col, 0, 1, 1);
		} else {
			gtk_container_child_set (GTK_CONTAINER (self->banner_grid), self->banner_label[dd],
				"left-attach", grid_col,
				"top-attach", 0,
				NULL);
		}

		gtk_widget_set_visible (self->banner_label[dd], TRUE);
	}

	gtk_widget_queue_draw (self->banner_grid);
}

static void
e_month_view_update_colors (EMonthView *self)
{
	ECalendarViewThemeColors theme_colors;
	gint ii;

	if (!self->week_rows[0])
		return;

	e_calendar_view_get_theme_colors (E_CALENDAR_VIEW (self), &theme_colors);

	for (ii = 0; ii < 6; ii++)
		e_month_view_week_row_update_colors (self->week_rows[ii], &theme_colors);
}

static gboolean
e_month_view_banner_draw_cb (GtkWidget *widget,
			     cairo_t *cr,
			     gpointer user_data)
{
	EMonthView *self = user_data;
	ECalendarViewThemeColors theme_colors;
	gint width, height, num_columns, cc;

	width = gtk_widget_get_allocated_width (widget);
	height = gtk_widget_get_allocated_height (widget);
	num_columns = self->week_rows[0] &&
		e_month_view_week_row_get_compressed_pair_first (self->week_rows[0]) >= 0 ? 6 : 7;

	e_calendar_view_get_theme_colors (E_CALENDAR_VIEW (self), &theme_colors);

	gdk_cairo_set_source_rgba (cr, &theme_colors.dark);
	cairo_set_line_width (cr, 0.5);

	for (cc = 1; cc <= num_columns; cc++) {
		gint xx = width * cc / num_columns;

		cairo_move_to (cr, xx - 0.5, 0);
		cairo_line_to (cr, xx - 0.5, height);
	}

	cairo_move_to (cr, 0, height - 0.5);
	cairo_line_to (cr, width, height - 0.5);
	cairo_stroke (cr);

	return GDK_EVENT_PROPAGATE;
}

static gint
e_month_view_find_row_index (EMonthView *self,
			     GtkWidget *row_widget)
{
	gint ii;

	for (ii = 0; ii < 6; ii++) {
		if (GTK_WIDGET (self->week_rows[ii]) == row_widget)
			return ii;
	}

	return -1;
}

static void
e_month_view_update_selection_highlights (EMonthView *self)
{
	gint lo = -1, hi = -1;
	gint row_index;

	if (self->has_selection && !self->selection_hidden) {
		lo = MIN (self->anchor_day_abs, self->cursor_day_abs);
		hi = MAX (self->anchor_day_abs, self->cursor_day_abs);
	}

	for (row_index = 0; row_index < 6; row_index++) {
		gboolean selected_days[7];
		gint dd;

		for (dd = 0; dd < 7; dd++) {
			gint abs_day = row_index * 7 + dd;

			selected_days[dd] = self->has_selection && !self->selection_hidden && abs_day >= lo && abs_day <= hi;
		}

		e_month_view_week_row_set_time_selected (self->week_rows[row_index], selected_days);
	}
}

static void
e_month_view_set_selection_hidden (EMonthView *self,
				   gboolean hidden)
{
	if ((self->selection_hidden ? 1 : 0) == (hidden ? 1 : 0))
		return;

	self->selection_hidden = hidden;

	if (self->week_rows[0])
		e_month_view_update_selection_highlights (self);
}

static void
e_month_view_slider_finished_cb (ECalViewSlider *slider,
				 gpointer user_data)
{
	e_month_view_set_selection_hidden (user_data, FALSE);
}

static void
e_month_view_prepare_slide (EMonthView *self)
{
	e_month_view_set_selection_hidden (self, TRUE);

	if (!e_cal_view_slider_prepare (E_CAL_VIEW_SLIDER (self->weeks_slider)))
		e_month_view_set_selection_hidden (self, FALSE);
}

static void
e_month_view_finish_time_selection_change (EMonthView *self)
{
	e_month_view_update_selection_highlights (self);

	g_signal_emit_by_name (self, "selected-time-changed");
}

static void
e_month_view_set_selected_day_range (EMonthView *self,
				     gint anchor_abs,
				     gint cursor_abs)
{
	if (g_hash_table_size (self->selected_events) > 0) {
		g_hash_table_remove_all (self->selected_events);
		e_month_view_finish_event_selection_change (self, TRUE);
	}

	self->has_selection = TRUE;
	self->anchor_day_abs = CLAMP (anchor_abs, 0, self->weeks_shown * 7 - 1);
	self->cursor_day_abs = CLAMP (cursor_abs, 0, self->weeks_shown * 7 - 1);

	e_month_view_finish_time_selection_change (self);
}

static void
e_month_view_clear_day_selection (EMonthView *self)
{
	if (!self->has_selection)
		return;

	self->has_selection = FALSE;

	e_month_view_update_selection_highlights (self);
}

static void
e_month_view_finish_event_selection_change (EMonthView *self,
					    gboolean changed)
{
	gint ii;

	if (!changed)
		return;

	if (g_hash_table_size (self->selected_events) > 0)
		e_month_view_clear_day_selection (self);

	for (ii = 0; ii < 6; ii++)
		e_month_view_week_row_update_selection_states (self->week_rows[ii], self->selected_events);

	g_signal_emit_by_name (self, "selection-changed");
}

static void
e_month_view_select_only_event (EMonthView *self,
				ECalClient *client,
				ECalComponent *comp)
{
	ICalComponent *icalcomp = e_cal_component_get_icalcomponent (comp);
	ECalendarViewSelectionData *key;
	gboolean changed;

	key = e_calendar_view_selection_data_new (client, icalcomp);

	changed = g_hash_table_size (self->selected_events) != 1 ||
		!g_hash_table_contains (self->selected_events, key);

	if (changed) {
		g_hash_table_remove_all (self->selected_events);
		g_hash_table_replace (self->selected_events, key, NULL);
	} else {
		e_calendar_view_selection_data_free (key);
	}

	e_month_view_finish_event_selection_change (self, changed);
}

static void
e_month_view_click_select_event (EMonthView *self,
				 ECalClient *client,
				 ECalComponent *comp,
				 GdkModifierType state)
{
	if ((state & GDK_CONTROL_MASK) != 0) {
		ICalComponent *icalcomp = e_cal_component_get_icalcomponent (comp);
		ECalendarViewSelectionData *key;

		key = e_calendar_view_selection_data_new (client, icalcomp);

		if (g_hash_table_remove (self->selected_events, key))
			e_calendar_view_selection_data_free (key);
		else
			g_hash_table_replace (self->selected_events, key, NULL);

		e_month_view_finish_event_selection_change (self, TRUE);
	} else {
		e_month_view_select_only_event (self, client, comp);
	}
}

static void
e_month_view_right_click_select_event (EMonthView *self,
				       ECalClient *client,
				       ECalComponent *comp)
{
	ICalComponent *icalcomp;
	ECalendarViewSelectionData *key;

	icalcomp = e_cal_component_get_icalcomponent (comp);
	key = e_calendar_view_selection_data_new (client, icalcomp);

	if (g_hash_table_contains (self->selected_events, key)) {
		e_calendar_view_selection_data_free (key);
		return;
	}

	g_hash_table_remove_all (self->selected_events);
	g_hash_table_replace (self->selected_events, key, NULL);

	e_month_view_finish_event_selection_change (self, TRUE);
}

static void
e_month_view_clear_event_selection (EMonthView *self)
{
	gboolean changed = g_hash_table_size (self->selected_events) > 0;

	if (changed)
		g_hash_table_remove_all (self->selected_events);

	e_month_view_finish_event_selection_change (self, changed);
}

static void
e_month_view_set_popover_selection_override (EMonthView *self,
					     GHashTable *selected_events /* nullable, transfer full */)
{
	g_clear_pointer (&self->popover_selected_events, g_hash_table_unref);
	self->popover_selected_events = selected_events;

	g_signal_emit_by_name (self, "selection-changed");
}

static void
e_month_view_row_switch_to_day_view_cb (EMonthViewWeekRow *row,
					gint day_index,
					gpointer user_data)
{
	EMonthView *self = user_data;
	time_t day_start;

	day_start = e_month_view_week_row_get_day_start (row, day_index);

	e_calendar_view_move_view_range (E_CALENDAR_VIEW (self), E_CALENDAR_VIEW_MOVE_TO_EXACT_DAY, day_start);
}

static void
e_month_view_row_overflow_selection_changed_cb (EMonthViewWeekRow *row,
						gpointer user_data)
{
	EMonthView *self = user_data;

	e_month_view_set_popover_selection_override (self, e_month_view_week_row_dup_overflow_selected_events (row));
}

static void
e_month_view_row_overflow_popover_closed_cb (EMonthViewWeekRow *row,
					     gpointer user_data)
{
	EMonthView *self = user_data;

	e_month_view_set_popover_selection_override (self, NULL);
}

static void
e_month_view_row_item_focused_cb (EMonthViewWeekRow *row,
				  ECalClient *client,
				  ECalComponent *comp,
				  gint day_index,
				  gpointer user_data)
{
	EMonthView *self = user_data;
	gint row_index, abs_day;

	row_index = e_month_view_find_row_index (self, GTK_WIDGET (row));
	if (row_index < 0)
		return;

	if (comp) {
		e_month_view_click_select_event (self, client, comp, 0);
		return;
	}

	if (day_index >= 0)
		abs_day = row_index * 7 + day_index;
	else if (self->has_selection && self->cursor_day_abs / 7 == row_index)
		abs_day = self->cursor_day_abs;
	else
		abs_day = row_index * 7;

	self->anchor_day_abs = abs_day;
	self->cursor_day_abs = abs_day;

	e_month_view_clear_event_selection (self);

	if (e_month_view_week_row_is_overflow_button_focused (row))
		e_month_view_clear_day_selection (self);
	else
		e_month_view_set_selected_day_range (self, abs_day, abs_day);
}

static gboolean
e_month_view_day_in_selection (EMonthView *self,
			       gint abs_day)
{
	return self->has_selection &&
		abs_day >= MIN (self->anchor_day_abs, self->cursor_day_abs) &&
		abs_day <= MAX (self->anchor_day_abs, self->cursor_day_abs);
}

static void
dnd_event_free (gpointer ptr)
{
	DndEvent *dnd_event = ptr;

	if (dnd_event) {
		g_clear_object (&dnd_event->client);
		g_clear_object (&dnd_event->comp);
		g_free (dnd_event);
	}
}

static void
e_month_view_add_dnd_event (GPtrArray *dnd_events,
			    ECalClient *client,
			    ECalComponent *comp)
{
	DndEvent *dnd_event = g_new0 (DndEvent, 1);

	dnd_event->client = g_object_ref (client);
	dnd_event->comp = g_object_ref (comp);

	g_ptr_array_add (dnd_events, dnd_event);
}

static gboolean
e_month_view_dnd_events_any_readonly (GPtrArray *dnd_events)
{
	guint ii;

	for (ii = 0; ii < dnd_events->len; ii++) {
		DndEvent *dnd_event = g_ptr_array_index (dnd_events, ii);

		if (e_client_is_readonly (E_CLIENT (dnd_event->client)))
			return TRUE;
	}

	return FALSE;
}

static ECalClient *
e_month_view_dnd_events_get_common_client (GPtrArray *dnd_events)
{
	ECalClient *common_client = NULL;
	guint ii;

	for (ii = 0; ii < dnd_events->len; ii++) {
		DndEvent *dnd_event = g_ptr_array_index (dnd_events, ii);

		if (!common_client)
			common_client = dnd_event->client;
		else if (common_client != dnd_event->client)
			return NULL;
	}

	return common_client;
}

static GPtrArray *
e_month_view_collect_dnd_events (EMonthView *self,
				 ECalClient *client,
				 ECalComponent *comp)
{
	GPtrArray *dnd_events;
	ICalComponent *icalcomp = e_cal_component_get_icalcomponent (comp);
	ECalendarViewSelectionData *key = e_calendar_view_selection_data_new (client, icalcomp);
	gboolean in_selection = g_hash_table_contains (self->selected_events, key);

	dnd_events = g_ptr_array_new_with_free_func (dnd_event_free);

	if (in_selection && g_hash_table_size (self->selected_events) > 1) {
		GHashTableIter iter;
		gpointer value;

		e_month_view_add_dnd_event (dnd_events, client, comp);

		g_hash_table_iter_init (&iter, self->known_components);

		while (g_hash_table_iter_next (&iter, NULL, &value)) {
			KnownComponent *known = value;
			ECalendarViewSelectionData *known_key;

			known_key = e_calendar_view_selection_data_new (known->client, e_cal_component_get_icalcomponent (known->comp));

			if (!e_calendar_view_selection_data_equal (known_key, key) &&
			    g_hash_table_contains (self->selected_events, known_key))
				e_month_view_add_dnd_event (dnd_events, known->client, known->comp);

			e_calendar_view_selection_data_free (known_key);
		}
	}

	if (dnd_events->len == 0)
		e_month_view_add_dnd_event (dnd_events, client, comp);

	e_calendar_view_selection_data_free (key);

	return dnd_events;
}

static void
e_month_view_stop_dnd_preview (EMonthView *self)
{
	if (self->dnd_preview_day_abs >= 0 && self->week_rows[self->dnd_preview_day_abs / 7])
		e_month_view_week_row_stop_dnd_preview (self->week_rows[self->dnd_preview_day_abs / 7]);

	if (self->dnd_preview_day_abs >= 0 && self->dnd_widget && self->dnd_from_day_abs >= 0 && self->week_rows[self->dnd_from_day_abs / 7])
		e_month_view_week_row_set_component_hidden (self->week_rows[self->dnd_from_day_abs / 7], self->dnd_widget, FALSE);

	self->dnd_preview_day_abs = -1;
}

static void
e_month_view_disarm_event_dnd (EMonthView *self)
{
	e_calendar_view_dnd_session_end (E_CALENDAR_VIEW (self));

	e_month_view_stop_dnd_preview (self);

	if (self->dnd_widget) {
		e_cal_component_widget_set_dragging (self->dnd_widget, FALSE);
		gtk_widget_set_has_tooltip (GTK_WIDGET (self->dnd_widget), TRUE);

		g_object_remove_weak_pointer (G_OBJECT (self->dnd_widget), (gpointer *) &self->dnd_widget);
		self->dnd_widget = NULL;
	}

	g_clear_pointer (&self->dnd_events, g_ptr_array_unref);

	self->dnd_from_day_abs = -1;
	self->dnd_started = FALSE;
	self->dnd_foreign = FALSE;
	self->dnd_edit_candidate = FALSE;
}

static void
e_month_view_dnd_adopt_foreign (EMonthView *self)
{
	GPtrArray *events;
	time_t from_time = 0;

	events = e_calendar_view_dnd_session_ref_foreign_events (E_CALENDAR_VIEW (self), &from_time);

	if (!events) {
		if (self->dnd_foreign)
			e_month_view_disarm_event_dnd (self);
		return;
	}

	if (self->dnd_foreign && self->dnd_events == events) {
		g_ptr_array_unref (events);
		return;
	}

	e_month_view_disarm_event_dnd (self);

	self->dnd_events = events;
	self->dnd_foreign = TRUE;
	self->dnd_foreign_from_time = from_time;
}

static gint
e_month_view_dnd_get_diff_days (EMonthView *self,
				gint target_abs_day)
{
	ICalTimezone *zone;
	time_t target_start;

	if (!self->dnd_foreign)
		return target_abs_day - self->dnd_from_day_abs;

	zone = e_calendar_view_get_timezone (E_CALENDAR_VIEW (self));
	target_start = time_add_day_with_zone (self->grid_start, target_abs_day, zone);

	return (gint) lround ((gdouble) (target_start - self->dnd_foreign_from_time) / (24.0 * 60.0 * 60.0));
}

static void
e_month_view_arm_event_dnd (EMonthView *self,
			    ECalComponentWidget *comp_widget,
			    ECalClient *client,
			    ECalComponent *comp,
			    gint abs_day,
			    GdkEventButton *event)
{
	e_month_view_disarm_event_dnd (self);

	self->dnd_press_x = (gint) event->x;
	self->dnd_press_y = (gint) event->y;
	self->dnd_from_day_abs = abs_day;

	self->dnd_widget = comp_widget;
	g_object_add_weak_pointer (G_OBJECT (comp_widget), (gpointer *) &self->dnd_widget);

	self->dnd_events = e_month_view_collect_dnd_events (self, client, comp);
}

static void
e_month_view_begin_event_dnd (EMonthView *self,
			      GtkWidget *widget,
			      GdkEventMotion *event)
{
	GtkTargetList *target_list;
	GdkDragAction actions;

	e_calendar_view_cancel_pending_editing (E_CALENDAR_VIEW (self));

	self->dnd_started = TRUE;

	actions = e_month_view_dnd_events_any_readonly (self->dnd_events) ?
		GDK_ACTION_COPY : (GDK_ACTION_COPY | GDK_ACTION_MOVE);

	target_list = gtk_target_list_new (dnd_target_table, G_N_ELEMENTS (dnd_target_table));

	if (e_month_view_dnd_events_get_common_client (self->dnd_events))
		e_target_list_add_calendar_targets (target_list, 1);

	e_calendar_view_dnd_session_begin (E_CALENDAR_VIEW (self), self->dnd_events,
		time_add_day_with_zone (self->grid_start, self->dnd_from_day_abs, e_calendar_view_get_timezone (E_CALENDAR_VIEW (self))));

	gtk_drag_begin_with_coordinates (widget, target_list, actions, 1, (GdkEvent *) event, -1, -1);

	gtk_target_list_unref (target_list);

	if (self->dnd_widget) {
		e_cal_component_widget_set_dragging (self->dnd_widget, TRUE);
		gtk_widget_set_has_tooltip (GTK_WIDGET (self->dnd_widget), FALSE);
	}
}

static gint
e_month_view_dnd_get_target_abs_day (EMonthView *self,
				     GtkWidget *grid,
				     gint xx,
				     gint yy)
{
	gint ii;

	for (ii = 0; ii < 6; ii++) {
		GtkWidget *row_widget = GTK_WIDGET (self->week_rows[ii]);
		gint row_x, row_y, row_width, row_height, day_in_row;

		if (!row_widget || !gtk_widget_get_visible (row_widget) ||
		    !gtk_widget_translate_coordinates (grid, row_widget, xx, yy, &row_x, &row_y))
			continue;

		row_width = gtk_widget_get_allocated_width (row_widget);
		row_height = gtk_widget_get_allocated_height (row_widget);

		if (row_x < 0 || row_x >= row_width || row_y < 0 || row_y >= row_height + E_MONTH_VIEW_DND_GAP_TOLERANCE)
			continue;

		day_in_row = e_month_view_week_row_day_index_at_point (self->week_rows[ii], row_x, MIN (row_y, row_height - 1));
		if (day_in_row < 0)
			return -1;

		return ii * 7 + day_in_row;
	}

	return -1;
}

static gboolean
e_month_view_dnd_target_can_drop (EMonthView *self,
				  gint target_abs_day)
{
	return target_abs_day >= 0 && self->dnd_events && self->dnd_events->len > 0 &&
		target_abs_day != self->dnd_from_day_abs &&
		!e_month_view_dnd_events_any_readonly (self->dnd_events);
}

static GdkDragAction
e_month_view_dnd_pick_action (GtkWidget *widget,
			      GdkDragContext *context)
{
	GdkDragAction possible_actions = gdk_drag_context_get_actions (context);
	GdkModifierType mask = 0;

	gdk_window_get_device_position (gtk_widget_get_window (widget),
		gdk_drag_context_get_device (context), NULL, NULL, &mask);

	if ((mask & GDK_CONTROL_MASK) != 0 && (possible_actions & GDK_ACTION_COPY) != 0)
		return GDK_ACTION_COPY;

	if ((possible_actions & GDK_ACTION_MOVE) != 0)
		return GDK_ACTION_MOVE;

	if ((possible_actions & GDK_ACTION_COPY) != 0)
		return GDK_ACTION_COPY;

	return 0;
}

static gboolean
e_month_view_row_drag_motion_cb (GtkWidget *widget,
				 GdkDragContext *context,
				 gint xx,
				 gint yy,
				 guint drag_time,
				 gpointer user_data)
{
	EMonthView *self = user_data;
	gint target_abs_day;
	gboolean can_drop;

	e_month_view_dnd_adopt_foreign (self);

	if (!self->dnd_events && e_calendar_view_drag_target_is_calendar (widget, context)) {
		gdk_drag_status (context, GDK_ACTION_COPY, drag_time);
		return TRUE;
	}

	target_abs_day = e_month_view_dnd_get_target_abs_day (self, widget, xx, yy);
	can_drop = e_month_view_dnd_target_can_drop (self, target_abs_day);

	gdk_drag_status (context, can_drop ? e_month_view_dnd_pick_action (widget, context) : 0, drag_time);

	if (can_drop) {
		if (self->dnd_preview_day_abs != target_abs_day) {
			DndEvent *dnd_event = g_ptr_array_index (self->dnd_events, 0);
			ECalComponentDateTime *dtstart = e_cal_component_get_dtstart (dnd_event->comp);
			gboolean show_time = dtstart && e_cal_component_datetime_get_value (dtstart) &&
				!i_cal_time_is_date (e_cal_component_datetime_get_value (dtstart));

			e_month_view_stop_dnd_preview (self);
			e_month_view_week_row_set_dnd_preview (self->week_rows[target_abs_day / 7], target_abs_day % 7,
				dnd_event->client, dnd_event->comp, show_time);
			self->dnd_preview_day_abs = target_abs_day;

			if (self->dnd_widget && self->week_rows[self->dnd_from_day_abs / 7])
				e_month_view_week_row_set_component_hidden (self->week_rows[self->dnd_from_day_abs / 7], self->dnd_widget, TRUE);

			e_cal_component_datetime_free (dtstart);
		}
	} else {
		e_month_view_stop_dnd_preview (self);
	}

	return TRUE;
}

static void
e_month_view_row_drag_leave_cb (GtkWidget *widget,
				GdkDragContext *context,
				guint drag_time,
				gpointer user_data)
{
	EMonthView *self = user_data;

	if (self->dnd_foreign)
		e_month_view_disarm_event_dnd (self);
	else
		e_month_view_stop_dnd_preview (self);
}

static gboolean
e_month_view_row_drag_drop_cb (GtkWidget *widget,
			       GdkDragContext *context,
			       gint xx,
			       gint yy,
			       guint drag_time,
			       gpointer user_data)
{
	EMonthView *self = user_data;
	gint target_abs_day;
	gboolean can_drop;

	e_month_view_dnd_adopt_foreign (self);

	if (!self->dnd_events)
		return FALSE;

	target_abs_day = e_month_view_dnd_get_target_abs_day (self, widget, xx, yy);
	can_drop = e_month_view_dnd_target_can_drop (self, target_abs_day);

	e_month_view_stop_dnd_preview (self);

	if (can_drop) {
		ECalModel *model = e_calendar_view_get_model (E_CALENDAR_VIEW (self));
		GtkWidget *toplevel = gtk_widget_get_toplevel (widget);
		GtkWindow *parent = GTK_IS_WINDOW (toplevel) ? GTK_WINDOW (toplevel) : NULL;
		gboolean is_move = gdk_drag_context_get_selected_action (context) == GDK_ACTION_MOVE;
		gint diff_days = e_month_view_dnd_get_diff_days (self, target_abs_day);
		GPtrArray *dnd_events;
		gboolean submitted;
		guint ii;

		dnd_events = g_ptr_array_ref (self->dnd_events);

		for (ii = 0; ii < dnd_events->len; ii++) {
			DndEvent *dnd_event = g_ptr_array_index (dnd_events, ii);

			submitted = FALSE;

			cal_comp_util_move_component_by_days (parent, model, dnd_event->client, dnd_event->comp, diff_days, is_move, &submitted);

			if (submitted)
				e_cal_component_widget_set_saving_for_component (GTK_WIDGET (self), dnd_event->client, dnd_event->comp, TRUE);
		}

		g_ptr_array_unref (dnd_events);
	}

	if (self->dnd_foreign)
		e_month_view_disarm_event_dnd (self);

	gtk_drag_finish (context, can_drop, FALSE, drag_time);

	return TRUE;
}

static void
e_month_view_row_drag_end_cb (GtkWidget *widget,
			      GdkDragContext *context,
			      gpointer user_data)
{
	EMonthView *self = user_data;

	e_month_view_disarm_event_dnd (self);
}

static void
e_month_view_row_drag_data_get_cb (GtkWidget *widget,
				   GdkDragContext *context,
				   GtkSelectionData *selection_data,
				   guint info,
				   guint drag_time,
				   gpointer user_data)
{
	EMonthView *self = user_data;
	ECalClient *client;
	ICalComponent *vcal;
	gchar *comp_str;
	guint ii;

	if (info != 1 || !self->dnd_events || self->dnd_events->len == 0)
		return;

	client = e_month_view_dnd_events_get_common_client (self->dnd_events);
	if (!client)
		return;

	vcal = e_cal_util_new_top_level ();

	for (ii = 0; ii < self->dnd_events->len; ii++) {
		DndEvent *dnd_event = g_ptr_array_index (self->dnd_events, ii);
		ICalComponent *icalcomp = e_cal_component_get_icalcomponent (dnd_event->comp);
		ICalComponent *clone = i_cal_component_clone (icalcomp);

		e_cal_util_add_timezones_from_component (vcal, icalcomp);

		if (clone)
			i_cal_component_take_component (vcal, clone);
	}

	comp_str = i_cal_component_as_ical_string (vcal);

	if (comp_str) {
		ESource *source = e_client_get_source (E_CLIENT (client));
		gchar *payload = g_strconcat (e_source_get_uid (source), "\n", comp_str, NULL);

		e_selection_data_set_calendar (selection_data, payload, -1);

		g_free (payload);
	}

	g_free (comp_str);
	g_clear_object (&vcal);
}

static void	e_month_view_component_removed	(ECalDataModelSubscriber *subscriber,
						 ECalClient *client,
						 const gchar *uid,
						 const gchar *rid);

static ECalComponentWidget *
e_month_view_find_type_ahead_widget (EMonthView *self,
				     ECalClient *client,
				     const gchar *uid)
{
	ECalComponentWidget *widget = NULL;
	gint ii;

	for (ii = 0; ii < 6 && !widget; ii++) {
		widget = e_month_view_week_row_find_component_widget (self->week_rows[ii], client, uid);
	}

	return widget;
}

typedef struct _EMonthViewTypeAhead {
	GWeakRef view;
	GdkEventKey *key_event;
	ECalClient *client;
	gchar *uid;
	gboolean tried_fallback;
	gboolean committed;
} EMonthViewTypeAhead;

static void
e_month_view_type_ahead_free (gpointer ptr)
{
	EMonthViewTypeAhead *tad = ptr;

	if (!tad)
		return;

	g_weak_ref_clear (&tad->view);

	if (tad->key_event)
		gdk_event_free ((GdkEvent *) tad->key_event);

	g_clear_object (&tad->client);
	g_free (tad->uid);
	g_free (tad);
}

static void
e_month_view_type_ahead_remove (EMonthViewTypeAhead *tad)
{
	EMonthView *self = g_weak_ref_get (&tad->view);

	if (!self)
		return;

	if (tad->client && tad->uid)
		e_month_view_component_removed (E_CAL_DATA_MODEL_SUBSCRIBER (self), tad->client, tad->uid, NULL);

	g_object_unref (self);
}

static void
e_month_view_type_ahead_editing_stopped_cb (ECalComponentWidget *widget,
					    gpointer user_data)
{
	ECalComponent *comp = e_cal_component_widget_get_component (widget);
	EMonthViewTypeAhead *tad = comp ? g_object_get_data (G_OBJECT (comp), "e-month-view-type-ahead") : NULL;

	if (tad && !tad->committed)
		e_month_view_type_ahead_remove (tad);
}

static void
e_month_view_type_ahead_finish_saving (gpointer user_data)
{
	EMonthViewTypeAhead *tad = user_data;
	EMonthView *self = g_weak_ref_get (&tad->view);
	GtkWidget *toplevel;

	e_month_view_type_ahead_remove (tad);
	e_month_view_type_ahead_free (tad);

	if (!self)
		return;

	toplevel = gtk_widget_get_toplevel (GTK_WIDGET (self));

	if (GTK_IS_WINDOW (toplevel) && gtk_window_has_toplevel_focus (GTK_WINDOW (toplevel)) &&
	    !gtk_window_get_focus (GTK_WINDOW (toplevel)))
		gtk_widget_grab_focus (GTK_WIDGET (self));

	g_object_unref (self);
}

static void
e_month_view_type_ahead_default_component_cb (ECalModel *model,
					      ECalClient *client,
					      ICalComponent *default_component,
					      gpointer user_data)
{
	EMonthViewTypeAhead *tad = user_data;
	EMonthView *self = g_weak_ref_get (&tad->view);
	ECalComponent *comp;
	ECalComponentDateTime *dt;
	ICalTimezone *zone;
	ECalComponentWidget *widget;
	GdkEventKey *key_event;
	time_t start_tt = 0, end_tt = 0;
	gint ii;

	if (!self) {
		e_month_view_type_ahead_free (tad);
		return;
	}

	if (!tad->tried_fallback && e_client_is_readonly (E_CLIENT (client))) {
		tad->tried_fallback = TRUE;

		e_cal_ops_get_default_component (model, NULL, TRUE,
			e_month_view_type_ahead_default_component_cb, tad, NULL);
		g_object_unref (self);
		return;
	}

	if (!e_calendar_view_get_selected_time_range (E_CALENDAR_VIEW (self), &start_tt, &end_tt)) {
		g_object_unref (self);
		e_month_view_type_ahead_free (tad);
		return;
	}

	comp = e_cal_component_new_from_icalcomponent (i_cal_component_clone (default_component));
	if (!comp) {
		g_object_unref (self);
		e_month_view_type_ahead_free (tad);
		return;
	}

	zone = e_cal_model_get_timezone (model);

	e_cal_component_set_transparency (comp, E_CAL_COMPONENT_TRANSP_OPAQUE);

	dt = e_cal_component_datetime_new_take (i_cal_time_new_from_timet_with_zone (start_tt, TRUE, zone), NULL);
	e_cal_component_set_dtstart (comp, dt);
	e_cal_component_datetime_free (dt);

	dt = e_cal_component_datetime_new_take (i_cal_time_new_from_timet_with_zone (end_tt, TRUE, zone), NULL);
	e_cal_component_set_dtend (comp, dt);
	e_cal_component_datetime_free (dt);

	tad->client = g_object_ref (client);
	tad->uid = g_strdup (e_cal_component_get_uid (comp));

	g_object_set_data_full (G_OBJECT (comp), "e-month-view-type-ahead", tad, e_month_view_type_ahead_free);

	e_month_view_track_component (self, client, comp);

	widget = e_month_view_find_type_ahead_widget (self, client, tad->uid);

	if (!widget) {
		e_month_view_type_ahead_remove (tad);
		g_object_unref (comp);
		g_object_unref (self);
		return;
	}

	for (ii = 0; ii < 6; ii++) {
		e_month_view_week_row_pin_component (self->week_rows[ii], client, tad->uid);
	}

	g_signal_connect_object (widget, "editing-stopped",
		G_CALLBACK (e_month_view_type_ahead_editing_stopped_cb), self, 0);

	key_event = tad->key_event;
	tad->key_event = NULL;

	if (!e_cal_component_widget_begin_editing_with_key_event (widget, key_event))
		e_month_view_type_ahead_remove (tad);

	gdk_event_free ((GdkEvent *) key_event);
	g_object_unref (comp);
	g_object_unref (self);
}

static void
e_month_view_begin_type_ahead_new_event (EMonthView *self,
					 GdkEventKey *event)
{
	ECalModel *model = e_calendar_view_get_model (E_CALENDAR_VIEW (self));
	EMonthViewTypeAhead *tad;

	tad = g_new0 (EMonthViewTypeAhead, 1);
	g_weak_ref_init (&tad->view, self);
	tad->key_event = (GdkEventKey *) gdk_event_copy ((GdkEvent *) event);

	e_cal_ops_get_default_component (model, e_cal_model_get_default_source_uid (model), TRUE,
		e_month_view_type_ahead_default_component_cb, tad, NULL);
}

static gboolean
e_month_view_is_type_ahead_key (EMonthView *self,
				GdkEventKey *event)
{
	return e_calendar_view_get_allow_direct_summary_edit (E_CALENDAR_VIEW (self)) &&
		(event->state & (GDK_CONTROL_MASK | GDK_MOD1_MASK)) == 0 &&
		g_unichar_isprint (gdk_keyval_to_unicode (event->keyval)) &&
		self->has_selection &&
		g_hash_table_size (self->selected_events) == 0;
}

static void
e_month_view_row_summary_edited_cb (EMonthViewWeekRow *row,
				    ECalClient *client,
				    ECalComponent *comp,
				    const gchar *new_summary,
				    gpointer user_data)
{
	EMonthView *self = user_data;
	EMonthViewTypeAhead *tad = g_object_get_data (G_OBJECT (comp), "e-month-view-type-ahead");

	if (tad) {
		ECalModel *model = e_calendar_view_get_model (E_CALENDAR_VIEW (self));
		ICalComponent *icomp = e_cal_component_get_icalcomponent (comp);
		ECalComponentWidget *widget;

		tad->committed = TRUE;

		i_cal_component_take_property (icomp, i_cal_property_new_summary (new_summary));

		widget = e_month_view_find_type_ahead_widget (self, client, tad->uid);
		if (widget)
			e_cal_component_widget_set_saving (widget, TRUE);

		e_cal_ops_create_component (model, client, icomp, NULL, g_object_steal_data (G_OBJECT (comp), "e-month-view-type-ahead"), e_month_view_type_ahead_finish_saving);

		return;
	}

	e_calendar_view_commit_summary_edit (E_CALENDAR_VIEW (self), client, comp, new_summary);
}

static gboolean
e_month_view_row_button_press_cb (GtkWidget *widget,
				  GdkEventButton *event,
				  gpointer user_data)
{
	EMonthView *self = user_data;
	ECalComponentWidget *comp_widget;
	gint row_index, day_in_row, abs_day;

	if (event->button != GDK_BUTTON_PRIMARY && event->button != GDK_BUTTON_SECONDARY)
		return GDK_EVENT_PROPAGATE;

	row_index = e_month_view_find_row_index (self, widget);
	if (row_index < 0)
		return GDK_EVENT_PROPAGATE;

	day_in_row = e_month_view_week_row_day_index_at_point (self->week_rows[row_index], (gint) event->x, (gint) event->y);
	if (day_in_row < 0)
		return GDK_EVENT_PROPAGATE;

	abs_day = row_index * 7 + day_in_row;

	comp_widget = e_month_view_week_row_find_component_widget_at (self->week_rows[row_index],
		(gint) event->x, (gint) event->y, NULL);

	if (comp_widget && e_cal_component_widget_is_editing (comp_widget))
		return GDK_EVENT_PROPAGATE;

	e_calendar_view_cancel_pending_editing (E_CALENDAR_VIEW (self));

	if (event->type == GDK_BUTTON_PRESS && gdk_event_triggers_context_menu ((GdkEvent *) event)) {
		gtk_widget_grab_focus (widget);

		if (comp_widget) {
			e_month_view_right_click_select_event (self,
				e_cal_component_widget_get_client (comp_widget),
				e_cal_component_widget_get_component (comp_widget));
		} else {
			gboolean inside_selection = self->has_selection &&
				abs_day >= MIN (self->anchor_day_abs, self->cursor_day_abs) &&
				abs_day <= MAX (self->anchor_day_abs, self->cursor_day_abs);

			e_month_view_clear_event_selection (self);

			if (!inside_selection)
				e_month_view_set_selected_day_range (self, abs_day, abs_day);
		}

		e_calendar_view_popup_event (E_CALENDAR_VIEW (self), (GdkEvent *) event);

		return GDK_EVENT_STOP;
	}

	if (event->button != GDK_BUTTON_PRIMARY)
		return GDK_EVENT_PROPAGATE;

	if (comp_widget) {
		ECalClient *client = e_cal_component_widget_get_client (comp_widget);
		ECalComponent *comp = e_cal_component_widget_get_component (comp_widget);

		if (event->type == GDK_2BUTTON_PRESS) {
			e_calendar_view_edit_appointment (E_CALENDAR_VIEW (self), client,
				e_cal_component_get_icalcomponent (comp), EDIT_EVENT_AUTODETECT);
		} else {
			gboolean edit_candidate = e_calendar_view_is_edit_candidate (E_CALENDAR_VIEW (self), comp_widget, event);

			e_month_view_arm_event_dnd (self, comp_widget, client, comp, abs_day, event);
			self->dnd_edit_candidate = edit_candidate;
			e_month_view_click_select_event (self, client, comp, event->state);
			gtk_widget_grab_focus (GTK_WIDGET (comp_widget));
		}

		return GDK_EVENT_STOP;
	}

	gtk_widget_grab_focus (widget);
	e_month_view_clear_event_selection (self);

	if (event->type == GDK_2BUTTON_PRESS) {
		self->dragging = FALSE;

		if (!e_month_view_day_in_selection (self, abs_day))
			e_month_view_set_selected_day_range (self, abs_day, abs_day);

		e_calendar_view_new_appointment (E_CALENDAR_VIEW (self),
			self->anchor_day_abs != self->cursor_day_abs ? E_NEW_APPOINTMENT_FLAG_ALL_DAY : E_NEW_APPOINTMENT_FLAG_NONE);
		return GDK_EVENT_STOP;
	}

	if (!(event->state & GDK_SHIFT_MASK) && e_month_view_day_in_selection (self, abs_day))
		return GDK_EVENT_STOP;

	if (!((event->state & GDK_SHIFT_MASK) != 0 && self->has_selection))
		self->anchor_day_abs = abs_day;

	self->cursor_day_abs = abs_day;
	self->dragging = TRUE;

	e_month_view_set_selected_day_range (self, self->anchor_day_abs, self->cursor_day_abs);

	return GDK_EVENT_STOP;
}

static gboolean
e_month_view_row_motion_notify_cb (GtkWidget *widget,
				   GdkEventMotion *event,
				   gpointer user_data)
{
	EMonthView *self = user_data;
	gint row_index, day_in_row, abs_day, ii, last_row = -1, target_row = -1, target_x = 0, target_y = 0, row_x, row_y;
	GtkWidget *row_widget;

	if (!self->dnd_started && self->dnd_events && self->dnd_widget &&
	    gtk_drag_check_threshold (widget, self->dnd_press_x, self->dnd_press_y, (gint) event->x, (gint) event->y)) {
		if (e_calendar_view_get_allow_event_dnd (E_CALENDAR_VIEW (self)) &&
		    !e_cal_component_widget_get_saving (self->dnd_widget))
			e_month_view_begin_event_dnd (self, widget, event);
		else
			e_month_view_disarm_event_dnd (self);

		return GDK_EVENT_STOP;
	}

	if (!self->dragging)
		return GDK_EVENT_PROPAGATE;

	row_index = e_month_view_find_row_index (self, widget);
	if (row_index < 0)
		return GDK_EVENT_PROPAGATE;

	for (ii = 0; ii < 6; ii++) {
		row_widget = GTK_WIDGET (self->week_rows[ii]);
		row_x = 0;
		row_y = 0;

		if (!gtk_widget_get_visible (row_widget) ||
		    !gtk_widget_translate_coordinates (widget, row_widget, (gint) event->x, (gint) event->y, &row_x, &row_y))
			continue;

		last_row = ii;

		if (row_y < gtk_widget_get_allocated_height (row_widget)) {
			target_row = ii;
			target_x = row_x;
			target_y = MAX (row_y, 0);
			break;
		}
	}

	if (target_row < 0 && last_row >= 0) {
		target_row = last_row;
		gtk_widget_translate_coordinates (widget, GTK_WIDGET (self->week_rows[target_row]),
			(gint) event->x, (gint) event->y, &target_x, &target_y);
		target_y = gtk_widget_get_allocated_height (GTK_WIDGET (self->week_rows[target_row])) - 1;
	}

	if (target_row < 0)
		return GDK_EVENT_STOP;

	day_in_row = e_month_view_week_row_day_index_at_point (self->week_rows[target_row], target_x, target_y);
	if (day_in_row < 0)
		return GDK_EVENT_STOP;

	row_index = target_row;
	abs_day = row_index * 7 + day_in_row;
	if (abs_day == self->cursor_day_abs)
		return GDK_EVENT_STOP;

	self->cursor_day_abs = abs_day;

	e_month_view_set_selected_day_range (self, self->anchor_day_abs, self->cursor_day_abs);

	return GDK_EVENT_STOP;
}

static gboolean
e_month_view_row_button_release_cb (GtkWidget *widget,
				    GdkEventButton *event,
				    gpointer user_data)
{
	EMonthView *self = user_data;

	if (!self->dnd_started && self->dnd_edit_candidate && self->dnd_widget &&
	    event->button == GDK_BUTTON_PRIMARY)
		e_calendar_view_arm_begin_editing (E_CALENDAR_VIEW (self), self->dnd_widget);

	e_month_view_disarm_event_dnd (self);

	if (event->button != GDK_BUTTON_PRIMARY || !self->dragging)
		return GDK_EVENT_PROPAGATE;

	self->dragging = FALSE;

	return GDK_EVENT_STOP;
}

static gboolean
e_month_view_row_key_press_cb (GtkWidget *widget,
			       GdkEventKey *event,
			       gpointer user_data)
{
	EMonthView *self = user_data;
	gint row_index, day_in_row, abs_day, target_abs, pair_first;
	gboolean extend;
	GtkAdjustment *adjustment;

	row_index = e_month_view_find_row_index (self, widget);
	if (row_index < 0)
		return GDK_EVENT_PROPAGATE;

	pair_first = e_month_view_week_row_get_compressed_pair_first (self->week_rows[row_index]);

	if (self->has_selection && self->cursor_day_abs / 7 == row_index)
		day_in_row = self->cursor_day_abs % 7;
	else
		day_in_row = 0;

	abs_day = row_index * 7 + day_in_row;

	if (event->keyval == GDK_KEY_Return || event->keyval == GDK_KEY_KP_Enter) {
		if (g_hash_table_size (self->selected_events) > 0) {
			GHashTableIter iter;
			gpointer key;

			g_hash_table_iter_init (&iter, self->selected_events);
			if (g_hash_table_iter_next (&iter, &key, NULL)) {
				ECalendarViewSelectionData *sel_data = key;

				e_calendar_view_edit_appointment (E_CALENDAR_VIEW (self),
					sel_data->client, sel_data->icalcomp, EDIT_EVENT_AUTODETECT);
			}
		} else {
			e_month_view_set_selected_day_range (self, abs_day, abs_day);
			e_calendar_view_new_appointment (E_CALENDAR_VIEW (self), E_NEW_APPOINTMENT_FLAG_NONE);
		}

		return GDK_EVENT_STOP;
	}

	if (event->keyval == GDK_KEY_Page_Up || event->keyval == GDK_KEY_KP_Page_Up ||
	    event->keyval == GDK_KEY_Page_Down || event->keyval == GDK_KEY_KP_Page_Down) {
		ICalTimezone *zone = e_calendar_view_get_timezone (E_CALENDAR_VIEW (self));
		gint sign = (event->keyval == GDK_KEY_Page_Up || event->keyval == GDK_KEY_KP_Page_Up) ? -1 : 1;
		time_t near_time = time_add_day_with_zone (self->grid_start, 14, zone);

		e_month_view_set_visible_start (self,
			e_month_view_shift_months (near_time, sign, zone));

		return GDK_EVENT_STOP;
	}

	switch (event->keyval) {
	case GDK_KEY_Up:
	case GDK_KEY_KP_Up:
		if (pair_first >= 0 && day_in_row == pair_first + 1)
			target_abs = abs_day - 1;
		else if (pair_first >= 0 && day_in_row == pair_first)
			target_abs = abs_day - 6;
		else
			target_abs = abs_day - 7;
		break;
	case GDK_KEY_Down:
	case GDK_KEY_KP_Down:
		if (pair_first >= 0 && day_in_row == pair_first)
			target_abs = abs_day + 1;
		else if (pair_first >= 0 && day_in_row == pair_first + 1)
			target_abs = abs_day + 6;
		else
			target_abs = abs_day + 7;
		break;
	case GDK_KEY_Left:
	case GDK_KEY_KP_Left:
		if (pair_first >= 0 && day_in_row == pair_first + 1)
			target_abs = abs_day - 2;
		else
			target_abs = abs_day - 1;
		break;
	case GDK_KEY_Right:
	case GDK_KEY_KP_Right:
		if (pair_first >= 0 && day_in_row == pair_first)
			target_abs = abs_day + 2;
		else
			target_abs = abs_day + 1;
		break;
	default:
		if (!e_month_view_is_type_ahead_key (self, event))
			return GDK_EVENT_PROPAGATE;

		e_month_view_begin_type_ahead_new_event (self, event);

		return GDK_EVENT_STOP;
	}

	extend = (event->state & GDK_SHIFT_MASK) != 0;

	if ((event->keyval == GDK_KEY_Up || event->keyval == GDK_KEY_KP_Up) && target_abs < 0) {
		adjustment = gtk_range_get_adjustment (GTK_RANGE (self->vscrollbar));
		target_abs = abs_day;

		if (extend && self->has_selection)
			self->anchor_day_abs = MIN (self->anchor_day_abs + 7, self->weeks_shown * 7 - 1);

		gtk_adjustment_set_value (adjustment, gtk_adjustment_get_value (adjustment) - 1.0);
	} else if ((event->keyval == GDK_KEY_Down || event->keyval == GDK_KEY_KP_Down) && target_abs > self->weeks_shown * 7 - 1) {
		adjustment = gtk_range_get_adjustment (GTK_RANGE (self->vscrollbar));
		target_abs = abs_day;

		if (extend && self->has_selection)
			self->anchor_day_abs = MAX (self->anchor_day_abs - 7, 0);

		gtk_adjustment_set_value (adjustment, gtk_adjustment_get_value (adjustment) + 1.0);
	} else if (target_abs < 0 || target_abs > self->weeks_shown * 7 - 1) {
		return GDK_EVENT_STOP;
	}

	if (!extend || !self->has_selection)
		self->anchor_day_abs = target_abs;

	self->cursor_day_abs = target_abs;

	e_month_view_set_selected_day_range (self, self->anchor_day_abs, self->cursor_day_abs);

	gtk_widget_grab_focus (GTK_WIDGET (self->week_rows[target_abs / 7]));

	return GDK_EVENT_STOP;
}

static gboolean
e_month_view_row_scroll_cb (GtkWidget *widget,
			    GdkEventScroll *event,
			    gpointer user_data)
{
	EMonthView *self = user_data;
	GtkAdjustment *adjustment;
	gdouble delta_y = 0.0;
	gint steps;

	if (event->state & (GDK_CONTROL_MASK | GDK_SHIFT_MASK))
		return GDK_EVENT_PROPAGATE;

	switch (event->direction) {
	case GDK_SCROLL_UP:
		delta_y = -1.0;
		break;
	case GDK_SCROLL_DOWN:
		delta_y = 1.0;
		break;
	case GDK_SCROLL_SMOOTH:
		delta_y = event->delta_y;
		break;
	default:
		return GDK_EVENT_PROPAGATE;
	}

	self->scroll_accumulator += delta_y;

	steps = (gint) self->scroll_accumulator;
	if (steps == 0)
		return GDK_EVENT_STOP;

	self->scroll_accumulator -= steps;

	adjustment = gtk_range_get_adjustment (GTK_RANGE (self->vscrollbar));
	gtk_adjustment_set_value (adjustment,
		gtk_adjustment_get_value (adjustment) +
		steps * gtk_adjustment_get_page_increment (adjustment));

	return GDK_EVENT_STOP;
}

static gboolean
e_month_view_row_popup_menu_cb (GtkWidget *widget,
				gpointer user_data)
{
	EMonthView *self = user_data;

	e_calendar_view_popup_event (E_CALENDAR_VIEW (self), NULL);

	return TRUE;
}

static gboolean
e_month_view_compute_is_editing (EMonthView *self)
{
	gint ii;

	for (ii = 0; ii < 6; ii++) {
		if (self->week_rows[ii] && e_month_view_week_row_is_editing (self->week_rows[ii]))
			return TRUE;
	}

	return FALSE;
}

static void
e_month_view_apply_grid (EMonthView *self)
{
	ECalModel *model;
	ECalDataModel *data_model;
	ICalTimezone *zone;
	time_t range_start, range_end, lookahead_start, lookahead_end;
	gint ii, visible_days, threshold_days;

	model = e_calendar_view_get_model (E_CALENDAR_VIEW (self));
	data_model = e_cal_model_get_data_model (model);
	zone = e_calendar_view_get_timezone (E_CALENDAR_VIEW (self));

	for (ii = 0; ii < 6; ii++) {
		time_t week_start = time_add_day_with_zone (self->grid_start, ii * 7, zone);
		GtkWidget *row_widget = GTK_WIDGET (self->week_rows[ii]);
		gboolean want_attached = ii < self->weeks_shown;
		gboolean is_attached = gtk_widget_get_parent (row_widget) != NULL;

		e_month_view_week_row_set_days (self->week_rows[ii], week_start, zone, self->compress_weekend, model);

		if (want_attached && !is_attached)
			gtk_grid_attach (GTK_GRID (self->weeks_grid), row_widget, 0, ii, 1, 1);
		else if (!want_attached && is_attached)
			gtk_container_remove (GTK_CONTAINER (self->weeks_grid), row_widget);
	}

	e_month_view_update_banner (self);
	e_month_view_reroute_all_known (self);
	e_month_view_update_colors (self);

	visible_days = self->weeks_shown * 7;
	threshold_days = visible_days / 2;

	range_start = time_add_day_with_zone (self->grid_start, -visible_days, zone);
	range_end = time_add_day_with_zone (self->grid_start, visible_days * 2, zone);
	lookahead_start = time_add_day_with_zone (self->grid_start, -threshold_days, zone);
	lookahead_end = time_add_day_with_zone (self->grid_start, visible_days + threshold_days, zone);

	if (range_start != range_end &&
	    (!self->subscribed ||
	     lookahead_start < self->subscribed_range_start ||
	     lookahead_end > self->subscribed_range_end)) {
		e_cal_data_model_subscribe (data_model, E_CAL_DATA_MODEL_SUBSCRIBER (self), range_start, range_end);
		self->subscribed = TRUE;
		self->subscribed_range_start = range_start;
		self->subscribed_range_end = range_end;
	}

	e_calendar_view_visible_time_range_changed (E_CALENDAR_VIEW (self));
}

static void
e_month_view_slide_finish (EMonthView *self,
			   time_t old_grid_start)
{
	gdouble days;
	gint weeks;

	days = difftime (self->grid_start, old_grid_start) / (24.0 * 60.0 * 60.0);
	weeks = (gint) (fabs (days) / 7.0 + 0.5);

	if (weeks == 0) {
		e_cal_view_slider_run (E_CAL_VIEW_SLIDER (self->weeks_slider), 0, 0.0);
		return;
	}

	e_cal_view_slider_run (E_CAL_VIEW_SLIDER (self->weeks_slider), days > 0.0 ? 1 : -1,
		(gdouble) MIN (weeks, self->weeks_shown) / (gdouble) self->weeks_shown);
}

static gint
e_month_view_compute_page_increment (EMonthView *self)
{
	return calendar_config_get_month_scroll_by_week () ? 1 : self->weeks_shown;
}

static void
e_month_view_month_scroll_by_week_changed_cb (GSettings *settings,
					      const gchar *key,
					      gpointer user_data)
{
	EMonthView *self = user_data;
	GtkAdjustment *adjustment;

	adjustment = gtk_range_get_adjustment (GTK_RANGE (self->vscrollbar));
	gtk_adjustment_set_page_increment (adjustment, e_month_view_compute_page_increment (self));
}

static void
e_month_view_scrollbar_value_changed_cb (GtkAdjustment *adjustment,
					 gpointer user_data)
{
	EMonthView *self = user_data;
	ICalTimezone *zone = e_calendar_view_get_timezone (E_CALENDAR_VIEW (self));
	gint weeks_offset = (gint) gtk_adjustment_get_value (adjustment);
	time_t old_grid_start;

	if (!self->week_rows[0])
		return;

	e_month_view_prepare_slide (self);

	old_grid_start = self->grid_start;
	self->grid_start = time_add_day_with_zone (self->base_grid_start, weeks_offset * 7, zone);

	e_month_view_apply_grid (self);
	e_month_view_slide_finish (self, old_grid_start);

	if (gtk_grab_get_current () != self->vscrollbar)
		e_month_view_scrollbar_recenter (self);
}

static void
e_month_view_scrollbar_recenter (EMonthView *self)
{
	GtkAdjustment *adjustment;

	if (!self->week_rows[0] ||
	    !e_calendar_view_scrollbar_needs_recenter (GTK_SCROLLBAR (self->vscrollbar)))
		return;

	adjustment = gtk_range_get_adjustment (GTK_RANGE (self->vscrollbar));
	self->base_grid_start = self->grid_start;

	g_signal_handlers_block_by_func (adjustment, e_month_view_scrollbar_value_changed_cb, self);
	gtk_adjustment_set_value (adjustment, 0);
	g_signal_handlers_unblock_by_func (adjustment, e_month_view_scrollbar_value_changed_cb, self);
}

static gboolean
e_month_view_scrollbar_button_release_cb (GtkWidget *widget,
					  GdkEventButton *event,
					  gpointer user_data)
{
	EMonthView *self = user_data;

	e_month_view_scrollbar_recenter (self);

	return GDK_EVENT_PROPAGATE;
}

static void
e_month_view_invalidate_known_items (EMonthView *self)
{
	GHashTableIter iter;
	gpointer value;

	g_hash_table_iter_init (&iter, self->known_components);

	while (g_hash_table_iter_next (&iter, NULL, &value)) {
		KnownComponent *known = value;

		if (known->item) {
			e_cal_component_bag_item_free (known->item);
			known->item = NULL;
		}
	}
}

static void
e_month_view_rebuild (EMonthView *self)
{
	ECalModel *model;
	ESourceRegistry *registry;
	ICalTimezone *zone;
	GtkAdjustment *adjustment;
	time_t old_grid_start;
	gint ii;

	model = e_calendar_view_get_model (E_CALENDAR_VIEW (self));
	registry = e_cal_model_get_registry (model);
	zone = e_calendar_view_get_timezone (E_CALENDAR_VIEW (self));

	if (!self->week_rows[0]) {
		for (ii = 0; ii < 6; ii++) {
			EMonthViewWeekRow *row;

			row = e_month_view_week_row_new (registry);
			e_binding_bind_property (self, "show-event-end-times", row, "show-end-time", G_BINDING_SYNC_CREATE);
			e_binding_bind_property (self, "show-week-numbers", row, "show-week-numbers", G_BINDING_SYNC_CREATE);
			e_binding_bind_property (self, "allow-direct-summary-edit", row, "editable", G_BINDING_SYNC_CREATE);
			e_binding_bind_property (self, "show-icons", row, "show-icons", G_BINDING_SYNC_CREATE);
			e_binding_bind_property (self, "with-transparency", row, "with-transparency", G_BINDING_SYNC_CREATE);
			g_signal_connect (row, "summary-edited", G_CALLBACK (e_month_view_row_summary_edited_cb), self);
			self->week_rows[ii] = row;
			g_object_ref_sink (row);

			g_object_set (row,
				"visible", TRUE,
				"halign", GTK_ALIGN_FILL,
				"hexpand", TRUE,
				"valign", GTK_ALIGN_FILL,
				"vexpand", TRUE,
				NULL);

			g_signal_connect (row, "button-press-event", G_CALLBACK (e_month_view_row_button_press_cb), self);
			g_signal_connect (row, "motion-notify-event", G_CALLBACK (e_month_view_row_motion_notify_cb), self);
			g_signal_connect (row, "button-release-event", G_CALLBACK (e_month_view_row_button_release_cb), self);
			g_signal_connect (row, "key-press-event", G_CALLBACK (e_month_view_row_key_press_cb), self);
			g_signal_connect (row, "drag-end", G_CALLBACK (e_month_view_row_drag_end_cb), self);
			g_signal_connect (row, "drag-data-get", G_CALLBACK (e_month_view_row_drag_data_get_cb), self);
			g_signal_connect (row, "scroll-event", G_CALLBACK (e_month_view_row_scroll_cb), self);
			g_signal_connect (row, "popup-menu", G_CALLBACK (e_month_view_row_popup_menu_cb), self);
			g_signal_connect (row, "switch-to-day-view", G_CALLBACK (e_month_view_row_switch_to_day_view_cb), self);
			g_signal_connect (row, "overflow-selection-changed", G_CALLBACK (e_month_view_row_overflow_selection_changed_cb), self);
			g_signal_connect (row, "overflow-popover-closed", G_CALLBACK (e_month_view_row_overflow_popover_closed_cb), self);
			g_signal_connect (row, "item-focused", G_CALLBACK (e_month_view_row_item_focused_cb), self);
		}
	}

	if (self->requested_start_is_exact_grid_start)
		self->base_grid_start = time_day_begin_with_zone (self->requested_start_time, zone);
	else
		self->base_grid_start = e_month_view_calc_grid_start (self, self->requested_start_time, zone);

	e_month_view_invalidate_known_items (self);

	e_month_view_prepare_slide (self);

	old_grid_start = self->grid_start;
	self->grid_start = self->base_grid_start;

	adjustment = gtk_range_get_adjustment (GTK_RANGE (self->vscrollbar));
	g_signal_handlers_block_by_func (adjustment, e_month_view_scrollbar_value_changed_cb, self);
	gtk_adjustment_set_value (adjustment, 0);
	g_signal_handlers_unblock_by_func (adjustment, e_month_view_scrollbar_value_changed_cb, self);

	e_month_view_apply_grid (self);
	e_month_view_slide_finish (self, old_grid_start);
}

static void
e_month_view_component_added (ECalDataModelSubscriber *subscriber,
			      ECalClient *client,
			      ECalComponent *comp)
{
	e_month_view_track_component (E_MONTH_VIEW (subscriber), client, comp);
}

static void
e_month_view_component_modified (ECalDataModelSubscriber *subscriber,
				 ECalClient *client,
				 ECalComponent *comp)
{
	e_month_view_track_component (E_MONTH_VIEW (subscriber), client, comp);
}

static void
e_month_view_component_removed (ECalDataModelSubscriber *subscriber,
				ECalClient *client,
				const gchar *uid,
				const gchar *rid)
{
	EMonthView *self = E_MONTH_VIEW (subscriber);
	ECalendarViewSelectionData sel_tmp = { NULL, NULL, NULL, NULL };
	gboolean sel_changed;
	gchar *key;
	gint ii;

	key = e_month_view_build_key (client, uid, rid);
	g_hash_table_remove (self->known_components, key);
	g_free (key);

	sel_tmp.client = client;
	sel_tmp.uid = (gchar *) uid;
	sel_tmp.rid = (gchar *) rid;

	if (self->popover_selected_events && g_hash_table_remove (self->popover_selected_events, &sel_tmp))
		g_signal_emit_by_name (self, "selection-changed");

	sel_changed = g_hash_table_remove (self->selected_events, &sel_tmp);

	for (ii = 0; ii < 6; ii++)
		e_month_view_week_row_remove_component (self->week_rows[ii], client, uid, rid);

	e_month_view_finish_event_selection_change (self, sel_changed);
}

static void
e_month_view_freeze (ECalDataModelSubscriber *subscriber)
{
}

static void
e_month_view_thaw (ECalDataModelSubscriber *subscriber)
{
}

static void
e_month_view_subscriber_init (ECalDataModelSubscriberInterface *iface)
{
	iface->component_added = e_month_view_component_added;
	iface->component_modified = e_month_view_component_modified;
	iface->component_removed = e_month_view_component_removed;
	iface->freeze = e_month_view_freeze;
	iface->thaw = e_month_view_thaw;
}

static gboolean
month_view_get_visible_time_range (ECalendarView *cal_view,
				   time_t *start_time,
				   time_t *end_time)
{
	EMonthView *self = E_MONTH_VIEW (cal_view);

	if (start_time)
		*start_time = self->grid_start;
	if (end_time)
		*end_time = time_add_day_with_zone (self->grid_start, self->weeks_shown * 7, e_calendar_view_get_timezone (cal_view));

	return TRUE;
}

static void
month_view_precalc_visible_time_range (ECalendarView *cal_view,
				       time_t in_start_time,
				       time_t in_end_time,
				       time_t *out_start_time,
				       time_t *out_end_time)
{
	EMonthView *self = E_MONTH_VIEW (cal_view);
	ICalTimezone *zone = e_calendar_view_get_timezone (cal_view);
	GDateWeekday week_start_day;
	ICalTime *tt;
	time_t grid_start;
	gint shift;

	week_start_day = e_cal_model_get_week_start_day (e_calendar_view_get_model (cal_view));
	tt = i_cal_time_new_from_timet_with_zone (in_start_time, FALSE, zone);
	shift = (gint) e_month_view_ical_day_of_week_to_gdate_weekday (i_cal_time_day_of_week (tt)) - (gint) week_start_day;
	g_clear_object (&tt);

	if (shift < 0)
		shift += 7;

	grid_start = time_add_day_with_zone (time_day_begin_with_zone (in_start_time, zone), -shift, zone);

	if (out_start_time)
		*out_start_time = grid_start;

	if (out_end_time)
		*out_end_time = time_add_day_with_zone (grid_start, self->weeks_shown * 7, zone);
}

static void
month_view_update_query (ECalendarView *cal_view)
{
	e_month_view_rebuild (E_MONTH_VIEW (cal_view));
}

static gchar *
month_view_get_description_text (ECalendarView *cal_view)
{
	EMonthView *self = E_MONTH_VIEW (cal_view);
	ICalTimezone *zone = e_calendar_view_get_timezone (cal_view);
	ICalTime *tt;
	struct tm tm;
	gchar buffer[128];

	tt = i_cal_time_new_from_timet_with_zone (time_add_day_with_zone (self->grid_start, 10, zone), FALSE, zone);
	tm = e_cal_util_icaltime_to_tm (tt);
	g_clear_object (&tt);

	e_utf8_strftime (buffer, sizeof (buffer), _("%B %Y"), &tm);

	return g_strdup (buffer);
}

static void
month_view_set_selected_time_range (ECalendarView *cal_view,
				    time_t start_time,
				    time_t end_time)
{
	EMonthView *self = E_MONTH_VIEW (cal_view);
	ICalTimezone *zone = e_calendar_view_get_timezone (cal_view);
	gint start_abs = 0, end_abs = 0, ii;

	if (end_time <= start_time)
		end_time = start_time + 1;

	for (ii = 0; ii < self->weeks_shown * 7; ii++) {
		time_t day_start = time_add_day_with_zone (self->grid_start, ii, zone);

		if (start_time >= day_start)
			start_abs = ii;

		if (end_time - 1 >= day_start)
			end_abs = ii;
	}

	e_month_view_set_selected_day_range (self, start_abs, end_abs);
}

static gboolean
month_view_get_selected_time_range (ECalendarView *cal_view,
				    time_t *start_time,
				    time_t *end_time)
{
	EMonthView *self = E_MONTH_VIEW (cal_view);
	ICalTimezone *zone = e_calendar_view_get_timezone (cal_view);

	if (g_hash_table_size (self->selected_events) > 0) {
		GHashTableIter iter;
		gpointer key;
		time_t oldest_start = 0, newest_end = 0;
		gboolean have_start = FALSE, have_end = FALSE;
		time_t range_start, range_end;

		range_start = self->grid_start;
		range_end = time_add_day_with_zone (self->grid_start, self->weeks_shown * 7, zone);

		g_hash_table_iter_init (&iter, self->selected_events);

		while (g_hash_table_iter_next (&iter, &key, NULL)) {
			ECalendarViewSelectionData *sel_data = key;
			ECalComponent *comp;
			ECalComponentDateTime *dt;
			ICalTimezone *dt_zone;

			comp = e_cal_component_new ();
			e_cal_component_set_icalcomponent (comp, i_cal_component_clone (sel_data->icalcomp));

			dt = e_cal_component_get_dtstart (comp);
			if (dt) {
				time_t event_start;

				dt_zone = e_cal_component_datetime_get_tzid (dt) ?
					i_cal_component_get_timezone (e_cal_component_get_icalcomponent (comp),
						e_cal_component_datetime_get_tzid (dt)) : NULL;
				event_start = i_cal_time_as_timet_with_zone (e_cal_component_datetime_get_value (dt), dt_zone);

				if (!have_start || event_start < oldest_start)
					oldest_start = event_start;

				have_start = TRUE;

				e_cal_component_datetime_free (dt);
			}

			dt = e_cal_component_get_dtend (comp);
			if (dt) {
				time_t event_end;

				dt_zone = e_cal_component_datetime_get_tzid (dt) ?
					i_cal_component_get_timezone (e_cal_component_get_icalcomponent (comp),
						e_cal_component_datetime_get_tzid (dt)) : NULL;
				event_end = i_cal_time_as_timet_with_zone (e_cal_component_datetime_get_value (dt), dt_zone);

				if (!have_end || event_end > newest_end)
					newest_end = event_end;

				have_end = TRUE;

				e_cal_component_datetime_free (dt);
			}

			g_object_unref (comp);
		}

		if (start_time)
			*start_time = have_start ? CLAMP (oldest_start, range_start, range_end) : range_start;
		if (end_time)
			*end_time = have_end ? CLAMP (newest_end, range_start, range_end) : range_end;

		return TRUE;
	}

	if (!self->has_selection)
		return FALSE;

	if (start_time)
		*start_time = time_add_day_with_zone (self->grid_start, MIN (self->anchor_day_abs, self->cursor_day_abs), zone);
	if (end_time)
		*end_time = time_add_day_with_zone (self->grid_start, MAX (self->anchor_day_abs, self->cursor_day_abs) + 1, zone);

	return TRUE;
}

static GSList *
month_view_get_selected_events (ECalendarView *cal_view)
{
	EMonthView *self = E_MONTH_VIEW (cal_view);
	GHashTable *source;
	GHashTableIter iter;
	gpointer key;
	GSList *selection = NULL;

	source = self->popover_selected_events ? self->popover_selected_events : self->selected_events;

	g_hash_table_iter_init (&iter, source);

	while (g_hash_table_iter_next (&iter, &key, NULL)) {
		ECalendarViewSelectionData *sel_data = key;

		selection = g_slist_prepend (selection,
			e_calendar_view_selection_data_new_full (
				sel_data->client, sel_data->icalcomp, sel_data->uid, sel_data->rid));
	}

	return selection;
}

static void
month_view_paste_text (ECalendarView *cal_view)
{
}

static void
month_view_select_all (ECalendarView *cal_view)
{
}

static void
e_month_view_model_notify_cb (GObject *model,
			      GParamSpec *pspec,
			      gpointer user_data)
{
	EMonthView *self = user_data;

	if (g_str_has_prefix (g_param_spec_get_name (pspec), "work-day"))
		e_month_view_rebuild (self);
}

static void
e_month_view_model_timezone_changed_cb (GObject *model,
					GParamSpec *pspec,
					gpointer user_data)
{
	EMonthView *self = E_MONTH_VIEW (user_data);

	e_month_view_set_visible_start (self, self->requested_start_time);
}

static void
e_month_view_today_background_color_changed_cb (GObject *object,
						 GParamSpec *pspec,
						 gpointer user_data)
{
	e_month_view_update_colors (E_MONTH_VIEW (object));
}

static void
e_month_view_get_property (GObject *object,
			   guint prop_id,
			   GValue *value,
			   GParamSpec *pspec)
{
	EMonthView *self = E_MONTH_VIEW (object);

	switch (prop_id) {
		case PROP_COMPRESS_WEEKEND:
			g_value_set_boolean (value, self->compress_weekend);
			break;
		case PROP_SHOW_EVENT_END_TIMES:
			g_value_set_boolean (value, self->show_event_end_times);
			break;
		case PROP_SHOW_WEEK_NUMBERS:
			g_value_set_boolean (value, self->show_week_numbers);
			break;
		case PROP_IS_EDITING:
			g_value_set_boolean (value, e_month_view_compute_is_editing (self));
			break;
		default:
			G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
			break;
	}
}

static void
e_month_view_set_property (GObject *object,
			   guint prop_id,
			   const GValue *value,
			   GParamSpec *pspec)
{
	EMonthView *self = E_MONTH_VIEW (object);

	switch (prop_id) {
		case PROP_COMPRESS_WEEKEND:
			if (self->compress_weekend != g_value_get_boolean (value)) {
				self->compress_weekend = g_value_get_boolean (value);

				if (self->week_rows[0])
					e_month_view_rebuild (self);
			}
			break;
		case PROP_SHOW_EVENT_END_TIMES:
			if (!self->show_event_end_times != !g_value_get_boolean (value)) {
				self->show_event_end_times = g_value_get_boolean (value);
				g_object_notify_by_pspec (object, properties[PROP_SHOW_EVENT_END_TIMES]);
			}
			break;
		case PROP_SHOW_WEEK_NUMBERS:
			if (!self->show_week_numbers != !g_value_get_boolean (value)) {
				self->show_week_numbers = g_value_get_boolean (value);
				self->month_header_last_width = -1;
				gtk_widget_queue_resize (GTK_WIDGET (self));
				g_object_notify_by_pspec (object, properties[PROP_SHOW_WEEK_NUMBERS]);
			}
			break;
		default:
			G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
			break;
	}
}

static void
e_month_view_constructed (GObject *object)
{
	EMonthView *self = E_MONTH_VIEW (object);
	ECalModel *model;

	G_OBJECT_CLASS (e_month_view_parent_class)->constructed (object);

	model = e_calendar_view_get_model (E_CALENDAR_VIEW (self));

	g_signal_connect_object (model, "notify",
		G_CALLBACK (e_month_view_model_notify_cb), self, 0);
	g_signal_connect_object (model, "notify::timezone",
		G_CALLBACK (e_month_view_model_timezone_changed_cb), self, 0);
	g_signal_connect_object (self, "notify::today-background-color",
		G_CALLBACK (e_month_view_today_background_color_changed_cb), NULL, 0);

	e_month_view_set_visible_start (self, time (NULL));
}

static void
e_month_view_dispose (GObject *object)
{
	EMonthView *self = E_MONTH_VIEW (object);
	gint ii;

	calendar_config_remove_notification (e_month_view_month_scroll_by_week_changed_cb, self);

	for (ii = 0; ii < 6; ii++) {
		if (self->week_rows[ii]) {
			GtkWidget *row_widget = GTK_WIDGET (self->week_rows[ii]);
			GtkWidget *parent = gtk_widget_get_parent (row_widget);

			if (parent)
				gtk_container_remove (GTK_CONTAINER (parent), row_widget);

			g_clear_object (&self->week_rows[ii]);
		}
	}

	if (self->dnd_widget) {
		g_object_remove_weak_pointer (G_OBJECT (self->dnd_widget), (gpointer *) &self->dnd_widget);
		self->dnd_widget = NULL;
	}

	g_clear_pointer (&self->dnd_events, g_ptr_array_unref);
	g_clear_pointer (&self->selected_events, g_hash_table_unref);
	g_clear_pointer (&self->popover_selected_events, g_hash_table_unref);
	g_clear_pointer (&self->known_components, g_hash_table_unref);

	if (self->subscribed) {
		ECalModel *model = e_calendar_view_get_model (E_CALENDAR_VIEW (self));

		if (model) {
			e_cal_data_model_unsubscribe (e_cal_model_get_data_model (model),
				E_CAL_DATA_MODEL_SUBSCRIBER (self));
		}

		self->subscribed = FALSE;
	}

	g_clear_pointer (&self->header_font_desc, pango_font_description_free);

	G_OBJECT_CLASS (e_month_view_parent_class)->dispose (object);
}

static void
e_month_view_recompute_month_format_widths (EMonthView *self)
{
	PangoLayout *layout;
	gint abbr_month_width = 0, full_month_width = 0;
	gint digit_width, space_width;
	gint pixel_width;
	GDateMonth mn;

	layout = gtk_widget_create_pango_layout (GTK_WIDGET (self), NULL);

	for (mn = G_DATE_JANUARY; mn <= G_DATE_DECEMBER; mn++) {
		pango_layout_set_text (layout, e_get_month_name (mn, FALSE), -1);
		pango_layout_get_pixel_size (layout, &pixel_width, NULL);
		full_month_width = MAX (full_month_width, pixel_width);

		pango_layout_set_text (layout, e_get_month_name (mn, TRUE), -1);
		pango_layout_get_pixel_size (layout, &pixel_width, NULL);
		abbr_month_width = MAX (abbr_month_width, pixel_width);
	}

	pango_layout_set_text (layout, "00", -1);
	pango_layout_get_pixel_size (layout, &digit_width, NULL);

	pango_layout_set_text (layout, " ", -1);
	pango_layout_get_pixel_size (layout, &space_width, NULL);

	g_object_unref (layout);

	self->month_format_widths[0] = digit_width + space_width + abbr_month_width + 2 * MONTH_VIEW_HEADER_TEXT_MARGIN;
	self->month_format_widths[1] = digit_width + space_width + full_month_width + 2 * MONTH_VIEW_HEADER_TEXT_MARGIN;
	self->week_number_width = digit_width + MONTH_VIEW_HEADER_TEXT_MARGIN;

	self->month_format_widths_valid = TRUE;
}

static void
e_month_view_update_month_format (EMonthView *self,
				  gint available_width)
{
	gboolean use_full_name;
	gint effective_width;
	gint ii;

	effective_width = available_width;

	if (self->show_week_numbers)
		effective_width -= self->week_number_width;

	if (effective_width == self->month_header_last_width)
		return;

	if (effective_width > self->month_header_last_width &&
	    self->month_header_last_width >= 0 &&
	    self->month_use_full_name)
		return;

	self->month_header_last_width = effective_width;

	use_full_name = self->month_format_widths[1] <= effective_width;

	if (self->month_use_full_name == use_full_name)
		return;

	self->month_use_full_name = use_full_name;

	for (ii = 0; ii < 6; ii++) {
		if (self->week_rows[ii]) {
			e_month_view_week_row_set_month_name_format (self->week_rows[ii],
				e_calendar_view_get_timezone (E_CALENDAR_VIEW (self)), use_full_name);
		}
	}
}

static void
e_month_view_size_allocate (GtkWidget *widget,
			    GtkAllocation *allocation)
{
	EMonthView *self = E_MONTH_VIEW (widget);
	gint num_columns, available_width;

	GTK_WIDGET_CLASS (e_month_view_parent_class)->size_allocate (widget, allocation);

	if (!self->week_rows[0])
		return;

	if (!self->month_format_widths_valid)
		e_month_view_recompute_month_format_widths (self);

	num_columns = e_month_view_week_row_get_compressed_pair_first (self->week_rows[0]) >= 0 ? 6 : 7;
	available_width = gtk_widget_get_allocated_width (self->weeks_grid) / num_columns;

	e_month_view_update_month_format (self, available_width);
}

static void
e_month_view_style_updated (GtkWidget *widget)
{
	EMonthView *self = E_MONTH_VIEW (widget);
	PangoFontDescription *font_desc;

	GTK_WIDGET_CLASS (e_month_view_parent_class)->style_updated (widget);

	e_month_view_update_colors (self);

	gtk_widget_queue_draw (self->banner_grid);

	font_desc = pango_context_get_font_description (gtk_widget_get_pango_context (widget));

	if (self->header_font_desc && pango_font_description_equal (self->header_font_desc, font_desc))
		return;

	pango_font_description_free (self->header_font_desc);
	self->header_font_desc = pango_font_description_copy (font_desc);

	e_month_view_recompute_month_format_widths (self);

	self->month_header_last_width = -1;

	gtk_widget_queue_resize (widget);
}

static void
e_month_view_grab_focus (GtkWidget *widget)
{
	EMonthView *self = E_MONTH_VIEW (widget);
	gint row = CLAMP (self->cursor_day_abs / 7, 0, 5);

	if (self->week_rows[row])
		gtk_widget_grab_focus (GTK_WIDGET (self->week_rows[row]));
}

static void
e_month_view_class_init (EMonthViewClass *klass)
{
	GObjectClass *object_class;
	GtkWidgetClass *widget_class;
	ECalendarViewClass *view_class;

	object_class = G_OBJECT_CLASS (klass);
	object_class->constructed = e_month_view_constructed;
	object_class->dispose = e_month_view_dispose;
	object_class->set_property = e_month_view_set_property;
	object_class->get_property = e_month_view_get_property;

	widget_class = GTK_WIDGET_CLASS (klass);
	widget_class->size_allocate = e_month_view_size_allocate;
	widget_class->grab_focus = e_month_view_grab_focus;
	widget_class->style_updated = e_month_view_style_updated;

	view_class = E_CALENDAR_VIEW_CLASS (klass);
	view_class->get_selected_events = month_view_get_selected_events;
	view_class->get_selected_time_range = month_view_get_selected_time_range;
	view_class->set_selected_time_range = month_view_set_selected_time_range;
	view_class->get_visible_time_range = month_view_get_visible_time_range;
	view_class->precalc_visible_time_range = month_view_precalc_visible_time_range;
	view_class->update_query = month_view_update_query;
	view_class->paste_text = month_view_paste_text;
	view_class->get_description_text = month_view_get_description_text;
	view_class->select_all = month_view_select_all;

	properties[PROP_COMPRESS_WEEKEND] = g_param_spec_boolean ("compress-weekend", NULL, NULL,
		TRUE,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	properties[PROP_SHOW_EVENT_END_TIMES] = g_param_spec_boolean ("show-event-end-times", NULL, NULL,
		FALSE,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	/**
	 * EMonthView:show-week-numbers:
	 *
	 * Whether to show the ISO 8601 week number in the first cell of
	 * each week row.
	 *
	 * Since: 3.64
	 **/
	properties[PROP_SHOW_WEEK_NUMBERS] = g_param_spec_boolean ("show-week-numbers", NULL, NULL,
		FALSE,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	g_object_class_install_property (object_class, PROP_COMPRESS_WEEKEND, properties[PROP_COMPRESS_WEEKEND]);

	g_object_class_install_property (object_class, PROP_SHOW_EVENT_END_TIMES, properties[PROP_SHOW_EVENT_END_TIMES]);

	g_object_class_install_property (object_class, PROP_SHOW_WEEK_NUMBERS, properties[PROP_SHOW_WEEK_NUMBERS]);

	g_object_class_override_property (object_class, PROP_IS_EDITING, "is-editing");
}

static void
e_month_view_init (EMonthView *self)
{
	GtkAdjustment *adjustment;

	self->compress_weekend = TRUE;
	self->weeks_shown = 6;

	self->anchor_day_abs = -1;
	self->cursor_day_abs = -1;
	self->dnd_from_day_abs = -1;
	self->dnd_preview_day_abs = -1;

	self->month_header_last_width = -1;

	self->known_components = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, known_component_free);

	self->selected_events = g_hash_table_new_full (e_calendar_view_selection_data_hash,
		e_calendar_view_selection_data_equal, e_calendar_view_selection_data_free, NULL);

	gtk_grid_set_row_homogeneous (GTK_GRID (self), FALSE);
	gtk_grid_set_column_homogeneous (GTK_GRID (self), FALSE);
	gtk_grid_set_row_spacing (GTK_GRID (self), 0);
	gtk_grid_set_column_spacing (GTK_GRID (self), 0);

	self->banner_grid = gtk_grid_new ();
	gtk_grid_set_column_homogeneous (GTK_GRID (self->banner_grid), TRUE);
	g_object_set (self->banner_grid,
		"visible", TRUE,
		"halign", GTK_ALIGN_FILL,
		"hexpand", TRUE,
		NULL);
	g_signal_connect (self->banner_grid, "draw", G_CALLBACK (e_month_view_banner_draw_cb), self);
	gtk_grid_attach (GTK_GRID (self), self->banner_grid, 0, 0, 1, 1);

	self->weeks_grid = gtk_grid_new ();
	g_signal_connect (self->weeks_grid, "drag-motion", G_CALLBACK (e_month_view_row_drag_motion_cb), self);
	g_signal_connect (self->weeks_grid, "drag-leave", G_CALLBACK (e_month_view_row_drag_leave_cb), self);
	g_signal_connect (self->weeks_grid, "drag-drop", G_CALLBACK (e_month_view_row_drag_drop_cb), self);
	gtk_drag_dest_set (self->weeks_grid, GTK_DEST_DEFAULT_ALL,
		dnd_target_table, G_N_ELEMENTS (dnd_target_table),
		GDK_ACTION_COPY | GDK_ACTION_MOVE);
	e_calendar_view_add_calendar_drop_target (E_CALENDAR_VIEW (self), self->weeks_grid);
	gtk_grid_set_row_homogeneous (GTK_GRID (self->weeks_grid), TRUE);
	g_object_set (self->weeks_grid,
		"visible", TRUE,
		"halign", GTK_ALIGN_FILL,
		"hexpand", TRUE,
		"valign", GTK_ALIGN_FILL,
		"vexpand", TRUE,
		NULL);

	self->weeks_slider = e_cal_view_slider_new (GTK_ORIENTATION_VERTICAL);
	g_object_set (self->weeks_slider,
		"visible", TRUE,
		"halign", GTK_ALIGN_FILL,
		"hexpand", TRUE,
		"valign", GTK_ALIGN_FILL,
		"vexpand", TRUE,
		NULL);
	g_signal_connect (self->weeks_slider, "finished", G_CALLBACK (e_month_view_slider_finished_cb), self);
	gtk_container_add (GTK_CONTAINER (self->weeks_slider), self->weeks_grid);
	gtk_grid_attach (GTK_GRID (self), self->weeks_slider, 0, 1, 1, 1);

	adjustment = GTK_ADJUSTMENT (gtk_adjustment_new (0, -52, 52, 1,
		e_month_view_compute_page_increment (self), self->weeks_shown));
	self->vscrollbar = gtk_scrollbar_new (GTK_ORIENTATION_VERTICAL, adjustment);
	g_object_set (self->vscrollbar,
		"visible", TRUE,
		"halign", GTK_ALIGN_END,
		"valign", GTK_ALIGN_FILL,
		"vexpand", TRUE,
		NULL);
	gtk_grid_attach (GTK_GRID (self), self->vscrollbar, 1, 1, 1, 1);
	e_calendar_view_setup_scrollbar_paging (GTK_SCROLLBAR (self->vscrollbar));

	g_signal_connect (adjustment, "value-changed", G_CALLBACK (e_month_view_scrollbar_value_changed_cb), self);
	g_signal_connect (self->vscrollbar, "button-release-event", G_CALLBACK (e_month_view_scrollbar_button_release_cb), self);

	calendar_config_add_notification_month_scroll_by_week (
		e_month_view_month_scroll_by_week_changed_cb, self);

	gtk_widget_set_visible (GTK_WIDGET (self), TRUE);
}

ECalendarView *
e_month_view_new (ECalModel *model)
{
	g_return_val_if_fail (E_IS_CAL_MODEL (model), NULL);

	return g_object_new (E_TYPE_MONTH_VIEW, "model", model, NULL);
}

void
e_month_view_set_visible_start (EMonthView *self,
				time_t start_time)
{
	g_return_if_fail (E_IS_MONTH_VIEW (self));

	self->requested_start_time = start_time;
	self->requested_start_is_exact_grid_start = FALSE;

	e_month_view_rebuild (self);
}

void
e_month_view_set_visible_grid_start (EMonthView *self,
				     time_t grid_start_time)
{
	g_return_if_fail (E_IS_MONTH_VIEW (self));

	self->requested_start_time = grid_start_time;
	self->requested_start_is_exact_grid_start = TRUE;

	e_month_view_rebuild (self);
}

void
e_month_view_set_weeks_shown (EMonthView *self,
			      gint weeks_shown)
{
	GtkAdjustment *adjustment;

	g_return_if_fail (E_IS_MONTH_VIEW (self));

	weeks_shown = CLAMP (weeks_shown, 2, 6);

	if (self->weeks_shown == weeks_shown)
		return;

	self->weeks_shown = weeks_shown;

	adjustment = gtk_range_get_adjustment (GTK_RANGE (self->vscrollbar));
	gtk_adjustment_set_page_increment (adjustment, e_month_view_compute_page_increment (self));
	gtk_adjustment_set_page_size (adjustment, weeks_shown);

	if (self->week_rows[0])
		e_month_view_apply_grid (self);
}

gint
e_month_view_get_weeks_shown (EMonthView *self)
{
	g_return_val_if_fail (E_IS_MONTH_VIEW (self), 6);

	return self->weeks_shown;
}

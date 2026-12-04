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
#include "comp-util.h"
#include "e-cal-component-widget.h"
#include "e-cal-data-model.h"
#include "e-cal-ops.h"
#include "e-cal-data-model-subscriber.h"
#include "e-cal-model.h"
#include "e-cal-view-slider.h"
#include "e-week-view-day-cell.h"

#include "e-week-view.h"

typedef struct _KnownComponent {
	ECalClient *client;
	ECalComponent *comp;
} KnownComponent;

typedef ECalendarViewDndEvent DndEvent;

#define E_WEEK_VIEW_DND_GAP_TOLERANCE 1

static GtkTargetEntry dnd_target_table[] = {
	{ (gchar *) "application/x-e-calendar-event", 0, 0 }
};

typedef struct _GridSlot {
	gint row;
	gint col;
} GridSlot;

struct _EWeekView {
	ECalendarView parent;

	GtkWidget *days_slider;
	GtkWidget *days_grid;
	GtkWidget *vscrollbar;
	time_t base_start_time;
	gdouble scroll_accumulator;

	EWeekViewDayCell *day_cells[7]; /* always 7, one per calendar day of the week -- never merged */
	gint day_grid_row[7]; /* grid position of each day cell, for keyboard arrow navigation */
	gint day_grid_col[7];
	gint compressed_pair_first; /* index of the first of the two days sharing one grid slot */

	time_t day_starts[8]; /* 7 entries + 1 end sentinel */
	time_t day_ends[7];

	time_t requested_start_time;

	gboolean subscribed;
	GHashTable *known_components; /* gchar * -> KnownComponent * */

	gboolean has_selection;
	gint anchor_day; /* 0..6, fixed end of a drag/Shift+click day-range selection */
	gint cursor_day; /* 0..6, moving end */
	gboolean dragging;
	GHashTable *selected_events; /* ECalendarViewSelectionData * -> NULL */
	GHashTable *popover_selected_events; /* ECalendarViewSelectionData * -> NULL; overrides selected_events while a day cell's overflow popover is open */

	gint dnd_press_x;
	gint dnd_press_y;
	gint dnd_from_day;
	gint dnd_preview_day;
	gboolean dnd_foreign;
	time_t dnd_foreign_from_time;
	gboolean dnd_started;
	gboolean dnd_edit_candidate;
	ECalComponentWidget *dnd_widget; /* weak pointer */
	GPtrArray *dnd_events; /* DndEvent * */

	gboolean days_left_to_right; /* "days-left-to-right" property, default FALSE */
	gboolean show_event_end_times;
	gboolean show_week_numbers;

	PangoFontDescription *header_font_desc; /* used to tell a real font change from a spurious style-updated emission */
	gint header_format_widths[3]; /* indexed by EWeekViewDayCellHeaderFormat; worst-case pixel width needed for that format */
	gint week_number_width;
	gboolean header_format_widths_valid;
	gint header_last_width; /* day cell width the current header_format was picked for, -1 when unknown */
	EWeekViewDayCellHeaderFormat header_format;
};

enum {
	PROP_0,
	PROP_DAYS_LEFT_TO_RIGHT,
	PROP_SHOW_EVENT_END_TIMES,
	PROP_SHOW_WEEK_NUMBERS,
	PROP_IS_EDITING,
	N_PROPS
};

static GParamSpec *properties[N_PROPS] = { NULL, };

static void	e_week_view_subscriber_init	(ECalDataModelSubscriberInterface *iface);
static void	e_week_view_reroute_all_known	(EWeekView *self);
static void	e_week_view_update_selection_highlights
						(EWeekView *self);
static void	e_week_view_set_selected_day_range
						(EWeekView *self,
						 gint anchor_day,
						 gint cursor_day);
static void	e_week_view_finish_event_selection_change
						(EWeekView *self,
						 gboolean changed);
static void	e_week_view_day_cell_summary_edited_cb
						(EWeekViewDayCell *cell,
						 ECalClient *client,
						 ECalComponent *comp,
						 const gchar *new_summary,
						 gpointer user_data);
static gboolean	e_week_view_day_cell_button_press_cb
						(GtkWidget *widget,
						 GdkEventButton *event,
						 gpointer user_data);
static gboolean	e_week_view_day_cell_motion_notify_cb
						(GtkWidget *widget,
						 GdkEventMotion *event,
						 gpointer user_data);
static gboolean	e_week_view_day_cell_button_release_cb
						(GtkWidget *widget,
						 GdkEventButton *event,
						 gpointer user_data);
static gboolean	e_week_view_day_cell_key_press_cb
						(GtkWidget *widget,
						 GdkEventKey *event,
						 gpointer user_data);
static gboolean	e_week_view_day_cell_drag_motion_cb
						(GtkWidget *widget,
						 GdkDragContext *context,
						 gint xx,
						 gint yy,
						 guint drag_time,
						 gpointer user_data);
static void	e_week_view_day_cell_drag_leave_cb
						(GtkWidget *widget,
						 GdkDragContext *context,
						 guint drag_time,
						 gpointer user_data);
static gboolean	e_week_view_day_cell_drag_drop_cb
						(GtkWidget *widget,
						 GdkDragContext *context,
						 gint xx,
						 gint yy,
						 guint drag_time,
						 gpointer user_data);
static void	e_week_view_day_cell_drag_end_cb
						(GtkWidget *widget,
						 GdkDragContext *context,
						 gpointer user_data);
static void	e_week_view_day_cell_drag_data_get_cb
						(GtkWidget *widget,
						 GdkDragContext *context,
						 GtkSelectionData *selection_data,
						 guint info,
						 guint drag_time,
						 gpointer user_data);
static gboolean	e_week_view_day_cell_scroll_cb
						(GtkWidget *widget,
						 GdkEventScroll *event,
						 gpointer user_data);
static gboolean	e_week_view_day_cell_popup_menu_cb
						(GtkWidget *widget,
						 gpointer user_data);
static void	e_week_view_day_cell_switch_to_day_view_cb
						(EWeekViewDayCell *cell,
						 gpointer user_data);
static void	e_week_view_day_cell_overflow_selection_changed_cb
						(EWeekViewDayCell *cell,
						 gpointer user_data);
static gint	e_week_view_find_cell_index
						(EWeekView *self,
						 GtkWidget *cell_widget);
static void	e_week_view_day_cell_item_focused_cb
						(EWeekViewDayCell *cell,
						 ECalClient *client,
						 ECalComponent *comp,
						 gpointer user_data);
static void	e_week_view_day_cell_overflow_popover_closed_cb
						(EWeekViewDayCell *cell,
						 gpointer user_data);
static void	e_week_view_scrollbar_recenter	(EWeekView *self);

G_DEFINE_TYPE_WITH_CODE (EWeekView, e_week_view, E_TYPE_CALENDAR_VIEW,
	G_IMPLEMENT_INTERFACE (E_TYPE_CAL_DATA_MODEL_SUBSCRIBER, e_week_view_subscriber_init))

static GDateWeekday
e_week_view_ical_day_of_week_to_gdate_weekday (guint ical_day_of_week)
{
	switch (ical_day_of_week) {
		case 1: return G_DATE_SUNDAY;
		case 2: return G_DATE_MONDAY;
		case 3: return G_DATE_TUESDAY;
		case 4: return G_DATE_WEDNESDAY;
		case 5: return G_DATE_THURSDAY;
		case 6: return G_DATE_FRIDAY;
		case 7: return G_DATE_SATURDAY;
	}

	return G_DATE_BAD_WEEKDAY;
}

static time_t
e_week_view_calc_week_start (EWeekView *self,
			     time_t near_time,
			     ICalTimezone *zone)
{
	ECalModel *model;
	GDateWeekday week_start_day;
	ICalTime *tt;
	guint ical_weekday;
	gint shift;

	model = e_calendar_view_get_model (E_CALENDAR_VIEW (self));
	week_start_day = e_cal_model_get_week_start_day (model);

	tt = i_cal_time_new_from_timet_with_zone (near_time, FALSE, zone);
	ical_weekday = i_cal_time_day_of_week (tt);
	g_clear_object (&tt);

	shift = (gint) e_week_view_ical_day_of_week_to_gdate_weekday (ical_weekday) - (gint) week_start_day;
	if (shift < 0)
		shift += 7;

	return time_add_day_with_zone (time_day_begin_with_zone (near_time, zone), -shift, zone);
}

static void
e_week_view_compute_cell_assignment (EWeekView *self,
				     gint *out_grid_column,
				     gint *out_grid_row,
				     gint *out_compressed_pair_start)
{
	static const GridSlot column_major_slots[6] = {
		{ 0, 0 }, { 1, 0 }, { 2, 0 }, { 0, 1 }, { 1, 1 }, { 2, 1 }
	};
	static const GridSlot row_major_slots[6] = {
		{ 0, 0 }, { 0, 1 }, { 1, 0 }, { 1, 1 }, { 2, 0 }, { 2, 1 }
	};
	ECalModel *model;
	ICalTimezone *zone;
	const GridSlot *slots;
	gboolean is_working_day[7];
	gint merge_index, dd, slot_index;

	model = e_calendar_view_get_model (E_CALENDAR_VIEW (self));
	zone = e_calendar_view_get_timezone (E_CALENDAR_VIEW (self));
	slots = self->days_left_to_right ? row_major_slots : column_major_slots;

	for (dd = 0; dd < 7; dd++) {
		ICalTime *tt;
		GDateWeekday weekday;

		tt = i_cal_time_new_from_timet_with_zone (self->day_starts[dd], FALSE, zone);
		weekday = e_week_view_ical_day_of_week_to_gdate_weekday (i_cal_time_day_of_week (tt));
		g_clear_object (&tt);

		is_working_day[dd] = e_cal_model_get_work_day (model, weekday);
	}

	/* Default to the design doc's fallback: the last two days share the bottom-right slot. */
	merge_index = 5;

	for (dd = 0; dd < 5; dd++) {
		if (slots[dd].col == slots[dd + 1].col &&
		    !is_working_day[dd] && !is_working_day[dd + 1]) {
			merge_index = dd;
			break;
		}
	}

	for (dd = 0; dd < 7; dd++) {
		slot_index = dd <= merge_index ? dd : dd - 1;

		out_grid_row[dd] = slots[slot_index].row;
		out_grid_column[dd] = slots[slot_index].col;
	}

	*out_compressed_pair_start = merge_index;
}

static gboolean
e_week_view_day_cell_scroll_cb (GtkWidget *widget,
				GdkEventScroll *event,
				gpointer user_data)
{
	EWeekView *self = user_data;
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
	gtk_adjustment_set_value (adjustment, gtk_adjustment_get_value (adjustment) + steps);

	return GDK_EVENT_STOP;
}

static void
e_week_view_rebuild_grid (EWeekView *self)
{
	ECalModel *model;
	ESourceRegistry *registry;
	ICalTimezone *zone;
	GtkWidget *compressed_box = NULL;
	GtkWidget *toplevel, *focus_widget = NULL;
	GList *focus_chain = NULL;
	gint new_col[7], new_row[7], new_pair_first;
	gboolean relayout, focus_on_item;
	gint ii, focus_index = -1;

	model = e_calendar_view_get_model (E_CALENDAR_VIEW (self));
	registry = e_cal_model_get_registry (model);
	zone = e_calendar_view_get_timezone (E_CALENDAR_VIEW (self));

	toplevel = gtk_widget_get_toplevel (GTK_WIDGET (self));
	if (GTK_IS_WINDOW (toplevel))
		focus_widget = gtk_window_get_focus (GTK_WINDOW (toplevel));

	for (ii = 0; focus_widget && ii < 7; ii++) {
		if (self->day_cells[ii] &&
		    (focus_widget == GTK_WIDGET (self->day_cells[ii]) ||
		     gtk_widget_is_ancestor (focus_widget, GTK_WIDGET (self->day_cells[ii])))) {
			focus_index = ii;
			break;
		}
	}

	focus_on_item = focus_index >= 0 &&
		(focus_widget != GTK_WIDGET (self->day_cells[focus_index]) ||
		 g_hash_table_size (self->selected_events) > 0);

	if (!focus_on_item && g_hash_table_size (self->selected_events) > 0) {
		g_hash_table_remove_all (self->selected_events);
		e_week_view_finish_event_selection_change (self, TRUE);
	}

	e_week_view_compute_cell_assignment (self, new_col, new_row, &new_pair_first);

	relayout = !self->day_cells[0] ||
		new_pair_first != self->compressed_pair_first ||
		memcmp (new_col, self->day_grid_col, sizeof (new_col)) != 0 ||
		memcmp (new_row, self->day_grid_row, sizeof (new_row)) != 0;

	if (!relayout) {
		for (ii = 0; ii < 7; ii++) {
			if (ii == focus_index && focus_on_item)
				gtk_widget_grab_focus (GTK_WIDGET (self->day_cells[ii]));

			e_week_view_day_cell_remove_all_components (self->day_cells[ii]);
			e_week_view_day_cell_set_day (self->day_cells[ii], self->day_starts[ii], self->day_starts[ii + 1], zone);
		}

		if (focus_on_item)
			e_week_view_set_selected_day_range (self, focus_index, focus_index);
		else
			e_week_view_update_selection_highlights (self);

		return;
	}

	for (ii = 0; ii < 7; ii++) {
		if (ii == self->compressed_pair_first + 1) {
			self->day_cells[ii] = NULL;
			continue;
		}

		if (self->day_cells[ii]) {
			GtkWidget *top = GTK_WIDGET (self->day_cells[ii]);
			GtkWidget *parent = gtk_widget_get_parent (top);

			if (parent && parent != self->days_grid)
				gtk_widget_destroy (parent);
			else
				gtk_widget_destroy (top);

			self->day_cells[ii] = NULL;
		}
	}

	memcpy (self->day_grid_col, new_col, sizeof (new_col));
	memcpy (self->day_grid_row, new_row, sizeof (new_row));
	self->compressed_pair_first = new_pair_first;

	for (ii = 0; ii < 7; ii++) {
		EWeekViewDayCell *cell;

		cell = e_week_view_day_cell_new (registry);
		e_binding_bind_property (self, "show-event-end-times", cell, "show-end-time", G_BINDING_SYNC_CREATE);
		if (ii == 0)
			e_binding_bind_property (self, "show-week-numbers", cell, "show-week-numbers", G_BINDING_SYNC_CREATE);
		e_binding_bind_property (self, "allow-direct-summary-edit", cell, "editable", G_BINDING_SYNC_CREATE);
		e_binding_bind_property (self, "show-icons", cell, "show-icons", G_BINDING_SYNC_CREATE);
		e_binding_bind_property (self, "with-transparency", cell, "with-transparency", G_BINDING_SYNC_CREATE);
		g_signal_connect (cell, "summary-edited", G_CALLBACK (e_week_view_day_cell_summary_edited_cb), self);
		e_week_view_day_cell_set_day (cell, self->day_starts[ii], self->day_starts[ii + 1], zone);
		e_week_view_day_cell_set_header_format (cell, self->header_format);
		g_object_set (cell,
			"visible", TRUE,
			"halign", GTK_ALIGN_FILL,
			"hexpand", TRUE,
			"valign", GTK_ALIGN_FILL,
			"vexpand", TRUE,
			NULL);

		self->day_cells[ii] = cell;

		g_signal_connect (cell, "button-press-event", G_CALLBACK (e_week_view_day_cell_button_press_cb), self);
		g_signal_connect (cell, "motion-notify-event", G_CALLBACK (e_week_view_day_cell_motion_notify_cb), self);
		g_signal_connect (cell, "button-release-event", G_CALLBACK (e_week_view_day_cell_button_release_cb), self);
		g_signal_connect (cell, "key-press-event", G_CALLBACK (e_week_view_day_cell_key_press_cb), self);
		g_signal_connect (cell, "drag-end", G_CALLBACK (e_week_view_day_cell_drag_end_cb), self);
		g_signal_connect (cell, "drag-data-get", G_CALLBACK (e_week_view_day_cell_drag_data_get_cb), self);
		g_signal_connect (cell, "scroll-event", G_CALLBACK (e_week_view_day_cell_scroll_cb), self);
		g_signal_connect (cell, "popup-menu", G_CALLBACK (e_week_view_day_cell_popup_menu_cb), self);
		g_signal_connect (cell, "switch-to-day-view", G_CALLBACK (e_week_view_day_cell_switch_to_day_view_cb), self);
		g_signal_connect (cell, "overflow-selection-changed", G_CALLBACK (e_week_view_day_cell_overflow_selection_changed_cb), self);
		g_signal_connect (cell, "item-focused", G_CALLBACK (e_week_view_day_cell_item_focused_cb), self);
		g_signal_connect (cell, "overflow-popover-closed", G_CALLBACK (e_week_view_day_cell_overflow_popover_closed_cb), self);

		if (ii == self->compressed_pair_first) {
			compressed_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
			gtk_box_set_homogeneous (GTK_BOX (compressed_box), TRUE);
			g_object_set (compressed_box,
				"visible", TRUE,
				"halign", GTK_ALIGN_FILL,
				"hexpand", TRUE,
				"valign", GTK_ALIGN_FILL,
				"vexpand", TRUE,
				NULL);

			gtk_container_add (GTK_CONTAINER (compressed_box), GTK_WIDGET (cell));
			gtk_grid_attach (GTK_GRID (self->days_grid), compressed_box, self->day_grid_col[ii], self->day_grid_row[ii], 1, 1);
		} else if (ii == self->compressed_pair_first + 1) {
			gtk_container_add (GTK_CONTAINER (compressed_box), GTK_WIDGET (cell));
			compressed_box = NULL;
		} else {
			gtk_grid_attach (GTK_GRID (self->days_grid), GTK_WIDGET (cell), self->day_grid_col[ii], self->day_grid_row[ii], 1, 1);
		}
	}

	for (ii = 0; ii < 7; ii++) {
		GtkWidget *child = GTK_WIDGET (self->day_cells[ii]);
		GtkWidget *parent = gtk_widget_get_parent (child);

		if (parent != self->days_grid)
			child = parent;

		if (!g_list_find (focus_chain, child))
			focus_chain = g_list_append (focus_chain, child);
	}

	gtk_container_set_focus_chain (GTK_CONTAINER (self->days_grid), focus_chain);
	g_list_free (focus_chain);

	if (focus_on_item)
		e_week_view_set_selected_day_range (self, focus_index, focus_index);
	else
		e_week_view_update_selection_highlights (self);

	if (focus_index >= 0)
		gtk_widget_grab_focus (GTK_WIDGET (self->day_cells[focus_index]));
}

static void
e_week_view_update_day_colors (EWeekView *self)
{
	ECalModel *model;
	ICalTimezone *zone;
	ECalendarViewThemeColors theme_colors;
	ICalTime *today_tt;
	gint ii;

	if (!self->day_cells[0])
		return;

	model = e_calendar_view_get_model (E_CALENDAR_VIEW (self));
	zone = e_calendar_view_get_timezone (E_CALENDAR_VIEW (self));

	e_calendar_view_get_theme_colors (E_CALENDAR_VIEW (self), &theme_colors);

	today_tt = i_cal_time_new_current_with_zone (zone);

	for (ii = 0; ii < 7; ii++) {
		ICalTime *day_start_tt;
		GDateWeekday weekday;
		gboolean is_today;

		day_start_tt = i_cal_time_new_from_timet_with_zone (self->day_starts[ii], FALSE, zone);
		weekday = e_week_view_ical_day_of_week_to_gdate_weekday (i_cal_time_day_of_week (day_start_tt));
		is_today = i_cal_time_compare_date_only_tz (day_start_tt, today_tt, zone) == 0;
		g_clear_object (&day_start_tt);

		e_week_view_day_cell_set_is_working_day (self->day_cells[ii], e_cal_model_get_work_day (model, weekday));
		e_week_view_day_cell_set_is_today (self->day_cells[ii], is_today);
		e_week_view_day_cell_set_theme_colors (self->day_cells[ii], &theme_colors);
	}

	g_clear_object (&today_tt);
}

static void
known_component_free (gpointer data)
{
	KnownComponent *known = data;

	if (!known)
		return;

	g_clear_object (&known->client);
	g_clear_object (&known->comp);
	g_free (known);
}

static gchar *
e_week_view_build_key (ECalClient *client,
		       const gchar *uid,
		       const gchar *rid)
{
	return g_strdup_printf ("%p\x01%s\x01%s", (gpointer) client, uid, rid ? rid : "");
}

static void
e_week_view_route_component (EWeekView *self,
			     ECalClient *client,
			     ECalComponent *comp)
{
	ICalTimezone *zone;
	ECalComponentBagItem *item;
	gboolean is_whole_day;
	time_t item_end;
	gint ii;

	zone = e_calendar_view_get_timezone (E_CALENDAR_VIEW (self));

	item = e_cal_component_bag_item_new (client, comp, 1, FALSE, zone);
	if (!item)
		return;

	is_whole_day = cal_comp_util_is_whole_day (e_cal_component_get_icalcomponent (comp), zone, E_TIMEZONE_CACHE (client));
	item_end = item->start + (time_t) (item->duration_minutes * 60);

	for (ii = 0; ii < 7; ii++) {
		if (item->start < self->day_ends[ii] && item_end > self->day_starts[ii])
			e_week_view_day_cell_add_component (self->day_cells[ii], client, comp, item->start, is_whole_day);
		else
			e_week_view_day_cell_remove_component (self->day_cells[ii], client, item->uid, item->rid);

		e_week_view_day_cell_update_selection_states (self->day_cells[ii], self->selected_events);
	}

	e_cal_component_bag_item_free (item);
}

static void
e_week_view_rebuild (EWeekView *self)
{
	ECalModel *model;
	ECalDataModel *data_model;
	ICalTimezone *zone;
	time_t week_start, old_week_start, range_start, range_end;
	gdouble days;
	gint ii;

	model = e_calendar_view_get_model (E_CALENDAR_VIEW (self));
	data_model = e_cal_model_get_data_model (model);
	zone = e_calendar_view_get_timezone (E_CALENDAR_VIEW (self));

	e_cal_view_slider_prepare (E_CAL_VIEW_SLIDER (self->days_slider));
	old_week_start = self->day_starts[0];

	week_start = e_week_view_calc_week_start (self, self->requested_start_time, zone);

	for (ii = 0; ii < 8; ii++)
		self->day_starts[ii] = time_add_day_with_zone (week_start, ii, zone);

	for (ii = 0; ii < 7; ii++)
		self->day_ends[ii] = self->day_starts[ii + 1];

	e_week_view_rebuild_grid (self);
	e_week_view_update_day_colors (self);
	e_week_view_reroute_all_known (self);

	range_start = time_add_day_with_zone (self->day_starts[0], -7, zone);
	range_end = time_add_day_with_zone (self->day_starts[0], 14, zone);

	if (range_start != range_end) {
		e_cal_data_model_subscribe (data_model, E_CAL_DATA_MODEL_SUBSCRIBER (self), range_start, range_end);
		self->subscribed = TRUE;
	}

	days = difftime (self->day_starts[0], old_week_start) / (24.0 * 60.0 * 60.0);

	e_cal_view_slider_run (E_CAL_VIEW_SLIDER (self->days_slider),
		fabs (days) >= 3.5 ? (days > 0.0 ? 1 : -1) : 0, 1.0);
}

static void
e_week_view_track_component (EWeekView *self,
			     ECalClient *client,
			     ECalComponent *comp)
{
	ECalComponentId *id;
	KnownComponent *known;
	gchar *key;
	gint ii;

	id = e_cal_component_get_id (comp);
	key = e_week_view_build_key (client, e_cal_component_id_get_uid (id), e_cal_component_id_get_rid (id));
	e_cal_component_id_free (id);

	known = g_new0 (KnownComponent, 1);
	known->client = g_object_ref (client);
	known->comp = g_object_ref (comp);

	g_hash_table_replace (self->known_components, key, known);

	e_week_view_route_component (self, client, comp);

	if (g_hash_table_size (self->selected_events) > 0) {
		ECalendarViewSelectionData *sel_key = e_calendar_view_selection_data_new (client, e_cal_component_get_icalcomponent (comp));

		if (g_hash_table_contains (self->selected_events, sel_key))
			g_hash_table_replace (self->selected_events, sel_key, NULL);
		else
			e_calendar_view_selection_data_free (sel_key);

		for (ii = 0; ii < 7; ii++) {
			if (self->day_cells[ii])
				e_week_view_day_cell_update_selection_states (self->day_cells[ii], self->selected_events);
		}
	}
}

static void
e_week_view_reroute_all_known (EWeekView *self)
{
	GHashTableIter iter;
	gpointer value;

	g_hash_table_iter_init (&iter, self->known_components);

	while (g_hash_table_iter_next (&iter, NULL, &value)) {
		KnownComponent *known = value;

		e_week_view_route_component (self, known->client, known->comp);
	}
}

static void
e_week_view_component_added (ECalDataModelSubscriber *subscriber,
			     ECalClient *client,
			     ECalComponent *comp)
{
	e_week_view_track_component (E_WEEK_VIEW (subscriber), client, comp);
}

static void
e_week_view_component_modified (ECalDataModelSubscriber *subscriber,
				ECalClient *client,
				ECalComponent *comp)
{
	e_week_view_track_component (E_WEEK_VIEW (subscriber), client, comp);
}

static void
e_week_view_component_removed (ECalDataModelSubscriber *subscriber,
			       ECalClient *client,
			       const gchar *uid,
			       const gchar *rid)
{
	EWeekView *self = E_WEEK_VIEW (subscriber);
	ECalendarViewSelectionData sel_tmp = { NULL, NULL, NULL, NULL };
	gboolean sel_changed;
	gchar *key;
	gint ii;

	key = e_week_view_build_key (client, uid, rid);
	g_hash_table_remove (self->known_components, key);
	g_free (key);

	sel_tmp.client = client;
	sel_tmp.uid = (gchar *) uid;
	sel_tmp.rid = (gchar *) rid;

	if (self->popover_selected_events && g_hash_table_remove (self->popover_selected_events, &sel_tmp))
		g_signal_emit_by_name (self, "selection-changed");

	sel_changed = g_hash_table_remove (self->selected_events, &sel_tmp);

	for (ii = 0; ii < 7; ii++)
		e_week_view_day_cell_remove_component (self->day_cells[ii], client, uid, rid);

	e_week_view_finish_event_selection_change (self, sel_changed);
}

static void
e_week_view_freeze (ECalDataModelSubscriber *subscriber)
{
}

static void
e_week_view_thaw (ECalDataModelSubscriber *subscriber)
{
}

static void
e_week_view_subscriber_init (ECalDataModelSubscriberInterface *iface)
{
	iface->component_added = e_week_view_component_added;
	iface->component_modified = e_week_view_component_modified;
	iface->component_removed = e_week_view_component_removed;
	iface->freeze = e_week_view_freeze;
	iface->thaw = e_week_view_thaw;
}

static gint
e_week_view_day_index_at_point (EWeekView *self,
				GtkWidget *event_widget,
				gdouble event_x,
				gdouble event_y)
{
	gint self_x, self_y;
	gint best_index = -1;
	gint best_distance = G_MAXINT;
	gint ii;

	if (!gtk_widget_translate_coordinates (event_widget, GTK_WIDGET (self),
			(gint) event_x, (gint) event_y, &self_x, &self_y))
		return -1;

	for (ii = 0; ii < 7; ii++) {
		GtkWidget *cell_widget = GTK_WIDGET (self->day_cells[ii]);
		gint cell_x, cell_y, width, height;
		gint dx, dy, distance;

		if (!cell_widget ||
		    !gtk_widget_translate_coordinates (cell_widget, GTK_WIDGET (self), 0, 0, &cell_x, &cell_y))
			continue;

		width = gtk_widget_get_allocated_width (cell_widget);
		height = gtk_widget_get_allocated_height (cell_widget);

		if (self_x >= cell_x && self_x < cell_x + width &&
		    self_y >= cell_y && self_y < cell_y + height)
			return ii;

		dx = self_x < cell_x ? cell_x - self_x : (self_x >= cell_x + width ? self_x - (cell_x + width - 1) : 0);
		dy = self_y < cell_y ? cell_y - self_y : (self_y >= cell_y + height ? self_y - (cell_y + height - 1) : 0);
		distance = dx * dx + dy * dy;

		if (distance < best_distance) {
			best_distance = distance;
			best_index = ii;
		}
	}

	return best_index;
}

static void
e_week_view_update_selection_highlights (EWeekView *self)
{
	gint lo = -1, hi = -1;
	gint ii;

	if (self->has_selection) {
		lo = MIN (self->anchor_day, self->cursor_day);
		hi = MAX (self->anchor_day, self->cursor_day);
	}

	for (ii = 0; ii < 7; ii++) {
		if (self->day_cells[ii]) {
			e_week_view_day_cell_set_time_selected (self->day_cells[ii],
				self->has_selection && ii >= lo && ii <= hi);
		}
	}
}

static void
e_week_view_finish_time_selection_change (EWeekView *self)
{
	e_week_view_update_selection_highlights (self);

	g_signal_emit_by_name (self, "selected-time-changed");
}

static void
e_week_view_set_selected_day_range (EWeekView *self,
				    gint anchor_day,
				    gint cursor_day)
{
	if (g_hash_table_size (self->selected_events) > 0) {
		g_hash_table_remove_all (self->selected_events);
		e_week_view_finish_event_selection_change (self, TRUE);
	}

	self->has_selection = TRUE;
	self->anchor_day = CLAMP (anchor_day, 0, 6);
	self->cursor_day = CLAMP (cursor_day, 0, 6);

	e_week_view_finish_time_selection_change (self);
}

static void
e_week_view_clear_day_selection (EWeekView *self)
{
	if (!self->has_selection)
		return;

	self->has_selection = FALSE;

	e_week_view_update_selection_highlights (self);
}

static void
e_week_view_finish_event_selection_change (EWeekView *self,
					   gboolean changed)
{
	gint ii;

	if (!changed)
		return;

	if (g_hash_table_size (self->selected_events) > 0)
		e_week_view_clear_day_selection (self);

	for (ii = 0; ii < 7; ii++) {
		if (self->day_cells[ii])
			e_week_view_day_cell_update_selection_states (self->day_cells[ii], self->selected_events);
	}

	g_signal_emit_by_name (self, "selection-changed");
}

static void
e_week_view_select_only_event (EWeekView *self,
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

	e_week_view_finish_event_selection_change (self, changed);
}

static void
e_week_view_click_select_event (EWeekView *self,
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

		e_week_view_finish_event_selection_change (self, TRUE);
	} else {
		e_week_view_select_only_event (self, client, comp);
	}
}

static void
e_week_view_right_click_select_event (EWeekView *self,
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

	e_week_view_finish_event_selection_change (self, TRUE);
}

static void
e_week_view_clear_event_selection (EWeekView *self)
{
	gboolean changed = g_hash_table_size (self->selected_events) > 0;

	if (changed)
		g_hash_table_remove_all (self->selected_events);

	e_week_view_finish_event_selection_change (self, changed);
}

static void
e_week_view_set_popover_selection_override (EWeekView *self,
					    GHashTable *selected_events /* nullable, transfer full */)
{
	g_clear_pointer (&self->popover_selected_events, g_hash_table_unref);
	self->popover_selected_events = selected_events;

	g_signal_emit_by_name (self, "selection-changed");
}

static void
e_week_view_day_cell_overflow_selection_changed_cb (EWeekViewDayCell *cell,
						    gpointer user_data)
{
	EWeekView *self = user_data;

	e_week_view_set_popover_selection_override (self,
		e_week_view_day_cell_dup_overflow_selected_events (cell));
}

static void
e_week_view_day_cell_item_focused_cb (EWeekViewDayCell *cell,
				      ECalClient *client,
				      ECalComponent *comp,
				      gpointer user_data)
{
	EWeekView *self = user_data;
	gint day_index;

	day_index = e_week_view_find_cell_index (self, GTK_WIDGET (cell));
	if (day_index < 0)
		return;

	if (comp) {
		e_week_view_click_select_event (self, client, comp, 0);
		return;
	}

	self->anchor_day = day_index;
	self->cursor_day = day_index;

	if (e_week_view_day_cell_is_overflow_button_focused (cell)) {
		e_week_view_clear_event_selection (self);
		e_week_view_clear_day_selection (self);
	} else {
		e_week_view_set_selected_day_range (self, day_index, day_index);
	}
}

static void
e_week_view_day_cell_overflow_popover_closed_cb (EWeekViewDayCell *cell,
						 gpointer user_data)
{
	EWeekView *self = user_data;

	e_week_view_set_popover_selection_override (self, NULL);
}

static gint
e_week_view_find_cell_index (EWeekView *self,
			     GtkWidget *cell_widget)
{
	gint ii;

	for (ii = 0; ii < 7; ii++) {
		if (GTK_WIDGET (self->day_cells[ii]) == cell_widget)
			return ii;
	}

	return -1;
}

static gint
e_week_view_day_index_for_slot (EWeekView *self,
				gint row,
				gint col)
{
	gint ii;

	for (ii = 0; ii < 7; ii++) {
		if (self->day_grid_row[ii] == row && self->day_grid_col[ii] == col)
			return ii;
	}

	return -1;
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
e_week_view_add_dnd_event (GPtrArray *dnd_events,
			   ECalClient *client,
			   ECalComponent *comp)
{
	DndEvent *dnd_event = g_new0 (DndEvent, 1);

	dnd_event->client = g_object_ref (client);
	dnd_event->comp = g_object_ref (comp);

	g_ptr_array_add (dnd_events, dnd_event);
}

static gboolean
e_week_view_dnd_events_any_readonly (GPtrArray *dnd_events)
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
e_week_view_dnd_events_get_common_client (GPtrArray *dnd_events)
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
e_week_view_collect_dnd_events (EWeekView *self,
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

		e_week_view_add_dnd_event (dnd_events, client, comp);

		g_hash_table_iter_init (&iter, self->known_components);

		while (g_hash_table_iter_next (&iter, NULL, &value)) {
			KnownComponent *known = value;
			ECalendarViewSelectionData *known_key;

			known_key = e_calendar_view_selection_data_new (known->client, e_cal_component_get_icalcomponent (known->comp));

			if (!e_calendar_view_selection_data_equal (known_key, key) &&
			    g_hash_table_contains (self->selected_events, known_key))
				e_week_view_add_dnd_event (dnd_events, known->client, known->comp);

			e_calendar_view_selection_data_free (known_key);
		}
	}

	if (dnd_events->len == 0)
		e_week_view_add_dnd_event (dnd_events, client, comp);

	e_calendar_view_selection_data_free (key);

	return dnd_events;
}

static void
e_week_view_stop_dnd_preview (EWeekView *self)
{
	if (self->dnd_preview_day >= 0 && self->day_cells[self->dnd_preview_day])
		e_week_view_day_cell_stop_dnd_preview (self->day_cells[self->dnd_preview_day]);

	if (self->dnd_preview_day >= 0 && self->dnd_widget && self->dnd_from_day >= 0 && self->day_cells[self->dnd_from_day])
		e_week_view_day_cell_set_component_hidden (self->day_cells[self->dnd_from_day], self->dnd_widget, FALSE);

	self->dnd_preview_day = -1;
}

static void
e_week_view_disarm_event_dnd (EWeekView *self)
{
	e_calendar_view_dnd_session_end (E_CALENDAR_VIEW (self));

	e_week_view_stop_dnd_preview (self);

	if (self->dnd_widget) {
		e_cal_component_widget_set_dragging (self->dnd_widget, FALSE);
		gtk_widget_set_has_tooltip (GTK_WIDGET (self->dnd_widget), TRUE);

		g_object_remove_weak_pointer (G_OBJECT (self->dnd_widget), (gpointer *) &self->dnd_widget);
		self->dnd_widget = NULL;
	}

	g_clear_pointer (&self->dnd_events, g_ptr_array_unref);

	self->dnd_from_day = -1;
	self->dnd_started = FALSE;
	self->dnd_foreign = FALSE;
	self->dnd_edit_candidate = FALSE;
}

static void
e_week_view_dnd_adopt_foreign (EWeekView *self)
{
	GPtrArray *events;
	time_t from_time = 0;

	events = e_calendar_view_dnd_session_ref_foreign_events (E_CALENDAR_VIEW (self), &from_time);

	if (!events) {
		if (self->dnd_foreign)
			e_week_view_disarm_event_dnd (self);
		return;
	}

	if (self->dnd_foreign && self->dnd_events == events) {
		g_ptr_array_unref (events);
		return;
	}

	e_week_view_disarm_event_dnd (self);

	self->dnd_events = events;
	self->dnd_foreign = TRUE;
	self->dnd_foreign_from_time = from_time;
}

static gint
e_week_view_dnd_get_diff_days (EWeekView *self,
			       gint target_index)
{
	if (!self->dnd_foreign)
		return target_index - self->dnd_from_day;

	return (gint) lround ((gdouble) (self->day_starts[target_index] - self->dnd_foreign_from_time) / (24.0 * 60.0 * 60.0));
}

static void
e_week_view_arm_event_dnd (EWeekView *self,
			   ECalComponentWidget *comp_widget,
			   ECalClient *client,
			   ECalComponent *comp,
			   gint day_index,
			   GdkEventButton *event)
{
	e_week_view_disarm_event_dnd (self);

	self->dnd_press_x = (gint) event->x;
	self->dnd_press_y = (gint) event->y;
	self->dnd_from_day = day_index;

	self->dnd_widget = comp_widget;
	g_object_add_weak_pointer (G_OBJECT (comp_widget), (gpointer *) &self->dnd_widget);

	self->dnd_events = e_week_view_collect_dnd_events (self, client, comp);
}

static void
e_week_view_begin_event_dnd (EWeekView *self,
			     GtkWidget *widget,
			     GdkEventMotion *event)
{
	GtkTargetList *target_list;
	GdkDragAction actions;

	e_calendar_view_cancel_pending_editing (E_CALENDAR_VIEW (self));

	self->dnd_started = TRUE;

	actions = e_week_view_dnd_events_any_readonly (self->dnd_events) ?
		GDK_ACTION_COPY : (GDK_ACTION_COPY | GDK_ACTION_MOVE);

	target_list = gtk_target_list_new (dnd_target_table, G_N_ELEMENTS (dnd_target_table));

	if (e_week_view_dnd_events_get_common_client (self->dnd_events))
		e_target_list_add_calendar_targets (target_list, 1);

	e_calendar_view_dnd_session_begin (E_CALENDAR_VIEW (self), self->dnd_events, self->day_starts[self->dnd_from_day]);

	gtk_drag_begin_with_coordinates (widget, target_list, actions, 1, (GdkEvent *) event, -1, -1);

	gtk_target_list_unref (target_list);

	if (self->dnd_widget) {
		e_cal_component_widget_set_dragging (self->dnd_widget, TRUE);
		gtk_widget_set_has_tooltip (GTK_WIDGET (self->dnd_widget), FALSE);
	}
}

static gboolean
e_week_view_dnd_target_can_drop (EWeekView *self,
				 gint target_index)
{
	return target_index >= 0 && self->dnd_events && self->dnd_events->len > 0 &&
		target_index != self->dnd_from_day &&
		!e_week_view_dnd_events_any_readonly (self->dnd_events);
}

static GdkDragAction
e_week_view_dnd_pick_action (GtkWidget *widget,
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

static gint
e_week_view_dnd_get_target_index (EWeekView *self,
				  GtkWidget *grid,
				  gint xx,
				  gint yy)
{
	gint ii;

	for (ii = 0; ii < 7; ii++) {
		GtkWidget *cell_widget = GTK_WIDGET (self->day_cells[ii]);
		gint cell_x, cell_y;

		if (!cell_widget ||
		    !gtk_widget_translate_coordinates (cell_widget, grid, 0, 0, &cell_x, &cell_y))
			continue;

		if (xx >= cell_x && xx < cell_x + gtk_widget_get_allocated_width (cell_widget) + E_WEEK_VIEW_DND_GAP_TOLERANCE &&
		    yy >= cell_y && yy < cell_y + gtk_widget_get_allocated_height (cell_widget) + E_WEEK_VIEW_DND_GAP_TOLERANCE)
			return ii;
	}

	return -1;
}

static gboolean
e_week_view_day_cell_drag_motion_cb (GtkWidget *widget,
				     GdkDragContext *context,
				     gint xx,
				     gint yy,
				     guint drag_time,
				     gpointer user_data)
{
	EWeekView *self = user_data;
	gint target_index;
	gboolean can_drop;

	e_week_view_dnd_adopt_foreign (self);

	if (!self->dnd_events && e_calendar_view_drag_target_is_calendar (widget, context)) {
		gdk_drag_status (context, GDK_ACTION_COPY, drag_time);
		return TRUE;
	}

	target_index = e_week_view_dnd_get_target_index (self, widget, xx, yy);
	can_drop = e_week_view_dnd_target_can_drop (self, target_index);

	gdk_drag_status (context, can_drop ? e_week_view_dnd_pick_action (widget, context) : 0, drag_time);

	if (can_drop) {
		if (self->dnd_preview_day != target_index) {
			DndEvent *dnd_event = g_ptr_array_index (self->dnd_events, 0);
			ECalComponentDateTime *dtstart = e_cal_component_get_dtstart (dnd_event->comp);
			gboolean show_time = dtstart && e_cal_component_datetime_get_value (dtstart) &&
				!i_cal_time_is_date (e_cal_component_datetime_get_value (dtstart));

			e_week_view_stop_dnd_preview (self);
			e_week_view_day_cell_set_dnd_preview (self->day_cells[target_index], dnd_event->client, dnd_event->comp, show_time);
			self->dnd_preview_day = target_index;

			if (self->dnd_widget && self->day_cells[self->dnd_from_day])
				e_week_view_day_cell_set_component_hidden (self->day_cells[self->dnd_from_day], self->dnd_widget, TRUE);

			e_cal_component_datetime_free (dtstart);
		}
	} else {
		e_week_view_stop_dnd_preview (self);
	}

	return TRUE;
}

static void
e_week_view_day_cell_drag_leave_cb (GtkWidget *widget,
				    GdkDragContext *context,
				    guint drag_time,
				    gpointer user_data)
{
	EWeekView *self = user_data;

	if (self->dnd_foreign)
		e_week_view_disarm_event_dnd (self);
	else
		e_week_view_stop_dnd_preview (self);
}

static gboolean
e_week_view_day_cell_drag_drop_cb (GtkWidget *widget,
				   GdkDragContext *context,
				   gint xx,
				   gint yy,
				   guint drag_time,
				   gpointer user_data)
{
	EWeekView *self = user_data;
	gint target_index;
	gboolean can_drop;

	e_week_view_dnd_adopt_foreign (self);

	if (!self->dnd_events)
		return FALSE;

	target_index = e_week_view_dnd_get_target_index (self, widget, xx, yy);
	can_drop = e_week_view_dnd_target_can_drop (self, target_index);

	e_week_view_stop_dnd_preview (self);

	if (can_drop) {
		ECalModel *model = e_calendar_view_get_model (E_CALENDAR_VIEW (self));
		GtkWidget *toplevel = gtk_widget_get_toplevel (widget);
		GtkWindow *parent = GTK_IS_WINDOW (toplevel) ? GTK_WINDOW (toplevel) : NULL;
		gboolean is_move = gdk_drag_context_get_selected_action (context) == GDK_ACTION_MOVE;
		gint diff_days = e_week_view_dnd_get_diff_days (self, target_index);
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
		e_week_view_disarm_event_dnd (self);

	gtk_drag_finish (context, can_drop, FALSE, drag_time);

	return TRUE;
}

static void
e_week_view_day_cell_drag_end_cb (GtkWidget *widget,
				  GdkDragContext *context,
				  gpointer user_data)
{
	EWeekView *self = user_data;

	e_week_view_disarm_event_dnd (self);
}

static void
e_week_view_day_cell_drag_data_get_cb (GtkWidget *widget,
				       GdkDragContext *context,
				       GtkSelectionData *selection_data,
				       guint info,
				       guint drag_time,
				       gpointer user_data)
{
	EWeekView *self = user_data;
	ECalClient *client;
	ICalComponent *vcal;
	gchar *comp_str;
	guint ii;

	if (info != 1 || !self->dnd_events || self->dnd_events->len == 0)
		return;

	client = e_week_view_dnd_events_get_common_client (self->dnd_events);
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

static ECalComponentWidget *
e_week_view_find_type_ahead_widget (EWeekView *self,
				    ECalClient *client,
				    const gchar *uid)
{
	ECalComponentWidget *widget = NULL;
	gint ii;

	for (ii = 0; ii < 7 && !widget; ii++) {
		widget = e_week_view_day_cell_find_component_widget (self->day_cells[ii], client, uid, NULL);
	}

	return widget;
}

typedef struct _EWeekViewTypeAhead {
	GWeakRef view;
	GdkEventKey *key_event;
	ECalClient *client;
	gchar *uid;
	gboolean tried_fallback;
	gboolean committed;
} EWeekViewTypeAhead;

static void
e_week_view_type_ahead_free (gpointer ptr)
{
	EWeekViewTypeAhead *tad = ptr;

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
e_week_view_type_ahead_remove (EWeekViewTypeAhead *tad)
{
	EWeekView *self = g_weak_ref_get (&tad->view);

	if (!self)
		return;

	if (tad->client && tad->uid)
		e_week_view_component_removed (E_CAL_DATA_MODEL_SUBSCRIBER (self), tad->client, tad->uid, NULL);

	g_object_unref (self);
}

static void
e_week_view_type_ahead_editing_stopped_cb (ECalComponentWidget *widget,
					   gpointer user_data)
{
	ECalComponent *comp = e_cal_component_widget_get_component (widget);
	EWeekViewTypeAhead *tad = comp ? g_object_get_data (G_OBJECT (comp), "e-week-view-type-ahead") : NULL;

	if (tad && !tad->committed)
		e_week_view_type_ahead_remove (tad);
}

static void
e_week_view_type_ahead_finish_saving (gpointer user_data)
{
	EWeekViewTypeAhead *tad = user_data;
	EWeekView *self = g_weak_ref_get (&tad->view);
	GtkWidget *toplevel;

	e_week_view_type_ahead_remove (tad);
	e_week_view_type_ahead_free (tad);

	if (!self)
		return;

	toplevel = gtk_widget_get_toplevel (GTK_WIDGET (self));

	if (GTK_IS_WINDOW (toplevel) && gtk_window_has_toplevel_focus (GTK_WINDOW (toplevel)) &&
	    !gtk_window_get_focus (GTK_WINDOW (toplevel)))
		gtk_widget_grab_focus (GTK_WIDGET (self));

	g_object_unref (self);
}

static void
e_week_view_type_ahead_default_component_cb (ECalModel *model,
					     ECalClient *client,
					     ICalComponent *default_component,
					     gpointer user_data)
{
	EWeekViewTypeAhead *tad = user_data;
	EWeekView *self = g_weak_ref_get (&tad->view);
	ECalComponent *comp;
	ECalComponentDateTime *dt;
	ICalTimezone *zone;
	ECalComponentWidget *widget;
	GdkEventKey *key_event;
	time_t start_tt = 0, end_tt = 0;
	gint ii;

	if (!self) {
		e_week_view_type_ahead_free (tad);
		return;
	}

	if (!tad->tried_fallback && e_client_is_readonly (E_CLIENT (client))) {
		tad->tried_fallback = TRUE;

		e_cal_ops_get_default_component (model, NULL, TRUE,
			e_week_view_type_ahead_default_component_cb, tad, NULL);
		g_object_unref (self);
		return;
	}

	if (!e_calendar_view_get_selected_time_range (E_CALENDAR_VIEW (self), &start_tt, &end_tt)) {
		g_object_unref (self);
		e_week_view_type_ahead_free (tad);
		return;
	}

	comp = e_cal_component_new_from_icalcomponent (i_cal_component_clone (default_component));
	if (!comp) {
		g_object_unref (self);
		e_week_view_type_ahead_free (tad);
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

	g_object_set_data_full (G_OBJECT (comp), "e-week-view-type-ahead", tad, e_week_view_type_ahead_free);

	e_week_view_track_component (self, client, comp);

	widget = e_week_view_find_type_ahead_widget (self, client, tad->uid);

	if (!widget) {
		e_week_view_type_ahead_remove (tad);
		g_object_unref (comp);
		g_object_unref (self);
		return;
	}

	for (ii = 0; ii < 7; ii++) {
		e_week_view_day_cell_pin_component (self->day_cells[ii], client, tad->uid, NULL);
	}

	g_signal_connect_object (widget, "editing-stopped",
		G_CALLBACK (e_week_view_type_ahead_editing_stopped_cb), self, 0);

	key_event = tad->key_event;
	tad->key_event = NULL;

	if (!e_cal_component_widget_begin_editing_with_key_event (widget, key_event))
		e_week_view_type_ahead_remove (tad);

	gdk_event_free ((GdkEvent *) key_event);
	g_object_unref (comp);
	g_object_unref (self);
}

static void
e_week_view_begin_type_ahead_new_event (EWeekView *self,
					GdkEventKey *event)
{
	ECalModel *model = e_calendar_view_get_model (E_CALENDAR_VIEW (self));
	EWeekViewTypeAhead *tad;

	tad = g_new0 (EWeekViewTypeAhead, 1);
	g_weak_ref_init (&tad->view, self);
	tad->key_event = (GdkEventKey *) gdk_event_copy ((GdkEvent *) event);

	e_cal_ops_get_default_component (model, e_cal_model_get_default_source_uid (model), TRUE,
		e_week_view_type_ahead_default_component_cb, tad, NULL);
}

static gboolean
e_week_view_is_type_ahead_key (EWeekView *self,
			       GdkEventKey *event)
{
	return e_calendar_view_get_allow_direct_summary_edit (E_CALENDAR_VIEW (self)) &&
		(event->state & (GDK_CONTROL_MASK | GDK_MOD1_MASK)) == 0 &&
		g_unichar_isprint (gdk_keyval_to_unicode (event->keyval)) &&
		self->has_selection &&
		g_hash_table_size (self->selected_events) == 0;
}

static void
e_week_view_day_cell_summary_edited_cb (EWeekViewDayCell *cell,
					ECalClient *client,
					ECalComponent *comp,
					const gchar *new_summary,
					gpointer user_data)
{
	EWeekView *self = user_data;
	EWeekViewTypeAhead *tad = g_object_get_data (G_OBJECT (comp), "e-week-view-type-ahead");

	if (tad) {
		ECalModel *model = e_calendar_view_get_model (E_CALENDAR_VIEW (self));
		ICalComponent *icomp = e_cal_component_get_icalcomponent (comp);
		ECalComponentWidget *widget;

		tad->committed = TRUE;

		i_cal_component_take_property (icomp, i_cal_property_new_summary (new_summary));

		widget = e_week_view_find_type_ahead_widget (self, client, tad->uid);
		if (widget)
			e_cal_component_widget_set_saving (widget, TRUE);

		e_cal_ops_create_component (model, client, icomp, NULL, g_object_steal_data (G_OBJECT (comp), "e-week-view-type-ahead"), e_week_view_type_ahead_finish_saving);

		return;
	}

	e_calendar_view_commit_summary_edit (E_CALENDAR_VIEW (self), client, comp, new_summary);
}

static gboolean
e_week_view_day_cell_button_press_cb (GtkWidget *widget,
				      GdkEventButton *event,
				      gpointer user_data)
{
	EWeekView *self = user_data;
	ECalComponentWidget *comp_widget;
	gint day_index;

	if (event->button != GDK_BUTTON_PRIMARY && event->button != GDK_BUTTON_SECONDARY)
		return GDK_EVENT_PROPAGATE;

	day_index = e_week_view_find_cell_index (self, widget);
	if (day_index < 0)
		return GDK_EVENT_PROPAGATE;

	comp_widget = e_week_view_day_cell_find_component_widget_at (E_WEEK_VIEW_DAY_CELL (widget), (gint) event->x, (gint) event->y);

	if (comp_widget && e_cal_component_widget_is_editing (comp_widget))
		return GDK_EVENT_PROPAGATE;

	e_calendar_view_cancel_pending_editing (E_CALENDAR_VIEW (self));

	if (event->type == GDK_BUTTON_PRESS && gdk_event_triggers_context_menu ((GdkEvent *) event)) {
		gtk_widget_grab_focus (widget);

		if (comp_widget) {
			e_week_view_right_click_select_event (self,
				e_cal_component_widget_get_client (comp_widget),
				e_cal_component_widget_get_component (comp_widget));
		} else {
			gboolean inside_selection = self->has_selection &&
				day_index >= MIN (self->anchor_day, self->cursor_day) &&
				day_index <= MAX (self->anchor_day, self->cursor_day);

			e_week_view_clear_event_selection (self);

			if (!inside_selection)
				e_week_view_set_selected_day_range (self, day_index, day_index);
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

			e_week_view_arm_event_dnd (self, comp_widget, client, comp, day_index, event);
			self->dnd_edit_candidate = edit_candidate;
			e_week_view_click_select_event (self, client, comp, event->state);
			gtk_widget_grab_focus (GTK_WIDGET (comp_widget));
		}

		return GDK_EVENT_STOP;
	}

	gtk_widget_grab_focus (widget);
	e_week_view_clear_event_selection (self);

	if (event->type == GDK_2BUTTON_PRESS) {
		e_week_view_set_selected_day_range (self, day_index, day_index);
		e_calendar_view_new_appointment (E_CALENDAR_VIEW (self), E_NEW_APPOINTMENT_FLAG_NONE);
		return GDK_EVENT_STOP;
	}

	if (!((event->state & GDK_SHIFT_MASK) != 0 && self->has_selection))
		self->anchor_day = day_index;

	self->cursor_day = day_index;
	self->dragging = TRUE;

	e_week_view_set_selected_day_range (self, self->anchor_day, self->cursor_day);

	return GDK_EVENT_STOP;
}

static gboolean
e_week_view_day_cell_motion_notify_cb (GtkWidget *widget,
				       GdkEventMotion *event,
				       gpointer user_data)
{
	EWeekView *self = user_data;
	gint day_index;

	if (!self->dnd_started && self->dnd_events && self->dnd_widget &&
	    gtk_drag_check_threshold (widget, self->dnd_press_x, self->dnd_press_y, (gint) event->x, (gint) event->y)) {
		if (e_calendar_view_get_allow_event_dnd (E_CALENDAR_VIEW (self)) &&
		    !e_cal_component_widget_get_saving (self->dnd_widget))
			e_week_view_begin_event_dnd (self, widget, event);
		else
			e_week_view_disarm_event_dnd (self);

		return GDK_EVENT_STOP;
	}

	if (!self->dragging)
		return GDK_EVENT_PROPAGATE;

	day_index = e_week_view_day_index_at_point (self, widget, event->x, event->y);
	if (day_index < 0 || day_index == self->cursor_day)
		return GDK_EVENT_STOP;

	self->cursor_day = day_index;

	e_week_view_set_selected_day_range (self, self->anchor_day, self->cursor_day);

	return GDK_EVENT_STOP;
}

static gboolean
e_week_view_day_cell_button_release_cb (GtkWidget *widget,
					GdkEventButton *event,
					gpointer user_data)
{
	EWeekView *self = user_data;

	if (!self->dnd_started && self->dnd_edit_candidate && self->dnd_widget &&
	    event->button == GDK_BUTTON_PRIMARY)
		e_calendar_view_arm_begin_editing (E_CALENDAR_VIEW (self), self->dnd_widget);

	e_week_view_disarm_event_dnd (self);

	if (event->button != GDK_BUTTON_PRIMARY || !self->dragging)
		return GDK_EVENT_PROPAGATE;

	self->dragging = FALSE;

	return GDK_EVENT_STOP;
}

static gboolean
e_week_view_day_cell_key_press_cb (GtkWidget *widget,
				   GdkEventKey *event,
				   gpointer user_data)
{
	EWeekView *self = user_data;
	ICalTimezone *zone;
	gint day_index, target_row, target_col, target_index;
	gboolean extend;

	day_index = e_week_view_find_cell_index (self, widget);
	if (day_index < 0)
		return GDK_EVENT_PROPAGATE;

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
			e_week_view_set_selected_day_range (self, day_index, day_index);
			e_calendar_view_new_appointment (E_CALENDAR_VIEW (self), E_NEW_APPOINTMENT_FLAG_NONE);
		}

		return GDK_EVENT_STOP;
	}

	if (event->keyval == GDK_KEY_Page_Up || event->keyval == GDK_KEY_KP_Page_Up ||
	    event->keyval == GDK_KEY_Page_Down || event->keyval == GDK_KEY_KP_Page_Down) {
		gint sign = (event->keyval == GDK_KEY_Page_Up || event->keyval == GDK_KEY_KP_Page_Up) ? -1 : 1;

		zone = e_calendar_view_get_timezone (E_CALENDAR_VIEW (self));
		e_week_view_set_visible_start (self, time_add_day_with_zone (self->day_starts[0], sign * 7, zone));

		return GDK_EVENT_STOP;
	}

	target_row = self->day_grid_row[day_index];
	target_col = self->day_grid_col[day_index];

	switch (event->keyval) {
	case GDK_KEY_Up:
	case GDK_KEY_KP_Up:
		if (day_index == self->compressed_pair_first + 1)
			target_index = self->compressed_pair_first;
		else
			target_index = e_week_view_day_index_for_slot (self, target_row - 1, target_col);
		break;
	case GDK_KEY_Down:
	case GDK_KEY_KP_Down:
		if (day_index == self->compressed_pair_first)
			target_index = self->compressed_pair_first + 1;
		else
			target_index = e_week_view_day_index_for_slot (self, target_row + 1, target_col);
		break;
	case GDK_KEY_Left:
	case GDK_KEY_KP_Left:
		target_index = e_week_view_day_index_for_slot (self, target_row, target_col - 1);
		break;
	case GDK_KEY_Right:
	case GDK_KEY_KP_Right:
		target_index = e_week_view_day_index_for_slot (self, target_row, target_col + 1);
		break;
	default:
		if (!e_week_view_is_type_ahead_key (self, event))
			return GDK_EVENT_PROPAGATE;

		e_week_view_begin_type_ahead_new_event (self, event);

		return GDK_EVENT_STOP;
	}

	if (target_index < 0) {
		gboolean going_up = event->keyval == GDK_KEY_Up || event->keyval == GDK_KEY_KP_Up;
		gboolean going_down = event->keyval == GDK_KEY_Down || event->keyval == GDK_KEY_KP_Down;
		gint best_row = going_up ? -1 : G_MAXINT;
		gint ii;

		if (!going_up && !going_down)
			return GDK_EVENT_STOP;

		zone = e_calendar_view_get_timezone (E_CALENDAR_VIEW (self));
		e_week_view_set_visible_start (self, time_add_day_with_zone (self->day_starts[0], going_up ? -7 : 7, zone));

		target_index = 0;

		for (ii = 0; ii < 7; ii++) {
			if (self->day_grid_col[ii] != target_col)
				continue;

			if ((going_up && self->day_grid_row[ii] >= best_row) ||
			    (going_down && self->day_grid_row[ii] < best_row)) {
				best_row = self->day_grid_row[ii];
				target_index = ii;
			}
		}

		self->anchor_day = target_index;
		self->cursor_day = target_index;

		e_week_view_set_selected_day_range (self, target_index, target_index);

		gtk_widget_grab_focus (GTK_WIDGET (self->day_cells[target_index]));

		return GDK_EVENT_STOP;
	}

	extend = (event->state & GDK_SHIFT_MASK) != 0;

	if (!extend || !self->has_selection)
		self->anchor_day = target_index;

	self->cursor_day = target_index;

	e_week_view_set_selected_day_range (self, self->anchor_day, self->cursor_day);

	gtk_widget_grab_focus (GTK_WIDGET (self->day_cells[target_index]));

	return GDK_EVENT_STOP;
}

static gboolean
e_week_view_day_cell_popup_menu_cb (GtkWidget *widget,
				    gpointer user_data)
{
	EWeekView *self = user_data;

	e_calendar_view_popup_event (E_CALENDAR_VIEW (self), NULL);

	return TRUE;
}

static void
e_week_view_day_cell_switch_to_day_view_cb (EWeekViewDayCell *cell,
					    gpointer user_data)
{
	EWeekView *self = user_data;

	e_calendar_view_move_view_range (E_CALENDAR_VIEW (self),
		E_CALENDAR_VIEW_MOVE_TO_EXACT_DAY,
		e_week_view_day_cell_get_day_start (cell));
}

static gboolean
week_view_get_visible_time_range (ECalendarView *cal_view,
				  time_t *start_time,
				  time_t *end_time)
{
	EWeekView *self = E_WEEK_VIEW (cal_view);

	if (start_time)
		*start_time = self->day_starts[0];
	if (end_time)
		*end_time = self->day_ends[6];

	return TRUE;
}

static void
week_view_precalc_visible_time_range (ECalendarView *cal_view,
				      time_t in_start_time,
				      time_t in_end_time,
				      time_t *out_start_time,
				      time_t *out_end_time)
{
	EWeekView *self = E_WEEK_VIEW (cal_view);
	ICalTimezone *zone = e_calendar_view_get_timezone (cal_view);
	time_t week_start;

	week_start = e_week_view_calc_week_start (self, in_start_time, zone);

	if (out_start_time)
		*out_start_time = week_start;

	if (out_end_time)
		*out_end_time = time_add_day_with_zone (week_start, 7, zone);
}

static void
week_view_update_query (ECalendarView *cal_view)
{
	e_week_view_rebuild (E_WEEK_VIEW (cal_view));
}

static gchar *
week_view_get_description_text (ECalendarView *cal_view)
{
	EWeekView *self = E_WEEK_VIEW (cal_view);
	ICalTimezone *zone = e_calendar_view_get_timezone (cal_view);
	ICalTime *tt;
	struct tm start_tm, end_tm;
	gchar start_buffer[128], end_buffer[128];

	tt = i_cal_time_new_from_timet_with_zone (self->day_starts[0], FALSE, zone);
	start_tm = e_cal_util_icaltime_to_tm (tt);
	g_clear_object (&tt);

	e_utf8_strftime (start_buffer, sizeof (start_buffer), _("%A %d %B %Y"), &start_tm);

	tt = i_cal_time_new_from_timet_with_zone (self->day_ends[6] - 1, FALSE, zone);
	end_tm = e_cal_util_icaltime_to_tm (tt);
	g_clear_object (&tt);

	e_utf8_strftime (end_buffer, sizeof (end_buffer), _("%A %d %B %Y"), &end_tm);

	return g_strdup_printf ("%s - %s", start_buffer, end_buffer);
}

static void
week_view_set_selected_time_range (ECalendarView *cal_view,
				   time_t start_time,
				   time_t end_time)
{
	EWeekView *self = E_WEEK_VIEW (cal_view);
	gint start_day = 0, end_day = 0, ii;

	if (end_time <= start_time)
		end_time = start_time + 1;

	for (ii = 0; ii < 7; ii++) {
		if (start_time >= self->day_starts[ii])
			start_day = ii;
		if (end_time - 1 >= self->day_starts[ii])
			end_day = ii;
	}

	e_week_view_set_selected_day_range (self, start_day, end_day);
}

static gboolean
week_view_get_selected_time_range (ECalendarView *cal_view,
				   time_t *start_time,
				   time_t *end_time)
{
	EWeekView *self = E_WEEK_VIEW (cal_view);

	if (g_hash_table_size (self->selected_events) > 0) {
		GHashTableIter iter;
		gpointer key;
		time_t oldest_start = 0, newest_end = 0;
		gboolean have_start = FALSE, have_end = FALSE;

		g_hash_table_iter_init (&iter, self->selected_events);

		while (g_hash_table_iter_next (&iter, &key, NULL)) {
			ECalendarViewSelectionData *sel_data = key;
			ECalComponent *comp;
			ECalComponentDateTime *dt;
			ICalTimezone *zone;

			comp = e_cal_component_new ();
			e_cal_component_set_icalcomponent (comp, i_cal_component_clone (sel_data->icalcomp));

			dt = e_cal_component_get_dtstart (comp);
			if (dt) {
				time_t event_start;

				zone = e_cal_component_datetime_get_tzid (dt) ?
					i_cal_component_get_timezone (e_cal_component_get_icalcomponent (comp),
						e_cal_component_datetime_get_tzid (dt)) : NULL;
				event_start = i_cal_time_as_timet_with_zone (e_cal_component_datetime_get_value (dt), zone);

				if (!have_start || event_start < oldest_start)
					oldest_start = event_start;

				have_start = TRUE;

				e_cal_component_datetime_free (dt);
			}

			dt = e_cal_component_get_dtend (comp);
			if (dt) {
				time_t event_end;

				zone = e_cal_component_datetime_get_tzid (dt) ?
					i_cal_component_get_timezone (e_cal_component_get_icalcomponent (comp),
						e_cal_component_datetime_get_tzid (dt)) : NULL;
				event_end = i_cal_time_as_timet_with_zone (e_cal_component_datetime_get_value (dt), zone);

				if (!have_end || event_end > newest_end)
					newest_end = event_end;

				have_end = TRUE;

				e_cal_component_datetime_free (dt);
			}

			g_object_unref (comp);
		}

		if (start_time)
			*start_time = have_start ? CLAMP (oldest_start, self->day_starts[0], self->day_ends[6]) : self->day_starts[0];
		if (end_time)
			*end_time = have_end ? CLAMP (newest_end, self->day_starts[0], self->day_ends[6]) : self->day_ends[6];

		return TRUE;
	}

	if (!self->has_selection)
		return FALSE;

	if (start_time)
		*start_time = self->day_starts[MIN (self->anchor_day, self->cursor_day)];
	if (end_time)
		*end_time = self->day_ends[MAX (self->anchor_day, self->cursor_day)];

	return TRUE;
}

static GSList *
week_view_get_selected_events (ECalendarView *cal_view)
{
	EWeekView *self = E_WEEK_VIEW (cal_view);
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
week_view_paste_text (ECalendarView *cal_view)
{
}

static void
week_view_select_all (ECalendarView *cal_view)
{
}

static void
e_week_view_model_notify_cb (GObject *model,
			     GParamSpec *pspec,
			     gpointer user_data)
{
	EWeekView *self = user_data;

	if (g_str_has_prefix (g_param_spec_get_name (pspec), "work-day"))
		e_week_view_update_day_colors (self);
}

static void
e_week_view_model_timezone_changed_cb (GObject *model,
				       GParamSpec *pspec,
				       gpointer user_data)
{
	EWeekView *self = E_WEEK_VIEW (user_data);

	e_week_view_set_visible_start (self, self->requested_start_time);
}

static void
e_week_view_today_background_color_changed_cb (GObject *object,
					       GParamSpec *pspec,
					       gpointer user_data)
{
	e_week_view_update_day_colors (E_WEEK_VIEW (object));
}

static void
e_week_view_recompute_header_widths (EWeekView *self)
{
	PangoLayout *layout;
	gint day_width = 0, abbr_day_width = 0;
	gint month_width = 0, abbr_month_width = 0;
	gint digit_width, space_width;
	gint pixel_width;
	GDateWeekday wd;
	GDateMonth mn;

	layout = gtk_widget_create_pango_layout (GTK_WIDGET (self), NULL);

	for (wd = G_DATE_MONDAY; wd <= G_DATE_SUNDAY; wd++) {
		pango_layout_set_text (layout, e_get_weekday_name (wd, FALSE), -1);
		pango_layout_get_pixel_size (layout, &pixel_width, NULL);
		day_width = MAX (day_width, pixel_width);

		pango_layout_set_text (layout, e_get_weekday_name (wd, TRUE), -1);
		pango_layout_get_pixel_size (layout, &pixel_width, NULL);
		abbr_day_width = MAX (abbr_day_width, pixel_width);
	}

	for (mn = G_DATE_JANUARY; mn <= G_DATE_DECEMBER; mn++) {
		pango_layout_set_text (layout, e_get_month_name (mn, FALSE), -1);
		pango_layout_get_pixel_size (layout, &pixel_width, NULL);
		month_width = MAX (month_width, pixel_width);

		pango_layout_set_text (layout, e_get_month_name (mn, TRUE), -1);
		pango_layout_get_pixel_size (layout, &pixel_width, NULL);
		abbr_month_width = MAX (abbr_month_width, pixel_width);
	}

	pango_layout_set_text (layout, "00", -1);
	pango_layout_get_pixel_size (layout, &digit_width, NULL);

	pango_layout_set_text (layout, " ", -1);
	pango_layout_get_pixel_size (layout, &space_width, NULL);

	g_object_unref (layout);

	self->header_format_widths[E_WEEK_VIEW_DAY_CELL_HEADER_FULL] =
		day_width + space_width + digit_width + space_width + month_width + 2 * E_WEEK_VIEW_DAY_CELL_HEADER_MARGIN;
	self->header_format_widths[E_WEEK_VIEW_DAY_CELL_HEADER_ABBREVIATED] =
		abbr_day_width + space_width + digit_width + space_width + abbr_month_width + 2 * E_WEEK_VIEW_DAY_CELL_HEADER_MARGIN;
	self->header_format_widths[E_WEEK_VIEW_DAY_CELL_HEADER_SHORT] =
		digit_width + space_width + abbr_month_width + 2 * E_WEEK_VIEW_DAY_CELL_HEADER_MARGIN;

	self->week_number_width = digit_width + E_WEEK_VIEW_DAY_CELL_HEADER_MARGIN;

	self->header_format_widths_valid = TRUE;
}

static void
e_week_view_update_header_formats (EWeekView *self,
				   gint available_width)
{
	EWeekViewDayCellHeaderFormat format;
	gint effective_width;
	gint ii;

	effective_width = available_width;

	if (self->show_week_numbers)
		effective_width -= self->week_number_width;

	if (effective_width == self->header_last_width)
		return;

	/* Growing while already at the full format never needs a change. */
	if (effective_width > self->header_last_width &&
	    self->header_last_width >= 0 &&
	    self->header_format == E_WEEK_VIEW_DAY_CELL_HEADER_FULL)
		return;

	self->header_last_width = effective_width;

	if (self->header_format_widths[E_WEEK_VIEW_DAY_CELL_HEADER_FULL] <= effective_width)
		format = E_WEEK_VIEW_DAY_CELL_HEADER_FULL;
	else if (self->header_format_widths[E_WEEK_VIEW_DAY_CELL_HEADER_ABBREVIATED] <= effective_width)
		format = E_WEEK_VIEW_DAY_CELL_HEADER_ABBREVIATED;
	else
		format = E_WEEK_VIEW_DAY_CELL_HEADER_SHORT;

	if (self->header_format == format)
		return;

	self->header_format = format;

	for (ii = 0; ii < 7; ii++) {
		if (self->day_cells[ii])
			e_week_view_day_cell_set_header_format (self->day_cells[ii], format);
	}
}

static void
e_week_view_size_allocate (GtkWidget *widget,
			   GtkAllocation *allocation)
{
	EWeekView *self = E_WEEK_VIEW (widget);

	GTK_WIDGET_CLASS (e_week_view_parent_class)->size_allocate (widget, allocation);

	if (!self->day_cells[0])
		return;

	if (!self->header_format_widths_valid)
		e_week_view_recompute_header_widths (self);

	e_week_view_update_header_formats (self, gtk_widget_get_allocated_width (GTK_WIDGET (self->day_cells[0])));
}

static void
e_week_view_style_updated (GtkWidget *widget)
{
	EWeekView *self = E_WEEK_VIEW (widget);
	PangoFontDescription *font_desc;

	GTK_WIDGET_CLASS (e_week_view_parent_class)->style_updated (widget);

	e_week_view_update_day_colors (self);

	font_desc = pango_context_get_font_description (gtk_widget_get_pango_context (widget));

	if (self->header_font_desc && pango_font_description_equal (self->header_font_desc, font_desc))
		return;

	pango_font_description_free (self->header_font_desc);
	self->header_font_desc = pango_font_description_copy (font_desc);

	e_week_view_recompute_header_widths (self);

	self->header_last_width = -1;

	gtk_widget_queue_resize (widget);
}

static void
e_week_view_get_property (GObject *object,
			  guint prop_id,
			  GValue *value,
			  GParamSpec *pspec)
{
	EWeekView *self = E_WEEK_VIEW (object);

	switch (prop_id) {
		case PROP_DAYS_LEFT_TO_RIGHT:
			g_value_set_boolean (value, self->days_left_to_right);
			break;
		case PROP_SHOW_EVENT_END_TIMES:
			g_value_set_boolean (value, self->show_event_end_times);
			break;
		case PROP_SHOW_WEEK_NUMBERS:
			g_value_set_boolean (value, self->show_week_numbers);
			break;
		case PROP_IS_EDITING:
			g_value_set_boolean (value, FALSE);
			break;
		default:
			G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
			break;
	}
}

static void
e_week_view_set_property (GObject *object,
			  guint prop_id,
			  const GValue *value,
			  GParamSpec *pspec)
{
	EWeekView *self = E_WEEK_VIEW (object);

	switch (prop_id) {
		case PROP_DAYS_LEFT_TO_RIGHT:
			self->days_left_to_right = g_value_get_boolean (value);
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
				self->header_last_width = -1;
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
e_week_view_scrollbar_value_changed_cb (GtkAdjustment *adjustment,
					gpointer user_data)
{
	EWeekView *self = user_data;
	ICalTimezone *zone = e_calendar_view_get_timezone (E_CALENDAR_VIEW (self));

	self->requested_start_time = time_add_day_with_zone (self->base_start_time,
		((gint) gtk_adjustment_get_value (adjustment)) * 7, zone);

	e_week_view_rebuild (self);
	e_calendar_view_visible_time_range_changed (E_CALENDAR_VIEW (self));

	if (gtk_grab_get_current () != self->vscrollbar)
		e_week_view_scrollbar_recenter (self);
}

static void
e_week_view_scrollbar_recenter (EWeekView *self)
{
	GtkAdjustment *adjustment;

	if (!e_calendar_view_scrollbar_needs_recenter (GTK_SCROLLBAR (self->vscrollbar)))
		return;

	adjustment = gtk_range_get_adjustment (GTK_RANGE (self->vscrollbar));
	self->base_start_time = self->requested_start_time;

	g_signal_handlers_block_by_func (adjustment, e_week_view_scrollbar_value_changed_cb, self);
	gtk_adjustment_set_value (adjustment, 0);
	g_signal_handlers_unblock_by_func (adjustment, e_week_view_scrollbar_value_changed_cb, self);
}

static gboolean
e_week_view_scrollbar_button_release_cb (GtkWidget *widget,
					 GdkEventButton *event,
					 gpointer user_data)
{
	EWeekView *self = user_data;

	e_week_view_scrollbar_recenter (self);

	return GDK_EVENT_PROPAGATE;
}

static void
e_week_view_constructed (GObject *object)
{
	EWeekView *self = E_WEEK_VIEW (object);
	ECalModel *model;

	G_OBJECT_CLASS (e_week_view_parent_class)->constructed (object);

	model = e_calendar_view_get_model (E_CALENDAR_VIEW (self));

	g_signal_connect_object (model, "notify",
		G_CALLBACK (e_week_view_model_notify_cb), self, 0);
	g_signal_connect_object (model, "notify::timezone",
		G_CALLBACK (e_week_view_model_timezone_changed_cb), self, 0);
	g_signal_connect_object (self, "notify::today-background-color",
		G_CALLBACK (e_week_view_today_background_color_changed_cb), NULL, 0);

	e_week_view_set_visible_start (self, time (NULL));
}

static void
e_week_view_dispose (GObject *object)
{
	EWeekView *self = E_WEEK_VIEW (object);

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

	G_OBJECT_CLASS (e_week_view_parent_class)->dispose (object);
}

static void
e_week_view_grab_focus (GtkWidget *widget)
{
	EWeekView *self = E_WEEK_VIEW (widget);
	gint index = CLAMP (self->cursor_day, 0, 6);

	if (!self->day_cells[index] && index > 0)
		index--;

	if (self->day_cells[index])
		gtk_widget_grab_focus (GTK_WIDGET (self->day_cells[index]));
}

static void
e_week_view_class_init (EWeekViewClass *klass)
{
	GObjectClass *object_class;
	GtkWidgetClass *widget_class;
	ECalendarViewClass *view_class;

	object_class = G_OBJECT_CLASS (klass);
	object_class->constructed = e_week_view_constructed;
	object_class->dispose = e_week_view_dispose;
	object_class->set_property = e_week_view_set_property;
	object_class->get_property = e_week_view_get_property;

	widget_class = GTK_WIDGET_CLASS (klass);
	widget_class->size_allocate = e_week_view_size_allocate;
	widget_class->grab_focus = e_week_view_grab_focus;
	widget_class->style_updated = e_week_view_style_updated;

	view_class = E_CALENDAR_VIEW_CLASS (klass);
	view_class->get_selected_events = week_view_get_selected_events;
	view_class->get_selected_time_range = week_view_get_selected_time_range;
	view_class->set_selected_time_range = week_view_set_selected_time_range;
	view_class->get_visible_time_range = week_view_get_visible_time_range;
	view_class->precalc_visible_time_range = week_view_precalc_visible_time_range;
	view_class->update_query = week_view_update_query;
	view_class->paste_text = week_view_paste_text;
	view_class->get_description_text = week_view_get_description_text;
	view_class->select_all = week_view_select_all;

	properties[PROP_DAYS_LEFT_TO_RIGHT] = g_param_spec_boolean ("days-left-to-right", NULL, NULL,
		FALSE,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	properties[PROP_SHOW_EVENT_END_TIMES] = g_param_spec_boolean ("show-event-end-times", NULL, NULL,
		FALSE,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	/**
	 * EWeekView:show-week-numbers:
	 *
	 * Whether to show the ISO 8601 week number in the first day cell.
	 *
	 * Since: 3.64
	 **/
	properties[PROP_SHOW_WEEK_NUMBERS] = g_param_spec_boolean ("show-week-numbers", NULL, NULL,
		FALSE,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	g_object_class_install_property (object_class, PROP_DAYS_LEFT_TO_RIGHT, properties[PROP_DAYS_LEFT_TO_RIGHT]);

	g_object_class_install_property (object_class, PROP_SHOW_EVENT_END_TIMES, properties[PROP_SHOW_EVENT_END_TIMES]);

	g_object_class_install_property (object_class, PROP_SHOW_WEEK_NUMBERS, properties[PROP_SHOW_WEEK_NUMBERS]);

	g_object_class_override_property (object_class, PROP_IS_EDITING, "is-editing");
}

static void
e_week_view_init (EWeekView *self)
{
	GtkAdjustment *adjustment;

	self->days_left_to_right = FALSE;

	self->anchor_day = -1;
	self->cursor_day = -1;
	self->dnd_from_day = -1;
	self->dnd_preview_day = -1;

	self->header_last_width = -1;
	self->header_format = E_WEEK_VIEW_DAY_CELL_HEADER_FULL;

	self->selected_events = g_hash_table_new_full (e_calendar_view_selection_data_hash,
		e_calendar_view_selection_data_equal, e_calendar_view_selection_data_free, NULL);

	self->known_components = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, known_component_free);

	gtk_grid_set_row_homogeneous (GTK_GRID (self), FALSE);
	gtk_grid_set_column_homogeneous (GTK_GRID (self), FALSE);
	gtk_grid_set_row_spacing (GTK_GRID (self), 0);
	gtk_grid_set_column_spacing (GTK_GRID (self), 0);

	self->days_grid = gtk_grid_new ();
	g_signal_connect (self->days_grid, "drag-motion", G_CALLBACK (e_week_view_day_cell_drag_motion_cb), self);
	g_signal_connect (self->days_grid, "drag-leave", G_CALLBACK (e_week_view_day_cell_drag_leave_cb), self);
	g_signal_connect (self->days_grid, "drag-drop", G_CALLBACK (e_week_view_day_cell_drag_drop_cb), self);
	gtk_drag_dest_set (self->days_grid, GTK_DEST_DEFAULT_ALL,
		dnd_target_table, G_N_ELEMENTS (dnd_target_table),
		GDK_ACTION_COPY | GDK_ACTION_MOVE);
	e_calendar_view_add_calendar_drop_target (E_CALENDAR_VIEW (self), self->days_grid);
	gtk_grid_set_row_homogeneous (GTK_GRID (self->days_grid), TRUE);
	gtk_grid_set_column_homogeneous (GTK_GRID (self->days_grid), TRUE);
	g_object_set (self->days_grid,
		"visible", TRUE,
		"halign", GTK_ALIGN_FILL,
		"hexpand", TRUE,
		"valign", GTK_ALIGN_FILL,
		"vexpand", TRUE,
		NULL);

	self->days_slider = e_cal_view_slider_new (GTK_ORIENTATION_VERTICAL);
	g_object_set (self->days_slider,
		"visible", TRUE,
		"halign", GTK_ALIGN_FILL,
		"hexpand", TRUE,
		"valign", GTK_ALIGN_FILL,
		"vexpand", TRUE,
		NULL);
	gtk_container_add (GTK_CONTAINER (self->days_slider), self->days_grid);
	gtk_grid_attach (GTK_GRID (self), self->days_slider, 0, 0, 1, 1);

	adjustment = GTK_ADJUSTMENT (gtk_adjustment_new (0, -52, 53, 1, 1, 1));
	self->vscrollbar = gtk_scrollbar_new (GTK_ORIENTATION_VERTICAL, adjustment);
	g_object_set (self->vscrollbar,
		"visible", TRUE,
		"halign", GTK_ALIGN_END,
		"valign", GTK_ALIGN_FILL,
		"vexpand", TRUE,
		NULL);
	gtk_grid_attach (GTK_GRID (self), self->vscrollbar, 1, 0, 1, 1);
	e_calendar_view_setup_scrollbar_paging (GTK_SCROLLBAR (self->vscrollbar));

	g_signal_connect (adjustment, "value-changed", G_CALLBACK (e_week_view_scrollbar_value_changed_cb), self);
	g_signal_connect (self->vscrollbar, "button-release-event", G_CALLBACK (e_week_view_scrollbar_button_release_cb), self);

	gtk_widget_set_visible (GTK_WIDGET (self), TRUE);
}

ECalendarView *
e_week_view_new (ECalModel *model)
{
	g_return_val_if_fail (E_IS_CAL_MODEL (model), NULL);

	return g_object_new (E_TYPE_WEEK_VIEW, "model", model, NULL);
}

void
e_week_view_set_visible_start (EWeekView *self,
			       time_t start_time)
{
	GtkAdjustment *adjustment;

	g_return_if_fail (E_IS_WEEK_VIEW (self));

	self->requested_start_time = start_time;
	self->base_start_time = start_time;

	adjustment = gtk_range_get_adjustment (GTK_RANGE (self->vscrollbar));
	g_signal_handlers_block_by_func (adjustment, e_week_view_scrollbar_value_changed_cb, self);
	gtk_adjustment_set_value (adjustment, 0);
	g_signal_handlers_unblock_by_func (adjustment, e_week_view_scrollbar_value_changed_cb, self);

	e_week_view_rebuild (self);
}

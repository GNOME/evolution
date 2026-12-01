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
#include "e-cal-data-model-subscriber.h"
#include "e-cal-component-widget.h"
#include "e-cal-day-column.h"
#include "e-cal-dialogs.h"
#include "e-cal-model.h"
#include "e-cal-ops.h"
#include "e-cal-time-column.h"
#include "e-cal-view-slider.h"
#include "e-day-view-all-day-area.h"

#include "e-day-view.h"

/**
 * SECTION: e-day-view
 * @include: calendar/gui/e-day-view.h
 * @short_description: a plain-GTK day/work-week view
 *
 * The #EDayView shows one or more consecutive days, each backed
 * by an #ECalDayColumn.
 *
 * Since: 3.64
 **/

#define E_DAY_VIEW_MAX_DAYS 10
#define E_DAY_VIEW_COLUMN_SPACING 5

static GtkTargetEntry target_table[] = {
	{ (gchar *) "application/x-e-calendar-event", 0, 0 }
};

typedef enum {
	E_DAY_VIEW_FOCUS_PART_ALL_DAY,
	E_DAY_VIEW_FOCUS_PART_HOURLY
} EDayViewFocusPart;

typedef ECalendarViewDndEvent EDayViewDndEvent;

typedef struct {
	EDayView *day_view;
	GdkEventKey *key_event;
	gint day_index;
	gint end_day_index; /* for E_DAY_VIEW_FOCUS_PART_ALL_DAY, same as day_index otherwise */
	EDayViewFocusPart part;
	gboolean tried_fallback;

	ECalDayColumn *column; /* for E_DAY_VIEW_FOCUS_PART_HOURLY */
	EDayViewAllDayArea *all_day_area; /* for E_DAY_VIEW_FOCUS_PART_ALL_DAY */
	ECalClient *client;
	gchar *uid;
	gboolean committed;
} EDayViewTypeAhead;

struct _EDayView {
	ECalendarView parent;

	GtkWidget *day_headers[E_DAY_VIEW_MAX_DAYS];
	ECalDayColumn *day_columns[E_DAY_VIEW_MAX_DAYS];
	GtkSizeGroup *day_size_groups[E_DAY_VIEW_MAX_DAYS];
	EDayViewAllDayArea *all_day_area;

	ECalTimeColumn *time_column;
	GtkWidget *time_column_scrolled;
	GtkWidget *header_box;
	GtkWidget *body_box;
	GtkWidget *zone_name_label;
	GtkWidget *second_zone_name_label;
	GtkWidget *week_number_label;

	GtkAdjustment *shared_hadjustment;
	GtkAdjustment *shared_vadjustment;
	GtkWidget *vscrollbar;

	gint days_shown;
	time_t day_starts[E_DAY_VIEW_MAX_DAYS];
	time_t day_ends[E_DAY_VIEW_MAX_DAYS];
	time_t requested_start_time;
	time_t rebuilt_first_day;

	gboolean subscribed;
	GHashTable *known_components; /* gchar * -> KnownComponent * */
	GtkWidget *header_slider;
	GtkWidget *all_day_slider;
	GtkWidget *body_slider;
	gboolean show_marcus_bains_line;
	gchar *marcus_bains_color_dayview;
	gchar *marcus_bains_color_timebar;
	gboolean show_week_numbers;
	gboolean skip_non_working_days;

	gboolean has_selection;
	time_t selected_start;
	time_t selected_end;

	/* The cell the keyboard/mouse last moved to, and the cell the
	 * selection is anchored at; the selection is always the span
	 * between the two, quantized to one time-division-tall cell. */
	time_t anchor_time;
	time_t cursor_time;

	GHashTable *selected_events; /* ECalendarViewSelectionData * -> NULL */
	gint focused_day_index; /* -1 means never focused yet */
	EDayViewFocusPart focused_part;
	ECalendarViewSelectionData *focused_event_key; /* NULL means the part container itself */

	/* Whether a mouse drag is in progress, started by a button-press on
	 * one of the day columns; motion/release events keep arriving on
	 * whichever column's own window the pointer lands on (or stays
	 * pinned to the originating column, depending on the platform's
	 * implicit button grab), so the coordinates are always translated
	 * back to an absolute grid position rather than assumed local. */
	gboolean dragging;

	gboolean suppress_focus_in_default_selection;

	ECalendarViewPosition resize_drag_pos;
	gint resize_day_index;
	ECalComponentWidget *resize_widget; /* weak pointer */
	ECalClient *resize_client;
	ECalComponent *resize_comp;
	time_t resize_orig_start;
	time_t resize_orig_end;
	time_t resize_new_start;
	time_t resize_new_end;
	GdkCursor *resize_cursor;

	gint dnd_from_day_index;
	gint dnd_press_x;
	gint dnd_press_y;
	time_t dnd_press_time; /* (time_t) -1 when armed from the all-day row */
	time_t dnd_orig_start;
	gint dnd_orig_duration_minutes;
	gboolean dnd_started;
	gboolean dnd_foreign;
	time_t dnd_foreign_from_time;
	gboolean dnd_preview_active;
	gboolean dnd_edit_candidate;
	ECalComponentWidget *dnd_widget; /* weak pointer */
	GPtrArray *dnd_events; /* EDayViewDndEvent * */

	gboolean above_all_day_area;

	/* A transient, not-bag-tracked widget shown in a day column other than
	 * dnd_from_day_index, previewing the timed slot a dragged-over all-day
	 * event, or a timed event dragged to another day, would land in if
	 * dropped there. */
	GtkWidget *dnd_column_preview_widget;
	gint dnd_column_preview_day_index;

	/* Whether a day-range drag-selection is in progress in the all-day area. */
	gboolean all_day_dragging;

	gboolean did_initial_scroll;

	guint autoscroll_id;
};

static void	e_day_view_subscriber_init
					(ECalDataModelSubscriberInterface *iface);

G_DEFINE_TYPE_WITH_CODE (EDayView, e_day_view, E_TYPE_CALENDAR_VIEW,
	G_IMPLEMENT_INTERFACE (E_TYPE_CAL_DATA_MODEL_SUBSCRIBER, e_day_view_subscriber_init))

enum {
	PROP_0,
	PROP_DAYS_SHOWN,
	PROP_SHOW_MARCUS_BAINS_LINE,
	PROP_MARCUS_BAINS_COLOR_DAYVIEW,
	PROP_MARCUS_BAINS_COLOR_TIMEBAR,
	PROP_SHOW_WEEK_NUMBERS,
	PROP_SKIP_NON_WORKING_DAYS,
	N_PROPS,
	PROP_IS_EDITING
};

static GParamSpec *properties[N_PROPS] = { NULL, };

static void	day_view_set_selected_time_range	(ECalendarView *cal_view,
							 time_t start_time,
							 time_t end_time);
static gboolean	day_view_get_selected_time_range	(ECalendarView *cal_view,
							 time_t *start_time,
							 time_t *end_time);
static gint	e_day_view_get_column_index		(EDayView *self,
							 ECalDayColumn *column);
static void	e_day_view_update_marcus_bains_columns
							(EDayView *self);
static void	e_day_view_update_marcus_bains_day_view_color
							(EDayView *self);
static void	e_day_view_update_work_day_columns	(EDayView *self);
static void	e_day_view_reroute_all_known	(EDayView *self);
static void	e_day_view_scroll_to_current_time	(EDayView *self);
static void	e_day_view_center_on_time_division_change
							(EDayView *self);
static void	e_day_view_time_division_changed_cb	(GObject *time_column,
							 GParamSpec *pspec,
							 gpointer user_data);
static gboolean	e_day_view_get_focused_event_start	(EDayView *self,
							 gint day_index,
							 time_t *out_start);
static void	e_day_view_activate_focused_event	(EDayView *self,
							 gint day_index,
							 gint end_day_index,
							 EDayViewFocusPart part);
static ECalComponentBagItem *
		e_day_view_find_focused_item		(EDayView *self,
							 gint day_index,
							 EDayViewFocusPart part);
static gint	e_day_view_find_item_index		(GPtrArray *items,
							 const ECalendarViewSelectionData *key);
static gboolean	e_day_view_is_editing			(EDayView *self);
static gboolean	e_day_view_focus			(GtkWidget *widget,
							 GtkDirectionType direction);
static void	e_day_view_remember_focus		(EDayView *self,
							 gint day_index,
							 EDayViewFocusPart part,
							 ECalClient *client,
							 ECalComponent *comp);
static void	e_day_view_begin_type_ahead_new_event	(EDayView *self,
							 gint day_index,
							 gint end_day_index,
							 EDayViewFocusPart part,
							 GdkEventKey *event);
static void	e_day_view_stop_resize			(EDayView *self);

/**
 * e_day_view_util_format_time:
 * @itt: an #ICalTime
 * @buffer: (out caller-allocates): the buffer to fill with the formatted time
 * @buffer_size: size of @buffer, in bytes
 *
 * Formats the time part of @itt the same way it's shown elsewhere
 * in the calendar views.
 *
 * Since: 3.64
 **/
void
e_day_view_util_format_time (ICalTime *itt,
			     gchar *buffer,
			     gint buffer_size)
{
	struct tm tm;

	g_return_if_fail (itt != NULL);
	g_return_if_fail (buffer != NULL);
	g_return_if_fail (buffer_size > 0);

	buffer[0] = '\0';

	tm = e_cal_util_icaltime_to_tm (itt);
	e_time_format_time (&tm, calendar_config_get_24_hour_format (), FALSE, buffer, buffer_size);
}

/**
 * e_day_view_util_format_weekday_date:
 * @itt: an #ICalTime
 * @abbreviated: whether to use abbreviated weekday and month names
 * @buffer: (out caller-allocates): the buffer to fill with the formatted date
 * @buffer_size: size of @buffer, in bytes
 *
 * Formats the date part of @itt as a weekday name followed by the date,
 * either in full ("Wednesday 12 May") or abbreviated ("Wed 12 May") form.
 *
 * Since: 3.64
 **/
void
e_day_view_util_format_weekday_date (ICalTime *itt,
				     gboolean abbreviated,
				     gchar *buffer,
				     gint buffer_size)
{
	struct tm tm;
	const gchar *format;

	g_return_if_fail (itt != NULL);
	g_return_if_fail (buffer != NULL);
	g_return_if_fail (buffer_size > 0);

	tm = e_cal_util_icaltime_to_tm (itt);

	if (abbreviated)
		/* Translators: strftime format %a = abbreviated weekday name, %d = day of month,
		 * %b = abbreviated month name. Don't use any other specifiers.
		 * xgettext:no-c-format */
		format = _("%a %d %b");
	else
		/* Translators: strftime format %A = full weekday name, %d = day of month,
		 * %B = full month name. Don't use any other specifiers. */
		format = _("%A %d %B");

	e_utf8_strftime (buffer, (gsize) buffer_size, format, &tm);
}

static void
e_day_view_format_day_label (EDayView *self,
			     gint index,
			     gchar *buffer,
			     gsize buffer_len)
{
	ICalTimezone *zone = e_cal_time_column_get_timezone (self->time_column);
	ICalTime *tt;

	tt = i_cal_time_new_from_timet_with_zone (self->day_starts[index], FALSE, zone);
	e_day_view_util_format_weekday_date (tt, self->days_shown != 1, buffer, (gint) buffer_len);
	g_clear_object (&tt);
}

static void
e_day_view_scroll_into_view (EDayView *self,
			     time_t cursor_time);

static void
e_day_view_start_autoscroll (EDayView *self);

static void
e_day_view_stop_autoscroll (EDayView *self);

static void
e_day_view_column_selection_changed_cb (ECalDayColumn *column,
					gpointer user_data)
{
	EDayView *self = user_data;
	guint start_minute, end_minute, anchor_minute, division;
	gint ii, changed_index;

	changed_index = e_day_view_get_column_index (self, column);
	if (changed_index < 0)
		return;

	for (ii = 0; ii < self->days_shown; ii++) {
		if (ii != changed_index)
			e_cal_day_column_set_selection (self->day_columns[ii], FALSE, 0, 0);
	}

	if (e_cal_day_column_get_selection (column, &start_minute, &end_minute)) {
		division = e_cal_time_column_get_time_division_minutes (self->time_column);
		anchor_minute = e_cal_day_column_get_anchor_minute (column);

		self->has_selection = TRUE;
		self->selected_start = self->day_starts[changed_index] + ((time_t) start_minute * 60);
		self->selected_end = self->day_starts[changed_index] + ((time_t) end_minute * 60);
		self->anchor_time = self->day_starts[changed_index] + ((time_t) anchor_minute * 60);

		/* The dragged-to (or last key-moved) cell is whichever edge of the
		 * local selection isn't the anchor. */
		if (anchor_minute == start_minute)
			self->cursor_time = self->selected_end - ((time_t) division * 60);
		else
			self->cursor_time = self->selected_start;

		e_day_view_scroll_into_view (self, self->cursor_time);
	} else {
		self->has_selection = FALSE;
	}

	g_signal_emit_by_name (self, "selected-time-changed");
}

static void
e_day_view_all_day_area_selection_changed_cb (EDayViewAllDayArea *all_day_area,
					      gpointer user_data)
{
	EDayView *self = user_data;
	gint start_day_index, end_day_index, ii;
	gint anchor_day_index, cursor_day_index;

	for (ii = 0; ii < self->days_shown; ii++)
		e_cal_day_column_set_selection (self->day_columns[ii], FALSE, 0, 0);

	if (e_day_view_all_day_area_get_selection (all_day_area, &start_day_index, &end_day_index)) {
		self->has_selection = TRUE;
		self->selected_start = self->day_starts[start_day_index];
		self->selected_end = self->day_ends[end_day_index];

		if (!gtk_container_get_focus_child (GTK_CONTAINER (all_day_area))) {
			anchor_day_index = e_day_view_all_day_area_get_anchor_day_index (all_day_area);
			cursor_day_index = anchor_day_index == start_day_index ? end_day_index : start_day_index;

			e_day_view_remember_focus (self, cursor_day_index, E_DAY_VIEW_FOCUS_PART_ALL_DAY, NULL, NULL);
		}
	} else {
		self->has_selection = FALSE;
	}

	g_signal_emit_by_name (self, "selected-time-changed");
}

static gint
e_day_view_get_column_index (EDayView *self,
			     ECalDayColumn *column)
{
	gint ii;

	for (ii = 0; ii < self->days_shown; ii++) {
		if (self->day_columns[ii] == column)
			return ii;
	}

	return -1;
}

static gint
e_day_view_time_to_day_index (EDayView *self,
			      time_t tt)
{
	gint ii;

	for (ii = 0; ii < self->days_shown; ii++) {
		if (tt >= self->day_starts[ii] && tt < self->day_ends[ii])
			return ii;
	}

	return -1;
}

static gint
e_day_view_get_page_step_divisions (EDayView *self)
{
	gdouble page_size, total_height, page_minutes;
	gint row_height, n_divisions;
	guint n_rows, division;

	page_size = gtk_adjustment_get_page_size (self->shared_vadjustment);
	row_height = e_cal_time_column_get_row_height (self->time_column);
	n_rows = e_cal_time_column_get_n_rows (self->time_column);
	division = e_cal_time_column_get_time_division_minutes (self->time_column);

	total_height = (gdouble) row_height * n_rows;

	if (total_height <= 0.0 || division == 0)
		return 1;

	page_minutes = (page_size / total_height) * 24.0 * 60.0;
	n_divisions = (gint) (page_minutes / division);

	return MAX (n_divisions, 1);
}

static void
e_day_view_scroll_into_view (EDayView *self,
			     time_t cursor_time)
{
	GtkAllocation allocation;
	gint column_index, row_height, n_rows;
	guint division, minute_of_day;
	gdouble hmargin, vmargin, yy_start, yy_end;

	column_index = e_day_view_time_to_day_index (self, cursor_time);
	if (column_index < 0)
		return;

	gtk_widget_get_allocation (GTK_WIDGET (self->day_columns[column_index]), &allocation);

	/* Leave a small peek of the neighboring column visible, same idea as EVirtualTree's
	 * ~1.1-row scroll margin, instead of snapping the target flush against the edge. */
	hmargin = allocation.width / 10.0;

	gtk_adjustment_clamp_page (self->shared_hadjustment,
		allocation.x - hmargin, allocation.x + allocation.width + hmargin);

	division = e_cal_time_column_get_time_division_minutes (self->time_column);
	minute_of_day = (cursor_time - self->day_starts[column_index]) / 60;
	row_height = e_cal_time_column_get_row_height (self->time_column);
	n_rows = e_cal_time_column_get_n_rows (self->time_column);
	vmargin = row_height + (row_height / 10.0);

	yy_start = (gdouble) minute_of_day * n_rows * row_height / (24.0 * 60.0);
	yy_end = (gdouble) (minute_of_day + division) * n_rows * row_height / (24.0 * 60.0);

	gtk_adjustment_clamp_page (self->shared_vadjustment, yy_start - vmargin, yy_end + vmargin);
}

static void
e_day_view_scroll_widget_into_view (EDayView *self,
				    GtkWidget *widget)
{
	GtkAllocation allocation;
	gint xx, yy;

	gtk_widget_get_allocation (widget, &allocation);

	if (gtk_widget_is_ancestor (widget, self->body_box) &&
	    gtk_widget_translate_coordinates (widget, self->body_box, 0, 0, &xx, &yy)) {
		gtk_adjustment_clamp_page (self->shared_hadjustment, xx, xx + allocation.width);
		gtk_adjustment_clamp_page (self->shared_vadjustment, yy, yy + allocation.height);
		return;
	}

	if (gtk_widget_translate_coordinates (widget, GTK_WIDGET (self->all_day_area), 0, 0, &xx, &yy))
		gtk_adjustment_clamp_page (self->shared_hadjustment, xx, xx + allocation.width);
}

static time_t
e_day_view_round_down_to_division (EDayView *self,
				   gint day_index,
				   time_t tt)
{
	guint division = e_cal_time_column_get_time_division_minutes (self->time_column);
	time_t day_start = self->day_starts[day_index];
	gint64 minute_of_day;

	if (division == 0 || tt <= day_start)
		return day_start;

	minute_of_day = (tt - day_start) / 60;
	minute_of_day -= minute_of_day % division;

	return day_start + ((time_t) minute_of_day * 60);
}

static void
e_day_view_step_selection (EDayView *self,
			   gint changed_index,
			   gint sign,
			   gint n_steps,
			   gboolean by_day,
			   gboolean extend)
{
	guint division = e_cal_time_column_get_time_division_minutes (self->time_column);
	time_t new_cursor, new_anchor, new_start, new_end;
	gint64 minute_of_day, flat_cursor, flat_step, flat_new, new_minute;
	gboolean out_of_view;
	gint new_index, focus_index;

	if (!self->has_selection) {
		time_t event_start;

		self->has_selection = TRUE;

		if (e_day_view_get_focused_event_start (self, changed_index, &event_start))
			self->anchor_time = e_day_view_round_down_to_division (self, changed_index, event_start);
		else
			self->anchor_time = self->day_starts[changed_index];

		self->cursor_time = self->anchor_time;
	}

	/* Columns are flattened into one continuous (index * 1440 + minute-of-day)
	 * line, so stepping across a day boundary moves into the adjacent column
	 * regardless of how many calendar days separate them. */
	minute_of_day = (self->cursor_time - self->day_starts[changed_index]) / 60;
	flat_cursor = (gint64) changed_index * 1440 + minute_of_day;
	flat_step = by_day ? ((gint64) sign * n_steps * 1440) : ((gint64) sign * n_steps * division);
	flat_new = flat_cursor + flat_step;

	new_index = flat_new >= 0 ? (gint) (flat_new / 1440) : -1;
	out_of_view = new_index < 0 || new_index >= self->days_shown;

	if (out_of_view && by_day) {
		time_t old_first = self->day_starts[0];

		e_calendar_view_move_view_range (E_CALENDAR_VIEW (self),
			sign < 0 ? E_CALENDAR_VIEW_MOVE_PREVIOUS : E_CALENDAR_VIEW_MOVE_NEXT, 0);

		if (self->day_starts[0] != old_first) {
			new_index = sign < 0 ? self->days_shown - 1 : 0;
			new_cursor = self->day_starts[new_index] + ((time_t) minute_of_day * 60);
			extend = FALSE;
			self->has_selection = TRUE;
			out_of_view = FALSE;
			goto apply;
		}
	}

	if (out_of_view) {
		if (!by_day)
			new_cursor = self->cursor_time;
		else if (sign < 0)
			new_cursor = self->day_starts[changed_index];
		else
			new_cursor = self->day_ends[changed_index] - ((time_t) division * 60);
	} else {
		new_minute = flat_new - ((gint64) new_index * 1440);
		new_cursor = self->day_starts[new_index] + ((time_t) new_minute * 60);
	}

 apply:
	new_anchor = extend ? self->anchor_time : new_cursor;

	self->anchor_time = new_anchor;
	self->cursor_time = new_cursor;

	new_start = MIN (new_anchor, new_cursor);
	new_end = MAX (new_anchor, new_cursor) + ((time_t) division * 60);

	day_view_set_selected_time_range (E_CALENDAR_VIEW (self), new_start, new_end);

	focus_index = e_day_view_time_to_day_index (self, new_cursor);

	if (focus_index >= 0) {
		self->suppress_focus_in_default_selection = TRUE;
		gtk_widget_grab_focus (GTK_WIDGET (self->day_columns[focus_index]));
		self->suppress_focus_in_default_selection = FALSE;

		e_day_view_scroll_into_view (self, new_cursor);
	}
}

static gboolean
e_day_view_column_key_press_cb (GtkWidget *widget,
				GdkEventKey *event,
				gpointer user_data)
{
	EDayView *self = user_data;
	ECalDayColumn *column = E_CAL_DAY_COLUMN (widget);
	gboolean extend;
	gint changed_index;
	gint sign;
	gint n_steps = 1;
	gboolean by_day;

	if (self->resize_drag_pos != E_CALENDAR_VIEW_POS_NONE) {
		if (event->keyval == GDK_KEY_Escape)
			e_day_view_stop_resize (self);

		return GDK_EVENT_STOP;
	}

	changed_index = e_day_view_get_column_index (self, column);
	if (changed_index < 0)
		return GDK_EVENT_PROPAGATE;

	if (event->keyval == GDK_KEY_Return || event->keyval == GDK_KEY_KP_Enter) {
		e_day_view_activate_focused_event (self, changed_index, changed_index, E_DAY_VIEW_FOCUS_PART_HOURLY);
		return GDK_EVENT_STOP;
	}

	switch (event->keyval) {
	case GDK_KEY_Up:
	case GDK_KEY_KP_Up:
		sign = -1;
		by_day = FALSE;
		break;
	case GDK_KEY_Down:
	case GDK_KEY_KP_Down:
		sign = 1;
		by_day = FALSE;
		break;
	case GDK_KEY_Left:
	case GDK_KEY_KP_Left:
		sign = gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL ? 1 : -1;
		by_day = TRUE;
		break;
	case GDK_KEY_Right:
	case GDK_KEY_KP_Right:
		sign = gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL ? -1 : 1;
		by_day = TRUE;
		break;
	case GDK_KEY_Page_Up:
	case GDK_KEY_KP_Page_Up:
		sign = -1;
		by_day = FALSE;
		n_steps = e_day_view_get_page_step_divisions (self);
		break;
	case GDK_KEY_Page_Down:
	case GDK_KEY_KP_Page_Down:
		sign = 1;
		by_day = FALSE;
		n_steps = e_day_view_get_page_step_divisions (self);
		break;
	default:
		if (!e_calendar_view_get_allow_direct_summary_edit (E_CALENDAR_VIEW (self)) ||
		    (event->state & (GDK_CONTROL_MASK | GDK_MOD1_MASK)) != 0 ||
		    !g_unichar_isprint (gdk_keyval_to_unicode (event->keyval)) ||
		    !e_cal_day_column_get_selection (column, NULL, NULL) ||
		    e_day_view_find_focused_item (self, changed_index, E_DAY_VIEW_FOCUS_PART_HOURLY) ||
		    e_day_view_is_editing (self))
			return GDK_EVENT_PROPAGATE;

		e_day_view_begin_type_ahead_new_event (self, changed_index, changed_index, E_DAY_VIEW_FOCUS_PART_HOURLY, event);

		return GDK_EVENT_STOP;
	}

	extend = (event->state & GDK_SHIFT_MASK) != 0;

	e_day_view_step_selection (self, changed_index, sign, n_steps, by_day, extend);

	return GDK_EVENT_STOP;
}

static void
e_day_view_popup_menu_visible_cb (GObject *object,
				  GParamSpec *pspec,
				  gpointer user_data)
{
	EDayView *self = user_data;

	if (!gtk_widget_get_visible (GTK_WIDGET (object)))
		self->suppress_focus_in_default_selection = TRUE;
}

static void
e_day_view_show_popup_menu (EDayView *self,
			    GdkEvent *button_event)
{
	GtkWidget *menu;

	menu = e_calendar_view_popup_event (E_CALENDAR_VIEW (self), button_event);

	if (menu) {
		g_signal_connect_object (menu, "notify::visible",
			G_CALLBACK (e_day_view_popup_menu_visible_cb), self, 0);
	}
}

static gboolean
e_day_view_column_popup_menu_cb (GtkWidget *widget,
				 gpointer user_data)
{
	EDayView *self = user_data;

	e_day_view_show_popup_menu (self, NULL);

	return TRUE;
}

static gint
e_day_view_grid_x_to_day_index (EDayView *self,
				gint grid_x)
{
	GtkAllocation allocation;
	gint ii;

	for (ii = 0; ii < self->days_shown - 1; ii++) {
		gtk_widget_get_allocation (GTK_WIDGET (self->day_columns[ii]), &allocation);

		if (grid_x < allocation.x + allocation.width)
			return ii;
	}

	return self->days_shown - 1;
}

static time_t
e_day_view_event_to_cursor_time (EDayView *self,
				 gint day_index,
				 gint event_y)
{
	guint hour, minute, division;

	if (event_y < 0) {
		hour = 0;
		minute = 0;
	} else if (!e_cal_time_column_y_to_time (self->time_column, event_y, &hour, &minute)) {
		hour = 23;
		minute = 59;
	}

	division = e_cal_time_column_get_time_division_minutes (self->time_column);

	return self->day_starts[day_index] + ((time_t) (((hour * 60 + minute) / division) * division) * 60);
}

static ECalComponentWidget *
e_day_view_find_component_widget_at (GtkContainer *container,
				     gint xx,
				     gint yy)
{
	GList *children, *link;
	ECalComponentWidget *found = NULL;

	children = gtk_container_get_children (container);

	for (link = children; link; link = g_list_next (link)) {
		GtkWidget *child = link->data;
		GtkAllocation allocation;

		if (!E_IS_CAL_COMPONENT_WIDGET (child))
			continue;

		gtk_widget_get_allocation (child, &allocation);

		if (xx >= allocation.x && xx < allocation.x + allocation.width &&
		    yy >= allocation.y && yy < allocation.y + allocation.height) {
			found = E_CAL_COMPONENT_WIDGET (child);
			break;
		}
	}

	/* the ".selected" indication is drawn outside the widget's own
	 * allocation; let it still count as hitting the widget, so the
	 * resize cursor/action is not denied just above/below that frame */
	if (!found) {
		for (link = children; link; link = g_list_next (link)) {
			GtkWidget *child = link->data;
			GtkAllocation allocation;

			if (!E_IS_CAL_COMPONENT_WIDGET (child) ||
			    !e_cal_component_widget_get_selected (E_CAL_COMPONENT_WIDGET (child)))
				continue;

			gtk_widget_get_allocation (child, &allocation);

			if (xx >= allocation.x && xx < allocation.x + allocation.width &&
			    yy >= allocation.y - E_CAL_COMPONENT_WIDGET_SELECTION_SHADOW_SIZE &&
			    yy < allocation.y + allocation.height + E_CAL_COMPONENT_WIDGET_SELECTION_SHADOW_SIZE) {
				found = E_CAL_COMPONENT_WIDGET (child);
				break;
			}
		}
	}

	g_list_free (children);

	return found;
}

static gboolean
e_day_view_event_targets_editing_widget (GdkEvent *event)
{
	GtkWidget *event_widget;

	event_widget = gtk_get_event_widget (event);

	while (event_widget && !E_IS_CAL_COMPONENT_WIDGET (event_widget))
		event_widget = gtk_widget_get_parent (event_widget);

	return event_widget && e_cal_component_widget_is_editing (E_CAL_COMPONENT_WIDGET (event_widget));
}

static void
e_day_view_update_event_selection_highlights (EDayView *self)
{
	gint ii;

	for (ii = 0; ii < self->days_shown; ii++)
		e_cal_day_column_update_selection_states (self->day_columns[ii], self->selected_events);

	e_day_view_all_day_area_update_selection_states (self->all_day_area, self->selected_events);
}

static void
e_day_view_finish_selection_change (EDayView *self,
				    gboolean changed)
{
	if (!changed)
		return;

	e_day_view_update_event_selection_highlights (self);

	g_signal_emit_by_name (self, "selection-changed");
}

static void
e_day_view_select_only_event (EDayView *self,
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

	e_day_view_finish_selection_change (self, changed);
}

static void
e_day_view_remember_focus (EDayView *self,
			   gint day_index,
			   EDayViewFocusPart part,
			   ECalClient *client,
			   ECalComponent *comp)
{
	g_clear_pointer (&self->focused_event_key, e_calendar_view_selection_data_free);

	if (client && comp) {
		self->focused_event_key = e_calendar_view_selection_data_new (
			client, e_cal_component_get_icalcomponent (comp));
	}

	self->focused_day_index = day_index;
	self->focused_part = part;
}

static void
e_day_view_click_select_event (EDayView *self,
			       ECalClient *client,
			       ECalComponent *comp,
			       GdkModifierType state,
			       gint day_index,
			       EDayViewFocusPart part,
			       GtkWidget *widget)
{
	if ((state & GDK_CONTROL_MASK) != 0) {
		ICalComponent *icalcomp = e_cal_component_get_icalcomponent (comp);
		ECalendarViewSelectionData *key;

		key = e_calendar_view_selection_data_new (client, icalcomp);

		if (g_hash_table_remove (self->selected_events, key))
			e_calendar_view_selection_data_free (key);
		else
			g_hash_table_replace (self->selected_events, key, NULL);

		e_day_view_finish_selection_change (self, TRUE);
	} else {
		e_day_view_select_only_event (self, client, comp);
	}

	e_day_view_remember_focus (self, day_index, part, client, comp);
	gtk_widget_grab_focus (widget);
	day_view_set_selected_time_range (E_CALENDAR_VIEW (self), 0, 0);
}

static void
e_day_view_right_click_select_event (EDayView *self,
				     ECalClient *client,
				     ECalComponent *comp)
{
	ICalComponent *icalcomp;
	ECalendarViewSelectionData *key;

	e_calendar_view_cancel_pending_editing (E_CALENDAR_VIEW (self));

	icalcomp = e_cal_component_get_icalcomponent (comp);
	key = e_calendar_view_selection_data_new (client, icalcomp);

	if (g_hash_table_contains (self->selected_events, key)) {
		e_calendar_view_selection_data_free (key);
		return;
	}

	g_hash_table_remove_all (self->selected_events);
	g_hash_table_replace (self->selected_events, key, NULL);

	e_day_view_finish_selection_change (self, TRUE);
}

static void
e_day_view_clear_event_selection (EDayView *self)
{
	gboolean changed = g_hash_table_size (self->selected_events) > 0;

	e_calendar_view_cancel_pending_editing (E_CALENDAR_VIEW (self));

	if (changed)
		g_hash_table_remove_all (self->selected_events);

	e_day_view_finish_selection_change (self, changed);
}

static void
e_day_view_open_event_widget (EDayView *self,
			      ECalClient *client,
			      ECalComponent *comp)
{
	e_calendar_view_cancel_pending_editing (E_CALENDAR_VIEW (self));

	e_calendar_view_edit_appointment (E_CALENDAR_VIEW (self), client,
		e_cal_component_get_icalcomponent (comp), EDIT_EVENT_AUTODETECT);
}

#define E_DAY_VIEW_RESIZE_EDGE_HEIGHT 4

static ECalendarViewPosition
e_day_view_get_resize_edge (ECalComponentWidget *comp_widget,
			    gint event_y)
{
	GtkAllocation allocation;
	gint edge_height, margin;

	gtk_widget_get_allocation (GTK_WIDGET (comp_widget), &allocation);

	margin = e_cal_component_widget_get_selected (comp_widget) ? E_CAL_COMPONENT_WIDGET_SELECTION_SHADOW_SIZE : 0;

	if (event_y < allocation.y - margin || event_y >= allocation.y + allocation.height + margin)
		return E_CALENDAR_VIEW_POS_NONE;

	edge_height = MIN (E_DAY_VIEW_RESIZE_EDGE_HEIGHT, allocation.height / 2);

	if (event_y < allocation.y + edge_height)
		return E_CALENDAR_VIEW_POS_TOP_EDGE;

	if (event_y >= allocation.y + allocation.height - edge_height)
		return E_CALENDAR_VIEW_POS_BOTTOM_EDGE;

	return E_CALENDAR_VIEW_POS_EVENT;
}

static void
e_day_view_apply_shorten_time (ECalendarViewPosition drag_pos,
			       time_t *inout_start,
			       time_t *inout_end)
{
	GSettings *settings;
	gint shorten_by;
	gboolean shorten_end;

	settings = e_util_ref_settings ("org.gnome.evolution.calendar");
	shorten_by = g_settings_get_int (settings, "shorten-time");
	shorten_end = g_settings_get_boolean (settings, "shorten-time-end");
	g_clear_object (&settings);

	if (shorten_by <= 0 || shorten_by >= 60)
		return;

	if ((*inout_end - *inout_start) / 60 <= shorten_by)
		return;

	if (drag_pos == E_CALENDAR_VIEW_POS_BOTTOM_EDGE && shorten_end)
		*inout_end -= ((time_t) shorten_by) * 60;
	else if (drag_pos == E_CALENDAR_VIEW_POS_TOP_EDGE && !shorten_end)
		*inout_start += ((time_t) shorten_by) * 60;
}

static gchar *
e_day_view_format_resize_time (EDayView *self,
			       gint64 minute_of_day)
{
	gboolean use_24hour_format;
	guint hour, minute, display_hour;

	if (minute_of_day >= 24 * 60)
		minute_of_day -= 24 * 60;

	hour = (guint) (minute_of_day / 60);
	minute = (guint) (minute_of_day % 60);

	use_24hour_format = e_cal_time_column_get_use_24hour_format (self->time_column);

	if (use_24hour_format)
		return g_strdup_printf ("%u:%02u", hour, minute);

	display_hour = hour % 12;
	if (display_hour == 0)
		display_hour = 12;

	return g_strdup_printf ("%u:%02u%s", display_hour, minute, hour < 12 ? _("am") : _("pm"));
}

static gint
e_day_view_day_time_to_y (EDayView *self,
			  gint day_index,
			  time_t tt)
{
	gint64 minute_of_day = (tt - self->day_starts[day_index]) / 60;

	if (minute_of_day >= 24 * 60)
		return e_cal_time_column_get_row_height (self->time_column) * e_cal_time_column_get_n_rows (self->time_column);

	if (minute_of_day <= 0)
		return 0;

	return e_cal_time_column_time_to_y (self->time_column, (guint) (minute_of_day / 60), (guint) (minute_of_day % 60));
}

static gint
e_day_view_resize_time_to_y (EDayView *self,
			     time_t tt)
{
	return e_day_view_day_time_to_y (self, self->resize_day_index, tt);
}

static void
e_day_view_update_resize_preview (EDayView *self)
{
	ECalDayColumn *column;
	GtkAllocation allocation;
	gint64 start_minute_of_day, end_minute_of_day;
	gint top_y, bottom_y;
	gchar *start_text, *end_text, *label_text;

	if (!self->resize_widget)
		return;

	column = self->day_columns[self->resize_day_index];

	top_y = e_day_view_resize_time_to_y (self, self->resize_new_start);
	bottom_y = e_day_view_resize_time_to_y (self, self->resize_new_end);

	allocation.x = 2;
	allocation.width = gtk_widget_get_allocated_width (GTK_WIDGET (column)) - 4;
	allocation.y = top_y;
	allocation.height = MAX (bottom_y - top_y, 1);

	e_cal_component_widget_set_available_height (self->resize_widget, allocation.height);
	gtk_widget_set_size_request (GTK_WIDGET (self->resize_widget), allocation.width, allocation.height);
	gtk_widget_size_allocate (GTK_WIDGET (self->resize_widget), &allocation);
	gtk_fixed_move (GTK_FIXED (column), GTK_WIDGET (self->resize_widget), allocation.x, allocation.y);

	start_minute_of_day = (self->resize_new_start - self->day_starts[self->resize_day_index]) / 60;
	end_minute_of_day = (self->resize_new_end - self->day_starts[self->resize_day_index]) / 60;

	start_text = e_day_view_format_resize_time (self, start_minute_of_day);
	end_text = e_day_view_format_resize_time (self, end_minute_of_day);
	/* Translators: It shows "start_time - end_time" when dragging edge of an event */
	label_text = g_strdup_printf (_("%s – %s"), start_text, end_text);

	e_cal_component_widget_set_time_override (self->resize_widget, label_text);

	g_free (start_text);
	g_free (end_text);
	g_free (label_text);
}

static void
e_day_view_update_dnd_preview (EDayView *self,
			       time_t candidate_start)
{
	ECalDayColumn *column;
	GtkAllocation allocation;
	gint64 start_minute_of_day, end_minute_of_day;
	gint top_y, bottom_y;
	time_t candidate_end;
	gchar *start_text, *end_text, *label_text;

	if (!self->dnd_preview_active || !self->dnd_widget)
		return;

	gtk_widget_show (GTK_WIDGET (self->dnd_widget));

	column = self->day_columns[self->dnd_from_day_index];
	candidate_end = candidate_start + ((time_t) self->dnd_orig_duration_minutes * 60);

	top_y = e_day_view_day_time_to_y (self, self->dnd_from_day_index, candidate_start);
	bottom_y = e_day_view_day_time_to_y (self, self->dnd_from_day_index, candidate_end);

	allocation.x = 2;
	allocation.width = gtk_widget_get_allocated_width (GTK_WIDGET (column)) - 4;
	allocation.y = top_y;
	allocation.height = MAX (bottom_y - top_y, 1);

	gtk_widget_set_size_request (GTK_WIDGET (self->dnd_widget), allocation.width, allocation.height);
	gtk_widget_size_allocate (GTK_WIDGET (self->dnd_widget), &allocation);
	gtk_fixed_move (GTK_FIXED (column), GTK_WIDGET (self->dnd_widget), allocation.x, allocation.y);

	start_minute_of_day = (candidate_start - self->day_starts[self->dnd_from_day_index]) / 60;
	end_minute_of_day = (candidate_end - self->day_starts[self->dnd_from_day_index]) / 60;

	start_text = e_day_view_format_resize_time (self, start_minute_of_day);
	end_text = e_day_view_format_resize_time (self, end_minute_of_day);
	/* Translators: It shows "start_time - end_time" when dragging an event */
	label_text = g_strdup_printf (_("%s – %s"), start_text, end_text);

	e_cal_component_widget_set_time_override (self->dnd_widget, label_text);

	g_free (start_text);
	g_free (end_text);
	g_free (label_text);
}

static void
e_day_view_stop_dnd_preview (EDayView *self)
{
	GtkAllocation column_allocation;
	ECalDayColumn *column;

	if (self->dnd_widget) {
		e_cal_component_widget_set_time_override (self->dnd_widget, NULL);
		e_cal_component_widget_set_dragging (self->dnd_widget, FALSE);
		gtk_widget_set_has_tooltip (GTK_WIDGET (self->dnd_widget), TRUE);
		gtk_widget_show (GTK_WIDGET (self->dnd_widget));
	}

	if (!self->dnd_preview_active)
		return;

	self->dnd_preview_active = FALSE;

	column = self->day_columns[self->dnd_from_day_index];
	if (!column)
		return;

	e_cal_day_column_set_layout_frozen (column, FALSE);

	gtk_widget_get_allocation (GTK_WIDGET (column), &column_allocation);
	e_cal_day_column_layout_for_width (column, (guint) column_allocation.width);
}

static void
e_day_view_stop_column_dnd_preview (EDayView *self)
{
	g_clear_pointer (&self->dnd_column_preview_widget, gtk_widget_destroy);
}

static void
e_day_view_update_column_dnd_preview (EDayView *self,
				      gint target_index,
				      time_t candidate_start,
				      time_t candidate_end)
{
	EDayViewDndEvent *dnd_event;
	ECalDayColumn *column;
	GtkAllocation allocation;
	gint64 start_minute_of_day, end_minute_of_day;
	gchar *start_text, *end_text, *label_text;

	if (!self->dnd_events || self->dnd_events->len == 0)
		return;

	if (self->dnd_column_preview_widget && self->dnd_column_preview_day_index != target_index)
		e_day_view_stop_column_dnd_preview (self);

	if (self->dnd_widget)
		gtk_widget_hide (GTK_WIDGET (self->dnd_widget));

	dnd_event = g_ptr_array_index (self->dnd_events, 0);
	column = self->day_columns[target_index];

	if (!self->dnd_column_preview_widget) {
		ECalModel *model = e_calendar_view_get_model (E_CALENDAR_VIEW (self));
		ESourceRegistry *registry = e_cal_model_get_registry (model);

		self->dnd_column_preview_widget = g_object_ref_sink (
			e_cal_component_widget_new (dnd_event->client, dnd_event->comp, registry));
		self->dnd_column_preview_day_index = target_index;

		e_cal_component_widget_set_dragging (E_CAL_COMPONENT_WIDGET (self->dnd_column_preview_widget), TRUE);
		e_cal_component_widget_set_selected (E_CAL_COMPONENT_WIDGET (self->dnd_column_preview_widget), TRUE);
		e_binding_bind_property (self, "show-icons",
			self->dnd_column_preview_widget, "show-icons",
			G_BINDING_SYNC_CREATE);
		e_binding_bind_property (self, "with-transparency",
			self->dnd_column_preview_widget, "with-transparency",
			G_BINDING_SYNC_CREATE);
		gtk_widget_set_has_tooltip (self->dnd_column_preview_widget, FALSE);
		gtk_widget_show (self->dnd_column_preview_widget);
		gtk_fixed_put (GTK_FIXED (column), self->dnd_column_preview_widget, 0, 0);
	}

	allocation.x = 2;
	allocation.width = gtk_widget_get_allocated_width (GTK_WIDGET (column)) - 4;
	allocation.y = e_day_view_day_time_to_y (self, target_index, candidate_start);
	allocation.height = MAX (e_day_view_day_time_to_y (self, target_index, candidate_end) - allocation.y, 1);

	e_cal_component_widget_set_available_height (E_CAL_COMPONENT_WIDGET (self->dnd_column_preview_widget), allocation.height);
	gtk_widget_set_size_request (self->dnd_column_preview_widget, allocation.width, allocation.height);
	gtk_widget_size_allocate (self->dnd_column_preview_widget, &allocation);
	gtk_fixed_move (GTK_FIXED (column), self->dnd_column_preview_widget, allocation.x, allocation.y);

	start_minute_of_day = (candidate_start - self->day_starts[target_index]) / 60;
	end_minute_of_day = (candidate_end - self->day_starts[target_index]) / 60;

	start_text = e_day_view_format_resize_time (self, start_minute_of_day);
	end_text = e_day_view_format_resize_time (self, end_minute_of_day);
	/* Translators: It shows "start_time - end_time" when dragging an event onto the time grid */
	label_text = g_strdup_printf (_("%s – %s"), start_text, end_text);

	e_cal_component_widget_set_time_override (E_CAL_COMPONENT_WIDGET (self->dnd_column_preview_widget), label_text);

	g_free (start_text);
	g_free (end_text);
	g_free (label_text);
}

static gboolean
e_day_view_start_resize (EDayView *self,
			 ECalComponentWidget *comp_widget,
			 ECalClient *client,
			 ECalComponent *comp,
			 gint day_index,
			 GdkEventButton *event)
{
	ECalendarViewPosition pos;
	ECalComponentBagItem *item;

	pos = e_day_view_get_resize_edge (comp_widget, (gint) event->y);

	if (pos != E_CALENDAR_VIEW_POS_TOP_EDGE && pos != E_CALENDAR_VIEW_POS_BOTTOM_EDGE)
		return FALSE;

	if (!e_calendar_view_get_allow_event_dnd (E_CALENDAR_VIEW (self)) ||
	    e_cal_component_widget_get_saving (comp_widget) ||
	    e_client_is_readonly (E_CLIENT (client)))
		return FALSE;

	e_calendar_view_cancel_pending_editing (E_CALENDAR_VIEW (self));
	e_day_view_click_select_event (self, client, comp, 0, day_index,
		E_DAY_VIEW_FOCUS_PART_HOURLY, GTK_WIDGET (comp_widget));

	item = e_day_view_find_focused_item (self, day_index, E_DAY_VIEW_FOCUS_PART_HOURLY);
	if (!item)
		return FALSE;

	self->resize_drag_pos = pos;
	self->resize_day_index = day_index;

	e_day_view_start_autoscroll (self);

	self->resize_widget = comp_widget;
	g_object_add_weak_pointer (G_OBJECT (comp_widget), (gpointer *) &self->resize_widget);
	e_cal_component_widget_set_dragging (comp_widget, TRUE);
	e_cal_day_column_set_layout_frozen (self->day_columns[day_index], TRUE);

	g_set_object (&self->resize_client, client);
	g_set_object (&self->resize_comp, comp);

	self->resize_orig_start = item->start;
	self->resize_orig_end = item->start + ((time_t) item->duration_minutes * 60);
	self->resize_new_start = self->resize_orig_start;
	self->resize_new_end = self->resize_orig_end;

	e_day_view_update_resize_preview (self);

	return TRUE;
}

static void
e_day_view_update_resize (EDayView *self,
			  gint event_y)
{
	guint division = e_cal_time_column_get_time_division_minutes (self->time_column);
	time_t slot_start, candidate_start, candidate_end;

	slot_start = e_day_view_event_to_cursor_time (self, self->resize_day_index, event_y);

	if (self->resize_drag_pos == E_CALENDAR_VIEW_POS_TOP_EDGE) {
		candidate_start = MIN (slot_start, self->resize_orig_end - ((time_t) division * 60));
		candidate_start = MAX (candidate_start, self->day_starts[self->resize_day_index]);
		candidate_end = self->resize_orig_end;
	} else {
		candidate_end = MAX (slot_start + ((time_t) division * 60), self->resize_orig_start + ((time_t) division * 60));
		candidate_end = MIN (candidate_end, self->day_ends[self->resize_day_index]);
		candidate_start = self->resize_orig_start;
	}

	e_day_view_apply_shorten_time (self->resize_drag_pos, &candidate_start, &candidate_end);

	if (candidate_start == self->resize_new_start && candidate_end == self->resize_new_end)
		return;

	self->resize_new_start = candidate_start;
	self->resize_new_end = candidate_end;

	e_day_view_update_resize_preview (self);
}

static void
e_day_view_finish_resize (EDayView *self)
{
	ECalClient *client;
	ECalComponent *comp, *comp_copy;
	ECalComponentWidget *widget;
	ECalModel *model;
	ICalTimezone *zone;
	ICalComponent *icomp;
	ECalComponentDateTime *date;
	ECalObjModType mod = E_CAL_OBJ_MOD_ALL;
	GtkWidget *toplevel;
	ECalendarViewPosition drag_pos;
	time_t new_start, new_end, orig_start, orig_end;

	drag_pos = self->resize_drag_pos;
	client = self->resize_client ? g_object_ref (self->resize_client) : NULL;
	comp = self->resize_comp ? g_object_ref (self->resize_comp) : NULL;
	widget = self->resize_widget ? g_object_ref (self->resize_widget) : NULL;
	new_start = self->resize_new_start;
	new_end = self->resize_new_end;
	orig_start = self->resize_orig_start;
	orig_end = self->resize_orig_end;

	e_day_view_stop_resize (self);

	if (!client || !comp || (new_start == orig_start && new_end == orig_end)) {
		g_clear_object (&client);
		g_clear_object (&comp);
		g_clear_object (&widget);
		return;
	}

	if (widget)
		e_cal_component_widget_set_saving (widget, TRUE);

	model = e_calendar_view_get_model (E_CALENDAR_VIEW (self));
	zone = e_cal_time_column_get_timezone (self->time_column);

	comp_copy = e_cal_component_clone (comp);
	icomp = e_cal_component_get_icalcomponent (comp_copy);

	if (drag_pos == E_CALENDAR_VIEW_POS_TOP_EDGE) {
		date = e_cal_component_datetime_new_take (
			i_cal_time_new_from_timet_with_zone (new_start, FALSE, zone),
			zone ? g_strdup (i_cal_timezone_get_tzid (zone)) : NULL);
		cal_comp_set_dtstart_with_oldzone (client, comp_copy, date);
	} else {
		date = e_cal_component_datetime_new_take (
			i_cal_time_new_from_timet_with_zone (new_end, FALSE, zone),
			zone ? g_strdup (i_cal_timezone_get_tzid (zone)) : NULL);
		cal_comp_set_dtend_with_oldzone (client, comp_copy, date);
	}

	e_cal_component_datetime_free (date);
	e_cal_component_commit_sequence (comp_copy);

	toplevel = gtk_widget_get_toplevel (GTK_WIDGET (self));
	if (!GTK_IS_WINDOW (toplevel))
		toplevel = NULL;

	if (!e_cal_dialogs_recur_icalcomp (client, icomp, &mod, GTK_WINDOW (toplevel), FALSE)) {
		if (widget)
			e_cal_component_widget_set_saving (widget, FALSE);
	} else {
		e_cal_ops_modify_component (e_cal_model_get_data_model (model), client, icomp, mod, E_CAL_OPS_SEND_FLAG_DONT_SEND);
	}

	g_object_unref (comp_copy);
	g_clear_object (&client);
	g_clear_object (&comp);
	g_clear_object (&widget);
}

static void
e_day_view_stop_resize (EDayView *self)
{
	ECalDayColumn *column;
	GtkAllocation column_allocation;

	if (self->resize_drag_pos == E_CALENDAR_VIEW_POS_NONE)
		return;

	column = self->day_columns[self->resize_day_index];

	self->resize_drag_pos = E_CALENDAR_VIEW_POS_NONE;

	if (!self->dragging && !self->dnd_started)
		e_day_view_stop_autoscroll (self);

	if (self->resize_widget) {
		e_cal_component_widget_set_time_override (self->resize_widget, NULL);
		e_cal_component_widget_set_dragging (self->resize_widget, FALSE);
		g_object_remove_weak_pointer (G_OBJECT (self->resize_widget), (gpointer *) &self->resize_widget);
		self->resize_widget = NULL;
	}

	g_clear_object (&self->resize_client);
	g_clear_object (&self->resize_comp);

	if (!column)
		return;

	e_cal_day_column_set_layout_frozen (column, FALSE);

	gtk_widget_get_allocation (GTK_WIDGET (column), &column_allocation);
	e_cal_day_column_layout_for_width (column, (guint) column_allocation.width);
}

static EDayViewDndEvent *
e_day_view_dnd_event_new (ECalClient *client,
			  ECalComponent *comp)
{
	EDayViewDndEvent *dnd_event = g_slice_new (EDayViewDndEvent);

	dnd_event->client = g_object_ref (client);
	dnd_event->comp = g_object_ref (comp);

	return dnd_event;
}

static void
e_day_view_dnd_event_free (gpointer ptr)
{
	EDayViewDndEvent *dnd_event = ptr;

	if (dnd_event) {
		g_clear_object (&dnd_event->client);
		g_clear_object (&dnd_event->comp);
		g_slice_free (EDayViewDndEvent, dnd_event);
	}
}

static gboolean
e_day_view_dnd_events_any_readonly (GPtrArray *dnd_events)
{
	guint ii;

	for (ii = 0; ii < dnd_events->len; ii++) {
		EDayViewDndEvent *dnd_event = g_ptr_array_index (dnd_events, ii);

		if (e_client_is_readonly (E_CLIENT (dnd_event->client)))
			return TRUE;
	}

	return FALSE;
}

static gboolean
e_day_view_dnd_events_are_all_day (GPtrArray *dnd_events)
{
	guint ii;

	for (ii = 0; ii < dnd_events->len; ii++) {
		EDayViewDndEvent *dnd_event = g_ptr_array_index (dnd_events, ii);
		ECalComponentDateTime *dtstart = e_cal_component_get_dtstart (dnd_event->comp);
		gboolean is_all_day = dtstart && e_cal_component_datetime_get_value (dtstart) &&
			i_cal_time_is_date (e_cal_component_datetime_get_value (dtstart));

		e_cal_component_datetime_free (dtstart);

		if (!is_all_day)
			return FALSE;
	}

	return TRUE;
}

static ECalClient *
e_day_view_dnd_events_get_common_client (GPtrArray *dnd_events)
{
	ECalClient *common_client = NULL;
	guint ii;

	for (ii = 0; ii < dnd_events->len; ii++) {
		EDayViewDndEvent *dnd_event = g_ptr_array_index (dnd_events, ii);

		if (!common_client)
			common_client = dnd_event->client;
		else if (common_client != dnd_event->client)
			return NULL;
	}

	return common_client;
}

static ECalComponentBagItem *
e_day_view_find_item_by_key (EDayView *self,
			     const ECalendarViewSelectionData *key)
{
	GPtrArray *items;
	gint item_index;
	gint ii;

	items = e_day_view_all_day_area_get_ordered_items (self->all_day_area);
	item_index = e_day_view_find_item_index (items, key);
	if (item_index >= 0)
		return g_ptr_array_index (items, item_index);

	for (ii = 0; ii < self->days_shown; ii++) {
		items = e_cal_day_column_get_ordered_items (self->day_columns[ii]);
		item_index = e_day_view_find_item_index (items, key);
		if (item_index >= 0)
			return g_ptr_array_index (items, item_index);
	}

	return NULL;
}

static GPtrArray *
e_day_view_collect_dnd_events (EDayView *self,
			       ECalClient *client,
			       ECalComponent *comp)
{
	GPtrArray *dnd_events;
	ICalComponent *icalcomp = e_cal_component_get_icalcomponent (comp);
	ECalendarViewSelectionData *key = e_calendar_view_selection_data_new (client, icalcomp);
	gboolean in_selection = g_hash_table_contains (self->selected_events, key);

	dnd_events = g_ptr_array_new_with_free_func (e_day_view_dnd_event_free);

	if (in_selection && g_hash_table_size (self->selected_events) > 1) {
		GHashTableIter iter;
		gpointer key_ptr;

		g_ptr_array_add (dnd_events, e_day_view_dnd_event_new (client, comp));

		g_hash_table_iter_init (&iter, self->selected_events);

		while (g_hash_table_iter_next (&iter, &key_ptr, NULL)) {
			ECalComponentBagItem *item;

			if (e_calendar_view_selection_data_equal (key_ptr, key))
				continue;

			item = e_day_view_find_item_by_key (self, key_ptr);

			if (item)
				g_ptr_array_add (dnd_events, e_day_view_dnd_event_new (item->client, item->comp));
		}
	} else {
		g_ptr_array_add (dnd_events, e_day_view_dnd_event_new (client, comp));
	}

	e_calendar_view_selection_data_free (key);

	return dnd_events;
}

static void
e_day_view_disarm_event_dnd (EDayView *self)
{
	e_calendar_view_dnd_session_end (E_CALENDAR_VIEW (self));

	e_day_view_stop_dnd_preview (self);
	e_day_view_stop_column_dnd_preview (self);

	if (self->all_day_area)
		e_day_view_all_day_area_stop_dnd_preview (self->all_day_area);

	if (self->dnd_widget) {
		g_object_remove_weak_pointer (G_OBJECT (self->dnd_widget), (gpointer *) &self->dnd_widget);
		self->dnd_widget = NULL;
	}

	g_clear_pointer (&self->dnd_events, g_ptr_array_unref);

	self->dnd_from_day_index = -1;
	self->dnd_press_time = (time_t) -1;
	self->dnd_started = FALSE;
	self->dnd_foreign = FALSE;
	self->dnd_edit_candidate = FALSE;

	if (!self->dragging && self->resize_drag_pos == E_CALENDAR_VIEW_POS_NONE)
		e_day_view_stop_autoscroll (self);
}

static void
e_day_view_dnd_adopt_foreign (EDayView *self)
{
	GPtrArray *events;
	time_t from_time = 0;

	events = e_calendar_view_dnd_session_ref_foreign_events (E_CALENDAR_VIEW (self), &from_time);

	if (!events) {
		if (self->dnd_foreign)
			e_day_view_disarm_event_dnd (self);
		return;
	}

	if (self->dnd_foreign && self->dnd_events == events) {
		g_ptr_array_unref (events);
		return;
	}

	e_day_view_disarm_event_dnd (self);

	self->dnd_events = events;
	self->dnd_foreign = TRUE;
	self->dnd_foreign_from_time = from_time;
}

static gint
e_day_view_dnd_get_diff_days (EDayView *self,
			      gint target_index)
{
	time_t from_time = self->dnd_foreign ? self->dnd_foreign_from_time : self->day_starts[self->dnd_from_day_index];

	return (gint) lround ((gdouble) (self->day_starts[target_index] - from_time) / (24.0 * 60.0 * 60.0));
}

static void
e_day_view_arm_event_dnd (EDayView *self,
			  ECalComponentWidget *comp_widget,
			  ECalClient *client,
			  ECalComponent *comp,
			  gint day_index,
			  time_t press_time,
			  GdkEventButton *event)
{
	ECalComponentBagItem *item;
	ICalComponent *icalcomp;
	ECalendarViewSelectionData *key;

	e_day_view_disarm_event_dnd (self);

	self->dnd_press_x = (gint) event->x;
	self->dnd_press_y = (gint) event->y;
	self->dnd_from_day_index = day_index;
	self->dnd_press_time = press_time;

	self->dnd_widget = comp_widget;
	g_object_add_weak_pointer (G_OBJECT (comp_widget), (gpointer *) &self->dnd_widget);

	self->dnd_events = e_day_view_collect_dnd_events (self, client, comp);

	icalcomp = e_cal_component_get_icalcomponent (comp);
	key = e_calendar_view_selection_data_new (client, icalcomp);
	item = e_day_view_find_item_by_key (self, key);
	e_calendar_view_selection_data_free (key);

	self->dnd_orig_start = item ? item->start : press_time;
	self->dnd_orig_duration_minutes = item ? item->duration_minutes : 0;
}

static void
e_day_view_begin_event_dnd (EDayView *self,
			    GtkWidget *widget,
			    GdkEventMotion *event)
{
	GtkTargetList *target_list;
	GdkDragAction actions;

	e_calendar_view_cancel_pending_editing (E_CALENDAR_VIEW (self));

	self->dnd_started = TRUE;

	e_day_view_start_autoscroll (self);

	actions = e_day_view_dnd_events_any_readonly (self->dnd_events) ?
		GDK_ACTION_COPY : (GDK_ACTION_COPY | GDK_ACTION_MOVE);

	target_list = gtk_target_list_new (target_table, G_N_ELEMENTS (target_table));

	if (e_day_view_dnd_events_get_common_client (self->dnd_events))
		e_target_list_add_calendar_targets (target_list, 1);

	e_calendar_view_dnd_session_begin (E_CALENDAR_VIEW (self), self->dnd_events, self->day_starts[self->dnd_from_day_index]);

	gtk_drag_begin_with_coordinates (widget, target_list, actions, 1, (GdkEvent *) event, -1, -1);

	gtk_target_list_unref (target_list);

	if (self->dnd_events->len > 0 && self->dnd_press_time != (time_t) -1 && self->dnd_widget) {
		self->dnd_preview_active = TRUE;

		e_cal_component_widget_set_dragging (self->dnd_widget, TRUE);
		gtk_widget_set_has_tooltip (GTK_WIDGET (self->dnd_widget), FALSE);
		e_cal_day_column_set_layout_frozen (self->day_columns[self->dnd_from_day_index], TRUE);

		e_day_view_update_dnd_preview (self, self->dnd_orig_start);
	}
}

static gboolean
e_day_view_dnd_target_can_drop (EDayView *self,
				gint target_index,
				gboolean same_day_allowed)
{
	return target_index >= 0 && self->dnd_events && self->dnd_events->len > 0 &&
		(same_day_allowed || target_index != self->dnd_from_day_index) &&
		!e_day_view_dnd_events_any_readonly (self->dnd_events);
}

static GdkDragAction
e_day_view_dnd_pick_action (GtkWidget *widget,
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

static void
e_day_view_dnd_move_events (EDayView *self,
			    GtkWidget *widget,
			    gint target_index,
			    gboolean is_move)
{
	gint diff_days = e_day_view_dnd_get_diff_days (self, target_index);

	if (diff_days != 0) {
		ECalModel *model = e_calendar_view_get_model (E_CALENDAR_VIEW (self));
		GtkWidget *toplevel = gtk_widget_get_toplevel (widget);
		GtkWindow *parent = GTK_IS_WINDOW (toplevel) ? GTK_WINDOW (toplevel) : NULL;
		GPtrArray *dnd_events;
		gboolean submitted;
		guint ii;

		dnd_events = g_ptr_array_ref (self->dnd_events);

		for (ii = 0; ii < dnd_events->len; ii++) {
			EDayViewDndEvent *dnd_event = g_ptr_array_index (dnd_events, ii);

			submitted = FALSE;

			cal_comp_util_move_component_by_days (parent, model, dnd_event->client, dnd_event->comp, diff_days, is_move, &submitted);

			if (submitted)
				e_cal_component_widget_set_saving_for_component (GTK_WIDGET (self), dnd_event->client, dnd_event->comp, TRUE);
		}

		g_ptr_array_unref (dnd_events);
	}
}

static void
e_day_view_dnd_events_to_timed (EDayView *self,
				GtkWidget *widget,
				gint target_index,
				gint drop_y,
				gboolean is_move)
{
	ECalModel *model = e_calendar_view_get_model (E_CALENDAR_VIEW (self));
	GtkWidget *toplevel = gtk_widget_get_toplevel (widget);
	GtkWindow *parent = GTK_IS_WINDOW (toplevel) ? GTK_WINDOW (toplevel) : NULL;
	ICalTimezone *zone = e_cal_time_column_get_timezone (self->time_column);
	guint division = e_cal_time_column_get_time_division_minutes (self->time_column);
	time_t drop_time = e_day_view_event_to_cursor_time (self, target_index, drop_y);
	gint64 time_of_day = (gint64) drop_time - (gint64) self->day_starts[target_index];
	gint hour = (gint) (time_of_day / 3600);
	gint minute = (gint) ((time_of_day % 3600) / 60);
	gint diff_days = e_day_view_dnd_get_diff_days (self, target_index);
	GPtrArray *dnd_events;
	gboolean submitted;
	guint ii;

	dnd_events = g_ptr_array_ref (self->dnd_events);

	for (ii = 0; ii < dnd_events->len; ii++) {
		EDayViewDndEvent *dnd_event = g_ptr_array_index (dnd_events, ii);
		ECalComponentDateTime *old_dtstart = e_cal_component_get_dtstart (dnd_event->comp);
		ECalComponentDateTime *new_dtstart, *new_dtend;
		ICalTime *itt = e_cal_component_datetime_get_value (old_dtstart);
		time_t new_start, new_end;

		i_cal_time_adjust (itt, diff_days, 0, 0, 0);
		i_cal_time_set_time (itt, hour, minute, 0);

		new_start = i_cal_time_as_timet_with_zone (itt, zone);
		new_end = new_start + ((time_t) division * 60);

		e_day_view_apply_shorten_time (E_CALENDAR_VIEW_POS_BOTTOM_EDGE, &new_start, &new_end);
		e_day_view_apply_shorten_time (E_CALENDAR_VIEW_POS_TOP_EDGE, &new_start, &new_end);

		new_dtstart = e_cal_component_datetime_new_take (
			i_cal_time_new_from_timet_with_zone (new_start, FALSE, zone),
			zone ? g_strdup (i_cal_timezone_get_tzid (zone)) : NULL);
		new_dtend = e_cal_component_datetime_new_take (
			i_cal_time_new_from_timet_with_zone (new_end, FALSE, zone),
			zone ? g_strdup (i_cal_timezone_get_tzid (zone)) : NULL);

		submitted = FALSE;

		cal_comp_util_move_component_to_datetimes (parent, model, dnd_event->client, dnd_event->comp, new_dtstart, new_dtend, is_move, &submitted);

		if (submitted)
			e_cal_component_widget_set_saving_for_component (GTK_WIDGET (self), dnd_event->client, dnd_event->comp, TRUE);

		e_cal_component_datetime_free (new_dtstart);
		e_cal_component_datetime_free (new_dtend);
		e_cal_component_datetime_free (old_dtstart);
	}

	g_ptr_array_unref (dnd_events);
}

static void
e_day_view_dnd_events_to_all_day (EDayView *self,
				  GtkWidget *widget,
				  gint target_index,
				  gboolean is_move)
{
	ECalModel *model = e_calendar_view_get_model (E_CALENDAR_VIEW (self));
	GtkWidget *toplevel = gtk_widget_get_toplevel (widget);
	GtkWindow *parent = GTK_IS_WINDOW (toplevel) ? GTK_WINDOW (toplevel) : NULL;
	ICalTimezone *zone = e_cal_time_column_get_timezone (self->time_column);
	gint diff_days = e_day_view_dnd_get_diff_days (self, target_index);
	GPtrArray *dnd_events;
	gboolean submitted;
	guint ii;

	dnd_events = g_ptr_array_ref (self->dnd_events);

	for (ii = 0; ii < dnd_events->len; ii++) {
		EDayViewDndEvent *dnd_event = g_ptr_array_index (dnd_events, ii);
		ECalComponentDateTime *old_dtstart = e_cal_component_get_dtstart (dnd_event->comp);
		ECalComponentDateTime *new_dtstart, *new_dtend;
		ICalTime *itt = e_cal_component_datetime_get_value (old_dtstart);
		time_t new_start, new_end;

		i_cal_time_adjust (itt, diff_days, 0, 0, 0);
		i_cal_time_set_time (itt, 0, 0, 0);

		new_start = i_cal_time_as_timet_with_zone (itt, zone);
		new_end = new_start + (60 * 60 * 24);

		new_dtstart = e_cal_component_datetime_new_take (
			i_cal_time_new_from_timet_with_zone (new_start, TRUE, zone),
			zone ? g_strdup (i_cal_timezone_get_tzid (zone)) : NULL);
		new_dtend = e_cal_component_datetime_new_take (
			i_cal_time_new_from_timet_with_zone (new_end, TRUE, zone),
			zone ? g_strdup (i_cal_timezone_get_tzid (zone)) : NULL);

		submitted = FALSE;

		cal_comp_util_move_component_to_datetimes (parent, model, dnd_event->client, dnd_event->comp, new_dtstart, new_dtend, is_move, &submitted);

		if (submitted)
			e_cal_component_widget_set_saving_for_component (GTK_WIDGET (self), dnd_event->client, dnd_event->comp, TRUE);

		e_cal_component_datetime_free (new_dtstart);
		e_cal_component_datetime_free (new_dtend);
		e_cal_component_datetime_free (old_dtstart);
	}

	g_ptr_array_unref (dnd_events);
}

static void
e_day_view_dnd_drop_on_hourly_target (EDayView *self,
				      GtkWidget *widget,
				      gint target_index,
				      gint drop_y,
				      gboolean is_move)
{
	if (self->dnd_press_time == (time_t) -1) {
		e_day_view_dnd_events_to_timed (self, widget, target_index, drop_y, is_move);
	} else {
		time_t drop_time = e_day_view_event_to_cursor_time (self, target_index, drop_y);
		gint64 delta_seconds = (gint64) drop_time - (gint64) self->dnd_press_time;

		if (delta_seconds != 0) {
			ECalModel *model = e_calendar_view_get_model (E_CALENDAR_VIEW (self));
			GtkWidget *toplevel = gtk_widget_get_toplevel (widget);
			GtkWindow *parent = GTK_IS_WINDOW (toplevel) ? GTK_WINDOW (toplevel) : NULL;
			GPtrArray *dnd_events;
			gboolean submitted;
			guint ii;

			dnd_events = g_ptr_array_ref (self->dnd_events);

			for (ii = 0; ii < dnd_events->len; ii++) {
				EDayViewDndEvent *dnd_event = g_ptr_array_index (dnd_events, ii);

				submitted = FALSE;

				cal_comp_util_move_component_by_seconds (parent, model, dnd_event->client, dnd_event->comp, (gint) delta_seconds, is_move, &submitted);

				if (submitted)
					e_cal_component_widget_set_saving_for_component (GTK_WIDGET (self), dnd_event->client, dnd_event->comp, TRUE);
			}

			g_ptr_array_unref (dnd_events);
		}
	}
}

static gboolean
e_day_view_column_button_press_cb (GtkWidget *widget,
				   GdkEventButton *event,
				   gpointer user_data)
{
	EDayView *self = user_data;
	ECalDayColumn *column = E_CAL_DAY_COLUMN (widget);
	ECalComponentWidget *comp_widget;
	gboolean extend, inside_selection;
	gint changed_index;
	guint division;
	time_t new_cursor, new_anchor, new_start, new_end;

	if (event->button != GDK_BUTTON_PRIMARY && event->button != GDK_BUTTON_SECONDARY)
		return GDK_EVENT_PROPAGATE;

	if (e_day_view_event_targets_editing_widget ((GdkEvent *) event))
		return GDK_EVENT_PROPAGATE;

	changed_index = e_day_view_get_column_index (self, column);
	if (changed_index < 0)
		return GDK_EVENT_PROPAGATE;

	comp_widget = e_day_view_find_component_widget_at (
		GTK_CONTAINER (column), (gint) event->x, (gint) event->y);

	new_cursor = e_day_view_event_to_cursor_time (self, changed_index, (gint) event->y);
	inside_selection = self->has_selection &&
		!e_day_view_all_day_area_get_selection (self->all_day_area, NULL, NULL) &&
		new_cursor >= self->selected_start && new_cursor < self->selected_end;

	if (event->type == GDK_BUTTON_PRESS && gdk_event_triggers_context_menu ((GdkEvent *) event)) {
		if (!comp_widget || !e_cal_component_widget_is_editing (comp_widget)) {
			self->suppress_focus_in_default_selection = TRUE;
			gtk_widget_grab_focus (widget);
			self->suppress_focus_in_default_selection = FALSE;
		}

		if (comp_widget) {
			e_day_view_right_click_select_event (self,
				e_cal_component_widget_get_client (comp_widget),
				e_cal_component_widget_get_component (comp_widget));

			day_view_set_selected_time_range (E_CALENDAR_VIEW (self), 0, 0);
		} else {
			e_day_view_clear_event_selection (self);

			if (!inside_selection) {
				division = e_cal_time_column_get_time_division_minutes (self->time_column);

				self->has_selection = TRUE;
				self->anchor_time = new_cursor;
				self->cursor_time = new_cursor;

				day_view_set_selected_time_range (E_CALENDAR_VIEW (self),
					new_cursor, new_cursor + ((time_t) division * 60));
			}
		}

		e_day_view_show_popup_menu (self, (GdkEvent *) event);

		return GDK_EVENT_STOP;
	}

	if (event->button != GDK_BUTTON_PRIMARY)
		return GDK_EVENT_PROPAGATE;

	if (comp_widget && e_cal_component_widget_is_editing (comp_widget))
		return GDK_EVENT_PROPAGATE;

	if (comp_widget) {
		ECalClient *client = e_cal_component_widget_get_client (comp_widget);
		ECalComponent *comp = e_cal_component_widget_get_component (comp_widget);

		if (event->type == GDK_2BUTTON_PRESS)
			e_day_view_open_event_widget (self, client, comp);
		else if (!e_day_view_start_resize (self, comp_widget, client, comp, changed_index, event)) {
			time_t press_time = e_day_view_event_to_cursor_time (self, changed_index, (gint) event->y);
			gboolean edit_candidate = e_calendar_view_is_edit_candidate (E_CALENDAR_VIEW (self), comp_widget, event);

			e_day_view_arm_event_dnd (self, comp_widget, client, comp, changed_index, press_time, event);
			self->dnd_edit_candidate = edit_candidate;
			e_day_view_click_select_event (self, client, comp, event->state,
				changed_index, E_DAY_VIEW_FOCUS_PART_HOURLY, GTK_WIDGET (comp_widget));
		}

		return GDK_EVENT_STOP;
	}

	self->suppress_focus_in_default_selection = TRUE;
	gtk_widget_grab_focus (widget);
	self->suppress_focus_in_default_selection = FALSE;

	e_day_view_clear_event_selection (self);

	if (event->type == GDK_2BUTTON_PRESS) {
		e_calendar_view_new_appointment (E_CALENDAR_VIEW (self),
			calendar_config_get_prefer_meeting () ? E_NEW_APPOINTMENT_FLAG_MEETING : 0);
		return GDK_EVENT_STOP;
	}

	extend = (event->state & GDK_SHIFT_MASK) != 0;

	division = e_cal_time_column_get_time_division_minutes (self->time_column);
	new_anchor = (extend && self->has_selection) ? self->anchor_time : new_cursor;

	self->anchor_time = new_anchor;
	self->cursor_time = new_cursor;
	self->dragging = TRUE;

	e_day_view_start_autoscroll (self);

	if (!extend && inside_selection)
		return GDK_EVENT_STOP;

	self->has_selection = TRUE;

	new_start = MIN (new_anchor, new_cursor);
	new_end = MAX (new_anchor, new_cursor) + ((time_t) division * 60);

	day_view_set_selected_time_range (E_CALENDAR_VIEW (self), new_start, new_end);

	e_day_view_scroll_into_view (self, new_cursor);

	return GDK_EVENT_STOP;
}

static GdkCursor *
e_day_view_get_resize_cursor (EDayView *self)
{
	if (!self->resize_cursor)
		self->resize_cursor = gdk_cursor_new_from_name (gtk_widget_get_display (GTK_WIDGET (self)), "ns-resize");

	return self->resize_cursor;
}

static void
e_day_view_update_hover_cursor (EDayView *self,
				ECalDayColumn *column,
				gint event_x,
				gint event_y)
{
	ECalComponentWidget *comp_widget = NULL;
	ECalendarViewPosition pos = E_CALENDAR_VIEW_POS_NONE;

	if (e_calendar_view_get_allow_event_dnd (E_CALENDAR_VIEW (self)))
		comp_widget = e_day_view_find_component_widget_at (GTK_CONTAINER (column), event_x, event_y);

	if (comp_widget && !e_cal_component_widget_get_saving (comp_widget) &&
	    !e_cal_component_widget_is_editing (comp_widget) &&
	    !e_client_is_readonly (E_CLIENT (e_cal_component_widget_get_client (comp_widget))))
		pos = e_day_view_get_resize_edge (comp_widget, event_y);

	if (pos == E_CALENDAR_VIEW_POS_TOP_EDGE || pos == E_CALENDAR_VIEW_POS_BOTTOM_EDGE)
		gdk_window_set_cursor (gtk_widget_get_window (GTK_WIDGET (column)), e_day_view_get_resize_cursor (self));
	else
		gdk_window_set_cursor (gtk_widget_get_window (GTK_WIDGET (column)), NULL);
}

static gboolean
e_day_view_column_leave_notify_cb (GtkWidget *widget,
				   GdkEventCrossing *event,
				   gpointer user_data)
{
	EDayView *self = user_data;

	if (self->resize_drag_pos == E_CALENDAR_VIEW_POS_NONE)
		gdk_window_set_cursor (gtk_widget_get_window (widget), NULL);

	return GDK_EVENT_PROPAGATE;
}

static gboolean
e_day_view_column_motion_notify_cb (GtkWidget *widget,
				    GdkEventMotion *event,
				    gpointer user_data)
{
	EDayView *self = user_data;
	GtkAllocation allocation;
	gint grid_x, day_index;
	time_t new_cursor, new_start, new_end;
	guint division;

	if (self->resize_drag_pos != E_CALENDAR_VIEW_POS_NONE) {
		e_day_view_update_resize (self, (gint) event->y);
		return GDK_EVENT_STOP;
	}

	if (!self->dnd_started && self->dnd_events && self->dnd_events->len > 0 && self->dnd_widget &&
	    gtk_drag_check_threshold (widget, self->dnd_press_x, self->dnd_press_y, (gint) event->x, (gint) event->y)) {
		if (e_calendar_view_get_allow_event_dnd (E_CALENDAR_VIEW (self)) &&
		    !e_cal_component_widget_get_saving (self->dnd_widget)) {
			e_day_view_begin_event_dnd (self, widget, event);
		} else {
			e_day_view_disarm_event_dnd (self);
		}

		return GDK_EVENT_STOP;
	}

	if (!self->dragging) {
		e_day_view_update_hover_cursor (self, E_CAL_DAY_COLUMN (widget), (gint) event->x, (gint) event->y);
		return GDK_EVENT_PROPAGATE;
	}

	gtk_widget_get_allocation (widget, &allocation);
	grid_x = allocation.x + (gint) event->x;
	day_index = e_day_view_grid_x_to_day_index (self, grid_x);

	new_cursor = e_day_view_event_to_cursor_time (self, day_index, (gint) event->y);

	if (new_cursor == self->cursor_time)
		return GDK_EVENT_STOP;

	self->cursor_time = new_cursor;

	division = e_cal_time_column_get_time_division_minutes (self->time_column);
	new_start = MIN (self->anchor_time, new_cursor);
	new_end = MAX (self->anchor_time, new_cursor) + ((time_t) division * 60);

	day_view_set_selected_time_range (E_CALENDAR_VIEW (self), new_start, new_end);

	e_day_view_scroll_into_view (self, new_cursor);

	return GDK_EVENT_STOP;
}

static gboolean
e_day_view_column_button_release_cb (GtkWidget *widget,
				     GdkEventButton *event,
				     gpointer user_data)
{
	EDayView *self = user_data;

	if (self->resize_drag_pos != E_CALENDAR_VIEW_POS_NONE) {
		if (event->button != GDK_BUTTON_PRIMARY)
			return GDK_EVENT_PROPAGATE;

		e_day_view_finish_resize (self);

		return GDK_EVENT_STOP;
	}

	if (!self->dnd_started && self->dnd_edit_candidate && self->dnd_widget &&
	    event->button == GDK_BUTTON_PRIMARY)
		e_calendar_view_arm_begin_editing (E_CALENDAR_VIEW (self), self->dnd_widget);

	e_day_view_disarm_event_dnd (self);

	if (!self->dragging || event->button != GDK_BUTTON_PRIMARY)
		return GDK_EVENT_PROPAGATE;

	self->dragging = FALSE;

	if (self->resize_drag_pos == E_CALENDAR_VIEW_POS_NONE && !self->dnd_started)
		e_day_view_stop_autoscroll (self);

	return GDK_EVENT_STOP;
}

static void
e_day_view_column_drag_end_cb (GtkWidget *widget,
			       GdkDragContext *context,
			       gpointer user_data)
{
	EDayView *self = user_data;

	e_day_view_all_day_area_set_drag_target_day (self->all_day_area, -1);

	e_day_view_disarm_event_dnd (self);
}

#define E_DAY_VIEW_AUTOSCROLL_EDGE 15
#define E_DAY_VIEW_AUTOSCROLL_INTERVAL_MS 150

static gboolean
e_day_view_update_above_all_day_area (EDayView *self,
				      gint *out_day_index,
				      gint *out_col_y)
{
	GtkWidget *toplevel;
	GdkWindow *toplevel_window;
	GdkSeat *seat;
	GdkDevice *device;
	gint root_x, root_y, body_x, col_y, day_index;

	toplevel = gtk_widget_get_toplevel (GTK_WIDGET (self));
	toplevel_window = GTK_IS_WINDOW (toplevel) ? gtk_widget_get_window (toplevel) : NULL;
	if (!toplevel_window)
		return FALSE;

	seat = gdk_display_get_default_seat (gtk_widget_get_display (GTK_WIDGET (self)));
	device = gdk_seat_get_pointer (seat);

	gdk_window_get_device_position (toplevel_window, device, &root_x, &root_y, NULL);

	if (!gtk_widget_translate_coordinates (toplevel, self->body_box, root_x, root_y, &body_x, NULL))
		return FALSE;

	day_index = (self->resize_drag_pos != E_CALENDAR_VIEW_POS_NONE) ?
		self->resize_day_index : e_day_view_grid_x_to_day_index (self, body_x);

	if (!gtk_widget_translate_coordinates (toplevel, GTK_WIDGET (self->day_columns[day_index]), root_x, root_y, &body_x, &col_y))
		return FALSE;

	if (!self->dnd_started)
		self->above_all_day_area = col_y < 0;

	if (out_day_index)
		*out_day_index = day_index;
	if (out_col_y)
		*out_col_y = col_y;

	return TRUE;
}

static gboolean
e_day_view_autoscroll_cb (gpointer user_data)
{
	EDayView *self = E_DAY_VIEW (user_data);
	gdouble value, page_size, offset;
	gint col_y, day_index;

	if (!self->dragging && self->resize_drag_pos == E_CALENDAR_VIEW_POS_NONE && !self->dnd_started) {
		self->autoscroll_id = 0;
		return G_SOURCE_REMOVE;
	}

	if (!e_day_view_update_above_all_day_area (self, &day_index, &col_y))
		return G_SOURCE_CONTINUE;

	if (self->above_all_day_area)
		return G_SOURCE_CONTINUE;

	value = gtk_adjustment_get_value (self->shared_vadjustment);
	page_size = gtk_adjustment_get_page_size (self->shared_vadjustment);

	offset = (gdouble) col_y - (value + 2.0 * E_DAY_VIEW_AUTOSCROLL_EDGE);
	if (offset > 0.0) {
		offset = (gdouble) col_y - (value + page_size - 2.0 * E_DAY_VIEW_AUTOSCROLL_EDGE);
		if (offset < 0.0)
			offset = 0.0;
	}

	if (offset != 0.0)
		gtk_adjustment_set_value (self->shared_vadjustment, MAX (value + offset, 0.0));

	if (self->resize_drag_pos != E_CALENDAR_VIEW_POS_NONE) {
		e_day_view_update_resize (self, col_y);
	} else if (self->dragging) {
		time_t new_cursor = e_day_view_event_to_cursor_time (self, day_index, col_y);

		if (new_cursor != self->cursor_time) {
			guint division = e_cal_time_column_get_time_division_minutes (self->time_column);
			time_t new_start, new_end;

			self->cursor_time = new_cursor;

			new_start = MIN (self->anchor_time, new_cursor);
			new_end = MAX (self->anchor_time, new_cursor) + ((time_t) division * 60);

			day_view_set_selected_time_range (E_CALENDAR_VIEW (self), new_start, new_end);
		}
	} else if (self->dnd_started) {
		gboolean can_drop = e_day_view_dnd_target_can_drop (self, day_index, TRUE);

		if (can_drop && self->dnd_preview_active && day_index == self->dnd_from_day_index) {
			time_t cursor_time = e_day_view_event_to_cursor_time (self, day_index, col_y);

			e_day_view_stop_column_dnd_preview (self);
			e_day_view_update_dnd_preview (self, self->dnd_orig_start + (cursor_time - self->dnd_press_time));
		} else if (can_drop && self->dnd_preview_active) {
			time_t cursor_time = e_day_view_event_to_cursor_time (self, day_index, col_y);
			time_t candidate_start = self->dnd_orig_start + (cursor_time - self->dnd_press_time);
			time_t candidate_end = candidate_start + ((time_t) self->dnd_orig_duration_minutes * 60);

			e_day_view_update_column_dnd_preview (self, day_index, candidate_start, candidate_end);
		} else if (can_drop && self->dnd_press_time == (time_t) -1) {
			guint division = e_cal_time_column_get_time_division_minutes (self->time_column);
			time_t candidate_start = e_day_view_event_to_cursor_time (self, day_index, col_y);
			time_t candidate_end = candidate_start + ((time_t) division * 60);

			e_day_view_apply_shorten_time (E_CALENDAR_VIEW_POS_BOTTOM_EDGE, &candidate_start, &candidate_end);
			e_day_view_apply_shorten_time (E_CALENDAR_VIEW_POS_TOP_EDGE, &candidate_start, &candidate_end);

			e_day_view_update_column_dnd_preview (self, day_index, candidate_start, candidate_end);
		} else {
			e_day_view_stop_column_dnd_preview (self);
		}
	}

	return G_SOURCE_CONTINUE;
}

static void
e_day_view_start_autoscroll (EDayView *self)
{
	if (self->autoscroll_id == 0)
		self->autoscroll_id = g_timeout_add (E_DAY_VIEW_AUTOSCROLL_INTERVAL_MS, e_day_view_autoscroll_cb, self);
}

static void
e_day_view_stop_autoscroll (EDayView *self)
{
	if (self->autoscroll_id != 0) {
		g_source_remove (self->autoscroll_id);
		self->autoscroll_id = 0;
	}
}

static gboolean
e_day_view_column_drag_motion_cb (GtkWidget *widget,
				  GdkDragContext *context,
				  gint xx,
				  gint yy,
				  guint drag_time,
				  gpointer user_data)
{
	EDayView *self = user_data;
	gint target_index = e_day_view_get_column_index (self, E_CAL_DAY_COLUMN (widget));
	gboolean can_drop;

	e_day_view_dnd_adopt_foreign (self);

	if (!self->dnd_events && e_calendar_view_drag_target_is_calendar (widget, context)) {
		gdk_drag_status (context, GDK_ACTION_COPY, drag_time);
		return TRUE;
	}

	self->above_all_day_area = FALSE;

	can_drop = e_day_view_dnd_target_can_drop (self, target_index, TRUE);

	gdk_drag_status (context, can_drop ? e_day_view_dnd_pick_action (widget, context) : 0, drag_time);

	if (can_drop && self->dnd_preview_active && target_index == self->dnd_from_day_index) {
		time_t cursor_time = e_day_view_event_to_cursor_time (self, target_index, yy);

		e_day_view_stop_column_dnd_preview (self);
		e_day_view_update_dnd_preview (self, self->dnd_orig_start + (cursor_time - self->dnd_press_time));
	} else if (can_drop && self->dnd_preview_active) {
		time_t cursor_time = e_day_view_event_to_cursor_time (self, target_index, yy);
		time_t candidate_start = self->dnd_orig_start + (cursor_time - self->dnd_press_time);
		time_t candidate_end = candidate_start + ((time_t) self->dnd_orig_duration_minutes * 60);

		e_day_view_update_column_dnd_preview (self, target_index, candidate_start, candidate_end);
	} else if (can_drop && self->dnd_press_time == (time_t) -1) {
		guint division = e_cal_time_column_get_time_division_minutes (self->time_column);
		time_t candidate_start = e_day_view_event_to_cursor_time (self, target_index, yy);
		time_t candidate_end = candidate_start + ((time_t) division * 60);

		e_day_view_apply_shorten_time (E_CALENDAR_VIEW_POS_BOTTOM_EDGE, &candidate_start, &candidate_end);
		e_day_view_apply_shorten_time (E_CALENDAR_VIEW_POS_TOP_EDGE, &candidate_start, &candidate_end);

		e_day_view_update_column_dnd_preview (self, target_index, candidate_start, candidate_end);
	} else {
		e_day_view_stop_column_dnd_preview (self);
	}

	return TRUE;
}

static void
e_day_view_column_drag_leave_cb (GtkWidget *widget,
				 GdkDragContext *context,
				 guint drag_time,
				 gpointer user_data)
{
	EDayView *self = user_data;

	if (self->dnd_foreign)
		e_day_view_disarm_event_dnd (self);
	else
		e_day_view_stop_column_dnd_preview (self);
}

static gboolean
e_day_view_column_drag_drop_cb (GtkWidget *widget,
				GdkDragContext *context,
				gint xx,
				gint yy,
				guint drag_time,
				gpointer user_data)
{
	EDayView *self = user_data;
	gint target_index = e_day_view_get_column_index (self, E_CAL_DAY_COLUMN (widget));
	gboolean can_drop;

	e_day_view_dnd_adopt_foreign (self);

	if (!self->dnd_events)
		return FALSE;

	can_drop = e_day_view_dnd_target_can_drop (self, target_index, TRUE);

	e_day_view_stop_column_dnd_preview (self);

	if (can_drop)
		e_day_view_dnd_drop_on_hourly_target (self, widget, target_index, yy,
			gdk_drag_context_get_selected_action (context) == GDK_ACTION_MOVE);

	if (self->dnd_foreign)
		e_day_view_disarm_event_dnd (self);

	gtk_drag_finish (context, can_drop, FALSE, drag_time);

	return FALSE;
}

static gboolean
e_day_view_all_day_drag_motion_cb (GtkWidget *widget,
				   GdkDragContext *context,
				   gint xx,
				   gint yy,
				   guint drag_time,
				   gpointer user_data)
{
	EDayView *self = user_data;
	gint target_index = e_day_view_all_day_area_get_day_index_at_x (self->all_day_area, xx);
	gboolean can_drop, can_preview;

	e_day_view_dnd_adopt_foreign (self);

	if (!self->dnd_events && e_calendar_view_drag_target_is_calendar (widget, context)) {
		gdk_drag_status (context, GDK_ACTION_COPY, drag_time);
		return TRUE;
	}

	can_drop = e_day_view_dnd_target_can_drop (self, target_index, self->dnd_press_time != (time_t) -1);
	can_preview = e_day_view_dnd_target_can_drop (self, target_index, TRUE);

	self->above_all_day_area = TRUE;

	gdk_drag_status (context, can_drop ? e_day_view_dnd_pick_action (widget, context) : 0, drag_time);

	e_day_view_all_day_area_set_drag_target_day (self->all_day_area, can_drop ? target_index : -1);

	e_day_view_stop_column_dnd_preview (self);

	if (self->dnd_widget)
		gtk_widget_hide (GTK_WIDGET (self->dnd_widget));

	if (can_preview && self->dnd_events && self->dnd_events->len > 0) {
		EDayViewDndEvent *dnd_event = g_ptr_array_index (self->dnd_events, 0);

		e_day_view_all_day_area_set_dnd_preview (self->all_day_area, dnd_event->client, dnd_event->comp, target_index);
	} else {
		e_day_view_all_day_area_stop_dnd_preview (self->all_day_area);
	}

	return TRUE;
}

static void
e_day_view_all_day_drag_leave_cb (GtkWidget *widget,
				  GdkDragContext *context,
				  guint drag_time,
				  gpointer user_data)
{
	EDayView *self = user_data;

	self->above_all_day_area = FALSE;

	e_day_view_all_day_area_set_drag_target_day (self->all_day_area, -1);
	e_day_view_all_day_area_stop_dnd_preview (self->all_day_area);

	if (self->dnd_foreign)
		e_day_view_disarm_event_dnd (self);
}

static gboolean
e_day_view_all_day_drag_drop_cb (GtkWidget *widget,
				 GdkDragContext *context,
				 gint xx,
				 gint yy,
				 guint drag_time,
				 gpointer user_data)
{
	EDayView *self = user_data;
	gint target_index = e_day_view_all_day_area_get_day_index_at_x (self->all_day_area, xx);
	gboolean can_drop;

	e_day_view_dnd_adopt_foreign (self);

	if (!self->dnd_events)
		return FALSE;

	can_drop = e_day_view_dnd_target_can_drop (self, target_index, self->dnd_press_time != (time_t) -1);

	e_day_view_all_day_area_set_drag_target_day (self->all_day_area, -1);
	e_day_view_all_day_area_stop_dnd_preview (self->all_day_area);

	if (can_drop) {
		gboolean is_move = gdk_drag_context_get_selected_action (context) == GDK_ACTION_MOVE;

		if (e_day_view_dnd_events_are_all_day (self->dnd_events))
			e_day_view_dnd_move_events (self, widget, target_index, is_move);
		else
			e_day_view_dnd_events_to_all_day (self, widget, target_index, is_move);
	}

	if (self->dnd_foreign)
		e_day_view_disarm_event_dnd (self);

	gtk_drag_finish (context, can_drop, FALSE, drag_time);

	return FALSE;
}

static void
e_day_view_column_drag_data_get_cb (GtkWidget *widget,
				    GdkDragContext *context,
				    GtkSelectionData *selection_data,
				    guint info,
				    guint drag_time,
				    gpointer user_data)
{
	EDayView *self = user_data;
	ECalClient *client;
	ICalComponent *vcal;
	gchar *comp_str;
	guint ii;

	if (info != 1 || !self->dnd_events || self->dnd_events->len == 0)
		return;

	client = e_day_view_dnd_events_get_common_client (self->dnd_events);
	if (!client)
		return;

	vcal = e_cal_util_new_top_level ();

	for (ii = 0; ii < self->dnd_events->len; ii++) {
		EDayViewDndEvent *dnd_event = g_ptr_array_index (self->dnd_events, ii);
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

static time_t
e_day_view_get_default_hourly_start (EDayView *self,
				     gint day_index)
{
	GPtrArray *items = e_cal_day_column_get_ordered_items (self->day_columns[day_index]);

	if (items && items->len > 0) {
		ECalComponentBagItem *item = g_ptr_array_index (items, items->len - 1);

		return e_day_view_round_down_to_division (self, day_index, item->start);
	} else {
		ICalTimezone *zone = e_cal_time_column_get_timezone (self->time_column);
		ICalTime *now_tt = i_cal_time_new_current_with_zone (zone);
		gint seconds_of_day;
		time_t candidate;

		seconds_of_day = i_cal_time_get_hour (now_tt) * 3600 +
			i_cal_time_get_minute (now_tt) * 60 +
			i_cal_time_get_second (now_tt);
		g_clear_object (&now_tt);

		candidate = self->day_starts[day_index] + seconds_of_day;

		return e_day_view_round_down_to_division (self, day_index, candidate);
	}
}

static gboolean
e_day_view_column_focus_in_cb (GtkWidget *widget,
			       GdkEventFocus *event,
			       gpointer user_data)
{
	EDayView *self = user_data;
	ECalDayColumn *column = E_CAL_DAY_COLUMN (widget);
	gint target_index;
	guint division;

	target_index = e_day_view_get_column_index (self, column);
	if (target_index < 0)
		return GDK_EVENT_PROPAGATE;

	if (self->suppress_focus_in_default_selection) {
		self->suppress_focus_in_default_selection = FALSE;
		return GDK_EVENT_PROPAGATE;
	}

	e_day_view_clear_event_selection (self);

	/* Getting focus with no cursor cell yet (eg. Tab into the grid from
	 * outside it) should still show one, instead of leaving the column
	 * blank until the first arrow key press. */
	if (!self->has_selection || self->selected_start < self->day_starts[target_index] ||
	    self->selected_start >= self->day_ends[target_index]) {
		time_t default_start = e_day_view_get_default_hourly_start (self, target_index);

		division = e_cal_time_column_get_time_division_minutes (self->time_column);

		self->anchor_time = default_start;
		self->cursor_time = default_start;

		day_view_set_selected_time_range (E_CALENDAR_VIEW (self),
			self->cursor_time, self->cursor_time + ((time_t) division * 60));
	}

	e_day_view_scroll_into_view (self, self->cursor_time);

	return GDK_EVENT_PROPAGATE;
}

static void
e_day_view_column_marcus_bains_tick_cb (ECalDayColumn *column,
					gpointer user_data)
{
	EDayView *self = user_data;

	e_day_view_update_marcus_bains_columns (self);
	e_day_view_update_work_day_columns (self);
}

static gboolean
e_day_view_all_day_area_button_press_cb (GtkWidget *widget,
					 GdkEventButton *event,
					 gpointer user_data)
{
	EDayView *self = user_data;
	ECalComponentWidget *comp_widget;
	gint changed_index = -1;
	gint sel_start_index = -1, sel_end_index = -1;
	gboolean inside_selection;

	if (event->button != GDK_BUTTON_PRIMARY && event->button != GDK_BUTTON_SECONDARY)
		return GDK_EVENT_PROPAGATE;

	if (e_day_view_event_targets_editing_widget ((GdkEvent *) event))
		return GDK_EVENT_PROPAGATE;

	comp_widget = E_CAL_COMPONENT_WIDGET (e_day_view_all_day_area_find_item_widget_at (
		self->all_day_area, (gint) event->x, (gint) event->y, &changed_index));

	if (event->type == GDK_BUTTON_PRESS && gdk_event_triggers_context_menu ((GdkEvent *) event)) {
		if (!comp_widget || !e_cal_component_widget_is_editing (comp_widget)) {
			self->suppress_focus_in_default_selection = TRUE;
			gtk_widget_grab_focus (GTK_WIDGET (self->all_day_area));
			self->suppress_focus_in_default_selection = FALSE;
		}

		if (comp_widget) {
			e_day_view_right_click_select_event (self,
				e_cal_component_widget_get_client (comp_widget),
				e_cal_component_widget_get_component (comp_widget));

			day_view_set_selected_time_range (E_CALENDAR_VIEW (self), 0, 0);
		} else if (changed_index >= 0) {
			e_day_view_clear_event_selection (self);

			day_view_set_selected_time_range (E_CALENDAR_VIEW (self),
				self->day_starts[changed_index], self->day_ends[changed_index]);
		}

		e_day_view_show_popup_menu (self, (GdkEvent *) event);

		return GDK_EVENT_STOP;
	}

	if (event->button != GDK_BUTTON_PRIMARY)
		return GDK_EVENT_PROPAGATE;

	if (comp_widget && e_cal_component_widget_is_editing (comp_widget))
		return GDK_EVENT_PROPAGATE;

	if (comp_widget) {
		ECalClient *client = e_cal_component_widget_get_client (comp_widget);
		ECalComponent *comp = e_cal_component_widget_get_component (comp_widget);

		if (event->type == GDK_2BUTTON_PRESS)
			e_day_view_open_event_widget (self, client, comp);
		else {
			gboolean edit_candidate = e_calendar_view_is_edit_candidate (E_CALENDAR_VIEW (self), comp_widget, event);

			e_day_view_arm_event_dnd (self, comp_widget, client, comp, changed_index, (time_t) -1, event);
			self->dnd_edit_candidate = edit_candidate;
			e_day_view_click_select_event (self, client, comp, event->state,
				changed_index, E_DAY_VIEW_FOCUS_PART_ALL_DAY, GTK_WIDGET (comp_widget));
		}

		return GDK_EVENT_STOP;
	}

	if (changed_index < 0)
		return GDK_EVENT_PROPAGATE;

	e_day_view_remember_focus (self, changed_index, E_DAY_VIEW_FOCUS_PART_ALL_DAY, NULL, NULL);
	gtk_widget_grab_focus (GTK_WIDGET (self->all_day_area));

	e_day_view_clear_event_selection (self);

	inside_selection = e_day_view_all_day_area_get_selection (self->all_day_area, &sel_start_index, &sel_end_index) &&
		changed_index >= sel_start_index && changed_index <= sel_end_index;

	self->all_day_dragging = TRUE;

	if (!inside_selection)
		e_day_view_all_day_area_begin_drag_selection (self->all_day_area, changed_index);

	if (event->type == GDK_2BUTTON_PRESS) {
		gboolean had_selection = self->has_selection;
		time_t old_selected_start = self->selected_start;
		time_t old_selected_end = self->selected_end;
		gint event_start_index = inside_selection ? sel_start_index : changed_index;
		gint event_end_index = inside_selection ? sel_end_index : changed_index;

		self->has_selection = TRUE;
		self->selected_start = self->day_starts[event_start_index];
		self->selected_end = self->day_ends[event_end_index];

		e_calendar_view_new_appointment (E_CALENDAR_VIEW (self),
			E_NEW_APPOINTMENT_FLAG_ALL_DAY |
			(calendar_config_get_prefer_meeting () ? E_NEW_APPOINTMENT_FLAG_MEETING : 0));

		self->has_selection = had_selection;
		self->selected_start = old_selected_start;
		self->selected_end = old_selected_end;
	}

	return GDK_EVENT_STOP;
}

static gboolean
e_day_view_all_day_area_motion_notify_cb (GtkWidget *widget,
					  GdkEventMotion *event,
					  gpointer user_data)
{
	EDayView *self = user_data;

	if (self->all_day_dragging) {
		gint day_index = e_day_view_all_day_area_get_day_index_at_x (self->all_day_area, (gint) event->x);

		e_day_view_all_day_area_extend_drag_selection (self->all_day_area, day_index);

		return GDK_EVENT_STOP;
	}

	if (!self->dnd_started && self->dnd_events && self->dnd_events->len > 0 && self->dnd_widget &&
	    gtk_drag_check_threshold (widget, self->dnd_press_x, self->dnd_press_y, (gint) event->x, (gint) event->y)) {
		if (e_calendar_view_get_allow_event_dnd (E_CALENDAR_VIEW (self)) &&
		    !e_cal_component_widget_get_saving (self->dnd_widget)) {
			e_day_view_begin_event_dnd (self, widget, event);
		} else {
			e_day_view_disarm_event_dnd (self);
		}

		return GDK_EVENT_STOP;
	}

	return GDK_EVENT_PROPAGATE;
}

static gboolean
e_day_view_all_day_area_button_release_cb (GtkWidget *widget,
					   GdkEventButton *event,
					   gpointer user_data)
{
	EDayView *self = user_data;

	if (self->all_day_dragging) {
		self->all_day_dragging = FALSE;

		return GDK_EVENT_STOP;
	}

	if (!self->dnd_started && self->dnd_edit_candidate && self->dnd_widget &&
	    event->button == GDK_BUTTON_PRIMARY)
		e_calendar_view_arm_begin_editing (E_CALENDAR_VIEW (self), self->dnd_widget);

	e_day_view_disarm_event_dnd (self);

	return GDK_EVENT_PROPAGATE;
}

static void
e_day_view_type_ahead_free (gpointer ptr)
{
	EDayViewTypeAhead *tad = ptr;

	if (!tad)
		return;

	g_clear_object (&tad->day_view);
	g_free (tad->key_event);
	g_clear_object (&tad->column);
	g_clear_object (&tad->all_day_area);
	g_clear_object (&tad->client);
	g_free (tad->uid);
	g_free (tad);
}

static void
e_day_view_type_ahead_remove (EDayViewTypeAhead *tad)
{
	ECalendarViewSelectionData key = { tad->client, NULL, tad->uid, NULL };
	GPtrArray *items;
	gint item_index;
	GtkWidget *widget = NULL;

	items = tad->part == E_DAY_VIEW_FOCUS_PART_ALL_DAY ?
		e_day_view_all_day_area_get_ordered_items (tad->all_day_area) :
		e_cal_day_column_get_ordered_items (tad->column);
	item_index = e_day_view_find_item_index (items, &key);
	if (item_index >= 0) {
		ECalComponentBagItem *item = g_ptr_array_index (items, item_index);

		widget = tad->part == E_DAY_VIEW_FOCUS_PART_ALL_DAY ?
			e_day_view_all_day_area_get_item_widget (item) :
			e_cal_day_column_get_item_widget (item);
	}

	if (widget && gtk_widget_has_focus (widget)) {
		GtkWidget *part_container;

		if (tad->part == E_DAY_VIEW_FOCUS_PART_ALL_DAY)
			part_container = GTK_WIDGET (tad->all_day_area);
		else
			part_container = GTK_WIDGET (tad->column);

		gtk_widget_grab_focus (part_container);
	}

	if (tad->part == E_DAY_VIEW_FOCUS_PART_ALL_DAY)
		e_day_view_all_day_area_remove_component (tad->all_day_area, tad->client, tad->uid, NULL);
	else
		e_cal_day_column_remove_component (tad->column, tad->client, tad->uid, NULL);
}

static void
e_day_view_type_ahead_editing_stopped_cb (ECalComponentWidget *widget,
					  gpointer user_data)
{
	EDayViewTypeAhead *tad = user_data;

	if (!tad->committed)
		e_day_view_type_ahead_remove (tad);
}

static void
e_day_view_type_ahead_finish_saving (gpointer user_data)
{
	EDayViewTypeAhead *tad = user_data;

	e_day_view_type_ahead_remove (tad);
}

static void
e_day_view_type_ahead_default_component_cb (ECalModel *model,
					    ECalClient *client,
					    ICalComponent *default_component,
					    gpointer user_data)
{
	EDayViewTypeAhead *tad = user_data;
	EDayView *self = tad->day_view;
	ECalComponent *comp;
	ECalComponentDateTime *dt;
	ICalTimezone *zone;
	ECalendarViewSelectionData *key;
	GPtrArray *items;
	gint item_index;
	ECalComponentBagItem *item;
	GtkWidget *widget;
	GdkEventKey *key_event;

	if (!tad->tried_fallback && e_client_is_readonly (E_CLIENT (client))) {
		tad->tried_fallback = TRUE;

		e_cal_ops_get_default_component (model, NULL,
			tad->part == E_DAY_VIEW_FOCUS_PART_ALL_DAY,
			e_day_view_type_ahead_default_component_cb, tad, NULL);
		return;
	}

	if (tad->day_index < 0 || tad->day_index >= self->days_shown) {
		e_day_view_type_ahead_free (tad);
		return;
	}

	comp = e_cal_component_new_from_icalcomponent (i_cal_component_clone (default_component));
	g_return_if_fail (comp != NULL);

	zone = e_cal_model_get_timezone (model);

	e_cal_component_set_transparency (comp,
		tad->part == E_DAY_VIEW_FOCUS_PART_ALL_DAY ?
		E_CAL_COMPONENT_TRANSP_TRANSPARENT : E_CAL_COMPONENT_TRANSP_OPAQUE);

	if (tad->part == E_DAY_VIEW_FOCUS_PART_ALL_DAY) {
		gint end_day_index = tad->end_day_index >= tad->day_index ? tad->end_day_index : tad->day_index;

		dt = e_cal_component_datetime_new_take (
			i_cal_time_new_from_timet_with_zone (self->day_starts[tad->day_index], TRUE, zone), NULL);
		e_cal_component_set_dtstart (comp, dt);
		e_cal_component_datetime_free (dt);

		dt = e_cal_component_datetime_new_take (
			i_cal_time_new_from_timet_with_zone (self->day_ends[end_day_index], TRUE, zone), NULL);
		e_cal_component_set_dtend (comp, dt);
		e_cal_component_datetime_free (dt);
	} else {
		guint start_minute = 0, end_minute = 0;
		time_t start_tt, end_tt;
		const gchar *tzid;

		e_cal_day_column_get_selection (self->day_columns[tad->day_index], &start_minute, &end_minute);

		start_tt = self->day_starts[tad->day_index] + ((time_t) start_minute * 60);
		end_tt = self->day_starts[tad->day_index] + ((time_t) end_minute * 60);

		e_day_view_apply_shorten_time (E_CALENDAR_VIEW_POS_BOTTOM_EDGE, &start_tt, &end_tt);
		e_day_view_apply_shorten_time (E_CALENDAR_VIEW_POS_TOP_EDGE, &start_tt, &end_tt);

		tzid = zone ? i_cal_timezone_get_tzid (zone) : NULL;

		dt = e_cal_component_datetime_new_take (
			i_cal_time_new_from_timet_with_zone (start_tt, FALSE, zone), g_strdup (tzid));
		e_cal_component_set_dtstart (comp, dt);
		e_cal_component_datetime_free (dt);

		dt = e_cal_component_datetime_new_take (
			i_cal_time_new_from_timet_with_zone (end_tt, FALSE, zone), g_strdup (tzid));
		e_cal_component_set_dtend (comp, dt);
		e_cal_component_datetime_free (dt);
	}

	if (tad->part == E_DAY_VIEW_FOCUS_PART_ALL_DAY)
		e_day_view_all_day_area_add_component (self->all_day_area, client, comp);
	else
		e_cal_day_column_add_component (self->day_columns[tad->day_index], client, comp);

	key = e_calendar_view_selection_data_new (client, e_cal_component_get_icalcomponent (comp));
	items = tad->part == E_DAY_VIEW_FOCUS_PART_ALL_DAY ?
		e_day_view_all_day_area_get_ordered_items (self->all_day_area) :
		e_cal_day_column_get_ordered_items (self->day_columns[tad->day_index]);
	item_index = e_day_view_find_item_index (items, key);
	e_calendar_view_selection_data_free (key);

	if (item_index < 0) {
		g_object_unref (comp);
		e_day_view_type_ahead_free (tad);
		return;
	}

	item = g_ptr_array_index (items, item_index);
	widget = tad->part == E_DAY_VIEW_FOCUS_PART_ALL_DAY ?
		e_day_view_all_day_area_get_item_widget (item) :
		e_cal_day_column_get_item_widget (item);

	if (!widget) {
		g_object_unref (comp);
		e_day_view_type_ahead_free (tad);
		return;
	}

	if (tad->part == E_DAY_VIEW_FOCUS_PART_ALL_DAY)
		tad->all_day_area = g_object_ref (self->all_day_area);
	else
		tad->column = g_object_ref (self->day_columns[tad->day_index]);
	tad->client = g_object_ref (client);
	tad->uid = g_strdup (item->uid);

	g_clear_object (&tad->day_view);

	g_object_set_data_full (G_OBJECT (comp), "e-day-view-type-ahead", tad, e_day_view_type_ahead_free);

	g_signal_connect (widget, "editing-stopped",
		G_CALLBACK (e_day_view_type_ahead_editing_stopped_cb), tad);

	key_event = tad->key_event;
	tad->key_event = NULL;

	e_cal_component_widget_begin_editing_with_key_event (E_CAL_COMPONENT_WIDGET (widget), key_event);

	g_free (key_event);
	g_object_unref (comp);
}

static void
e_day_view_begin_type_ahead_new_event (EDayView *self,
				       gint day_index,
				       gint end_day_index,
				       EDayViewFocusPart part,
				       GdkEventKey *event)
{
	ECalModel *model = e_calendar_view_get_model (E_CALENDAR_VIEW (self));
	EDayViewTypeAhead *tad;
	const gchar *source_uid;

	tad = g_new0 (EDayViewTypeAhead, 1);
	tad->day_view = g_object_ref (self);
	tad->key_event = g_new0 (GdkEventKey, 1);
	*tad->key_event = *event;
	tad->day_index = day_index;
	tad->end_day_index = end_day_index;
	tad->part = part;

	source_uid = e_cal_model_get_default_source_uid (model);

	e_cal_ops_get_default_component (model, source_uid,
		part == E_DAY_VIEW_FOCUS_PART_ALL_DAY,
		e_day_view_type_ahead_default_component_cb, tad, NULL);
}

static void
e_day_view_column_summary_edited_cb (ECalDayColumn *column,
				     ECalClient *client,
				     ECalComponent *comp,
				     const gchar *new_summary,
				     gpointer user_data)
{
	EDayView *self = user_data;
	ECalModel *model = e_calendar_view_get_model (E_CALENDAR_VIEW (self));
	ICalComponent *icomp = e_cal_component_get_icalcomponent (comp);
	EDayViewTypeAhead *tad = g_object_get_data (G_OBJECT (comp), "e-day-view-type-ahead");
	ICalProperty *prop;

	if (tad) {
		ECalendarViewSelectionData key = { tad->client, NULL, tad->uid, NULL };
		GPtrArray *items;
		gint item_index;

		tad->committed = TRUE;

		prop = i_cal_property_new_summary (new_summary);
		i_cal_component_take_property (icomp, prop);

		items = e_cal_day_column_get_ordered_items (column);
		item_index = e_day_view_find_item_index (items, &key);
		if (item_index >= 0) {
			ECalComponentBagItem *item = g_ptr_array_index (items, item_index);
			GtkWidget *widget = e_cal_day_column_get_item_widget (item);

			if (widget)
				e_cal_component_widget_set_saving (E_CAL_COMPONENT_WIDGET (widget), TRUE);
		}

		e_cal_ops_create_component (model, client, icomp, NULL, tad, e_day_view_type_ahead_finish_saving);

		return;
	}

	e_calendar_view_commit_summary_edit (E_CALENDAR_VIEW (self), client, comp, new_summary);
}

static void
e_day_view_all_day_area_summary_edited_cb (EDayViewAllDayArea *all_day_area,
					   ECalClient *client,
					   ECalComponent *comp,
					   const gchar *new_summary,
					   gpointer user_data)
{
	EDayView *self = user_data;
	ECalModel *model = e_calendar_view_get_model (E_CALENDAR_VIEW (self));
	ICalComponent *icomp = e_cal_component_get_icalcomponent (comp);
	EDayViewTypeAhead *tad = g_object_get_data (G_OBJECT (comp), "e-day-view-type-ahead");
	ICalProperty *prop;

	if (tad) {
		ECalendarViewSelectionData key = { tad->client, NULL, tad->uid, NULL };
		GPtrArray *items;
		gint item_index;

		tad->committed = TRUE;

		prop = i_cal_property_new_summary (new_summary);
		i_cal_component_take_property (icomp, prop);

		items = e_day_view_all_day_area_get_ordered_items (all_day_area);
		item_index = e_day_view_find_item_index (items, &key);
		if (item_index >= 0) {
			ECalComponentBagItem *item = g_ptr_array_index (items, item_index);
			GtkWidget *widget = e_day_view_all_day_area_get_item_widget (item);

			if (widget)
				e_cal_component_widget_set_saving (E_CAL_COMPONENT_WIDGET (widget), TRUE);
		}

		e_cal_ops_create_component (model, client, icomp, NULL, tad, e_day_view_type_ahead_finish_saving);

		return;
	}

	e_calendar_view_commit_summary_edit (E_CALENDAR_VIEW (self), client, comp, new_summary);
}

static gboolean
e_day_view_all_day_area_focus_in_cb (GtkWidget *widget,
				     GdkEventFocus *event,
				     gpointer user_data)
{
	EDayView *self = user_data;

	if (self->suppress_focus_in_default_selection) {
		self->suppress_focus_in_default_selection = FALSE;
		return GDK_EVENT_PROPAGATE;
	}

	e_day_view_clear_event_selection (self);

	return GDK_EVENT_PROPAGATE;
}

static gboolean
e_day_view_all_day_area_key_press_cb (GtkWidget *widget,
				      GdkEventKey *event,
				      gpointer user_data)
{
	EDayView *self = user_data;
	gint start_day_index, end_day_index;

	if (gtk_container_get_focus_child (GTK_CONTAINER (self->all_day_area)) == NULL) {
		if (event->keyval == GDK_KEY_Down)
			return e_day_view_focus (GTK_WIDGET (self), GTK_DIR_TAB_FORWARD);

		if (event->keyval == GDK_KEY_Up)
			return e_day_view_focus (GTK_WIDGET (self), GTK_DIR_TAB_BACKWARD);
	}

	if (!e_day_view_all_day_area_get_selection (self->all_day_area, &start_day_index, &end_day_index)) {
		start_day_index = e_day_view_all_day_area_get_anchor_day_index (self->all_day_area);
		if (start_day_index < 0)
			start_day_index = 0;
		end_day_index = start_day_index;
	}

	if (event->keyval == GDK_KEY_Return || event->keyval == GDK_KEY_KP_Enter) {
		e_day_view_activate_focused_event (self, start_day_index, end_day_index, E_DAY_VIEW_FOCUS_PART_ALL_DAY);
		return GDK_EVENT_STOP;
	}

	if ((event->keyval == GDK_KEY_Left || event->keyval == GDK_KEY_Right) &&
	    (event->state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK | GDK_MOD1_MASK)) == 0 &&
	    gtk_container_get_focus_child (GTK_CONTAINER (self->all_day_area)) == NULL) {
		gint sign = event->keyval == GDK_KEY_Left ? -1 : 1;
		gint anchor_index = e_day_view_all_day_area_get_anchor_day_index (self->all_day_area);
		gint cursor_index = anchor_index == start_day_index ? end_day_index : start_day_index;
		time_t old_first = self->day_starts[0];

		if (gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL)
			sign = -sign;

		if (cursor_index + sign < 0 || cursor_index + sign >= self->days_shown) {
			e_calendar_view_move_view_range (E_CALENDAR_VIEW (self),
				sign < 0 ? E_CALENDAR_VIEW_MOVE_PREVIOUS : E_CALENDAR_VIEW_MOVE_NEXT, 0);

			if (self->day_starts[0] != old_first) {
				cursor_index = sign < 0 ? self->days_shown - 1 : 0;
				e_day_view_all_day_area_set_selection (self->all_day_area, TRUE, cursor_index, cursor_index);
				e_day_view_all_day_area_selection_changed_cb (self->all_day_area, self);
			}

			return GDK_EVENT_STOP;
		}
	}

	if ((event->state & (GDK_CONTROL_MASK | GDK_MOD1_MASK)) != 0 ||
	    !g_unichar_isprint (gdk_keyval_to_unicode (event->keyval)) ||
	    e_day_view_find_focused_item (self, start_day_index, E_DAY_VIEW_FOCUS_PART_ALL_DAY) ||
	    e_day_view_is_editing (self))
		return GDK_EVENT_PROPAGATE;

	e_day_view_begin_type_ahead_new_event (self, start_day_index, end_day_index, E_DAY_VIEW_FOCUS_PART_ALL_DAY, event);

	return GDK_EVENT_STOP;
}

static gboolean
e_day_view_all_day_area_popup_menu_cb (GtkWidget *widget,
				       gpointer user_data)
{
	EDayView *self = user_data;

	e_day_view_show_popup_menu (self, NULL);

	return TRUE;
}

static void
e_day_view_create_day (EDayView *self,
		       gint index)
{
	ECalModel *model = e_calendar_view_get_model (E_CALENDAR_VIEW (self));
	ESourceRegistry *registry = e_cal_model_get_registry (model);
	ECalDayColumn *column;
	GtkWidget *header;
	GtkSizeGroup *size_group;
	gchar buffer[128];

	column = e_cal_day_column_new_for_model (registry, self->time_column);
	e_cal_day_column_set_min_column_width (column, e_cal_day_column_get_min_column_width (column) / 2);
	g_object_set (column,
		"visible", TRUE,
		"halign", GTK_ALIGN_FILL,
		"hexpand", TRUE,
		"valign", GTK_ALIGN_FILL,
		"vexpand", TRUE,
		NULL);
	e_cal_day_column_set_range (column, self->day_starts[index], self->day_ends[index]);
	g_signal_connect (column, "selection-changed",
		G_CALLBACK (e_day_view_column_selection_changed_cb), self);
	g_signal_connect (column, "key-press-event",
		G_CALLBACK (e_day_view_column_key_press_cb), self);
	g_signal_connect (column, "popup-menu",
		G_CALLBACK (e_day_view_column_popup_menu_cb), self);
	g_signal_connect (column, "button-press-event",
		G_CALLBACK (e_day_view_column_button_press_cb), self);
	g_signal_connect (column, "motion-notify-event",
		G_CALLBACK (e_day_view_column_motion_notify_cb), self);
	g_signal_connect (column, "button-release-event",
		G_CALLBACK (e_day_view_column_button_release_cb), self);
	g_signal_connect (column, "leave-notify-event",
		G_CALLBACK (e_day_view_column_leave_notify_cb), self);
	g_signal_connect (column, "focus-in-event",
		G_CALLBACK (e_day_view_column_focus_in_cb), self);
	g_signal_connect (column, "marcus-bains-tick",
		G_CALLBACK (e_day_view_column_marcus_bains_tick_cb), self);
	g_signal_connect (column, "summary-edited",
		G_CALLBACK (e_day_view_column_summary_edited_cb), self);
	g_signal_connect (column, "drag-motion",
		G_CALLBACK (e_day_view_column_drag_motion_cb), self);
	g_signal_connect (column, "drag-leave",
		G_CALLBACK (e_day_view_column_drag_leave_cb), self);
	g_signal_connect (column, "drag-drop",
		G_CALLBACK (e_day_view_column_drag_drop_cb), self);
	g_signal_connect (column, "drag-end",
		G_CALLBACK (e_day_view_column_drag_end_cb), self);
	g_signal_connect (column, "drag-data-get",
		G_CALLBACK (e_day_view_column_drag_data_get_cb), self);
	gtk_drag_dest_set (GTK_WIDGET (column), GTK_DEST_DEFAULT_ALL,
		target_table, G_N_ELEMENTS (target_table),
		GDK_ACTION_COPY | GDK_ACTION_MOVE);
	e_calendar_view_add_calendar_drop_target (E_CALENDAR_VIEW (self), GTK_WIDGET (column));
	e_binding_bind_property (model, "timezone",
		column, "timezone",
		G_BINDING_SYNC_CREATE);
	e_binding_bind_property (self, "allow-direct-summary-edit",
		column, "editable",
		G_BINDING_SYNC_CREATE);
	e_binding_bind_property (self, "show-icons",
		column, "show-icons",
		G_BINDING_SYNC_CREATE);
	e_binding_bind_property (self, "with-transparency",
		column, "with-transparency",
		G_BINDING_SYNC_CREATE);

	e_day_view_format_day_label (self, index, buffer, sizeof (buffer));
	header = gtk_label_new (buffer);
	g_object_set (header,
		"visible", TRUE,
		"halign", GTK_ALIGN_CENTER,
		"hexpand", TRUE,
		"wrap", FALSE,
		"ellipsize", PANGO_ELLIPSIZE_END,
		NULL);

	size_group = gtk_size_group_new (GTK_SIZE_GROUP_HORIZONTAL);
	gtk_size_group_add_widget (size_group, header);
	gtk_size_group_add_widget (size_group, GTK_WIDGET (column));
	e_day_view_all_day_area_bind_column_size_group (self->all_day_area, index, size_group);

	self->day_columns[index] = column;
	self->day_headers[index] = header;
	self->day_size_groups[index] = size_group;

	g_signal_connect (column, "destroy",
		G_CALLBACK (gtk_widget_destroyed), &self->day_columns[index]);

	gtk_box_pack_start (GTK_BOX (self->header_box), header, TRUE, TRUE, 0);
	gtk_box_pack_start (GTK_BOX (self->body_box), GTK_WIDGET (column), TRUE, TRUE, 0);
}

static void
e_day_view_update_marcus_bains_columns (EDayView *self)
{
	time_t now = time (NULL);
	gint ii;

	for (ii = 0; ii < self->days_shown; ii++) {
		gboolean is_today = self->show_marcus_bains_line &&
			now >= self->day_starts[ii] && now < self->day_ends[ii];

		e_cal_day_column_set_show_marcus_bains_line (self->day_columns[ii], is_today);
	}
}

static void
e_day_view_update_marcus_bains_day_view_color (EDayView *self)
{
	gint ii;

	for (ii = 0; ii < self->days_shown; ii++) {
		e_cal_day_column_set_marcus_bains_day_view_color (
			self->day_columns[ii], self->marcus_bains_color_dayview);
	}
}

static void
e_day_view_update_week_number_label (EDayView *self)
{
	ICalTimezone *zone;
	ICalTime *tt;
	struct tm day_start;
	GDate date;
	gchar *str;

	if (!self->week_number_label)
		return;

	zone = e_cal_time_column_get_timezone (self->time_column);
	tt = i_cal_time_new_from_timet_with_zone (self->day_starts[0], FALSE, zone);
	day_start = e_cal_util_icaltime_to_tm (tt);
	g_clear_object (&tt);

	g_date_clear (&date, 1);
	g_date_set_dmy (&date, day_start.tm_mday, day_start.tm_mon + 1, day_start.tm_year + 1900);

	/* Translators: the %d stands for a week number, it's value between 1 and 52/53 */
	str = g_strdup_printf (_("Week %d"), g_date_get_iso8601_week_of_year (&date));
	gtk_label_set_text (GTK_LABEL (self->week_number_label), str);
	g_free (str);
}

static GDateWeekday
e_day_view_ical_day_of_week_to_gdate_weekday (guint ical_day_of_week)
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

static void
e_day_view_update_work_day_columns (EDayView *self)
{
	ECalModel *model;
	ICalTimezone *zone;
	ECalendarViewThemeColors theme_colors;
	ICalTime *today_tt;
	gint ii;

	if (!self->time_column || !self->day_columns[0])
		return;

	model = e_calendar_view_get_model (E_CALENDAR_VIEW (self));
	zone = e_cal_time_column_get_timezone (self->time_column);

	e_calendar_view_get_theme_colors (E_CALENDAR_VIEW (self), &theme_colors);

	today_tt = i_cal_time_new_current_with_zone (zone);

	for (ii = 0; ii < self->days_shown; ii++) {
		ICalTime *day_start_tt;
		GDateWeekday weekday;
		gboolean is_working_day;
		gint start_hour, start_minute, end_hour, end_minute;
		gboolean is_today;

		day_start_tt = i_cal_time_new_from_timet_with_zone (self->day_starts[ii], FALSE, zone);
		weekday = e_day_view_ical_day_of_week_to_gdate_weekday (i_cal_time_day_of_week (day_start_tt));
		is_working_day = e_cal_model_get_work_day (model, weekday);

		e_cal_model_get_work_day_range_for (model, weekday,
			&start_hour, &start_minute, &end_hour, &end_minute);

		is_today = self->days_shown > 1 &&
			i_cal_time_compare_date_only_tz (day_start_tt, today_tt, zone) == 0;

		e_cal_day_column_set_work_day_info (self->day_columns[ii], is_working_day,
			start_hour * 60 + start_minute, end_hour * 60 + end_minute, is_today);
		e_cal_day_column_set_work_day_colors (self->day_columns[ii],
			&theme_colors.base, &theme_colors.background, &theme_colors.today);

		g_clear_object (&day_start_tt);
	}

	g_clear_object (&today_tt);
}

static void
e_day_view_calc_shown_days (EDayView *self,
			    time_t start_time,
			    time_t *out_day_starts,
			    time_t *out_day_ends)
{
	ICalTimezone *zone = e_cal_time_column_get_timezone (self->time_column);
	ECalModel *model = e_calendar_view_get_model (E_CALENDAR_VIEW (self));
	gboolean skip_off_days = self->skip_non_working_days &&
		e_cal_model_get_work_day_first (model) != G_DATE_BAD_WEEKDAY;
	time_t candidate = time_day_begin_with_zone (start_time, zone);
	gint shown = 0;

	while (shown < self->days_shown) {
		gboolean is_work_day = TRUE;

		if (skip_off_days) {
			ICalTime *tt = i_cal_time_new_from_timet_with_zone (candidate, FALSE, zone);

			is_work_day = e_cal_model_get_work_day (model,
				e_day_view_ical_day_of_week_to_gdate_weekday (i_cal_time_day_of_week (tt)));

			g_clear_object (&tt);
		}

		if (is_work_day) {
			if (out_day_starts)
				out_day_starts[shown] = candidate;
			if (out_day_ends)
				out_day_ends[shown] = time_add_day_with_zone (candidate, 1, zone);
			shown++;
		}

		candidate = time_add_day_with_zone (candidate, 1, zone);
	}
}

static void
e_day_view_recalc_day_starts (EDayView *self,
			      time_t start_time)
{
	e_day_view_calc_shown_days (self, start_time, self->day_starts, self->day_ends);

	e_cal_time_column_set_reference_time (self->time_column, (gint64) self->day_starts[0]);
}

static gint
e_day_view_calc_column_margin (EDayView *self,
			       gint width)
{
	gint minimum_width, current_margin, margin;

	if (self->days_shown < 2 || width <= 1)
		return 0;

	current_margin = gtk_widget_get_margin_end (self->body_box);

	gtk_widget_get_preferred_width (self->body_box, &minimum_width, NULL);
	minimum_width = MAX (minimum_width - current_margin, 0);

	margin = (width - (self->days_shown - 1) * E_DAY_VIEW_COLUMN_SPACING) % self->days_shown;

	if (margin < 0)
		margin += self->days_shown;

	if (margin == 0 || minimum_width + margin > width)
		return 0;

	return margin;
}

static void
e_day_view_update_column_margins (EDayView *self,
				  gint width)
{
	gint margin;

	margin = e_day_view_calc_column_margin (self, width);

	gtk_widget_set_margin_end (self->header_box, margin);
	gtk_widget_set_margin_end (self->body_box, margin);

	if (self->all_day_area)
		e_day_view_all_day_area_set_column_margin (self->all_day_area, margin);
}

static void
e_day_view_slider_size_allocate_cb (GtkWidget *widget,
				    GtkAllocation *allocation,
				    gpointer user_data)
{
	EDayView *self = E_DAY_VIEW (user_data);

	e_day_view_update_column_margins (self, allocation->width);
}

static gdouble
e_day_view_calc_slide_fraction (EDayView *self,
				gdouble days)
{
	gint width, margin, content_width;
	gdouble moved, pitch;

	width = gtk_widget_get_allocated_width (GTK_WIDGET (self->body_slider));
	moved = MIN (fabs (days), (gdouble) self->days_shown);

	if (width <= 1)
		return moved / (gdouble) self->days_shown;

	margin = gtk_widget_get_margin_end (self->body_box);
	content_width = MAX (width, gtk_widget_get_allocated_width (self->body_box)) - margin;

	pitch = ((gdouble) content_width + E_DAY_VIEW_COLUMN_SPACING) / (gdouble) self->days_shown;

	return MIN (pitch * moved / (gdouble) width, 1.0);
}

static void
e_day_view_rebuild (EDayView *self)
{
	ECalModel *model = e_calendar_view_get_model (E_CALENDAR_VIEW (self));
	ECalDataModel *data_model = e_cal_model_get_data_model (model);
	ICalTimezone *zone = e_cal_time_column_get_timezone (self->time_column);
	AtkObject *accessible;
	time_t range_start, range_end;
	gdouble days;
	gint buffer_days;
	gint ii;

	e_cal_view_slider_prepare (E_CAL_VIEW_SLIDER (self->header_slider));
	e_cal_view_slider_prepare (E_CAL_VIEW_SLIDER (self->all_day_slider));
	e_cal_view_slider_prepare (E_CAL_VIEW_SLIDER (self->body_slider));

	e_day_view_update_column_margins (self,
		gtk_widget_get_allocated_width (GTK_WIDGET (self->body_slider)));

	for (ii = 0; ii < E_DAY_VIEW_MAX_DAYS; ii++) {
		if (self->day_columns[ii]) {
			g_clear_pointer (&self->day_headers[ii], gtk_widget_destroy);
			gtk_widget_destroy (GTK_WIDGET (self->day_columns[ii]));
			self->day_columns[ii] = NULL;
			g_clear_object (&self->day_size_groups[ii]);
		}
	}

	self->has_selection = FALSE;

	e_day_view_all_day_area_set_days (self->all_day_area, self->days_shown, self->day_starts, self->day_ends,
		e_cal_time_column_get_timezone (self->time_column));

	for (ii = 0; ii < self->days_shown; ii++)
		e_day_view_create_day (self, ii);

	e_day_view_reroute_all_known (self);

	buffer_days = self->days_shown == 1 ? 1 : 7 * ((self->days_shown + 6) / 7);
	range_start = time_add_day_with_zone (self->day_starts[0], -buffer_days, zone);
	range_end = time_add_day_with_zone (self->day_ends[self->days_shown - 1], buffer_days, zone);

	if (range_start != range_end) {
		e_cal_data_model_subscribe (data_model, E_CAL_DATA_MODEL_SUBSCRIBER (self), range_start, range_end);
		self->subscribed = TRUE;
	}

	days = difftime (self->day_starts[0], self->rebuilt_first_day) / (24.0 * 60.0 * 60.0);
	self->rebuilt_first_day = self->day_starts[0];

	if (fabs (days) >= 0.5) {
		gdouble fraction = e_day_view_calc_slide_fraction (self, days);
		gint direction = days > 0.0 ? 1 : -1;

		e_cal_view_slider_run (E_CAL_VIEW_SLIDER (self->header_slider), direction, fraction);
		e_cal_view_slider_run (E_CAL_VIEW_SLIDER (self->all_day_slider), direction, fraction);
		e_cal_view_slider_run (E_CAL_VIEW_SLIDER (self->body_slider), direction, fraction);
	} else {
		e_cal_view_slider_run (E_CAL_VIEW_SLIDER (self->header_slider), 0, 0.0);
		e_cal_view_slider_run (E_CAL_VIEW_SLIDER (self->all_day_slider), 0, 0.0);
		e_cal_view_slider_run (E_CAL_VIEW_SLIDER (self->body_slider), 0, 0.0);
	}

	e_day_view_update_marcus_bains_columns (self);
	e_day_view_update_marcus_bains_day_view_color (self);
	e_day_view_update_work_day_columns (self);
	e_day_view_update_week_number_label (self);

	accessible = gtk_widget_get_accessible (GTK_WIDGET (self));
	if (accessible) {
		gchar *description;

		description = e_calendar_view_get_description_text (E_CALENDAR_VIEW (self));
		atk_object_set_name (accessible, description ? description : "");
		g_free (description);
	}
}

/**
 * e_day_view_set_visible_start:
 * @self: an #EDayView
 * @start_time: the new first day to show, as a time_t
 *
 * Sets the first day the @self shows, without changing how many
 * consecutive days are shown.
 *
 * Since: 3.64
 **/
void
e_day_view_set_visible_start (EDayView *self,
			      time_t start_time)
{
	g_return_if_fail (E_IS_DAY_VIEW (self));

	self->requested_start_time = start_time;

	e_day_view_recalc_day_starts (self, start_time);
	e_day_view_rebuild (self);
}

static void
e_day_view_model_timezone_changed_cb (GObject *model,
				      GParamSpec *pspec,
				      gpointer user_data)
{
	EDayView *self = user_data;

	e_day_view_set_visible_start (self, self->requested_start_time);
}

static void
e_day_view_model_notify_cb (GObject *model,
			    GParamSpec *pspec,
			    gpointer user_data)
{
	EDayView *self = user_data;

	if (g_str_has_prefix (g_param_spec_get_name (pspec), "work-day"))
		e_day_view_update_work_day_columns (self);
}

static void
e_day_view_today_background_color_changed_cb (GObject *object,
					      GParamSpec *pspec,
					      gpointer user_data)
{
	e_day_view_update_work_day_columns (E_DAY_VIEW (object));
}

typedef struct _KnownComponent {
	ECalClient *client;
	ECalComponent *comp;
} KnownComponent;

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
e_day_view_build_key (ECalClient *client,
		      const gchar *uid,
		      const gchar *rid)
{
	return g_strdup_printf ("%p\x01%s\x01%s", (gpointer) client, uid, rid ? rid : "");
}

static void
e_day_view_route_component (EDayView *self,
			    ECalClient *client,
			    ECalComponent *comp)
{
	ECalComponentBagItem *item;
	ICalTimezone *zone;
	gboolean is_whole_day, spans_multiple_days;
	time_t item_end;
	gint ii, first_day_index = -1, last_day_index = -1;

	zone = e_cal_time_column_get_timezone (self->time_column);

	item = e_cal_component_bag_item_new (client, comp,
		e_calendar_view_get_time_divisions (E_CALENDAR_VIEW (self)),
		FALSE, zone);

	if (!item)
		return;

	is_whole_day = cal_comp_util_is_whole_day (e_cal_component_get_icalcomponent (comp), zone, E_TIMEZONE_CACHE (client));
	item_end = item->start + (time_t) (item->duration_minutes * 60);

	for (ii = 0; ii < self->days_shown; ii++) {
		gboolean overlaps_day, covers_whole_day;

		overlaps_day = item->start < self->day_ends[ii] && item_end > self->day_starts[ii];
		covers_whole_day = item->start <= self->day_starts[ii] && item_end >= self->day_ends[ii];

		if (overlaps_day) {
			if (first_day_index < 0)
				first_day_index = ii;
			last_day_index = ii;
		}

		if (!is_whole_day && overlaps_day && !covers_whole_day)
			e_cal_day_column_add_component (self->day_columns[ii], client, comp);
		else
			e_cal_day_column_remove_component (self->day_columns[ii], client, item->uid, item->rid);
	}

	spans_multiple_days = last_day_index > first_day_index;

	if (is_whole_day || spans_multiple_days)
		e_day_view_all_day_area_add_component (self->all_day_area, client, comp);
	else
		e_day_view_all_day_area_remove_component (self->all_day_area, client, item->uid, item->rid);

	e_cal_component_bag_item_free (item);

	e_day_view_update_event_selection_highlights (self);
}

static void
e_day_view_track_component (EDayView *self,
			    ECalClient *client,
			    ECalComponent *comp)
{
	ECalComponentId *id;
	KnownComponent *known;
	gchar *key;

	id = e_cal_component_get_id (comp);
	key = e_day_view_build_key (client, e_cal_component_id_get_uid (id), e_cal_component_id_get_rid (id));
	e_cal_component_id_free (id);

	known = g_new0 (KnownComponent, 1);
	known->client = g_object_ref (client);
	known->comp = g_object_ref (comp);

	g_hash_table_replace (self->known_components, key, known);

	e_day_view_route_component (self, client, comp);
}

static void
e_day_view_reroute_all_known (EDayView *self)
{
	GHashTableIter iter;
	gpointer value;

	g_hash_table_iter_init (&iter, self->known_components);

	while (g_hash_table_iter_next (&iter, NULL, &value)) {
		KnownComponent *known = value;

		e_day_view_route_component (self, known->client, known->comp);
	}
}

static void
e_day_view_component_added (ECalDataModelSubscriber *subscriber,
			    ECalClient *client,
			    ECalComponent *comp)
{
	e_day_view_track_component (E_DAY_VIEW (subscriber), client, comp);
}

static void
e_day_view_component_modified (ECalDataModelSubscriber *subscriber,
			       ECalClient *client,
			       ECalComponent *comp)
{
	e_day_view_track_component (E_DAY_VIEW (subscriber), client, comp);
}

static gint
e_day_view_find_item_index (GPtrArray *items,
			    const ECalendarViewSelectionData *key)
{
	guint ii;

	if (!items || !key)
		return -1;

	for (ii = 0; ii < items->len; ii++) {
		ECalComponentBagItem *item = g_ptr_array_index (items, ii);
		ECalendarViewSelectionData tmp = { item->client, NULL, (gchar *) item->uid, (gchar *) item->rid };

		if (e_calendar_view_selection_data_equal (key, &tmp))
			return (gint) ii;
	}

	return -1;
}

static ECalComponentBagItem *
e_day_view_find_focused_item (EDayView *self,
			      gint day_index,
			      EDayViewFocusPart part)
{
	GPtrArray *items;
	gint item_index;

	if (!self->focused_event_key || self->focused_part != part)
		return NULL;

	if (part == E_DAY_VIEW_FOCUS_PART_ALL_DAY) {
		items = e_day_view_all_day_area_get_ordered_items (self->all_day_area);
	} else {
		if (self->focused_day_index != day_index)
			return NULL;

		items = e_cal_day_column_get_ordered_items (self->day_columns[day_index]);
	}

	item_index = e_day_view_find_item_index (items, self->focused_event_key);
	if (item_index < 0)
		return NULL;

	return g_ptr_array_index (items, item_index);
}

static gboolean
e_day_view_get_focused_event_start (EDayView *self,
				    gint day_index,
				    time_t *out_start)
{
	ECalComponentBagItem *item = e_day_view_find_focused_item (
		self, day_index, E_DAY_VIEW_FOCUS_PART_HOURLY);

	if (!item)
		return FALSE;

	*out_start = item->start;

	return TRUE;
}

static void
e_day_view_activate_focused_event (EDayView *self,
				   gint day_index,
				   gint end_day_index,
				   EDayViewFocusPart part)
{
	ECalComponentBagItem *item = e_day_view_find_focused_item (self, day_index, part);

	if (item) {
		e_day_view_open_event_widget (self, item->client, item->comp);
		return;
	}

	if (part == E_DAY_VIEW_FOCUS_PART_ALL_DAY) {
		gboolean had_selection = self->has_selection;
		time_t old_selected_start = self->selected_start;
		time_t old_selected_end = self->selected_end;

		if (end_day_index < day_index)
			end_day_index = day_index;

		day_view_set_selected_time_range (E_CALENDAR_VIEW (self),
			self->day_starts[day_index], self->day_ends[end_day_index]);

		e_calendar_view_new_appointment (E_CALENDAR_VIEW (self),
			E_NEW_APPOINTMENT_FLAG_ALL_DAY |
			(calendar_config_get_prefer_meeting () ? E_NEW_APPOINTMENT_FLAG_MEETING : 0));

		if (had_selection)
			day_view_set_selected_time_range (E_CALENDAR_VIEW (self), old_selected_start, old_selected_end);
		else
			day_view_set_selected_time_range (E_CALENDAR_VIEW (self), 0, 0);

		return;
	}

	e_calendar_view_new_appointment (E_CALENDAR_VIEW (self),
		calendar_config_get_prefer_meeting () ? E_NEW_APPOINTMENT_FLAG_MEETING : 0);
}

static GtkWidget *
e_day_view_get_part_container (EDayView *self,
			       gint day_index,
			       EDayViewFocusPart part)
{
	if (part == E_DAY_VIEW_FOCUS_PART_ALL_DAY)
		return GTK_WIDGET (self->all_day_area);

	return GTK_WIDGET (self->day_columns[day_index]);
}

static gboolean
e_day_view_apply_focus_pos (EDayView *self,
			    gint day_index,
			    EDayViewFocusPart part,
			    gint item_index)
{
	GtkWidget *widget = NULL;
	ECalClient *client = NULL;
	ECalComponent *comp = NULL;
	time_t nearest_start = 0;
	gboolean want_hourly_selection;

	if (day_index < 0 || day_index >= self->days_shown)
		return FALSE;

	if (item_index >= 0) {
		GPtrArray *items = part == E_DAY_VIEW_FOCUS_PART_ALL_DAY ?
			e_day_view_all_day_area_dup_day_items (self->all_day_area, day_index) :
			e_cal_day_column_get_ordered_items (self->day_columns[day_index]);

		if (items && (guint) item_index < items->len) {
			ECalComponentBagItem *item = g_ptr_array_index (items, item_index);

			widget = part == E_DAY_VIEW_FOCUS_PART_ALL_DAY ?
				e_day_view_all_day_area_get_item_widget (item) :
				e_cal_day_column_get_item_widget (item);
			client = item->client;
			comp = item->comp;
		}

		if (part == E_DAY_VIEW_FOCUS_PART_ALL_DAY)
			g_clear_pointer (&items, g_ptr_array_unref);
	}

	if (widget && !gtk_widget_get_parent (widget)) {
		widget = NULL;
		client = NULL;
		comp = NULL;
	}

	if (!widget)
		widget = e_day_view_get_part_container (self, day_index, part);

	if (!widget)
		return FALSE;

	if (part == E_DAY_VIEW_FOCUS_PART_ALL_DAY && !client && !comp)
		e_day_view_all_day_area_begin_drag_selection (self->all_day_area, day_index);

	want_hourly_selection = !client && !comp && part == E_DAY_VIEW_FOCUS_PART_HOURLY;

	if (want_hourly_selection && !e_day_view_get_focused_event_start (self, day_index, &nearest_start))
		nearest_start = e_day_view_get_default_hourly_start (self, day_index);

	if (part == E_DAY_VIEW_FOCUS_PART_HOURLY)
		e_day_view_all_day_area_set_selection (self->all_day_area, FALSE, 0, 0);

	e_day_view_remember_focus (self, day_index, part, client, comp);

	if (want_hourly_selection) {
		guint division = e_cal_time_column_get_time_division_minutes (self->time_column);

		self->suppress_focus_in_default_selection = TRUE;
		gtk_widget_grab_focus (widget);
		self->suppress_focus_in_default_selection = FALSE;

		nearest_start = e_day_view_round_down_to_division (self, day_index, nearest_start);

		e_day_view_clear_event_selection (self);

		self->anchor_time = nearest_start;
		self->cursor_time = nearest_start;

		day_view_set_selected_time_range (E_CALENDAR_VIEW (self),
			nearest_start, nearest_start + ((time_t) division * 60));

		e_day_view_scroll_into_view (self, nearest_start);
	} else {
		gtk_widget_grab_focus (widget);
	}

	if (client && comp) {
		e_day_view_select_only_event (self, client, comp);
		e_day_view_scroll_widget_into_view (self, widget);
		day_view_set_selected_time_range (E_CALENDAR_VIEW (self), 0, 0);
	}

	return TRUE;
}

static GtkWidget *
e_day_view_get_live_focus_widget (EDayView *self)
{
	GtkWidget *toplevel = gtk_widget_get_toplevel (GTK_WIDGET (self));
	GtkWidget *focus_widget;

	if (!GTK_IS_WINDOW (toplevel))
		return NULL;

	focus_widget = gtk_window_get_focus (GTK_WINDOW (toplevel));

	if (!focus_widget || focus_widget == GTK_WIDGET (self) ||
	    !gtk_widget_is_ancestor (focus_widget, GTK_WIDGET (self)))
		return NULL;

	return focus_widget;
}

static gboolean
e_day_view_resolve_focus_pos (EDayView *self,
			      GtkWidget *focus_widget,
			      EDayViewFocusPart *out_part,
			      gint *out_day_index,
			      gint *out_item_index)
{
	gint ii;

	if (focus_widget == GTK_WIDGET (self->all_day_area) ||
	    gtk_widget_is_ancestor (focus_widget, GTK_WIDGET (self->all_day_area))) {
		gint day_index = self->focused_day_index;

		*out_part = E_DAY_VIEW_FOCUS_PART_ALL_DAY;

		if (focus_widget == GTK_WIDGET (self->all_day_area)) {
			*out_day_index = day_index;
			*out_item_index = -1;
			return TRUE;
		}

		if (day_index >= 0 && day_index < self->days_shown) {
			GPtrArray *items = e_day_view_all_day_area_dup_day_items (self->all_day_area, day_index);
			guint jj;

			for (jj = 0; items && jj < items->len; jj++) {
				ECalComponentBagItem *item = g_ptr_array_index (items, jj);

				if (e_day_view_all_day_area_get_item_widget (item) == focus_widget) {
					*out_day_index = day_index;
					*out_item_index = (gint) jj;
					g_clear_pointer (&items, g_ptr_array_unref);
					return TRUE;
				}
			}

			g_clear_pointer (&items, g_ptr_array_unref);
		}

		return FALSE;
	}

	if (E_IS_CAL_COMPONENT_WIDGET (focus_widget)) {
		GtkWidget *parent = gtk_widget_get_parent (focus_widget);

		for (ii = 0; ii < self->days_shown; ii++) {
			GPtrArray *items;
			guint jj;

			if (parent != GTK_WIDGET (self->day_columns[ii]))
				continue;

			items = e_cal_day_column_get_ordered_items (self->day_columns[ii]);

			for (jj = 0; items && jj < items->len; jj++) {
				ECalComponentBagItem *item = g_ptr_array_index (items, jj);

				if (e_cal_day_column_get_item_widget (item) == focus_widget) {
					*out_part = E_DAY_VIEW_FOCUS_PART_HOURLY;
					*out_day_index = ii;
					*out_item_index = (gint) jj;
					return TRUE;
				}
			}

			return FALSE;
		}

		return FALSE;
	}

	for (ii = 0; ii < self->days_shown; ii++) {
		if (focus_widget == GTK_WIDGET (self->day_columns[ii])) {
			*out_part = E_DAY_VIEW_FOCUS_PART_HOURLY;
			*out_day_index = ii;
			*out_item_index = -1;
			return TRUE;
		}
	}

	return FALSE;
}

static gboolean
e_day_view_step_focus_pos (EDayView *self,
			   EDayViewFocusPart *part,
			   gint *day_index,
			   gint *item_index,
			   gboolean forward)
{
	EDayViewFocusPart pp = *part;
	gint di = *day_index;
	gint ii = *item_index;
	GPtrArray *all_day_items;
	GPtrArray *hourly_items;

	if (forward) {
		if (pp == E_DAY_VIEW_FOCUS_PART_HOURLY) {
			if (ii >= 0) {
				hourly_items = e_cal_day_column_get_ordered_items (self->day_columns[di]);

				ii = (hourly_items && ii + 1 < (gint) hourly_items->len) ? ii + 1 : -1;
			} else {
				di += 1;

				if (di >= self->days_shown)
					return FALSE;

				pp = E_DAY_VIEW_FOCUS_PART_ALL_DAY;
				all_day_items = e_day_view_all_day_area_dup_day_items (self->all_day_area, di);
				ii = (all_day_items && all_day_items->len > 0) ? 0 : -1;
				g_clear_pointer (&all_day_items, g_ptr_array_unref);
			}
		} else if (ii < 0) {
			hourly_items = e_cal_day_column_get_ordered_items (self->day_columns[di]);

			pp = E_DAY_VIEW_FOCUS_PART_HOURLY;
			ii = (hourly_items && hourly_items->len > 0) ? 0 : -1;
		} else {
			all_day_items = e_day_view_all_day_area_dup_day_items (self->all_day_area, di);
			ii = (all_day_items && ii + 1 < (gint) all_day_items->len) ? ii + 1 : -1;
			g_clear_pointer (&all_day_items, g_ptr_array_unref);
		}
	} else {
		if (pp == E_DAY_VIEW_FOCUS_PART_HOURLY) {
			if (ii > 0) {
				ii -= 1;
			} else if (ii == 0) {
				pp = E_DAY_VIEW_FOCUS_PART_ALL_DAY;
				ii = -1;
			} else {
				hourly_items = e_cal_day_column_get_ordered_items (self->day_columns[di]);

				if (hourly_items && hourly_items->len > 0) {
					ii = (gint) hourly_items->len - 1;
				} else {
					pp = E_DAY_VIEW_FOCUS_PART_ALL_DAY;
					ii = -1;
				}
			}
		} else if (ii > 0) {
			ii -= 1;
		} else {
			all_day_items = ii < 0 ? e_day_view_all_day_area_dup_day_items (self->all_day_area, di) : NULL;

			if (all_day_items && all_day_items->len > 0) {
				ii = (gint) all_day_items->len - 1;
				g_clear_pointer (&all_day_items, g_ptr_array_unref);
			} else {
				g_clear_pointer (&all_day_items, g_ptr_array_unref);

				di -= 1;

				if (di < 0)
					return FALSE;

				pp = E_DAY_VIEW_FOCUS_PART_HOURLY;
				ii = -1;
			}
		}
	}

	*part = pp;
	*day_index = di;
	*item_index = ii;

	return TRUE;
}

static gboolean
e_day_view_focus (GtkWidget *widget,
		  GtkDirectionType direction)
{
	EDayView *self = E_DAY_VIEW (widget);
	GtkWidget *live_focus;
	GPtrArray *items;
	EDayViewFocusPart part;
	gboolean forward;
	gint day_index;
	gint item_index;

	if (direction != GTK_DIR_TAB_FORWARD && direction != GTK_DIR_TAB_BACKWARD)
		return GTK_WIDGET_CLASS (e_day_view_parent_class)->focus (widget, direction);

	if (self->days_shown <= 0)
		return FALSE;

	forward = direction == GTK_DIR_TAB_FORWARD;
	live_focus = e_day_view_get_live_focus_widget (self);

	if (live_focus && e_day_view_resolve_focus_pos (self, live_focus, &part, &day_index, &item_index)) {
		if (!e_day_view_step_focus_pos (self, &part, &day_index, &item_index, forward))
			return FALSE;

		return e_day_view_apply_focus_pos (self, day_index, part, item_index);
	}

	if (forward) {
		items = e_day_view_all_day_area_dup_day_items (self->all_day_area, 0);
		item_index = (items && items->len > 0) ? 0 : -1;
		g_clear_pointer (&items, g_ptr_array_unref);

		return e_day_view_apply_focus_pos (self, 0, E_DAY_VIEW_FOCUS_PART_ALL_DAY, item_index);
	}

	day_index = self->days_shown - 1;
	items = e_cal_day_column_get_ordered_items (self->day_columns[day_index]);
	item_index = (items && items->len > 0) ? (gint) (items->len - 1) : -1;

	return e_day_view_apply_focus_pos (self, day_index, E_DAY_VIEW_FOCUS_PART_HOURLY, item_index);
}

static void
e_day_view_grab_focus (GtkWidget *widget)
{
	if (!e_day_view_get_live_focus_widget (E_DAY_VIEW (widget)))
		e_day_view_focus (widget, GTK_DIR_TAB_FORWARD);
}

static gboolean
e_day_view_handle_focused_event_removed (EDayView *self,
					 ECalClient *client,
					 const gchar *uid,
					 const gchar *rid,
					 gint *out_day_index,
					 EDayViewFocusPart *out_part,
					 gint *out_item_index)
{
	ECalendarViewSelectionData tmp = { client, NULL, (gchar *) uid, (gchar *) rid };
	gboolean changed;
	gboolean was_focused;

	changed = g_hash_table_remove (self->selected_events, &tmp);

	was_focused = self->focused_event_key != NULL &&
		e_calendar_view_selection_data_equal (self->focused_event_key, &tmp);

	e_day_view_finish_selection_change (self, changed);

	if (!was_focused)
		return FALSE;

	*out_day_index = self->focused_day_index;
	*out_part = self->focused_part;
	*out_item_index = -1;

	if (*out_part == E_DAY_VIEW_FOCUS_PART_ALL_DAY) {
		GPtrArray *items = e_day_view_all_day_area_dup_day_items (self->all_day_area, *out_day_index);

		*out_item_index = e_day_view_find_item_index (items, self->focused_event_key);
		g_clear_pointer (&items, g_ptr_array_unref);
	} else if (*out_day_index >= 0 && *out_day_index < self->days_shown) {
		GPtrArray *items = e_cal_day_column_get_ordered_items (self->day_columns[*out_day_index]);

		*out_item_index = e_day_view_find_item_index (items, self->focused_event_key);
	}

	g_clear_pointer (&self->focused_event_key, e_calendar_view_selection_data_free);

	return TRUE;
}

static void
e_day_view_refocus_after_removal (EDayView *self,
				  gint day_index,
				  EDayViewFocusPart part,
				  gint item_index)
{
	GPtrArray *items;
	gboolean had_focus;

	if (day_index < 0 || day_index >= self->days_shown)
		return;

	had_focus = e_day_view_get_live_focus_widget (self) != NULL;

	items = part == E_DAY_VIEW_FOCUS_PART_ALL_DAY ?
		e_day_view_all_day_area_dup_day_items (self->all_day_area, day_index) :
		e_cal_day_column_get_ordered_items (self->day_columns[day_index]);

	if (items && items->len > 0)
		item_index = CLAMP (item_index, 0, (gint) items->len - 1);
	else
		item_index = -1;

	if (had_focus) {
		e_day_view_apply_focus_pos (self, day_index, part, item_index);
	} else if (item_index >= 0 && items) {
		ECalComponentBagItem *item = g_ptr_array_index (items, item_index);

		e_day_view_remember_focus (self, day_index, part, item->client, item->comp);
	} else {
		e_day_view_remember_focus (self, day_index, part, NULL, NULL);
	}

	if (part == E_DAY_VIEW_FOCUS_PART_ALL_DAY)
		g_clear_pointer (&items, g_ptr_array_unref);
}

static void
e_day_view_component_removed (ECalDataModelSubscriber *subscriber,
			      ECalClient *client,
			      const gchar *uid,
			      const gchar *rid)
{
	EDayView *self = E_DAY_VIEW (subscriber);
	gint day_index = -1;
	EDayViewFocusPart part = E_DAY_VIEW_FOCUS_PART_ALL_DAY;
	gint item_index = -1;
	gboolean needs_refocus;
	gchar *key;
	gint ii;

	key = e_day_view_build_key (client, uid, rid);
	g_hash_table_remove (self->known_components, key);
	g_free (key);

	needs_refocus = e_day_view_handle_focused_event_removed (self, client, uid, rid, &day_index, &part, &item_index);

	for (ii = 0; ii < self->days_shown; ii++)
		e_cal_day_column_remove_component (self->day_columns[ii], client, uid, rid);

	e_day_view_all_day_area_remove_component (self->all_day_area, client, uid, rid);

	if (needs_refocus)
		e_day_view_refocus_after_removal (self, day_index, part, item_index);
}

static void
e_day_view_freeze (ECalDataModelSubscriber *subscriber)
{
}

static void
e_day_view_thaw (ECalDataModelSubscriber *subscriber)
{
}

static void
e_day_view_subscriber_init (ECalDataModelSubscriberInterface *iface)
{
	iface->component_added = e_day_view_component_added;
	iface->component_modified = e_day_view_component_modified;
	iface->component_removed = e_day_view_component_removed;
	iface->freeze = e_day_view_freeze;
	iface->thaw = e_day_view_thaw;
}

static GSList *
day_view_get_selected_events (ECalendarView *cal_view)
{
	EDayView *self = E_DAY_VIEW (cal_view);
	GHashTableIter iter;
	gpointer key;
	GSList *selection = NULL;

	g_hash_table_iter_init (&iter, self->selected_events);

	while (g_hash_table_iter_next (&iter, &key, NULL)) {
		ECalendarViewSelectionData *sel_data = key;

		selection = g_slist_prepend (selection,
			e_calendar_view_selection_data_new_full (
				sel_data->client, sel_data->icalcomp, sel_data->uid, sel_data->rid));
	}

	return selection;
}

static gboolean
day_view_get_selected_time_range (ECalendarView *cal_view,
				  time_t *start_time,
				  time_t *end_time)
{
	EDayView *self = E_DAY_VIEW (cal_view);
	GPtrArray *items;
	ECalComponentBagItem *item;
	gint item_index;

	if (self->has_selection) {
		if (start_time)
			*start_time = self->selected_start;
		if (end_time)
			*end_time = self->selected_end;

		return TRUE;
	}

	if (!self->focused_event_key)
		return FALSE;

	if (self->focused_part == E_DAY_VIEW_FOCUS_PART_ALL_DAY) {
		items = e_day_view_all_day_area_get_ordered_items (self->all_day_area);
	} else {
		if (self->focused_day_index < 0 || self->focused_day_index >= self->days_shown)
			return FALSE;

		items = e_cal_day_column_get_ordered_items (self->day_columns[self->focused_day_index]);
	}

	item_index = e_day_view_find_item_index (items, self->focused_event_key);
	if (item_index < 0)
		return FALSE;

	item = g_ptr_array_index (items, item_index);

	if (start_time)
		*start_time = item->start;
	if (end_time)
		*end_time = item->start + (time_t) (item->duration_minutes * 60);

	return TRUE;
}

static void
day_view_set_selected_time_range (ECalendarView *cal_view,
				  time_t start_time,
				  time_t end_time)
{
	EDayView *self = E_DAY_VIEW (cal_view);
	gint ii, day_index;

	day_index = 0;
	for (ii = 0; ii < self->days_shown; ii++) {
		if (start_time >= self->day_starts[ii])
			day_index = ii;
	}

	if (end_time > start_time &&
	    start_time <= self->day_starts[day_index] &&
	    end_time == self->day_ends[day_index]) {
		ECalModel *model;
		ICalTimezone *zone;
		ICalTime *day_start_tt;
		GDateWeekday weekday;
		gint work_day_start_hour, work_day_start_minute;
		gint work_day_end_hour, work_day_end_minute;
		gint division_minutes;

		model = e_calendar_view_get_model (cal_view);
		zone = e_cal_time_column_get_timezone (self->time_column);

		day_start_tt = i_cal_time_new_from_timet_with_zone (self->day_starts[day_index], FALSE, zone);
		weekday = e_day_view_ical_day_of_week_to_gdate_weekday (i_cal_time_day_of_week (day_start_tt));
		g_clear_object (&day_start_tt);

		e_cal_model_get_work_day_range_for (model, weekday,
			&work_day_start_hour, &work_day_start_minute,
			&work_day_end_hour, &work_day_end_minute);

		division_minutes = e_calendar_view_get_time_divisions (cal_view);

		start_time = self->day_starts[day_index] +
			((time_t) work_day_start_hour * 3600) +
			((time_t) work_day_start_minute * 60);
		end_time = start_time + ((time_t) division_minutes * 60);
	}

	self->has_selection = end_time > start_time;
	self->selected_start = start_time;
	self->selected_end = end_time;

	e_day_view_all_day_area_set_selection (self->all_day_area, FALSE, 0, 0);

	for (ii = 0; ii < self->days_shown; ii++) {
		time_t day_start = self->day_starts[ii];
		time_t day_end = self->day_ends[ii];
		time_t clamp_start, clamp_end;

		if (!self->has_selection || start_time >= day_end || end_time <= day_start) {
			e_cal_day_column_set_selection (self->day_columns[ii], FALSE, 0, 0);
			continue;
		}

		clamp_start = MAX (start_time, day_start);
		clamp_end = MIN (end_time, day_end);

		e_cal_day_column_set_selection (self->day_columns[ii], TRUE,
			(clamp_start - day_start) / 60, (clamp_end - day_start) / 60);
	}

	g_signal_emit_by_name (self, "selected-time-changed");
}

static gboolean
day_view_get_visible_time_range (ECalendarView *cal_view,
				 time_t *start_time,
				 time_t *end_time)
{
	EDayView *self = E_DAY_VIEW (cal_view);

	if (start_time)
		*start_time = self->day_starts[0];
	if (end_time)
		*end_time = self->day_ends[self->days_shown - 1];

	return TRUE;
}

static void
day_view_precalc_visible_time_range (ECalendarView *cal_view,
				     time_t in_start_time,
				     time_t in_end_time,
				     time_t *out_start_time,
				     time_t *out_end_time)
{
	EDayView *self = E_DAY_VIEW (cal_view);
	ICalTimezone *zone = e_cal_time_column_get_timezone (self->time_column);
	time_t lower, day_ends[E_DAY_VIEW_MAX_DAYS];

	lower = time_day_begin_with_zone (in_start_time, zone);

	if (out_start_time)
		*out_start_time = lower;

	if (out_end_time) {
		e_day_view_calc_shown_days (self, lower, NULL, day_ends);
		*out_end_time = day_ends[self->days_shown - 1];
	}
}

static void
day_view_update_query (ECalendarView *cal_view)
{
	e_day_view_rebuild (E_DAY_VIEW (cal_view));
}

static void
day_view_select_all (ECalendarView *cal_view)
{
	EDayView *self = E_DAY_VIEW (cal_view);
	gboolean all_already_selected = TRUE;
	guint count = 0;
	gint ii;
	guint jj;
	GPtrArray *all_day_items;

	for (ii = 0; ii < self->days_shown; ii++) {
		GPtrArray *items = e_cal_day_column_get_ordered_items (self->day_columns[ii]);

		for (jj = 0; items && jj < items->len; jj++) {
			ECalComponentBagItem *item = g_ptr_array_index (items, jj);
			ECalendarViewSelectionData tmp = { item->client, NULL, (gchar *) item->uid, (gchar *) item->rid };

			count++;

			if (!g_hash_table_contains (self->selected_events, &tmp))
				all_already_selected = FALSE;
		}
	}

	all_day_items = e_day_view_all_day_area_get_ordered_items (self->all_day_area);

	for (jj = 0; all_day_items && jj < all_day_items->len; jj++) {
		ECalComponentBagItem *item = g_ptr_array_index (all_day_items, jj);
		ECalendarViewSelectionData tmp = { item->client, NULL, (gchar *) item->uid, (gchar *) item->rid };

		count++;

		if (!g_hash_table_contains (self->selected_events, &tmp))
			all_already_selected = FALSE;
	}

	if (all_already_selected && count == g_hash_table_size (self->selected_events))
		return;

	g_hash_table_remove_all (self->selected_events);

	for (ii = 0; ii < self->days_shown; ii++) {
		GPtrArray *items = e_cal_day_column_get_ordered_items (self->day_columns[ii]);

		for (jj = 0; items && jj < items->len; jj++) {
			ECalComponentBagItem *item = g_ptr_array_index (items, jj);
			ECalendarViewSelectionData *key = e_calendar_view_selection_data_new_full (
				item->client, e_cal_component_get_icalcomponent (item->comp), item->uid, item->rid);

			g_hash_table_replace (self->selected_events, key, NULL);
		}
	}

	for (jj = 0; all_day_items && jj < all_day_items->len; jj++) {
		ECalComponentBagItem *item = g_ptr_array_index (all_day_items, jj);
		ECalendarViewSelectionData *key = e_calendar_view_selection_data_new_full (
			item->client, e_cal_component_get_icalcomponent (item->comp), item->uid, item->rid);

		g_hash_table_replace (self->selected_events, key, NULL);
	}

	e_day_view_finish_selection_change (self, TRUE);
}

static void
day_view_paste_text (ECalendarView *cal_view)
{
}

static gchar *
day_view_get_description_text (ECalendarView *cal_view)
{
	EDayView *self = E_DAY_VIEW (cal_view);
	ICalTimezone *zone = e_cal_time_column_get_timezone (self->time_column);
	ICalTime *tt;
	struct tm start_tm, end_tm;
	gchar start_buffer[128], end_buffer[128];

	tt = i_cal_time_new_from_timet_with_zone (self->day_starts[0], FALSE, zone);
	start_tm = e_cal_util_icaltime_to_tm (tt);
	g_clear_object (&tt);

	e_utf8_strftime (start_buffer, sizeof (start_buffer), _("%A %d %B %Y"), &start_tm);

	if (self->days_shown <= 1)
		return g_strdup (start_buffer);

	tt = i_cal_time_new_from_timet_with_zone (self->day_ends[self->days_shown - 1] - 1, FALSE, zone);
	end_tm = e_cal_util_icaltime_to_tm (tt);
	g_clear_object (&tt);

	e_utf8_strftime (end_buffer, sizeof (end_buffer), _("%A %d %B %Y"), &end_tm);

	return g_strdup_printf ("%s - %s", start_buffer, end_buffer);
}

static void
e_day_view_set_property (GObject *object,
			 guint prop_id,
			 const GValue *value,
			 GParamSpec *pspec)
{
	EDayView *self = E_DAY_VIEW (object);

	switch (prop_id) {
	case PROP_DAYS_SHOWN:
		e_day_view_set_days_shown (self, g_value_get_int (value));
		break;
	case PROP_SHOW_MARCUS_BAINS_LINE:
		e_day_view_set_show_marcus_bains_line (self, g_value_get_boolean (value));
		break;
	case PROP_MARCUS_BAINS_COLOR_DAYVIEW:
		e_day_view_set_marcus_bains_color_dayview (self, g_value_get_string (value));
		break;
	case PROP_MARCUS_BAINS_COLOR_TIMEBAR:
		e_day_view_set_marcus_bains_color_timebar (self, g_value_get_string (value));
		break;
	case PROP_SHOW_WEEK_NUMBERS:
		e_day_view_set_show_week_numbers (self, g_value_get_boolean (value));
		break;
	case PROP_SKIP_NON_WORKING_DAYS:
		e_day_view_set_skip_non_working_days (self, g_value_get_boolean (value));
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
		break;
	}
}

static gboolean
e_day_view_is_editing (EDayView *self)
{
	gboolean is_editing = FALSE;
	gint ii;

	for (ii = 0; ii < self->days_shown && !is_editing; ii++) {
		is_editing = e_cal_day_column_get_is_editing (self->day_columns[ii]);
	}

	if (!is_editing)
		is_editing = e_day_view_all_day_area_get_is_editing (self->all_day_area);

	return is_editing;
}

static void
e_day_view_get_property (GObject *object,
			 guint prop_id,
			 GValue *value,
			 GParamSpec *pspec)
{
	EDayView *self = E_DAY_VIEW (object);

	switch (prop_id) {
	case PROP_DAYS_SHOWN:
		g_value_set_int (value, e_day_view_get_days_shown (self));
		break;
	case PROP_SHOW_MARCUS_BAINS_LINE:
		g_value_set_boolean (value, e_day_view_get_show_marcus_bains_line (self));
		break;
	case PROP_MARCUS_BAINS_COLOR_DAYVIEW:
		g_value_set_string (value, e_day_view_get_marcus_bains_color_dayview (self));
		break;
	case PROP_MARCUS_BAINS_COLOR_TIMEBAR:
		g_value_set_string (value, e_day_view_get_marcus_bains_color_timebar (self));
		break;
	case PROP_SHOW_WEEK_NUMBERS:
		g_value_set_boolean (value, e_day_view_get_show_week_numbers (self));
		break;
	case PROP_SKIP_NON_WORKING_DAYS:
		g_value_set_boolean (value, e_day_view_get_skip_non_working_days (self));
		break;
	case PROP_IS_EDITING:
		g_value_set_boolean (value, e_day_view_is_editing (self));
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
		break;
	}
}

static gboolean
e_day_view_transform_zone_name_to_visible_cb (GBinding *binding,
					      const GValue *from_value,
					      GValue *to_value,
					      gpointer user_data)
{
	const gchar *name = g_value_get_string (from_value);

	g_value_set_boolean (to_value, name && *name);

	return TRUE;
}

static void
e_day_view_time_column_layout_changed_cb (ECalTimeColumn *time_column,
					  gpointer user_data)
{
	EDayView *self = user_data;
	gint time_width = e_cal_time_column_get_time_width (time_column);
	gint label_width = MAX (0, time_width - 2 * 2);

	gtk_widget_set_size_request (self->zone_name_label, label_width, -1);
	gtk_widget_set_size_request (self->second_zone_name_label, label_width, -1);
	e_ellipsized_label_set_max_natural_width (E_ELLIPSIZED_LABEL (self->zone_name_label), label_width);
	e_ellipsized_label_set_max_natural_width (E_ELLIPSIZED_LABEL (self->second_zone_name_label), label_width);
}

static void
e_day_view_constructed (GObject *object)
{
	EDayView *self = E_DAY_VIEW (object);
	ECalModel *model;
	ESourceRegistry *registry;
	GtkWidget *zone_box;
	GtkWidget *header_scrolled;
	GtkWidget *body_scrolled;
	GtkWidget *body_viewport;

	G_OBJECT_CLASS (e_day_view_parent_class)->constructed (object);

	self->known_components = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, known_component_free);

	model = e_calendar_view_get_model (E_CALENDAR_VIEW (self));
	registry = e_cal_model_get_registry (model);

	self->shared_hadjustment = g_object_ref_sink (gtk_adjustment_new (0, 0, 0, 1, 1, 1));
	self->shared_vadjustment = g_object_ref_sink (gtk_adjustment_new (0, 0, 0, 1, 1, 1));

	self->time_column = e_cal_time_column_new ();
	g_object_set (self->time_column,
		"visible", TRUE,
		"can-focus", FALSE,
		NULL);
	e_cal_time_column_set_show_marcus_bains_line (self->time_column, self->show_marcus_bains_line);
	e_cal_time_column_set_marcus_bains_time_bar_color (self->time_column, self->marcus_bains_color_timebar);

	e_binding_bind_property (self, "time-divisions",
		self->time_column, "time-division-minutes",
		G_BINDING_BIDIRECTIONAL | G_BINDING_SYNC_CREATE);
	g_signal_connect_object (self->time_column, "notify::time-division-minutes",
		G_CALLBACK (e_day_view_time_division_changed_cb), self, 0);
	e_binding_bind_property (model, "timezone",
		self->time_column, "timezone",
		G_BINDING_SYNC_CREATE);

	g_signal_connect_object (model, "notify::timezone",
		G_CALLBACK (e_day_view_model_timezone_changed_cb), self, 0);
	g_signal_connect_object (model, "notify",
		G_CALLBACK (e_day_view_model_notify_cb), self, 0);
	g_signal_connect_object (self, "notify::today-background-color",
		G_CALLBACK (e_day_view_today_background_color_changed_cb), NULL, 0);

	e_binding_bind_property (model, "use-24-hour-format",
		self->time_column, "use-24hour-format",
		G_BINDING_SYNC_CREATE);

	self->time_column_scrolled = gtk_scrolled_window_new (NULL, self->shared_vadjustment);
	g_object_set (self->time_column_scrolled,
		"visible", TRUE,
		"can-focus", FALSE,
		"halign", GTK_ALIGN_FILL,
		"valign", GTK_ALIGN_FILL,
		"vexpand", TRUE,
		"shadow-type", GTK_SHADOW_NONE,
		"hscrollbar-policy", GTK_POLICY_NEVER,
		"vscrollbar-policy", GTK_POLICY_EXTERNAL,
		NULL);
	gtk_container_add (GTK_CONTAINER (self->time_column_scrolled), GTK_WIDGET (self->time_column));
	gtk_grid_attach (GTK_GRID (self), self->time_column_scrolled, 0, 2, 1, 1);

	self->header_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, E_DAY_VIEW_COLUMN_SPACING);
	gtk_box_set_homogeneous (GTK_BOX (self->header_box), TRUE);
	gtk_widget_set_visible (self->header_box, TRUE);

	header_scrolled = gtk_scrolled_window_new (self->shared_hadjustment, NULL);
	g_object_set (header_scrolled,
		"visible", TRUE,
		"can-focus", FALSE,
		"halign", GTK_ALIGN_FILL,
		"hexpand", TRUE,
		"valign", GTK_ALIGN_FILL,
		"shadow-type", GTK_SHADOW_NONE,
		"hscrollbar-policy", GTK_POLICY_EXTERNAL,
		"vscrollbar-policy", GTK_POLICY_NEVER,
		NULL);
	gtk_container_add (GTK_CONTAINER (header_scrolled), self->header_box);

	self->header_slider = e_cal_view_slider_new (GTK_ORIENTATION_HORIZONTAL);
	g_object_set (self->header_slider,
		"visible", TRUE,
		"halign", GTK_ALIGN_FILL,
		"hexpand", TRUE,
		"valign", GTK_ALIGN_FILL,
		NULL);
	gtk_container_add (GTK_CONTAINER (self->header_slider), header_scrolled);
	gtk_grid_attach (GTK_GRID (self), self->header_slider, 1, 0, 1, 1);

	self->all_day_area = e_day_view_all_day_area_new (registry, self->shared_hadjustment);
	g_signal_connect (self->all_day_area, "destroy",
		G_CALLBACK (gtk_widget_destroyed), &self->all_day_area);
	g_object_set (self->all_day_area,
		"visible", TRUE,
		"halign", GTK_ALIGN_FILL,
		"hexpand", TRUE,
		"valign", GTK_ALIGN_FILL,
		NULL);
	e_binding_bind_property (self, "allow-direct-summary-edit",
		self->all_day_area, "editable",
		G_BINDING_SYNC_CREATE);
	e_binding_bind_property (self, "show-icons",
		self->all_day_area, "show-icons",
		G_BINDING_SYNC_CREATE);
	e_binding_bind_property (self, "with-transparency",
		self->all_day_area, "with-transparency",
		G_BINDING_SYNC_CREATE);
	g_signal_connect (self->all_day_area, "selection-changed",
		G_CALLBACK (e_day_view_all_day_area_selection_changed_cb), self);
	g_signal_connect (self->all_day_area, "focus-in-event",
		G_CALLBACK (e_day_view_all_day_area_focus_in_cb), self);
	g_signal_connect (self->all_day_area, "key-press-event",
		G_CALLBACK (e_day_view_all_day_area_key_press_cb), self);
	g_signal_connect (self->all_day_area, "popup-menu",
		G_CALLBACK (e_day_view_all_day_area_popup_menu_cb), self);
	g_signal_connect (self->all_day_area, "button-press-event",
		G_CALLBACK (e_day_view_all_day_area_button_press_cb), self);
	g_signal_connect (self->all_day_area, "motion-notify-event",
		G_CALLBACK (e_day_view_all_day_area_motion_notify_cb), self);
	g_signal_connect (self->all_day_area, "button-release-event",
		G_CALLBACK (e_day_view_all_day_area_button_release_cb), self);
	g_signal_connect (self->all_day_area, "summary-edited",
		G_CALLBACK (e_day_view_all_day_area_summary_edited_cb), self);
	g_signal_connect (self->all_day_area, "drag-motion",
		G_CALLBACK (e_day_view_all_day_drag_motion_cb), self);
	g_signal_connect (self->all_day_area, "drag-leave",
		G_CALLBACK (e_day_view_all_day_drag_leave_cb), self);
	g_signal_connect (self->all_day_area, "drag-drop",
		G_CALLBACK (e_day_view_all_day_drag_drop_cb), self);
	g_signal_connect (self->all_day_area, "drag-end",
		G_CALLBACK (e_day_view_column_drag_end_cb), self);
	g_signal_connect (self->all_day_area, "drag-data-get",
		G_CALLBACK (e_day_view_column_drag_data_get_cb), self);
	gtk_drag_dest_set (GTK_WIDGET (self->all_day_area), GTK_DEST_DEFAULT_MOTION | GTK_DEST_DEFAULT_DROP,
		target_table, G_N_ELEMENTS (target_table),
		GDK_ACTION_COPY | GDK_ACTION_MOVE);
	e_calendar_view_add_calendar_drop_target (E_CALENDAR_VIEW (self), GTK_WIDGET (self->all_day_area));

	self->all_day_slider = e_cal_view_slider_new (GTK_ORIENTATION_HORIZONTAL);
	g_object_set (self->all_day_slider,
		"visible", TRUE,
		"halign", GTK_ALIGN_FILL,
		"hexpand", TRUE,
		"valign", GTK_ALIGN_FILL,
		NULL);
	gtk_container_add (GTK_CONTAINER (self->all_day_slider), GTK_WIDGET (self->all_day_area));
	gtk_grid_attach (GTK_GRID (self), self->all_day_slider, 1, 1, 1, 1);

	self->body_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, E_DAY_VIEW_COLUMN_SPACING);
	gtk_box_set_homogeneous (GTK_BOX (self->body_box), TRUE);
	gtk_widget_set_visible (self->body_box, TRUE);

	body_scrolled = gtk_scrolled_window_new (self->shared_hadjustment, self->shared_vadjustment);
	g_object_set (body_scrolled,
		"visible", TRUE,
		"halign", GTK_ALIGN_FILL,
		"hexpand", TRUE,
		"valign", GTK_ALIGN_FILL,
		"vexpand", TRUE,
		"shadow-type", GTK_SHADOW_NONE,
		"hscrollbar-policy", GTK_POLICY_AUTOMATIC,
		"vscrollbar-policy", GTK_POLICY_EXTERNAL,
		"overlay-scrolling", FALSE,
		NULL);
	gtk_container_add (GTK_CONTAINER (body_scrolled), self->body_box);

	self->body_slider = e_cal_view_slider_new (GTK_ORIENTATION_HORIZONTAL);
	g_object_set (self->body_slider,
		"visible", TRUE,
		"halign", GTK_ALIGN_FILL,
		"hexpand", TRUE,
		"valign", GTK_ALIGN_FILL,
		"vexpand", TRUE,
		NULL);
	gtk_container_add (GTK_CONTAINER (self->body_slider), body_scrolled);
	gtk_grid_attach (GTK_GRID (self), self->body_slider, 1, 2, 1, 1);

	g_signal_connect (self->body_slider, "size-allocate",
		G_CALLBACK (e_day_view_slider_size_allocate_cb), self);

	/* GtkScrolledWindow auto-wraps a non-GtkScrollable child (self->body_box,
	 * a plain GtkBox) in an internal GtkViewport, and hooks up focus-follow
	 * scrolling on THAT viewport -- not on body_box itself. That behavior
	 * clamps to the whole focused day column's allocation (its full 24
	 * hours), which fights with the precise per-cell scrolling already done
	 * in e_day_view_scroll_into_view(); disable it. */
	body_viewport = gtk_widget_get_parent (self->body_box);
	gtk_container_set_focus_vadjustment (GTK_CONTAINER (body_viewport), NULL);
	gtk_container_set_focus_hadjustment (GTK_CONTAINER (body_viewport), NULL);

	self->week_number_label = gtk_label_new (NULL);
	g_object_set (self->week_number_label,
		"visible", self->show_week_numbers,
		"justify", GTK_JUSTIFY_CENTER,
		"wrap", TRUE,
		"xalign", 0.5,
		"margin-top", 4,
		"margin-bottom", 4,
		"margin-start", 4,
		"margin-end", 4,
		NULL);
	gtk_grid_attach (GTK_GRID (self), self->week_number_label, 0, 0, 1, 1);

	zone_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 4);
	g_object_set (zone_box,
		"visible", TRUE,
		"valign", GTK_ALIGN_END,
		NULL);
	gtk_grid_attach (GTK_GRID (self), zone_box, 0, 1, 1, 1);

	self->zone_name_label = e_ellipsized_label_new (NULL);
	g_object_set (self->zone_name_label,
		"visible", TRUE,
		"wrap", FALSE,
		"xalign", 0.0,
		"valign", GTK_ALIGN_END,
		"margin-start", 4,
		"margin-end", 4,
		"margin-bottom", 4,
		NULL);
	gtk_box_pack_start (GTK_BOX (zone_box), self->zone_name_label, FALSE, FALSE, 0);

	self->second_zone_name_label = e_ellipsized_label_new (NULL);
	g_object_set (self->second_zone_name_label,
		"wrap", FALSE,
		"xalign", 0.0,
		"valign", GTK_ALIGN_END,
		"margin-start", 4,
		"margin-end", 4,
		"margin-bottom", 4,
		NULL);
	gtk_box_pack_start (GTK_BOX (zone_box), self->second_zone_name_label, FALSE, FALSE, 0);

	e_binding_bind_property (self->time_column, "zone-name",
		self->zone_name_label, "label",
		G_BINDING_SYNC_CREATE);
	e_binding_bind_property (self->time_column, "zone-full-name",
		self->zone_name_label, "tooltip-text",
		G_BINDING_SYNC_CREATE);
	e_binding_bind_property (self->time_column, "second-zone-name",
		self->second_zone_name_label, "label",
		G_BINDING_SYNC_CREATE);
	e_binding_bind_property (self->time_column, "second-zone-full-name",
		self->second_zone_name_label, "tooltip-text",
		G_BINDING_SYNC_CREATE);
	e_binding_bind_property_full (self->time_column, "second-zone-name",
		self->second_zone_name_label, "visible",
		G_BINDING_SYNC_CREATE,
		e_day_view_transform_zone_name_to_visible_cb,
		NULL, NULL, NULL);

	g_signal_connect_object (self->time_column, "layout-changed",
		G_CALLBACK (e_day_view_time_column_layout_changed_cb), self, 0);
	e_day_view_time_column_layout_changed_cb (self->time_column, self);

	self->vscrollbar = gtk_scrollbar_new (GTK_ORIENTATION_VERTICAL, self->shared_vadjustment);
	gtk_widget_set_visible (self->vscrollbar, TRUE);
	gtk_grid_attach (GTK_GRID (self), self->vscrollbar, 2, 2, 1, 1);

	e_day_view_set_visible_start (self, time (NULL));
}

static void
e_day_view_destroy (GtkWidget *widget)
{
	EDayView *self = E_DAY_VIEW (widget);

	/* Must happen before the day columns and the all-day area are destroyed below. */
	e_calendar_view_cancel_pending_editing (E_CALENDAR_VIEW (self));
	e_day_view_stop_resize (self);
	e_day_view_disarm_event_dnd (self);
	self->dragging = FALSE;
	e_day_view_stop_autoscroll (self);

	GTK_WIDGET_CLASS (e_day_view_parent_class)->destroy (widget);
}

static void
e_day_view_dispose (GObject *object)
{
	EDayView *self = E_DAY_VIEW (object);
	gint ii;

	g_clear_object (&self->resize_cursor);

	if (self->subscribed) {
		ECalModel *model = e_calendar_view_get_model (E_CALENDAR_VIEW (self));

		if (model)
			e_cal_data_model_unsubscribe (e_cal_model_get_data_model (model), E_CAL_DATA_MODEL_SUBSCRIBER (self));

		self->subscribed = FALSE;
	}

	for (ii = 0; ii < E_DAY_VIEW_MAX_DAYS; ii++)
		g_clear_object (&self->day_size_groups[ii]);

	g_clear_object (&self->shared_hadjustment);
	g_clear_object (&self->shared_vadjustment);
	g_clear_pointer (&self->selected_events, g_hash_table_unref);
	g_clear_pointer (&self->known_components, g_hash_table_unref);
	g_clear_pointer (&self->focused_event_key, e_calendar_view_selection_data_free);
	g_clear_pointer (&self->marcus_bains_color_dayview, g_free);
	g_clear_pointer (&self->marcus_bains_color_timebar, g_free);

	G_OBJECT_CLASS (e_day_view_parent_class)->dispose (object);
}

static gboolean
day_view_scroll_to_current_time_idle_cb (gpointer user_data)
{
	GWeakRef *weak_ref = user_data;
	EDayView *self = g_weak_ref_get (weak_ref);
	GtkAdjustment *adjustment;
	ICalTimezone *zone;
	ICalTime *now_tt;
	gdouble page_size, upper, lower_value, target_value, yy;
	guint hour, minute;
	time_t now;
	gint ii, day_index = -1;

	if (!self)
		return G_SOURCE_REMOVE;

	zone = e_cal_time_column_get_timezone (self->time_column);
	now_tt = i_cal_time_new_current_with_zone (zone);
	hour = i_cal_time_get_hour (now_tt);
	minute = i_cal_time_get_minute (now_tt);
	g_clear_object (&now_tt);

	yy = e_cal_time_column_time_to_y (self->time_column, hour, minute);

	adjustment = self->shared_vadjustment;
	page_size = gtk_adjustment_get_page_size (adjustment);
	upper = gtk_adjustment_get_upper (adjustment);
	lower_value = MAX (0.0, upper - page_size);
	target_value = CLAMP (yy - (page_size / 2.0), 0.0, lower_value);

	gtk_adjustment_set_value (adjustment, target_value);

	now = time (NULL);

	for (ii = 0; ii < self->days_shown; ii++) {
		if (now >= self->day_starts[ii] && now < self->day_ends[ii]) {
			day_index = ii;
			break;
		}
	}

	if (!self->has_selection) {
		guint division_minutes = e_cal_time_column_get_time_division_minutes (self->time_column);
		gint slot_day_index;
		time_t slot_reference, slot_start, slot_end;

		if (day_index >= 0) {
			slot_day_index = day_index;
			slot_reference = now;
		} else {
			slot_day_index = 0;
			slot_reference = self->day_starts[0] + ((time_t) hour * 3600) + ((time_t) minute * 60);
		}

		slot_start = e_day_view_round_down_to_division (self, slot_day_index, slot_reference);
		slot_end = slot_start + ((time_t) division_minutes * 60);

		day_view_set_selected_time_range (E_CALENDAR_VIEW (self), slot_start, slot_end);
	}

	g_object_unref (self);

	return G_SOURCE_REMOVE;
}

static void
e_day_view_scroll_to_current_time (EDayView *self)
{
	g_idle_add_full (G_PRIORITY_DEFAULT_IDLE, day_view_scroll_to_current_time_idle_cb,
		e_weak_ref_new (self), (GDestroyNotify) e_weak_ref_free);
}

static gboolean
day_view_center_on_time_division_change_idle_cb (gpointer user_data)
{
	GWeakRef *weak_ref = user_data;
	EDayView *self = g_weak_ref_get (weak_ref);
	GtkAdjustment *adjustment;
	gdouble page_size, upper, lower_value, target_value, yy_start, yy_end;
	gint day_index, row_height, n_rows, xx, yy;
	guint minute_of_day_start, minute_of_day_end;

	if (!self)
		return G_SOURCE_REMOVE;

	if (self->has_selection) {
		day_index = e_day_view_time_to_day_index (self, self->selected_start);
		if (day_index < 0)
			goto exit;

		row_height = e_cal_time_column_get_row_height (self->time_column);
		n_rows = e_cal_time_column_get_n_rows (self->time_column);

		minute_of_day_start = (self->selected_start - self->day_starts[day_index]) / 60;
		minute_of_day_end = (self->selected_end - self->day_starts[day_index]) / 60;

		yy_start = (gdouble) minute_of_day_start * n_rows * row_height / (24.0 * 60.0);
		yy_end = (gdouble) minute_of_day_end * n_rows * row_height / (24.0 * 60.0);
	} else if (self->focused_event_key && self->focused_part == E_DAY_VIEW_FOCUS_PART_HOURLY) {
		ECalComponentBagItem *item;
		GtkWidget *widget;
		GtkAllocation allocation;

		day_index = self->focused_day_index;
		if (day_index < 0 || day_index >= self->days_shown)
			goto exit;

		item = e_day_view_find_focused_item (self, day_index, E_DAY_VIEW_FOCUS_PART_HOURLY);
		if (!item)
			goto exit;

		widget = e_cal_day_column_get_item_widget (item);
		if (!widget || !gtk_widget_translate_coordinates (widget, self->body_box, 0, 0, &xx, &yy))
			goto exit;

		gtk_widget_get_allocation (widget, &allocation);

		yy_start = yy;
		yy_end = yy + allocation.height;
	} else {
		goto exit;
	}

	adjustment = self->shared_vadjustment;
	page_size = gtk_adjustment_get_page_size (adjustment);
	upper = gtk_adjustment_get_upper (adjustment);
	lower_value = MAX (0.0, upper - page_size);
	target_value = CLAMP (((yy_start + yy_end) / 2.0) - (page_size / 2.0), 0.0, lower_value);

	gtk_adjustment_set_value (adjustment, target_value);

 exit:
	g_object_unref (self);

	return G_SOURCE_REMOVE;
}

static void
e_day_view_center_on_time_division_change (EDayView *self)
{
	g_idle_add_full (G_PRIORITY_DEFAULT_IDLE, day_view_center_on_time_division_change_idle_cb,
		e_weak_ref_new (self), (GDestroyNotify) e_weak_ref_free);
}

static void
e_day_view_time_division_changed_cb (GObject *time_column,
				     GParamSpec *pspec,
				     gpointer user_data)
{
	EDayView *self = user_data;
	GtkAdjustment *adjustment = self->shared_vadjustment;
	gint row_height, n_rows;

	row_height = e_cal_time_column_get_row_height (self->time_column);
	n_rows = e_cal_time_column_get_n_rows (self->time_column);

	gtk_adjustment_configure (adjustment,
		gtk_adjustment_get_value (adjustment),
		gtk_adjustment_get_lower (adjustment),
		(gdouble) row_height * n_rows,
		gtk_adjustment_get_step_increment (adjustment),
		gtk_adjustment_get_page_increment (adjustment),
		gtk_adjustment_get_page_size (adjustment));

	e_day_view_center_on_time_division_change (self);
}

static void
e_day_view_map (GtkWidget *widget)
{
	EDayView *self = E_DAY_VIEW (widget);

	GTK_WIDGET_CLASS (e_day_view_parent_class)->map (widget);

	if (!self->did_initial_scroll) {
		self->did_initial_scroll = TRUE;
		e_day_view_scroll_to_current_time (self);
	}
}

static void
day_view_style_updated (GtkWidget *widget)
{
	EDayView *self = E_DAY_VIEW (widget);

	if (GTK_WIDGET_CLASS (e_day_view_parent_class)->style_updated)
		GTK_WIDGET_CLASS (e_day_view_parent_class)->style_updated (widget);

	e_day_view_update_work_day_columns (self);
}

static void
e_day_view_class_init (EDayViewClass *klass)
{
	GObjectClass *object_class;
	GtkWidgetClass *widget_class;
	ECalendarViewClass *view_class;

	object_class = G_OBJECT_CLASS (klass);
	object_class->constructed = e_day_view_constructed;
	object_class->dispose = e_day_view_dispose;
	object_class->set_property = e_day_view_set_property;
	object_class->get_property = e_day_view_get_property;

	widget_class = GTK_WIDGET_CLASS (klass);
	widget_class->map = e_day_view_map;
	widget_class->style_updated = day_view_style_updated;
	widget_class->focus = e_day_view_focus;
	widget_class->grab_focus = e_day_view_grab_focus;
	widget_class->destroy = e_day_view_destroy;

	view_class = E_CALENDAR_VIEW_CLASS (klass);
	view_class->get_selected_events = day_view_get_selected_events;
	view_class->get_selected_time_range = day_view_get_selected_time_range;
	view_class->set_selected_time_range = day_view_set_selected_time_range;
	view_class->get_visible_time_range = day_view_get_visible_time_range;
	view_class->precalc_visible_time_range = day_view_precalc_visible_time_range;
	view_class->update_query = day_view_update_query;
	view_class->paste_text = day_view_paste_text;
	view_class->get_description_text = day_view_get_description_text;
	view_class->select_all = day_view_select_all;

	/**
	 * EDayView:days-shown:
	 *
	 * How many consecutive days the view shows.
	 *
	 * Since: 3.64
	 **/
	properties[PROP_DAYS_SHOWN] = g_param_spec_int ("days-shown", NULL, NULL,
		1, E_DAY_VIEW_MAX_DAYS, 1,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	/**
	 * EDayView:show-marcus-bains-line:
	 *
	 * Whether to draw a "Marcus Bains" line at the current time, in
	 * the time column and in whichever day column matches today.
	 *
	 * Since: 3.64
	 **/
	properties[PROP_SHOW_MARCUS_BAINS_LINE] = g_param_spec_boolean ("show-marcus-bains-line", NULL, NULL,
		FALSE,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	/**
	 * EDayView:marcus-bains-color-dayview:
	 *
	 * The color to draw the "Marcus Bains" line with in the day
	 * columns themselves, as a string parseable by gdk_rgba_parse().
	 *
	 * Since: 3.64
	 **/
	properties[PROP_MARCUS_BAINS_COLOR_DAYVIEW] = g_param_spec_string ("marcus-bains-color-dayview", NULL, NULL,
		NULL,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	/**
	 * EDayView:marcus-bains-color-timebar:
	 *
	 * The color to draw the "Marcus Bains" line with in the time
	 * column, as a string parseable by gdk_rgba_parse().
	 *
	 * Since: 3.64
	 **/
	properties[PROP_MARCUS_BAINS_COLOR_TIMEBAR] = g_param_spec_string ("marcus-bains-color-timebar", NULL, NULL,
		NULL,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	/**
	 * EDayView:show-week-numbers:
	 *
	 * Whether to show the ISO 8601 week number of the first shown day,
	 * in the top left corner of the view.
	 *
	 * Since: 3.64
	 **/
	properties[PROP_SHOW_WEEK_NUMBERS] = g_param_spec_boolean ("show-week-numbers", NULL, NULL,
		FALSE,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	/**
	 * EDayView:skip-non-working-days:
	 *
	 * Whether to skip non-working days instead of showing them.
	 *
	 * Since: 3.64
	 **/
	properties[PROP_SKIP_NON_WORKING_DAYS] = g_param_spec_boolean ("skip-non-working-days", NULL, NULL,
		FALSE,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	g_object_class_install_properties (object_class, N_PROPS, properties);

	g_object_class_override_property (
		object_class,
		PROP_IS_EDITING,
		"is-editing");
}

static void
e_day_view_init (EDayView *self)
{
	self->days_shown = 1;
	self->focused_day_index = -1;
	self->focused_part = E_DAY_VIEW_FOCUS_PART_ALL_DAY;
	self->resize_drag_pos = E_CALENDAR_VIEW_POS_NONE;
	self->dnd_from_day_index = -1;
	self->dnd_press_time = (time_t) -1;

	self->selected_events = g_hash_table_new_full (e_calendar_view_selection_data_hash,
		e_calendar_view_selection_data_equal, e_calendar_view_selection_data_free, NULL);

	gtk_grid_set_row_spacing (GTK_GRID (self), 0);
	gtk_grid_set_column_spacing (GTK_GRID (self), 5);
	gtk_widget_set_visible (GTK_WIDGET (self), TRUE);
}

/**
 * e_day_view_new:
 * @model: an #ECalModel
 *
 * Creates a new #EDayView showing components from the @model.
 *
 * Returns: (transfer full): a new #EDayView, as an #ECalendarView
 *
 * Since: 3.64
 **/
ECalendarView *
e_day_view_new (ECalModel *model)
{
	g_return_val_if_fail (E_IS_CAL_MODEL (model), NULL);

	return g_object_new (E_TYPE_DAY_VIEW, "model", model, NULL);
}

/**
 * e_day_view_get_days_shown:
 * @self: an #EDayView
 *
 * Returns: how many days the @self shows
 *
 * Since: 3.64
 **/
gint
e_day_view_get_days_shown (EDayView *self)
{
	g_return_val_if_fail (E_IS_DAY_VIEW (self), 1);

	return self->days_shown;
}

/**
 * e_day_view_set_days_shown:
 * @self: an #EDayView
 * @days_shown: how many days to show
 *
 * Sets how many days the @self shows. With #EDayView:skip-non-working-days
 * set, these are not necessarily consecutive calendar days.
 *
 * Since: 3.64
 **/
void
e_day_view_set_days_shown (EDayView *self,
			   gint days_shown)
{
	g_return_if_fail (E_IS_DAY_VIEW (self));
	g_return_if_fail (days_shown >= 1 && days_shown <= E_DAY_VIEW_MAX_DAYS);

	if (self->days_shown == days_shown)
		return;

	self->days_shown = days_shown;

	g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_DAYS_SHOWN]);

	e_day_view_set_visible_start (self, self->day_starts[0]);
}

/**
 * e_day_view_get_show_marcus_bains_line:
 * @self: an #EDayView
 *
 * Returns: whether the @self draws a "Marcus Bains" line at the
 *    current time
 *
 * Since: 3.64
 **/
gboolean
e_day_view_get_show_marcus_bains_line (EDayView *self)
{
	g_return_val_if_fail (E_IS_DAY_VIEW (self), FALSE);

	return self->show_marcus_bains_line;
}

/**
 * e_day_view_set_show_marcus_bains_line:
 * @self: an #EDayView
 * @show_line: whether to show the line
 *
 * Sets whether the @self should draw a "Marcus Bains" line at the
 * current time, in the time column and in whichever day column
 * matches today.
 *
 * Since: 3.64
 **/
void
e_day_view_set_show_marcus_bains_line (EDayView *self,
				       gboolean show_line)
{
	g_return_if_fail (E_IS_DAY_VIEW (self));

	show_line = !!show_line;

	if (self->show_marcus_bains_line == show_line)
		return;

	self->show_marcus_bains_line = show_line;

	if (self->time_column) {
		e_cal_time_column_set_show_marcus_bains_line (self->time_column, show_line);
		e_day_view_update_marcus_bains_columns (self);
	}

	g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_SHOW_MARCUS_BAINS_LINE]);
}

/**
 * e_day_view_get_marcus_bains_color_dayview:
 * @self: an #EDayView
 *
 * Returns: (nullable): the color the @self draws the "Marcus Bains" line
 *    with in the day columns, or %NULL for the built-in default
 *
 * Since: 3.64
 **/
const gchar *
e_day_view_get_marcus_bains_color_dayview (EDayView *self)
{
	g_return_val_if_fail (E_IS_DAY_VIEW (self), NULL);

	return self->marcus_bains_color_dayview;
}

/**
 * e_day_view_set_marcus_bains_color_dayview:
 * @self: an #EDayView
 * @color: (nullable): the color to use, as a string parseable by
 *    gdk_rgba_parse(), or %NULL to use the built-in default
 *
 * Sets the color the @self should draw the "Marcus Bains" line with in
 * the day columns.
 *
 * Since: 3.64
 **/
void
e_day_view_set_marcus_bains_color_dayview (EDayView *self,
					   const gchar *color)
{
	g_return_if_fail (E_IS_DAY_VIEW (self));

	if (g_strcmp0 (self->marcus_bains_color_dayview, color) == 0)
		return;

	g_free (self->marcus_bains_color_dayview);
	self->marcus_bains_color_dayview = g_strdup (color);

	if (self->day_columns[0])
		e_day_view_update_marcus_bains_day_view_color (self);

	g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_MARCUS_BAINS_COLOR_DAYVIEW]);
}

/**
 * e_day_view_get_marcus_bains_color_timebar:
 * @self: an #EDayView
 *
 * Returns: (nullable): the color the @self draws the "Marcus Bains" line
 *    with in the time column, or %NULL for the built-in default
 *
 * Since: 3.64
 **/
const gchar *
e_day_view_get_marcus_bains_color_timebar (EDayView *self)
{
	g_return_val_if_fail (E_IS_DAY_VIEW (self), NULL);

	return self->marcus_bains_color_timebar;
}

/**
 * e_day_view_set_marcus_bains_color_timebar:
 * @self: an #EDayView
 * @color: (nullable): the color to use, as a string parseable by
 *    gdk_rgba_parse(), or %NULL to use the built-in default
 *
 * Sets the color the @self should draw the "Marcus Bains" line with in
 * the time column.
 *
 * Since: 3.64
 **/
void
e_day_view_set_marcus_bains_color_timebar (EDayView *self,
					   const gchar *color)
{
	g_return_if_fail (E_IS_DAY_VIEW (self));

	if (g_strcmp0 (self->marcus_bains_color_timebar, color) == 0)
		return;

	g_free (self->marcus_bains_color_timebar);
	self->marcus_bains_color_timebar = g_strdup (color);

	if (self->time_column)
		e_cal_time_column_set_marcus_bains_time_bar_color (self->time_column, color);

	g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_MARCUS_BAINS_COLOR_TIMEBAR]);
}

/**
 * e_day_view_get_show_week_numbers:
 * @self: an #EDayView
 *
 * Returns: whether the @self shows the ISO 8601 week number of the
 *    first shown day
 *
 * Since: 3.64
 **/
gboolean
e_day_view_get_show_week_numbers (EDayView *self)
{
	g_return_val_if_fail (E_IS_DAY_VIEW (self), FALSE);

	return self->show_week_numbers;
}

/**
 * e_day_view_set_show_week_numbers:
 * @self: an #EDayView
 * @show_week_numbers: whether to show the week number
 *
 * Sets whether the @self should show the ISO 8601 week number of the
 * first shown day, in the top left corner of the view.
 *
 * Since: 3.64
 **/
void
e_day_view_set_show_week_numbers (EDayView *self,
				  gboolean show_week_numbers)
{
	g_return_if_fail (E_IS_DAY_VIEW (self));

	show_week_numbers = !!show_week_numbers;

	if (self->show_week_numbers == show_week_numbers)
		return;

	self->show_week_numbers = show_week_numbers;

	if (self->week_number_label) {
		e_day_view_update_week_number_label (self);
		gtk_widget_set_visible (self->week_number_label, show_week_numbers);
	}

	g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_SHOW_WEEK_NUMBERS]);
}

/**
 * e_day_view_get_skip_non_working_days:
 * @self: an #EDayView
 *
 * Returns: whether the @self skips non-working days instead of showing them
 *
 * Since: 3.64
 **/
gboolean
e_day_view_get_skip_non_working_days (EDayView *self)
{
	g_return_val_if_fail (E_IS_DAY_VIEW (self), FALSE);

	return self->skip_non_working_days;
}

/**
 * e_day_view_set_skip_non_working_days:
 * @self: an #EDayView
 * @skip_non_working_days: whether to skip non-working days
 *
 * Sets whether the @self shows only the #ECalModel's configured work
 * days, skipping any non-working day in between, instead of showing
 * every consecutive day.
 *
 * Since: 3.64
 **/
void
e_day_view_set_skip_non_working_days (EDayView *self,
				      gboolean skip_non_working_days)
{
	g_return_if_fail (E_IS_DAY_VIEW (self));

	skip_non_working_days = !!skip_non_working_days;

	if (self->skip_non_working_days == skip_non_working_days)
		return;

	self->skip_non_working_days = skip_non_working_days;

	g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_SKIP_NON_WORKING_DAYS]);

	e_day_view_set_visible_start (self, self->day_starts[0]);
}

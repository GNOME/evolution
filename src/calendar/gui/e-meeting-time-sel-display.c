/*
 * SPDX-FileCopyrightText: (C) 1999-2008 Novell, Inc. (www.novell.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileContributor: Damon Chaplin <damon@gtk.org>
 */

#include "evolution-config.h"

#include <time.h>
#include <glib/gi18n.h>

#include "calendar-config.h"
#include "e-meeting-time-sel-display.h"
#include "e-meeting-time-sel.h"

#define E_MEETING_TIME_SELECTOR_DRAW_GRID_LINES_AT_BOTTOM 0

struct _EMeetingTimeSelectorDisplay {
	GtkDrawingArea parent;

	EMeetingTimeSelector *mts;

	GtkAdjustment *hadjustment;
	GtkAdjustment *vadjustment;
	gulong hadj_value_changed_id;
	gulong vadj_value_changed_id;

	GdkCursor *normal_cursor;
	GdkCursor *resize_cursor;
	GdkCursor *busy_cursor;
	GdkCursor *last_cursor_set;
};

G_DEFINE_TYPE (EMeetingTimeSelectorDisplay, e_meeting_time_selector_display, GTK_TYPE_DRAWING_AREA)

static gint	display_find_first_busy_period		(EMeetingTimeSelectorDisplay *self,
							 GDate *date,
							 EMeetingAttendee *attendee);
static void	display_paint_attendee_busy_periods	(EMeetingTimeSelectorDisplay *self,
							 cairo_t *cr,
							 EMeetingAttendee *attendee,
							 gint x,
							 gint y,
							 gint width,
							 gint row_height,
							 gint first_period,
							 EMeetingFreeBusyType busy_type);
static gboolean	display_calculate_busy_range		(EMeetingTimeSelector *mts,
							 EMeetingAttendee *attendee,
							 gint x,
							 gint width,
							 gint *start_x,
							 gint *end_x);

static gint
display_get_scroll_x (EMeetingTimeSelectorDisplay *self)
{
	return self->hadjustment ? (gint) gtk_adjustment_get_value (self->hadjustment) : 0;
}

static gint
display_get_scroll_y (EMeetingTimeSelectorDisplay *self)
{
	return self->vadjustment ? (gint) gtk_adjustment_get_value (self->vadjustment) : 0;
}

static gboolean
display_is_top (EMeetingTimeSelectorDisplay *self)
{
	return self->mts && GTK_WIDGET (self->mts->display_top) == GTK_WIDGET (self);
}

static void
display_set_cursor (EMeetingTimeSelectorDisplay *self,
		    GdkCursor *cursor)
{
	GdkWindow *window;

	if (self->last_cursor_set == cursor)
		return;

	self->last_cursor_set = cursor;

	window = gtk_widget_get_window (GTK_WIDGET (self));
	if (window)
		gdk_window_set_cursor (window, cursor);
}

static void
draw_strikeout_box (EMeetingTimeSelectorDisplay *self,
		    cairo_t *cr,
		    gint x,
		    gint y,
		    gint width,
		    gint height,
		    gint scroll_x,
		    gint scroll_y)
{
	EMeetingTimeSelector *mts = self->mts;

	cairo_save (cr);

	cairo_rectangle (cr, x, y, width, height);
	cairo_clip (cr);

	cairo_translate (cr, -scroll_x, -scroll_y);
	cairo_set_source (cr, mts->no_info_pattern);
	cairo_paint (cr);

	cairo_restore (cr);
}

static void
display_paint_day_top (EMeetingTimeSelectorDisplay *self,
		       cairo_t *cr,
		       GDate *date,
		       gint x,
		       gint scroll_y,
		       gint width,
		       gint height)
{
	EMeetingTimeSelector *mts;
	gint y, grid_x;
	gchar *str;
	gint hour, hour_x, hour_y;
	PangoLayout *layout;
	GdkRGBA rgba;
	struct tm tm_time;

	cairo_save (cr);

	cairo_set_line_width (cr, 1.0);

	mts = self->mts;

	layout = gtk_widget_create_pango_layout (GTK_WIDGET (mts), NULL);

	y = mts->row_height - 1 - scroll_y;

	gdk_cairo_set_source_rgba (cr, &mts->grid_color);
	cairo_move_to (cr, x + 0.5, y + 0.5);
	cairo_rel_line_to (cr, mts->day_width - 1, 0);
	cairo_stroke (cr);

	gdk_cairo_set_source_rgba (cr, &mts->grid_shadow_color);
	cairo_move_to (cr, x + 0.5, y + 1.5);
	cairo_rel_line_to (cr, mts->day_width - 1, 0);
	cairo_stroke (cr);

	gdk_cairo_set_source_rgba (cr, &mts->grid_color);
	y += mts->row_height;
	cairo_move_to (cr, x + 0.5, y + 0.5);
	cairo_rel_line_to (cr, mts->day_width - 1, 0);
	y += mts->row_height;
	cairo_move_to (cr, x + 0.5, y + 0.5);
	cairo_rel_line_to (cr, mts->day_width - 1, 0);

	for (grid_x = mts->col_width - 1;
	     grid_x < mts->day_width - mts->col_width;
	     grid_x += mts->col_width) {
		cairo_move_to (cr, x + grid_x + 0.5, mts->row_height * 2 - 1 - scroll_y + 0.5);
		cairo_line_to (cr, x + grid_x + 0.5, height + 0.5);
	}
	grid_x = mts->day_width - 2;
	cairo_move_to (cr, x + grid_x + 0.5, 0.5);
	cairo_rel_line_to (cr, 0, height);
	grid_x++;
	cairo_move_to (cr, x + grid_x + 0.5, 0.5);
	cairo_rel_line_to (cr, 0, height);
	cairo_stroke (cr);

	g_date_to_struct_tm (date, &tm_time);
	str = e_datetime_format_format_tm ("calendar", "table",  DTFormatKindDate, &tm_time);

	g_return_if_fail (str != NULL);

	if (mts->date_format == E_MEETING_TIME_SELECTOR_DATE_ABBREVIATED_DAY
	    && !e_datetime_format_includes_day_name ("calendar", "table",  DTFormatKindDate)) {
		gchar buffer[128];
		gchar *tmp;

		g_date_strftime (buffer, sizeof (buffer), "%a", date);

		tmp = str;
		str = g_strconcat (buffer, " ", str, NULL);
		g_free (tmp);
	}

	e_utils_get_theme_color (GTK_WIDGET (mts), "theme_fg_color", E_UTILS_DEFAULT_THEME_FG_COLOR, &rgba);
	gdk_cairo_set_source_rgba (cr, &rgba);

	cairo_save (cr);

	cairo_rectangle (cr, x, -scroll_y, mts->day_width - 2, mts->row_height - 2);
	cairo_clip (cr);

	pango_layout_set_text (layout, str, -1);
	cairo_move_to (cr, x + 2, 4 - scroll_y);
	pango_cairo_show_layout (cr, layout);

	cairo_restore (cr);

	hour = mts->first_hour_shown;
	hour_x = x + 2;
	hour_y = mts->row_height + 4 - scroll_y;
	while (hour < mts->last_hour_shown) {
		if (e_meeting_time_selector_get_use_24_hour_format (mts))
			pango_layout_set_text (layout, EMeetingTimeSelectorHours[hour], -1);
		else
			pango_layout_set_text (layout, EMeetingTimeSelectorHours12[hour], -1);

		cairo_move_to (cr, hour_x, hour_y);
		pango_cairo_show_layout (cr, layout);

		hour += mts->zoomed_out ? 3 : 1;
		hour_x += mts->col_width;
	}

	g_object_unref (layout);
	cairo_restore (cr);
	g_free (str);
}

static void
display_paint_all_attendees_busy_periods (EMeetingTimeSelectorDisplay *self,
					  cairo_t *cr,
					  GDate *date,
					  gint x,
					  gint scroll_y,
					  gint width,
					  gint height)
{
	EMeetingTimeSelector *mts;
	EMeetingAttendee *attendee;
	EMeetingFreeBusyType busy_type;
	const GPtrArray *attendees;
	gint row, y;
	gint *first_periods;

	mts = self->mts;

	y = 2 * mts->row_height - scroll_y - 1;

	attendees = e_meeting_store_get_free_busy_attendees (mts->model);

	first_periods = g_new0 (gint, attendees->len + 1);
	for (row = 0; row < attendees->len; row++) {
		first_periods[row] = display_find_first_busy_period (self, date,
			g_ptr_array_index (attendees, row));
	}

	for (busy_type = 0;
	     busy_type < E_MEETING_FREE_BUSY_LAST;
	     busy_type++) {
		gdk_cairo_set_source_rgba (cr, &mts->busy_colors[busy_type]);
		for (row = 0; row < attendees->len; row++) {
			if (first_periods[row] == -1)
				continue;
			attendee = g_ptr_array_index (attendees, row);
			display_paint_attendee_busy_periods (self, cr, attendee, x, y, width,
				mts->row_height, first_periods[row], busy_type);
		}
	}

	g_free (first_periods);
}

static void
display_paint_day (EMeetingTimeSelectorDisplay *self,
		   cairo_t *cr,
		   GDate *date,
		   gint x,
		   gint scroll_y,
		   gint width,
		   gint height)
{
	EMeetingTimeSelector *mts;
	gint grid_x, grid_y, row, row_top, row_height, count, unused_y;

	cairo_save (cr);
	cairo_set_line_width (cr, 1.0);

	mts = self->mts;
	count = e_meeting_store_get_num_rows (mts->model);
	unused_y = e_meeting_time_selector_get_rows_height (mts) - scroll_y;

	row = e_meeting_time_selector_find_row_at_y (mts, scroll_y);
	if (row < 0)
		row = 0;

	gdk_cairo_set_source_rgba (cr, &mts->grid_color);
	for (; row < count; row++) {
		e_meeting_time_selector_get_row_extents (mts, row, &row_top, &row_height);
		grid_y = row_top - scroll_y;
		if (grid_y >= height)
			break;

		cairo_move_to (cr, 0, grid_y);
		cairo_rel_line_to (cr, width, 0);
		cairo_stroke (cr);
	}

	if (unused_y < height) {
		cairo_move_to (cr, 0, unused_y);
		cairo_rel_line_to (cr, width, 0);
		cairo_stroke (cr);
	}

	gdk_cairo_set_source_rgba (cr, &mts->grid_unused_color);
	for (grid_y = unused_y + mts->row_height;
	     grid_y < height;
	     grid_y += mts->row_height) {
		if (grid_y < 0)
			continue;
		cairo_move_to (cr, 0, grid_y);
		cairo_rel_line_to (cr, width, 0);
		cairo_stroke (cr);
	}

	if (unused_y >= 0) {
		gdk_cairo_set_source_rgba (cr, &mts->grid_color);
		for (grid_x = mts->col_width - 1;
		     grid_x < mts->day_width - mts->col_width;
		     grid_x += mts->col_width)
			{
				cairo_move_to (cr, x + grid_x, 0);
				cairo_line_to (cr, x + grid_x, unused_y - 1);
			}
		cairo_stroke (cr);

		cairo_rectangle (
			cr,
			x + mts->day_width - 2, 0,
			2, unused_y);
		cairo_fill (cr);
	}

	if (unused_y < height) {
		gdk_cairo_set_source_rgba (cr, &mts->grid_unused_color);
		for (grid_x = mts->col_width - 1;
		     grid_x < mts->day_width - mts->col_width;
		     grid_x += mts->col_width)
			{
				cairo_move_to (cr, x + grid_x, unused_y);
				cairo_line_to (cr, x + grid_x, height);
			}
		cairo_stroke (cr);

		cairo_rectangle (
			cr,
			x + mts->day_width - 2, unused_y,
			2, height - unused_y);
		cairo_fill (cr);
	}

	cairo_restore (cr);
}

static void
display_paint_busy_periods (EMeetingTimeSelectorDisplay *self,
			    cairo_t *cr,
			    GDate *date,
			    gint x,
			    gint scroll_y,
			    gint width,
			    gint height)
{
	EMeetingTimeSelector *mts;
	EMeetingAttendee *attendee;
	EMeetingFreeBusyType busy_type;
	gint row, y, row_top, row_height, count, first_period;

	mts = self->mts;
	count = e_meeting_store_get_num_rows (mts->model);

	row = e_meeting_time_selector_find_row_at_y (mts, scroll_y);
	if (row < 0)
		row = 0;

	while (row < count) {
		e_meeting_time_selector_get_row_extents (mts, row, &row_top, &row_height);
		y = row_top - scroll_y;
		if (y >= height)
			break;

		attendee = e_meeting_store_find_busy_attendee_at_row (mts->model, row);

		first_period = display_find_first_busy_period (self, date, attendee);
		if (first_period != -1) {
			for (busy_type = 0;
			     busy_type < E_MEETING_FREE_BUSY_LAST;
			     busy_type++) {
				gdk_cairo_set_source_rgba (cr, &mts->busy_colors[busy_type]);
				display_paint_attendee_busy_periods (self, cr, attendee, x, y, width,
					row_height, first_period, busy_type);
			}
		}
		row++;
	}
}

static gboolean
display_draw (GtkWidget *widget,
	      cairo_t *cr,
	      gpointer user_data)
{
	EMeetingTimeSelectorDisplay *self;
	EMeetingTimeSelector *mts;
	EMeetingAttendee *attendee;
	gint scroll_x, scroll_y;
	gint day_x, meeting_start_x, meeting_end_x, bar_y, bar_height;
	gint row, row_y, row_height, row_count, start_x, end_x;
	gint width, height;
	GDate date, last_date, current_date;
	gboolean draw_top, show_meeting_time;

	self = E_MEETING_TIME_SELECTOR_DISPLAY (widget);
	mts = self->mts;
	if (!mts)
		return FALSE;

	scroll_x = display_get_scroll_x (self);
	scroll_y = display_get_scroll_y (self);
	width = gtk_widget_get_allocated_width (widget);
	height = gtk_widget_get_allocated_height (widget);
	draw_top = display_is_top (self);

	e_meeting_time_selector_calculate_day_and_position (
		mts, scroll_x,
		&date, &day_x);
	e_meeting_time_selector_calculate_day_and_position (
		mts, scroll_x + width,
		&last_date, NULL);

	cairo_save (cr);
	if (draw_top) {
		gdk_cairo_set_source_rgba (cr, &mts->all_attendees_bg_color);
		cairo_rectangle (
			cr, 0, mts->row_height * 2 - scroll_y,
			width, mts->row_height);
		cairo_fill (cr);
	} else {
		gdk_cairo_set_source_rgba (cr, &mts->bg_color);
		cairo_rectangle (cr,  0, 0, width, height);
		cairo_fill (cr);
	}
	cairo_restore (cr);

	show_meeting_time = e_meeting_time_selector_get_meeting_time_positions (mts, &meeting_start_x, &meeting_end_x);

	if (show_meeting_time
	    && (meeting_end_x - 1 >= scroll_x) && (meeting_start_x + 1 < scroll_x + width)
	    && (meeting_end_x - meeting_start_x > 2)) {
		cairo_save (cr);
		gdk_cairo_set_source_rgba (cr, &mts->meeting_time_bg_color);
		if (draw_top) {
			cairo_rectangle (
				cr, meeting_start_x + 1 - scroll_x, mts->row_height * 2 - scroll_y,
				meeting_end_x - meeting_start_x - 2, mts->row_height);
			cairo_fill (cr);
		} else {
			cairo_rectangle (
				cr, meeting_start_x + 1 - scroll_x, 0,
				meeting_end_x - meeting_start_x - 2, height);
			cairo_fill (cr);
		}
		cairo_restore (cr);
	}

	if (!draw_top) {
		row_count = e_meeting_store_get_num_rows (mts->model);

		gdk_cairo_set_source_rgba (cr, &mts->grid_color);
		row = e_meeting_time_selector_find_row_at_y (mts, scroll_y);
		if (row < 0)
			row = 0;

		while (row < row_count) {
			attendee = e_meeting_store_find_busy_attendee_at_row (mts->model, row);
			if (!attendee)
				break;

			e_meeting_time_selector_get_row_extents (mts, row, &row_y, &row_height);
			row_y -= scroll_y;
			if (row_y >= height)
				break;

			if (e_meeting_attendee_get_has_calendar_info (attendee)) {
				if (display_calculate_busy_range (mts, attendee, scroll_x, width, &start_x, &end_x)) {
					if (start_x >= width || end_x <= 0) {
						draw_strikeout_box (self, cr, 0, row_y, width, row_height, scroll_x, scroll_y);
					} else {
						if (start_x >= 0) {
							draw_strikeout_box (self, cr, 0, row_y, start_x, row_height, scroll_x, scroll_y);
							cairo_move_to (cr, start_x, row_y);
							cairo_line_to (cr, start_x, row_y + row_height);
							cairo_stroke (cr);
						}
						if (end_x <= width) {
							draw_strikeout_box (self, cr, end_x, row_y, width - end_x, row_height, scroll_x, scroll_y);
							cairo_move_to (cr, end_x, row_y);
							cairo_line_to (cr, end_x, row_y + row_height);
							cairo_stroke (cr);
						}
					}
				}
			} else {
				draw_strikeout_box (self, cr, 0, row_y, width, row_height, scroll_x, scroll_y);
			}
			row++;
		}
	}

	current_date = date;
	for (;;) {
		if (draw_top)
			display_paint_day_top (self, cr, &current_date, day_x, scroll_y, width, height);
		else
			display_paint_day (self, cr, &current_date, day_x, scroll_y, width, height);

		day_x += mts->day_width;
		if (g_date_compare (&current_date, &last_date) == 0)
			break;
		g_date_add_days (&current_date, 1);
	}

	if (draw_top)
		display_paint_all_attendees_busy_periods (self, cr, &date, scroll_x, scroll_y, width, height);
	else
		display_paint_busy_periods (self, cr, &date, scroll_x, scroll_y, width, height);

	if (show_meeting_time) {
		if (draw_top) {
			bar_y = mts->row_height * 2 - scroll_y;
			bar_height = mts->row_height;
		} else {
			bar_y = 0;
			bar_height = height;
		}

		cairo_save (cr);
		gdk_cairo_set_source_rgba (cr, &mts->grid_color);

		if ((meeting_start_x + 2 >= scroll_x)
		    && (meeting_start_x - 2 < scroll_x + width)) {
			cairo_rectangle (
				cr, meeting_start_x - 2 - scroll_x, bar_y,
				5, bar_height);
			cairo_fill (cr);
		}

		if ((meeting_end_x + 2 >= scroll_x)
		    && (meeting_end_x - 2 < scroll_x + width)) {
			cairo_rectangle (
				cr, meeting_end_x - 2 - scroll_x, bar_y,
				5, bar_height);
			cairo_fill (cr);
		}
		cairo_restore (cr);
	}

	return FALSE;
}

static gint
display_find_first_busy_period (EMeetingTimeSelectorDisplay *self,
				GDate *date,
				EMeetingAttendee *attendee)
{
	EMeetingTimeSelector *mts;
	const GArray *busy_periods;
	EMeetingFreeBusyPeriod *period;
	gint period_num;

	mts = self->mts;

	period_num = e_meeting_attendee_find_first_busy_period (attendee, date);
	if (period_num == -1)
		return -1;

	busy_periods = e_meeting_attendee_get_busy_periods (attendee);
	period = &g_array_index (busy_periods, EMeetingFreeBusyPeriod, period_num);
	if (g_date_compare (&mts->last_date_shown, &period->start.date) < 0)
		return -1;

	return period_num;
}

static void
display_paint_attendee_busy_periods (EMeetingTimeSelectorDisplay *self,
				     cairo_t *cr,
				     EMeetingAttendee *attendee,
				     gint x,
				     gint y,
				     gint width,
				     gint row_height,
				     gint first_period,
				     EMeetingFreeBusyType busy_type)
{
	EMeetingTimeSelector *mts;
	const GArray *busy_periods;
	EMeetingFreeBusyPeriod *period;
	gint period_num, x1, x2, x2_within_day, x2_within_col;

	mts = self->mts;

	busy_periods = e_meeting_attendee_get_busy_periods (attendee);
	for (period_num = first_period;
	     period_num < busy_periods->len;
	     period_num++) {
		period = &g_array_index (busy_periods, EMeetingFreeBusyPeriod, period_num);

		if (period->busy_type != busy_type)
			continue;

		x1 = e_meeting_time_selector_calculate_time_position (mts, &period->start);
		if (x1 >= x + width)
			return;

		x2 = e_meeting_time_selector_calculate_time_position (mts, &period->end);
		if (x2 <= x)
			continue;

		x2_within_day = x2 % mts->day_width;
		if (x2_within_day == 0) {
			x2 -= 2;
		} else if (x2_within_day == mts->day_width - 1) {
			x2 -= 1;
		} else {
			x2_within_col = x2_within_day % mts->col_width;
			if (x2_within_col == 0 && x2 > x1 + 1)
				x2 -= 1;
		}

		if (x2 - x1 > 0) {
#if E_MEETING_TIME_SELECTOR_DRAW_GRID_LINES_AT_BOTTOM
			cairo_rectangle (
				cr, x1 - x, y + 2,
				x2 - x1, row_height - 5);
#else
			cairo_rectangle (
				cr, x1 - x, y + 3,
				x2 - x1, row_height - 5);
#endif
			cairo_fill (cr);
		}
	}
}

static void
display_unmap (GtkWidget *widget,
	       gpointer user_data)
{
	EMeetingTimeSelectorDisplay *self = E_MEETING_TIME_SELECTOR_DISPLAY (widget);

	self->last_cursor_set = NULL;

	if (self->mts) {
		self->mts->dragging_position = E_MEETING_TIME_SELECTOR_POS_NONE;
		e_meeting_time_selector_remove_timeout (self->mts);
	}
}

static EMeetingTimeSelectorPosition
display_get_drag_position (EMeetingTimeSelectorDisplay *self,
			   gint x,
			   gint y)
{
	EMeetingTimeSelector *mts;
	gboolean draw_top;
	gint meeting_start_x, meeting_end_x;

	mts = self->mts;
	draw_top = display_is_top (self);

	if (draw_top && y < mts->row_height * 2)
		return E_MEETING_TIME_SELECTOR_POS_NONE;

	if (!e_meeting_time_selector_get_meeting_time_positions (mts, &meeting_start_x, &meeting_end_x))
		return E_MEETING_TIME_SELECTOR_POS_NONE;

	if (x >= meeting_end_x - 2 && x <= meeting_end_x + 2)
		return E_MEETING_TIME_SELECTOR_POS_END;

	if (x >= meeting_start_x - 2 && x <= meeting_start_x + 2)
		return E_MEETING_TIME_SELECTOR_POS_START;

	return E_MEETING_TIME_SELECTOR_POS_NONE;
}

static gboolean
display_calculate_busy_range (EMeetingTimeSelector *mts,
			      EMeetingAttendee *attendee,
			      gint x,
			      gint width,
			      gint *start_x,
			      gint *end_x)
{
	EMeetingTime busy_periods_start;
	EMeetingTime busy_periods_end;

	busy_periods_start = e_meeting_attendee_get_start_busy_range (attendee);
	busy_periods_end = e_meeting_attendee_get_end_busy_range (attendee);

	*start_x = -1;
	*end_x = -1;

	if (!g_date_valid (&busy_periods_start.date)
	    || !g_date_valid (&busy_periods_end.date))
		return FALSE;

	*start_x = e_meeting_time_selector_calculate_time_position (mts, &busy_periods_start) - x - 1;

	*end_x = e_meeting_time_selector_calculate_time_position (mts, &busy_periods_end) - x;

	return TRUE;
}

static gboolean
display_button_press (GtkWidget *widget,
		      GdkEventButton *event,
		      gpointer user_data)
{
	EMeetingTimeSelectorDisplay *self = E_MEETING_TIME_SELECTOR_DISPLAY (widget);
	EMeetingTimeSelector *mts;
	EMeetingTime start_time, end_time;
	EMeetingTimeSelectorPosition position;
	GDate *start_date, *end_date;
	gint x, y;

	mts = self->mts;
	if (!mts)
		return FALSE;

	x = (gint) event->x + display_get_scroll_x (self);
	y = (gint) event->y + display_get_scroll_y (self);

	position = display_get_drag_position (self, x, y);
	if (position != E_MEETING_TIME_SELECTOR_POS_NONE) {
		mts->dragging_position = position;
		display_set_cursor (self, self->resize_cursor);
		return TRUE;
	}

	e_meeting_time_selector_calculate_time (mts, x, &start_time);
	start_date = &start_time.date;
	end_date = &end_time.date;

	if (!mts->all_day) {
		gint astart_year, astart_month, astart_day, astart_hour, astart_minute;
		gint aend_year, aend_month, aend_day, aend_hour, aend_minute;
		gint hdiff, mdiff;
		GDate asdate, aedate;

		e_meeting_time_selector_get_meeting_time (
			mts,
			&astart_year,
			&astart_month,
			&astart_day,
			&astart_hour,
			&astart_minute,
			&aend_year,
			&aend_month,
			&aend_day,
			&aend_hour,
			&aend_minute);
		if (mts->zoomed_out)
			start_time.minute = 0;
		else
			start_time.minute -= start_time.minute % 30;

		g_date_set_dmy (&asdate, astart_day, astart_month, astart_year);
		g_date_set_dmy (&aedate, aend_day, aend_month, aend_year);
		end_time = start_time;
		mdiff = end_time.minute + aend_minute - astart_minute;
		hdiff = end_time.hour + aend_hour - astart_hour + (24 * g_date_days_between (&asdate, &aedate));
		while (mdiff < 0) {
			mdiff += 60;
			hdiff -= 1;
		}
		while (mdiff > 60) {
			mdiff -= 60;
			hdiff += 1;
		}
		while (hdiff < 0) {
			hdiff += 24;
			g_date_subtract_days (end_date, 1);
		}
		while (hdiff >= 24) {
			hdiff -= 24;
			g_date_add_days (end_date, 1);
		}
		end_time.minute = mdiff;
		end_time.hour = hdiff;
	} else {
		start_time.hour = 0;
		start_time.minute = 0;
		end_time = start_time;
		g_date_add_days (&end_time.date, 1);
	}

	e_meeting_time_selector_fix_time_overflows (&end_time);

	e_meeting_time_selector_set_meeting_time (
		mts,
		g_date_get_year (start_date),
		g_date_get_month (start_date),
		g_date_get_day (start_date),
		start_time.hour,
		start_time.minute,
		g_date_get_year (end_date),
		g_date_get_month (end_date),
		g_date_get_day (end_date),
		end_time.hour,
		end_time.minute);

	return FALSE;
}

static gboolean
display_button_release (GtkWidget *widget,
			GdkEventButton *event,
			gpointer user_data)
{
	EMeetingTimeSelectorDisplay *self = E_MEETING_TIME_SELECTOR_DISPLAY (widget);
	EMeetingTimeSelector *mts = self->mts;

	if (!mts)
		return FALSE;

	if (mts->dragging_position != E_MEETING_TIME_SELECTOR_POS_NONE) {
		mts->dragging_position = E_MEETING_TIME_SELECTOR_POS_NONE;
		e_meeting_time_selector_remove_timeout (mts);

		display_set_cursor (self,
			mts->last_cursor_set == GDK_WATCH ? self->busy_cursor : self->normal_cursor);
	}

	return FALSE;
}

static gboolean
display_motion_notify (GtkWidget *widget,
		       GdkEventMotion *event,
		       gpointer user_data)
{
	EMeetingTimeSelectorDisplay *self = E_MEETING_TIME_SELECTOR_DISPLAY (widget);
	EMeetingTimeSelector *mts = self->mts;
	EMeetingTimeSelectorPosition position;
	GdkCursor *cursor;
	gint x, y;

	if (!mts)
		return FALSE;

	x = (gint) event->x + display_get_scroll_x (self);
	y = (gint) event->y + display_get_scroll_y (self);

	if (mts->dragging_position != E_MEETING_TIME_SELECTOR_POS_NONE) {
		e_meeting_time_selector_drag_meeting_time (mts, x);
		return TRUE;
	}

	position = display_get_drag_position (self, x, y);

	if (position != E_MEETING_TIME_SELECTOR_POS_NONE)
		cursor = self->resize_cursor;
	else if (mts->last_cursor_set == GDK_WATCH)
		cursor = self->busy_cursor;
	else
		cursor = self->normal_cursor;

	display_set_cursor (self, cursor);

	return FALSE;
}

static void
e_meeting_time_selector_display_dispose (GObject *object)
{
	EMeetingTimeSelectorDisplay *self = E_MEETING_TIME_SELECTOR_DISPLAY (object);

	if (self->hadjustment) {
		if (self->hadj_value_changed_id)
			g_signal_handler_disconnect (self->hadjustment, self->hadj_value_changed_id);
		self->hadj_value_changed_id = 0;
		g_clear_object (&self->hadjustment);
	}

	if (self->vadjustment) {
		if (self->vadj_value_changed_id)
			g_signal_handler_disconnect (self->vadjustment, self->vadj_value_changed_id);
		self->vadj_value_changed_id = 0;
		g_clear_object (&self->vadjustment);
	}

	g_clear_object (&self->normal_cursor);
	g_clear_object (&self->resize_cursor);
	g_clear_object (&self->busy_cursor);

	self->last_cursor_set = NULL;
	self->mts = NULL;

	G_OBJECT_CLASS (e_meeting_time_selector_display_parent_class)->dispose (object);
}

static void
e_meeting_time_selector_display_class_init (EMeetingTimeSelectorDisplayClass *class)
{
	GObjectClass *object_class;

	object_class = G_OBJECT_CLASS (class);
	object_class->dispose = e_meeting_time_selector_display_dispose;
}

static void
e_meeting_time_selector_display_init (EMeetingTimeSelectorDisplay *self)
{
	gtk_widget_add_events (GTK_WIDGET (self),
		GDK_BUTTON_PRESS_MASK |
		GDK_BUTTON_RELEASE_MASK |
		GDK_POINTER_MOTION_MASK |
		GDK_SCROLL_MASK |
		GDK_SMOOTH_SCROLL_MASK |
		GDK_LEAVE_NOTIFY_MASK);

	self->normal_cursor = gdk_cursor_new_from_name (gdk_display_get_default (), "default");
	self->resize_cursor = gdk_cursor_new_from_name (gdk_display_get_default (), "ew-resize");
	self->busy_cursor = gdk_cursor_new_from_name (gdk_display_get_default (), "wait");
	self->last_cursor_set = NULL;

	g_signal_connect (self, "draw",
		G_CALLBACK (display_draw), NULL);
	g_signal_connect (self, "button-press-event",
		G_CALLBACK (display_button_press), NULL);
	g_signal_connect (self, "button-release-event",
		G_CALLBACK (display_button_release), NULL);
	g_signal_connect (self, "motion-notify-event",
		G_CALLBACK (display_motion_notify), NULL);
	g_signal_connect (self, "unmap",
		G_CALLBACK (display_unmap), NULL);
}

GtkWidget *
e_meeting_time_selector_display_new (EMeetingTimeSelector *mts)
{
	EMeetingTimeSelectorDisplay *self;

	g_return_val_if_fail (E_IS_MEETING_TIME_SELECTOR (mts), NULL);

	self = g_object_new (E_TYPE_MEETING_TIME_SELECTOR_DISPLAY, NULL);
	self->mts = mts;

	return GTK_WIDGET (self);
}

void
e_meeting_time_selector_display_set_adjustments (EMeetingTimeSelectorDisplay *self,
						 GtkAdjustment *hadjustment,
						 GtkAdjustment *vadjustment)
{
	g_return_if_fail (E_IS_MEETING_TIME_SELECTOR_DISPLAY (self));

	if (self->hadjustment != hadjustment) {
		if (self->hadjustment) {
			if (self->hadj_value_changed_id)
				g_signal_handler_disconnect (self->hadjustment, self->hadj_value_changed_id);
			self->hadj_value_changed_id = 0;
			g_clear_object (&self->hadjustment);
		}

		if (hadjustment) {
			self->hadjustment = g_object_ref (hadjustment);
			self->hadj_value_changed_id = g_signal_connect_swapped (
				hadjustment, "value-changed",
				G_CALLBACK (gtk_widget_queue_draw), self);
		}
	}

	if (self->vadjustment != vadjustment) {
		if (self->vadjustment) {
			if (self->vadj_value_changed_id)
				g_signal_handler_disconnect (self->vadjustment, self->vadj_value_changed_id);
			self->vadj_value_changed_id = 0;
			g_clear_object (&self->vadjustment);
		}

		if (vadjustment) {
			self->vadjustment = g_object_ref (vadjustment);
			self->vadj_value_changed_id = g_signal_connect_swapped (
				vadjustment, "value-changed",
				G_CALLBACK (gtk_widget_queue_draw), self);
		}
	}

	gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
e_meeting_time_selector_display_set_normal_cursor (EMeetingTimeSelectorDisplay *self)
{
	g_return_if_fail (E_IS_MEETING_TIME_SELECTOR_DISPLAY (self));

	display_set_cursor (self, self->normal_cursor);
}

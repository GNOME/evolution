/*
 * SPDX-FileCopyrightText: (C) 2026 Red Hat (www.redhat.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "evolution-config.h"

#include <glib/gi18n-lib.h>
#include <gtk/gtk.h>
#include <libecal/libecal.h>

#include "e-util/e-util.h"
#include "calendar-config.h"

#include "e-cal-time-column.h"

#define BORDER_SIZE 3
#define HOUR_MINUTE_GAP 4
#define ZONE_GAP 4
#define MIN_TIME_WIDTH 60

/**
 * SECTION: e-cal-time-column
 * @include: calendar/gui/e-cal-time-column.h
 * @short_description: a widget showing the hour/minute gutter for a day grid
 *
 * The #ECalTimeColumn draws the hour and minute labels for a day grid,
 * optionally with a second time zone shown side-by-side and a Marcus
 * Bains "now" line. It does not place any component widgets itself;
 * containers such as #ECalDayColumn consult it for row geometry via
 * e_cal_time_column_time_to_y() and e_cal_time_column_y_to_time(), and
 * relayout whenever #ECalTimeColumn::layout-changed is emitted.
 *
 * Since: 3.64
 **/

struct _ECalTimeColumn {
	GtkWidget parent;

	ICalTimezone *zone;
	ICalTimezone *second_zone; /* not owned, builtin timezone singleton */
	gchar *zone_name;
	gchar *zone_full_name;
	gchar *second_zone_name;
	gchar *second_zone_full_name;

	guint time_division_minutes;
	gboolean use_24hour_format;
	gint64 reference_time;

	gboolean show_marcus_bains_line;
	gchar *marcus_bains_time_bar_color;
	guint marcus_bains_timer_id;

	PangoAttrList *hour_attrs;
	PangoAttrList *minute_attrs;
	const gchar *am, *pm;
	gint max_hour_width;
	gint max_minute_width;
	gint hour_display_width; /* can be larger than max_hour_width, when time_width is clamped to MIN_TIME_WIDTH */
	gint minute_display_width; /* can be larger than max_minute_width, when time_width is clamped to MIN_TIME_WIDTH */
	gint row_height;
	gint n_rows;
	gint time_width; /* width needed for a single zone, including its left border */
};

G_DEFINE_TYPE (ECalTimeColumn, e_cal_time_column, GTK_TYPE_WIDGET)

enum {
	PROP_0,
	PROP_TIME_DIVISION_MINUTES,
	PROP_TIMEZONE,
	PROP_USE_24HOUR_FORMAT,
	PROP_REFERENCE_TIME,
	PROP_SHOW_MARCUS_BAINS_LINE,
	PROP_MARCUS_BAINS_TIME_BAR_COLOR,
	PROP_ZONE_NAME,
	PROP_ZONE_FULL_NAME,
	PROP_SECOND_ZONE_NAME,
	PROP_SECOND_ZONE_FULL_NAME,
	N_PROPS
};

static GParamSpec *properties[N_PROPS] = { NULL, };

enum {
	SIGNAL_LAYOUT_CHANGED,
	N_SIGNALS
};

static guint signals[N_SIGNALS] = { 0, };

static ICalTimezone *
cal_time_column_lookup_zone_by_location (const gchar *location)
{
	if (!location || !*location)
		return NULL;

	if (g_strcmp0 (location, "UTC") == 0)
		return i_cal_timezone_get_utc_timezone ();

	return i_cal_timezone_get_builtin_timezone (location);
}

static void
cal_time_column_compute_zone_names (ICalTimezone *zone,
				    gchar **out_short_name,
				    gchar **out_full_name)
{
	const gchar *location;
	const gchar *slash;

	location = zone ? i_cal_timezone_get_location (zone) : NULL;
	if (location && *location)
		location = _(location);
	if (!location || !*location)
		location = zone ? i_cal_timezone_get_tzid (zone) : NULL;
	if (!location)
		location = "";

	*out_full_name = g_strdup (location);

	slash = strrchr (location, '/');
	if (slash && slash[1])
		*out_short_name = g_strdup (slash + 1);
	else
		*out_short_name = g_strdup (location);
}

static void
cal_time_column_update_zone_name (ECalTimeColumn *self)
{
	gchar *short_name, *full_name;

	cal_time_column_compute_zone_names (self->zone, &short_name, &full_name);

	if (g_strcmp0 (self->zone_name, short_name) != 0) {
		g_free (self->zone_name);
		self->zone_name = short_name;

		g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_ZONE_NAME]);
	} else {
		g_free (short_name);
	}

	if (g_strcmp0 (self->zone_full_name, full_name) != 0) {
		g_free (self->zone_full_name);
		self->zone_full_name = full_name;

		g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_ZONE_FULL_NAME]);
	} else {
		g_free (full_name);
	}
}

static void
cal_time_column_update_second_zone_name (ECalTimeColumn *self)
{
	gchar *short_name, *full_name;

	cal_time_column_compute_zone_names (self->second_zone, &short_name, &full_name);

	if (g_strcmp0 (self->second_zone_name, short_name) != 0) {
		g_free (self->second_zone_name);
		self->second_zone_name = short_name;

		g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_SECOND_ZONE_NAME]);
	} else {
		g_free (short_name);
	}

	if (g_strcmp0 (self->second_zone_full_name, full_name) != 0) {
		g_free (self->second_zone_full_name);
		self->second_zone_full_name = full_name;

		g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_SECOND_ZONE_FULL_NAME]);
	} else {
		g_free (full_name);
	}
}

static gboolean
cal_time_column_recalc_metrics (ECalTimeColumn *self);

static void
cal_time_column_second_zone_changed_cb (GSettings *settings,
					const gchar *key,
					gpointer user_data)
{
	ECalTimeColumn *self = user_data;
	ICalTimezone *second_zone = NULL;
	gchar *location;

	location = calendar_config_get_day_second_zone ();
	second_zone = cal_time_column_lookup_zone_by_location (location);
	g_free (location);

	if (second_zone == self->second_zone)
		return;

	self->second_zone = second_zone;

	cal_time_column_update_second_zone_name (self);
	cal_time_column_recalc_metrics (self);
}

static gint
cal_time_column_get_required_width (ECalTimeColumn *self)
{
	gint width = self->time_width + BORDER_SIZE;

	if (self->second_zone)
		width += ZONE_GAP + self->time_width;

	return width;
}

static gboolean
cal_time_column_recalc_metrics (ECalTimeColumn *self)
{
	GtkWidget *widget = GTK_WIDGET (self);
	PangoLayout *layout;
	gchar buffer[64];
	gint height = 0, width = 0, hour_height = 0;
	gint new_row_height;
	gint natural_time_width;
	gboolean row_height_changed;
	guint ii;

	self->max_hour_width = 0;
	self->max_minute_width = 0;

	layout = gtk_widget_create_pango_layout (widget, NULL);

	/* just some random string with an accent and a part below the base line */
	pango_layout_set_text (layout, "Řjgm", -1);
	pango_layout_get_pixel_size (layout, NULL, &height);

	pango_layout_set_attributes (layout, self->hour_attrs);

	for (ii = 0; ii < 24; ii++) {
		gint hheight = 0;
		width = 0;
		g_warn_if_fail (g_snprintf (buffer, sizeof (buffer), "%u", ii) < sizeof (buffer));
		pango_layout_set_text (layout, buffer, -1);
		pango_layout_get_pixel_size (layout, &width, &hheight);

		self->max_hour_width = MAX (self->max_hour_width, width);
		hour_height = MAX (hour_height, hheight);
	}

	pango_layout_set_attributes (layout, NULL);

	if (self->time_division_minutes > 30 && hour_height > height)
		height = hour_height;

	pango_layout_set_attributes (layout, self->minute_attrs);

	width = 0;
	pango_layout_set_text (layout, self->am, -1);
	pango_layout_get_pixel_size (layout, &width, NULL);
	self->max_minute_width = MAX (self->max_minute_width, width);

	width = 0;
	pango_layout_set_text (layout, self->pm, -1);
	pango_layout_get_pixel_size (layout, &width, NULL);
	self->max_minute_width = MAX (self->max_minute_width, width);

	for (ii = 0; ii < 60; ii += 5) {
		width = 0;
		g_warn_if_fail (g_snprintf (buffer, sizeof (buffer), "%02u", ii) < sizeof (buffer));
		pango_layout_set_text (layout, buffer, -1);
		pango_layout_get_pixel_size (layout, &width, NULL);

		self->max_minute_width = MAX (self->max_minute_width, width);
	}

	g_clear_object (&layout);

	natural_time_width = BORDER_SIZE + self->max_hour_width + HOUR_MINUTE_GAP + self->max_minute_width;
	self->time_width = MAX (MIN_TIME_WIDTH, natural_time_width);

	if (self->time_width > natural_time_width) {
		gint usable_width = self->time_width - BORDER_SIZE - HOUR_MINUTE_GAP;
		gint half_width = usable_width / 2;

		self->hour_display_width = MAX (self->max_hour_width, half_width);
		self->minute_display_width = usable_width - self->hour_display_width;

		if (self->minute_display_width < self->max_minute_width) {
			self->minute_display_width = self->max_minute_width;
			self->hour_display_width = usable_width - self->minute_display_width;
		}
	} else {
		self->hour_display_width = self->max_hour_width;
		self->minute_display_width = self->max_minute_width;
	}

	new_row_height = height < 30 ? 30 : height;
	row_height_changed = new_row_height != self->row_height;

	self->row_height = new_row_height;
	self->n_rows = 24 * 60 / self->time_division_minutes;

	gtk_widget_set_size_request (widget, cal_time_column_get_required_width (self), self->row_height * self->n_rows);
	gtk_widget_queue_draw (widget);

	return row_height_changed;
}

static void
cal_time_column_marcus_bains_reschedule (ECalTimeColumn *self);

static gboolean
cal_time_column_marcus_bains_timeout_cb (gpointer user_data)
{
	ECalTimeColumn *self = user_data;

	self->marcus_bains_timer_id = 0;

	gtk_widget_queue_draw (GTK_WIDGET (self));
	cal_time_column_marcus_bains_reschedule (self);

	return G_SOURCE_REMOVE;
}

static void
cal_time_column_marcus_bains_reschedule (ECalTimeColumn *self)
{
	GDateTime *now;
	guint msec;

	g_clear_handle_id (&self->marcus_bains_timer_id, g_source_remove);

	if (!self->show_marcus_bains_line || !gtk_widget_get_mapped (GTK_WIDGET (self)))
		return;

	now = g_date_time_new_now_local ();
	msec = (guint) (60 - g_date_time_get_second (now)) * 1000;
	g_date_time_unref (now);

	self->marcus_bains_timer_id = e_named_timeout_add (msec, cal_time_column_marcus_bains_timeout_cb, self);
}

gint
e_cal_time_column_time_to_y (ECalTimeColumn *self,
			     guint hour,
			     guint minute)
{
	gdouble day_minute, minute_size;

	g_return_val_if_fail (E_IS_CAL_TIME_COLUMN (self), -1);
	g_return_val_if_fail (hour <= 23, -1);
	g_return_val_if_fail (minute <= 60, -1);

	day_minute = (hour * 60) + minute;
	minute_size = (self->row_height * self->n_rows) / (24.0 * 60.0);

	return (gint) (day_minute * minute_size);
}

gboolean
e_cal_time_column_y_to_time (ECalTimeColumn *self,
			     gint yy,
			     guint *out_hour,
			     guint *out_minute)
{
	guint day_minutes;

	g_return_val_if_fail (E_IS_CAL_TIME_COLUMN (self), FALSE);
	g_return_val_if_fail (out_hour != NULL, FALSE);
	g_return_val_if_fail (out_minute != NULL, FALSE);

	if (yy < 0 || yy > self->row_height * self->n_rows)
		return FALSE;

	day_minutes = (guint) (24.0 * 60.0 * yy / ((gdouble) (self->row_height * self->n_rows)));

	*out_hour = day_minutes / 60;
	*out_minute = day_minutes % 60;

	if (*out_hour == 24) {
		*out_hour = 23;
		*out_minute = 60;
	}

	return TRUE;
}

static gboolean
cal_time_column_rectangle_intersects (const GdkRectangle *clip_rect,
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
cal_time_column_draw_zone (ECalTimeColumn *self,
			   cairo_t *cr,
			   const GdkRectangle *clip_rect,
			   gint x_offset,
			   ICalTimezone *use_zone)
{
	GtkWidget *widget = GTK_WIDGET (self);
	gboolean is_rtl = gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL;
	GdkRGBA fg_rgba, dark_rgba, mb_rgba;
	gchar buffer[64];
	gchar *midnight_day = NULL, *midnight_month = NULL;
	gint diff_minutes = 0;
	gint zone_left, zone_right;
	gint minute_pos;

	zone_left = x_offset;
	zone_right = x_offset + self->time_width;

	e_utils_get_theme_color (widget, "theme_text_color,theme_fg_color", E_UTILS_DEFAULT_THEME_TEXT_COLOR, &fg_rgba);
	e_utils_get_theme_color (widget, "theme_base_color", E_UTILS_DEFAULT_THEME_BASE_COLOR, &dark_rgba);
	e_utils_shade_color (&dark_rgba, &dark_rgba, 0.8);

	if (!self->marcus_bains_time_bar_color || !gdk_rgba_parse (&mb_rgba, self->marcus_bains_time_bar_color)) {
		mb_rgba.red = 0.878;
		mb_rgba.green = 0.106;
		mb_rgba.blue = 0.141;
		mb_rgba.alpha = 1.0;
	}

	if (use_zone) {
		ICalTimezone *cal_zone = self->zone;
		ICalTime *tt;
		gint is_daylight = 0; /* Its value is ignored, but libical-glib 3.0.5 API requires it */
		struct tm mn;

		tt = i_cal_time_new_from_timet_with_zone ((time_t) self->reference_time, 0, cal_zone);
		diff_minutes = (i_cal_timezone_get_utc_offset (use_zone, tt, &is_daylight) -
			i_cal_timezone_get_utc_offset (cal_zone, tt, &is_daylight)) / 60;
		g_clear_object (&tt);

		tt = i_cal_time_new_from_timet_with_zone ((time_t) self->reference_time, 0, cal_zone);
		i_cal_time_set_is_date (tt, FALSE);
		i_cal_time_set_timezone (tt, cal_zone);
		i_cal_time_convert_to_zone_inplace (tt, use_zone);

		if (diff_minutes != 0)
			i_cal_time_adjust (tt, 1, 0, 0, 0);

		mn = e_cal_util_icaltime_to_tm (tt);
		g_clear_object (&tt);

		e_utf8_strftime (buffer, sizeof (buffer), "%d", &mn);
		midnight_day = g_strdup (buffer);
		e_utf8_strftime (buffer, sizeof (buffer), "%b", &mn);
		midnight_month = g_strdup (buffer);
	}

	if (self->show_marcus_bains_line) {
		ICalTime *time_now;
		gint marcus_bains_y;

		time_now = i_cal_time_new_current_with_zone (self->zone);
		marcus_bains_y = e_cal_time_column_time_to_y (self,
			i_cal_time_get_hour (time_now), i_cal_time_get_minute (time_now));
		g_clear_object (&time_now);

		if (cal_time_column_rectangle_intersects (clip_rect, zone_left, marcus_bains_y - 1, self->time_width, 3)) {
			cairo_save (cr);
			gdk_cairo_set_source_rgba (cr, &mb_rgba);
			cairo_set_line_width (cr, 1.5);
			cairo_move_to (cr, zone_left, marcus_bains_y + 0.5);
			cairo_line_to (cr, zone_right, marcus_bains_y + 0.5);
			cairo_stroke (cr);
			cairo_restore (cr);
		}
	}

	for (minute_pos = 0; minute_pos < 24 * 60; minute_pos += self->time_division_minutes) {
		gint hour = minute_pos / 60;
		gint minute = minute_pos % 60;
		gint yy = e_cal_time_column_time_to_y (self, hour, minute);
		gint disp_total, disp_hour, disp_minute;
		gboolean show_midnight_date;
		gint xx;

		if (!cal_time_column_rectangle_intersects (clip_rect, zone_left, yy, self->time_width, self->row_height * 3 / 2))
			continue;

		disp_total = ((hour * 60 + minute + diff_minutes) % (24 * 60) + 24 * 60) % (24 * 60);
		disp_hour = disp_total / 60;
		disp_minute = disp_total % 60;

		show_midnight_date = use_zone != NULL && disp_hour == 0 &&
			(disp_minute == 0 || self->time_division_minutes >= 60) &&
			midnight_day && midnight_month;

		cairo_save (cr);
		gdk_cairo_set_source_rgba (cr, &dark_rgba);
		cairo_set_line_width (cr, 0.7);
		if (minute == 0)
			xx = zone_left;
		else
			xx = zone_left + BORDER_SIZE + self->hour_display_width + HOUR_MINUTE_GAP;
		cairo_move_to (cr, xx, yy + 0.5);
		cairo_line_to (cr, zone_right, yy + 0.5);
		cairo_stroke (cr);
		cairo_restore (cr);

		if (minute == 0) {
			PangoLayout *layout;
			gint text_width = 0;
			gint display_hour = self->use_24hour_format ? disp_hour :
				(disp_hour > 12 ? disp_hour - 12 : disp_hour == 0 ? 12 : disp_hour);

			if (show_midnight_date)
				g_snprintf (buffer, sizeof (buffer), "%s", midnight_day);
			else
				g_snprintf (buffer, sizeof (buffer), "%d", display_hour);

			cairo_save (cr);
			gdk_cairo_set_source_rgba (cr, show_midnight_date ? &mb_rgba : &fg_rgba);
			layout = gtk_widget_create_pango_layout (widget, NULL);
			pango_layout_set_attributes (layout, self->hour_attrs);
			pango_layout_set_text (layout, buffer, -1);
			pango_layout_get_pixel_size (layout, &text_width, NULL);
			if (is_rtl)
				cairo_translate (cr, zone_right - BORDER_SIZE - self->hour_display_width, BORDER_SIZE + yy);
			else
				cairo_translate (cr, zone_left + BORDER_SIZE + self->hour_display_width - text_width, BORDER_SIZE + yy);
			pango_cairo_update_layout (cr, layout);
			pango_cairo_show_layout (cr, layout);
			g_clear_object (&layout);
			cairo_restore (cr);

			cairo_save (cr);
			gdk_cairo_set_source_rgba (cr, show_midnight_date ? &mb_rgba : &fg_rgba);
			layout = gtk_widget_create_pango_layout (widget, NULL);
			pango_layout_set_attributes (layout, self->minute_attrs);
			if (show_midnight_date)
				g_snprintf (buffer, sizeof (buffer), "%s", midnight_month);
			else
				g_snprintf (buffer, sizeof (buffer), "%s", self->use_24hour_format ? "00" : (disp_hour < 12 ? self->am : self->pm));
			pango_layout_set_text (layout, buffer, -1);
			pango_layout_get_pixel_size (layout, &text_width, NULL);
			if (is_rtl)
				cairo_translate (cr, zone_right - BORDER_SIZE - self->hour_display_width - HOUR_MINUTE_GAP - text_width, BORDER_SIZE + yy);
			else
				cairo_translate (cr, zone_left + BORDER_SIZE + self->hour_display_width + HOUR_MINUTE_GAP, BORDER_SIZE + yy);
			pango_cairo_update_layout (cr, layout);
			pango_cairo_show_layout (cr, layout);
			g_clear_object (&layout);
			cairo_restore (cr);
		} else if (self->time_division_minutes < 30) {
			PangoLayout *layout;
			gint text_width = 0;

			g_snprintf (buffer, sizeof (buffer), "%02d", disp_minute);

			cairo_save (cr);
			gdk_cairo_set_source_rgba (cr, &fg_rgba);
			layout = gtk_widget_create_pango_layout (widget, NULL);
			pango_layout_set_attributes (layout, self->minute_attrs);
			pango_layout_set_text (layout, buffer, -1);
			pango_layout_get_pixel_size (layout, &text_width, NULL);
			if (is_rtl)
				cairo_translate (cr, zone_right - BORDER_SIZE - self->hour_display_width - HOUR_MINUTE_GAP - text_width, BORDER_SIZE + yy);
			else
				cairo_translate (cr, zone_left + BORDER_SIZE + self->hour_display_width + HOUR_MINUTE_GAP, BORDER_SIZE + yy);
			pango_cairo_update_layout (cr, layout);
			pango_cairo_show_layout (cr, layout);
			g_clear_object (&layout);
			cairo_restore (cr);
		}
	}

	g_free (midnight_day);
	g_free (midnight_month);
}

static gboolean
e_cal_time_column_draw (GtkWidget *widget,
			cairo_t *cr)
{
	ECalTimeColumn *self = E_CAL_TIME_COLUMN (widget);
	GdkRectangle clip_rect;
	GdkRGBA base_rgba;
	gint width, height;

	if (!gdk_cairo_get_clip_rectangle (cr, &clip_rect))
		return GDK_EVENT_PROPAGATE;

	width = gtk_widget_get_allocated_width (widget);
	height = gtk_widget_get_allocated_height (widget);

	e_utils_get_theme_color (widget, "theme_base_color", E_UTILS_DEFAULT_THEME_BASE_COLOR, &base_rgba);
	cairo_save (cr);
	gdk_cairo_set_source_rgba (cr, &base_rgba);
	cairo_rectangle (cr, 0, 0, width, height);
	cairo_fill (cr);
	cairo_restore (cr);

	if (self->time_division_minutes > 0) {
		cal_time_column_draw_zone (self, cr, &clip_rect, 0, NULL);

		if (self->second_zone)
			cal_time_column_draw_zone (self, cr, &clip_rect, self->time_width + ZONE_GAP, self->second_zone);
	}

	return GDK_EVENT_STOP;
}

static void
e_cal_time_column_get_preferred_width (GtkWidget *widget,
				       gint *out_minimum,
				       gint *out_natural)
{
	ECalTimeColumn *self = E_CAL_TIME_COLUMN (widget);
	gint width = cal_time_column_get_required_width (self);

	if (out_minimum)
		*out_minimum = width;
	if (out_natural)
		*out_natural = width;
}

static void
e_cal_time_column_get_preferred_height (GtkWidget *widget,
					gint *out_minimum,
					gint *out_natural)
{
	ECalTimeColumn *self = E_CAL_TIME_COLUMN (widget);
	gint height = self->row_height * self->n_rows;

	if (out_minimum)
		*out_minimum = height;
	if (out_natural)
		*out_natural = height;
}

static void
e_cal_time_column_realize (GtkWidget *widget)
{
	GtkAllocation allocation;
	GdkWindowAttr attr;
	GdkWindow *window;
	gint attr_mask;

	gtk_widget_set_realized (widget, TRUE);

	gtk_widget_get_allocation (widget, &allocation);

	attr.window_type = GDK_WINDOW_CHILD;
	attr.x = allocation.x;
	attr.y = allocation.y;
	attr.width = allocation.width;
	attr.height = allocation.height;
	attr.wclass = GDK_INPUT_OUTPUT;
	attr.visual = gtk_widget_get_visual (widget);
	attr.event_mask = gtk_widget_get_events (widget) |
		GDK_EXPOSURE_MASK | GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK;

	attr_mask = GDK_WA_X | GDK_WA_Y | GDK_WA_VISUAL;

	window = gdk_window_new (gtk_widget_get_parent_window (widget), &attr, attr_mask);
	gtk_widget_set_window (widget, window);
	gdk_window_set_user_data (window, widget);
}

static void
e_cal_time_column_size_allocate (GtkWidget *widget,
				 GtkAllocation *allocation)
{
	gtk_widget_set_allocation (widget, allocation);

	if (gtk_widget_get_realized (widget)) {
		gdk_window_move_resize (gtk_widget_get_window (widget),
			allocation->x, allocation->y, allocation->width, allocation->height);

		gtk_widget_queue_draw (widget);
	}
}

static void
e_cal_time_column_style_updated (GtkWidget *widget)
{
	ECalTimeColumn *self = E_CAL_TIME_COLUMN (widget);
	gboolean row_height_changed;

	GTK_WIDGET_CLASS (e_cal_time_column_parent_class)->style_updated (widget);

	row_height_changed = cal_time_column_recalc_metrics (self);

	if (row_height_changed)
		g_signal_emit (self, signals[SIGNAL_LAYOUT_CHANGED], 0);
}

static void
e_cal_time_column_map (GtkWidget *widget)
{
	GTK_WIDGET_CLASS (e_cal_time_column_parent_class)->map (widget);

	cal_time_column_marcus_bains_reschedule (E_CAL_TIME_COLUMN (widget));
}

static void
e_cal_time_column_unmap (GtkWidget *widget)
{
	ECalTimeColumn *self = E_CAL_TIME_COLUMN (widget);

	g_clear_handle_id (&self->marcus_bains_timer_id, g_source_remove);

	GTK_WIDGET_CLASS (e_cal_time_column_parent_class)->unmap (widget);
}

static void
cal_time_column_on_set_divisions (GtkWidget *item,
				  ECalTimeColumn *self)
{
	guint divisions;

	if (!gtk_check_menu_item_get_active (GTK_CHECK_MENU_ITEM (item)))
		return;

	divisions = GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (item), "divisions"));

	e_cal_time_column_set_time_division_minutes (self, divisions);
}

static void
cal_time_column_on_select_zone (GtkWidget *item,
				ECalTimeColumn *self)
{
	calendar_config_select_day_second_zone (gtk_widget_get_toplevel (item));
}

static void
cal_time_column_on_set_zone (GtkWidget *item,
			     ECalTimeColumn *self)
{
	if (!gtk_check_menu_item_get_active (GTK_CHECK_MENU_ITEM (item)))
		return;

	calendar_config_set_day_second_zone (g_object_get_data (G_OBJECT (item), "timezone"));
}

void
e_cal_time_column_show_popup_menu (ECalTimeColumn *self,
				   GdkEvent *event)
{
	static gint divisions[] = { 60, 30, 15, 10, 5 };
	GtkWidget *menu, *item, *submenu;
	gchar buffer[256];
	GSList *group = NULL, *recent_zones, *link;
	guint ii;
	ICalTimezone *zone;

	g_return_if_fail (E_IS_CAL_TIME_COLUMN (self));

	menu = gtk_menu_new ();

	g_signal_connect (menu, "selection-done", G_CALLBACK (gtk_widget_destroy), NULL);

	for (ii = 0; ii < G_N_ELEMENTS (divisions); ii++) {
		g_snprintf (buffer, sizeof (buffer),
			/* Translators: %02i is the number of minutes;
			 * this is a context menu entry to change the
			 * length of the time division in the calendar
			 * day view, e.g. a day is displayed in
			 * 24 "60 minute divisions" or
			 * 48 "30 minute divisions". */
			_("%02i minute divisions"), divisions[ii]);
		item = gtk_radio_menu_item_new_with_label (group, buffer);
		group = gtk_radio_menu_item_get_group (GTK_RADIO_MENU_ITEM (item));
		gtk_widget_show (item);
		gtk_menu_shell_append (GTK_MENU_SHELL (menu), item);

		if (self->time_division_minutes == (guint) divisions[ii])
			gtk_check_menu_item_set_active (GTK_CHECK_MENU_ITEM (item), TRUE);

		g_object_set_data (G_OBJECT (item), "divisions", GUINT_TO_POINTER (divisions[ii]));

		g_signal_connect (item, "toggled", G_CALLBACK (cal_time_column_on_set_divisions), self);
	}

	item = gtk_separator_menu_item_new ();
	gtk_widget_show (item);
	gtk_menu_shell_append (GTK_MENU_SHELL (menu), item);

	submenu = gtk_menu_new ();
	item = gtk_menu_item_new_with_label (_("Show the second time zone"));
	gtk_widget_show (item);
	gtk_menu_shell_append (GTK_MENU_SHELL (menu), item);
	gtk_menu_item_set_submenu (GTK_MENU_ITEM (item), submenu);

	zone = self->zone;
	if (zone)
		item = gtk_menu_item_new_with_label (i_cal_timezone_get_display_name (zone));
	else
		item = gtk_menu_item_new_with_label ("---");
	gtk_widget_set_sensitive (item, FALSE);
	gtk_menu_shell_append (GTK_MENU_SHELL (submenu), item);

	item = gtk_separator_menu_item_new ();
	gtk_menu_shell_append (GTK_MENU_SHELL (submenu), item);

	group = NULL;
	item = gtk_radio_menu_item_new_with_label (group, C_("cal-second-zone", "None"));
	group = gtk_radio_menu_item_get_group (GTK_RADIO_MENU_ITEM (item));
	if (!self->second_zone)
		gtk_check_menu_item_set_active (GTK_CHECK_MENU_ITEM (item), TRUE);
	gtk_menu_shell_append (GTK_MENU_SHELL (submenu), item);
	g_signal_connect (item, "toggled", G_CALLBACK (cal_time_column_on_set_zone), self);

	recent_zones = calendar_config_get_day_second_zones ();
	for (link = recent_zones; link != NULL; link = link->next) {
		zone = cal_time_column_lookup_zone_by_location (link->data);
		if (!zone)
			continue;

		item = gtk_radio_menu_item_new_with_label (group, i_cal_timezone_get_display_name (zone));
		group = gtk_radio_menu_item_get_group (GTK_RADIO_MENU_ITEM (item));
		/* both come from builtin, thus no problem to compare pointers */
		if (zone == self->second_zone)
			gtk_check_menu_item_set_active (GTK_CHECK_MENU_ITEM (item), TRUE);
		gtk_menu_shell_append (GTK_MENU_SHELL (submenu), item);
		g_object_set_data_full (G_OBJECT (item), "timezone", g_strdup (link->data), g_free);
		g_signal_connect (item, "toggled", G_CALLBACK (cal_time_column_on_set_zone), self);
	}
	calendar_config_free_day_second_zones (recent_zones);

	item = gtk_separator_menu_item_new ();
	gtk_menu_shell_append (GTK_MENU_SHELL (submenu), item);

	item = gtk_menu_item_new_with_label (_("Select…"));
	g_signal_connect (item, "activate", G_CALLBACK (cal_time_column_on_select_zone), self);
	gtk_menu_shell_append (GTK_MENU_SHELL (submenu), item);

	gtk_widget_show_all (submenu);

	gtk_menu_attach_to_widget (GTK_MENU (menu), GTK_WIDGET (self), NULL);
	gtk_menu_popup_at_pointer (GTK_MENU (menu), event);
}

static gboolean
e_cal_time_column_button_press_event (GtkWidget *widget,
				      GdkEventButton *event)
{
	ECalTimeColumn *self = E_CAL_TIME_COLUMN (widget);

	if (event->button == GDK_BUTTON_SECONDARY) {
		e_cal_time_column_show_popup_menu (self, (GdkEvent *) event);
		return GDK_EVENT_STOP;
	}

	return GDK_EVENT_PROPAGATE;
}

static void
e_cal_time_column_set_property (GObject *object,
				guint prop_id,
				const GValue *value,
				GParamSpec *pspec)
{
	ECalTimeColumn *self = E_CAL_TIME_COLUMN (object);

	switch (prop_id) {
	case PROP_TIME_DIVISION_MINUTES:
		e_cal_time_column_set_time_division_minutes (self, g_value_get_uint (value));
		break;
	case PROP_TIMEZONE:
		e_cal_time_column_set_timezone (self, g_value_get_object (value));
		break;
	case PROP_USE_24HOUR_FORMAT:
		e_cal_time_column_set_use_24hour_format (self, g_value_get_boolean (value));
		break;
	case PROP_REFERENCE_TIME:
		e_cal_time_column_set_reference_time (self, g_value_get_int64 (value));
		break;
	case PROP_SHOW_MARCUS_BAINS_LINE:
		e_cal_time_column_set_show_marcus_bains_line (self, g_value_get_boolean (value));
		break;
	case PROP_MARCUS_BAINS_TIME_BAR_COLOR:
		e_cal_time_column_set_marcus_bains_time_bar_color (self, g_value_get_string (value));
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
		break;
	}
}

static void
e_cal_time_column_get_property (GObject *object,
				guint prop_id,
				GValue *value,
				GParamSpec *pspec)
{
	ECalTimeColumn *self = E_CAL_TIME_COLUMN (object);

	switch (prop_id) {
	case PROP_TIME_DIVISION_MINUTES:
		g_value_set_uint (value, e_cal_time_column_get_time_division_minutes (self));
		break;
	case PROP_TIMEZONE:
		g_value_set_object (value, e_cal_time_column_get_timezone (self));
		break;
	case PROP_USE_24HOUR_FORMAT:
		g_value_set_boolean (value, e_cal_time_column_get_use_24hour_format (self));
		break;
	case PROP_REFERENCE_TIME:
		g_value_set_int64 (value, e_cal_time_column_get_reference_time (self));
		break;
	case PROP_SHOW_MARCUS_BAINS_LINE:
		g_value_set_boolean (value, e_cal_time_column_get_show_marcus_bains_line (self));
		break;
	case PROP_MARCUS_BAINS_TIME_BAR_COLOR:
		g_value_set_string (value, e_cal_time_column_get_marcus_bains_time_bar_color (self));
		break;
	case PROP_ZONE_NAME:
		g_value_set_string (value, e_cal_time_column_get_zone_name (self));
		break;
	case PROP_ZONE_FULL_NAME:
		g_value_set_string (value, e_cal_time_column_get_zone_full_name (self));
		break;
	case PROP_SECOND_ZONE_NAME:
		g_value_set_string (value, e_cal_time_column_get_second_zone_name (self));
		break;
	case PROP_SECOND_ZONE_FULL_NAME:
		g_value_set_string (value, e_cal_time_column_get_second_zone_full_name (self));
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
		break;
	}
}

static void
e_cal_time_column_dispose (GObject *object)
{
	ECalTimeColumn *self = E_CAL_TIME_COLUMN (object);

	g_clear_handle_id (&self->marcus_bains_timer_id, g_source_remove);

	G_OBJECT_CLASS (e_cal_time_column_parent_class)->dispose (object);
}

static void
e_cal_time_column_finalize (GObject *object)
{
	ECalTimeColumn *self = E_CAL_TIME_COLUMN (object);

	calendar_config_remove_notification (
		(CalendarConfigChangedFunc) cal_time_column_second_zone_changed_cb, self);

	g_clear_pointer (&self->hour_attrs, pango_attr_list_unref);
	g_clear_pointer (&self->minute_attrs, pango_attr_list_unref);
	g_clear_object (&self->zone);
	g_free (self->zone_name);
	g_free (self->zone_full_name);
	g_free (self->second_zone_name);
	g_free (self->second_zone_full_name);
	g_free (self->marcus_bains_time_bar_color);

	G_OBJECT_CLASS (e_cal_time_column_parent_class)->finalize (object);
}

static void
e_cal_time_column_class_init (ECalTimeColumnClass *klass)
{
	GObjectClass *object_class;
	GtkWidgetClass *widget_class;

	object_class = G_OBJECT_CLASS (klass);
	object_class->set_property = e_cal_time_column_set_property;
	object_class->get_property = e_cal_time_column_get_property;
	object_class->dispose = e_cal_time_column_dispose;
	object_class->finalize = e_cal_time_column_finalize;

	widget_class = GTK_WIDGET_CLASS (klass);
	widget_class->realize = e_cal_time_column_realize;
	widget_class->size_allocate = e_cal_time_column_size_allocate;
	widget_class->get_preferred_width = e_cal_time_column_get_preferred_width;
	widget_class->get_preferred_height = e_cal_time_column_get_preferred_height;
	widget_class->draw = e_cal_time_column_draw;
	widget_class->style_updated = e_cal_time_column_style_updated;
	widget_class->map = e_cal_time_column_map;
	widget_class->unmap = e_cal_time_column_unmap;
	widget_class->button_press_event = e_cal_time_column_button_press_event;

	/**
	 * ECalTimeColumn:time-division-minutes:
	 *
	 * The time division of the grid, in minutes. It can be between 5 and 60 minutes inclusive.
	 *
	 * Since: 3.64
	 **/
	properties[PROP_TIME_DIVISION_MINUTES] = g_param_spec_uint ("time-division-minutes", NULL, NULL,
		5, 60, 30,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	/**
	 * ECalTimeColumn:timezone:
	 *
	 * The primary timezone to be used for the time calculations and labels.
	 *
	 * Since: 3.64
	 **/
	properties[PROP_TIMEZONE] = g_param_spec_object ("timezone", NULL, NULL,
		I_CAL_TYPE_TIMEZONE,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	/**
	 * ECalTimeColumn:use-24hour-format:
	 *
	 * Whether to use 24-hour format in the time column.
	 *
	 * Since: 3.64
	 **/
	properties[PROP_USE_24HOUR_FORMAT] = g_param_spec_boolean ("use-24hour-format", NULL, NULL,
		FALSE,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	/**
	 * ECalTimeColumn:reference-time:
	 *
	 * The instant, typically local midnight of the visible day, used to
	 * resolve the second time zone's UTC offset/DST delta and the
	 * midnight-date label. Containers should update this whenever their
	 * visible range changes.
	 *
	 * Since: 3.64
	 **/
	properties[PROP_REFERENCE_TIME] = g_param_spec_int64 ("reference-time", NULL, NULL,
		G_MININT64, G_MAXINT64, 0,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	/**
	 * ECalTimeColumn:show-marcus-bains-line:
	 *
	 * Whether to show the Marcus Bains "now" line.
	 *
	 * Since: 3.64
	 **/
	properties[PROP_SHOW_MARCUS_BAINS_LINE] = g_param_spec_boolean ("show-marcus-bains-line", NULL, NULL,
		FALSE,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	/**
	 * ECalTimeColumn:marcus-bains-time-bar-color:
	 *
	 * An optional CSS color to use for the Marcus Bains "now" line. When
	 * %NULL or invalid, a default color is used.
	 *
	 * Since: 3.64
	 **/
	properties[PROP_MARCUS_BAINS_TIME_BAR_COLOR] = g_param_spec_string ("marcus-bains-time-bar-color", NULL, NULL,
		NULL,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	/**
	 * ECalTimeColumn:zone-name:
	 *
	 * The short display name of the primary timezone, e.g. "Prague"
	 * for "Europe/Prague".
	 *
	 * Since: 3.64
	 **/
	properties[PROP_ZONE_NAME] = g_param_spec_string ("zone-name", NULL, NULL,
		NULL,
		G_PARAM_READABLE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	/**
	 * ECalTimeColumn:zone-full-name:
	 *
	 * The full, localized display name of the primary timezone,
	 * e.g. "Europe/Prague". Suitable for use as a tooltip for a
	 * label bound to #ECalTimeColumn:zone-name.
	 *
	 * Since: 3.64
	 **/
	properties[PROP_ZONE_FULL_NAME] = g_param_spec_string ("zone-full-name", NULL, NULL,
		NULL,
		G_PARAM_READABLE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	/**
	 * ECalTimeColumn:second-zone-name:
	 *
	 * The short display name of the second timezone, or %NULL when none is set.
	 *
	 * Since: 3.64
	 **/
	properties[PROP_SECOND_ZONE_NAME] = g_param_spec_string ("second-zone-name", NULL, NULL,
		NULL,
		G_PARAM_READABLE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	/**
	 * ECalTimeColumn:second-zone-full-name:
	 *
	 * The full, localized display name of the second timezone, or %NULL
	 * when none is set. Suitable for use as a tooltip for a label bound
	 * to #ECalTimeColumn:second-zone-name.
	 *
	 * Since: 3.64
	 **/
	properties[PROP_SECOND_ZONE_FULL_NAME] = g_param_spec_string ("second-zone-full-name", NULL, NULL,
		NULL,
		G_PARAM_READABLE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	g_object_class_install_properties (object_class, N_PROPS, properties);

	/**
	 * ECalTimeColumn::layout-changed:
	 * @self: an #ECalTimeColumn
	 *
	 * Emitted whenever the time division or the row height, as derived
	 * from the widget's style, changes. Containers placing components
	 * relative to the @self should relayout them in response.
	 *
	 * Since: 3.64
	 **/
	signals[SIGNAL_LAYOUT_CHANGED] = g_signal_new ("layout-changed",
		G_TYPE_FROM_CLASS (klass),
		G_SIGNAL_RUN_LAST,
		0, NULL, NULL, NULL,
		G_TYPE_NONE, 0);

	gtk_widget_class_set_css_name (widget_class, "ECalTimeColumn");
}

static void
e_cal_time_column_init (ECalTimeColumn *self)
{
	gchar *location;

	gtk_widget_set_has_window (GTK_WIDGET (self), TRUE);
	gtk_widget_add_events (GTK_WIDGET (self), GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK);

	self->time_division_minutes = 30;
	self->row_height = 0;
	self->hour_attrs = pango_attr_list_new ();
	pango_attr_list_insert_before (self->hour_attrs, pango_attr_font_features_new ("tnum=1"));
	pango_attr_list_insert_before (self->hour_attrs, pango_attr_scale_new (1.2));
	self->minute_attrs = pango_attr_list_new ();
	pango_attr_list_insert_before (self->minute_attrs, pango_attr_font_features_new ("tnum=1"));
	pango_attr_list_insert_before (self->minute_attrs, pango_attr_scale_new (0.8));

	self->am = _("am");
	self->pm = _("pm");

	location = calendar_config_get_day_second_zone ();
	self->second_zone = cal_time_column_lookup_zone_by_location (location);
	g_free (location);
	cal_time_column_update_second_zone_name (self);

	calendar_config_add_notification_day_second_zone (
		(CalendarConfigChangedFunc) cal_time_column_second_zone_changed_cb, self);

	e_cal_time_column_set_timezone (self, NULL);
}

ECalTimeColumn *
e_cal_time_column_new (void)
{
	return g_object_new (E_TYPE_CAL_TIME_COLUMN, NULL);
}

void
e_cal_time_column_set_time_division_minutes (ECalTimeColumn *self,
					     guint minutes)
{
	g_return_if_fail (E_IS_CAL_TIME_COLUMN (self));
	g_return_if_fail (minutes >= 5 && minutes <= 60);

	if (self->time_division_minutes == minutes)
		return;

	self->time_division_minutes = minutes;

	cal_time_column_recalc_metrics (self);

	g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_TIME_DIVISION_MINUTES]);

	g_signal_emit (self, signals[SIGNAL_LAYOUT_CHANGED], 0);
}

guint
e_cal_time_column_get_time_division_minutes (ECalTimeColumn *self)
{
	g_return_val_if_fail (E_IS_CAL_TIME_COLUMN (self), 0);

	return self->time_division_minutes;
}

void
e_cal_time_column_set_timezone (ECalTimeColumn *self,
				ICalTimezone *zone)
{
	g_return_if_fail (E_IS_CAL_TIME_COLUMN (self));
	if (zone)
		g_return_if_fail (I_CAL_IS_TIMEZONE (zone));

	if (!zone) {
		zone = calendar_config_get_icaltimezone ();
		if (!zone)
			zone = i_cal_timezone_get_utc_timezone ();
	}

	if (g_set_object (&self->zone, zone)) {
		cal_time_column_update_zone_name (self);

		g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_TIMEZONE]);

		gtk_widget_queue_draw (GTK_WIDGET (self));
	}
}

ICalTimezone *
e_cal_time_column_get_timezone (ECalTimeColumn *self)
{
	g_return_val_if_fail (E_IS_CAL_TIME_COLUMN (self), NULL);

	return self->zone;
}

void
e_cal_time_column_set_use_24hour_format (ECalTimeColumn *self,
					 gboolean value)
{
	g_return_if_fail (E_IS_CAL_TIME_COLUMN (self));

	value = !!value;

	if ((!self->use_24hour_format) == (!value))
		return;

	self->use_24hour_format = value;

	g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_USE_24HOUR_FORMAT]);

	gtk_widget_queue_draw (GTK_WIDGET (self));
}

gboolean
e_cal_time_column_get_use_24hour_format (ECalTimeColumn *self)
{
	g_return_val_if_fail (E_IS_CAL_TIME_COLUMN (self), FALSE);

	return self->use_24hour_format;
}

void
e_cal_time_column_set_reference_time (ECalTimeColumn *self,
				      gint64 reference_time)
{
	g_return_if_fail (E_IS_CAL_TIME_COLUMN (self));

	if (self->reference_time == reference_time)
		return;

	self->reference_time = reference_time;

	g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_REFERENCE_TIME]);

	if (self->second_zone)
		gtk_widget_queue_draw (GTK_WIDGET (self));
}

gint64
e_cal_time_column_get_reference_time (ECalTimeColumn *self)
{
	g_return_val_if_fail (E_IS_CAL_TIME_COLUMN (self), 0);

	return self->reference_time;
}

void
e_cal_time_column_set_show_marcus_bains_line (ECalTimeColumn *self,
					      gboolean show_line)
{
	g_return_if_fail (E_IS_CAL_TIME_COLUMN (self));

	show_line = !!show_line;

	if ((!self->show_marcus_bains_line) == (!show_line))
		return;

	self->show_marcus_bains_line = show_line;

	g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_SHOW_MARCUS_BAINS_LINE]);

	cal_time_column_marcus_bains_reschedule (self);
	gtk_widget_queue_draw (GTK_WIDGET (self));
}

gboolean
e_cal_time_column_get_show_marcus_bains_line (ECalTimeColumn *self)
{
	g_return_val_if_fail (E_IS_CAL_TIME_COLUMN (self), FALSE);

	return self->show_marcus_bains_line;
}

void
e_cal_time_column_set_marcus_bains_time_bar_color (ECalTimeColumn *self,
						   const gchar *color)
{
	g_return_if_fail (E_IS_CAL_TIME_COLUMN (self));

	if (g_strcmp0 (self->marcus_bains_time_bar_color, color) == 0)
		return;

	g_free (self->marcus_bains_time_bar_color);
	self->marcus_bains_time_bar_color = g_strdup (color);

	g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_MARCUS_BAINS_TIME_BAR_COLOR]);

	if (self->show_marcus_bains_line)
		gtk_widget_queue_draw (GTK_WIDGET (self));
}

const gchar *
e_cal_time_column_get_marcus_bains_time_bar_color (ECalTimeColumn *self)
{
	g_return_val_if_fail (E_IS_CAL_TIME_COLUMN (self), NULL);

	return self->marcus_bains_time_bar_color;
}

const gchar *
e_cal_time_column_get_zone_name (ECalTimeColumn *self)
{
	g_return_val_if_fail (E_IS_CAL_TIME_COLUMN (self), NULL);

	return self->zone_name;
}

const gchar *
e_cal_time_column_get_zone_full_name (ECalTimeColumn *self)
{
	g_return_val_if_fail (E_IS_CAL_TIME_COLUMN (self), NULL);

	return self->zone_full_name;
}

const gchar *
e_cal_time_column_get_second_zone_name (ECalTimeColumn *self)
{
	g_return_val_if_fail (E_IS_CAL_TIME_COLUMN (self), NULL);

	return self->second_zone_name;
}

const gchar *
e_cal_time_column_get_second_zone_full_name (ECalTimeColumn *self)
{
	g_return_val_if_fail (E_IS_CAL_TIME_COLUMN (self), NULL);

	return self->second_zone_full_name;
}

gint
e_cal_time_column_get_row_height (ECalTimeColumn *self)
{
	g_return_val_if_fail (E_IS_CAL_TIME_COLUMN (self), 0);

	return self->row_height;
}

gint
e_cal_time_column_get_n_rows (ECalTimeColumn *self)
{
	g_return_val_if_fail (E_IS_CAL_TIME_COLUMN (self), 0);

	return self->n_rows;
}

/**
 * e_cal_time_column_get_time_width:
 * @self: an #ECalTimeColumn
 *
 * Gets the width, in pixels, needed to show the time of a single
 * time zone, including its left border. It is the width a zone name
 * label above the @self should be limited to, with ellipsizing, to
 * keep it aligned with the respective time zone column drawn by the @self.
 *
 * Returns: the width needed for a single time zone column, in pixels
 *
 * Since: 3.64
 **/
gint
e_cal_time_column_get_time_width (ECalTimeColumn *self)
{
	g_return_val_if_fail (E_IS_CAL_TIME_COLUMN (self), 0);

	return self->time_width;
}

/*
 * SPDX-FileCopyrightText: (C) 2025 Red Hat (www.redhat.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "evolution-config.h"

#include <glib/gi18n-lib.h>
#include <gtk/gtk.h>
#include <libedataserver/libedataserver.h>
#include <libecal/libecal.h>

#include "e-util/e-util.h"
#include "e-calendar-view.h"
#include "comp-util.h"
#include "e-day-view.h"
#include "e-week-view-day-cell.h"
#include "itip-utils.h"

#include "e-cal-component-widget.h"

#define SELECTION_SHADOW_SIZE E_CAL_COMPONENT_WIDGET_SELECTION_SHADOW_SIZE

#define ICON_SIZE 16
#define ICON_SPACING 1

typedef enum {
	E_TIME_TEXT_SELECTED_NONE,
	E_TIME_TEXT_SELECTED_START,
	E_TIME_TEXT_SELECTED_FULL
} ETimeTextSelected;

/**
 * SECTION: e-cal-component-widget
 * @include: calendar/gui/e-cal-component-widget.h
 * @short_description: a widget representing an ECalComponent
 *
 * The #ECalComponentWidget represents an #ECalComponent in the user
 * interface.
 *
 * The object is not thread-safe, it's meant to be used only from
 * the main/GUI thread.
 *
 * Since: 3.58
 **/

struct _ECalComponentWidget {
	GtkBox parent;

	ECalClient *client;
	ECalComponent *component;
	ESourceRegistry *registry;

	GtkCssProvider *css_provider;
	GtkWidget *saving_spinner;
	GtkWidget *icons_box;
	GPtrArray *icons; /* GtkWidget *, not owned */
	GtkWidget *text_label;
	GtkWidget *edit_entry;
	GtkWidget *edit_container;
	PangoFontDescription *font_desc;
	gchar *time_text;
	gchar *time_text_start;
	gchar *time_override;
	gint time_text_full_width;
	gint time_text_start_width;
	gint time_text_selected;
	gint row_height;
	gint chrome_height;
	gboolean with_transparency;
	gboolean selected;
	gboolean editable;
	gboolean saving;
	gboolean closing_editor;
	guint focus_out_id;
	gboolean keep_cursor_visible;
	gboolean time_visible;
	gboolean show_end_time;
	gboolean show_icons;
	gint icon_size;
	gint max_lines;
	gint available_height;
	gint lines;
	gint clamped_lines;
};

G_DEFINE_TYPE (ECalComponentWidget, e_cal_component_widget, GTK_TYPE_BOX)

enum {
	PROP_0,
	PROP_CLIENT,
	PROP_COMPONENT,
	PROP_REGISTRY,
	PROP_TIME_VISIBLE,
	PROP_WITH_TRANSPARENCY,
	PROP_SELECTED,
	PROP_EDITABLE,
	PROP_SAVING,
	PROP_SHOW_END_TIME,
	PROP_SHOW_ICONS,
	N_PROPS
};

static GParamSpec *properties[N_PROPS] = { NULL, };

enum {
	SIGNAL_SUMMARY_EDITED,
	SIGNAL_EDITING_STOPPED,
	N_SIGNALS
};

static guint signals[N_SIGNALS] = { 0, };

static void cal_component_widget_update_icons_layout (ECalComponentWidget *self,
						      gint width,
						      gint height);

static void
cal_component_widget_apply_line_count (ECalComponentWidget *self)
{
	gint lines;
	gint content_height;

	if (self->available_height < 0)
		lines = (self->max_lines < 0) ? 1 : self->max_lines;
	else {
		content_height = MAX (self->available_height - self->chrome_height, 0);

		if (self->max_lines < 0)
			lines = MAX (content_height / self->row_height, 1);
		else
			lines = CLAMP (content_height / self->row_height, 1, self->max_lines);
	}

	if (self->clamped_lines > 0 &&
	    self->available_height >= 0 &&
	    lines > self->clamped_lines)
		lines = self->clamped_lines;

	self->lines = lines;

	gtk_label_set_lines (GTK_LABEL (self->text_label), lines);

	cal_component_widget_update_icons_layout (self, 0, 0);
}

static gint
cal_component_widget_get_max_height (ECalComponentWidget *self)
{
	gint max_height = -1;
	gint available_max;

	if (self->row_height <= 0)
		return -1;

	if (self->max_lines >= 0)
		max_height = self->chrome_height + self->max_lines * self->row_height;
	else if (self->available_height < 0)
		max_height = self->chrome_height + self->row_height;

	if (self->available_height >= 0) {
		available_max = MAX (self->available_height, self->chrome_height + self->row_height);

		if (max_height < 0)
			max_height = available_max;
		else
			max_height = MIN (max_height, available_max);
	}

	return max_height;
}

static void
cal_component_widget_queue_resize (ECalComponentWidget *self)
{
	GtkWidget *ancestor;

	gtk_widget_queue_resize (GTK_WIDGET (self));

	ancestor = gtk_widget_get_ancestor (GTK_WIDGET (self), E_TYPE_WEEK_VIEW_DAY_CELL);
	if (ancestor)
		gtk_widget_queue_resize (ancestor);
}

static void
cal_component_widget_clear_icons (ECalComponentWidget *self)
{
	GList *children, *link;

	children = gtk_container_get_children (GTK_CONTAINER (self->icons_box));

	for (link = children; link; link = link->next) {
		gtk_widget_destroy (GTK_WIDGET (link->data));
	}

	g_list_free (children);
	g_ptr_array_set_size (self->icons, 0);
}

static void
cal_component_widget_add_icon_widget (ECalComponentWidget *self,
				      GtkWidget *icon)
{
	g_object_set (icon,
		"halign", GTK_ALIGN_CENTER,
		"valign", GTK_ALIGN_CENTER,
		"visible", TRUE,
		NULL);
	gtk_box_pack_start (GTK_BOX (self->icons_box), icon, FALSE, FALSE, 0);
	g_ptr_array_add (self->icons, icon);
}

static void
cal_component_widget_add_icon (ECalComponentWidget *self,
			       const gchar *icon_name)
{
	GtkWidget *icon;

	icon = gtk_image_new_from_icon_name (icon_name, GTK_ICON_SIZE_MENU);
	g_object_set (icon, "pixel-size", self->icon_size, NULL);

	cal_component_widget_add_icon_widget (self, icon);
}

static void
cal_component_widget_add_pixbuf_icon (ECalComponentWidget *self,
				      GdkPixbuf *pixbuf)
{
	GtkWidget *icon;

	if (gdk_pixbuf_get_width (pixbuf) != self->icon_size ||
	    gdk_pixbuf_get_height (pixbuf) != self->icon_size) {
		GdkPixbuf *scaled;

		scaled = gdk_pixbuf_scale_simple (pixbuf, self->icon_size, self->icon_size, GDK_INTERP_BILINEAR);
		if (scaled) {
			icon = gtk_image_new_from_pixbuf (scaled);
			g_object_unref (scaled);
		} else {
			icon = gtk_image_new_from_pixbuf (pixbuf);
		}
	} else {
		icon = gtk_image_new_from_pixbuf (pixbuf);
	}

	cal_component_widget_add_icon_widget (self, icon);
}

static const gchar *
cal_component_widget_get_effective_time_text (ECalComponentWidget *self)
{
	const gchar *text;

	if (self->time_text_selected == E_TIME_TEXT_SELECTED_NONE)
		return NULL;

	text = self->time_text_selected == E_TIME_TEXT_SELECTED_START ?
		self->time_text_start : self->time_text;

	return text && *text ? text : NULL;
}

static gint
cal_component_widget_get_min_text_width (ECalComponentWidget *self)
{
	PangoLayout *layout;
	const gchar *time_part = NULL;
	gint width = 0;

	if (self->time_override)
		time_part = self->time_override;
	else if (self->time_visible)
		time_part = cal_component_widget_get_effective_time_text (self);

	if (time_part && *time_part) {
		layout = gtk_widget_create_pango_layout (self->text_label, time_part);
		pango_layout_get_pixel_size (layout, &width, NULL);
		g_clear_object (&layout);
	}

	return width + 30;
}

static void
cal_component_widget_update_icons_layout (ECalComponentWidget *self,
					  gint width,
					  gint height)
{
	GtkOrientation orientation;
	gint ii, n_icons, max_icons, icon_step;
	gint content_width = 0;
	gboolean vertical = FALSE;

	if (!self->icons_box)
		return;

	n_icons = self->icons ? (gint) self->icons->len : 0;

	if (!self->show_icons || self->saving ||
	    e_cal_component_widget_is_editing (self) ||
	    n_icons == 0) {
		gtk_widget_set_visible (self->icons_box, FALSE);
		return;
	}

	if (width <= 0 && height <= 0 && gtk_widget_get_realized (GTK_WIDGET (self))) {
		width = gtk_widget_get_allocated_width (GTK_WIDGET (self));
		height = gtk_widget_get_allocated_height (GTK_WIDGET (self));
	}

	if (width > 0)
		content_width = MAX (0, width - 14);

	max_icons = n_icons;
	icon_step = self->icon_size + ICON_SPACING;

	vertical = n_icons > 1 && self->lines >= 2;

	if (vertical) {
		max_icons = MIN (n_icons, self->lines);
	} else if (content_width > 0) {
		gint min_text_width = cal_component_widget_get_min_text_width (self);

		max_icons = CLAMP ((content_width - min_text_width) / icon_step, 0, n_icons);
	}

	orientation = vertical ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL;

	if (gtk_orientable_get_orientation (GTK_ORIENTABLE (self->icons_box)) != orientation) {
		gtk_orientable_set_orientation (GTK_ORIENTABLE (self->icons_box), orientation);
		gtk_widget_queue_resize (GTK_WIDGET (self));
	}

	for (ii = 0; ii < n_icons; ii++) {
		GtkWidget *icon = g_ptr_array_index (self->icons, ii);

		if (gtk_widget_get_visible (icon) != (ii < max_icons))
			gtk_widget_set_visible (icon, ii < max_icons);
	}

	gtk_widget_set_visible (self->icons_box, max_icons > 0);
}

static void
cal_component_widget_update_icons (ECalComponentWidget *self)
{
	ICalComponent *icomp;
	ICalTimezone *zone;
	GSList *categories, *elem;

	if (!self->icons_box)
		return;

	cal_component_widget_clear_icons (self);

	if (!self->show_icons || !self->component || !self->client) {
		cal_component_widget_update_icons_layout (self, 0, 0);
		return;
	}

	icomp = e_cal_component_get_icalcomponent (self->component);
	if (!icomp) {
		cal_component_widget_update_icons_layout (self, 0, 0);
		return;
	}

	if (e_cal_util_component_has_alarms (icomp))
		cal_component_widget_add_icon (self, "stock_bell");

	if (e_cal_util_component_has_recurrences (icomp))
		cal_component_widget_add_icon (self, "view-refresh");
	else if (e_cal_component_is_instance (self->component))
		cal_component_widget_add_icon (self, "view-pin");

	if (e_cal_component_has_attachments (self->component))
		cal_component_widget_add_icon (self, "mail-attachment");

	zone = e_cal_client_get_default_timezone (self->client);
	if (zone && !cal_comp_util_compare_event_timezones (self->component, self->client, zone))
		cal_component_widget_add_icon (self, "stock_timezone");

	if (e_cal_component_has_attendees (self->component))
		cal_component_widget_add_icon (self, "stock_people");

	categories = e_cal_component_get_categories_list (self->component);
	for (elem = categories; elem; elem = elem->next) {
		GdkPixbuf *pixbuf = NULL;

		if (e_categories_config_get_icon_for (elem->data, &pixbuf) && pixbuf) {
			cal_component_widget_add_pixbuf_icon (self, pixbuf);
			g_object_unref (pixbuf);
		}
	}
	g_slist_free_full (categories, g_free);

	cal_component_widget_update_icons_layout (self, 0, 0);
}

static gint
cal_component_widget_get_chrome_height (ECalComponentWidget *self)
{
	return 2 * gtk_container_get_border_width (GTK_CONTAINER (self)) +
		gtk_widget_get_margin_top (self->text_label) +
		gtk_widget_get_margin_bottom (self->text_label);
}

static void
cal_component_widget_update_font_metrics (ECalComponentWidget *self)
{
	PangoAttrList *attr_list;
	PangoLayout *layout;
	PangoLayoutIter *iter;
	const gchar *text;
	gint height = 0;
	gint old_row_height, old_chrome_height;

	old_row_height = self->row_height;
	old_chrome_height = self->chrome_height;

	layout = gtk_label_get_layout (GTK_LABEL (self->text_label));

	if (layout) {
		layout = pango_layout_copy (layout);
		pango_layout_set_ellipsize (layout, PANGO_ELLIPSIZE_NONE);
		pango_layout_set_height (layout, -1);
		pango_layout_set_width (layout, -1);
	} else {
		layout = gtk_widget_create_pango_layout (self->text_label, NULL);
		attr_list = gtk_label_get_attributes (GTK_LABEL (self->text_label));
		if (attr_list)
			pango_layout_set_attributes (layout, attr_list);

		text = gtk_label_get_text (GTK_LABEL (self->text_label));
		if (!text || !*text)
			text = "Řjgm";

		pango_layout_set_text (layout, text, -1);
	}

	iter = pango_layout_get_iter (layout);

	do {
		PangoRectangle logical;
		gint line_height;

		pango_layout_iter_get_line_extents (iter, NULL, &logical);
		line_height = PANGO_PIXELS_CEIL (logical.height);

		if (line_height > height)
			height = line_height;
	} while (pango_layout_iter_next_line (iter));

	pango_layout_iter_free (iter);
	g_clear_object (&layout);

	self->row_height = MAX (height, 10);
	self->chrome_height = cal_component_widget_get_chrome_height (self);

	if (self->row_height != old_row_height ||
	    self->chrome_height != old_chrome_height)
		cal_component_widget_queue_resize (self);

	if (self->icon_size != MIN ((gint) ICON_SIZE, MAX (8, self->row_height - 2))) {
		self->icon_size = MIN ((gint) ICON_SIZE, MAX (8, self->row_height - 2));
		cal_component_widget_update_icons (self);
	}
}

static gboolean
cal_component_widget_update_font_desc (ECalComponentWidget *self)
{
	PangoFontDescription *font_desc;

	font_desc = pango_context_get_font_description (gtk_widget_get_pango_context (self->text_label));

	if (!font_desc)
		return FALSE;

	if (self->font_desc && pango_font_description_equal (self->font_desc, font_desc))
		return FALSE;

	g_clear_pointer (&self->font_desc, pango_font_description_free);
	self->font_desc = pango_font_description_copy (font_desc);

	return TRUE;
}

static void
cal_component_widget_text_label_style_updated_cb (GtkWidget *widget,
						  gpointer user_data)
{
	ECalComponentWidget *self = E_CAL_COMPONENT_WIDGET (user_data);

	if (!cal_component_widget_update_font_desc (self) &&
	    cal_component_widget_get_chrome_height (self) == self->chrome_height)
		return;

	cal_component_widget_update_font_metrics (self);
	cal_component_widget_apply_line_count (self);
	cal_component_widget_queue_resize (self);
}

static void
e_cal_component_widget_update_styles (ECalComponentWidget *self)
{
	ICalComponent *icomp;
	GdkRGBA bg_color = { 0, }, fg_color;
	gchar *str = NULL;
	GError *local_error = NULL;

	cal_component_widget_update_font_metrics (self);
	cal_component_widget_apply_line_count (self);

	icomp = e_cal_component_get_icalcomponent (self->component);

	cal_comp_util_set_color_for_component (self->client, icomp, &str);

	if (!str || !gdk_rgba_parse (&bg_color, str)) {
		g_free (str);
		return;
	}

	fg_color = e_utils_get_text_color_for_background (&bg_color);

	g_free (str);

	#define color_hex(_val) (((gint32) (255 * (_val))) & 0xFF)

	str = g_strdup_printf ("ECalComponentWidget label { color: #%02x%02x%02x; } "
		"ECalComponentWidget { background: #%02x%02x%02x; border-radius: 6px; } "
		"ECalComponentWidget.transparent { opacity: 0.6; } "
		"ECalComponentWidget.saving { opacity: 0.6; } "
		"ECalComponentWidget.dragging { opacity: 0.6; } "
		"ECalComponentWidget.selected { box-shadow: 0 0 0 3px @theme_selected_bg_color, 0 0 0 1px @theme_base_color; } "
		"ECalComponentWidget .etext-edit, ECalComponentWidget .etext-edit:focus, ECalComponentWidget .etext-edit text { "
		"color: #%02x%02x%02x; background-color: transparent; background-image: none; "
		"border: none; box-shadow: none; padding: 0 2px 0 0; min-height: 0; min-width: 0; } ",
		color_hex (fg_color.red), color_hex (fg_color.green), color_hex (fg_color.blue),
		color_hex (bg_color.red), color_hex (bg_color.green), color_hex (bg_color.blue),
		color_hex (fg_color.red), color_hex (fg_color.green), color_hex (fg_color.blue));

	#undef color_hex

	if (!gtk_css_provider_load_from_data (self->css_provider, str, -1, &local_error))
		g_warning ("%s: Failed to set CSS \"%s\": %s", G_STRFUNC, str, local_error ? local_error->message : "Unknown error");

	g_clear_error (&local_error);
	g_free (str);
}

static void
cal_component_widget_append_location (ECalComponentWidget *self,
				      GString *text)
{
	ICalComponent *icomp;
	const gchar *location;

	icomp = e_cal_component_get_icalcomponent (self->component);
	location = i_cal_component_get_location (icomp);

	if (location && *location)
		g_string_append_printf (text, " (%s)", location);
}

static void
cal_component_widget_update_label_attributes (ECalComponentWidget *self)
{
	ECalComponentAttendee *attendee;
	ICalComponent *icomp;
	ICalParameterPartstat partstat = I_CAL_PARTSTAT_NONE;
	PangoAttrList *attr_list = NULL;
	gboolean bold = FALSE;
	gboolean italic = FALSE;
	gboolean strikethrough = FALSE;

	icomp = e_cal_component_get_icalcomponent (self->component);

	if (i_cal_component_get_status (icomp) == I_CAL_STATUS_CANCELLED)
		strikethrough = TRUE;

	if (e_cal_component_has_attendees (self->component)) {
		attendee = itip_dup_comp_attendee (self->registry, self->component, self->client, NULL);
		if (attendee) {
			partstat = e_cal_component_attendee_get_partstat (attendee);
			e_cal_component_attendee_free (attendee);
		}

		if (partstat == I_CAL_PARTSTAT_NEEDSACTION) {
			bold = TRUE;
		} else if (partstat == I_CAL_PARTSTAT_DECLINED) {
			strikethrough = TRUE;
		} else if (partstat == I_CAL_PARTSTAT_TENTATIVE) {
			italic = TRUE;
		} else if (partstat == I_CAL_PARTSTAT_DELEGATED) {
			italic = TRUE;
			strikethrough = TRUE;
		}
	}

	if (bold || italic || strikethrough) {
		attr_list = pango_attr_list_new ();

		if (bold)
			pango_attr_list_insert (attr_list, pango_attr_weight_new (PANGO_WEIGHT_BOLD));
		if (italic)
			pango_attr_list_insert (attr_list, pango_attr_style_new (PANGO_STYLE_ITALIC));
		if (strikethrough)
			pango_attr_list_insert (attr_list, pango_attr_strikethrough_new (TRUE));
	}

	gtk_label_set_attributes (GTK_LABEL (self->text_label), attr_list);

	if (attr_list)
		pango_attr_list_unref (attr_list);

	cal_component_widget_update_font_metrics (self);
	cal_component_widget_apply_line_count (self);
}

static void
cal_component_widget_update_text_label (ECalComponentWidget *self)
{
	ICalComponent *icomp;
	AtkObject *accessible;
	GString *text;
	gchar *summary;
	const gchar *shown_summary;
	const gchar *time_part;

	icomp = e_cal_component_get_icalcomponent (self->component);
	summary = e_calendar_view_dup_component_summary (icomp);
	shown_summary = self->saving ? _("Saving…") : (summary && *summary ? summary : _("No Summary"));

	if (self->saving)
		time_part = NULL;
	else if (self->time_override)
		time_part = self->time_override;
	else if (self->time_visible)
		time_part = cal_component_widget_get_effective_time_text (self);
	else
		time_part = NULL;

	text = g_string_new (NULL);

	if (time_part && gtk_widget_get_direction (GTK_WIDGET (self)) != GTK_TEXT_DIR_RTL)
		g_string_append_printf (text, "%s   ", time_part);

	g_string_append (text, shown_summary);

	if (time_part && gtk_widget_get_direction (GTK_WIDGET (self)) == GTK_TEXT_DIR_RTL)
		g_string_append_printf (text, "   %s", time_part);

	if (!self->saving)
		cal_component_widget_append_location (self, text);

	gtk_label_set_label (GTK_LABEL (self->text_label), text->str);

	accessible = gtk_widget_get_accessible (GTK_WIDGET (self));
	if (accessible) {
		GString *name;

		ICalComponentKind kind = i_cal_component_isa (icomp);

		name = g_string_new (NULL);

		/* Translators: the %s is the summary, used as the spoken name of an event
		 * in the calendar views, read out by screen readers */
		if (kind == I_CAL_VTODO_COMPONENT)
			g_string_append_printf (name, C_("CalComponentWidgetA11yName", "Task: %s"), shown_summary);
		else if (kind == I_CAL_VJOURNAL_COMPONENT)
			g_string_append_printf (name, C_("CalComponentWidgetA11yName", "Memo: %s"), shown_summary);
		else
			g_string_append_printf (name, C_("CalComponentWidgetA11yName", "Event: %s"), shown_summary);

		if (time_part)
			g_string_append_printf (name, ", %s", time_part);

		if (e_cal_util_component_has_alarms (icomp))
			g_string_append_printf (name, ". %s", _("It has reminders."));

		if (e_cal_util_component_has_recurrences (icomp))
			g_string_append_printf (name, ". %s", _("It has recurrences."));

		if (kind == I_CAL_VEVENT_COMPONENT && e_cal_util_component_has_organizer (icomp))
			g_string_append_printf (name, ". %s", _("It is a meeting."));

		atk_object_set_name (accessible, name->str);
		g_string_free (name, TRUE);
	}

	g_string_free (text, TRUE);
	g_free (summary);

	cal_component_widget_update_font_metrics (self);
	cal_component_widget_apply_line_count (self);

	cal_component_widget_queue_resize (self);
}

static void
cal_component_widget_update_selected_time_text (ECalComponentWidget *self,
						gint width)
{
	ETimeTextSelected selected;

	if (width <= 1 || !self->time_text || !*self->time_text)
		selected = E_TIME_TEXT_SELECTED_FULL;
	else if (!self->show_end_time ||
		 self->time_text_full_width <= self->time_text_start_width)
		selected = E_TIME_TEXT_SELECTED_FULL;
	else if (width / 2 > self->time_text_full_width)
		selected = E_TIME_TEXT_SELECTED_FULL;
	else if (width / 2 > self->time_text_start_width)
		selected = E_TIME_TEXT_SELECTED_START;
	else
		selected = E_TIME_TEXT_SELECTED_NONE;

	if (self->time_text_selected == selected)
		return;

	self->time_text_selected = selected;

	cal_component_widget_update_text_label (self);
}

static void
cal_component_widget_update_time_label (ECalComponentWidget *self)
{
	ECalComponentBagItem *item;
	ICalTimezone *zone;
	PangoLayout *layout;
	gchar start_buffer[64] = "";
	gchar buffer[128] = "";

	zone = e_cal_client_get_default_timezone (self->client);
	item = e_cal_component_bag_item_new (self->client, self->component, 0, FALSE, zone);

	if (item) {
		ICalTime *tt;

		tt = i_cal_time_new_from_timet_with_zone (item->start, FALSE, zone);
		e_day_view_util_format_time (tt, start_buffer, sizeof (start_buffer));
		g_clear_object (&tt);

		g_strlcpy (buffer, start_buffer, sizeof (buffer));

		if (self->show_end_time && item->duration_minutes > 0) {
			gchar end_buffer[64] = "";
			gsize len = strlen (buffer);

			tt = i_cal_time_new_from_timet_with_zone (item->start + (time_t) item->duration_minutes * 60, FALSE, zone);
			e_day_view_util_format_time (tt, end_buffer, sizeof (end_buffer));
			g_clear_object (&tt);

			g_snprintf (buffer + len, sizeof (buffer) - len, " - %s", end_buffer);
		}

		e_cal_component_bag_item_free (item);
	}

	g_free (self->time_text_start);
	self->time_text_start = g_strdup (start_buffer);

	g_free (self->time_text);
	self->time_text = g_strdup (buffer);

	layout = gtk_widget_create_pango_layout (self->text_label, self->time_text_start);
	pango_layout_get_pixel_size (layout, &self->time_text_start_width, NULL);
	g_clear_object (&layout);

	layout = gtk_widget_create_pango_layout (self->text_label, self->time_text);
	pango_layout_get_pixel_size (layout, &self->time_text_full_width, NULL);
	g_clear_object (&layout);

	cal_component_widget_update_selected_time_text (self, gtk_widget_get_allocated_width (GTK_WIDGET (self)));

	cal_component_widget_queue_resize (self);
}

static void
cal_component_widget_time_format_changed_cb (GSettings *settings,
					     const gchar *key,
					     gpointer user_data)
{
	ECalComponentWidget *self = user_data;

	cal_component_widget_update_time_label (self);
	cal_component_widget_update_text_label (self);
}

static void
e_cal_component_widget_show_all (GtkWidget *widget)
{
	gtk_widget_set_visible (widget, TRUE);
}

static void
e_cal_component_widget_style_updated (GtkWidget *widget)
{
	ECalComponentWidget *self = E_CAL_COMPONENT_WIDGET (widget);

	GTK_WIDGET_CLASS (e_cal_component_widget_parent_class)->style_updated (widget);

	if (!cal_component_widget_update_font_desc (self) &&
	    cal_component_widget_get_chrome_height (self) == self->chrome_height)
		return;

	e_cal_component_widget_update_styles (self);
}

static void
e_cal_component_widget_get_preferred_height (GtkWidget *widget,
					     gint *minimum_height,
					     gint *natural_height)
{
	ECalComponentWidget *self = E_CAL_COMPONENT_WIDGET (widget);
	gint max_height;

	GTK_WIDGET_CLASS (e_cal_component_widget_parent_class)->get_preferred_height (widget, minimum_height, natural_height);

	max_height = cal_component_widget_get_max_height (self);

	if (max_height > 0 && natural_height) {
		*natural_height = MIN (*natural_height, max_height);

		if (minimum_height && *minimum_height > *natural_height)
			*natural_height = *minimum_height;
	}
}

static void
e_cal_component_widget_get_preferred_height_for_width (GtkWidget *widget,
						       gint width,
						       gint *minimum_height,
						       gint *natural_height)
{
	ECalComponentWidget *self = E_CAL_COMPONENT_WIDGET (widget);
	gint max_height;

	GTK_WIDGET_CLASS (e_cal_component_widget_parent_class)->get_preferred_height_for_width (widget, width, minimum_height, natural_height);

	max_height = cal_component_widget_get_max_height (self);

	if (max_height > 0 && natural_height) {
		*natural_height = MIN (*natural_height, max_height);

		if (minimum_height && *minimum_height > *natural_height)
			*natural_height = *minimum_height;
	}
}

static gboolean
cal_component_widget_lines_fit (ECalComponentWidget *self,
				gint width,
				gint height,
				gint lines)
{
	PangoLayout *layout;
	gint layout_width, layout_height;

	layout = gtk_label_get_layout (GTK_LABEL (self->text_label));
	if (!layout)
		return TRUE;

	layout = pango_layout_copy (layout);
	pango_layout_set_width (layout, width * PANGO_SCALE);
	pango_layout_set_height (layout, -lines);
	pango_layout_get_pixel_size (layout, &layout_width, &layout_height);
	g_object_unref (layout);

	return layout_height <= height;
}

static void
cal_component_widget_fit_lines_to_allocation (ECalComponentWidget *self)
{
	GtkLabel *label;
	gint height, lines, width;

	if (self->available_height < 0 || self->row_height <= 0)
		return;

	label = GTK_LABEL (self->text_label);
	lines = MIN (gtk_label_get_lines (label), self->lines);

	if (lines <= 0)
		return;

	height = gtk_widget_get_allocated_height (self->text_label);
	width = gtk_widget_get_allocated_width (self->text_label);

	if (width <= 1 || height <= 0)
		return;

	while (lines > 1 && !cal_component_widget_lines_fit (self, width, height, lines)) {
		lines--;
	}

	while (lines < self->lines && cal_component_widget_lines_fit (self, width, height, lines + 1)) {
		lines++;
	}

	if (lines == gtk_label_get_lines (label))
		return;

	gtk_label_set_lines (label, lines);

	self->clamped_lines = lines;
}

static void
cal_component_widget_constrain_child (GtkWidget *child,
				      gpointer user_data)
{
	GtkAllocation *bounds = user_data;
	GtkAllocation allocation;

	if (!gtk_widget_get_visible (child))
		return;

	gtk_widget_get_allocated_size (child, &allocation, NULL);

	if (allocation.x >= bounds->x &&
	    allocation.y >= bounds->y &&
	    allocation.x + allocation.width <= bounds->x + bounds->width &&
	    allocation.y + allocation.height <= bounds->y + bounds->height)
		return;

	if (!gdk_rectangle_intersect (&allocation, bounds, &allocation)) {
		allocation.x = bounds->x;
		allocation.y = bounds->y;
		allocation.width = 1;
		allocation.height = 1;
	}

	gtk_widget_size_allocate (child, &allocation);
}

static void
e_cal_component_widget_size_allocate (GtkWidget *widget,
				      GtkAllocation *allocation)
{
	ECalComponentWidget *self = E_CAL_COMPONENT_WIDGET (widget);
	GtkAllocation clip;

	cal_component_widget_update_selected_time_text (self, allocation->width);
	cal_component_widget_update_icons_layout (self, allocation->width, allocation->height);

	GTK_WIDGET_CLASS (e_cal_component_widget_parent_class)->size_allocate (widget, allocation);

	cal_component_widget_fit_lines_to_allocation (self);

	/* always reserve room for the ".selected" box-shadow */
	clip = *allocation;
	clip.x -= SELECTION_SHADOW_SIZE;
	clip.y -= SELECTION_SHADOW_SIZE;
	clip.width += 2 * SELECTION_SHADOW_SIZE;
	clip.height += 2 * SELECTION_SHADOW_SIZE;

	gtk_widget_set_clip (widget, &clip);

	gtk_container_foreach (GTK_CONTAINER (self), cal_component_widget_constrain_child, allocation);
}

static void
e_cal_component_widget_set_property (GObject *object,
				     guint prop_id,
				     const GValue *value,
				     GParamSpec *pspec)
{
	ECalComponentWidget *self = E_CAL_COMPONENT_WIDGET (object);

	switch (prop_id) {
	case PROP_CLIENT:
		g_set_object (&self->client, g_value_get_object (value));
		break;
	case PROP_COMPONENT:
		g_set_object (&self->component, g_value_get_object (value));
		break;
	case PROP_REGISTRY:
		g_set_object (&self->registry, g_value_get_object (value));
		break;
	case PROP_TIME_VISIBLE:
		e_cal_component_widget_set_time_visible (self, g_value_get_boolean (value));
		break;
	case PROP_WITH_TRANSPARENCY:
		e_cal_component_widget_set_with_transparency (self, g_value_get_boolean (value));
		break;
	case PROP_SELECTED:
		e_cal_component_widget_set_selected (self, g_value_get_boolean (value));
		break;
	case PROP_EDITABLE:
		e_cal_component_widget_set_editable (self, g_value_get_boolean (value));
		break;
	case PROP_SAVING:
		e_cal_component_widget_set_saving (self, g_value_get_boolean (value));
		break;
	case PROP_SHOW_END_TIME:
		e_cal_component_widget_set_show_end_time (self, g_value_get_boolean (value));
		break;
	case PROP_SHOW_ICONS:
		e_cal_component_widget_set_show_icons (self, g_value_get_boolean (value));
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
		break;
	}
}

static void
e_cal_component_widget_get_property (GObject *object,
				     guint prop_id,
				     GValue *value,
				     GParamSpec *pspec)
{
	ECalComponentWidget *self = E_CAL_COMPONENT_WIDGET (object);

	switch (prop_id) {
	case PROP_CLIENT:
		g_value_set_object (value, e_cal_component_widget_get_client (self));
		break;
	case PROP_COMPONENT:
		g_value_set_object (value, e_cal_component_widget_get_component (self));
		break;
	case PROP_REGISTRY:
		g_value_set_object (value, e_cal_component_widget_get_registry (self));
		break;
	case PROP_TIME_VISIBLE:
		g_value_set_boolean (value, e_cal_component_widget_get_time_visible (self));
		break;
	case PROP_WITH_TRANSPARENCY:
		g_value_set_boolean (value, e_cal_component_widget_get_with_transparency (self));
		break;
	case PROP_SELECTED:
		g_value_set_boolean (value, e_cal_component_widget_get_selected (self));
		break;
	case PROP_EDITABLE:
		g_value_set_boolean (value, e_cal_component_widget_get_editable (self));
		break;
	case PROP_SAVING:
		g_value_set_boolean (value, e_cal_component_widget_get_saving (self));
		break;
	case PROP_SHOW_END_TIME:
		g_value_set_boolean (value, e_cal_component_widget_get_show_end_time (self));
		break;
	case PROP_SHOW_ICONS:
		g_value_set_boolean (value, e_cal_component_widget_get_show_icons (self));
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
		break;
	}
}

static void
cal_component_widget_update_transparent_class (ECalComponentWidget *self)
{
	GtkStyleContext *style_context;

	style_context = gtk_widget_get_style_context (GTK_WIDGET (self));

	if (!e_cal_component_widget_is_editing (self) &&
	    self->with_transparency &&
	    e_cal_component_get_transparency (self->component) == E_CAL_COMPONENT_TRANSP_TRANSPARENT)
		gtk_style_context_add_class (style_context, "transparent");
	else
		gtk_style_context_remove_class (style_context, "transparent");
}

static void
cal_component_widget_close_editor (ECalComponentWidget *self,
				   gboolean refocus)
{
	GtkWidget *edit_container;

	if (!self->edit_entry)
		return;

	self->closing_editor = TRUE;

	edit_container = self->edit_container;
	self->edit_entry = NULL;
	self->edit_container = NULL;
	gtk_widget_destroy (edit_container);
	gtk_widget_set_visible (self->text_label, TRUE);

	cal_component_widget_update_icons_layout (self, 0, 0);
	cal_component_widget_update_transparent_class (self);

	if (refocus)
		gtk_widget_grab_focus (GTK_WIDGET (self));

	self->closing_editor = FALSE;

	g_signal_emit (self, signals[SIGNAL_EDITING_STOPPED], 0);
}

static gchar *
cal_component_widget_dup_edit_text (ECalComponentWidget *self)
{
	GtkTextBuffer *buffer;
	GtkTextIter start, end;

	if (GTK_IS_TEXT_VIEW (self->edit_entry)) {
		buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (self->edit_entry));
		gtk_text_buffer_get_bounds (buffer, &start, &end);

		return gtk_text_buffer_get_text (buffer, &start, &end, FALSE);
	}

	return g_strdup (gtk_entry_get_text (GTK_ENTRY (self->edit_entry)));
}

static void
cal_component_widget_commit_editing (ECalComponentWidget *self,
				     gboolean refocus)
{
	ICalComponent *icomp;
	ICalProperty *prop;
	const gchar *old_summary;
	const gchar *new_summary;
	gchar *edit_text;

	if (!self->edit_entry)
		return;

	icomp = e_cal_component_get_icalcomponent (self->component);
	prop = e_cal_util_component_find_property_for_locale (icomp, I_CAL_SUMMARY_PROPERTY, NULL);
	old_summary = prop ? i_cal_property_get_summary (prop) : NULL;
	edit_text = cal_component_widget_dup_edit_text (self);
	new_summary = edit_text;

	if (!e_str_is_empty (new_summary) && g_strcmp0 (old_summary, new_summary) != 0)
		g_signal_emit (self, signals[SIGNAL_SUMMARY_EDITED], 0, new_summary);

	g_clear_object (&prop);
	g_free (edit_text);

	cal_component_widget_close_editor (self, refocus);
}

static void
cal_component_widget_edit_entry_activate_cb (GtkEntry *entry,
					     gpointer user_data)
{
	ECalComponentWidget *self = user_data;

	cal_component_widget_commit_editing (self, TRUE);
}

static void
cal_component_widget_edit_buffer_insert_text_cb (GtkTextBuffer *buffer,
						 GtkTextIter *location,
						 gchar *text,
						 gint len,
						 gpointer user_data)
{
	GString *sanitized;
	const gchar *pp;
	gint ii;

	if (len < 0)
		len = strlen (text);

	for (ii = 0; ii < len; ii++) {
		if (text[ii] == '\n' || text[ii] == '\r' || text[ii] == '\t')
			break;
	}

	if (ii >= len)
		return;

	sanitized = g_string_sized_new (len);

	for (pp = text; pp < text + len; pp++) {
		if (*pp == '\r' && pp + 1 < text + len && pp[1] == '\n')
			continue;

		g_string_append_c (sanitized, (*pp == '\n' || *pp == '\r' || *pp == '\t') ? ' ' : *pp);
	}

	g_signal_handlers_block_by_func (buffer, cal_component_widget_edit_buffer_insert_text_cb, user_data);
	gtk_text_buffer_insert (buffer, location, sanitized->str, sanitized->len);
	g_signal_handlers_unblock_by_func (buffer, cal_component_widget_edit_buffer_insert_text_cb, user_data);

	g_signal_stop_emission_by_name (buffer, "insert-text");

	g_string_free (sanitized, TRUE);
}

static gboolean
cal_component_widget_edit_entry_key_press_cb (GtkWidget *widget,
					      GdkEventKey *event,
					      gpointer user_data)
{
	ECalComponentWidget *self = user_data;

	self->keep_cursor_visible = FALSE;

	if (event->keyval == GDK_KEY_Escape) {
		cal_component_widget_close_editor (self, TRUE);
		return GDK_EVENT_STOP;
	}

	if (event->keyval == GDK_KEY_Return || event->keyval == GDK_KEY_KP_Enter ||
	    event->keyval == GDK_KEY_ISO_Enter) {
		cal_component_widget_commit_editing (self, TRUE);
		return GDK_EVENT_STOP;
	}

	if (event->keyval == GDK_KEY_Tab || event->keyval == GDK_KEY_KP_Tab ||
	    event->keyval == GDK_KEY_ISO_Left_Tab)
		return GDK_EVENT_STOP;

	return GDK_EVENT_PROPAGATE;
}

static gboolean
cal_component_widget_focus_out_idle_cb (gpointer user_data)
{
	ECalComponentWidget *self = user_data;

	self->focus_out_id = 0;

	if (self->edit_entry && !self->closing_editor && !gtk_grab_get_current ())
		cal_component_widget_commit_editing (self, FALSE);

	return G_SOURCE_REMOVE;
}

static gboolean
cal_component_widget_edit_entry_focus_out_cb (GtkWidget *widget,
					      GdkEventFocus *event,
					      gpointer user_data)
{
	ECalComponentWidget *self = user_data;

	if (self->closing_editor || gtk_grab_get_current ())
		return GDK_EVENT_PROPAGATE;

	if (!self->focus_out_id)
		self->focus_out_id = g_idle_add (cal_component_widget_focus_out_idle_cb, self);

	return GDK_EVENT_PROPAGATE;
}

static void
e_cal_component_widget_constructed (GObject *object)
{
	ECalComponentWidget *self = E_CAL_COMPONENT_WIDGET (object);
	GtkStyleContext *style_context;
	GSettings *settings;

	G_OBJECT_CLASS (e_cal_component_widget_parent_class)->constructed (object);

	settings = e_util_ref_settings ("org.gnome.evolution.calendar");
	g_signal_connect_object (settings, "changed::use-24hour-format",
		G_CALLBACK (cal_component_widget_time_format_changed_cb), self, 0);
	g_object_unref (settings);

	gtk_widget_set_can_focus (GTK_WIDGET (self), TRUE);

	g_object_set (object,
		"orientation", GTK_ORIENTATION_HORIZONTAL,
		"spacing", 2,
		"visible", TRUE,
		NULL);

	gtk_container_set_border_width (GTK_CONTAINER (self), 2);

	self->css_provider = gtk_css_provider_new ();
	self->time_visible = FALSE;

	style_context = gtk_widget_get_style_context (GTK_WIDGET (self));
	gtk_style_context_add_class (style_context, "view");
	gtk_style_context_add_provider (style_context,
		GTK_STYLE_PROVIDER (self->css_provider), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);

	self->saving_spinner = e_spinner_new ();
	g_object_set (self->saving_spinner,
		"hexpand", FALSE,
		"halign", GTK_ALIGN_START,
		"vexpand", FALSE,
		"valign", GTK_ALIGN_CENTER,
		"visible", FALSE,
		"margin-start", 2,
		"margin-end", 2,
		NULL);

	self->icons = g_ptr_array_new ();
	self->icons_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, ICON_SPACING);
	g_object_set (self->icons_box,
		"halign", GTK_ALIGN_START,
		"valign", GTK_ALIGN_START,
		"visible", FALSE,
		"margin-start", 4,
		"margin-top", 2,
		NULL);

	self->text_label = gtk_label_new ("");
	g_object_set (self->text_label,
		"hexpand", TRUE,
		"halign", GTK_ALIGN_FILL,
		"vexpand", TRUE,
		"valign", GTK_ALIGN_FILL,
		"xalign", 0.0,
		"yalign", 0.0,
		"visible", TRUE,
		"margin-start", 2,
		"margin-end", 2 + SELECTION_SHADOW_SIZE,
		"margin-top", 2,
		"margin-bottom", 2,
		"ellipsize", PANGO_ELLIPSIZE_END,
		"lines", 1,
		"max-width-chars", 60,
		"wrap", TRUE,
		"wrap-mode", PANGO_WRAP_WORD_CHAR,
		NULL);
	style_context = gtk_widget_get_style_context (self->text_label);
	gtk_style_context_add_class (style_context, "etext");
	gtk_style_context_add_provider (style_context,
		GTK_STYLE_PROVIDER (self->css_provider), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);

	g_signal_connect (self->text_label, "style-updated",
		G_CALLBACK (cal_component_widget_text_label_style_updated_cb), self);

	gtk_box_pack_start (GTK_BOX (self), self->saving_spinner, FALSE, FALSE, 0);
	gtk_box_pack_start (GTK_BOX (self), self->icons_box, FALSE, FALSE, 0);
	gtk_box_pack_start (GTK_BOX (self), self->text_label, TRUE, TRUE, 0);
	e_cal_component_widget_update (self);
}

static void
e_cal_component_widget_destroy (GtkWidget *widget)
{
	ECalComponentWidget *self = E_CAL_COMPONENT_WIDGET (widget);

	if (self->focus_out_id) {
		g_source_remove (self->focus_out_id);
		self->focus_out_id = 0;
	}

	if (self->edit_entry) {
		GtkAdjustment *adjustment;

		self->closing_editor = TRUE;
		g_signal_handlers_disconnect_by_data (self->edit_entry, self);

		if (GTK_IS_TEXT_VIEW (self->edit_entry)) {
			g_signal_handlers_disconnect_by_data (
				gtk_text_view_get_buffer (GTK_TEXT_VIEW (self->edit_entry)), self);
			adjustment = gtk_scrolled_window_get_vadjustment (GTK_SCROLLED_WINDOW (self->edit_container));
			g_signal_handlers_disconnect_by_data (adjustment, self);
		}

		self->edit_entry = NULL;
		self->edit_container = NULL;
	}

	GTK_WIDGET_CLASS (e_cal_component_widget_parent_class)->destroy (widget);
}

static void
e_cal_component_widget_finalize (GObject *object)
{
	ECalComponentWidget *self = E_CAL_COMPONENT_WIDGET (object);

	if (self->focus_out_id) {
		g_source_remove (self->focus_out_id);
		self->focus_out_id = 0;
	}

	g_clear_object (&self->client);
	g_clear_object (&self->component);
	g_clear_object (&self->registry);
	g_clear_object (&self->css_provider);
	g_clear_pointer (&self->font_desc, pango_font_description_free);
	g_clear_pointer (&self->icons, g_ptr_array_unref);
	g_clear_pointer (&self->time_text, g_free);
	g_clear_pointer (&self->time_text_start, g_free);
	g_clear_pointer (&self->time_override, g_free);

	G_OBJECT_CLASS (e_cal_component_widget_parent_class)->finalize (object);
}

static void
e_cal_component_widget_class_init (ECalComponentWidgetClass *klass)
{
	GObjectClass *object_class;
	GtkWidgetClass *widget_class;

	object_class = G_OBJECT_CLASS (klass);
	object_class->set_property = e_cal_component_widget_set_property;
	object_class->get_property = e_cal_component_widget_get_property;
	object_class->constructed = e_cal_component_widget_constructed;
	object_class->finalize = e_cal_component_widget_finalize;

	widget_class = GTK_WIDGET_CLASS (klass);
	widget_class->destroy = e_cal_component_widget_destroy;
	widget_class->show_all = e_cal_component_widget_show_all;
	widget_class->style_updated = e_cal_component_widget_style_updated;
	widget_class->size_allocate = e_cal_component_widget_size_allocate;
	widget_class->get_preferred_height = e_cal_component_widget_get_preferred_height;
	widget_class->get_preferred_height_for_width = e_cal_component_widget_get_preferred_height_for_width;

	/**
	 * ECalComponentWidget:client:
	 *
	 * An #ECalClient of the set component. It can be set only during construction.
	 *
	 * Since: 3.58
	 **/
	properties[PROP_CLIENT] = g_param_spec_object ("client", NULL, NULL,
		E_TYPE_CAL_CLIENT,
		G_PARAM_READWRITE |
		G_PARAM_CONSTRUCT_ONLY |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	/**
	 * ECalComponentWidget:component:
	 *
	 * An #ECalComponent being set on the widget. It can be set only during construction.
	 *
	 * Since: 3.58
	 **/
	properties[PROP_COMPONENT] = g_param_spec_object ("component", NULL, NULL,
		E_TYPE_CAL_COMPONENT,
		G_PARAM_READWRITE |
		G_PARAM_CONSTRUCT_ONLY |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	/**
	 * ECalComponentWidget:registry:
	 *
	 * An #ESourceRegistry. It can be set only during construction.
	 *
	 * Since: 3.58
	 **/
	properties[PROP_REGISTRY] = g_param_spec_object ("registry", NULL, NULL,
		E_TYPE_SOURCE_REGISTRY,
		G_PARAM_READWRITE |
		G_PARAM_CONSTRUCT_ONLY |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	/**
	 * ECalComponentWidget:time-visible:
	 *
	 * Whether the time part is shown.
	 *
	 * Since: 3.58
	 **/
	properties[PROP_TIME_VISIBLE] = g_param_spec_boolean ("time-visible", NULL, NULL, TRUE,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	/**
	 * ECalComponentWidget:with-transparency:
	 *
	 * Whether to use transparency to "highlight" that the component is set transparent.
	 * The default value is to use the transparency.
	 *
	 * Since: 3.58
	 **/
	properties[PROP_WITH_TRANSPARENCY] = g_param_spec_boolean ("with-transparency", NULL, NULL, TRUE,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	/**
	 * ECalComponentWidget:selected:
	 *
	 * Whether the widget is selected/focused, to give it a visual feedback.
	 *
	 * Since: 3.64
	 **/
	properties[PROP_SELECTED] = g_param_spec_boolean ("selected", NULL, NULL, FALSE,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	/**
	 * ECalComponentWidget:editable:
	 *
	 * Whether a click on an already-selected/focused @self can turn
	 * it into direct editing of the component summary. May be used
	 * for other editing operations in the future, such as an edge drag.
	 *
	 * Since: 3.64
	 **/
	properties[PROP_EDITABLE] = g_param_spec_boolean ("editable", NULL, NULL, FALSE,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	/**
	 * ECalComponentWidget:show-end-time:
	 *
	 * Whether the time part also shows the end time of the component,
	 * in addition to the start time. It has no effect when the time
	 * part is not visible.
	 *
	 * Since: 3.64
	 **/
	properties[PROP_SHOW_END_TIME] = g_param_spec_boolean ("show-end-time", NULL, NULL, FALSE,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	/**
	 * ECalComponentWidget:show-icons:
	 *
	 * Whether to show icons indicating the component properties,
	 * such as whether it has a reminder, recurrences, attachments,
	 * attendees or a category icon.
	 *
	 * Since: 3.64
	 **/
	properties[PROP_SHOW_ICONS] = g_param_spec_boolean ("show-icons", NULL, NULL, FALSE,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	/**
	 * ECalComponentWidget:saving:
	 *
	 * Whether the @self represents a component which is currently being
	 * saved. While set, the @self shows a spinner and "Saving..." text
	 * instead of the summary, is half-transparent and cannot be edited.
	 *
	 * Since: 3.64
	 **/
	properties[PROP_SAVING] = g_param_spec_boolean ("saving", NULL, NULL, FALSE,
		G_PARAM_READWRITE |
		G_PARAM_STATIC_STRINGS |
		G_PARAM_EXPLICIT_NOTIFY);

	g_object_class_install_properties (object_class, N_PROPS, properties);

	/**
	 * ECalComponentWidget::summary-edited:
	 * @self: an #ECalComponentWidget
	 * @new_summary: the new summary text
	 *
	 * Emitted when the user finishes direct editing of the component
	 * summary with a non-empty, changed value. The @self does not save
	 * the change itself, it's up to the caller to do so.
	 *
	 * Since: 3.64
	 **/
	signals[SIGNAL_SUMMARY_EDITED] = g_signal_new ("summary-edited",
		G_TYPE_FROM_CLASS (klass),
		G_SIGNAL_RUN_LAST,
		0, NULL, NULL, NULL,
		G_TYPE_NONE, 1, G_TYPE_STRING);

	/**
	 * ECalComponentWidget::editing-stopped:
	 * @self: an #ECalComponentWidget
	 *
	 * Emitted whenever direct editing of the component summary ends,
	 * whether it was committed (see #ECalComponentWidget::summary-edited,
	 * emitted before this one when applicable), cancelled with Escape,
	 * or committed with an empty/white-space-only value.
	 *
	 * Since: 3.64
	 **/
	signals[SIGNAL_EDITING_STOPPED] = g_signal_new ("editing-stopped",
		G_TYPE_FROM_CLASS (klass),
		G_SIGNAL_RUN_LAST,
		0, NULL, NULL, NULL,
		G_TYPE_NONE, 0);

	gtk_widget_class_set_css_name (GTK_WIDGET_CLASS (klass), "ECalComponentWidget");
}

static void
e_cal_component_widget_init (ECalComponentWidget *self)
{
	self->row_height = 10;
	self->icon_size = ICON_SIZE;
	self->with_transparency = TRUE;
	self->max_lines = -1;
	self->available_height = -1;
	self->time_text_selected = E_TIME_TEXT_SELECTED_FULL;
}

/**
 * e_cal_component_widget_new:
 * @client: an #ECalClient
 * @component: an #ECalComponent
 * @registry: an #ESourceRegistry
 *
 * Creates a new #ECalComponentWidget, which will show
 * the @component information from the @client. The @registry
 * is used to get proper tooltip.
 *
 * Returns: (transfer full): a new #ECalComponentWidget
 **/
GtkWidget *
e_cal_component_widget_new (ECalClient *client,
			    ECalComponent *component,
			    ESourceRegistry *registry)
{
	g_return_val_if_fail (E_IS_CAL_CLIENT (client), NULL);
	g_return_val_if_fail (E_IS_CAL_COMPONENT (component), NULL);
	g_return_val_if_fail (E_IS_SOURCE_REGISTRY (registry), NULL);

	return g_object_new (E_TYPE_CAL_COMPONENT_WIDGET,
		"client", client,
		"component", component,
		"registry", registry,
		NULL);
}

/**
 * e_cal_component_widget_get_client:
 * @self: an #ECalComponentWidget
 *
 * Gets an #ECalClient the @self was created with.
 *
 * Returns: (transfer none): an #ECalClient
 *
 * Since: 3.58
 **/
ECalClient *
e_cal_component_widget_get_client (ECalComponentWidget *self)
{
	g_return_val_if_fail (E_IS_CAL_COMPONENT_WIDGET (self), NULL);

	return self->client;
}

/**
 * e_cal_component_widget_get_component:
 * @self: an #ECalComponentWidget
 *
 * Gets an #ECalComponent the @self was created with.
 *
 * Returns: (transfer none): an #ECalComponent
 *
 * Since: 3.58
 **/
ECalComponent *
e_cal_component_widget_get_component (ECalComponentWidget *self)
{
	g_return_val_if_fail (E_IS_CAL_COMPONENT_WIDGET (self), NULL);

	return self->component;
}

/**
 * e_cal_component_widget_update_component:
 * @self: an #ECalComponentWidget
 * @client: an #ECalClient
 * @component: an #ECalComponent
 *
 * Updates the internal @client and @component. It should be used when
 * the instances changed.
 *
 * This also calls e_cal_component_widget_update().
 *
 * Since: 3.56
 **/
void
e_cal_component_widget_update_component (ECalComponentWidget *self,
					 ECalClient *client,
					 ECalComponent *component)
{
	g_return_if_fail (E_IS_CAL_COMPONENT_WIDGET (self));
	g_return_if_fail (E_IS_CAL_CLIENT (client));
	g_return_if_fail (E_IS_CAL_COMPONENT (component));

	g_set_object (&self->client, client);
	g_set_object (&self->component, component);

	e_cal_component_widget_set_saving (self, FALSE);

	e_cal_component_widget_update (self);
}

/**
 * e_cal_component_widget_get_registry:
 * @self: an #ECalComponentWidget
 *
 * Gets an #ESourceRegistry the @self was created with.
 *
 * Returns: (transfer none): an #ESourceRegistry
 *
 * Since: 3.58
 **/
ESourceRegistry *
e_cal_component_widget_get_registry (ECalComponentWidget *self)
{
	g_return_val_if_fail (E_IS_CAL_COMPONENT_WIDGET (self), NULL);

	return self->registry;
}

/**
 * e_cal_component_widget_get_time_visible:
 * @self: an #ECalComponentWidget
 *
 * Gets whether the time part is visible.
 *
 * Returns: whether the time part is visible
 *
 * Since: 3.58
 **/
gboolean
e_cal_component_widget_get_time_visible (ECalComponentWidget *self)
{
	g_return_val_if_fail (E_IS_CAL_COMPONENT_WIDGET (self), FALSE);

	return self->time_visible;
}

/**
 * e_cal_component_widget_set_time_visible:
 * @self: an #ECalComponentWidget
 * @value: value to set
 *
 * Sets whether the time part is visible.
 *
 * Since: 3.58
 **/
void
e_cal_component_widget_set_time_visible (ECalComponentWidget *self,
					 gboolean value)
{
	g_return_if_fail (E_IS_CAL_COMPONENT_WIDGET (self));

	value = value != FALSE;

	if ((!self->time_visible) == (!value))
		return;

	self->time_visible = value;

	if (!self->time_override)
		cal_component_widget_update_text_label (self);

	g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_TIME_VISIBLE]);
}

/**
 * e_cal_component_widget_get_show_end_time:
 * @self: an #ECalComponentWidget
 *
 * Returns: the value of #ECalComponentWidget:show-end-time
 *
 * Since: 3.64
 **/
gboolean
e_cal_component_widget_get_show_end_time (ECalComponentWidget *self)
{
	g_return_val_if_fail (E_IS_CAL_COMPONENT_WIDGET (self), FALSE);

	return self->show_end_time;
}

/**
 * e_cal_component_widget_set_show_end_time:
 * @self: an #ECalComponentWidget
 * @value: value to set
 *
 * Sets whether the time part also shows the end time.
 *
 * Since: 3.64
 **/
void
e_cal_component_widget_set_show_end_time (ECalComponentWidget *self,
					  gboolean value)
{
	g_return_if_fail (E_IS_CAL_COMPONENT_WIDGET (self));

	value = value != FALSE;

	if ((!self->show_end_time) == (!value))
		return;

	self->show_end_time = value;

	cal_component_widget_update_time_label (self);
	cal_component_widget_update_text_label (self);

	g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_SHOW_END_TIME]);
}

/**
 * e_cal_component_widget_get_show_icons:
 * @self: an #ECalComponentWidget
 *
 * Returns: the value of #ECalComponentWidget:show-icons
 *
 * Since: 3.64
 **/
gboolean
e_cal_component_widget_get_show_icons (ECalComponentWidget *self)
{
	g_return_val_if_fail (E_IS_CAL_COMPONENT_WIDGET (self), FALSE);

	return self->show_icons;
}

/**
 * e_cal_component_widget_set_show_icons:
 * @self: an #ECalComponentWidget
 * @value: value to set
 *
 * Sets whether the @self shows icons indicating the component properties.
 *
 * Since: 3.64
 **/
void
e_cal_component_widget_set_show_icons (ECalComponentWidget *self,
				       gboolean value)
{
	g_return_if_fail (E_IS_CAL_COMPONENT_WIDGET (self));

	value = value != FALSE;

	if (self->show_icons == value)
		return;

	self->show_icons = value;

	cal_component_widget_update_icons (self);
	gtk_widget_queue_resize (GTK_WIDGET (self));

	g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_SHOW_ICONS]);
}

/**
 * e_cal_component_widget_set_time_override:
 * @self: an #ECalComponentWidget
 * @text: (nullable): text to show, or %NULL to clear the override
 *
 * Temporarily overrides the time label with @text, regardless of
 * #ECalComponentWidget:time-visible. Used by #EDayView to show the
 * live start/end time while an edge-drag resize of the component
 * is in progress. Passing %NULL clears the override.
 *
 * Since: 3.64
 **/
void
e_cal_component_widget_set_time_override (ECalComponentWidget *self,
					  const gchar *text)
{
	g_return_if_fail (E_IS_CAL_COMPONENT_WIDGET (self));

	if (text && !*text)
		text = NULL;

	if (g_strcmp0 (self->time_override, text) == 0)
		return;

	g_free (self->time_override);
	self->time_override = g_strdup (text);

	cal_component_widget_update_text_label (self);
}

/**
 * e_cal_component_widget_set_dragging:
 * @self: an #ECalComponentWidget
 * @value: value to set
 *
 * Marks the @self as being edge-drag resized by #EDayView, giving it the
 * same half-transparent look as the #ECalComponentWidget:saving state,
 * without any of the saving state's other side effects (spinner, text).
 *
 * Since: 3.64
 **/
void
e_cal_component_widget_set_dragging (ECalComponentWidget *self,
				     gboolean value)
{
	GtkStyleContext *style_context;

	g_return_if_fail (E_IS_CAL_COMPONENT_WIDGET (self));

	style_context = gtk_widget_get_style_context (GTK_WIDGET (self));

	if (value)
		gtk_style_context_add_class (style_context, "dragging");
	else
		gtk_style_context_remove_class (style_context, "dragging");
}

/**
 * e_cal_component_widget_set_available_height:
 * @self: an #ECalComponentWidget
 * @height: the available height, in pixels
 *
 * Caps how many lines the text label is allowed to wrap into, based
 * on the @height the caller intends to give the widget. This must be
 * derived from something other than the widget's own current/previous
 * allocation, otherwise the allowed line count and the measured minimum
 * height keep confirming each other and the widget can never shrink.
 *
 * Since: 3.64
 **/
void
e_cal_component_widget_set_available_height (ECalComponentWidget *self,
					     gint height)
{
	g_return_if_fail (E_IS_CAL_COMPONENT_WIDGET (self));

	if (self->available_height != height) {
		self->clamped_lines = 0;
		self->available_height = height;
	}

	cal_component_widget_apply_line_count (self);
}

/**
 * e_cal_component_widget_set_max_lines:
 * @self: an #ECalComponentWidget
 * @max_lines: the maximum number of text lines to show, or -1 for no limit
 *
 * Limits how many lines of the wrapped summary text the @self shows,
 * both for its own natural size request and for any later call to
 * e_cal_component_widget_set_available_height().
 *
 * Since: 3.64
 **/
void
e_cal_component_widget_set_max_lines (ECalComponentWidget *self,
				      gint max_lines)
{
	g_return_if_fail (E_IS_CAL_COMPONENT_WIDGET (self));
	g_return_if_fail (max_lines > 0 || max_lines == -1);

	self->max_lines = max_lines;

	cal_component_widget_apply_line_count (self);
}

/**
 * e_cal_component_widget_get_with_transparency:
 * @self: an #ECalComponentWidget
 *
 * Gets whether the transparent components should be "highlighted" with transparency.
 *
 * Returns: whether the transparency is used
 *
 * Since: 3.58
 **/
gboolean
e_cal_component_widget_get_with_transparency (ECalComponentWidget *self)
{
	g_return_val_if_fail (E_IS_CAL_COMPONENT_WIDGET (self), FALSE);

	return self->with_transparency;
}

/**
 * e_cal_component_widget_set_with_transparency:
 * @self: an #ECalComponentWidget
 * @value: value to set
 *
 * Sets whether the transparent components should be "highlighted" with transparency.
 *
 * Since: 3.58
 **/
void
e_cal_component_widget_set_with_transparency (ECalComponentWidget *self,
					      gboolean value)
{
	g_return_if_fail (E_IS_CAL_COMPONENT_WIDGET (self));

	if ((!self->with_transparency) == (!value))
		return;

	self->with_transparency = value;

	cal_component_widget_update_transparent_class (self);

	g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_WITH_TRANSPARENCY]);
}

/**
 * e_cal_component_widget_get_selected:
 * @self: an #ECalComponentWidget
 *
 * Gets whether the @self is selected/focused, thus it should give
 * some visual feedback about it.
 *
 * Returns: whether the @self is selected/focused
 *
 * Since: 3.64
 **/
gboolean
e_cal_component_widget_get_selected (ECalComponentWidget *self)
{
	g_return_val_if_fail (E_IS_CAL_COMPONENT_WIDGET (self), FALSE);

	return self->selected;
}

/**
 * e_cal_component_widget_set_selected:
 * @self: an #ECalComponentWidget
 * @value: value to set
 *
 * Sets whether the @self is selected/focused, thus it should give
 * some visual feedback about it.
 *
 * Since: 3.64
 **/
void
e_cal_component_widget_set_selected (ECalComponentWidget *self,
				     gboolean value)
{
	g_return_if_fail (E_IS_CAL_COMPONENT_WIDGET (self));

	if ((!self->selected) == (!value))
		return;

	self->selected = value;

	if (value)
		gtk_style_context_add_class (gtk_widget_get_style_context (GTK_WIDGET (self)), "selected");
	else
		gtk_style_context_remove_class (gtk_widget_get_style_context (GTK_WIDGET (self)), "selected");

	gtk_widget_queue_draw (GTK_WIDGET (self));

	g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_SELECTED]);
}

/**
 * e_cal_component_widget_get_editable:
 * @self: an #ECalComponentWidget
 *
 * Returns: whether a click on an already-selected/focused @self can
 *    turn it into direct editing of the component summary
 *
 * Since: 3.64
 **/
gboolean
e_cal_component_widget_get_editable (ECalComponentWidget *self)
{
	g_return_val_if_fail (E_IS_CAL_COMPONENT_WIDGET (self), FALSE);

	return self->editable;
}

/**
 * e_cal_component_widget_set_editable:
 * @self: an #ECalComponentWidget
 * @value: value to set
 *
 * Sets whether a click on an already-selected/focused @self can turn
 * it into direct editing of the component summary. Disabling it while
 * the @self is being edited cancels the editing.
 *
 * Since: 3.64
 **/
void
e_cal_component_widget_set_editable (ECalComponentWidget *self,
				     gboolean value)
{
	g_return_if_fail (E_IS_CAL_COMPONENT_WIDGET (self));

	if ((!self->editable) == (!value))
		return;

	self->editable = value;

	if (!value)
		e_cal_component_widget_cancel_editing (self);

	g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_EDITABLE]);
}

/**
 * e_cal_component_widget_is_editing:
 * @self: an #ECalComponentWidget
 *
 * Returns: whether the @self currently shows direct editing of
 *    the component summary
 *
 * Since: 3.64
 **/
gboolean
e_cal_component_widget_is_editing (ECalComponentWidget *self)
{
	g_return_val_if_fail (E_IS_CAL_COMPONENT_WIDGET (self), FALSE);

	return self->edit_entry != NULL;
}

static void
cal_component_widget_vadjustment_changed_cb (GtkAdjustment *adjustment,
					     gpointer user_data)
{
	ECalComponentWidget *self = user_data;
	GtkTextBuffer *buffer;

	if (!self->keep_cursor_visible || !GTK_IS_TEXT_VIEW (self->edit_entry))
		return;

	buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (self->edit_entry));
	gtk_text_view_scroll_mark_onscreen (GTK_TEXT_VIEW (self->edit_entry),
		gtk_text_buffer_get_insert (buffer));
}

static gboolean
cal_component_widget_edit_entry_user_input_cb (GtkWidget *widget,
					       GdkEvent *event,
					       gpointer user_data)
{
	ECalComponentWidget *self = user_data;

	self->keep_cursor_visible = FALSE;

	return GDK_EVENT_PROPAGATE;
}

static void
cal_component_widget_create_editor (ECalComponentWidget *self,
				    const gchar *text,
				    gint height)
{
	GtkStyleContext *style_context;
	GtkTextBuffer *buffer;

	if (self->lines > 1) {
		self->edit_entry = gtk_text_view_new ();
		g_object_set (self->edit_entry,
			"hexpand", TRUE,
			"halign", GTK_ALIGN_FILL,
			"vexpand", TRUE,
			"valign", GTK_ALIGN_FILL,
			"wrap-mode", GTK_WRAP_WORD_CHAR,
			"accepts-tab", FALSE,
			NULL);

		buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (self->edit_entry));
		g_signal_connect (buffer, "insert-text",
			G_CALLBACK (cal_component_widget_edit_buffer_insert_text_cb), self);
		e_spell_text_view_attach (GTK_TEXT_VIEW (self->edit_entry));
		gtk_text_buffer_set_text (buffer, text, -1);

		self->edit_container = gtk_scrolled_window_new (NULL, NULL);
		g_object_set (self->edit_container,
			"hexpand", TRUE,
			"halign", GTK_ALIGN_FILL,
			"vexpand", TRUE,
			"valign", GTK_ALIGN_FILL,
			"visible", TRUE,
			"hscrollbar-policy", GTK_POLICY_NEVER,
			"vscrollbar-policy", GTK_POLICY_EXTERNAL,
			"shadow-type", GTK_SHADOW_NONE,
			NULL);
		gtk_container_add (GTK_CONTAINER (self->edit_container), self->edit_entry);
	} else {
		self->edit_entry = e_spell_entry_new ();
		g_object_set (self->edit_entry,
			"hexpand", TRUE,
			"halign", GTK_ALIGN_FILL,
			"vexpand", FALSE,
			"valign", GTK_ALIGN_CENTER,
			"has-frame", FALSE,
			"width-chars", 1,
			NULL);

		gtk_entry_set_text (GTK_ENTRY (self->edit_entry), text);
		g_signal_connect (self->edit_entry, "activate",
			G_CALLBACK (cal_component_widget_edit_entry_activate_cb), self);

		self->edit_container = self->edit_entry;
	}

	g_object_set (self->edit_entry,
		"visible", TRUE,
		"margin-start", 2,
		"margin-end", 2,
		"margin-top", 2,
		"margin-bottom", 2,
		NULL);

	if (height > 4)
		gtk_widget_set_size_request (self->edit_container, -1, height - 4);

	style_context = gtk_widget_get_style_context (self->edit_entry);
	gtk_style_context_add_class (style_context, "etext");
	gtk_style_context_add_class (style_context, "etext-edit");
	gtk_style_context_add_provider (style_context,
		GTK_STYLE_PROVIDER (self->css_provider), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);

	g_signal_connect (self->edit_entry, "key-press-event",
		G_CALLBACK (cal_component_widget_edit_entry_key_press_cb), self);

	if (GTK_IS_TEXT_VIEW (self->edit_entry)) {
		GtkAdjustment *adjustment;

		self->keep_cursor_visible = TRUE;
		adjustment = gtk_scrolled_window_get_vadjustment (GTK_SCROLLED_WINDOW (self->edit_container));
		g_signal_connect (adjustment, "changed",
			G_CALLBACK (cal_component_widget_vadjustment_changed_cb), self);
		g_signal_connect (adjustment, "value-changed",
			G_CALLBACK (cal_component_widget_vadjustment_changed_cb), self);
		g_signal_connect (self->edit_entry, "button-press-event",
			G_CALLBACK (cal_component_widget_edit_entry_user_input_cb), self);
		g_signal_connect (self->edit_entry, "scroll-event",
			G_CALLBACK (cal_component_widget_edit_entry_user_input_cb), self);
	}
	g_signal_connect (self->edit_entry, "focus-out-event",
		G_CALLBACK (cal_component_widget_edit_entry_focus_out_cb), self);

	gtk_box_pack_start (GTK_BOX (self), self->edit_container, TRUE, TRUE, 0);
}

static gboolean
cal_component_widget_show_editor (ECalComponentWidget *self,
				  const gchar *text)
{
	GtkWidget *wd;
	gint height;

	if (e_cal_component_widget_is_editing (self))
		return TRUE;

	if (!self->editable || self->saving)
		return FALSE;

	gtk_widget_get_preferred_height_for_width (GTK_WIDGET (self), gtk_widget_get_allocated_width (GTK_WIDGET (self)), &height, NULL);
	gtk_widget_set_visible (self->text_label, FALSE);
	gtk_widget_set_visible (self->icons_box, FALSE);
	cal_component_widget_create_editor (self, text, height);

	cal_component_widget_update_transparent_class (self);

	for (wd = GTK_WIDGET (self); wd; wd = gtk_widget_get_parent (wd)) {
		gtk_widget_queue_resize (wd);
	}

	gtk_widget_grab_focus (self->edit_entry);

	return TRUE;
}

/**
 * e_cal_component_widget_begin_editing:
 * @self: an #ECalComponentWidget
 *
 * Turns the @self into direct editing of the component summary,
 * when the #ECalComponentWidget:editable is set. Does nothing
 * when the @self is already being edited.
 *
 * Returns: whether the @self is being edited, either because this call
 *    started it, or because it had already been so
 *
 * Since: 3.64
 **/
gboolean
e_cal_component_widget_begin_editing (ECalComponentWidget *self)
{
	ICalComponent *icomp;
	ICalProperty *prop;
	const gchar *summary;
	gboolean editing;

	g_return_val_if_fail (E_IS_CAL_COMPONENT_WIDGET (self), FALSE);

	if (e_cal_component_widget_is_editing (self))
		return TRUE;

	icomp = e_cal_component_get_icalcomponent (self->component);
	prop = e_cal_util_component_find_property_for_locale (icomp, I_CAL_SUMMARY_PROPERTY, NULL);
	summary = prop ? i_cal_property_get_summary (prop) : NULL;

	editing = cal_component_widget_show_editor (self, summary ? summary : "");

	g_clear_object (&prop);

	if (editing && GTK_IS_TEXT_VIEW (self->edit_entry)) {
		GtkTextBuffer *buffer;
		GtkTextIter end;

		buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (self->edit_entry));
		gtk_text_buffer_get_end_iter (buffer, &end);
		gtk_text_buffer_place_cursor (buffer, &end);
	} else if (editing) {
		gtk_editable_set_position (GTK_EDITABLE (self->edit_entry), -1);
	}

	return editing;
}

/**
 * e_cal_component_widget_begin_editing_with_key_event:
 * @self: an #ECalComponentWidget
 * @key_event: a #GdkEventKey to replay into the editor
 *
 * Like e_cal_component_widget_begin_editing(), but starts with an empty
 * summary and replays @key_event into the editor right after showing it,
 * so the editor ends up with whatever @key_event typed into it (the
 * pressed character, with the cursor right after it) instead of the
 * component's existing summary, selected.
 *
 * Returns: whether the @self is being edited, either because this call
 *    started it, or because it had already been so
 *
 * Since: 3.64
 **/
gboolean
e_cal_component_widget_begin_editing_with_key_event (ECalComponentWidget *self,
						     GdkEventKey *key_event)
{
	gboolean editing;

	g_return_val_if_fail (E_IS_CAL_COMPONENT_WIDGET (self), FALSE);

	if (e_cal_component_widget_is_editing (self))
		return TRUE;

	editing = cal_component_widget_show_editor (self, "");

	if (editing && key_event)
		gtk_widget_event (self->edit_entry, (GdkEvent *) key_event);

	return editing;
}

/**
 * e_cal_component_widget_cancel_editing:
 * @self: an #ECalComponentWidget
 *
 * Cancels any direct editing of the component summary the @self
 * currently shows, without saving the change. Does nothing when
 * the @self is not being edited.
 *
 * Since: 3.64
 **/
void
e_cal_component_widget_cancel_editing (ECalComponentWidget *self)
{
	g_return_if_fail (E_IS_CAL_COMPONENT_WIDGET (self));

	cal_component_widget_close_editor (self, TRUE);
}

/**
 * e_cal_component_widget_get_saving:
 * @self: an #ECalComponentWidget
 *
 * Returns: whether the @self represents a component which is currently
 *    being saved
 *
 * Since: 3.64
 **/
gboolean
e_cal_component_widget_get_saving (ECalComponentWidget *self)
{
	g_return_val_if_fail (E_IS_CAL_COMPONENT_WIDGET (self), FALSE);

	return self->saving;
}

typedef struct _SavingForComponentData {
	ECalClient *client;
	const gchar *uid;
	gchar *rid;
	gboolean value;
} SavingForComponentData;

static void
e_cal_component_widget_saving_for_component_cb (GtkWidget *child,
						gpointer user_data)
{
	SavingForComponentData *sd = user_data;

	if (E_IS_CAL_COMPONENT_WIDGET (child)) {
		ECalComponentWidget *widget = E_CAL_COMPONENT_WIDGET (child);
		ECalComponent *comp = e_cal_component_widget_get_component (widget);
		gchar *rid;

		if (e_cal_component_widget_get_client (widget) == sd->client &&
		    comp && g_strcmp0 (e_cal_component_get_uid (comp), sd->uid) == 0) {
			rid = e_cal_component_get_recurid_as_string (comp);

			if (g_strcmp0 (rid, sd->rid) == 0)
				e_cal_component_widget_set_saving (widget, sd->value);

			g_free (rid);
		}
	} else if (GTK_IS_CONTAINER (child)) {
		gtk_container_forall (GTK_CONTAINER (child), e_cal_component_widget_saving_for_component_cb, sd);
	}
}

/**
 * e_cal_component_widget_set_saving_for_component:
 * @root: a #GtkWidget to search in
 * @client: an #ECalClient
 * @comp: an #ECalComponent
 * @value: value to set
 *
 * Sets the saving state of all #ECalComponentWidget descendants of @root,
 * which represent the @comp from the @client.
 *
 * Since: 3.64
 **/
void
e_cal_component_widget_set_saving_for_component (GtkWidget *root,
						 ECalClient *client,
						 ECalComponent *comp,
						 gboolean value)
{
	SavingForComponentData sd;

	g_return_if_fail (GTK_IS_WIDGET (root));
	g_return_if_fail (E_IS_CAL_CLIENT (client));
	g_return_if_fail (E_IS_CAL_COMPONENT (comp));

	sd.client = client;
	sd.uid = e_cal_component_get_uid (comp);
	sd.rid = e_cal_component_get_recurid_as_string (comp);
	sd.value = value;

	e_cal_component_widget_saving_for_component_cb (root, &sd);

	g_free (sd.rid);
}

/**
 * e_cal_component_widget_set_saving:
 * @self: an #ECalComponentWidget
 * @value: value to set
 *
 * Sets whether the @self represents a component which is currently being
 * saved. Setting it cancels any ongoing direct editing of the @self.
 *
 * Since: 3.64
 **/
void
e_cal_component_widget_set_saving (ECalComponentWidget *self,
				   gboolean value)
{
	GtkStyleContext *style_context;

	g_return_if_fail (E_IS_CAL_COMPONENT_WIDGET (self));

	if ((!self->saving) == (!value))
		return;

	self->saving = value;

	if (value)
		e_cal_component_widget_cancel_editing (self);

	style_context = gtk_widget_get_style_context (GTK_WIDGET (self));

	if (value) {
		gtk_widget_set_visible (self->saving_spinner, TRUE);
		e_spinner_start (E_SPINNER (self->saving_spinner));
		gtk_style_context_add_class (style_context, "saving");
		g_object_set (self->text_label, "yalign", 0.5, NULL);
	} else {
		e_spinner_stop (E_SPINNER (self->saving_spinner));
		gtk_widget_set_visible (self->saving_spinner, FALSE);
		gtk_style_context_remove_class (style_context, "saving");
		g_object_set (self->text_label, "yalign", 0.0, NULL);
	}

	e_cal_component_widget_update (self);

	g_object_notify_by_pspec (G_OBJECT (self), properties[PROP_SAVING]);
}

/**
 * e_cal_component_widget_update:
 * @self: an #ECalComponentWidget
 *
 * Forces update of the @self content. It's for example when the component
 * it had been created with changed.
 *
 * Since: 3.58
 **/
void
e_cal_component_widget_update (ECalComponentWidget *self)
{
	gchar *str;

	g_return_if_fail (E_IS_CAL_COMPONENT_WIDGET (self));
	g_return_if_fail (E_IS_CAL_COMPONENT (self->component));

	e_cal_component_widget_update_styles (self);

	cal_component_widget_update_time_label (self);
	cal_component_widget_update_text_label (self);
	cal_component_widget_update_label_attributes (self);
	cal_component_widget_update_icons (self);

	str = cal_comp_util_dup_tooltip (self->component, self->client, self->registry, e_cal_client_get_default_timezone (self->client));
	gtk_widget_set_tooltip_markup (GTK_WIDGET (self), str);
	g_free (str);

	cal_component_widget_update_transparent_class (self);
}

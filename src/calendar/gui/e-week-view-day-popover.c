/*
 * SPDX-FileCopyrightText: (C) 2026 Red Hat (www.redhat.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "evolution-config.h"

#include <glib/gi18n-lib.h>
#include <gtk/gtk.h>

#include <libecal/libecal.h>

#include "e-util/e-util.h"
#include "e-calendar-view.h"
#include "e-cal-component-widget.h"
#include "comp-util.h"

#include "e-week-view-day-popover.h"

struct _EWeekViewDayPopover {
	GtkPopover parent;

	ESourceRegistry *registry;

	GtkWidget *listbox;
	GPtrArray *items; /* EWeekViewDayPopoverItem * */

	gboolean show_end_time;
	gboolean show_icons;
	gboolean with_transparency;

	time_t day_start;
	gboolean dnd_armed;
	gboolean dnd_started;
	gboolean dnd_keep_selection;
	gint dnd_press_x;
	gint dnd_press_y;
	GPtrArray *dnd_events; /* ECalendarViewDndEvent * */
};

static GtkTargetEntry dnd_target_table[] = {
	{ (gchar *) "application/x-e-calendar-event", 0, 0 }
};

enum {
	SIGNAL_SWITCH_TO_DAY_VIEW,
	SIGNAL_SELECTION_CHANGED,
	N_SIGNALS
};

static guint signals[N_SIGNALS] = { 0, };

enum {
	PROP_0,
	PROP_SHOW_END_TIME,
	PROP_SHOW_ICONS,
	PROP_WITH_TRANSPARENCY
};

G_DEFINE_TYPE (EWeekViewDayPopover, e_week_view_day_popover, GTK_TYPE_POPOVER)

void
e_week_view_day_popover_item_free (gpointer data)
{
	EWeekViewDayPopoverItem *item = data;

	if (!item)
		return;

	g_clear_object (&item->client);
	g_clear_object (&item->comp);
	g_free (item);
}

GtkWidget *
e_week_view_day_popover_new (GtkWidget *relative_to,
			     ESourceRegistry *registry)
{
	EWeekViewDayPopover *self;

	g_return_val_if_fail (GTK_IS_WIDGET (relative_to), NULL);
	g_return_val_if_fail (E_IS_SOURCE_REGISTRY (registry), NULL);

	self = g_object_new (E_TYPE_WEEK_VIEW_DAY_POPOVER,
		"relative-to", relative_to,
		NULL);
	self->registry = g_object_ref (registry);

	return GTK_WIDGET (self);
}

static gint
week_view_day_popover_item_compare (gconstpointer aa,
				    gconstpointer bb)
{
	EWeekViewDayPopoverItem *item_a = *(EWeekViewDayPopoverItem * const *) aa;
	EWeekViewDayPopoverItem *item_b = *(EWeekViewDayPopoverItem * const *) bb;
	ICalTimezone *zone_a, *zone_b;
	ECalComponentBagItem *bag_a, *bag_b;
	gboolean whole_day_a, whole_day_b;
	gint result;

	zone_a = e_cal_client_get_default_timezone (item_a->client);
	zone_b = e_cal_client_get_default_timezone (item_b->client);

	whole_day_a = cal_comp_util_is_whole_day (e_cal_component_get_icalcomponent (item_a->comp), zone_a, E_TIMEZONE_CACHE (item_a->client));
	whole_day_b = cal_comp_util_is_whole_day (e_cal_component_get_icalcomponent (item_b->comp), zone_b, E_TIMEZONE_CACHE (item_b->client));

	if (whole_day_a != whole_day_b)
		return whole_day_a ? -1 : 1;

	bag_a = e_cal_component_bag_item_new (item_a->client, item_a->comp, 0, FALSE, zone_a);
	bag_b = e_cal_component_bag_item_new (item_b->client, item_b->comp, 0, FALSE, zone_b);

	if (bag_a->start < bag_b->start)
		result = -1;
	else if (bag_a->start > bag_b->start)
		result = 1;
	else
		result = 0;

	e_cal_component_bag_item_free (bag_a);
	e_cal_component_bag_item_free (bag_b);

	return result;
}

static EWeekViewDayPopoverItem *
week_view_day_popover_item_at (EWeekViewDayPopover *self,
			       GtkListBoxRow *row)
{
	gint idx;

	if (!row)
		return NULL;

	idx = gtk_list_box_row_get_index (row);

	if (idx < 0 || (guint) idx >= self->items->len)
		return NULL;

	return g_ptr_array_index (self->items, idx);
}

static void
week_view_day_popover_row_activated_cb (GtkListBox *listbox,
					GtkListBoxRow *row,
					gpointer user_data)
{
	EWeekViewDayPopover *self = user_data;
	ECalendarView *cal_view;
	EWeekViewDayPopoverItem *item;

	item = week_view_day_popover_item_at (self, row);
	if (!item)
		return;

	gtk_widget_hide (GTK_WIDGET (self));

	cal_view = E_CALENDAR_VIEW (gtk_widget_get_ancestor (
		gtk_popover_get_relative_to (GTK_POPOVER (self)), E_TYPE_CALENDAR_VIEW));

	if (cal_view) {
		e_calendar_view_edit_appointment (
			cal_view, item->client,
			e_cal_component_get_icalcomponent (item->comp),
			EDIT_EVENT_AUTODETECT);
	}
}

static void
week_view_day_popover_selected_rows_changed_cb (GtkListBox *listbox,
						gpointer user_data)
{
	EWeekViewDayPopover *self = user_data;

	g_signal_emit (self, signals[SIGNAL_SELECTION_CHANGED], 0);
}

static void
week_view_day_popover_menu_destroy_cb (GtkWidget *menu,
				       gpointer user_data)
{
	GtkWidget *popover = user_data;

	/* Hiding only once the menu is actually destroyed (rather than on
	   "selection-done") proves the menu is really freed and not leaked. */
	gtk_widget_hide (popover);
}

static void
week_view_day_popover_request_context_menu (EWeekViewDayPopover *self,
					    GdkEvent *event)
{
	ECalendarView *cal_view;
	GtkWidget *menu;

	cal_view = E_CALENDAR_VIEW (gtk_widget_get_ancestor (
		gtk_popover_get_relative_to (GTK_POPOVER (self)), E_TYPE_CALENDAR_VIEW));

	if (!cal_view)
		return;

	menu = e_calendar_view_popup_event (cal_view, event);

	if (menu) {
		g_signal_connect_object (menu, "destroy",
			G_CALLBACK (week_view_day_popover_menu_destroy_cb), self, 0);
	}
}

static void
week_view_day_popover_dnd_event_free (gpointer ptr)
{
	ECalendarViewDndEvent *dnd_event = ptr;

	if (dnd_event) {
		g_clear_object (&dnd_event->client);
		g_clear_object (&dnd_event->comp);
		g_free (dnd_event);
	}
}

static void
week_view_day_popover_disarm_dnd (EWeekViewDayPopover *self)
{
	self->dnd_armed = FALSE;
	self->dnd_started = FALSE;
	self->dnd_keep_selection = FALSE;
	g_clear_pointer (&self->dnd_events, g_ptr_array_unref);
}

static GPtrArray *
week_view_day_popover_collect_dnd_events (EWeekViewDayPopover *self)
{
	GPtrArray *events;
	GList *rows, *link;

	events = g_ptr_array_new_with_free_func (week_view_day_popover_dnd_event_free);
	rows = gtk_list_box_get_selected_rows (GTK_LIST_BOX (self->listbox));

	for (link = rows; link; link = g_list_next (link)) {
		EWeekViewDayPopoverItem *item = week_view_day_popover_item_at (self, link->data);
		ECalendarViewDndEvent *dnd_event;

		if (!item)
			continue;

		dnd_event = g_new0 (ECalendarViewDndEvent, 1);
		dnd_event->client = g_object_ref (item->client);
		dnd_event->comp = g_object_ref (item->comp);

		g_ptr_array_add (events, dnd_event);
	}

	g_list_free (rows);

	return events;
}

static ECalClient *
week_view_day_popover_dnd_get_common_client (GPtrArray *events)
{
	ECalClient *common_client = NULL;
	guint ii;

	for (ii = 0; ii < events->len; ii++) {
		ECalendarViewDndEvent *dnd_event = g_ptr_array_index (events, ii);

		if (!common_client)
			common_client = dnd_event->client;
		else if (common_client != dnd_event->client)
			return NULL;
	}

	return common_client;
}

static gboolean
week_view_day_popover_listbox_button_press_cb (GtkWidget *widget,
					       GdkEventButton *event,
					       gpointer user_data)
{
	EWeekViewDayPopover *self = user_data;
	GtkListBox *listbox = GTK_LIST_BOX (widget);
	GtkListBoxRow *row;

	if (event->type == GDK_BUTTON_PRESS && event->button == GDK_BUTTON_PRIMARY) {
		week_view_day_popover_disarm_dnd (self);

		row = gtk_list_box_get_row_at_y (listbox, (gint) event->y);
		if (!row)
			return GDK_EVENT_PROPAGATE;

		self->dnd_armed = TRUE;
		self->dnd_press_x = (gint) event->x;
		self->dnd_press_y = (gint) event->y;

		if (gtk_list_box_row_is_selected (row) &&
		    !(event->state & (GDK_CONTROL_MASK | GDK_SHIFT_MASK))) {
			GList *rows = gtk_list_box_get_selected_rows (listbox);
			gboolean multiple = rows && rows->next;

			g_list_free (rows);

			if (multiple) {
				self->dnd_keep_selection = TRUE;
				return GDK_EVENT_STOP;
			}
		}

		return GDK_EVENT_PROPAGATE;
	}

	if (event->type != GDK_BUTTON_PRESS || !gdk_event_triggers_context_menu ((GdkEvent *) event))
		return GDK_EVENT_PROPAGATE;

	row = gtk_list_box_get_row_at_y (listbox, (gint) event->y);
	if (!row)
		return GDK_EVENT_PROPAGATE;

	if (!gtk_list_box_row_is_selected (row)) {
		gtk_list_box_unselect_all (listbox);
		gtk_list_box_select_row (listbox, row);
	}

	week_view_day_popover_request_context_menu (self, (GdkEvent *) event);

	return GDK_EVENT_STOP;
}

static gboolean
week_view_day_popover_listbox_button_release_cb (GtkWidget *widget,
						 GdkEventButton *event,
						 gpointer user_data)
{
	EWeekViewDayPopover *self = user_data;
	GtkListBoxRow *row;

	if (event->button != GDK_BUTTON_PRIMARY)
		return GDK_EVENT_PROPAGATE;

	if (self->dnd_keep_selection && !self->dnd_started) {
		row = gtk_list_box_get_row_at_y (GTK_LIST_BOX (widget), (gint) event->y);

		if (row) {
			gtk_list_box_unselect_all (GTK_LIST_BOX (widget));
			gtk_list_box_select_row (GTK_LIST_BOX (widget), row);
		}
	}

	week_view_day_popover_disarm_dnd (self);

	return GDK_EVENT_PROPAGATE;
}

static void
week_view_day_popover_begin_dnd (EWeekViewDayPopover *self,
				 GtkWidget *widget,
				 GdkEventMotion *event)
{
	ECalendarView *cal_view;
	GtkTargetList *target_list;
	GdkDragAction actions = GDK_ACTION_COPY | GDK_ACTION_MOVE;
	guint ii;

	self->dnd_armed = FALSE;

	cal_view = E_CALENDAR_VIEW (gtk_widget_get_ancestor (
		gtk_popover_get_relative_to (GTK_POPOVER (self)), E_TYPE_CALENDAR_VIEW));

	if (!cal_view || !e_calendar_view_get_allow_event_dnd (cal_view))
		return;

	g_clear_pointer (&self->dnd_events, g_ptr_array_unref);
	self->dnd_events = week_view_day_popover_collect_dnd_events (self);

	if (self->dnd_events->len == 0) {
		g_clear_pointer (&self->dnd_events, g_ptr_array_unref);
		return;
	}

	for (ii = 0; ii < self->dnd_events->len; ii++) {
		ECalendarViewDndEvent *dnd_event = g_ptr_array_index (self->dnd_events, ii);

		if (e_client_is_readonly (E_CLIENT (dnd_event->client)))
			actions = GDK_ACTION_COPY;
	}

	self->dnd_started = TRUE;

	target_list = gtk_target_list_new (dnd_target_table, G_N_ELEMENTS (dnd_target_table));

	if (week_view_day_popover_dnd_get_common_client (self->dnd_events))
		e_target_list_add_calendar_targets (target_list, 1);

	e_calendar_view_dnd_session_begin_from_popover (cal_view, self->dnd_events, self->day_start);

	gtk_drag_begin_with_coordinates (widget, target_list, actions, 1, (GdkEvent *) event, -1, -1);

	gtk_target_list_unref (target_list);

	gtk_popover_set_modal (GTK_POPOVER (self), FALSE);
}

static gboolean
week_view_day_popover_listbox_motion_notify_cb (GtkWidget *widget,
						GdkEventMotion *event,
						gpointer user_data)
{
	EWeekViewDayPopover *self = user_data;

	if (!self->dnd_armed || self->dnd_started)
		return GDK_EVENT_PROPAGATE;

	if (!(event->state & GDK_BUTTON1_MASK)) {
		week_view_day_popover_disarm_dnd (self);
		return GDK_EVENT_PROPAGATE;
	}

	if (!gtk_drag_check_threshold (widget, self->dnd_press_x, self->dnd_press_y, (gint) event->x, (gint) event->y))
		return GDK_EVENT_PROPAGATE;

	week_view_day_popover_begin_dnd (self, widget, event);

	return GDK_EVENT_STOP;
}

static void
week_view_day_popover_listbox_drag_data_get_cb (GtkWidget *widget,
						GdkDragContext *context,
						GtkSelectionData *selection_data,
						guint info,
						guint drag_time,
						gpointer user_data)
{
	EWeekViewDayPopover *self = user_data;
	ECalClient *client;
	ICalComponent *vcal;
	gchar *comp_str;
	guint ii;

	if (info != 1 || !self->dnd_events || self->dnd_events->len == 0)
		return;

	client = week_view_day_popover_dnd_get_common_client (self->dnd_events);
	if (!client)
		return;

	vcal = e_cal_util_new_top_level ();

	for (ii = 0; ii < self->dnd_events->len; ii++) {
		ECalendarViewDndEvent *dnd_event = g_ptr_array_index (self->dnd_events, ii);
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

static void
week_view_day_popover_listbox_drag_end_cb (GtkWidget *widget,
					   GdkDragContext *context,
					   gpointer user_data)
{
	EWeekViewDayPopover *self = user_data;
	GtkWidget *relative_to = gtk_popover_get_relative_to (GTK_POPOVER (self));
	ECalendarView *cal_view = NULL;

	if (relative_to)
		cal_view = E_CALENDAR_VIEW (gtk_widget_get_ancestor (relative_to, E_TYPE_CALENDAR_VIEW));

	if (cal_view)
		e_calendar_view_dnd_session_end_from_popover (cal_view);

	week_view_day_popover_disarm_dnd (self);

	gtk_popover_set_modal (GTK_POPOVER (self), TRUE);
	gtk_widget_hide (GTK_WIDGET (self));
}

static gboolean
week_view_day_popover_row_popup_menu_cb (GtkWidget *widget,
					 gpointer user_data)
{
	EWeekViewDayPopover *self = user_data;

	week_view_day_popover_request_context_menu (self, NULL);

	return TRUE;
}

static void
week_view_day_popover_switch_to_day_view_clicked_cb (GtkButton *button,
						     gpointer user_data)
{
	EWeekViewDayPopover *self = user_data;

	gtk_widget_hide (GTK_WIDGET (self));

	g_signal_emit (self, signals[SIGNAL_SWITCH_TO_DAY_VIEW], 0);
}

void
e_week_view_day_popover_popup (EWeekViewDayPopover *self,
			       const gchar *day_label,
			       time_t day_start,
			       GPtrArray *items)
{
	GtkWidget *old_child;
	GtkWidget *box;
	GtkWidget *label;
	GtkWidget *scrolled_window;
	GtkWidget *day_view_button;
	guint ii;

	g_return_if_fail (E_IS_WEEK_VIEW_DAY_POPOVER (self));
	g_return_if_fail (items != NULL);

	week_view_day_popover_disarm_dnd (self);

	g_clear_pointer (&self->items, g_ptr_array_unref);
	self->items = items;
	self->day_start = day_start;

	g_ptr_array_sort (self->items, week_view_day_popover_item_compare);

	old_child = gtk_bin_get_child (GTK_BIN (self));
	if (old_child)
		gtk_widget_destroy (old_child);

	box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
	g_object_set (box, "visible", TRUE, NULL);

	label = gtk_label_new (day_label);
	g_object_set (label,
		"visible", TRUE,
		"xalign", 0.0,
		"margin", 6,
		NULL);
	gtk_style_context_add_class (gtk_widget_get_style_context (label), "heading");

	scrolled_window = gtk_scrolled_window_new (NULL, NULL);
	g_object_set (scrolled_window,
		"visible", TRUE,
		"hscrollbar-policy", GTK_POLICY_NEVER,
		"vscrollbar-policy", GTK_POLICY_AUTOMATIC,
		"propagate-natural-height", TRUE,
		"propagate-natural-width", TRUE,
		"min-content-width", 320,
		"max-content-height", 400,
		"width-request", 320,
		NULL);

	self->listbox = gtk_list_box_new ();
	g_object_set (self->listbox, "visible", TRUE, NULL);
	gtk_list_box_set_selection_mode (GTK_LIST_BOX (self->listbox), GTK_SELECTION_MULTIPLE);
	gtk_list_box_set_activate_on_single_click (GTK_LIST_BOX (self->listbox), FALSE);
	g_signal_connect (self->listbox, "row-activated", G_CALLBACK (week_view_day_popover_row_activated_cb), self);
	g_signal_connect (self->listbox, "selected-rows-changed", G_CALLBACK (week_view_day_popover_selected_rows_changed_cb), self);
	gtk_widget_add_events (self->listbox, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_BUTTON_MOTION_MASK);
	g_signal_connect (self->listbox, "button-press-event", G_CALLBACK (week_view_day_popover_listbox_button_press_cb), self);
	g_signal_connect (self->listbox, "button-release-event", G_CALLBACK (week_view_day_popover_listbox_button_release_cb), self);
	g_signal_connect (self->listbox, "motion-notify-event", G_CALLBACK (week_view_day_popover_listbox_motion_notify_cb), self);
	g_signal_connect (self->listbox, "drag-data-get", G_CALLBACK (week_view_day_popover_listbox_drag_data_get_cb), self);
	g_signal_connect (self->listbox, "drag-end", G_CALLBACK (week_view_day_popover_listbox_drag_end_cb), self);

	for (ii = 0; ii < self->items->len; ii++) {
		EWeekViewDayPopoverItem *item = g_ptr_array_index (self->items, ii);
		GtkWidget *comp_widget;
		GtkWidget *row;
		ICalTimezone *zone;
		gboolean is_whole_day;

		zone = e_cal_client_get_default_timezone (item->client);
		is_whole_day = cal_comp_util_is_whole_day (e_cal_component_get_icalcomponent (item->comp), zone, E_TIMEZONE_CACHE (item->client));

		comp_widget = e_cal_component_widget_new (item->client, item->comp, self->registry);
		e_cal_component_widget_set_time_visible (E_CAL_COMPONENT_WIDGET (comp_widget), !is_whole_day);
		e_binding_bind_property (self, "show-end-time", comp_widget, "show-end-time", G_BINDING_SYNC_CREATE);
		e_binding_bind_property (self, "show-icons", comp_widget, "show-icons", G_BINDING_SYNC_CREATE);
		e_binding_bind_property (self, "with-transparency", comp_widget, "with-transparency", G_BINDING_SYNC_CREATE);
		e_cal_component_widget_set_max_lines (E_CAL_COMPONENT_WIDGET (comp_widget), 3);
		gtk_widget_set_visible (comp_widget, TRUE);

		gtk_list_box_insert (GTK_LIST_BOX (self->listbox), comp_widget, -1);

		row = GTK_WIDGET (gtk_list_box_get_row_at_index (GTK_LIST_BOX (self->listbox), ii));
		g_signal_connect (row, "popup-menu", G_CALLBACK (week_view_day_popover_row_popup_menu_cb), self);
	}

	if (self->items->len > 0) {
		gtk_list_box_select_row (GTK_LIST_BOX (self->listbox),
			gtk_list_box_get_row_at_index (GTK_LIST_BOX (self->listbox), 0));
	}

	gtk_container_add (GTK_CONTAINER (scrolled_window), self->listbox);

	day_view_button = gtk_button_new_with_mnemonic (_("Switch to _Day view"));
	g_object_set (day_view_button, "visible", TRUE, NULL);
	g_signal_connect (day_view_button, "clicked",
		G_CALLBACK (week_view_day_popover_switch_to_day_view_clicked_cb), self);

	gtk_container_add (GTK_CONTAINER (box), label);
	gtk_container_add (GTK_CONTAINER (box), gtk_separator_new (GTK_ORIENTATION_HORIZONTAL));
	gtk_container_add (GTK_CONTAINER (box), scrolled_window);
	gtk_container_add (GTK_CONTAINER (box), gtk_separator_new (GTK_ORIENTATION_HORIZONTAL));
	gtk_container_add (GTK_CONTAINER (box), day_view_button);

	gtk_container_add (GTK_CONTAINER (self), box);

	gtk_popover_popup (GTK_POPOVER (self));
}

GHashTable *
e_week_view_day_popover_dup_selected_events (EWeekViewDayPopover *self)
{
	GHashTable *selected;
	GList *rows, *link;

	g_return_val_if_fail (E_IS_WEEK_VIEW_DAY_POPOVER (self), NULL);

	selected = g_hash_table_new_full (e_calendar_view_selection_data_hash,
		e_calendar_view_selection_data_equal, e_calendar_view_selection_data_free, NULL);

	if (!self->listbox)
		return selected;

	rows = gtk_list_box_get_selected_rows (GTK_LIST_BOX (self->listbox));

	for (link = rows; link; link = g_list_next (link)) {
		EWeekViewDayPopoverItem *item = week_view_day_popover_item_at (self, link->data);
		ECalendarViewSelectionData *sel_data;

		if (!item)
			continue;

		sel_data = e_calendar_view_selection_data_new (item->client, e_cal_component_get_icalcomponent (item->comp));

		g_hash_table_replace (selected, sel_data, NULL);
	}

	g_list_free (rows);

	return selected;
}

static void
e_week_view_day_popover_set_property (GObject *object,
                                      guint prop_id,
                                      const GValue *value,
                                      GParamSpec *pspec)
{
	EWeekViewDayPopover *self = E_WEEK_VIEW_DAY_POPOVER (object);

	switch (prop_id) {
	case PROP_SHOW_END_TIME:
		if (!self->show_end_time != !g_value_get_boolean (value)) {
			self->show_end_time = g_value_get_boolean (value);
			g_object_notify (object, "show-end-time");
		}
		break;
	case PROP_SHOW_ICONS:
		if (!self->show_icons != !g_value_get_boolean (value)) {
			self->show_icons = g_value_get_boolean (value);
			g_object_notify (object, "show-icons");
		}
		break;
	case PROP_WITH_TRANSPARENCY:
		if (!self->with_transparency != !g_value_get_boolean (value)) {
			self->with_transparency = g_value_get_boolean (value);
			g_object_notify (object, "with-transparency");
		}
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
		break;
	}
}

static void
e_week_view_day_popover_get_property (GObject *object,
                                      guint prop_id,
                                      GValue *value,
                                      GParamSpec *pspec)
{
	EWeekViewDayPopover *self = E_WEEK_VIEW_DAY_POPOVER (object);

	switch (prop_id) {
	case PROP_SHOW_END_TIME:
		g_value_set_boolean (value, self->show_end_time);
		break;
	case PROP_SHOW_ICONS:
		g_value_set_boolean (value, self->show_icons);
		break;
	case PROP_WITH_TRANSPARENCY:
		g_value_set_boolean (value, self->with_transparency);
		break;
	default:
		G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
		break;
	}
}

static void
e_week_view_day_popover_dispose (GObject *object)
{
	EWeekViewDayPopover *self = E_WEEK_VIEW_DAY_POPOVER (object);

	g_clear_pointer (&self->items, g_ptr_array_unref);
	g_clear_pointer (&self->dnd_events, g_ptr_array_unref);
	g_clear_object (&self->registry);

	G_OBJECT_CLASS (e_week_view_day_popover_parent_class)->dispose (object);
}

static void
e_week_view_day_popover_class_init (EWeekViewDayPopoverClass *klass)
{
	GObjectClass *object_class;

	object_class = G_OBJECT_CLASS (klass);
	object_class->set_property = e_week_view_day_popover_set_property;
	object_class->get_property = e_week_view_day_popover_get_property;
	object_class->dispose = e_week_view_day_popover_dispose;

	g_object_class_install_property (object_class, PROP_SHOW_END_TIME,
		g_param_spec_boolean ("show-end-time", NULL, NULL, FALSE,
			G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));

	g_object_class_install_property (object_class, PROP_SHOW_ICONS,
		g_param_spec_boolean ("show-icons", NULL, NULL, FALSE,
			G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));

	g_object_class_install_property (object_class, PROP_WITH_TRANSPARENCY,
		g_param_spec_boolean ("with-transparency", NULL, NULL, TRUE,
			G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));

	signals[SIGNAL_SWITCH_TO_DAY_VIEW] = g_signal_new (
		"switch-to-day-view",
		G_TYPE_FROM_CLASS (klass),
		G_SIGNAL_RUN_LAST,
		0, NULL, NULL,
		g_cclosure_marshal_VOID__VOID,
		G_TYPE_NONE, 0);

	signals[SIGNAL_SELECTION_CHANGED] = g_signal_new (
		"selection-changed",
		G_TYPE_FROM_CLASS (klass),
		G_SIGNAL_RUN_LAST,
		0, NULL, NULL,
		g_cclosure_marshal_VOID__VOID,
		G_TYPE_NONE, 0);
}

static void
e_week_view_day_popover_init (EWeekViewDayPopover *self)
{
	self->with_transparency = TRUE;
}

/*
 * SPDX-FileCopyrightText: (C) 2026 Red Hat (www.redhat.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "evolution-config.h"

#include <gtk/gtk.h>

#include "e-cal-view-tween.h"

#define TWEEN_DATA_KEY "e-cal-view-tween-data"

/**
 * SECTION: e-cal-view-tween
 * @include: calendar/gui/e-cal-view-tween.h
 * @short_description: a frame-clock driven value animation for calendar views
 *
 * Runs at most one animation per widget, interpolating a value from
 * one number to another with an ease-out curve. When the widget's
 * GtkSettings:gtk-enable-animations is %FALSE, the final value is
 * delivered immediately and synchronously.
 *
 * Since: 3.64
 **/

typedef struct _TweenData {
	GtkWidget *widget;
	guint tick_id;
	gint64 start_time;
	gint64 duration_us;
	gdouble from_value;
	gdouble to_value;
	ECalViewTweenStepFunc step_func;
	ECalViewTweenDoneFunc done_func;
	gpointer user_data;
} TweenData;

static void
tween_data_free (gpointer ptr)
{
	TweenData *td = ptr;

	if (td->tick_id)
		gtk_widget_remove_tick_callback (td->widget, td->tick_id);

	g_free (td);
}

static gboolean
tween_tick_cb (GtkWidget *widget,
	       GdkFrameClock *frame_clock,
	       gpointer user_data)
{
	TweenData *td = user_data;
	ECalViewTweenStepFunc step_func;
	ECalViewTweenDoneFunc done_func;
	gpointer data;
	gdouble progress, eased, value;
	gint64 now;

	now = gdk_frame_clock_get_frame_time (frame_clock);
	progress = (gdouble) (now - td->start_time) / (gdouble) td->duration_us;

	if (progress >= 1.0) {
		step_func = td->step_func;
		done_func = td->done_func;
		data = td->user_data;
		value = td->to_value;

		td->tick_id = 0;
		g_object_set_data (G_OBJECT (widget), TWEEN_DATA_KEY, NULL);

		if (step_func)
			step_func (value, data);

		if (done_func)
			done_func (data);

		return G_SOURCE_REMOVE;
	}

	if (progress < 0.0)
		progress = 0.0;

	eased = 1.0 - (1.0 - progress) * (1.0 - progress);
	value = td->from_value + (td->to_value - td->from_value) * eased;

	if (td->step_func)
		td->step_func (value, td->user_data);

	return G_SOURCE_CONTINUE;
}

gboolean
e_cal_view_tween_animations_enabled (GtkWidget *widget)
{
	GtkSettings *settings;
	gboolean enabled = FALSE;

	g_return_val_if_fail (GTK_IS_WIDGET (widget), FALSE);

	settings = gtk_widget_get_settings (widget);

	if (settings)
		g_object_get (settings, "gtk-enable-animations", &enabled, NULL);

	return enabled && gtk_widget_get_mapped (widget);
}

/**
 * e_cal_view_tween_start:
 * @widget: the widget whose frame clock drives the animation
 * @from_value: the starting value
 * @to_value: the final value
 * @duration_ms: the animation duration, in milliseconds
 * @step_func: (nullable): called with each interpolated value
 * @done_func: (nullable): called once after the final value was delivered
 * @user_data: user data for both callbacks
 *
 * Starts a new animation on @widget, cancelling any running one without
 * calling its @done_func.
 *
 * Since: 3.64
 **/
void
e_cal_view_tween_start (GtkWidget *widget,
			gdouble from_value,
			gdouble to_value,
			guint duration_ms,
			ECalViewTweenStepFunc step_func,
			ECalViewTweenDoneFunc done_func,
			gpointer user_data)
{
	TweenData *td;
	GdkFrameClock *frame_clock;

	g_return_if_fail (GTK_IS_WIDGET (widget));

	e_cal_view_tween_cancel (widget);

	frame_clock = gtk_widget_get_frame_clock (widget);

	if (!duration_ms || !frame_clock || !e_cal_view_tween_animations_enabled (widget)) {
		if (step_func)
			step_func (to_value, user_data);

		if (done_func)
			done_func (user_data);

		return;
	}

	td = g_new0 (TweenData, 1);
	td->widget = widget;
	td->start_time = gdk_frame_clock_get_frame_time (frame_clock);
	td->duration_us = ((gint64) duration_ms) * 1000;
	td->from_value = from_value;
	td->to_value = to_value;
	td->step_func = step_func;
	td->done_func = done_func;
	td->user_data = user_data;

	g_object_set_data_full (G_OBJECT (widget), TWEEN_DATA_KEY, td, tween_data_free);

	td->tick_id = gtk_widget_add_tick_callback (widget, tween_tick_cb, td, NULL);

	if (step_func)
		step_func (from_value, user_data);
}

gboolean
e_cal_view_tween_is_running (GtkWidget *widget)
{
	g_return_val_if_fail (GTK_IS_WIDGET (widget), FALSE);

	return g_object_get_data (G_OBJECT (widget), TWEEN_DATA_KEY) != NULL;
}

void
e_cal_view_tween_cancel (GtkWidget *widget)
{
	g_return_if_fail (GTK_IS_WIDGET (widget));

	g_object_set_data (G_OBJECT (widget), TWEEN_DATA_KEY, NULL);
}

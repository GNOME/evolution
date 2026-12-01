/*
 * SPDX-FileCopyrightText: (C) 2026 Red Hat (www.redhat.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "evolution-config.h"

#include <gtk/gtk.h>

#include "e-cal-view-tween.h"

#include "e-cal-view-slider.h"

#define SLIDE_MIN_DURATION_MS 160
#define SLIDE_EXTRA_DURATION_MS 240

/**
 * SECTION: e-cal-view-slider
 * @include: calendar/gui/e-cal-view-slider.h
 * @short_description: a single-child container sliding between two contents
 *
 * The #ECalViewSlider holds the live content of a calendar view. Call
 * e_cal_view_slider_prepare() before the content changes to capture
 * its current look, then e_cal_view_slider_run() after the change. The
 * slider then captures the new look after its first paint and moves both
 * images together as one strip in an overlay window, while the live
 * content stays untouched underneath.
 *
 * Since: 3.64
 **/

struct _ECalViewSlider {
	GtkBin parent;

	GtkOrientation orientation;
	cairo_surface_t *snapshot;
	cairo_surface_t *incoming;
	GdkWindow *overlay_window;
	gboolean pending;
	gboolean sliding;
	gdouble progress;
	gint direction;
	gdouble fraction;
};

enum {
	FINISHED,
	LAST_SIGNAL
};

static guint signals[LAST_SIGNAL];

G_DEFINE_TYPE (ECalViewSlider, e_cal_view_slider, GTK_TYPE_BIN)

static gint
slider_get_shift (ECalViewSlider *self)
{
	GtkWidget *widget = GTK_WIDGET (self);
	gint size;

	if (self->orientation == GTK_ORIENTATION_VERTICAL)
		size = gtk_widget_get_allocated_height (widget);
	else
		size = gtk_widget_get_allocated_width (widget);

	return (gint) (size * self->fraction + 0.5);
}

static void
slider_update_overlay (ECalViewSlider *self)
{
	GtkWidget *widget = GTK_WIDGET (self);

	if (!self->overlay_window)
		return;

	if (!self->sliding || !self->snapshot || !self->incoming) {
		gdk_window_hide (self->overlay_window);
		return;
	}

	gdk_window_move_resize (self->overlay_window, 0, 0,
		gtk_widget_get_allocated_width (widget), gtk_widget_get_allocated_height (widget));
	gdk_window_show (self->overlay_window);
	gdk_window_raise (self->overlay_window);
	gdk_window_invalidate_rect (self->overlay_window, NULL, FALSE);
}

static void
slider_paint_strips (ECalViewSlider *self,
		     cairo_t *cr)
{
	gint width, height, shift, old_offset, new_offset, gap;

	width = gtk_widget_get_allocated_width (GTK_WIDGET (self));
	height = gtk_widget_get_allocated_height (GTK_WIDGET (self));

	cairo_save (cr);
	cairo_rectangle (cr, 0, 0, width, height);
	cairo_clip (cr);

	shift = slider_get_shift (self);
	old_offset = (gint) (-self->direction * shift * self->progress);
	new_offset = old_offset + self->direction * shift;
	gap = (gint) (shift * self->progress);

	if (gap > 0) {
		cairo_save (cr);

		if (self->orientation == GTK_ORIENTATION_VERTICAL) {
			if (self->direction > 0)
				cairo_rectangle (cr, 0, height - gap, width, gap);
			else
				cairo_rectangle (cr, 0, 0, width, gap);
		} else {
			if (self->direction > 0)
				cairo_rectangle (cr, width - gap, 0, gap, height);
			else
				cairo_rectangle (cr, 0, 0, gap, height);
		}

		cairo_clip (cr);

		if (self->orientation == GTK_ORIENTATION_VERTICAL)
			cairo_set_source_surface (cr, self->incoming, 0, new_offset);
		else
			cairo_set_source_surface (cr, self->incoming, new_offset, 0);

		cairo_paint (cr);

		cairo_restore (cr);
	}

	if (self->orientation == GTK_ORIENTATION_VERTICAL)
		cairo_set_source_surface (cr, self->snapshot, 0, old_offset);
	else
		cairo_set_source_surface (cr, self->snapshot, old_offset, 0);

	cairo_paint (cr);

	cairo_restore (cr);
}

static void
slider_finish (ECalViewSlider *self)
{
	self->pending = FALSE;
	self->sliding = FALSE;
	self->progress = 1.0;
	g_clear_pointer (&self->snapshot, cairo_surface_destroy);
	g_clear_pointer (&self->incoming, cairo_surface_destroy);

	slider_update_overlay (self);

	gtk_widget_queue_draw (GTK_WIDGET (self));

	g_signal_emit (self, signals[FINISHED], 0);
}

static void
slider_step_cb (gdouble value,
		gpointer user_data)
{
	ECalViewSlider *self = user_data;

	self->progress = value;

	slider_update_overlay (self);
}

static void
slider_done_cb (gpointer user_data)
{
	slider_finish (user_data);
}

static void
slider_start_sliding (ECalViewSlider *self)
{
	self->pending = FALSE;
	self->sliding = TRUE;
	self->progress = 0.0;

	e_cal_view_tween_start (GTK_WIDGET (self), 0.0, 1.0,
		SLIDE_MIN_DURATION_MS + (guint) (SLIDE_EXTRA_DURATION_MS * self->fraction),
		slider_step_cb, slider_done_cb, self);
}

static void
slider_realize (GtkWidget *widget)
{
	ECalViewSlider *self = E_CAL_VIEW_SLIDER (widget);
	GdkWindowAttr attributes;
	GdkWindow *window;
	GtkAllocation allocation;

	gtk_widget_get_allocation (widget, &allocation);
	gtk_widget_set_realized (widget, TRUE);

	attributes.window_type = GDK_WINDOW_CHILD;
	attributes.x = allocation.x;
	attributes.y = allocation.y;
	attributes.width = allocation.width;
	attributes.height = allocation.height;
	attributes.wclass = GDK_INPUT_OUTPUT;
	attributes.visual = gtk_widget_get_visual (widget);
	attributes.event_mask = gtk_widget_get_events (widget) | GDK_EXPOSURE_MASK;

	window = gdk_window_new (gtk_widget_get_parent_window (widget), &attributes,
		GDK_WA_X | GDK_WA_Y | GDK_WA_VISUAL);

	gtk_widget_register_window (widget, window);
	gtk_widget_set_window (widget, window);

	attributes.x = 0;
	attributes.y = 0;
	attributes.width = 1;
	attributes.height = 1;
	attributes.event_mask = GDK_EXPOSURE_MASK;

	self->overlay_window = gdk_window_new (window, &attributes, GDK_WA_X | GDK_WA_Y | GDK_WA_VISUAL);
	gtk_widget_register_window (widget, self->overlay_window);
}

static void
slider_unrealize (GtkWidget *widget)
{
	ECalViewSlider *self = E_CAL_VIEW_SLIDER (widget);

	if (self->overlay_window) {
		gtk_widget_unregister_window (widget, self->overlay_window);
		gdk_window_destroy (self->overlay_window);
		self->overlay_window = NULL;
	}

	GTK_WIDGET_CLASS (e_cal_view_slider_parent_class)->unrealize (widget);
}

static void
slider_unmap (GtkWidget *widget)
{
	ECalViewSlider *self = E_CAL_VIEW_SLIDER (widget);

	e_cal_view_tween_cancel (widget);

	if (self->pending || self->sliding)
		slider_finish (self);

	GTK_WIDGET_CLASS (e_cal_view_slider_parent_class)->unmap (widget);
}

static void
slider_get_preferred_width (GtkWidget *widget,
			    gint *minimum,
			    gint *natural)
{
	GtkWidget *child = gtk_bin_get_child (GTK_BIN (widget));

	*minimum = 0;
	*natural = 0;

	if (child && gtk_widget_get_visible (child))
		gtk_widget_get_preferred_width (child, minimum, natural);
}

static void
slider_get_preferred_height (GtkWidget *widget,
			     gint *minimum,
			     gint *natural)
{
	GtkWidget *child = gtk_bin_get_child (GTK_BIN (widget));

	*minimum = 0;
	*natural = 0;

	if (child && gtk_widget_get_visible (child))
		gtk_widget_get_preferred_height (child, minimum, natural);
}

static void
slider_get_preferred_height_for_width (GtkWidget *widget,
				       gint width,
				       gint *minimum,
				       gint *natural)
{
	GtkWidget *child = gtk_bin_get_child (GTK_BIN (widget));

	*minimum = 0;
	*natural = 0;

	if (child && gtk_widget_get_visible (child))
		gtk_widget_get_preferred_height_for_width (child, width, minimum, natural);
}

static void
slider_get_preferred_width_for_height (GtkWidget *widget,
				       gint height,
				       gint *minimum,
				       gint *natural)
{
	GtkWidget *child = gtk_bin_get_child (GTK_BIN (widget));

	*minimum = 0;
	*natural = 0;

	if (child && gtk_widget_get_visible (child))
		gtk_widget_get_preferred_width_for_height (child, height, minimum, natural);
}

static void
slider_size_allocate (GtkWidget *widget,
		      GtkAllocation *allocation)
{
	ECalViewSlider *self = E_CAL_VIEW_SLIDER (widget);
	GtkWidget *child;
	GtkAllocation child_allocation;

	gtk_widget_set_allocation (widget, allocation);

	if (gtk_widget_get_realized (widget))
		gdk_window_move_resize (gtk_widget_get_window (widget),
			allocation->x, allocation->y, allocation->width, allocation->height);

	slider_update_overlay (self);

	child = gtk_bin_get_child (GTK_BIN (widget));

	if (!child || !gtk_widget_get_visible (child))
		return;

	child_allocation.x = 0;
	child_allocation.y = 0;
	child_allocation.width = allocation->width;
	child_allocation.height = allocation->height;

	gtk_widget_size_allocate (child, &child_allocation);
}

static cairo_surface_t *
slider_capture (ECalViewSlider *self)
{
	GtkWidget *widget = GTK_WIDGET (self);
	cairo_surface_t *surface;
	cairo_t *frame_cr;
	gint width, height;

	width = gtk_widget_get_allocated_width (widget);
	height = gtk_widget_get_allocated_height (widget);

	if (width <= 1 || height <= 1)
		return NULL;

	surface = gdk_window_create_similar_image_surface (gtk_widget_get_window (widget),
		CAIRO_FORMAT_ARGB32, width, height, 0);

	frame_cr = cairo_create (surface);

	GTK_WIDGET_CLASS (e_cal_view_slider_parent_class)->draw (widget, frame_cr);

	cairo_destroy (frame_cr);

	return surface;
}

static gboolean
slider_draw (GtkWidget *widget,
	     cairo_t *cr)
{
	ECalViewSlider *self = E_CAL_VIEW_SLIDER (widget);
	gboolean draw_overlay, draw_main;

	draw_overlay = self->overlay_window && gtk_cairo_should_draw_window (cr, self->overlay_window);
	draw_main = gtk_cairo_should_draw_window (cr, gtk_widget_get_window (widget));

	if (self->sliding && self->snapshot && self->incoming) {
		if (draw_overlay)
			slider_paint_strips (self, cr);

		return FALSE;
	}

	if (!draw_main)
		return FALSE;

	if (self->pending && self->snapshot) {
		if (e_cal_view_tween_animations_enabled (widget))
			self->incoming = slider_capture (self);

		if (self->incoming) {
			slider_start_sliding (self);

			if (self->sliding) {
				self->progress = 0.0;
				slider_paint_strips (self, cr);
				slider_update_overlay (self);
			} else {
				GTK_WIDGET_CLASS (e_cal_view_slider_parent_class)->draw (widget, cr);
			}

			return FALSE;
		}

		slider_finish (self);
	}

	GTK_WIDGET_CLASS (e_cal_view_slider_parent_class)->draw (widget, cr);

	return FALSE;
}

static void
slider_dispose (GObject *object)
{
	ECalViewSlider *self = E_CAL_VIEW_SLIDER (object);

	e_cal_view_tween_cancel (GTK_WIDGET (self));
	g_clear_pointer (&self->snapshot, cairo_surface_destroy);
	g_clear_pointer (&self->incoming, cairo_surface_destroy);

	G_OBJECT_CLASS (e_cal_view_slider_parent_class)->dispose (object);
}

static void
e_cal_view_slider_class_init (ECalViewSliderClass *klass)
{
	GObjectClass *object_class;
	GtkWidgetClass *widget_class;

	object_class = G_OBJECT_CLASS (klass);
	object_class->dispose = slider_dispose;

	widget_class = GTK_WIDGET_CLASS (klass);
	widget_class->realize = slider_realize;
	widget_class->unrealize = slider_unrealize;
	widget_class->unmap = slider_unmap;
	widget_class->get_preferred_width = slider_get_preferred_width;
	widget_class->get_preferred_height = slider_get_preferred_height;
	widget_class->get_preferred_height_for_width = slider_get_preferred_height_for_width;
	widget_class->get_preferred_width_for_height = slider_get_preferred_width_for_height;
	widget_class->size_allocate = slider_size_allocate;
	widget_class->draw = slider_draw;

	signals[FINISHED] = g_signal_new ("finished",
		G_TYPE_FROM_CLASS (klass),
		G_SIGNAL_RUN_LAST,
		0, NULL, NULL, NULL,
		G_TYPE_NONE, 0);
}

static void
e_cal_view_slider_init (ECalViewSlider *self)
{
	gtk_widget_set_has_window (GTK_WIDGET (self), TRUE);

	self->orientation = GTK_ORIENTATION_VERTICAL;
	self->progress = 1.0;
}

GtkWidget *
e_cal_view_slider_new (GtkOrientation orientation)
{
	ECalViewSlider *self;

	self = g_object_new (E_TYPE_CAL_VIEW_SLIDER, NULL);
	self->orientation = orientation;

	return GTK_WIDGET (self);
}

/**
 * e_cal_view_slider_prepare:
 * @self: an #ECalViewSlider
 *
 * Captures the current look of the slider, to be slid out by
 * the following e_cal_view_slider_run(). Does nothing when animations
 * are disabled or the slider is not mapped. When a slide is already
 * running, it ends at once and no new slide is prepared. When a slide
 * is already waiting for its first paint, the image captured earlier is kept.
 *
 * Returns: whether an image is ready for e_cal_view_slider_run()
 *
 * Since: 3.64
 **/
gboolean
e_cal_view_slider_prepare (ECalViewSlider *self)
{
	GtkWidget *widget;
	GtkAllocation allocation;

	g_return_val_if_fail (E_IS_CAL_VIEW_SLIDER (self), FALSE);

	widget = GTK_WIDGET (self);

	if (!e_cal_view_tween_animations_enabled (widget)) {
		e_cal_view_slider_cancel (self);
		return FALSE;
	}

	if (self->sliding) {
		e_cal_view_tween_cancel (widget);
		slider_finish (self);
		return FALSE;
	}

	if (self->pending && self->snapshot)
		return TRUE;

	g_clear_pointer (&self->snapshot, cairo_surface_destroy);

	gtk_widget_get_allocation (widget, &allocation);
	gtk_widget_size_allocate (widget, &allocation);

	self->snapshot = slider_capture (self);

	return self->snapshot != NULL;
}

/**
 * e_cal_view_slider_run:
 * @self: an #ECalViewSlider
 * @direction: positive when the new content comes from the end, negative from the start
 * @fraction: how much of the slider size the content moves, between 0.0 and 1.0
 *
 * Slides the image taken by e_cal_view_slider_prepare() out and the
 * new look in, once the new look is painted. Does nothing when nothing was
 * taken.
 *
 * Since: 3.64
 **/
void
e_cal_view_slider_run (ECalViewSlider *self,
		       gint direction,
		       gdouble fraction)
{
	g_return_if_fail (E_IS_CAL_VIEW_SLIDER (self));

	if (!self->snapshot)
		return;

	if (!direction) {
		if (!self->pending && !self->sliding)
			slider_finish (self);

		return;
	}

	e_cal_view_tween_cancel (GTK_WIDGET (self));

	self->direction = direction > 0 ? 1 : -1;
	self->fraction = CLAMP (fraction, 0.01, 1.0);
	self->sliding = FALSE;
	self->pending = TRUE;

	g_clear_pointer (&self->incoming, cairo_surface_destroy);

	gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
e_cal_view_slider_cancel (ECalViewSlider *self)
{
	g_return_if_fail (E_IS_CAL_VIEW_SLIDER (self));

	e_cal_view_tween_cancel (GTK_WIDGET (self));

	if (self->pending || self->sliding || self->snapshot)
		slider_finish (self);
}

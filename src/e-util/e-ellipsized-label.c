/*
 * SPDX-FileCopyrightText: (C) 2026 Red Hat (www.redhat.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#include "evolution-config.h"

#include <gtk/gtk.h>

#include "e-ellipsized-label.h"

/**
 * SECTION: e-ellipsized-label
 * @include: e-util/e-util.h
 * @short_description: a GtkLabel with a clamped natural width
 *
 * The #EEllipsizedLabel is a #GtkLabel, ellipsized at the end, whose
 * reported natural width never exceeds its #EEllipsizedLabel:max-natural-width.
 * It is useful to align the label with another widget of a known width,
 * without letting a long label text widen the container around both
 * of them.
 *
 * Since: 3.64
 **/

struct _EEllipsizedLabel {
	GtkLabel parent;

	gint max_natural_width;
};

G_DEFINE_TYPE (EEllipsizedLabel, e_ellipsized_label, GTK_TYPE_LABEL)

static void
ellipsized_label_get_preferred_width (GtkWidget *widget,
				      gint *minimum_width,
				      gint *natural_width)
{
	EEllipsizedLabel *self = E_ELLIPSIZED_LABEL (widget);

	GTK_WIDGET_CLASS (e_ellipsized_label_parent_class)->get_preferred_width (widget, minimum_width, natural_width);

	if (self->max_natural_width >= 0 && *natural_width > self->max_natural_width)
		*natural_width = self->max_natural_width;

	if (*minimum_width > *natural_width)
		*minimum_width = *natural_width;
}

static void
e_ellipsized_label_class_init (EEllipsizedLabelClass *klass)
{
	GtkWidgetClass *widget_class;

	widget_class = GTK_WIDGET_CLASS (klass);
	widget_class->get_preferred_width = ellipsized_label_get_preferred_width;
}

static void
e_ellipsized_label_init (EEllipsizedLabel *self)
{
	self->max_natural_width = -1;

	gtk_label_set_ellipsize (GTK_LABEL (self), PANGO_ELLIPSIZE_END);
}

GtkWidget *
e_ellipsized_label_new (const gchar *text)
{
	return g_object_new (E_TYPE_ELLIPSIZED_LABEL,
		"label", text,
		NULL);
}

gint
e_ellipsized_label_get_max_natural_width (EEllipsizedLabel *self)
{
	g_return_val_if_fail (E_IS_ELLIPSIZED_LABEL (self), -1);

	return self->max_natural_width;
}

void
e_ellipsized_label_set_max_natural_width (EEllipsizedLabel *self,
					  gint max_natural_width)
{
	g_return_if_fail (E_IS_ELLIPSIZED_LABEL (self));

	if (self->max_natural_width != max_natural_width) {
		self->max_natural_width = max_natural_width;

		gtk_widget_queue_resize (GTK_WIDGET (self));
	}
}

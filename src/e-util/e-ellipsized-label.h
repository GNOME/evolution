/*
 * SPDX-FileCopyrightText: (C) 2026 Red Hat (www.redhat.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#if !defined (__E_UTIL_H_INSIDE__) && !defined (LIBEUTIL_COMPILATION)
#error "Only <e-util/e-util.h> should be included directly."
#endif

#ifndef E_ELLIPSIZED_LABEL_H
#define E_ELLIPSIZED_LABEL_H

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define E_TYPE_ELLIPSIZED_LABEL e_ellipsized_label_get_type ()

G_DECLARE_FINAL_TYPE (EEllipsizedLabel, e_ellipsized_label, E, ELLIPSIZED_LABEL, GtkLabel)

GtkWidget *	e_ellipsized_label_new		(const gchar *text);
gint		e_ellipsized_label_get_max_natural_width
						(EEllipsizedLabel *self);
void		e_ellipsized_label_set_max_natural_width
						(EEllipsizedLabel *self,
						 gint max_natural_width);

G_END_DECLS

#endif /* E_ELLIPSIZED_LABEL_H */

/*
 * SPDX-FileCopyrightText: (C) 1999-2008 Novell, Inc. (www.novell.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileContributor: Rodrigo Moya <rodrigo@ximian.com>
 */

#include "evolution-config.h"

#include "e-categories-config.h"

#include <string.h>
#include <gtk/gtk.h>
#include <glib/gi18n.h>

#include <libedataserver/libedataserver.h>

#include "e-categories-dialog.h"

/**
 * e_categories_config_dup_icon:
 * @category: Category for which to get the icon.
 *
 * Returns the icon configured for the given category as a #GIcon. Categories
 * with an icon theme name return a #GThemedIcon, categories with a custom
 * icon file return a #GFileIcon.
 *
 * Free the returned pointer with g_object_unref().
 *
 * Returns: (nullable) (transfer full): an icon, or %NULL when the category
 *    has no icon.
 *
 * Since: 3.64
 **/
GIcon *
e_categories_config_dup_icon (const gchar *category)
{
	GIcon *icon = NULL;
	GFile *file;
	gchar *icon_name;
	gchar *icon_file;

	g_return_val_if_fail (category != NULL, NULL);

	icon_name = e_categories_dup_icon_name_for (category);
	if (icon_name != NULL) {
		icon = g_themed_icon_new (icon_name);
		g_free (icon_name);
		return icon;
	}

	icon_file = e_categories_dup_icon_file_for (category);
	if (icon_file != NULL) {
		file = g_file_new_for_path (icon_file);
		icon = g_file_icon_new (file);

		g_object_unref (file);
		g_free (icon_file);
	}

	return icon;
}

/**
 * e_categories_config_dup_icon_name:
 * @category: Category for which to get the icon name.
 *
 * Returns the icon theme name to use for the given category. Categories
 * with a custom icon file return the file name without the directory and
 * the extension, which is what the icon theme can resolve the file by.
 *
 * Free the returned pointer with g_free().
 *
 * Returns: (nullable): icon name, or %NULL when the category has no icon.
 *
 * Since: 3.64
 **/
gchar *
e_categories_config_dup_icon_name (const gchar *category)
{
	gchar *icon_name;
	gchar *icon_file;
	gchar *basename;
	gchar *cp;

	g_return_val_if_fail (category != NULL, NULL);

	icon_name = e_categories_dup_icon_name_for (category);
	if (icon_name != NULL)
		return icon_name;

	icon_file = e_categories_dup_icon_file_for (category);
	if (icon_file == NULL)
		return NULL;

	basename = g_path_get_basename (icon_file);
	g_free (icon_file);

	cp = strrchr (basename, '.');
	if (cp != NULL)
		*cp = '\0';

	return basename;
}

/**
 * e_categories_config_open_dialog_for_entry:
 * @entry: a #GtkEntry on which to get/set the categories list
 *
 * This is a self-contained function that lets you open a popup dialog for
 * the user to select a list of categories.
 *
 * The @entry parameter is used, at initialization time, as the list of
 * initial categories that are selected in the categories selection dialog.
 * Then, when the user commits its changes, the list of selected categories
 * is put back on the entry widget.
 */
void
e_categories_config_open_dialog_for_entry (GtkEntry *entry)
{
	GtkDialog *dialog;
	const gchar *text;
	gint result;

	g_return_if_fail (entry != NULL);
	g_return_if_fail (GTK_IS_ENTRY (entry));

	text = gtk_entry_get_text (GTK_ENTRY (entry));
	dialog = GTK_DIALOG (e_categories_dialog_new (text));

	gtk_window_set_transient_for (GTK_WINDOW (dialog), GTK_WINDOW (gtk_widget_get_toplevel (GTK_WIDGET (entry))));

	/* run the dialog */
	result = gtk_dialog_run (dialog);

	if (result == GTK_RESPONSE_OK) {
		gchar *categories;

		categories = e_categories_dialog_get_categories (E_CATEGORIES_DIALOG (dialog));
		gtk_entry_set_text (GTK_ENTRY (entry), categories);
		g_free (categories);
	}

	gtk_widget_destroy (GTK_WIDGET (dialog));
}

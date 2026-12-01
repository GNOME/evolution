/*
 * SPDX-FileCopyrightText: (C) 2026 Red Hat (www.redhat.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef E_DAY_VIEW_ALL_DAY_AREA_H
#define E_DAY_VIEW_ALL_DAY_AREA_H

#include <gtk/gtk.h>
#include <libecal/libecal.h>
#include <e-util/e-util.h>

G_BEGIN_DECLS

#define E_TYPE_DAY_VIEW_ALL_DAY_AREA e_day_view_all_day_area_get_type ()

G_DECLARE_FINAL_TYPE (EDayViewAllDayArea, e_day_view_all_day_area, E, DAY_VIEW_ALL_DAY_AREA, GtkEventBox)

EDayViewAllDayArea *
		e_day_view_all_day_area_new	(ESourceRegistry *registry,
						 GtkAdjustment *hadjustment);
void		e_day_view_all_day_area_set_days
						(EDayViewAllDayArea *self,
						 guint n_days,
						 const time_t *day_starts,
						 const time_t *day_ends,
						 ICalTimezone *zone);
guint		e_day_view_all_day_area_get_n_days
						(EDayViewAllDayArea *self);
void		e_day_view_all_day_area_bind_column_size_group
						(EDayViewAllDayArea *self,
						 guint day_index,
						 GtkSizeGroup *size_group);
void		e_day_view_all_day_area_set_column_margin
						(EDayViewAllDayArea *self,
						 gint margin);
void		e_day_view_all_day_area_add_component
						(EDayViewAllDayArea *self,
						 ECalClient *client,
						 ECalComponent *comp);
void		e_day_view_all_day_area_remove_component
						(EDayViewAllDayArea *self,
						 ECalClient *client,
						 const gchar *uid,
						 const gchar *rid);
GPtrArray *	e_day_view_all_day_area_get_ordered_items
						(EDayViewAllDayArea *self);
GPtrArray *	e_day_view_all_day_area_dup_day_items
						(EDayViewAllDayArea *self,
						 gint day_index);
GtkWidget *	e_day_view_all_day_area_get_item_widget
						(ECalComponentBagItem *item);
gboolean	e_day_view_all_day_area_get_editable
						(EDayViewAllDayArea *self);
void		e_day_view_all_day_area_set_editable
						(EDayViewAllDayArea *self,
						 gboolean editable);
gboolean	e_day_view_all_day_area_get_show_icons
						(EDayViewAllDayArea *self);
void		e_day_view_all_day_area_set_show_icons
						(EDayViewAllDayArea *self,
						 gboolean show_icons);
gboolean	e_day_view_all_day_area_get_with_transparency
						(EDayViewAllDayArea *self);
void		e_day_view_all_day_area_set_with_transparency
						(EDayViewAllDayArea *self,
						 gboolean with_transparency);
gboolean	e_day_view_all_day_area_get_is_editing
						(EDayViewAllDayArea *self);
void		e_day_view_all_day_area_update_selection_states
						(EDayViewAllDayArea *self,
						 GHashTable *selected_events);
gboolean	e_day_view_all_day_area_get_selection
						(EDayViewAllDayArea *self,
						 gint *out_start_day_index,
						 gint *out_end_day_index);
gint		e_day_view_all_day_area_get_anchor_day_index
						(EDayViewAllDayArea *self);
gboolean	e_day_view_all_day_area_get_day_range
						(EDayViewAllDayArea *self,
						 gint day_index,
						 time_t *out_start,
						 time_t *out_end,
						 ICalTimezone **out_zone);
void		e_day_view_all_day_area_set_selection
						(EDayViewAllDayArea *self,
						 gboolean has_selection,
						 gint start_day_index,
						 gint end_day_index);
void		e_day_view_all_day_area_begin_drag_selection
						(EDayViewAllDayArea *self,
						 gint day_index);
void		e_day_view_all_day_area_extend_drag_selection
						(EDayViewAllDayArea *self,
						 gint day_index);
gint		e_day_view_all_day_area_get_day_index_at_x
						(EDayViewAllDayArea *self,
						 gint xx);
void		e_day_view_all_day_area_set_drag_target_day
						(EDayViewAllDayArea *self,
						 gint day_index);
void		e_day_view_all_day_area_set_dnd_preview
						(EDayViewAllDayArea *self,
						 ECalClient *client,
						 ECalComponent *comp,
						 gint day_index);
void		e_day_view_all_day_area_stop_dnd_preview
						(EDayViewAllDayArea *self);
GtkWidget *	e_day_view_all_day_area_find_item_widget_at
						(EDayViewAllDayArea *self,
						 gint xx,
						 gint yy,
						 gint *out_day_index);

G_END_DECLS

#endif /* E_DAY_VIEW_ALL_DAY_AREA_H */

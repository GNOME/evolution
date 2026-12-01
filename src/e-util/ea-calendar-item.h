/*
 * SPDX-FileCopyrightText: (C) 1999-2008 Novell, Inc. (www.novell.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileContributor: Bolian Yin <bolian.yin@sun.com>
 */

#if !defined (__E_UTIL_H_INSIDE__) && !defined (LIBEUTIL_COMPILATION)
#error "Only <e-util/e-util.h> should be included directly."
#endif

#ifndef __EA_CALENDAR_ITEM_H__
#define __EA_CALENDAR_ITEM_H__

#include <atk/atkgobjectaccessible.h>
#include <gtk/gtk-a11y.h>
#include <e-util/e-calendar.h>

G_BEGIN_DECLS

#define EA_TYPE_CALENDAR_ITEM                   (ea_calendar_item_get_type ())
#define EA_CALENDAR_ITEM(obj)                   (G_TYPE_CHECK_INSTANCE_CAST ((obj), EA_TYPE_CALENDAR_ITEM, EaCalendarItem))
#define EA_CALENDAR_ITEM_CLASS(klass)           (G_TYPE_CHECK_CLASS_CAST ((klass), EA_TYPE_CALENDAR_ITEM, EaCalendarItemClass))
#define EA_IS_CALENDAR_ITEM(obj)                (G_TYPE_CHECK_INSTANCE_TYPE ((obj), EA_TYPE_CALENDAR_ITEM))
#define EA_IS_CALENDAR_ITEM_CLASS(klass)        (G_TYPE_CHECK_CLASS_TYPE ((klass), EA_TYPE_CALENDAR_ITEM))
#define EA_CALENDAR_ITEM_GET_CLASS(obj)         (G_TYPE_INSTANCE_GET_CLASS ((obj), EA_TYPE_CALENDAR_ITEM, EaCalendarItemClass))

typedef struct _EaCalendarItem                   EaCalendarItem;
typedef struct _EaCalendarItemClass              EaCalendarItemClass;

struct _EaCalendarItem
{
	GtkContainerAccessible parent;
};

GType ea_calendar_item_get_type (void);

struct _EaCalendarItemClass
{
	GtkContainerAccessibleClass parent_class;
};

gboolean e_calendar_get_day_extents (ECalendar *calendar,
				     gint year, gint month, gint date,
				     gint *x, gint *y,
				     gint *width, gint *height);
gboolean e_calendar_get_date_for_offset (ECalendar *calendar,
					 gint day_offset,
					 gint *year, gint *month,
					 gint *day);
gboolean e_calendar_get_date_for_cell (ECalendar *calendar,
				       gint row,
				       gint column,
				       gint *year, gint *month,
				       gint *day);
gint e_calendar_get_n_days_from_week_start (ECalendar *calendar,
					    gint year, gint month);
void e_calendar_get_cell_size (ECalendar *calendar,
			       gint *width, gint *height);

G_END_DECLS

#endif /* __EA_CALENDAR_ITEM_H__ */

/*
 * SPDX-FileCopyrightText: (C) 1999-2008 Novell, Inc. (www.novell.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileContributor: Damon Chaplin <damon@ximian.com>
 * SPDX-FileContributor: Bolian Yin <bolian.yin@sun.com>
 */

#if !defined (__E_UTIL_H_INSIDE__) && !defined (LIBEUTIL_COMPILATION)
#error "Only <e-util/e-util.h> should be included directly."
#endif

#ifndef _E_CALENDAR_H_
#define _E_CALENDAR_H_

#include <gtk/gtk.h>

G_BEGIN_DECLS

/*
 * ECalendar - displays a table of monthly calendars, allowing highlighting
 * and selection of one or more days. Like GtkCalendar with more features.
 * GtkButton widgets to go to the previous/next month and year are overlaid.
 */

/* The number of rows & columns of days in each month. */
#define E_CALENDAR_ROWS_PER_MONTH	6
#define E_CALENDAR_COLS_PER_MONTH	7

/* Used to mark days as bold in e_calendar_mark_day(). */
#define E_CALENDAR_MARK_BOLD		(1 << 0)
#define E_CALENDAR_MARK_ITALIC		(1 << 1)

/* Standard GObject macros */
#define E_TYPE_CALENDAR \
	(e_calendar_get_type ())
#define E_CALENDAR(obj) \
	(G_TYPE_CHECK_INSTANCE_CAST \
	((obj), E_TYPE_CALENDAR, ECalendar))
#define E_CALENDAR_CLASS(cls) \
	(G_TYPE_CHECK_CLASS_CAST \
	((cls), E_TYPE_CALENDAR, ECalendarClass))
#define E_IS_CALENDAR(obj) \
	(G_TYPE_CHECK_INSTANCE_TYPE \
	((obj), E_TYPE_CALENDAR))
#define E_IS_CALENDAR_CLASS(cls) \
	(G_TYPE_CHECK_CLASS_TYPE \
	((cls), E_TYPE_CALENDAR))
#define E_CALENDAR_GET_CLASS(obj) \
	(G_TYPE_INSTANCE_GET_CLASS \
	((obj), E_TYPE_CALENDAR, ECalendarClass))

typedef struct _ECalendar ECalendar;
typedef struct _ECalendarClass ECalendarClass;
typedef struct _ECalendarPrivate ECalendarPrivate;

/* The type of the callback function optionally used to get the colors to
 * use for each day. */
typedef void (*ECalendarStyleCallback) (ECalendar *calendar,
					gint year,
					gint month,
					gint day,
					gint day_style,
					gboolean today,
					gboolean prev_or_next_month,
					gboolean selected,
					gboolean has_focus,
					gboolean drop_target,
					GdkRGBA **bg_color,
					GdkRGBA **fg_color,
					GdkRGBA **box_color,
					gboolean *bold,
					gboolean *italic,
					gpointer data);

/* The type of the callback function optionally used to get the current time. */
typedef struct tm (*ECalendarGetTimeCallback) (ECalendar *calendar,
					       gpointer data);

struct _ECalendar {
	GtkOverlay parent;

	ECalendarPrivate *priv;
};

struct _ECalendarClass {
	GtkOverlayClass parent_class;

	void (* date_range_changed) (ECalendar *calendar);
	void (* selection_changed) (ECalendar *calendar);
	void (* selection_preview_changed) (ECalendar *calendar);
};

GType		e_calendar_get_type		(void) G_GNUC_CONST;
GtkWidget *	e_calendar_new			(void);
void		e_calendar_set_minimum_size	(ECalendar *calendar,
						 gint rows,
						 gint cols);

void		e_calendar_get_first_month	(ECalendar *calendar,
						 gint *year,
						 gint *month);
void		e_calendar_set_first_month	(ECalendar *calendar,
						 gint year,
						 gint month);

/* Get the maximum number of days selectable */
gint		e_calendar_get_max_days_sel	(ECalendar *calendar);

/* Set the maximum number of days selectable */
void		e_calendar_set_max_days_sel	(ECalendar *calendar,
						 gint days);

gint		e_calendar_get_days_start_week_sel
						(ECalendar *calendar);

void		e_calendar_set_days_start_week_sel
						(ECalendar *calendar,
						 gint days);

gboolean	e_calendar_get_display_popup	(ECalendar *calendar);

void		e_calendar_set_display_popup	(ECalendar *calendar,
						 gboolean display);

/* Gets the range of dates actually shown. Months are 0 to 11.
 * This also includes the last days of the previous month and the first days
 * of the following month, which are normally shown in gray.
 * It returns FALSE if no dates are currently shown. */
gboolean	e_calendar_get_date_range	(ECalendar *calendar,
						 gint *start_year,
						 gint *start_month,
						 gint *start_day,
						 gint *end_year,
						 gint *end_month,
						 gint *end_day);

/* Returns the selected date range. It returns FALSE if no days are currently
 * selected. */
gboolean	e_calendar_get_selection	(ECalendar *calendar,
						 GDate *start_date,
						 GDate *end_date);
/* Sets the selected date range, and changes the date range shown so at least
 * the start of the selection is shown. If start_date is NULL it clears the
 * selection. */
void		e_calendar_set_selection	(ECalendar *calendar,
						 const GDate *start_date,
						 const GDate *end_date);
/* The same as e_calendar_set_selection(), but does not emit signals. */
void		e_calendar_set_selection_no_emit
						(ECalendar *calendar,
						 const GDate *start_date,
						 const GDate *end_date);

/* Marks a particular day. Passing E_CALENDAR_MARK_BOLD as the day style
 * will result in the day being shown as bold by default. The style callback
 * could support more day_styles, or the style callback could determine the
 * colors itself, without needing to mark days. */
void		e_calendar_clear_marks		(ECalendar *calendar);
void		e_calendar_mark_day		(ECalendar *calendar,
						 gint year,
						 gint month,
						 gint day,
						 guint8 day_style,
						 gboolean add_day_style);

/* Mark a range of days. Any days outside the currently shown range are
 * ignored. */
void		e_calendar_mark_days		(ECalendar *calendar,
						 gint start_year,
						 gint start_month,
						 gint start_day,
						 gint end_year,
						 gint end_month,
						 gint end_day,
						 guint8 day_style,
						 gboolean add_day_style);

/* Sets the function to call to get the colors to use for a particular day. */
void		e_calendar_set_style_callback	(ECalendar *calendar,
						 ECalendarStyleCallback cb,
						 gpointer data,
						 GDestroyNotify destroy);

/* Sets a callback to use to get the current time. This is useful if the
 * application needs to use its own timezone data rather than rely on the
 * Unix timezone. */
void		e_calendar_set_get_time_callback
						(ECalendar *calendar,
						 ECalendarGetTimeCallback cb,
						 gpointer data,
						 GDestroyNotify destroy);
gint		e_calendar_get_week_number	(ECalendar *calendar,
						 gint day,
						 gint month,
						 gint year);
gboolean	e_calendar_convert_position_to_date
						(ECalendar *calendar,
						 gint event_x,
						 gint event_y,
						 GDate *date);

G_END_DECLS

#endif /* _E_CALENDAR_H_ */

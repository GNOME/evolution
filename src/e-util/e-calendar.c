/*
 * SPDX-FileCopyrightText: (C) 1999-2008 Novell, Inc. (www.novell.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 * SPDX-FileContributor: Damon Chaplin <damon@ximian.com>
 * SPDX-FileContributor: Bolian Yin <bolian.yin@sun.com>
 */

/*
 * ECalendar - displays a table of monthly calendars, allowing highlighting
 * and selection of one or more days. Like GtkCalendar with more features.
 * GtkButton widgets to go to the previous/next month and year are overlaid.
 */

#include "evolution-config.h"

#include <libebackend/libebackend.h>

#include <time.h>
#include <stdlib.h>
#include <string.h>
#include <gtk/gtk.h>
#include <gdk/gdkkeysyms.h>
#include <glib/gi18n.h>
#include <libedataserver/libedataserver.h>

#include "ea-calendar-item.h"
#include "e-misc-utils.h"
#include "e-util-enumtypes.h"
#include "e-calendar.h"

#define E_CALENDAR_SMALL_FONT_PTSIZE 6

/* The space between the arrow buttons and the edge of the widget. */
#define E_CALENDAR_ARROW_BUTTON_X_PAD	2
#define E_CALENDAR_ARROW_BUTTON_Y_PAD	0

/* Horizontal padding inside & between buttons. */
#define E_CALENDAR_IXPAD_BUTTONS			4
#define E_CALENDAR_XPAD_BUTTONS				8

/* The time between steps when the prev/next buttons is pressed, in 1/1000ths
 * of a second, and the number of timeouts we skip before we start
 * automatically moving back/forward. */
#define E_CALENDAR_AUTO_MOVE_TIMEOUT		150
#define E_CALENDAR_AUTO_MOVE_TIMEOUT_DELAY	2

#define	E_CALENDAR_YPAD_ABOVE_MONTH_NAME	1
#define	E_CALENDAR_YPAD_BELOW_MONTH_NAME	1

/* The minimum padding around the numbers in each cell/day. */
#define	E_CALENDAR_MIN_CELL_XPAD	4
#define	E_CALENDAR_MIN_CELL_YPAD	0

/* Vertical padding. */
#define	E_CALENDAR_YPAD_ABOVE_DAY_LETTERS		1
#define	E_CALENDAR_YPAD_BELOW_DAY_LETTERS		0
#define	E_CALENDAR_YPAD_ABOVE_CELLS		1
#define	E_CALENDAR_YPAD_BELOW_CELLS		2

/* Horizontal padding in the heading bars. */
#define	E_CALENDAR_XPAD_BEFORE_MONTH_NAME_WITH_BUTTON	10
#define	E_CALENDAR_XPAD_BEFORE_MONTH_NAME			3
#define	E_CALENDAR_XPAD_AFTER_MONTH_NAME			3
#define	E_CALENDAR_XPAD_AFTER_MONTH_NAME_WITH_BUTTON	10

/* Horizontal padding in the month displays. */
#define	E_CALENDAR_XPAD_BEFORE_WEEK_NUMBERS	4
#define	E_CALENDAR_XPAD_AFTER_WEEK_NUMBERS		2
#define	E_CALENDAR_XPAD_BEFORE_CELLS		1
#define	E_CALENDAR_XPAD_AFTER_CELLS		4

static const gint e_calendar_days_in_month[12] = {
	31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31
};

#define DAYS_IN_MONTH(year, month) \
  e_calendar_days_in_month[month] + (((month) == 1 \
  && ((year) % 4 == 0 && ((year) % 100 != 0 || (year) % 400 == 0))) ? 1 : 0)

/* These index our colors array. */
typedef enum {
	E_CALENDAR_COLOR_TODAY_BOX,
	E_CALENDAR_COLOR_SELECTION_FG,
	E_CALENDAR_COLOR_SELECTION_BG_FOCUSED,
	E_CALENDAR_COLOR_SELECTION_BG,
	E_CALENDAR_COLOR_PREV_OR_NEXT_MONTH_FG,

	E_CALENDAR_COLOR_LAST
} ECalendarColors;

struct _ECalendarPrivate {
	GdkWindow *event_window;

	/* The year & month of the first calendar being displayed. */
	gint year;
	gint month;	/* 0 to 11 */

	/* Points to an array of styles, one gchar for each day. We use 32
	 * chars for each month, with n + 2 months, where n is the number of
	 * complete months shown (since we show some days before the first
	 * month and after the last month grayes out).
	 * A value of 0 is the default, and 1 is bold. */
	guint8 *styles;

	/*
	 * Options.
	 */

	/* The minimum & maximum number of rows & columns of months.
	 * If the maximum values are -1 then there is no maximum.
	 * The minimum valies default to 1. The maximum values to -1. */
	gint min_rows;
	gint min_cols;
	gint max_rows;
	gint max_cols;

	/* The actual number of rows & columns of months. */
	gint rows;
	gint cols;

	/* Whether we show week nubers. */
	gboolean show_week_numbers;
	/* whether to keep same week days selected on week number click */
	gboolean keep_wdays_on_weeknum_click;

	/* The first day of the week. */
	GDateWeekday week_start_day;

	/* Whether the cells expand to fill extra space. */
	gboolean expand;

	/* The maximum number of days that can be selected. Defaults to 1. */
	gint max_days_selected;

	/* The number of days selected before we switch to selecting whole
	 * weeks, or -1 if we never switch. Defaults to -1. */
	gint days_to_start_week_selection;

	/* Whether the selection is moved when we move back/forward one month.
	 * Used for things like the EDateEdit which only want the selection to
	 * be changed when the user explicitly selects a day. */
	gboolean move_selection_when_moving;

	/* Whether the selection day is preserved when we  move back/forward
	 * one month. Used for the work week and week view. */
	gboolean preserve_day_when_moving;

	/* Whether to display the pop-up, TRUE by default */
	gboolean display_popup;

	/*
	 * Internal stuff.
	 */

	/* The minimum size of each month, based on the fonts used. */
	gint min_month_width;
	gint min_month_height;

	/* The actual size of each month, after dividing extra space. */
	gint month_width;
	gint month_height;

	/* The offset to the left edge of the first calendar. */
	gint x_offset;

	/* The padding around each calendar month. */
	gint month_lpad, month_rpad;
	gint month_tpad, month_bpad;

	/* The size of each cell. */
	gint cell_width;
	gint cell_height;

	/* The current selection. The month offsets are from 0, which is the
	 * top-left calendar month view. Note that -1 is used for the last days
	 * from the previous month. The days are real month days. */
	gboolean selecting;
	GDate *selecting_axis;
	gboolean selection_dragging_end;
	gboolean selection_from_full_week;
	gboolean selection_set;
	gint selection_start_month_offset;
	gint selection_start_day;
	gint selection_end_month_offset;
	gint selection_end_day;
	gint selection_real_start_month_offset;
	gint selection_real_start_day;

	/* Widths of the day characters. */
	gint day_widths[8]; /* indexed by GDateWeekday */
	gint max_day_width;

	/* Widths of the digits, '0' .. '9'. */
	gint digit_widths[10];
	gint max_digit_width;

	gint week_number_digit_widths[10];
	gint max_week_number_digit_width;

	gint max_month_name_width;

	/* Fonts for drawing text. If font isn't set it uses the font from the
	 * widget. If week_number_font isn't set it uses font. */
	PangoFontDescription *font_desc;
	PangoFontDescription *week_number_font_desc;

	ECalendarStyleCallback style_callback;
	gpointer style_callback_data;
	GDestroyNotify style_callback_destroy;

	ECalendarGetTimeCallback time_callback;
	gpointer time_callback_data;
	GDestroyNotify time_callback_destroy;

	/* Colors for drawing. */
	GdkRGBA colors[E_CALENDAR_COLOR_LAST];

	/* Our idle handler for emitting signals. */
	gint signal_emission_idle_id;

	/* A flag to indicate that the selection or date range has changed.
	 * When set the idle function will emit the signal and reset it to
	 * FALSE. This is so we don't emit it several times when args are set
	 * etc. */
	gboolean selection_changed;
	gboolean date_range_changed;

	/* The arrow buttons to move to the previous/next month and year. */
	GtkWidget *prev_button;
	GtkWidget *next_button;
	GtkWidget *prev_button_year;
	GtkWidget *next_button_year;

	/* These are all used when the prev/next buttons are held down.
	 * moving_forward is TRUE if we are moving forward in time, i.e. the
	 * next button is pressed. */
	gint timeout_id;
	gint timeout_delay;
	gboolean moving_forward;
};

static void	e_calendar_update_style		(GtkWidget *widget);
static void	e_calendar_style_updated	(GtkWidget *widget);
static gint	e_calendar_calc_min_column_width	(ECalendar *calendar);
static gint	e_calendar_get_title_line_height	(ECalendar *calendar,
							 gint char_height);
static gboolean	e_calendar_get_child_position	(GtkOverlay *overlay,
						 GtkWidget *widget,
						 GdkRectangle *allocation,
						 gpointer user_data);
static gint	e_calendar_drag_motion		(GtkWidget *widget,
						 GdkDragContext *context,
						 gint x,
						 gint y,
						 guint time);
static void	e_calendar_drag_leave		(GtkWidget *widget,
						 GdkDragContext *context,
						 guint time);
static gboolean	e_calendar_focus		(GtkWidget *widget,
						 GtkDirectionType direction);

static void	e_calendar_on_prev_pressed	(ECalendar *calendar);
static void	e_calendar_on_prev_released	(ECalendar *calendar);
static void	e_calendar_on_prev_clicked	(ECalendar *calendar);
static void	e_calendar_on_next_pressed	(ECalendar *calendar);
static void	e_calendar_on_next_released	(ECalendar *calendar);
static void	e_calendar_on_next_clicked	(ECalendar *calendar);
static void	e_calendar_on_prev_year_pressed	(ECalendar *calendar);
static void	e_calendar_on_prev_year_released (ECalendar *calendar);
static void	e_calendar_on_prev_year_clicked	(ECalendar *calendar);
static void	e_calendar_on_next_year_pressed	(ECalendar *calendar);
static void	e_calendar_on_next_year_released (ECalendar *calendar);
static void	e_calendar_on_next_year_clicked	(ECalendar *calendar);

static void	e_calendar_start_auto_move	(ECalendar *calendar,
						 gboolean moving_forward);
static gboolean	e_calendar_auto_move_handler	(gpointer data);
static void	e_calendar_start_auto_move_year	(ECalendar *calendar,
						 gboolean moving_forward);
static gboolean	e_calendar_auto_move_year_handler (gpointer data);
static void	e_calendar_stop_auto_move	(ECalendar *calendar);

static void	e_calendar_normalize_date	(ECalendar *calendar,
						 gint *year,
						 gint *month);

static void	e_calendar_constructed	(GObject *object);
static void	e_calendar_dispose		(GObject *object);
static void	e_calendar_get_property	(GObject *object,
						 guint property_id,
						 GValue *value,
						 GParamSpec *pspec);
static void	e_calendar_set_property	(GObject *object,
						 guint property_id,
						 const GValue *value,
						 GParamSpec *pspec);
static void	e_calendar_realize		(GtkWidget *widget);
static void	e_calendar_unrealize	(GtkWidget *widget);
static void	e_calendar_map		(GtkWidget *widget);
static void	e_calendar_unmap		(GtkWidget *widget);
static void	e_calendar_get_preferred_width
						(GtkWidget *widget,
						 gint *minimum,
						 gint *natural);
static void	e_calendar_get_preferred_height
						(GtkWidget *widget,
						 gint *minimum,
						 gint *natural);
static void	e_calendar_size_allocate	(GtkWidget *widget,
						 GtkAllocation *allocation);
static gboolean	e_calendar_draw		(GtkWidget *widget,
						 cairo_t *cr);
static void	e_calendar_draw_month	(ECalendar *calendar,
						 cairo_t *cr,
						 gint width,
						 gint height,
						 gint row,
						 gint col);
static void	e_calendar_draw_day_numbers
						(ECalendar *calendar,
						 cairo_t *cr,
						 gint width,
						 gint height,
						 gint row,
						 gint col,
						 gint year,
						 gint month,
						 GDateWeekday start_weekday,
						 gint cells_x,
						 gint cells_y);
static void	e_calendar_stop_selecting	(ECalendar *calendar,
						 guint32 time);
static void	e_calendar_selection_add_days
						(ECalendar *calendar,
						 gint n_days,
						 gboolean multi_selection);
static gboolean	e_calendar_key_press_event	(GtkWidget *widget,
						 GdkEventKey *event);
static gboolean	e_calendar_button_press_event
						(GtkWidget *widget,
						 GdkEventButton *event);
static gboolean	e_calendar_button_release_event
						(GtkWidget *widget,
						 GdkEventButton *event);
static gboolean	e_calendar_motion_notify_event
						(GtkWidget *widget,
						 GdkEventMotion *event);
static gboolean	e_calendar_focus_in_event	(GtkWidget *widget,
						 GdkEventFocus *event);
static gboolean	e_calendar_focus_out_event	(GtkWidget *widget,
						 GdkEventFocus *event);

static gboolean	e_calendar_button_press	(ECalendar *calendar,
						 GdkEvent *event);
static gboolean	e_calendar_button_release	(ECalendar *calendar,
						 GdkEvent *event);
static gboolean	e_calendar_motion		(ECalendar *calendar,
						 GdkEvent *event);

static gboolean	e_calendar_convert_position_to_day
						(ECalendar *calendar,
						 gint x,
						 gint y,
						 gboolean round_empty_positions,
						 gint *month_offset,
						 gint *day,
						 gboolean *entire_week);
static void	e_calendar_get_month_info	(ECalendar *calendar,
						 gint row,
						 gint col,
						 gint *first_day_offset,
						 gint *days_in_month,
						 gint *days_in_prev_month);
static void	e_calendar_recalc_sizes	(ECalendar *calendar);

static void	e_calendar_get_day_style	(ECalendar *calendar,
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
						 GdkRGBA *local_bg_color,
						 GdkRGBA *local_fg_color);
static void	e_calendar_check_selection_end
						(ECalendar *calendar,
						 gint start_month,
						 gint start_day,
						 gint *end_month,
						 gint *end_day);
static void	e_calendar_check_selection_start
						(ECalendar *calendar,
						 gint *start_month,
						 gint *start_day,
						 gint end_month,
						 gint end_day);
static void	e_calendar_add_days_to_selection
						(ECalendar *calendar,
						 gint days);
static void	e_calendar_round_up_selection
						(ECalendar *calendar,
						 gint *month_offset,
						 gint *day);
static void	e_calendar_round_down_selection
						(ECalendar *calendar,
						 gint *month_offset,
						 gint *day);
static gint	e_calendar_get_inclusive_days
						(ECalendar *calendar,
						 gint start_month_offset,
						 gint start_day,
						 gint end_month_offset,
						 gint end_day);
static void	e_calendar_ensure_valid_day
						(ECalendar *calendar,
						 gint *month_offset,
						 gint *day);
static gboolean	e_calendar_ensure_days_visible
						(ECalendar *calendar,
						 gint start_year,
						 gint start_month,
						 gint start_day,
						 gint end_year,
						 gint end_month,
						 gint end_day,
						 gboolean emission);
static void	e_calendar_show_popup_menu	(ECalendar *calendar,
						 GdkEvent *button_event,
						 gint month_offset);
static void	e_calendar_on_menu_item_activate
						(GtkWidget *menuitem,
						 ECalendar *calendar);
static void	e_calendar_date_range_changed
						(ECalendar *calendar);
static void	e_calendar_queue_signal_emission
						(ECalendar *calendar);
static gboolean	e_calendar_signal_emission_idle_cb
						(gpointer data);
static void	e_calendar_set_selection_if_emission
						(ECalendar *calendar,
						 const GDate *start_date,
						 const GDate *end_date,
						 gboolean emission);
static void	e_calendar_set_first_month_with_emit
						(ECalendar *calendar,
						 gint year,
						 gint month,
						 gboolean emit_date_range_moved);

/* Our arguments. */
enum {
	PROP_0,
	PROP_YEAR,
	PROP_MONTH,
	PROP_FONT_DESC,
	PROP_WEEK_NUMBER_FONT_DESC,
	PROP_ROW_HEIGHT,
	PROP_COLUMN_WIDTH,
	PROP_MINIMUM_ROWS,
	PROP_MINIMUM_COLUMNS,
	PROP_MAXIMUM_ROWS,
	PROP_MAXIMUM_COLUMNS,
	PROP_WEEK_START_DAY,
	PROP_SHOW_WEEK_NUMBERS,
	PROP_KEEP_WDAYS_ON_WEEKNUM_CLICK,
	PROP_MAXIMUM_DAYS_SELECTED,
	PROP_DAYS_TO_START_WEEK_SELECTION,
	PROP_MOVE_SELECTION_WHEN_MOVING,
	PROP_PRESERVE_DAY_WHEN_MOVING,
	PROP_DISPLAY_POPUP,
	N_PROPS
};

static GParamSpec *properties[N_PROPS] = { NULL, };

enum {
	DATE_RANGE_CHANGED,
	DATE_RANGE_MOVED,
	SELECTION_CHANGED,
	SELECTION_PREVIEW_CHANGED,
	LAST_SIGNAL
};

static guint e_calendar_signals[LAST_SIGNAL] = { 0 };

G_DEFINE_TYPE_WITH_CODE (
	ECalendar,
	e_calendar,
	GTK_TYPE_OVERLAY,
	G_ADD_PRIVATE (ECalendar)
	G_IMPLEMENT_INTERFACE (
		E_TYPE_EXTENSIBLE, NULL))

static GtkWidget *
e_calendar_create_button (gboolean start_arrow)
{
	GtkWidget *button;
	GtkCssProvider *css_provider;
	GtkStyleContext *style_context;
	GError *error = NULL;
	const gchar *icon_name;

	if (start_arrow)
		icon_name = "pan-start-symbolic";
	else
		icon_name = "pan-end-symbolic";

	button = gtk_button_new_from_icon_name (icon_name, GTK_ICON_SIZE_BUTTON);
	gtk_widget_show (button);

	css_provider = gtk_css_provider_new ();
	gtk_css_provider_load_from_data (css_provider,
		"button.ecalendar {"
		" min-height: 0px;"
		" min-width: 0px;"
		" padding: 0px;"
		"}", -1, &error);
	style_context = gtk_widget_get_style_context (button);
	gtk_style_context_add_class (style_context, "flat");
	if (error == NULL) {
		gtk_style_context_add_class (style_context, "ecalendar");
		gtk_style_context_add_provider (
			style_context,
			GTK_STYLE_PROVIDER (css_provider),
			GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
	} else {
		g_warning ("%s: %s", G_STRFUNC, error->message);
		g_clear_error (&error);
	}
	g_object_unref (css_provider);

	return button;
}

static gint
e_calendar_get_title_line_height (ECalendar *calendar,
				  gint char_height)
{
	gint button_height = 0;

	if (calendar->priv->prev_button)
		gtk_widget_get_preferred_height (calendar->priv->prev_button, NULL, &button_height);

	return MAX (char_height, button_height);
}

static gint
e_calendar_calc_min_column_width (ECalendar *calendar)
{
	ECalendarPrivate *priv;
	GtkWidget *widget;
	GtkStyleContext *style_context;
	GtkBorder padding;
	PangoContext *pango_context;
	PangoFontMetrics *font_metrics;
	gdouble xthickness, arrow_button_size;

	g_return_val_if_fail (E_IS_CALENDAR (calendar), 0);

	priv = calendar->priv;
	widget = GTK_WIDGET (calendar);
	style_context = gtk_widget_get_style_context (widget);
	gtk_style_context_get_padding (style_context, gtk_style_context_get_state (style_context), &padding);
	xthickness = padding.left;

	pango_context = gtk_widget_get_pango_context (widget);
	font_metrics = pango_context_get_metrics (
		pango_context, NULL,
		pango_context_get_language (pango_context));

	arrow_button_size =
		PANGO_PIXELS (pango_font_metrics_get_ascent (font_metrics))
		+ PANGO_PIXELS (pango_font_metrics_get_descent (font_metrics))
		+ E_CALENDAR_YPAD_ABOVE_MONTH_NAME
		+ E_CALENDAR_YPAD_BELOW_MONTH_NAME
		- E_CALENDAR_ARROW_BUTTON_Y_PAD * 2 - 2;

	pango_font_metrics_unref (font_metrics);

	return E_CALENDAR_MIN_CELL_XPAD +
		E_CALENDAR_ARROW_BUTTON_X_PAD +
		(5 * E_CALENDAR_XPAD_BUTTONS) +
		(4 * arrow_button_size) +
		(4 * xthickness) +
		(5 * priv->max_digit_width) +
		priv->max_month_name_width;
}

static void
e_calendar_class_init (ECalendarClass *class)
{
	GObjectClass *object_class;
	GtkWidgetClass *widget_class;

	object_class = G_OBJECT_CLASS (class);
	object_class->constructed = e_calendar_constructed;
	object_class->dispose = e_calendar_dispose;
	object_class->get_property = e_calendar_get_property;
	object_class->set_property = e_calendar_set_property;

	widget_class = GTK_WIDGET_CLASS (class);
	widget_class->realize = e_calendar_realize;
	widget_class->unrealize = e_calendar_unrealize;
	widget_class->map = e_calendar_map;
	widget_class->unmap = e_calendar_unmap;
	widget_class->style_updated = e_calendar_style_updated;
	widget_class->get_preferred_width = e_calendar_get_preferred_width;
	widget_class->get_preferred_height = e_calendar_get_preferred_height;
	widget_class->size_allocate = e_calendar_size_allocate;
	widget_class->draw = e_calendar_draw;
	widget_class->button_press_event = e_calendar_button_press_event;
	widget_class->button_release_event = e_calendar_button_release_event;
	widget_class->motion_notify_event = e_calendar_motion_notify_event;
	widget_class->key_press_event = e_calendar_key_press_event;
	widget_class->focus_in_event = e_calendar_focus_in_event;
	widget_class->focus_out_event = e_calendar_focus_out_event;
	widget_class->drag_motion = e_calendar_drag_motion;
	widget_class->drag_leave = e_calendar_drag_leave;
	widget_class->focus = e_calendar_focus;

	gtk_widget_class_set_accessible_type (widget_class, EA_TYPE_CALENDAR_ITEM);

	class->date_range_changed = NULL;
	class->selection_changed = NULL;
	class->selection_preview_changed = NULL;

	properties[PROP_YEAR] =
		g_param_spec_int (
			"year", NULL, NULL,
			G_MININT,
			G_MAXINT,
			0,
			G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

	properties[PROP_MONTH] =
		g_param_spec_int (
			"month", NULL, NULL,
			G_MININT,
			G_MAXINT,
			0,
			G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

	properties[PROP_FONT_DESC] =
		g_param_spec_boxed (
			"font-desc", NULL, NULL,
			PANGO_TYPE_FONT_DESCRIPTION,
			G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

	properties[PROP_WEEK_NUMBER_FONT_DESC] =
		g_param_spec_boxed (
			"week-number-font-desc", NULL, NULL,
			PANGO_TYPE_FONT_DESCRIPTION,
			G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

	properties[PROP_ROW_HEIGHT] =
		g_param_spec_int (
			"row-height", NULL, NULL,
			G_MININT,
			G_MAXINT,
			0,
			G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);

	properties[PROP_COLUMN_WIDTH] =
		g_param_spec_int (
			"column-width", NULL, NULL,
			G_MININT,
			G_MAXINT,
			0,
			G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);

	properties[PROP_MINIMUM_ROWS] =
		g_param_spec_int (
			"minimum-rows", NULL, NULL,
			G_MININT,
			G_MAXINT,
			0,
			G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

	properties[PROP_MINIMUM_COLUMNS] =
		g_param_spec_int (
			"minimum-columns", NULL, NULL,
			G_MININT,
			G_MAXINT,
			0,
			G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

	properties[PROP_MAXIMUM_ROWS] =
		g_param_spec_int (
			"maximum-rows", NULL, NULL,
			G_MININT,
			G_MAXINT,
			0,
			G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

	properties[PROP_MAXIMUM_COLUMNS] =
		g_param_spec_int (
			"maximum-columns", NULL, NULL,
			G_MININT,
			G_MAXINT,
			0,
			G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

	properties[PROP_WEEK_START_DAY] =
		g_param_spec_enum (
			"week-start-day", NULL, NULL,
			E_TYPE_DATE_WEEKDAY,
			G_DATE_MONDAY,
			G_PARAM_READWRITE |
			G_PARAM_STATIC_STRINGS);

	properties[PROP_SHOW_WEEK_NUMBERS] =
		g_param_spec_boolean (
			"show-week-numbers", NULL, NULL,
			TRUE,
			G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

	properties[PROP_KEEP_WDAYS_ON_WEEKNUM_CLICK] =
		g_param_spec_boolean (
			"keep-wdays-on-weeknum-click", NULL, NULL,
			FALSE,
			G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

	properties[PROP_MAXIMUM_DAYS_SELECTED] =
		g_param_spec_int (
			"maximum-days-selected", NULL, NULL,
			G_MININT,
			G_MAXINT,
			0,
			G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

	properties[PROP_DAYS_TO_START_WEEK_SELECTION] =
		g_param_spec_int (
			"days-to-start-week-selection", NULL, NULL,
			G_MININT,
			G_MAXINT,
			0,
			G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

	properties[PROP_MOVE_SELECTION_WHEN_MOVING] =
		g_param_spec_boolean (
			"move-selection-when-moving", NULL, NULL,
			TRUE,
			G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

	properties[PROP_PRESERVE_DAY_WHEN_MOVING] =
		g_param_spec_boolean (
			"preserve-day-when-moving", NULL, NULL,
			TRUE,
			G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

	properties[PROP_DISPLAY_POPUP] =
		g_param_spec_boolean (
			"display-popup", NULL, NULL,
			TRUE,
			G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);

	g_object_class_install_properties (object_class, N_PROPS, properties);

	e_calendar_signals[DATE_RANGE_CHANGED] = g_signal_new (
		"date_range_changed",
		G_TYPE_FROM_CLASS (object_class),
		G_SIGNAL_RUN_FIRST,
		G_STRUCT_OFFSET (ECalendarClass, date_range_changed),
		NULL, NULL,
		g_cclosure_marshal_VOID__VOID,
		G_TYPE_NONE, 0);

	/* Invoked when a user changes date range, by pressing month/year
	   arrows or any similar way, but not when selecting a day in the calendar. */
	e_calendar_signals[DATE_RANGE_MOVED] = g_signal_new (
		"date-range-moved",
		G_TYPE_FROM_CLASS (object_class),
		G_SIGNAL_RUN_FIRST,
		0, NULL, NULL,
		g_cclosure_marshal_VOID__VOID,
		G_TYPE_NONE, 0);

	e_calendar_signals[SELECTION_CHANGED] = g_signal_new (
		"selection_changed",
		G_TYPE_FROM_CLASS (object_class),
		G_SIGNAL_RUN_FIRST,
		G_STRUCT_OFFSET (ECalendarClass, selection_changed),
		NULL, NULL,
		g_cclosure_marshal_VOID__VOID,
		G_TYPE_NONE, 0);

	e_calendar_signals[SELECTION_PREVIEW_CHANGED] = g_signal_new (
		"selection_preview_changed",
		G_TYPE_FROM_CLASS (object_class),
		G_SIGNAL_RUN_LAST,
		G_STRUCT_OFFSET (ECalendarClass, selection_preview_changed),
		NULL, NULL,
		g_cclosure_marshal_VOID__VOID,
		G_TYPE_NONE, 0);
}

static void
e_calendar_init (ECalendar *calendar)
{
	ECalendarPrivate *priv;
	struct tm *tmp_tm;
	time_t t;
	PangoFontDescription *small_font_desc;
	PangoContext *pango_context;
	GtkWidget *button;
	AtkObject *a11y;

	calendar->priv = e_calendar_get_instance_private (calendar);
	priv = calendar->priv;

	/* Set the default time to the current month. */
	t = time (NULL);
	tmp_tm = localtime (&t);
	priv->year = tmp_tm->tm_year + 1900;
	priv->month = tmp_tm->tm_mon;

	priv->styles = NULL;

	priv->min_cols = 1;
	priv->min_rows = 1;
	priv->max_cols = -1;
	priv->max_rows = -1;

	priv->rows = 0;
	priv->cols = 0;

	priv->show_week_numbers = FALSE;
	priv->keep_wdays_on_weeknum_click = FALSE;
	priv->week_start_day = G_DATE_MONDAY;
	priv->expand = TRUE;
	priv->max_days_selected = 1;
	priv->days_to_start_week_selection = -1;
	priv->move_selection_when_moving = TRUE;
	priv->preserve_day_when_moving = FALSE;
	priv->display_popup = TRUE;

	priv->selecting = FALSE;
	priv->selecting_axis = NULL;

	priv->selection_set = FALSE;

	priv->selection_changed = FALSE;
	priv->date_range_changed = FALSE;

	priv->style_callback = NULL;
	priv->style_callback_data = NULL;
	priv->style_callback_destroy = NULL;

	priv->time_callback = NULL;
	priv->time_callback_data = NULL;
	priv->time_callback_destroy = NULL;

	priv->signal_emission_idle_id = 0;

	priv->event_window = NULL;

	priv->timeout_id = 0;

	gtk_widget_set_can_focus (GTK_WIDGET (calendar), TRUE);
	gtk_widget_set_has_window (GTK_WIDGET (calendar), FALSE);
	gtk_widget_add_events (
		GTK_WIDGET (calendar),
		GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
		GDK_POINTER_MOTION_MASK | GDK_KEY_PRESS_MASK |
		GDK_SCROLL_MASK | GDK_FOCUS_CHANGE_MASK |
		GDK_LEAVE_NOTIFY_MASK);

	pango_context = gtk_widget_create_pango_context (GTK_WIDGET (calendar));
	g_warn_if_fail (pango_context != NULL);

	small_font_desc = pango_font_description_copy (
		pango_context_get_font_description (pango_context));
	pango_font_description_set_size (
		small_font_desc,
		E_CALENDAR_SMALL_FONT_PTSIZE * PANGO_SCALE);
	priv->week_number_font_desc = small_font_desc;

	g_object_unref (pango_context);

	g_signal_connect (
		calendar, "get-child-position",
		G_CALLBACK (e_calendar_get_child_position), NULL);

	/* Create the arrow buttons to move to the previous/next month. */
	button = e_calendar_create_button (TRUE);
	g_signal_connect_swapped (
		button, "pressed",
		G_CALLBACK (e_calendar_on_prev_pressed), calendar);
	g_signal_connect_swapped (
		button, "released",
		G_CALLBACK (e_calendar_on_prev_released), calendar);
	g_signal_connect_swapped (
		button, "clicked",
		G_CALLBACK (e_calendar_on_prev_clicked), calendar);

	priv->prev_button = button;
	gtk_overlay_add_overlay (GTK_OVERLAY (calendar), button);
	a11y = gtk_widget_get_accessible (button);
	atk_object_set_name (a11y, _("Previous month"));

	button = e_calendar_create_button (FALSE);
	g_signal_connect_swapped (
		button, "pressed",
		G_CALLBACK (e_calendar_on_next_pressed), calendar);
	g_signal_connect_swapped (
		button, "released",
		G_CALLBACK (e_calendar_on_next_released), calendar);
	g_signal_connect_swapped (
		button, "clicked",
		G_CALLBACK (e_calendar_on_next_clicked), calendar);

	priv->next_button = button;
	gtk_overlay_add_overlay (GTK_OVERLAY (calendar), button);
	a11y = gtk_widget_get_accessible (button);
	atk_object_set_name (a11y, _("Next month"));

	/* Create the arrow buttons to move to the previous/next year. */
	button = e_calendar_create_button (TRUE);
	g_signal_connect_swapped (
		button, "pressed",
		G_CALLBACK (e_calendar_on_prev_year_pressed), calendar);
	g_signal_connect_swapped (
		button, "released",
		G_CALLBACK (e_calendar_on_prev_year_released), calendar);
	g_signal_connect_swapped (
		button, "clicked",
		G_CALLBACK (e_calendar_on_prev_year_clicked), calendar);

	priv->prev_button_year = button;
	gtk_overlay_add_overlay (GTK_OVERLAY (calendar), button);
	a11y = gtk_widget_get_accessible (button);
	atk_object_set_name (a11y, _("Previous year"));

	button = e_calendar_create_button (FALSE);
	g_signal_connect_swapped (
		button, "pressed",
		G_CALLBACK (e_calendar_on_next_year_pressed), calendar);
	g_signal_connect_swapped (
		button, "released",
		G_CALLBACK (e_calendar_on_next_year_released), calendar);
	g_signal_connect_swapped (
		button, "clicked",
		G_CALLBACK (e_calendar_on_next_year_clicked), calendar);

	priv->next_button_year = button;
	gtk_overlay_add_overlay (GTK_OVERLAY (calendar), button);
	a11y = gtk_widget_get_accessible (button);
	atk_object_set_name (a11y, _("Next year"));
}

static void
e_calendar_constructed (GObject *object)
{
	ECalendar *calendar = E_CALENDAR (object);

	G_OBJECT_CLASS (e_calendar_parent_class)->constructed (object);

	e_extensible_load_extensions (E_EXTENSIBLE (calendar));
}

static void
e_calendar_dispose (GObject *object)
{
	ECalendar *calendar;
	ECalendarPrivate *priv;

	g_return_if_fail (object != NULL);
	g_return_if_fail (E_IS_CALENDAR (object));

	calendar = E_CALENDAR (object);
	priv = calendar->priv;

	if (priv->timeout_id != 0) {
		g_source_remove (priv->timeout_id);
		priv->timeout_id = 0;
	}

	e_calendar_set_style_callback (calendar, NULL, NULL, NULL);
	e_calendar_set_get_time_callback (calendar, NULL, NULL, NULL);

	g_clear_pointer (&priv->styles, g_free);

	if (priv->signal_emission_idle_id > 0) {
		g_source_remove (priv->signal_emission_idle_id);
		priv->signal_emission_idle_id = -1;
	}

	g_clear_pointer (&priv->font_desc, pango_font_description_free);
	g_clear_pointer (&priv->week_number_font_desc, pango_font_description_free);

	g_free (priv->selecting_axis);
	priv->selecting_axis = NULL;

	G_OBJECT_CLASS (e_calendar_parent_class)->dispose (object);
}

static void
e_calendar_get_property (GObject *object,
                         guint property_id,
                         GValue *value,
                         GParamSpec *pspec)
{
	ECalendar *calendar;
	ECalendarPrivate *priv;
	gint min_column_width;

	calendar = E_CALENDAR (object);
	priv = calendar->priv;

	switch (property_id) {
	case PROP_YEAR:
		g_value_set_int (value, priv->year);
		return;
	case PROP_MONTH:
		g_value_set_int (value, priv->month);
		return;
	case PROP_FONT_DESC:
		g_value_set_boxed (value, priv->font_desc);
		return;
	case PROP_WEEK_NUMBER_FONT_DESC:
		g_value_set_boxed (value, priv->week_number_font_desc);
		return;
	case PROP_ROW_HEIGHT:
		e_calendar_recalc_sizes (calendar);
		g_value_set_int (value, priv->min_month_height);
		return;
	case PROP_COLUMN_WIDTH:
		e_calendar_recalc_sizes (calendar);

		min_column_width = e_calendar_calc_min_column_width (calendar);

		if (min_column_width < priv->min_month_width)
			min_column_width = priv->min_month_width;

		g_value_set_int (value, min_column_width);
		return;
	case PROP_MINIMUM_ROWS:
		g_value_set_int (value, priv->min_rows);
		return;
	case PROP_MINIMUM_COLUMNS:
		g_value_set_int (value, priv->min_cols);
		return;
	case PROP_MAXIMUM_ROWS:
		g_value_set_int (value, priv->max_rows);
		return;
	case PROP_MAXIMUM_COLUMNS:
		g_value_set_int (value, priv->max_cols);
		return;
	case PROP_WEEK_START_DAY:
		g_value_set_enum (value, priv->week_start_day);
		return;
	case PROP_SHOW_WEEK_NUMBERS:
		g_value_set_boolean (value, priv->show_week_numbers);
		return;
	case PROP_KEEP_WDAYS_ON_WEEKNUM_CLICK:
		g_value_set_boolean (value, priv->keep_wdays_on_weeknum_click);
		return;
	case PROP_MAXIMUM_DAYS_SELECTED:
		g_value_set_int (value, e_calendar_get_max_days_sel (calendar));
		return;
	case PROP_DAYS_TO_START_WEEK_SELECTION:
		g_value_set_int (value, e_calendar_get_days_start_week_sel (calendar));
		return;
	case PROP_MOVE_SELECTION_WHEN_MOVING:
		g_value_set_boolean (value, priv->move_selection_when_moving);
		return;
	case PROP_PRESERVE_DAY_WHEN_MOVING:
		g_value_set_boolean (value, priv->preserve_day_when_moving);
		return;
	case PROP_DISPLAY_POPUP:
		g_value_set_boolean (value, e_calendar_get_display_popup (calendar));
		return;
	}

	G_OBJECT_WARN_INVALID_PROPERTY_ID (object, property_id, pspec);
}

static void
e_calendar_set_property (GObject *object,
                         guint property_id,
                         const GValue *value,
                         GParamSpec *pspec)
{
	ECalendar *calendar;
	ECalendarPrivate *priv;
	PangoFontDescription *font_desc;
	gint ivalue;
	gboolean bvalue;

	calendar = E_CALENDAR (object);
	priv = calendar->priv;

	switch (property_id) {
	case PROP_YEAR:
		ivalue = g_value_get_int (value);
		e_calendar_set_first_month (
			calendar, ivalue, priv->month);
		return;
	case PROP_MONTH:
		ivalue = g_value_get_int (value);
		e_calendar_set_first_month (
			calendar, priv->year, ivalue);
		return;
	case PROP_FONT_DESC:
		font_desc = g_value_get_boxed (value);
		if (priv->font_desc)
			pango_font_description_free (priv->font_desc);
		priv->font_desc = pango_font_description_copy (font_desc);
		gtk_widget_queue_resize (GTK_WIDGET (calendar));
		return;
	case PROP_WEEK_NUMBER_FONT_DESC:
		font_desc = g_value_get_boxed (value);
		if (priv->week_number_font_desc)
			pango_font_description_free (priv->week_number_font_desc);
		priv->week_number_font_desc = pango_font_description_copy (font_desc);
		gtk_widget_queue_resize (GTK_WIDGET (calendar));
		return;
	case PROP_MINIMUM_ROWS:
		ivalue = g_value_get_int (value);
		ivalue = MAX (1, ivalue);
		if (priv->min_rows != ivalue) {
			priv->min_rows = ivalue;
			gtk_widget_queue_resize (GTK_WIDGET (calendar));
		}
		return;
	case PROP_MINIMUM_COLUMNS:
		ivalue = g_value_get_int (value);
		ivalue = MAX (1, ivalue);
		if (priv->min_cols != ivalue) {
			priv->min_cols = ivalue;
			gtk_widget_queue_resize (GTK_WIDGET (calendar));
		}
		return;
	case PROP_MAXIMUM_ROWS:
		ivalue = g_value_get_int (value);
		if (priv->max_rows != ivalue) {
			priv->max_rows = ivalue;
			gtk_widget_queue_resize (GTK_WIDGET (calendar));
		}
		return;
	case PROP_MAXIMUM_COLUMNS:
		ivalue = g_value_get_int (value);
		if (priv->max_cols != ivalue) {
			priv->max_cols = ivalue;
			gtk_widget_queue_resize (GTK_WIDGET (calendar));
		}
		return;
	case PROP_WEEK_START_DAY:
		ivalue = g_value_get_enum (value);
		if (priv->week_start_day != ivalue) {
			priv->week_start_day = ivalue;
			gtk_widget_queue_resize (GTK_WIDGET (calendar));
		}
		return;
	case PROP_SHOW_WEEK_NUMBERS:
		bvalue = g_value_get_boolean (value);
		if (priv->show_week_numbers != bvalue) {
			priv->show_week_numbers = bvalue;
			gtk_widget_queue_resize (GTK_WIDGET (calendar));
		}
		return;
	case PROP_KEEP_WDAYS_ON_WEEKNUM_CLICK:
		priv->keep_wdays_on_weeknum_click = g_value_get_boolean (value);
		return;
	case PROP_MAXIMUM_DAYS_SELECTED:
		ivalue = g_value_get_int (value);
		e_calendar_set_max_days_sel (calendar, ivalue);
		return;
	case PROP_DAYS_TO_START_WEEK_SELECTION:
		ivalue = g_value_get_int (value);
		e_calendar_set_days_start_week_sel (calendar, ivalue);
		return;
	case PROP_MOVE_SELECTION_WHEN_MOVING:
		bvalue = g_value_get_boolean (value);
		priv->move_selection_when_moving = bvalue;
		return;
	case PROP_PRESERVE_DAY_WHEN_MOVING:
		bvalue = g_value_get_boolean (value);
		priv->preserve_day_when_moving = bvalue;
		return;
	case PROP_DISPLAY_POPUP:
		bvalue = g_value_get_boolean (value);
		e_calendar_set_display_popup (calendar, bvalue);
		return;
	}

	G_OBJECT_WARN_INVALID_PROPERTY_ID (object, property_id, pspec);
}

static void
e_calendar_realize (GtkWidget *widget)
{
	ECalendar *calendar;
	ECalendarPrivate *priv;
	GtkAllocation allocation;
	GdkWindowAttr attributes;
	gint attributes_mask;

	calendar = E_CALENDAR (widget);
	priv = calendar->priv;

	GTK_WIDGET_CLASS (e_calendar_parent_class)->realize (widget);

	gtk_widget_get_allocation (widget, &allocation);

	attributes.x = allocation.x;
	attributes.y = allocation.y;
	attributes.width = allocation.width;
	attributes.height = allocation.height;
	attributes.window_type = GDK_WINDOW_CHILD;
	attributes.wclass = GDK_INPUT_ONLY;
	attributes.event_mask = gtk_widget_get_events (widget);

	attributes_mask = GDK_WA_X | GDK_WA_Y;

	priv->event_window = gdk_window_new (
		gtk_widget_get_parent_window (widget),
		&attributes, attributes_mask);
	gtk_widget_register_window (widget, priv->event_window);
	gdk_window_lower (priv->event_window);

	e_calendar_update_style (widget);
}

static void
e_calendar_unrealize (GtkWidget *widget)
{
	ECalendar *calendar;
	ECalendarPrivate *priv;

	calendar = E_CALENDAR (widget);
	priv = calendar->priv;

	if (priv->event_window) {
		gtk_widget_unregister_window (widget, priv->event_window);
		gdk_window_destroy (priv->event_window);
		priv->event_window = NULL;
	}

	GTK_WIDGET_CLASS (e_calendar_parent_class)->unrealize (widget);
}

static void
e_calendar_map (GtkWidget *widget)
{
	ECalendar *calendar;
	ECalendarPrivate *priv;

	calendar = E_CALENDAR (widget);
	priv = calendar->priv;

	GTK_WIDGET_CLASS (e_calendar_parent_class)->map (widget);

	if (priv->event_window) {
		gdk_window_show (priv->event_window);
		gdk_window_lower (priv->event_window);
	}
}

static void
e_calendar_unmap (GtkWidget *widget)
{
	ECalendar *calendar;
	ECalendarPrivate *priv;

	calendar = E_CALENDAR (widget);
	priv = calendar->priv;

	priv->selecting = FALSE;

	if (priv->event_window)
		gdk_window_hide (priv->event_window);

	GTK_WIDGET_CLASS (e_calendar_parent_class)->unmap (widget);
}

static void
e_calendar_get_preferred_width (GtkWidget *widget,
                                gint *minimum,
                                gint *natural)
{
	ECalendar *calendar;
	ECalendarPrivate *priv;
	GtkStyleContext *style_context;
	GtkBorder padding;
	gint min_column_width;

	calendar = E_CALENDAR (widget);
	priv = calendar->priv;

	e_calendar_recalc_sizes (calendar);

	min_column_width = e_calendar_calc_min_column_width (calendar);

	if (min_column_width < priv->min_month_width)
		min_column_width = priv->min_month_width;

	style_context = gtk_widget_get_style_context (widget);
	gtk_style_context_get_padding (style_context, gtk_style_context_get_state (style_context), &padding);

	*minimum = *natural = min_column_width * priv->min_cols + padding.left * 2;
}

static void
e_calendar_get_preferred_height (GtkWidget *widget,
                                 gint *minimum,
                                 gint *natural)
{
	ECalendar *calendar;
	ECalendarPrivate *priv;
	GtkStyleContext *style_context;
	GtkBorder padding;

	calendar = E_CALENDAR (widget);
	priv = calendar->priv;

	e_calendar_recalc_sizes (calendar);

	style_context = gtk_widget_get_style_context (widget);
	gtk_style_context_get_padding (style_context, gtk_style_context_get_state (style_context), &padding);

	*minimum = *natural = priv->min_month_height * priv->min_rows + padding.top * 2;
}

static void
e_calendar_size_allocate (GtkWidget *widget,
                          GtkAllocation *allocation)
{
	ECalendar *calendar;
	ECalendarPrivate *priv;
	gint char_height, width, height, space, space_per_cal, space_per_cell;
	gint rows, cols, xthickness, ythickness, old_month_width, min_column_width;
	PangoContext *pango_context;
	PangoFontMetrics *font_metrics;
	GtkStyleContext *style_context;
	GtkBorder padding;

	calendar = E_CALENDAR (widget);
	priv = calendar->priv;

	gtk_widget_set_allocation (widget, allocation);

	style_context = gtk_widget_get_style_context (widget);
	gtk_style_context_get_padding (style_context, gtk_style_context_get_state (style_context), &padding);
	xthickness = padding.left;
	ythickness = padding.top;

	if (gtk_widget_get_realized (widget) && priv->event_window)
		gdk_window_move_resize (
			priv->event_window,
			allocation->x, allocation->y,
			allocation->width, allocation->height);

	/* Set up Pango prerequisites */
	pango_context = gtk_widget_get_pango_context (widget);
	font_metrics = pango_context_get_metrics (
		pango_context, NULL,
		pango_context_get_language (pango_context));

	/*
	 * Calculate the new layout of the calendar.
	 */

	/* Make sure the minimum row width & cell height and the widths of
	 * all the digits and characters are up to date. */
	e_calendar_recalc_sizes (calendar);

	/* Calculate how many rows & cols we can fit in. */
	width = allocation->width;
	height = allocation->height;

	width -= xthickness * 2;
	height -= ythickness * 2;

	if (priv->min_month_height == 0)
		rows = 1;
	else
		rows = height / priv->min_month_height;
	rows = MAX (rows, priv->min_rows);
	if (priv->max_rows > 0)
		rows = MIN (rows, priv->max_rows);

	min_column_width = e_calendar_calc_min_column_width (calendar);

	if (min_column_width < priv->min_month_width)
		min_column_width = priv->min_month_width;

	if (min_column_width == 0)
		cols = 1;
	else
		cols = width / min_column_width;
	cols = MAX (cols, priv->min_cols);
	if (priv->max_cols > 0)
		cols = MIN (cols, priv->max_cols);

	if (rows != priv->rows || cols != priv->cols)
		e_calendar_date_range_changed (calendar);

	priv->rows = rows;
	priv->cols = cols;

	/* Split up the empty space according to the configuration.
	 * If the calendar is set to expand, we divide the space between the
	 * cells and the spaces around the calendar, otherwise we place the
	 * calendars in the center of the available area. */

	char_height =
		PANGO_PIXELS (pango_font_metrics_get_ascent (font_metrics)) +
		PANGO_PIXELS (pango_font_metrics_get_descent (font_metrics));

	old_month_width = priv->month_width;
	priv->month_width = priv->min_month_width;
	priv->month_height = priv->min_month_height;
	priv->cell_width = MAX (priv->max_day_width, (priv->max_digit_width * 2))
		+ E_CALENDAR_MIN_CELL_XPAD;
	priv->cell_height = char_height
		+ E_CALENDAR_MIN_CELL_YPAD;
	priv->month_tpad = 0;
	priv->month_bpad = 0;
	priv->month_lpad = 0;
	priv->month_rpad = 0;

	space = height - priv->rows * priv->month_height;
	if (space > 0) {
		space_per_cal = space / priv->rows;
		priv->month_height += space_per_cal;

		if (priv->expand) {
			space_per_cell = space_per_cal / E_CALENDAR_ROWS_PER_MONTH;
			priv->cell_height += space_per_cell;
			space_per_cal -= space_per_cell * E_CALENDAR_ROWS_PER_MONTH;
		}

		priv->month_tpad = space_per_cal / 2;
		priv->month_bpad = space_per_cal - priv->month_tpad;
	}

	space = width - priv->cols * priv->month_width;
	if (space > 0) {
		space_per_cal = space / priv->cols;
		priv->month_width += space_per_cal;
		space -= space_per_cal * priv->cols;

		if (priv->expand) {
			space_per_cell = space_per_cal / E_CALENDAR_COLS_PER_MONTH;
			priv->cell_width += space_per_cell;
			space_per_cal -= space_per_cell * E_CALENDAR_COLS_PER_MONTH;
		}

		priv->month_lpad = space_per_cal / 2;
		priv->month_rpad = space_per_cal - priv->month_lpad;
	}

	space = MAX (0, space);
	priv->x_offset = space / 2;

	gtk_widget_queue_draw (widget);

	pango_font_metrics_unref (font_metrics);

	if (old_month_width != priv->month_width)
		gtk_widget_queue_resize (widget);

	GTK_WIDGET_CLASS (e_calendar_parent_class)->size_allocate (widget, allocation);
}

/*
 * DRAWING ROUTINES - functions to paint the calendar.
 */
static gboolean
e_calendar_draw (GtkWidget *widget,
                 cairo_t *cr)
{
	ECalendar *calendar;
	GtkStyleContext *style_context;
	gint char_height, row, col, row_y, bar_height, width, height;
	PangoContext *pango_context;
	PangoFontMetrics *font_metrics;
	GdkRGBA bg_color;
	GtkBorder border;

	calendar = E_CALENDAR (widget);

	width = gtk_widget_get_allocated_width (widget);
	height = gtk_widget_get_allocated_height (widget);

	style_context = gtk_widget_get_style_context (widget);

	/* Set up Pango prerequisites */
	pango_context = gtk_widget_get_pango_context (widget);
	/* It's OK when the calendar->priv->font_desc is NUL, then the currently set font is used */
	font_metrics = pango_context_get_metrics (
		pango_context, calendar->priv->font_desc,
		pango_context_get_language (pango_context));

	char_height =
		PANGO_PIXELS (pango_font_metrics_get_ascent (font_metrics)) +
		PANGO_PIXELS (pango_font_metrics_get_descent (font_metrics));

	char_height = e_calendar_get_title_line_height (calendar, char_height);

	e_utils_get_theme_color (widget, "theme_bg_color", E_UTILS_DEFAULT_THEME_BG_COLOR, &bg_color);

	gtk_style_context_get_border (style_context, gtk_style_context_get_state (style_context), &border);

	/* Clear the entire background. */
	cairo_save (cr);
	gdk_cairo_set_source_rgba (cr, &bg_color);
	cairo_rectangle (
		cr, 0, 0,
		width + 1,
		height + 1);
	cairo_fill (cr);
	cairo_restore (cr);

	row_y = border.top;
	bar_height =
		border.top + border.bottom +
		E_CALENDAR_YPAD_ABOVE_MONTH_NAME + char_height +
		E_CALENDAR_YPAD_BELOW_MONTH_NAME;

	for (row = 0; row < calendar->priv->rows; row++) {
		/* Draw the background for the title bars and the shadow around
		 * it, and the vertical lines between columns. */

		cairo_save (cr);
		gdk_cairo_set_source_rgba (cr, &bg_color);
		cairo_rectangle (
			cr, border.left,
			row_y,
			width + 1 -
			(border.left + border.right),
			bar_height);
		cairo_fill (cr);
		cairo_restore (cr);

		gtk_style_context_save (style_context);
		gtk_style_context_add_class (
			style_context, GTK_STYLE_CLASS_HEADER);
		cairo_save (cr);
		gtk_render_frame (
			style_context, cr,
			(gdouble) border.left,
			(gdouble) row_y,
			(gdouble) width + 1 -
				(border.left + border.right),
			(gdouble) bar_height);
		cairo_restore (cr);
		gtk_style_context_restore (style_context);

		for (col = 0; col < calendar->priv->cols; col++) {
			e_calendar_draw_month (
				calendar, cr,
				width, height, row, col);
		}

		row_y += calendar->priv->month_height;
	}

	/* Draw the shadow around the entire calendar. */
	gtk_style_context_save (style_context);
	gtk_style_context_add_class (
		style_context, GTK_STYLE_CLASS_ENTRY);
	cairo_save (cr);
	gtk_render_frame (
		style_context, cr,
		(gdouble) 0,
		(gdouble) 0,
		(gdouble) width + 1,
		(gdouble) height + 1);
	cairo_restore (cr);
	gtk_style_context_restore (style_context);

	pango_font_metrics_unref (font_metrics);

	GTK_WIDGET_CLASS (e_calendar_parent_class)->draw (widget, cr);

	return FALSE;
}

static void
layout_set_day_text (ECalendar *calendar,
                     PangoLayout *layout,
                     GDateWeekday weekday)
{
	const gchar *abbr_name;

	abbr_name = e_get_weekday_name (weekday, TRUE);
	pango_layout_set_text (layout, abbr_name, -1);
}

static void
e_calendar_draw_month (ECalendar *calendar,
                       cairo_t *cr,
                       gint width,
                       gint height,
                       gint row,
                       gint col)
{
	GtkWidget *widget;
	struct tm tmp_tm;
	GdkRectangle clip_rect;
	GDateWeekday start_weekday;
	gint char_height, title_line_height, xthickness, ythickness;
	gint year, month;
	gint month_x, month_y, month_w, month_h;
	gint min_x, max_x, text_x, text_y;
	gint day, cells_x, cells_y, min_cell_width, text_width, arrow_button_size;
	gint clip_width, clip_height;
	gchar buffer[64];
	GDateWeekday weekday;
	PangoContext *pango_context;
	PangoFontMetrics *font_metrics;
	PangoLayout *layout;
	GtkStyleContext *style_context;
	GtkBorder padding;
	PangoFontDescription *font_desc;
	GdkRGBA rgba;

#if 0
	g_print (
		"In e_calendar_draw_month: %i,%i %ix%i row:%i col:%i\n",
		x, y, width, height, row, col);
#endif
	widget = GTK_WIDGET (calendar);

	/* Set up Pango prerequisites */
	font_desc = calendar->priv->font_desc;
	pango_context = gtk_widget_get_pango_context (widget);
	font_metrics = pango_context_get_metrics (
		pango_context, font_desc,
		pango_context_get_language (pango_context));
	if (!font_desc)
		font_desc = pango_context_get_font_description (pango_context);
	font_desc = pango_font_description_copy (font_desc);

	char_height =
		PANGO_PIXELS (pango_font_metrics_get_ascent (font_metrics)) +
		PANGO_PIXELS (pango_font_metrics_get_descent (font_metrics));
	title_line_height = e_calendar_get_title_line_height (calendar, char_height);
	style_context = gtk_widget_get_style_context (widget);
	gtk_style_context_get_padding (style_context, gtk_style_context_get_state (style_context), &padding);
	xthickness = padding.left;
	ythickness = padding.top;
	arrow_button_size =
		PANGO_PIXELS (pango_font_metrics_get_ascent (font_metrics))
		+ PANGO_PIXELS (pango_font_metrics_get_descent (font_metrics))
		+ E_CALENDAR_YPAD_ABOVE_MONTH_NAME
		+ E_CALENDAR_YPAD_BELOW_MONTH_NAME
		+ 2 * xthickness;

	pango_font_metrics_unref (font_metrics);

	/* Calculate the top-left position of the entire month display. */
	month_x = xthickness + calendar->priv->x_offset
		+ ((gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL)
		? (calendar->priv->cols - 1 - col) : col) * calendar->priv->month_width;
	month_w = gtk_widget_get_allocated_width (widget) - xthickness * 2;
	month_w = MAX (MIN (month_w, calendar->priv->month_width), calendar->priv->min_month_width);
	month_y = ythickness + row * calendar->priv->month_height;
	month_h = gtk_widget_get_allocated_height (widget) - ythickness * 2;
	month_h = MAX (MIN (month_h, calendar->priv->month_height), calendar->priv->min_month_height);

	/* Just return if the month is outside the given area. */
	if (month_x >= width || month_x + calendar->priv->month_width <= 0
	    || month_y >= height || month_y + calendar->priv->month_height <= 0) {
		pango_font_description_free (font_desc);
		return;
	}

	month = calendar->priv->month + row * calendar->priv->cols + col;
	year = calendar->priv->year + month / 12;
	month %= 12;

	/* Draw the month name & year, with clipping. Note that the top row
	 * needs extra space around it for the buttons. */

	layout = gtk_widget_create_pango_layout (widget, NULL);

	if (row == 0 && col == 0)
		min_x = E_CALENDAR_XPAD_BEFORE_MONTH_NAME_WITH_BUTTON;
	else
		min_x = E_CALENDAR_XPAD_BEFORE_MONTH_NAME;

	max_x = month_w;
	if (row == 0 && col == 0)
		max_x -= E_CALENDAR_XPAD_AFTER_MONTH_NAME_WITH_BUTTON;
	else
		max_x -= E_CALENDAR_XPAD_AFTER_MONTH_NAME;

	text_y = month_y + padding.top
		+ E_CALENDAR_YPAD_ABOVE_MONTH_NAME
		+ (title_line_height - char_height) / 2;
	clip_rect.x = month_x + min_x;
	clip_rect.x = MAX (0, clip_rect.x);
	clip_rect.y = MAX (0, text_y);

	memset (&tmp_tm, 0, sizeof (tmp_tm));
	tmp_tm.tm_year = year - 1900;
	tmp_tm.tm_mon = month;
	tmp_tm.tm_mday = 1;
	tmp_tm.tm_isdst = -1;
	mktime (&tmp_tm);

	start_weekday = e_weekday_from_tm_wday (tmp_tm.tm_wday);

	if (month_x + max_x - clip_rect.x > 0) {
		cairo_save (cr);

		clip_rect.width = month_x + max_x - clip_rect.x;
		clip_rect.height = text_y + char_height - clip_rect.y;
		gdk_cairo_rectangle (cr, &clip_rect);
		cairo_clip (cr);

		e_utils_get_theme_color (widget, "theme_fg_color", E_UTILS_DEFAULT_THEME_FG_COLOR, &rgba);
		gdk_cairo_set_source_rgba (cr, &rgba);

		if (row == 0 && col == 0) {
			PangoLayout *layout_yr;
			gchar buffer_yr[64];
			gdouble max_width;

			layout_yr = gtk_widget_create_pango_layout (widget, NULL);

			/* This is a strftime() format. %B = Month name. */
			e_utf8_strftime (buffer, sizeof (buffer), e_get_localized_month_name_format (), &tmp_tm);
			/* This is a strftime() format. %Y = Year. */
			e_utf8_strftime (buffer_yr, sizeof (buffer_yr), C_("CalItem", "%Y"), &tmp_tm);

			pango_layout_set_font_description (layout, font_desc);
			pango_layout_set_text (layout, buffer, -1);

			pango_layout_set_font_description (layout_yr, font_desc);
			pango_layout_set_text (layout_yr, buffer_yr, -1);

			if (gtk_widget_get_direction (widget) != GTK_TEXT_DIR_RTL) {
				max_width = calendar->priv->max_month_name_width;
				pango_layout_get_pixel_size (layout, &text_width, NULL);

				cairo_move_to (cr, month_x + min_x + arrow_button_size + (max_width - text_width) / 2, text_y);
				pango_cairo_show_layout (cr, layout);

				max_width = calendar->priv->max_digit_width * 5;
				pango_layout_get_pixel_size (layout_yr, &text_width, NULL);

				cairo_move_to (cr, month_x + month_w - arrow_button_size - (max_width - text_width) / 2 - text_width - min_x, text_y);
				pango_cairo_show_layout (cr, layout_yr);
			} else {
				max_width = calendar->priv->max_digit_width * 5;
				pango_layout_get_pixel_size (layout_yr, &text_width, NULL);

				cairo_move_to (cr, month_x + min_x + arrow_button_size + (max_width - text_width) / 2, text_y);
				pango_cairo_show_layout (cr, layout_yr);

				max_width = calendar->priv->max_month_name_width;
				pango_layout_get_pixel_size (layout, &text_width, NULL);

				cairo_move_to (cr, month_x + month_w - arrow_button_size - (max_width - text_width) / 2 - text_width - min_x, text_y);
				pango_cairo_show_layout (cr, layout);
			}

			g_object_unref (layout_yr);
		} else {
			e_utf8_strftime (buffer, sizeof (buffer), e_get_localized_month_name_with_year_format (), &tmp_tm);

			pango_layout_set_font_description (layout, font_desc);
			pango_layout_set_text (layout, buffer, -1);

			/* Ideally we place the text centered in the month, but we
			 * won't go to the left of the minimum x position. */
			pango_layout_get_pixel_size (layout, &text_width, NULL);
			text_x = (calendar->priv->month_width - text_width) / 2;
			text_x = MAX (min_x, text_x);

			cairo_move_to (cr, month_x + text_x, text_y);
			pango_cairo_show_layout (cr, layout);
		}

		cairo_restore (cr);
	}

	/* Set the clip rectangle for the main month display. */
	clip_rect.x = MAX (0, month_x);
	clip_rect.y = MAX (0, month_y);
	clip_width = month_x + month_w - clip_rect.x;
	clip_height = month_y + month_h - clip_rect.y;

	if (clip_width <= 0 || clip_height <= 0) {
		g_object_unref (layout);
		pango_font_description_free (font_desc);
		return;
	}

	clip_rect.width = clip_width;
	clip_rect.height = clip_height;

	cairo_save (cr);

	gdk_cairo_rectangle (cr, &clip_rect);
	cairo_clip (cr);

	/* Draw the day initials across the top of the month. */
	min_cell_width = MAX (calendar->priv->max_day_width, (calendar->priv->max_digit_width * 2))
		+ E_CALENDAR_MIN_CELL_XPAD;

	cells_x = month_x + E_CALENDAR_XPAD_BEFORE_WEEK_NUMBERS + calendar->priv->month_lpad
		+ E_CALENDAR_XPAD_BEFORE_CELLS;
	if (calendar->priv->show_week_numbers)
		cells_x += calendar->priv->max_week_number_digit_width * 2
			+ E_CALENDAR_XPAD_AFTER_WEEK_NUMBERS + 1;
	text_x = cells_x + calendar->priv->cell_width
		- (calendar->priv->cell_width - min_cell_width) / 2;
	text_x -= E_CALENDAR_MIN_CELL_XPAD / 2;
	text_y = month_y + ythickness * 2
		+ E_CALENDAR_YPAD_ABOVE_MONTH_NAME
		+ title_line_height + E_CALENDAR_YPAD_BELOW_MONTH_NAME
		+ E_CALENDAR_YPAD_ABOVE_DAY_LETTERS + calendar->priv->month_tpad;

	cells_y = text_y + char_height
		+ E_CALENDAR_YPAD_BELOW_DAY_LETTERS + 1
		+ E_CALENDAR_YPAD_ABOVE_CELLS;

	cairo_save (cr);
	e_utils_get_theme_color (widget, "theme_selected_bg_color", E_UTILS_DEFAULT_THEME_SELECTED_BG_COLOR, &rgba);
	gdk_cairo_set_source_rgba (cr, &rgba);
	cairo_rectangle (
		cr, cells_x ,
		text_y - E_CALENDAR_YPAD_ABOVE_CELLS - 1,
			calendar->priv->cell_width * 7  , cells_y - text_y);
	cairo_fill (cr);
	cairo_restore (cr);

	weekday = calendar->priv->week_start_day;
	pango_layout_set_font_description (layout, font_desc);
	if (gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL)
		text_x += (7 - 1) * calendar->priv->cell_width;
	e_utils_get_theme_color (widget, "theme_selected_fg_color,theme_text_color,theme_fg_color", E_UTILS_DEFAULT_THEME_SELECTED_FG_COLOR, &rgba);
	gdk_cairo_set_source_rgba (cr, &rgba);
	for (day = 0; day < 7; day++) {
		cairo_save (cr);
		layout_set_day_text (calendar, layout, weekday);
		cairo_move_to (
			cr,
			text_x - calendar->priv->day_widths[weekday],
			text_y);
		pango_cairo_show_layout (cr, layout);
		text_x += (gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL)
				? -calendar->priv->cell_width : calendar->priv->cell_width;
		cairo_restore (cr);

		weekday = e_weekday_get_next (weekday);
	}

	/* Draw the rectangle around the week number. */
	if (calendar->priv->show_week_numbers) {
		cairo_save (cr);
		e_utils_get_theme_color (widget, "theme_selected_bg_color", E_UTILS_DEFAULT_THEME_SELECTED_BG_COLOR, &rgba);
		gdk_cairo_set_source_rgba (cr, &rgba);
		cairo_rectangle (
			cr, cells_x, cells_y - (cells_y - text_y + 2) ,
				-20, E_CALENDAR_ROWS_PER_MONTH * calendar->priv->cell_height + 18);
		cairo_fill (cr);
		cairo_restore (cr);
	}

	e_calendar_draw_day_numbers (
		calendar, cr, width, height, row, col,
		year, month, start_weekday, cells_x, cells_y);

	g_object_unref (layout);
	cairo_restore (cr);
	pango_font_description_free (font_desc);
}

static const gchar *
get_digit_fomat (void)
{

#ifdef HAVE_GNU_GET_LIBC_VERSION
#include <gnu/libc-version.h>

	const gchar *libc_version = gnu_get_libc_version ();
	gchar **split = g_strsplit (libc_version, ".", -1);
	gint major = 0;
	gint minor = 0;
	gint revision = 0;

	major = atoi (split[0]);
	minor = atoi (split[1]);

	if (g_strv_length (split) > 2)
		revision = atoi (split[2]);
	g_strfreev (split);

	if (major > 2 || minor > 2 || (minor == 2 && revision > 2)) {
		return "%Id";
	}
#endif

	return "%d";
}

static void
e_calendar_draw_day_numbers (ECalendar *calendar,
                             cairo_t *cr,
                             gint width,
                             gint height,
                             gint row,
                             gint col,
                             gint year,
                             gint month,
                             GDateWeekday start_weekday,
                             gint cells_x,
                             gint cells_y)
{
	GtkWidget *widget;
	PangoFontDescription *font_desc;
	GdkRGBA *bg_color, *fg_color, *box_color;
	GdkRGBA rgba;
	struct tm today_tm;
	time_t t;
	gint char_height, min_cell_width, min_cell_height;
	gint day_num, drow, dcol, day_x, day_y;
	gint text_x, text_y;
	gint num_chars, digit;
	gint week_num, mon, days_from_week_start;
	gint years[3], months[3], days_in_month[3];
	gboolean today, selected, has_focus, drop_target = FALSE;
	gboolean bold, italic, draw_day, finished = FALSE;
	gint today_year, today_month, today_mday, month_offset;
	gchar buffer[64];
	gint day_style = 0;
	PangoContext *pango_context;
	PangoFontMetrics *font_metrics;
	PangoLayout *layout;
	PangoAttrList *tnum;
	PangoAttribute *attr;

	widget = GTK_WIDGET (calendar);

	/* Set up Pango prerequisites */
	font_desc = calendar->priv->font_desc;

	pango_context = gtk_widget_get_pango_context (widget);
	font_metrics = pango_context_get_metrics (
		pango_context, font_desc,
		pango_context_get_language (pango_context));
	if (!font_desc)
		font_desc = pango_context_get_font_description (pango_context);
	font_desc = pango_font_description_copy (font_desc);

	char_height =
		PANGO_PIXELS (pango_font_metrics_get_ascent (font_metrics)) +
		PANGO_PIXELS (pango_font_metrics_get_descent (font_metrics));

	min_cell_width = MAX (calendar->priv->max_day_width, (calendar->priv->max_digit_width * 2))
		+ E_CALENDAR_MIN_CELL_XPAD;
	min_cell_height = char_height + E_CALENDAR_MIN_CELL_YPAD;

	layout = gtk_widget_create_pango_layout (GTK_WIDGET (widget), NULL);

	/* Calculate the number of days in the previous, current, and next
	 * months. */
	years[0] = years[1] = years[2] = year;
	months[0] = month - 1;
	months[1] = month;
	months[2] = month + 1;
	if (months[0] == -1) {
		months[0] = 11;
		years[0]--;
	}
	if (months[2] == 12) {
		months[2] = 0;
		years[2]++;
	}

	days_in_month[0] = DAYS_IN_MONTH (years[0], months[0]);
	days_in_month[1] = DAYS_IN_MONTH (years[1], months[1]);
	days_in_month[2] = DAYS_IN_MONTH (years[2], months[2]);

	/* Mon 0 is the previous month, which we may show the end of. Mon 1 is
	 * the current month, and mon 2 is the next month. */
	mon = 0;

	month_offset = row * calendar->priv->cols + col - 1;
	day_num = days_in_month[0];
	days_from_week_start = e_weekday_get_days_between (
		calendar->priv->week_start_day, start_weekday);
	/* For the top-left month we show the end of the previous month, and
	 * if the new month starts on the first day of the week we show a
	 * complete week from the previous month. */
	if (days_from_week_start == 0) {
		if (row == 0 && col == 0) {
			day_num -= 6;
		} else {
			mon++;
			month_offset++;
			day_num = 1;
		}
	} else {
		day_num -= days_from_week_start - 1;
	}

	/* Get today's date, so we can highlight it. */
	if (calendar->priv->time_callback) {
		today_tm = calendar->priv->time_callback (
			calendar, calendar->priv->time_callback_data);
	} else {
		t = time (NULL);
		today_tm = *localtime (&t);
	}
	today_year = today_tm.tm_year + 1900;
	today_month = today_tm.tm_mon;
	today_mday = today_tm.tm_mday;

	/* We usually skip the last days of the previous month (mon = 0),
	 * except for the top-left month displayed. */
	draw_day = (mon == 1 || (row == 0 && col == 0));

	tnum = pango_attr_list_new ();
	attr = pango_attr_font_features_new ("tnum=1");
	pango_attr_list_insert_before (tnum, attr);

	for (drow = 0; drow < 6; drow++) {
		/* Draw the week number. */
		if (calendar->priv->show_week_numbers) {
			week_num = e_calendar_get_week_number (
				calendar, day_num, months[mon], years[mon]);

			text_x = cells_x - E_CALENDAR_XPAD_BEFORE_CELLS - 1
				- E_CALENDAR_XPAD_AFTER_WEEK_NUMBERS;
			text_y = cells_y + drow * calendar->priv->cell_height +
				+ (calendar->priv->cell_height - min_cell_height + 1) / 2;

			num_chars = 0;
			if (week_num >= 10) {
				digit = week_num / 10;
				text_x -= calendar->priv->week_number_digit_widths[digit];
				num_chars += sprintf (
					&buffer[num_chars],
					get_digit_fomat (), digit);
			}

			digit = week_num % 10;
			text_x -= calendar->priv->week_number_digit_widths[digit] + 6;
			num_chars += sprintf (
				&buffer[num_chars],
				get_digit_fomat (), digit);

			cairo_save (cr);
			e_utils_get_theme_color (widget, "theme_selected_fg_color,theme_text_color,theme_fg_color", E_UTILS_DEFAULT_THEME_SELECTED_FG_COLOR, &rgba);
			gdk_cairo_set_source_rgba (cr, &rgba);
			pango_layout_set_font_description (layout, font_desc);
			pango_layout_set_text (layout, buffer, num_chars);
			cairo_move_to (cr, text_x, text_y);
			pango_cairo_update_layout (cr, layout);
			pango_cairo_show_layout (cr, layout);
			cairo_restore (cr);
		}

		for (dcol = 0; dcol < 7; dcol++) {
			if (draw_day) {
				GdkRGBA local_bg_color, local_fg_color;

				day_x = cells_x +
					((gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL)
					? 7 - 1 - dcol : dcol) * calendar->priv->cell_width;

				day_y = cells_y + drow * calendar->priv->cell_height;

				today = years[mon] == today_year
					&& months[mon] == today_month
					&& day_num == today_mday;

				selected = calendar->priv->selection_set
					&& (calendar->priv->selection_start_month_offset < month_offset
					    || (calendar->priv->selection_start_month_offset == month_offset
						&& calendar->priv->selection_start_day <= day_num))
					&& (calendar->priv->selection_end_month_offset > month_offset
					    || (calendar->priv->selection_end_month_offset == month_offset
						&& calendar->priv->selection_end_day >= day_num));

				if (calendar->priv->styles)
					day_style = calendar->priv->styles[(month_offset + 1) * 32 + day_num];

				/* Get the colors & style to use for the day.*/
				has_focus = gtk_widget_has_focus (widget);

				bold = FALSE;
				italic = FALSE;

				if (calendar->priv->style_callback)
					calendar->priv->style_callback (
						calendar,
						 years[mon],
						 months[mon],
						 day_num,
						 day_style,
						 today,
						 mon != 1,
						 selected,
						 has_focus,
						 drop_target,
						 &bg_color,
						 &fg_color,
						 &box_color,
						 &bold,
						 &italic,
						 calendar->priv->style_callback_data);
				else
					e_calendar_get_day_style (
						calendar,
						years[mon],
						months[mon],
						day_num,
						day_style,
						today,
						mon != 1,
						selected,
						has_focus,
						drop_target,
						&bg_color,
						&fg_color,
						&box_color,
						&bold,
						&italic,
						&local_bg_color,
						&local_fg_color);

				/* Draw the background, if set. */
				if (bg_color) {
					cairo_save (cr);
					gdk_cairo_set_source_rgba (cr, bg_color);
					cairo_rectangle (
						cr, day_x , day_y,
						calendar->priv->cell_width,
						calendar->priv->cell_height);
					cairo_fill (cr);
					cairo_restore (cr);
				}

				/* Draw the box, if set. */
				if (box_color) {
					cairo_save (cr);
					gdk_cairo_set_source_rgba (cr, box_color);
					cairo_rectangle (
						cr, day_x , day_y,
						calendar->priv->cell_width - 1,
						calendar->priv->cell_height - 1);
					cairo_stroke (cr);
					cairo_restore (cr);
				}

				/* Draw the 1- or 2-digit day number. */
				day_x += calendar->priv->cell_width -
					(calendar->priv->cell_width -
					min_cell_width) / 2;
				day_x -= E_CALENDAR_MIN_CELL_XPAD / 2;
				day_y += (calendar->priv->cell_height - min_cell_height + 1) / 2;
				day_y += E_CALENDAR_MIN_CELL_YPAD / 2;

				num_chars = 0;
				if (day_num >= 10) {
					digit = day_num / 10;
					day_x -= calendar->priv->digit_widths[digit];
					num_chars += sprintf (
						&buffer[num_chars],
						get_digit_fomat (), digit);
				}

				digit = day_num % 10;
				day_x -= calendar->priv->digit_widths[digit];
				num_chars += sprintf (
					&buffer[num_chars],
					get_digit_fomat (), digit);

				cairo_save (cr);
				if (fg_color) {
					gdk_cairo_set_source_rgba (
						cr, fg_color);
				} else {
					e_utils_get_theme_color (widget, "theme_fg_color", E_UTILS_DEFAULT_THEME_FG_COLOR, &rgba);
					gdk_cairo_set_source_rgba (cr, &rgba);
				}

				if (bold) {
					pango_font_description_set_weight (
						font_desc, PANGO_WEIGHT_BOLD);
				} else {
					pango_font_description_set_weight (
						font_desc, PANGO_WEIGHT_NORMAL);
				}

				if (italic) {
					pango_font_description_set_style (
						font_desc, PANGO_STYLE_ITALIC);
				} else {
					pango_font_description_set_style (
						font_desc, PANGO_STYLE_NORMAL);
				}

				pango_layout_set_font_description (layout, font_desc);
				pango_layout_set_attributes (layout, tnum);
				pango_layout_set_text (layout, buffer, num_chars);
				cairo_move_to (cr, day_x, day_y);
				pango_cairo_update_layout (cr, layout);
				pango_cairo_show_layout (cr, layout);
				cairo_restore (cr);
			}

			/* See if we've reached the end of a month. */
			if (day_num == days_in_month[mon]) {
				month_offset++;
				mon++;
				/* We only draw the start of the next month
				 * for the bottom-right month displayed. */
				if (mon == 2 && (row != calendar->priv->rows - 1
						 || col != calendar->priv->cols - 1)) {
					/* Set a flag so we exit the loop. */
					finished = TRUE;
					break;
				}
				day_num = 1;
				draw_day = TRUE;
			} else {
				day_num++;
			}
		}

		/* Exit the loop if the flag is set. */
		if (finished)
			break;
	}

	/* Reset pango weight and style */
	pango_font_description_set_weight (font_desc, PANGO_WEIGHT_NORMAL);
	pango_font_description_set_style (font_desc, PANGO_STYLE_NORMAL);

	g_object_unref (layout);

	pango_attr_list_unref (tnum);
	pango_font_metrics_unref (font_metrics);
	pango_font_description_free (font_desc);
}

gint
e_calendar_get_week_number (ECalendar *calendar,
                            gint day,
                            gint month,
                            gint year)
{
	GDate date;
	GDateWeekday weekday;
	guint yearday;
	gint week_num;

	g_date_clear (&date, 1);
	g_date_set_dmy (&date, day, month + 1, year);

	weekday = g_date_get_weekday (&date);

	if (g_date_valid_weekday (weekday)) {
		guint days_between;

		/* We want always point to nearest Monday as the first day
		 * of the week regardless of the calendar's week_start_day. */
		if (weekday >= G_DATE_THURSDAY) {
			days_between = e_weekday_get_days_between (
				weekday, G_DATE_MONDAY);
			g_date_add_days (&date, days_between);
		} else {
			days_between = e_weekday_get_days_between (
				G_DATE_MONDAY, weekday);
			g_date_subtract_days (&date, days_between);
		}
	}

	/* Calculate the day of the year, from 0 to 365. */
	yearday = g_date_get_day_of_year (&date) - 1;

	/* If the week starts on or after 29th December, it is week 1 of the
	 * next year, since there are 4 days in the next year. */
	if (g_date_get_month (&date) == 12 && g_date_get_day (&date) >= 29)
		return 1;

	/* Calculate the week number, from 0. */
	week_num = yearday / 7;

	/* If the first week starts on or after Jan 5th, then we need to add
	 * 1 since the previous week will really be the first week. */
	if (yearday % 7 >= 4)
		week_num++;

	/* Add 1 so week numbers are from 1 to 53. */
	return week_num + 1;
}

static void
e_calendar_stop_selecting (ECalendar *calendar,
                           guint32 time)
{
	if (!calendar->priv->selecting)
		return;

	calendar->priv->selecting = FALSE;

	/* If the user selects the grayed dates before the first month or
	 * after the last month, we move backwards or forwards one month.
	 * The set_month () call should take care of updating the selection. */
	if (calendar->priv->selection_end_month_offset == -1)
		e_calendar_set_first_month_with_emit (
			calendar, calendar->priv->year,
			calendar->priv->month - 1, FALSE);
	else if (calendar->priv->selection_start_month_offset == calendar->priv->rows * calendar->priv->cols)
		e_calendar_set_first_month_with_emit (
			calendar, calendar->priv->year,
			calendar->priv->month + 1, FALSE);

	calendar->priv->selection_changed = TRUE;
	g_clear_pointer (&calendar->priv->selecting_axis, g_free);

	e_calendar_queue_signal_emission (calendar);
	gtk_widget_queue_draw (GTK_WIDGET (calendar));
}

static void
e_calendar_selection_add_days (ECalendar *calendar,
                               gint n_days,
                               gboolean multi_selection)
{
	GDate gdate_start, gdate_end;

	g_return_if_fail (E_IS_CALENDAR (calendar));

	if (!e_calendar_get_selection (calendar, &gdate_start, &gdate_end)) {
		/* We set the date to the first day of the month */
		g_date_set_dmy (&gdate_start, 1, calendar->priv->month + 1, calendar->priv->year);
		gdate_end = gdate_start;
	}

	if (multi_selection && calendar->priv->max_days_selected > 1) {
		gint days_between;

		days_between = g_date_days_between (&gdate_start, &gdate_end);
		if (!calendar->priv->selecting_axis) {
			calendar->priv->selecting_axis = g_new (GDate, 1);
			*(calendar->priv->selecting_axis) = gdate_start;
		}
		if ((days_between != 0 &&
		     g_date_compare (calendar->priv->selecting_axis, &gdate_end) == 0) ||
		    (days_between == 0 && n_days < 0)) {
			if (days_between - n_days > calendar->priv->max_days_selected - 1)
				n_days = days_between + 1 - calendar->priv->max_days_selected;
			if (n_days >= 0)
				g_date_add_days (&gdate_start, n_days);
			else
				g_date_subtract_days (&gdate_start, -n_days);
		}
		else {
			if (days_between + n_days > calendar->priv->max_days_selected - 1)
				n_days = calendar->priv->max_days_selected - 1 - days_between;
			if (n_days >= 0)
				g_date_add_days (&gdate_end, n_days);
			else
				g_date_subtract_days (&gdate_end, -n_days);
		}

		if (g_date_compare (&gdate_end, &gdate_start) < 0) {
			GDate tmp_date;
			tmp_date = gdate_start;
			gdate_start = gdate_end;
			gdate_end = tmp_date;
		}
	}
	else {
		/* clear "selecting_axis", it is only for mulit-selecting */
		g_clear_pointer (&calendar->priv->selecting_axis, g_free);
		if (n_days >= 0)
			g_date_add_days (&gdate_start, n_days);
		else
			g_date_subtract_days (&gdate_start, -n_days);
		gdate_end = gdate_start;
	}

	calendar->priv->selecting = TRUE;

	e_calendar_set_selection_if_emission (
		calendar, &gdate_start, &gdate_end, FALSE);

	g_signal_emit_by_name (calendar, "selection_preview_changed");
}

static gboolean
e_calendar_key_press_event (GtkWidget *widget,
                            GdkEventKey *event)
{
	ECalendar *calendar;
	guint keyval = 0;
	GdkModifierType state = 0;
	gboolean is_rtl;
	gboolean multi_selection;

	calendar = E_CALENDAR (widget);

	gdk_event_get_keyval ((GdkEvent *) event, &keyval);
	gdk_event_get_state ((GdkEvent *) event, &state);

	if (state & GDK_CONTROL_MASK ||
	    state & GDK_MOD1_MASK)
		return FALSE;

	is_rtl = gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL;
	multi_selection = state & GDK_SHIFT_MASK;

	switch (keyval) {
	case GDK_KEY_Up:
		e_calendar_selection_add_days (
			calendar, -7,
			multi_selection);
		break;
	case GDK_KEY_Down:
		e_calendar_selection_add_days (
			calendar, 7,
			multi_selection);
		break;
	case GDK_KEY_Left:
		e_calendar_selection_add_days (
			calendar, is_rtl ? 1 : -1,
			multi_selection);
		break;
	case GDK_KEY_Right:
		e_calendar_selection_add_days (
			calendar, is_rtl ? -1 : 1,
			multi_selection);
		break;
	case GDK_KEY_space:
	case GDK_KEY_Return:
	case GDK_KEY_KP_Enter:
		e_calendar_stop_selecting (calendar, gdk_event_get_time ((GdkEvent *) event));
		break;
	default:
		return FALSE;
	}
	return TRUE;
}

static gboolean
e_calendar_button_press_event (GtkWidget *widget,
                               GdkEventButton *event)
{
	return e_calendar_button_press (E_CALENDAR (widget), (GdkEvent *) event);
}

static gboolean
e_calendar_button_release_event (GtkWidget *widget,
                                 GdkEventButton *event)
{
	return e_calendar_button_release (E_CALENDAR (widget), (GdkEvent *) event);
}

static gboolean
e_calendar_motion_notify_event (GtkWidget *widget,
                                GdkEventMotion *event)
{
	return e_calendar_motion (E_CALENDAR (widget), (GdkEvent *) event);
}

static gboolean
e_calendar_focus_in_event (GtkWidget *widget,
                           GdkEventFocus *event)
{
	gtk_widget_queue_draw (widget);

	return FALSE;
}

static gboolean
e_calendar_focus_out_event (GtkWidget *widget,
                            GdkEventFocus *event)
{
	gtk_widget_queue_draw (widget);

	return FALSE;
}

/* This checks if any fonts have changed, and if so it recalculates the
 * text sizes and the minimum month size. */
static void
e_calendar_recalc_sizes (ECalendar *calendar)
{
	gint max_day_width, digit, max_digit_width, max_week_number_digit_width;
	gint char_height, title_line_height, width, min_cell_width, min_cell_height;
	gchar buffer[64];
	struct tm tmp_tm;
	PangoFontDescription *font_desc, *wkfont_desc;
	PangoContext *pango_context;
	PangoFontMetrics *font_metrics;
	PangoLayout *layout;
	PangoAttrList *tnum;
	PangoAttribute *attr;
	GDateWeekday weekday;
	GtkWidget *widget;
	GtkStyleContext *style_context;
	GtkBorder padding;

	widget = GTK_WIDGET (calendar);
	style_context = gtk_widget_get_style_context (widget);
	gtk_style_context_get_padding (style_context, gtk_style_context_get_state (style_context), &padding);

	/* Set up Pango prerequisites */
	font_desc = calendar->priv->font_desc;
	wkfont_desc = calendar->priv->week_number_font_desc;

	pango_context = gtk_widget_create_pango_context (widget);
	font_metrics = pango_context_get_metrics (
		pango_context, font_desc,
		pango_context_get_language (pango_context));
	if (!font_desc)
		font_desc = pango_context_get_font_description (pango_context);
	font_desc = pango_font_description_copy (font_desc);
	layout = pango_layout_new (pango_context);

	char_height =
		PANGO_PIXELS (pango_font_metrics_get_ascent (font_metrics)) +
		PANGO_PIXELS (pango_font_metrics_get_descent (font_metrics));
	title_line_height = e_calendar_get_title_line_height (calendar, char_height);

	max_day_width = 0;
	for (weekday = G_DATE_MONDAY; weekday <= G_DATE_SUNDAY; weekday++) {
		layout_set_day_text (calendar, layout, weekday);
		pango_layout_get_pixel_size (layout, &width, NULL);

		calendar->priv->day_widths[weekday] = width;
		max_day_width = MAX (max_day_width, width);
	}
	calendar->priv->max_day_width = max_day_width;

	tnum = pango_attr_list_new ();
	attr = pango_attr_font_features_new ("tnum=1");
	pango_attr_list_insert_before (tnum, attr);
	pango_layout_set_attributes (layout, tnum);
	pango_attr_list_unref (tnum);

	max_digit_width = 0;
	max_week_number_digit_width = 0;
	for (digit = 0; digit < 10; digit++) {
		gchar locale_digit[5];
		gint locale_digit_len;

		locale_digit_len = sprintf (locale_digit, get_digit_fomat (), digit);

		pango_layout_set_text (layout, locale_digit, locale_digit_len);
		pango_layout_get_pixel_size (layout, &width, NULL);

		calendar->priv->digit_widths[digit] = width;
		max_digit_width = MAX (max_digit_width, width);

		if (wkfont_desc) {
			pango_context_set_font_description (pango_context, wkfont_desc);
			pango_layout_context_changed (layout);

			pango_layout_set_text (layout, locale_digit, locale_digit_len);
			pango_layout_get_pixel_size (layout, &width, NULL);

			calendar->priv->week_number_digit_widths[digit] = width;
			max_week_number_digit_width = MAX (max_week_number_digit_width, width);

			pango_context_set_font_description (pango_context, font_desc);
			pango_layout_context_changed (layout);
		} else {
			calendar->priv->week_number_digit_widths[digit] = width;
			max_week_number_digit_width = max_digit_width;
		}
	}
	calendar->priv->max_digit_width = max_digit_width;
	calendar->priv->max_week_number_digit_width = max_week_number_digit_width;

	min_cell_width = MAX (calendar->priv->max_day_width, (calendar->priv->max_digit_width * 2))
		+ E_CALENDAR_MIN_CELL_XPAD;
	min_cell_height = char_height + E_CALENDAR_MIN_CELL_YPAD;

	calendar->priv->min_month_width = E_CALENDAR_XPAD_BEFORE_WEEK_NUMBERS
		+ E_CALENDAR_XPAD_BEFORE_CELLS + min_cell_width * 7
		+ E_CALENDAR_XPAD_AFTER_CELLS;
	if (calendar->priv->show_week_numbers) {
		calendar->priv->min_month_width += calendar->priv->max_week_number_digit_width * 2
			+ E_CALENDAR_XPAD_AFTER_WEEK_NUMBERS + 1;
	}

	calendar->priv->min_month_height = padding.top * 2
		+ E_CALENDAR_YPAD_ABOVE_MONTH_NAME + title_line_height
		+ E_CALENDAR_YPAD_BELOW_MONTH_NAME + 1
		+ E_CALENDAR_YPAD_ABOVE_DAY_LETTERS
		+ char_height + E_CALENDAR_YPAD_BELOW_DAY_LETTERS + 1
		+ E_CALENDAR_YPAD_ABOVE_CELLS + min_cell_height * 6
		+ E_CALENDAR_YPAD_BELOW_CELLS;

	calendar->priv->max_month_name_width = 50;
	memset (&tmp_tm, 0, sizeof (tmp_tm));
	tmp_tm.tm_year = 2000 - 100;
	tmp_tm.tm_mday = 1;
	tmp_tm.tm_isdst = -1;
	for (tmp_tm.tm_mon = 0; tmp_tm.tm_mon < 12; tmp_tm.tm_mon++) {
		mktime (&tmp_tm);

		e_utf8_strftime (buffer, sizeof (buffer), e_get_localized_month_name_format (), &tmp_tm);

		pango_layout_set_text (layout, buffer, -1);
		pango_layout_get_pixel_size (layout, &width, NULL);

		if (width > calendar->priv->max_month_name_width)
			calendar->priv->max_month_name_width = width;
	}

	g_object_unref (layout);
	g_object_unref (pango_context);
	pango_font_metrics_unref (font_metrics);
	pango_font_description_free (font_desc);
}

static void
e_calendar_get_day_style (ECalendar *calendar,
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
                          GdkRGBA *local_bg_color,
                          GdkRGBA *local_fg_color)
{
	GtkWidget *widget;

	widget = GTK_WIDGET (calendar);

	*bg_color = NULL;
	*fg_color = NULL;
	*box_color = NULL;

	*bold = (day_style & E_CALENDAR_MARK_BOLD) ==
		E_CALENDAR_MARK_BOLD;
	*italic = (day_style & E_CALENDAR_MARK_ITALIC) ==
		E_CALENDAR_MARK_ITALIC;

	if (today)
		*box_color = &calendar->priv->colors[E_CALENDAR_COLOR_TODAY_BOX];

	if (prev_or_next_month) {
		*fg_color = local_fg_color;
		e_utils_get_theme_color (widget, "theme_fg_color", E_UTILS_DEFAULT_THEME_FG_COLOR, local_fg_color);
	}

	if (selected) {
		*bg_color = local_bg_color;
		*fg_color = local_fg_color;

		if (has_focus) {
			e_utils_get_theme_color (widget, "theme_selected_bg_color", E_UTILS_DEFAULT_THEME_SELECTED_BG_COLOR, local_bg_color);
			e_utils_get_theme_color (widget, "theme_selected_fg_color", E_UTILS_DEFAULT_THEME_SELECTED_FG_COLOR, local_fg_color);
		} else {
			GdkRGBA base_bg;

			e_utils_get_theme_color (widget, "theme_unfocused_selected_bg_color,theme_selected_bg_color", E_UTILS_DEFAULT_THEME_UNFOCUSED_SELECTED_BG_COLOR, local_bg_color);
			e_utils_get_theme_color (widget, "theme_unfocused_selected_fg_color,theme_selected_fg_color", E_UTILS_DEFAULT_THEME_UNFOCUSED_SELECTED_FG_COLOR, local_fg_color);

			e_utils_get_theme_color (widget, "theme_base_color", E_UTILS_DEFAULT_THEME_BASE_COLOR, &base_bg);

			if (local_bg_color->red == base_bg.red &&
			    local_bg_color->green == base_bg.green &&
			    local_bg_color->blue == base_bg.blue) {
				e_utils_get_theme_color (widget, "theme_selected_bg_color", E_UTILS_DEFAULT_THEME_SELECTED_BG_COLOR, local_bg_color);
				e_utils_get_theme_color (widget, "theme_selected_fg_color", E_UTILS_DEFAULT_THEME_SELECTED_FG_COLOR, local_fg_color);
			}
		}
	}
}

static gboolean
e_calendar_button_press (ECalendar *calendar,
                         GdkEvent *button_event)
{
	guint event_button = 0;
	gdouble event_x_win = 0;
	gdouble event_y_win = 0;
	gint month_offset, day, add_days = 0;
	gboolean all_week, round_up_end = FALSE, round_down_start = FALSE;

	if (!gtk_widget_has_focus (GTK_WIDGET (calendar)))
		gtk_widget_grab_focus (GTK_WIDGET (calendar));

	gdk_event_get_button (button_event, &event_button);
	gdk_event_get_coords (button_event, &event_x_win, &event_y_win);

	if (event_button == 4)
		e_calendar_set_first_month_with_emit (
			calendar, calendar->priv->year,
			calendar->priv->month - 1, TRUE);
	else if (event_button == 5)
		e_calendar_set_first_month_with_emit (
			calendar, calendar->priv->year,
			calendar->priv->month + 1, TRUE);

	if (!e_calendar_convert_position_to_day (calendar,
						      event_x_win,
						      event_y_win,
						      TRUE,
						      &month_offset, &day,
						      &all_week))
		return FALSE;

	if (event_button == GDK_BUTTON_SECONDARY && day == -1
	    && e_calendar_get_display_popup (calendar)) {
		e_calendar_show_popup_menu (
			calendar, button_event, month_offset);
		return TRUE;
	}

	if (event_button != GDK_BUTTON_PRIMARY || day == -1)
		return FALSE;

	if (calendar->priv->max_days_selected < 1)
		return TRUE;

	if (all_week && calendar->priv->keep_wdays_on_weeknum_click) {
		gint tmp_start_moff, tmp_start_day;

		tmp_start_moff = calendar->priv->selection_start_month_offset;
		tmp_start_day = calendar->priv->selection_start_day;
		e_calendar_round_down_selection (
			calendar, &tmp_start_moff, &tmp_start_day);

		e_calendar_round_down_selection (calendar, &month_offset, &day);
		month_offset += calendar->priv->selection_start_month_offset - tmp_start_moff;
		day += calendar->priv->selection_start_day - tmp_start_day;

		/* keep same count of days selected */
		add_days = e_calendar_get_inclusive_days (
			calendar,
			calendar->priv->selection_start_month_offset,
			calendar->priv->selection_start_day,
			calendar->priv->selection_end_month_offset,
			calendar->priv->selection_end_day) - 1;
	}

	calendar->priv->selection_set = TRUE;
	calendar->priv->selection_start_month_offset = month_offset;
	calendar->priv->selection_start_day = day;
	calendar->priv->selection_end_month_offset = month_offset;
	calendar->priv->selection_end_day = day;

	if (add_days > 0)
		e_calendar_add_days_to_selection (calendar, add_days);

	calendar->priv->selection_real_start_month_offset = month_offset;
	calendar->priv->selection_real_start_day = day;

	calendar->priv->selection_from_full_week = FALSE;
	calendar->priv->selecting = TRUE;
	calendar->priv->selection_dragging_end = TRUE;

	if (all_week && !calendar->priv->keep_wdays_on_weeknum_click) {
		calendar->priv->selection_from_full_week = TRUE;
		round_up_end = TRUE;
	}

	if (calendar->priv->days_to_start_week_selection == 1) {
		round_down_start = TRUE;
		round_up_end = TRUE;
	}

	/* Don't round up or down if we can't select a week or more,
	 * or when keeping week days. */
	if (calendar->priv->max_days_selected < 7 ||
		(all_week && calendar->priv->keep_wdays_on_weeknum_click)) {
		round_down_start = FALSE;
		round_up_end = FALSE;
	}

	if (round_up_end)
		e_calendar_round_up_selection (
			calendar, &calendar->priv->selection_end_month_offset,
			&calendar->priv->selection_end_day);

	if (round_down_start)
		e_calendar_round_down_selection (
			calendar, &calendar->priv->selection_start_month_offset,
			&calendar->priv->selection_start_day);

	gtk_widget_queue_draw (GTK_WIDGET (calendar));

	return TRUE;
}

static gboolean
e_calendar_button_release (ECalendar *calendar,
                           GdkEvent *button_event)
{
	guint32 event_time;

	event_time = gdk_event_get_time (button_event);
	e_calendar_stop_selecting (calendar, event_time);

	return FALSE;
}

static gboolean
e_calendar_motion (ECalendar *calendar,
                   GdkEvent *event)
{
	gint start_month, start_day, end_month, end_day, month_offset, day;
	gint tmp_month, tmp_day, days_in_selection;
	gboolean all_week, round_up_end = FALSE, round_down_start = FALSE;
	gdouble x = 0, y = 0;

	if (!calendar->priv->selecting)
		return FALSE;

	gdk_event_get_coords (event, &x, &y);
	if (!e_calendar_convert_position_to_day (calendar,
						      x,
						      y,
						      TRUE,
						      &month_offset, &day,
						      &all_week))
		return FALSE;

	if (day == -1)
		return FALSE;

	if (calendar->priv->selection_dragging_end) {
		start_month = calendar->priv->selection_real_start_month_offset;
		start_day = calendar->priv->selection_real_start_day;
		end_month = month_offset;
		end_day = day;
	} else {
		start_month = month_offset;
		start_day = day;
		end_month = calendar->priv->selection_real_start_month_offset;
		end_day = calendar->priv->selection_real_start_day;
	}

	if (start_month > end_month || (start_month == end_month
					&& start_day > end_day)) {
		tmp_month = start_month;
		tmp_day = start_day;
		start_month = end_month;
		start_day = end_day;
		end_month = tmp_month;
		end_day = tmp_day;

		calendar->priv->selection_dragging_end =
			!calendar->priv->selection_dragging_end;
	}

	if (calendar->priv->days_to_start_week_selection > 0) {
		days_in_selection = e_calendar_get_inclusive_days (
			calendar, start_month, start_day, end_month, end_day);
		if (days_in_selection >= calendar->priv->days_to_start_week_selection) {
			round_down_start = TRUE;
			round_up_end = TRUE;
		}
	}

	/* If we are over a week number and we are dragging the end of the
	 * selection, we round up to the end of this week. */
	if (all_week && calendar->priv->selection_dragging_end)
		round_up_end = TRUE;

	/* If the selection was started from a week number and we are dragging
	 * the start of the selection, we need to round up the end to include
	 * all of the original week selected. */
	if (calendar->priv->selection_from_full_week
	    && !calendar->priv->selection_dragging_end)
			round_up_end = TRUE;

	/* Don't round up or down if we can't select a week or more. */
	if (calendar->priv->max_days_selected < 7) {
		round_down_start = FALSE;
		round_up_end = FALSE;
	}

	if (round_up_end)
		e_calendar_round_up_selection (
			calendar, &end_month,
			&end_day);
	if (round_down_start)
		e_calendar_round_down_selection (
			calendar, &start_month,
			&start_day);

	/* Check we don't go over the maximum number of days to select. */
	if (calendar->priv->selection_dragging_end) {
		e_calendar_check_selection_end (
			calendar,
			start_month,
			start_day,
			&end_month,
			&end_day);
	} else {
		e_calendar_check_selection_start (
			calendar,
			&start_month,
			&start_day,
			end_month,
			end_day);
	}

	if (start_month == calendar->priv->selection_start_month_offset
	    && start_day == calendar->priv->selection_start_day
	    && end_month == calendar->priv->selection_end_month_offset
	    && end_day == calendar->priv->selection_end_day)
		return FALSE;

	calendar->priv->selection_start_month_offset = start_month;
	calendar->priv->selection_start_day = start_day;
	calendar->priv->selection_end_month_offset = end_month;
	calendar->priv->selection_end_day = end_day;

	gtk_widget_queue_draw (GTK_WIDGET (calendar));

	return TRUE;
}

static void
e_calendar_check_selection_end (ECalendar *calendar,
                                gint start_month,
                                gint start_day,
                                gint *end_month,
                                gint *end_day)
{
	gint year, month, max_month, max_day, days_in_month;

	if (calendar->priv->max_days_selected <= 0)
		return;

	year = calendar->priv->year;
	month = calendar->priv->month + start_month;
	e_calendar_normalize_date (calendar, &year, &month);

	max_month = start_month;
	max_day = start_day + calendar->priv->max_days_selected - 1;

	for (;;) {
		days_in_month = DAYS_IN_MONTH (year, month);
		if (max_day <= days_in_month)
			break;
		max_month++;
		month++;
		if (month == 12) {
			year++;
			month = 0;
		}
		max_day -= days_in_month;
	}

	if (*end_month > max_month) {
		*end_month = max_month;
		*end_day = max_day;
	} else if (*end_month == max_month && *end_day > max_day) {
		*end_day = max_day;
	}
}

static void
e_calendar_check_selection_start (ECalendar *calendar,
                                  gint *start_month,
                                  gint *start_day,
                                  gint end_month,
                                  gint end_day)
{
	gint year, month, min_month, min_day, days_in_month;

	if (calendar->priv->max_days_selected <= 0)
		return;

	year = calendar->priv->year;
	month = calendar->priv->month + end_month;
	e_calendar_normalize_date (calendar, &year, &month);

	min_month = end_month;
	min_day = end_day - calendar->priv->max_days_selected + 1;

	while (min_day <= 0) {
		min_month--;
		month--;
		if (month == -1) {
			year--;
			month = 11;
		}
		days_in_month = DAYS_IN_MONTH (year, month);
		min_day += days_in_month;
	}

	if (*start_month < min_month) {
		*start_month = min_month;
		*start_day = min_day;
	} else if (*start_month == min_month && *start_day < min_day) {
		*start_day = min_day;
	}
}

/* Converts a position within the calendar to a month & day.
 * The month returned is 0 for the top-left month displayed.
 * If the position is over the month heading -1 is returned for the day.
 * If the position is over a week number the first day of the week is returned
 * and entire_week is set to TRUE.
 * It returns FALSE if the position is completely outside all months. */
static gboolean
e_calendar_convert_position_to_day (ECalendar *calendar,
                                    gint event_x,
                                    gint event_y,
                                    gboolean round_empty_positions,
                                    gint *month_offset,
                                    gint *day,
                                    gboolean *entire_week)
{
	GtkWidget *widget;
	GtkStyleContext *style_context;
	GtkBorder padding;
	gint xthickness, ythickness, char_height, title_line_height;
	gint x, y, row, col, cells_x, cells_y, day_row, day_col;
	gint first_day_offset, days_in_month, days_in_prev_month;
	gint week_num_x1, week_num_x2;
	PangoContext *pango_context;
	PangoFontMetrics *font_metrics;

	widget = GTK_WIDGET (calendar);
	style_context = gtk_widget_get_style_context (widget);
	gtk_style_context_get_padding (style_context, gtk_style_context_get_state (style_context), &padding);

	pango_context = gtk_widget_create_pango_context (widget);
	font_metrics = pango_context_get_metrics (
		pango_context, calendar->priv->font_desc,
		pango_context_get_language (pango_context));

	char_height =
		PANGO_PIXELS (pango_font_metrics_get_ascent (font_metrics)) +
		PANGO_PIXELS (pango_font_metrics_get_descent (font_metrics));
	title_line_height = e_calendar_get_title_line_height (calendar, char_height);
	xthickness = padding.left;
	ythickness = padding.top;

	pango_font_metrics_unref (font_metrics);
	g_object_unref (pango_context);

	*entire_week = FALSE;

	x = event_x - xthickness - calendar->priv->x_offset;
	y = event_y - ythickness;

	if (x < 0 || y < 0)
		return FALSE;

	row = y / calendar->priv->month_height;
	col = x / calendar->priv->month_width;

	if (row >= calendar->priv->rows || col >= calendar->priv->cols)
		return FALSE;
	if (gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL)
		col = calendar->priv->cols - 1 - col;

	*month_offset = row * calendar->priv->cols + col;

	x = x % calendar->priv->month_width;
	y = y % calendar->priv->month_height;

	if (y < ythickness * 2 + E_CALENDAR_YPAD_ABOVE_MONTH_NAME
	    + title_line_height + E_CALENDAR_YPAD_BELOW_MONTH_NAME) {
		*day = -1;
		return TRUE;
	}

	cells_y = ythickness * 2 + E_CALENDAR_YPAD_ABOVE_MONTH_NAME
		+ title_line_height + E_CALENDAR_YPAD_BELOW_MONTH_NAME
		+ E_CALENDAR_YPAD_ABOVE_DAY_LETTERS + calendar->priv->month_tpad
		+ char_height + E_CALENDAR_YPAD_BELOW_DAY_LETTERS + 1
		+ E_CALENDAR_YPAD_ABOVE_CELLS;
	y -= cells_y;
	if (y < 0)
		return FALSE;
	day_row = y / calendar->priv->cell_height;
	if (day_row >= E_CALENDAR_ROWS_PER_MONTH)
		return FALSE;

	week_num_x1 = E_CALENDAR_XPAD_BEFORE_WEEK_NUMBERS + calendar->priv->month_lpad;

	if (calendar->priv->show_week_numbers) {
		week_num_x2 = week_num_x1
			+ calendar->priv->max_week_number_digit_width * 2;
		if (x >= week_num_x1 && x < week_num_x2)
			*entire_week = TRUE;
		cells_x = week_num_x2 + E_CALENDAR_XPAD_AFTER_WEEK_NUMBERS + 1;
	} else {
		cells_x = week_num_x1;
	}

	if (*entire_week) {
		day_col = 0;
	} else {
		cells_x += E_CALENDAR_XPAD_BEFORE_CELLS;
		x -= cells_x;
		if (x < 0)
			return FALSE;
		day_col = x / calendar->priv->cell_width;
		if (gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL)
			day_col = E_CALENDAR_COLS_PER_MONTH - 1 - day_col;
		if (day_col >= E_CALENDAR_COLS_PER_MONTH)
			return FALSE;
	}

	*day = day_row * E_CALENDAR_COLS_PER_MONTH + day_col;

	e_calendar_get_month_info (
		calendar, row, col, &first_day_offset,
		&days_in_month, &days_in_prev_month);
	if (*day < first_day_offset) {
		if (*entire_week || (row == 0 && col == 0)) {
			(*month_offset)--;
			*day = days_in_prev_month + 1 - first_day_offset
				+ *day;
			return TRUE;
		} else if (round_empty_positions) {
			*day = first_day_offset;
		} else {
			return FALSE;
		}
	}

	*day -= first_day_offset - 1;

	if (*day > days_in_month) {
		if (row == calendar->priv->rows - 1 && col == calendar->priv->cols - 1) {
			(*month_offset)++;
			*day -= days_in_month;
			return TRUE;
		} else if (round_empty_positions) {
			*day = days_in_month;
		} else {
			return FALSE;
		}
	}

	return TRUE;
}

static void
e_calendar_get_month_info (ECalendar *calendar,
                           gint row,
                           gint col,
                           gint *first_day_offset,
                           gint *days_in_month,
                           gint *days_in_prev_month)
{
	GDateWeekday start_weekday;
	gint year, month, first_day_of_month;
	struct tm tmp_tm = { 0 };

	month = calendar->priv->month + row * calendar->priv->cols + col;
	year = calendar->priv->year + month / 12;
	month = month % 12;

	*days_in_month = DAYS_IN_MONTH (year, month);
	if (month == 0)
		*days_in_prev_month = DAYS_IN_MONTH (year - 1, 11);
	else
		*days_in_prev_month = DAYS_IN_MONTH (year, month - 1);

	tmp_tm.tm_year = year - 1900;
	tmp_tm.tm_mon = month;
	tmp_tm.tm_mday = 1;
	tmp_tm.tm_isdst = -1;
	mktime (&tmp_tm);

	start_weekday = e_weekday_from_tm_wday (tmp_tm.tm_wday);

	first_day_of_month = e_weekday_get_days_between (
		calendar->priv->week_start_day, start_weekday);

	if (row == 0 && col == 0 && first_day_of_month == 0)
		*first_day_offset = 7;
	else
		*first_day_offset = first_day_of_month;
}

void
e_calendar_get_first_month (ECalendar *calendar,
                            gint *year,
                            gint *month)
{
	*year = calendar->priv->year;
	*month = calendar->priv->month;
}

gboolean
e_calendar_convert_position_to_date (ECalendar *calendar,
                                     gint event_x,
                                     gint event_y,
                                     GDate *date)
{
	gint month_offset = -1;
	gint day = -1, dday, dmonth, dyear;
	gboolean entire_week = FALSE;

	g_return_val_if_fail (E_IS_CALENDAR (calendar), FALSE);
	g_return_val_if_fail (date != NULL, FALSE);

	if (calendar->priv->rows == 0 || calendar->priv->cols == 0)
		return FALSE;

	if (!e_calendar_convert_position_to_day (calendar, event_x, event_y, FALSE, &month_offset, &day, &entire_week) ||
	    day < 0 || entire_week)
		return FALSE;

	dyear = calendar->priv->year;
	dmonth = calendar->priv->month + month_offset;
	e_calendar_normalize_date (calendar, &dyear, &dmonth);
	dday = day;

	g_date_set_dmy (date, dday, dmonth + 1, dyear);

	return g_date_valid (date);
}

static void
e_calendar_preserve_day_selection (ECalendar *calendar,
                                   gint selected_day,
                                   gint *month_offset,
                                   gint *day)
{
	gint year, month, weekday, days, days_in_month;
	struct tm tmp_tm = { 0 };

	year = calendar->priv->year;
	month = calendar->priv->month + *month_offset;
	e_calendar_normalize_date (calendar, &year, &month);

	tmp_tm.tm_year = year - 1900;
	tmp_tm.tm_mon = month;
	tmp_tm.tm_mday = *day;
	tmp_tm.tm_isdst = -1;
	mktime (&tmp_tm);

	/* Convert to 0 (Monday) to 6 (Sunday). */
	weekday = (tmp_tm.tm_wday + 6) % 7;

	/* Calculate how many days to the start of the row. */
	days = (weekday + 7 - selected_day) % 7;

	*day -= days;
	if (*day <= 0) {
		month--;
		if (month == -1) {
			year--;
			month = 11;
		}
		days_in_month = DAYS_IN_MONTH (year, month);
		(*month_offset)--;
		*day += days_in_month;
	}
}

/* This also handles values of month < 0 or > 11 by updating the year. */
static void
e_calendar_set_first_month_with_emit (ECalendar *calendar,
                                      gint year,
                                      gint month,
                                      gboolean emit_date_range_moved)
{
	gint new_year, new_month, months_diff, num_months;
	gint old_days_in_selection, new_days_in_selection;

	new_year = year;
	new_month = month;
	e_calendar_normalize_date (calendar, &new_year, &new_month);

	if (calendar->priv->year == new_year && calendar->priv->month == new_month)
		return;

	/* Update the selection. */
	num_months = calendar->priv->rows * calendar->priv->cols;
	months_diff = (new_year - calendar->priv->year) * 12
		+ new_month - calendar->priv->month;

	if (calendar->priv->selection_set) {
		if (!calendar->priv->move_selection_when_moving
		    || (calendar->priv->selection_start_month_offset - months_diff >= 0
			&& calendar->priv->selection_end_month_offset - months_diff < num_months)) {
			calendar->priv->selection_start_month_offset -= months_diff;
			calendar->priv->selection_end_month_offset -= months_diff;
			calendar->priv->selection_real_start_month_offset -= months_diff;

			calendar->priv->year = new_year;
			calendar->priv->month = new_month;
		} else {
			gint selected_day;
			struct tm tmp_tm = { 0 };

			old_days_in_selection = e_calendar_get_inclusive_days (
				calendar,
				calendar->priv->selection_start_month_offset,
				calendar->priv->selection_start_day,
				calendar->priv->selection_end_month_offset,
				calendar->priv->selection_end_day);

			/* Calculate the currently selected day */
			tmp_tm.tm_year = calendar->priv->year - 1900;
			tmp_tm.tm_mon = calendar->priv->month + calendar->priv->selection_start_month_offset;
			tmp_tm.tm_mday = calendar->priv->selection_start_day;
			tmp_tm.tm_isdst = -1;
			mktime (&tmp_tm);

			selected_day = (tmp_tm.tm_wday + 6) % 7;

			/* Make sure the selection will be displayed. */
			if (calendar->priv->selection_start_month_offset < 0
			    || calendar->priv->selection_start_month_offset >= num_months) {
				calendar->priv->selection_end_month_offset -=
					calendar->priv->selection_start_month_offset;
				calendar->priv->selection_start_month_offset = 0;
			}

			/* We want to ensure that the same number of days are
			 * selected after we have moved the selection. */
			calendar->priv->year = new_year;
			calendar->priv->month = new_month;

			e_calendar_ensure_valid_day (
				calendar, &calendar->priv->selection_start_month_offset,
				&calendar->priv->selection_start_day);
			e_calendar_ensure_valid_day (
				calendar, &calendar->priv->selection_end_month_offset,
				&calendar->priv->selection_end_day);

			if (calendar->priv->preserve_day_when_moving) {
				e_calendar_preserve_day_selection (
					calendar, selected_day,
					&calendar->priv->selection_start_month_offset,
					&calendar->priv->selection_start_day);
			}

			new_days_in_selection = e_calendar_get_inclusive_days (
				calendar,
				calendar->priv->selection_start_month_offset,
				calendar->priv->selection_start_day,
				calendar->priv->selection_end_month_offset,
				calendar->priv->selection_end_day);

			if (old_days_in_selection != new_days_in_selection)
				e_calendar_add_days_to_selection (
					calendar, old_days_in_selection -
					new_days_in_selection);

			/* Flag that we need to emit the "selection_changed"
			 * signal. We don't want to emit it here since setting
			 * the "year" and "month" args would result in 2
			 * signals emitted. */
			calendar->priv->selection_changed = TRUE;
		}
	} else {
		calendar->priv->year = new_year;
		calendar->priv->month = new_month;
	}

	e_calendar_date_range_changed (calendar);
	gtk_widget_queue_resize (GTK_WIDGET (calendar));

	if (emit_date_range_moved)
		g_signal_emit (calendar, e_calendar_signals[DATE_RANGE_MOVED], 0);
}

/* This also handles values of month < 0 or > 11 by updating the year. */
void
e_calendar_set_first_month (ECalendar *calendar,
                            gint year,
                            gint month)
{
	e_calendar_set_first_month_with_emit (calendar, year, month, TRUE);
}

/* Get the maximum number of days selectable */
gint
e_calendar_get_max_days_sel (ECalendar *calendar)
{
	return calendar->priv->max_days_selected;
}

/* Set the maximum number of days selectable */
void
e_calendar_set_max_days_sel (ECalendar *calendar,
                             gint days)
{
	calendar->priv->max_days_selected = MAX (0, days);
	gtk_widget_queue_resize (GTK_WIDGET (calendar));
}

/* Get the maximum number of days before whole weeks are selected */
gint
e_calendar_get_days_start_week_sel (ECalendar *calendar)
{
	return calendar->priv->days_to_start_week_selection;
}

/* Set the maximum number of days before whole weeks are selected */
void
e_calendar_set_days_start_week_sel (ECalendar *calendar,
                                    gint days)
{
	calendar->priv->days_to_start_week_selection = days;
}

gboolean
e_calendar_get_display_popup (ECalendar *calendar)
{
	return calendar->priv->display_popup;
}

void
e_calendar_set_display_popup (ECalendar *calendar,
                              gboolean display)
{
	calendar->priv->display_popup = display;
}

/* This will make sure that the given year & month are valid, i.e. if month
 * is < 0 or > 11 the year and month will be updated accordingly. */
static void
e_calendar_normalize_date (ECalendar *calendar,
                           gint *year,
                           gint *month)
{
	if (*month >= 0) {
		*year += *month / 12;
		*month = *month % 12;
	} else {
		*year += *month / 12 - 1;
		*month = *month % 12;
		if (*month != 0)
			*month += 12;
	}
}

/* Adds or subtracts days from the selection. It is used when we switch months
 * and the selection extends past the end of a month but we want to keep the
 * number of days selected the same. days should not be more than 30. */
static void
e_calendar_add_days_to_selection (ECalendar *calendar,
                                  gint days)
{
	gint year, month, days_in_month;

	year = calendar->priv->year;
	month = calendar->priv->month + calendar->priv->selection_end_month_offset;
	e_calendar_normalize_date (calendar, &year,	&month);

	calendar->priv->selection_end_day += days;
	if (calendar->priv->selection_end_day <= 0) {
		month--;
		e_calendar_normalize_date (calendar, &year,	&month);
		calendar->priv->selection_end_month_offset--;
		calendar->priv->selection_end_day += DAYS_IN_MONTH (year, month);
	} else {
		days_in_month = DAYS_IN_MONTH (year, month);
		if (calendar->priv->selection_end_day > days_in_month) {
			calendar->priv->selection_end_month_offset++;
			calendar->priv->selection_end_day -= days_in_month;
		}
	}
}

/* Gets the range of dates actually shown. Months are 0 to 11.
 * This also includes the last days of the previous month and the first days
 * of the following month, which are normally shown in gray.
 * It returns FALSE if no dates are currently shown. */
gboolean
e_calendar_get_date_range (ECalendar *calendar,
                           gint *start_year,
                           gint *start_month,
                           gint *start_day,
                           gint *end_year,
                           gint *end_month,
                           gint *end_day)
{
	gint first_day_offset, days_in_month, days_in_prev_month;

	if (calendar->priv->rows == 0 || calendar->priv->cols == 0)
		return FALSE;

	/* Calculate the first day shown. This will be one of the greyed-out
	 * days before the first full month begins. */
	e_calendar_get_month_info (
		calendar, 0, 0, &first_day_offset,
		&days_in_month, &days_in_prev_month);
	*start_year = calendar->priv->year;
	*start_month = calendar->priv->month - 1;
	if (*start_month == -1) {
		(*start_year)--;
		*start_month = 11;
	}
	*start_day = days_in_prev_month + 1 - first_day_offset;

	/* Calculate the last day shown. This will be one of the greyed-out
	 * days after the last full month ends. */
	e_calendar_get_month_info (
		calendar, calendar->priv->rows - 1,
		calendar->priv->cols - 1, &first_day_offset,
		&days_in_month, &days_in_prev_month);
	*end_month = calendar->priv->month + calendar->priv->rows * calendar->priv->cols;
	*end_year = calendar->priv->year + *end_month / 12;
	*end_month %= 12;
	*end_day = E_CALENDAR_ROWS_PER_MONTH * E_CALENDAR_COLS_PER_MONTH
		- first_day_offset - days_in_month;

	return TRUE;
}

/* Simple way to mark days so they appear bold.
 * A more flexible interface may be added later. */
void
e_calendar_clear_marks (ECalendar *calendar)
{
	g_free (calendar->priv->styles);
	calendar->priv->styles = NULL;

	gtk_widget_queue_draw (GTK_WIDGET (calendar));
}

/* add_day_style - whether bit-or with the actual style or change the style fully */
void
e_calendar_mark_day (ECalendar *calendar,
                     gint year,
                     gint month,
                     gint day,
                     guint8 day_style,
                     gboolean add_day_style)
{
	gint month_offset;
	gint index;

	month_offset = (year - calendar->priv->year) * 12 + month - calendar->priv->month;
	if (month_offset < -1 || month_offset > calendar->priv->rows * calendar->priv->cols)
		return;

	if (!calendar->priv->styles)
		calendar->priv->styles = g_new0 (guint8, (calendar->priv->rows * calendar->priv->cols + 2) * 32);

	index = (month_offset + 1) * 32 + day;
	calendar->priv->styles[index] = day_style |
		(add_day_style ? calendar->priv->styles[index] : 0);

	gtk_widget_queue_draw (GTK_WIDGET (calendar));
}

void
e_calendar_mark_days (ECalendar *calendar,
                      gint start_year,
                      gint start_month,
                      gint start_day,
                      gint end_year,
                      gint end_month,
                      gint end_day,
                      guint8 day_style,
                      gboolean add_day_style)
{
	gint month_offset, end_month_offset, day;

	month_offset = (start_year - calendar->priv->year) * 12 + start_month
		- calendar->priv->month;
	day = start_day;
	if (month_offset > calendar->priv->rows * calendar->priv->cols)
		return;
	if (month_offset < -1) {
		month_offset = -1;
		day = 1;
	}

	end_month_offset = (end_year - calendar->priv->year) * 12 + end_month
		- calendar->priv->month;
	if (end_month_offset < -1)
		return;
	if (end_month_offset > calendar->priv->rows * calendar->priv->cols) {
		end_month_offset = calendar->priv->rows * calendar->priv->cols;
		end_day = 31;
	}

	if (month_offset > end_month_offset)
		return;

	if (!calendar->priv->styles)
		calendar->priv->styles = g_new0 (guint8, (calendar->priv->rows * calendar->priv->cols + 2) * 32);

	for (;;) {
		gint index;

		if (month_offset == end_month_offset && day > end_day)
			break;

		if (month_offset < -1 || month_offset > calendar->priv->rows * calendar->priv->cols)
			g_warning ("Bad month offset: %i\n", month_offset);
		if (day < 1 || day > 31)
			g_warning ("Bad day: %i\n", day);

#if 0
		g_print ("Marking Month:%i Day:%i\n", month_offset, day);
#endif
		index = (month_offset + 1) * 32 + day;
		calendar->priv->styles[index] = day_style |
			(add_day_style ? calendar->priv->styles[index] : 0);

		day++;
		if (day == 32) {
			month_offset++;
			day = 1;
			if (month_offset > end_month_offset)
				break;
		}
	}

	gtk_widget_queue_draw (GTK_WIDGET (calendar));
}

/* Rounds up the given day to the end of the week. */
static void
e_calendar_round_up_selection (ECalendar *calendar,
                               gint *month_offset,
                               gint *day)
{
	GDateWeekday weekday;
	gint year, month, days, days_in_month;
	struct tm tmp_tm = { 0 };

	year = calendar->priv->year;
	month = calendar->priv->month + *month_offset;
	e_calendar_normalize_date (calendar, &year, &month);

	tmp_tm.tm_year = year - 1900;
	tmp_tm.tm_mon = month;
	tmp_tm.tm_mday = *day;
	tmp_tm.tm_isdst = -1;
	mktime (&tmp_tm);

	/* Calculate how many days to the end of the row. */
	weekday = e_weekday_from_tm_wday (tmp_tm.tm_wday);
	days = e_weekday_get_days_between (weekday, calendar->priv->week_start_day);

	*day += days;
	days_in_month = DAYS_IN_MONTH (year, month);
	if (*day > days_in_month) {
		(*month_offset)++;
		*day -= days_in_month;
	}
}

/* Rounds down the given day to the start of the week. */
static void
e_calendar_round_down_selection (ECalendar *calendar,
                                 gint *month_offset,
                                 gint *day)
{
	GDateWeekday weekday;
	gint year, month, days, days_in_month;
	struct tm tmp_tm = { 0 };

	year = calendar->priv->year;
	month = calendar->priv->month + *month_offset;
	e_calendar_normalize_date (calendar, &year, &month);

	tmp_tm.tm_year = year - 1900;
	tmp_tm.tm_mon = month;
	tmp_tm.tm_mday = *day;
	tmp_tm.tm_isdst = -1;
	mktime (&tmp_tm);

	/* Calculate how many days to the start of the row. */
	weekday = e_weekday_from_tm_wday (tmp_tm.tm_wday);
	days = e_weekday_get_days_between (weekday, calendar->priv->week_start_day);

	*day -= days;
	if (*day <= 0) {
		month--;
		if (month == -1) {
			year--;
			month = 11;
		}
		days_in_month = DAYS_IN_MONTH (year, month);
		(*month_offset)--;
		*day += days_in_month;
	}
}

static gint
e_calendar_get_inclusive_days (ECalendar *calendar,
                               gint start_month_offset,
                               gint start_day,
                               gint end_month_offset,
                               gint end_day)
{
	gint start_year, start_month, end_year, end_month, days = 0;

	start_year = calendar->priv->year;
	start_month = calendar->priv->month + start_month_offset;
	e_calendar_normalize_date (calendar, &start_year, &start_month);

	end_year = calendar->priv->year;
	end_month = calendar->priv->month + end_month_offset;
	e_calendar_normalize_date (calendar, &end_year, &end_month);

	while (start_year < end_year || start_month < end_month) {
		days += DAYS_IN_MONTH (start_year, start_month);
		start_month++;
		if (start_month == 12) {
			start_year++;
			start_month = 0;
		}
	}

	days += end_day - start_day + 1;

	return days;
}

/* If the day is off the end of the month it is set to the last day of the
 * month. */
static void
e_calendar_ensure_valid_day (ECalendar *calendar,
                             gint *month_offset,
                             gint *day)
{
	gint year, month, days_in_month;

	year = calendar->priv->year;
	month = calendar->priv->month + *month_offset;
	e_calendar_normalize_date (calendar, &year, &month);

	days_in_month = DAYS_IN_MONTH (year, month);
	if (*day > days_in_month)
		*day = days_in_month;
}

gboolean
e_calendar_get_selection (ECalendar *calendar,
                          GDate *start_date,
                          GDate *end_date)
{
	gint start_year, start_month, start_day;
	gint end_year, end_month, end_day;

	g_date_clear (start_date, 1);
	g_date_clear (end_date, 1);

	if (!calendar->priv->selection_set)
		return FALSE;

	start_year = calendar->priv->year;
	start_month = calendar->priv->month + calendar->priv->selection_start_month_offset;
	e_calendar_normalize_date (calendar, &start_year, &start_month);
	start_day = calendar->priv->selection_start_day;

	end_year = calendar->priv->year;
	end_month = calendar->priv->month + calendar->priv->selection_end_month_offset;
	e_calendar_normalize_date (calendar, &end_year, &end_month);
	end_day = calendar->priv->selection_end_day;

	g_date_set_dmy (start_date, start_day, start_month + 1, start_year);
	g_date_set_dmy (end_date, end_day, end_month + 1, end_year);

	return TRUE;
}

static void
e_calendar_set_selection_if_emission (ECalendar *calendar,
                                      const GDate *start_date,
                                      const GDate *end_date,
                                      gboolean emission)
{
	gint start_year, start_month, start_day;
	gint end_year, end_month, end_day;
	gint new_start_month_offset, new_start_day;
	gint new_end_month_offset, new_end_day;
	gboolean need_update;

	g_return_if_fail (E_IS_CALENDAR (calendar));

	/* If start_date is NULL, we clear the selection without changing the
	 * month shown. */
	if (start_date == NULL) {
		calendar->priv->selection_set = FALSE;
		if (emission) {
			calendar->priv->selection_changed = TRUE;
			e_calendar_queue_signal_emission (calendar);
		}
		gtk_widget_queue_resize (GTK_WIDGET (calendar));
		return;
	}

	if (end_date == NULL)
		end_date = start_date;

	g_return_if_fail (g_date_compare (start_date, end_date) <= 0);

	start_year = g_date_get_year (start_date);
	start_month = g_date_get_month (start_date) - 1;
	start_day = g_date_get_day (start_date);
	end_year = g_date_get_year (end_date);
	end_month = g_date_get_month (end_date) - 1;
	end_day = g_date_get_day (end_date);

	need_update = e_calendar_ensure_days_visible (
		calendar,
		start_year,
		start_month,
		start_day,
		end_year,
		end_month,
		end_day,
		emission);

	new_start_month_offset = (start_year - calendar->priv->year) * 12
		+ start_month - calendar->priv->month;
	new_start_day = start_day;

	/* This may go outside the visible months, but we don't care. */
	new_end_month_offset = (end_year - calendar->priv->year) * 12
		+ end_month - calendar->priv->month;
	new_end_day = end_day;

	if (!calendar->priv->selection_set
	    || calendar->priv->selection_start_month_offset != new_start_month_offset
	    || calendar->priv->selection_start_day != new_start_day
	    || calendar->priv->selection_end_month_offset != new_end_month_offset
	    || calendar->priv->selection_end_day != new_end_day) {
		need_update = TRUE;
		if (emission) {
			calendar->priv->selection_changed = TRUE;
			e_calendar_queue_signal_emission (calendar);
		}
		calendar->priv->selection_set = TRUE;
		calendar->priv->selection_start_month_offset = new_start_month_offset;
		calendar->priv->selection_start_day = new_start_day;
		calendar->priv->selection_end_month_offset = new_end_month_offset;
		calendar->priv->selection_end_day = new_end_day;

		calendar->priv->selection_real_start_month_offset = new_start_month_offset;
		calendar->priv->selection_real_start_day = new_start_day;
		calendar->priv->selection_from_full_week = FALSE;
	}

	if (need_update) {
		if (emission) {
			g_signal_emit (
				calendar,
				e_calendar_signals[DATE_RANGE_CHANGED], 0);
		}
		gtk_widget_queue_resize (GTK_WIDGET (calendar));
	}
}

static void
e_calendar_set_selection_full (ECalendar *calendar,
                               const GDate *start_date,
                               const GDate *end_date,
                               gboolean emission)
{
	GDate current_start_date, current_end_date;

	/* If the user is in the middle of a selection, we must abort it. */
	if (calendar->priv->selecting)
		calendar->priv->selecting = FALSE;

	if (e_calendar_get_selection (calendar, &current_start_date, &current_end_date)) {
		/* No change, no need to recalculate anything */
		if (start_date && end_date && g_date_valid (start_date) && g_date_valid (end_date) &&
		    g_date_compare (start_date, &current_start_date) == 0 &&
		    g_date_compare (end_date, &current_end_date) == 0)
			return;
	}

	e_calendar_set_selection_if_emission (calendar,
					      start_date, end_date,
					      emission);
}

void
e_calendar_set_selection (ECalendar *calendar,
                          const GDate *start_date,
                          const GDate *end_date)
{
	e_calendar_set_selection_full (calendar, start_date, end_date, TRUE);
}

void
e_calendar_set_selection_no_emit (ECalendar *calendar,
                                  const GDate *start_date,
                                  const GDate *end_date)
{
	e_calendar_set_selection_full (calendar, start_date, end_date, FALSE);
}

/* This tries to ensure that the given time range is visible. If the range
 * given is longer than we can show, only the start of it will be visible.
 * Note that this will not update the selection. That should be done somewhere
 * else. It returns TRUE if the visible range has been changed. */
static gboolean
e_calendar_ensure_days_visible (ECalendar *calendar,
                                gint start_year,
                                gint start_month,
                                gint start_day,
                                gint end_year,
                                gint end_month,
                                gint end_day,
                                gboolean emission)
{
	gint current_end_year, current_end_month;
	gint months_shown;
	gint first_day_offset, days_in_month, days_in_prev_month;
	gboolean need_update = FALSE;

	months_shown = calendar->priv->rows * calendar->priv->cols;

	/* Calculate the range of months currently displayed. */
	current_end_year = calendar->priv->year;
	current_end_month = calendar->priv->month + months_shown - 1;
	e_calendar_normalize_date (
		calendar, &current_end_year,
		&current_end_month);

	/* Try to ensure that the end month is shown. */
	if ((end_year == current_end_year + 1 &&
		current_end_month == 11 && end_month == 0) ||
	    (end_year == current_end_year && end_month == current_end_month + 1)) {
		/* See if the end of the selection will fit in the
		 * leftover days of the month after the last one shown. */
		calendar->priv->month += (months_shown - 1);
		e_calendar_normalize_date (
			calendar, &calendar->priv->year,
			&calendar->priv->month);

		e_calendar_get_month_info (
			calendar, 0, 0,
			&first_day_offset,
			&days_in_month,
			&days_in_prev_month);

		if (end_day >= E_CALENDAR_ROWS_PER_MONTH * E_CALENDAR_COLS_PER_MONTH -
		    first_day_offset - days_in_month) {
			need_update = TRUE;

			calendar->priv->year = end_year;
			calendar->priv->month = end_month - months_shown + 1;
		} else {
			calendar->priv->month -= (months_shown - 1);
		}

		e_calendar_normalize_date (
			calendar, &calendar->priv->year,
			&calendar->priv->month);
	}
	else if (end_year > current_end_year ||
		 (end_year == current_end_year && end_month > current_end_month)) {
		/* The selection will definitely not fit in the leftover days
		 * of the month after the last one shown. */
		need_update = TRUE;

		calendar->priv->year = end_year;
		calendar->priv->month = end_month - months_shown + 1;

		e_calendar_normalize_date (
			calendar, &calendar->priv->year,
			&calendar->priv->month);
	}

	/* Now try to ensure that the start month is shown. We do this after
	 * the end month so that the start month will always be shown. */
	if (start_year < calendar->priv->year
	    || (start_year == calendar->priv->year
		&& start_month < calendar->priv->month)) {
		need_update = TRUE;

		/* First we see if the start of the selection will fit in the
		 * leftover days of the month before the first one shown. */
		calendar->priv->year = start_year;
		calendar->priv->month = start_month + 1;
		e_calendar_normalize_date (
			calendar, &calendar->priv->year,
			&calendar->priv->month);

		e_calendar_get_month_info (
			calendar, 0, 0,
			&first_day_offset,
			&days_in_month,
			&days_in_prev_month);

		if (start_day <= days_in_prev_month - first_day_offset) {
			calendar->priv->year = start_year;
			calendar->priv->month = start_month;
		}
	}

	if (need_update && emission)
		e_calendar_date_range_changed (calendar);

	return need_update;
}

static void
e_calendar_show_popup_menu (ECalendar *calendar,
                            GdkEvent *button_event,
                            gint month_offset)
{
	GtkWidget *menu, *submenu, *menuitem, *label;
	GtkWidget *canvas_widget;
	gint year, month;
	const gchar *name;
	gchar buffer[64];

	menu = gtk_menu_new ();

	for (year = calendar->priv->year - 2; year <= calendar->priv->year + 2; year++) {
		g_snprintf (buffer, 64, "%i", year);
		menuitem = gtk_menu_item_new_with_label (buffer);
		gtk_widget_show (menuitem);
		gtk_container_add (GTK_CONTAINER (menu), menuitem);

		submenu = gtk_menu_new ();
		gtk_menu_item_set_submenu (GTK_MENU_ITEM (menuitem), submenu);

		g_object_set_data (
			G_OBJECT (submenu), "year",
			GINT_TO_POINTER (year));
		g_object_set_data (
			G_OBJECT (submenu), "month_offset",
			GINT_TO_POINTER (month_offset));

		for (month = 0; month < 12; month++) {
			name = e_get_month_name (month + 1, FALSE);

			menuitem = gtk_menu_item_new ();
			gtk_widget_show (menuitem);
			gtk_container_add (GTK_CONTAINER (submenu), menuitem);

			label = gtk_label_new (name);
			gtk_label_set_xalign (GTK_LABEL (label), 0);
			gtk_widget_show (label);
			gtk_container_add (GTK_CONTAINER (menuitem), label);

			g_object_set_data (
				G_OBJECT (menuitem), "month",
				GINT_TO_POINTER (month));

			g_signal_connect (
				menuitem, "activate",
				G_CALLBACK (e_calendar_on_menu_item_activate),
				calendar);
		}
	}

	g_signal_connect (
		menu, "deactivate",
		G_CALLBACK (gtk_menu_detach), NULL);

	canvas_widget = GTK_WIDGET (calendar);
	gtk_menu_attach_to_widget (GTK_MENU (menu), canvas_widget, NULL);
	gtk_menu_popup_at_pointer (GTK_MENU (menu), button_event);
}

static void
e_calendar_on_menu_item_activate (GtkWidget *menuitem,
                                  ECalendar *calendar)
{
	GtkWidget *parent;
	gint year, month_offset, month;
	gpointer data;

	parent = gtk_widget_get_parent (menuitem);
	data = g_object_get_data (G_OBJECT (parent), "year");
	year = GPOINTER_TO_INT (data);

	parent = gtk_widget_get_parent (menuitem);
	data = g_object_get_data (G_OBJECT (parent), "month_offset");
	month_offset = GPOINTER_TO_INT (data);

	data = g_object_get_data (G_OBJECT (menuitem), "month");
	month = GPOINTER_TO_INT (data);

	month -= month_offset;
	e_calendar_normalize_date (calendar, &year, &month);
	e_calendar_set_first_month_with_emit (calendar, year, month, TRUE);
}

/* Sets the function to call to get the colors to use for a particular day. */
void
e_calendar_set_style_callback (ECalendar *calendar,
                               ECalendarStyleCallback cb,
                               gpointer data,
                               GDestroyNotify destroy)
{
	g_return_if_fail (E_IS_CALENDAR (calendar));

	if (calendar->priv->style_callback_data && calendar->priv->style_callback_destroy)
		(*calendar->priv->style_callback_destroy) (calendar->priv->style_callback_data);

	calendar->priv->style_callback = cb;
	calendar->priv->style_callback_data = data;
	calendar->priv->style_callback_destroy = destroy;
}

static void
e_calendar_date_range_changed (ECalendar *calendar)
{
	g_free (calendar->priv->styles);
	calendar->priv->styles = NULL;
	calendar->priv->date_range_changed = TRUE;
	e_calendar_queue_signal_emission (calendar);
}

static void
e_calendar_queue_signal_emission (ECalendar *calendar)
{
	if (calendar->priv->signal_emission_idle_id == 0) {
		calendar->priv->signal_emission_idle_id = g_idle_add_full (
			G_PRIORITY_HIGH, (GSourceFunc)
			e_calendar_signal_emission_idle_cb,
			calendar, NULL);
	}
}

static gboolean
e_calendar_signal_emission_idle_cb (gpointer data)
{
	ECalendar *calendar;

	g_return_val_if_fail (E_IS_CALENDAR (data), FALSE);

	calendar = E_CALENDAR (data);

	calendar->priv->signal_emission_idle_id = 0;

	/* We ref the calendar & check in case it gets destroyed, since we
	 * were getting a free memory write here. */
	g_object_ref ((calendar));

	if (calendar->priv->date_range_changed) {
		calendar->priv->date_range_changed = FALSE;
		g_signal_emit (calendar, e_calendar_signals[DATE_RANGE_CHANGED], 0);
	}

	if (calendar->priv->selection_changed) {
		calendar->priv->selection_changed = FALSE;
		g_signal_emit (calendar, e_calendar_signals[SELECTION_CHANGED], 0);
	}

	g_object_unref ((calendar));

	return FALSE;
}

/* Sets a callback to use to get the current time. This is useful if the
 * application needs to use its own timezone data rather than rely on the
 * Unix timezone. */
void
e_calendar_set_get_time_callback (ECalendar *calendar,
                                  ECalendarGetTimeCallback cb,
                                  gpointer data,
                                  GDestroyNotify destroy)
{
	g_return_if_fail (E_IS_CALENDAR (calendar));

	if (calendar->priv->time_callback_data && calendar->priv->time_callback_destroy)
		(*calendar->priv->time_callback_destroy) (calendar->priv->time_callback_data);

	calendar->priv->time_callback = cb;
	calendar->priv->time_callback_data = data;
	calendar->priv->time_callback_destroy = destroy;
}

static void
e_calendar_update_style (GtkWidget *widget)
{
	ECalendar *calendar;
	ECalendarPrivate *priv;
	GdkRGBA unfocused_selected_bg, selected_bg, fg, base_bg;

	calendar = E_CALENDAR (widget);
	priv = calendar->priv;

	e_utils_get_theme_color (widget, "theme_selected_bg_color", E_UTILS_DEFAULT_THEME_SELECTED_BG_COLOR, &selected_bg);
	e_utils_get_theme_color (widget, "theme_unfocused_selected_bg_color,theme_selected_bg_color", E_UTILS_DEFAULT_THEME_UNFOCUSED_SELECTED_BG_COLOR, &unfocused_selected_bg);
	e_utils_get_theme_color (widget, "theme_fg_color", E_UTILS_DEFAULT_THEME_FG_COLOR, &fg);
	e_utils_get_theme_color (widget, "theme_base_color", E_UTILS_DEFAULT_THEME_BASE_COLOR, &base_bg);

	if (gdk_rgba_equal (&selected_bg, &unfocused_selected_bg))
		e_utils_get_theme_color (widget, "theme_selected_fg_color", E_UTILS_DEFAULT_THEME_SELECTED_FG_COLOR, &selected_bg);

	priv->colors[E_CALENDAR_COLOR_TODAY_BOX] = selected_bg;
	priv->colors[E_CALENDAR_COLOR_SELECTION_FG] = base_bg;
	priv->colors[E_CALENDAR_COLOR_SELECTION_BG_FOCUSED] = unfocused_selected_bg;
	priv->colors[E_CALENDAR_COLOR_SELECTION_BG] = fg;
	priv->colors[E_CALENDAR_COLOR_PREV_OR_NEXT_MONTH_FG] = fg;

	e_calendar_recalc_sizes (calendar);
}

static void
e_calendar_style_updated (GtkWidget *widget)
{
	if (GTK_WIDGET_CLASS (e_calendar_parent_class)->style_updated)
		(*GTK_WIDGET_CLASS (e_calendar_parent_class)->style_updated) (widget);

	e_calendar_update_style (widget);
}

/**
 * e_calendar_new:
 * @Returns: a new #ECalendar.
 *
 * Creates a new #ECalendar.
 **/
GtkWidget *
e_calendar_new (void)
{
	GtkWidget *calendar;
	AtkObject *a11y;

	calendar = g_object_new (e_calendar_get_type (), NULL);
	a11y = gtk_widget_get_accessible (calendar);
	atk_object_set_name (a11y, _("Month Calendar"));

	return calendar;
}

static gboolean
e_calendar_get_child_position (GtkOverlay *overlay,
                               GtkWidget *widget,
                               GdkRectangle *allocation,
                               gpointer user_data)
{
	ECalendar *calendar;
	ECalendarPrivate *priv;
	GtkStyleContext *style_context;
	GtkBorder padding;
	GtkAllocation cal_allocation;
	PangoContext *pango_context;
	PangoFontMetrics *font_metrics;
	gdouble xthickness, ythickness, arrow_button_size, current_x, month_width;
	gint char_height, title_line_height;
	gboolean is_rtl, handled;

	calendar = E_CALENDAR (overlay);
	priv = calendar->priv;

	style_context = gtk_widget_get_style_context (GTK_WIDGET (calendar));
	gtk_style_context_get_padding (style_context, gtk_style_context_get_state (style_context), &padding);
	xthickness = padding.left;
	ythickness = padding.top;

	/* Set up Pango prerequisites */
	pango_context = gtk_widget_get_pango_context (GTK_WIDGET (calendar));
	font_metrics = pango_context_get_metrics (
		pango_context, NULL,
		pango_context_get_language (pango_context));

	gtk_widget_get_allocation (GTK_WIDGET (calendar), &cal_allocation);

	if (priv->month_width > 0)
		month_width = priv->month_width;
	else
		month_width = cal_allocation.width - 1;
	month_width -= E_CALENDAR_MIN_CELL_XPAD + E_CALENDAR_ARROW_BUTTON_X_PAD;

	/* Position the arrow buttons. */
	char_height =
		PANGO_PIXELS (pango_font_metrics_get_ascent (font_metrics))
		+ PANGO_PIXELS (pango_font_metrics_get_descent (font_metrics));
	title_line_height = e_calendar_get_title_line_height (calendar, char_height);
	arrow_button_size = char_height
		+ E_CALENDAR_YPAD_ABOVE_MONTH_NAME
		+ E_CALENDAR_YPAD_BELOW_MONTH_NAME
		- E_CALENDAR_ARROW_BUTTON_Y_PAD * 2 - 2;

	is_rtl = gtk_widget_get_direction (GTK_WIDGET (calendar)) == GTK_TEXT_DIR_RTL;
	current_x = is_rtl ?
		(month_width - 2 * xthickness - E_CALENDAR_ARROW_BUTTON_X_PAD - arrow_button_size) :
		(xthickness);

	allocation->y = ythickness * 2
		+ E_CALENDAR_YPAD_ABOVE_MONTH_NAME
		+ E_CALENDAR_ARROW_BUTTON_Y_PAD;
	allocation->width = MAX (arrow_button_size, title_line_height);
	allocation->height = title_line_height;

	handled = TRUE;

	if (widget == priv->prev_button) {
		allocation->x = current_x;
	} else {
		current_x += (is_rtl ? -1.0 : +1.0) * (priv->max_month_name_width - xthickness + 2 * arrow_button_size);

		if (widget == priv->next_button) {
			allocation->x = current_x;
		} else {
			current_x = is_rtl ?
				(xthickness) :
				(month_width - 2 * xthickness - E_CALENDAR_ARROW_BUTTON_X_PAD - arrow_button_size);

			if (widget == priv->next_button_year) {
				allocation->x = current_x;
			} else {
				current_x += (is_rtl ? +1.0 : -1.0) * (priv->max_digit_width * 5 - xthickness + 2 * arrow_button_size);

				if (widget == priv->prev_button_year)
					allocation->x = current_x;
				else
					handled = FALSE;
			}
		}
	}

	pango_font_metrics_unref (font_metrics);

	return handled;
}

void
e_calendar_set_minimum_size (ECalendar *calendar,
                             gint rows,
                             gint cols)
{
	ECalendarPrivate *priv;

	g_return_if_fail (E_IS_CALENDAR (calendar));

	priv = calendar->priv;

	priv->min_rows = rows;
	priv->min_cols = cols;

	gtk_widget_queue_resize (GTK_WIDGET (calendar));
}

static void
e_calendar_on_prev_pressed (ECalendar *calendar)
{
	e_calendar_start_auto_move (calendar, FALSE);
}

static void
e_calendar_on_next_pressed (ECalendar *calendar)
{
	e_calendar_start_auto_move (calendar, TRUE);
}

static void
e_calendar_on_prev_year_pressed (ECalendar *calendar)
{
	e_calendar_start_auto_move_year (calendar, FALSE);
}

static void
e_calendar_on_next_year_pressed (ECalendar *calendar)
{
	e_calendar_start_auto_move_year (calendar, TRUE);
}

static void
e_calendar_start_auto_move (ECalendar *calendar,
                            gboolean moving_forward)
{
	ECalendarPrivate *priv;

	priv = calendar->priv;

	if (priv->timeout_id == 0) {
		priv->timeout_id = e_named_timeout_add (
			E_CALENDAR_AUTO_MOVE_TIMEOUT,
			e_calendar_auto_move_handler, calendar);
	}

	priv->timeout_delay = E_CALENDAR_AUTO_MOVE_TIMEOUT_DELAY;
	priv->moving_forward = moving_forward;
}

static void
e_calendar_start_auto_move_year (ECalendar *calendar,
                                 gboolean moving_forward)
{
	ECalendarPrivate *priv;

	priv = calendar->priv;

	if (priv->timeout_id == 0) {
		priv->timeout_id = e_named_timeout_add (
			E_CALENDAR_AUTO_MOVE_TIMEOUT,
			e_calendar_auto_move_year_handler, calendar);
	}

	priv->timeout_delay = E_CALENDAR_AUTO_MOVE_TIMEOUT_DELAY;
	priv->moving_forward = moving_forward;
}

static gboolean
e_calendar_auto_move_year_handler (gpointer data)
{
	ECalendar *calendar;
	ECalendarPrivate *priv;
	gint offset;

	g_return_val_if_fail (E_IS_CALENDAR (data), FALSE);

	calendar = E_CALENDAR (data);
	priv = calendar->priv;

	if (priv->timeout_delay > 0) {
		priv->timeout_delay--;
	} else {
		offset = priv->moving_forward ? 12 : -12;
		e_calendar_set_first_month (
			calendar, priv->year,
			priv->month + offset);
	}

	return TRUE;
}

static gboolean
e_calendar_auto_move_handler (gpointer data)
{
	ECalendar *calendar;
	ECalendarPrivate *priv;
	gint offset;

	g_return_val_if_fail (E_IS_CALENDAR (data), FALSE);

	calendar = E_CALENDAR (data);
	priv = calendar->priv;

	if (priv->timeout_delay > 0) {
		priv->timeout_delay--;
	} else {
		offset = priv->moving_forward ? 1 : -1;
		e_calendar_set_first_month (
			calendar, priv->year,
			priv->month + offset);
	}

	return TRUE;
}

static void
e_calendar_on_prev_released (ECalendar *calendar)
{
	e_calendar_stop_auto_move (calendar);
}

static void
e_calendar_on_next_released (ECalendar *calendar)
{
	e_calendar_stop_auto_move (calendar);
}

static void
e_calendar_on_prev_year_released (ECalendar *calendar)
{
	e_calendar_stop_auto_move (calendar);
}

static void
e_calendar_on_next_year_released (ECalendar *calendar)
{
	e_calendar_stop_auto_move (calendar);
}

static void
e_calendar_stop_auto_move (ECalendar *calendar)
{
	ECalendarPrivate *priv;

	priv = calendar->priv;

	if (priv->timeout_id != 0) {
		g_source_remove (priv->timeout_id);
		priv->timeout_id = 0;
	}
}

static void
e_calendar_on_prev_clicked (ECalendar *calendar)
{
	ECalendarPrivate *priv;

	priv = calendar->priv;

	e_calendar_set_first_month (
		calendar, priv->year, priv->month - 1);
}

static void
e_calendar_on_next_clicked (ECalendar *calendar)
{
	ECalendarPrivate *priv;

	priv = calendar->priv;

	e_calendar_set_first_month (
		calendar, priv->year, priv->month + 1);
}

static void
e_calendar_on_prev_year_clicked (ECalendar *calendar)
{
	ECalendarPrivate *priv;

	priv = calendar->priv;

	e_calendar_set_first_month (
		calendar, priv->year, priv->month - 12);
}

static void
e_calendar_on_next_year_clicked (ECalendar *calendar)
{
	ECalendarPrivate *priv;

	priv = calendar->priv;

	e_calendar_set_first_month (
		calendar, priv->year, priv->month + 12);
}

static gint
e_calendar_drag_motion (GtkWidget *widget,
                        GdkDragContext *context,
                        gint x,
                        gint y,
                        guint time)
{
	return FALSE;
}

static void
e_calendar_drag_leave (GtkWidget *widget,
                       GdkDragContext *context,
                       guint time)
{
}

static gboolean
e_calendar_focus (GtkWidget *widget,
                  GtkDirectionType direction)
{
#define E_CALENDAR_FOCUS_CHILDREN_NUM 5
	ECalendar *calendar;
	ECalendarPrivate *priv;
	GtkWidget *children[E_CALENDAR_FOCUS_CHILDREN_NUM];
	gint focused_index = -1;
	gint index;

	g_return_val_if_fail (widget != NULL, FALSE);
	g_return_val_if_fail (E_IS_CALENDAR (widget), FALSE);
	calendar = E_CALENDAR (widget);
	priv = calendar->priv;

	if (!gtk_widget_get_can_focus (widget))
		return FALSE;

	children[0] = priv->prev_button;
	children[1] = priv->next_button;
	children[2] = priv->prev_button_year;
	children[3] = priv->next_button_year;
	children[4] = widget;

	/* get current focused item, if e-calendar has had focus */
	for (index = 0; index < E_CALENDAR_FOCUS_CHILDREN_NUM; ++index) {
		if (gtk_widget_has_focus (children[index])) {
			focused_index = index;
			break;
		}
	}

	if (focused_index == -1) {
		if (direction == GTK_DIR_TAB_FORWARD)
			focused_index = 0;
		else
			focused_index = E_CALENDAR_FOCUS_CHILDREN_NUM - 1;
	} else {
		if (direction == GTK_DIR_TAB_FORWARD)
			++focused_index;
		else
			--focused_index;
	}

	if (focused_index < 0 ||
	    focused_index >= E_CALENDAR_FOCUS_CHILDREN_NUM)
		/* move out of e-calendar */
		return FALSE;

	gtk_widget_grab_focus (children[focused_index]);

	return TRUE;
}

gboolean
e_calendar_get_day_extents (ECalendar *calendar,
                            gint year,
                            gint month,
                            gint date,
                            gint *x,
                            gint *y,
                            gint *width,
                            gint *height)
{
	GtkWidget *widget;
	GtkBorder padding;
	GtkStyleContext *style_context;
	PangoContext *pango_context;
	PangoFontMetrics *font_metrics;
	gint char_height, title_line_height, xthickness, ythickness, text_y;
	gint new_year, new_month, num_months, months_offset;
	gint month_x, month_y, month_cell_x, month_cell_y;
	gint month_row, month_col;
	gint day_row, day_col;
	gint days_from_week_start;

	g_return_val_if_fail (E_IS_CALENDAR (calendar), FALSE);

	widget = GTK_WIDGET (calendar);
	style_context = gtk_widget_get_style_context (widget);
	gtk_style_context_get_padding (style_context, gtk_style_context_get_state (style_context), &padding);

	/* Set up Pango prerequisites */
	pango_context = gtk_widget_get_pango_context (widget);
	font_metrics = pango_context_get_metrics (
		pango_context, calendar->priv->font_desc,
		pango_context_get_language (pango_context));

	char_height =
		PANGO_PIXELS (pango_font_metrics_get_ascent (font_metrics)) +
		PANGO_PIXELS (pango_font_metrics_get_descent (font_metrics));
	title_line_height = e_calendar_get_title_line_height (calendar, char_height);

	xthickness = padding.left;
	ythickness = padding.top;

	new_year = year;
	new_month = month;
	e_calendar_normalize_date (calendar, &new_year, &new_month);
	num_months = calendar->priv->rows * calendar->priv->cols;
	months_offset = (new_year - calendar->priv->year) * 12
		+ new_month - calendar->priv->month;

	if (months_offset > num_months || months_offset < 0)
		return FALSE;

	month_row = months_offset / calendar->priv->cols;
	month_col = months_offset % calendar->priv->cols;

	month_x = xthickness + calendar->priv->x_offset
		+ month_col * calendar->priv->month_width;
	month_y = ythickness + month_row * calendar->priv->month_height;

	month_cell_x = month_x + E_CALENDAR_XPAD_BEFORE_WEEK_NUMBERS
		+ calendar->priv->month_lpad + E_CALENDAR_XPAD_BEFORE_CELLS;
	text_y = month_y + ythickness * 2
		+ E_CALENDAR_YPAD_ABOVE_MONTH_NAME
		+ title_line_height + E_CALENDAR_YPAD_BELOW_MONTH_NAME
		+ E_CALENDAR_YPAD_ABOVE_DAY_LETTERS + calendar->priv->month_tpad;

	month_cell_y = text_y + char_height
		+ E_CALENDAR_YPAD_BELOW_DAY_LETTERS + 1
		+ E_CALENDAR_YPAD_ABOVE_CELLS;

	days_from_week_start = e_calendar_get_n_days_from_week_start (
		calendar, new_year, new_month);
	day_row = (date + days_from_week_start - 1) / E_CALENDAR_COLS_PER_MONTH;
	day_col = (date + days_from_week_start - 1) % E_CALENDAR_COLS_PER_MONTH;

	*x = month_cell_x + day_col * calendar->priv->cell_width;
	*y = month_cell_y + day_row * calendar->priv->cell_height;
	*width = calendar->priv->cell_width;
	*height = calendar->priv->cell_height;

	return TRUE;
}

/* month is from 0 to 11 */
gboolean
e_calendar_get_date_for_offset (ECalendar *calendar,
                                gint day_offset,
                                gint *year,
                                gint *month,
                                gint *day)
{
	gint start_year, start_month, start_day;
	gint end_year, end_month, end_day;
	GDate *start_date;

	g_return_val_if_fail (E_IS_CALENDAR (calendar), FALSE);

	if (day_offset < 0)
		return FALSE;

	if (!e_calendar_get_date_range (calendar, &start_year,
					&start_month, &start_day,
					&end_year, &end_month,
					&end_day))
		return FALSE;

	start_date = g_date_new_dmy (start_day, start_month + 1, start_year);

	g_date_add_days (start_date, day_offset);

	*year = g_date_get_year (start_date);
	*month = g_date_get_month (start_date) - 1;
	*day = g_date_get_day (start_date);

	return TRUE;
}

gboolean
e_calendar_get_date_for_cell (ECalendar *calendar,
                              gint row,
                              gint column,
                              gint *year,
                              gint *month,
                              gint *day)
{
	gint index;

	index = row * E_CALENDAR_COLS_PER_MONTH + column;

	return e_calendar_get_date_for_offset (calendar, index, year, month, day);
}

gint
e_calendar_get_n_days_from_week_start (ECalendar *calendar,
                                       gint year,
                                       gint month)
{
	GDateWeekday weekday;
	struct tm tmp_tm;

	g_return_val_if_fail (E_IS_CALENDAR (calendar), 0);

	memset (&tmp_tm, 0, sizeof (tmp_tm));
	tmp_tm.tm_year = year - 1900;
	tmp_tm.tm_mon = month;
	tmp_tm.tm_mday = 1;
	tmp_tm.tm_isdst = -1;
	mktime (&tmp_tm);

	weekday = e_weekday_from_tm_wday (tmp_tm.tm_wday);

	return e_weekday_get_days_between (calendar->priv->week_start_day, weekday);
}

void
e_calendar_get_cell_size (ECalendar *calendar,
                          gint *width,
                          gint *height)
{
	g_return_if_fail (E_IS_CALENDAR (calendar));

	*width = calendar->priv->cell_width;
	*height = calendar->priv->cell_height;
}

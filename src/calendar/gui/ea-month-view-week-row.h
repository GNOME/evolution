/*
 * SPDX-FileCopyrightText: (C) 2026 Red Hat (www.redhat.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef EA_MONTH_VIEW_WEEK_ROW_H
#define EA_MONTH_VIEW_WEEK_ROW_H

#include <gtk/gtk-a11y.h>

G_BEGIN_DECLS

#define EA_TYPE_MONTH_VIEW_WEEK_ROW (ea_month_view_week_row_get_type ())

G_DECLARE_FINAL_TYPE (EaMonthViewWeekRow, ea_month_view_week_row, EA, MONTH_VIEW_WEEK_ROW, GtkContainerAccessible)

G_END_DECLS

#endif /* EA_MONTH_VIEW_WEEK_ROW_H */

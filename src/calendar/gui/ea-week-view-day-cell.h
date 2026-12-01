/*
 * SPDX-FileCopyrightText: (C) 2026 Red Hat (www.redhat.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef EA_WEEK_VIEW_DAY_CELL_H
#define EA_WEEK_VIEW_DAY_CELL_H

#include <gtk/gtk-a11y.h>

G_BEGIN_DECLS

#define EA_TYPE_WEEK_VIEW_DAY_CELL (ea_week_view_day_cell_get_type ())

G_DECLARE_FINAL_TYPE (EaWeekViewDayCell, ea_week_view_day_cell, EA, WEEK_VIEW_DAY_CELL, GtkContainerAccessible)

G_END_DECLS

#endif /* EA_WEEK_VIEW_DAY_CELL_H */

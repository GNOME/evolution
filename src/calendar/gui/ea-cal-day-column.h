/*
 * SPDX-FileCopyrightText: (C) 2026 Red Hat (www.redhat.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef EA_CAL_DAY_COLUMN_H
#define EA_CAL_DAY_COLUMN_H

#include <gtk/gtk-a11y.h>

G_BEGIN_DECLS

#define EA_TYPE_CAL_DAY_COLUMN (ea_cal_day_column_get_type ())

G_DECLARE_FINAL_TYPE (EaCalDayColumn, ea_cal_day_column, EA, CAL_DAY_COLUMN, GtkContainerAccessible)

G_END_DECLS

#endif /* EA_CAL_DAY_COLUMN_H */

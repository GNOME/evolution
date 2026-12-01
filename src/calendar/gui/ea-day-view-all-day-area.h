/*
 * SPDX-FileCopyrightText: (C) 2026 Red Hat (www.redhat.com)
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifndef EA_DAY_VIEW_ALL_DAY_AREA_H
#define EA_DAY_VIEW_ALL_DAY_AREA_H

#include <gtk/gtk-a11y.h>

G_BEGIN_DECLS

#define EA_TYPE_DAY_VIEW_ALL_DAY_AREA (ea_day_view_all_day_area_get_type ())

G_DECLARE_FINAL_TYPE (EaDayViewAllDayArea, ea_day_view_all_day_area, EA, DAY_VIEW_ALL_DAY_AREA, GtkContainerAccessible)

G_END_DECLS

#endif /* EA_DAY_VIEW_ALL_DAY_AREA_H */

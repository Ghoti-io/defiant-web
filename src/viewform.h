/*
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * Copyright (C) 2026 Corey Pennycuff
 *
 * This file is part of Ghoti.io Defiant Web.
 *
 * Ghoti.io Defiant Web is free software: you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public License version
 * 3 as published by the Free Software Foundation.
 *
 * Ghoti.io Defiant Web is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser
 * General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/**
 * @file
 *
 * The form of a view, as rows of text: filled from a stored definition or from
 * a posted body, drawn as inputs, and built back into a GDEFCORE_ViewDef.
 * Rows are added, removed and moved up by buttons of the form, with no script.
 * It judges nothing the core judges. Not a public header.
 */

#ifndef GHOTI_IO_GDEFWEB_VIEWFORM_H
#define GHOTI_IO_GDEFWEB_VIEWFORM_H

#include <ghoti.io/defiant-web/macros.h>
#include "adminkit.h"

#include <ghoti.io/defiant-core/entity.h>
#include <ghoti.io/defiant-core/viewdef.h>

#include <stddef.h>

struct ViewForm;

/** An empty form; NULL when there is no memory. */
struct ViewForm * gdefweb_viewform_create(const GDEFWEB_Allocator * alloc);

/** Release a form and every text it holds. NULL is ignored. */
void gdefweb_viewform_destroy(struct ViewForm * form);

/** Fill an empty form for a new view. 0, or -1 for no memory. */
int gdefweb_viewform_new_view(struct ViewForm * form);

/**
 * @brief Fill an empty form from a stored definition. What the form has no
 * input for is left out, so a caller compares what the form builds with the
 * definition; a text its input cannot return marks the form
 * (gdefweb_viewform_unfit()). 0, or -1 for no memory.
 */
int gdefweb_viewform_from_def(struct ViewForm * form, const GDEFCORE_ViewDef * def);

/** Whether the form holds a text that a browser would not send back as it is. */
int gdefweb_viewform_unfit(const struct ViewForm * form);

/** A seam for tests alone: while @p on, every form reports itself unfit. */
void gdefweb_viewform_test_unfit(int on);

/** Whether @p action is a row button: `add-<group>`, `remove-<group>-<i>` or
 * `up-<group>-<i>`, or `show-paths`, which changes no row. */
int gdefweb_viewform_row_action(const char * action);

/**
 * @brief Fill an empty form from a posted body, reading each pair once. Rows
 * with nothing typed or ticked are dropped, and @p action, when it is a row
 * button, is applied.
 *
 * Returns 0, or -1 for no memory. A body with a pair the form has no place for
 * (an unknown or repeated name, a row past its cap, a value that does not
 * decode or holds a zero byte) sets @p refused to why: nothing of it is to be
 * used. A value the form can hold and draw but not save sets @p unsavable to
 * why. Both are NULL otherwise.
 */
int gdefweb_viewform_from_body(struct ViewForm * form, const char * body, size_t body_len,
    const char * action, const char ** refused, const char ** unsavable);

/**
 * @brief Set a posted form's bindings against the filters the enabled modules
 * declare: a binding with neither argument nor constant, whose parameter its
 * row's filter does not declare, is dropped; with @p add (a redraw), each
 * declared parameter not yet bound gets a row. A row naming a filter no
 * enabled module has is left as it is. 0, or -1 for no memory.
 */
int gdefweb_viewform_bind(struct ViewForm * form, GDEFCORE_Catalog * catalog, int add);

/** The definition the form says. It and its texts are the form's, valid until
 * the form is destroyed or this is called again. */
const GDEFCORE_ViewDef * gdefweb_viewform_def(struct ViewForm * form);

/** The view's name as typed; never NULL. */
const char * gdefweb_viewform_name(const struct ViewForm * form);

/** The base type as typed; never NULL. */
const char * gdefweb_viewform_type(const struct ViewForm * form);

/** The confirmation lines a post sent back, CR LF read as LF; never NULL. */
const char * gdefweb_viewform_confirm_lines(const struct ViewForm * form);

/** The name a post typed to confirm; never NULL. */
const char * gdefweb_viewform_confirm_name(const struct ViewForm * form);

/** The present name a post typed to rename the view; never NULL. */
const char * gdefweb_viewform_old_name(const struct ViewForm * form);

/** Draw the form from here on with no row button, for a page that shows what
 * was typed in no form. */
void gdefweb_viewform_without_buttons(struct ViewForm * form);

/** Draw the form's inputs and row buttons. @p served is the name the view is
 * stored under, or NULL for a new one; a stored one has the input a rename
 * takes. 0, or -1. */
int gdefweb_viewform_draw(struct Page * page, const struct ViewForm * form, const char * served);

#endif

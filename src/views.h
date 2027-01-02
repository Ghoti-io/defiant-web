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
 * The pages of views: under /admin/views the list, the editor of one view (a
 * new one at /admin/views/+new), its preview, rename and delete; and under
 * /v/<name> the public page of a view. Not a public header.
 */

#ifndef GHOTI_IO_GDEFWEB_VIEWS_H
#define GHOTI_IO_GDEFWEB_VIEWS_H

#include <ghoti.io/defiant-web/macros.h>
#include "admin.h"

#include <ghoti.io/defiant-web/allocator.h>
#include <ghoti.io/defiant-core/entity.h>
#include <ghoti.io/defiant-core/form.h>
#include <ghoti.io/defiant-core/request.h>

#include <stddef.h>
#include <stdint.h>

/** Whether @p path is /admin/views or below it. */
int gdefweb_views_path(const char * path);

/**
 * @brief Serve a path under /admin/views: the list of views, one view's form,
 * and the posts of that form (save, the row buttons, delete, preview). A page
 * that is not there, or not for this person, is the answer unknown_admin()
 * gives. Returns 0 with @p out filled, or -1 for an error that is not the
 * person's.
 */
int gdefweb_views_serve(const GDEFWEB_Allocator * alloc, GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, GDEFCORE_Keyring * keyring, const uint8_t * root,
    size_t root_len, const char * session, size_t session_len, GDEFCORE_Routes * routes,
    const char * method, const char * path, const char * body, size_t body_len,
    struct GDEFWEB_Admin_Reply * out);

/** Whether @p path is /v/<name>, the public page of a view. */
int gdefweb_views_public_path(const char * path);

/**
 * @brief The public page of a view, run for the request's principal: the
 * site's page around what the view's template drew, or a CSV or JSON file as
 * the view says. @p query is the raw query string (arguments, `sort`, `page`).
 * A view that is not there for this reader answers 404, whatever the reason;
 * one over a budget or a limit answers 422 with the reason, and so does an
 * argument value that does not read, with the view's form where it is a page.
 * Returns 0 with
 * @p out filled (the body is the caller's to free), or -1 for an error that is
 * not the visitor's.
 */
int gdefweb_views_public(const GDEFWEB_Allocator * alloc, GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const char * path, const char * query,
    struct GDEFWEB_Admin_Reply * out);

#endif

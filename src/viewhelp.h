/*
 * SPDX-License-Identifier: LGPL-3.0-only
 *
 * Copyright (C) 2027 Corey Pennycuff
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
 * What can be written in a view of one type, drawn beside its form: the
 * fields and their operators, the record facts, the paths through references,
 * reverse steps and named paths, and the named filters; and the lists the
 * form's inputs offer to choose from. Read from the schema and the enabled
 * modules. It says nothing of a closed type or field, nor of a field an access
 * callback governs. It judges nothing: a path it leaves out may still be typed.
 * Not a public header.
 */

#ifndef GHOTI_IO_GDEFWEB_VIEWHELP_H
#define GHOTI_IO_GDEFWEB_VIEWHELP_H

#include <ghoti.io/defiant-web/macros.h>
#include "adminkit.h"

#include <ghoti.io/defiant-core/entity.h>

/**
 * @brief Draw the help for views of @p base and the `<datalist>`s the form's
 * inputs name. For a base that is no type, or a closed one, only the lists of
 * types and templates. 0, or -1.
 */
int gdefweb_viewhelp_draw(struct Page * page, GDEFCORE_Catalog * catalog,
    const GDEFWEB_Allocator * alloc, const char * base);

#endif

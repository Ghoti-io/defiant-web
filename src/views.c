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
 * Views in the browser (CAP-2). /admin/views lists the stored view definitions
 * and draws one form for a view: its type, up to eight paths with headings, one
 * condition, whether only published entries are listed, one sort of up to two
 * keys, arguments, what a run gives, the template and the page size, with the
 * type's fields and the operators each takes written beside it. Every action is
 * a signed form that works with scripts off. A save is one changeset that the
 * core validates, so a refusal comes back with the core's words and the form is
 * drawn again with what was typed.
 *
 * A stored definition may say more than the form can. It is shown read-only
 * and is not saved from here: the form is filled from it, a definition is built
 * from the filled form, and unless gdefcore_viewdef_explain() gives one text
 * for both, saving would drop something.
 *
 * A preview runs the saved view, published or not, as the signed-in editor with
 * example argument values, and shows what it drew in a sandboxed frame: a template is site data
 * and nothing it prints acts on the admin page. /v/<name> serves a view to a
 * visitor (gdefcore_viewrun()). Who may write a view is the permission
 * GDEFCORE_VIEW_EDIT, which the core asks of the changeset as well as the
 * route.
 */

#include "views.h"

#include "adminkit.h"
#include "nav.h"

#include <ghoti.io/defiant-core/access.h>
#include <ghoti.io/defiant-core/language.h>
#include <ghoti.io/defiant-core/message.h>
#include <ghoti.io/defiant-core/negotiate.h>
#include <ghoti.io/defiant-core/request.h>
#include <ghoti.io/defiant-core/viewdef.h>
#include <ghoti.io/defiant-core/viewrun.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VIEWS_BASE "/admin/views"
#define VIEWS_PATHS 8
#define VIEWS_ARGS 8
#define VIEWS_NAME_MAX 64
#define VIEWS_TYPE_MAX 128
#define VIEWS_COND_MAX 2048
/* A value of a query, and of an argument: the most a visitor may send. */
#define VIEWS_VALUE_MAX 256
#define VIEWS_LIMIT_DEFAULT 25
/* The most values one run is given (viewrun.h). */
#define VIEWS_QUERY_MAX (GDEFCORE_VIEWDEF_MAX_ARGS * 4)

static const char kPublished[] = "(= state \"published\")";
static const char kViewType[] = GDEFCORE_VIEWDEF_TYPE;

struct Ctx {
  const GDEFWEB_Allocator * alloc;
  GDEFCORE_Catalog * catalog;
  GDEFCORE_Request * request;
  GDEFCORE_Keyring * keyring;
  const uint8_t * root;
  size_t root_len;
  const char * session;
  size_t session_len;
};

/* What the form says, as text, so that a refused form is drawn again with it. */
struct Draft {
  char name[VIEWS_NAME_MAX + 1];
  char type[VIEWS_TYPE_MAX + 1];
  char condition[VIEWS_COND_MAX + 1];
  int published;
  char sort[GDEFCORE_VIEWDEF_MAX_PATH + 1];
  char sort2[GDEFCORE_VIEWDEF_MAX_PATH + 1];
  int desc;
  int desc2;
  int format;
  char tmpl[GDEFCORE_VIEWDEF_MAX_LABEL + 1];
  char limit[24];
  size_t ncol;
  struct {
    char path[GDEFCORE_VIEWDEF_MAX_PATH + 1];
    char label[GDEFCORE_VIEWDEF_MAX_LABEL + 1];
  } col[VIEWS_PATHS];
  size_t narg;
  struct {
    char name[VIEWS_NAME_MAX + 1];
    int source;
    char value[VIEWS_VALUE_MAX + 1];
  } arg[VIEWS_ARGS];
  int unfit; /* a value the form's inputs cannot hold */
};

static const char * const kSourceName[] = {"", "url", "exposed", "principal", "fixed"};
static const char * const kFormatName[] = {"page", "csv", "json"};

/* ---- small helpers ------------------------------------------------------------ */

static int name_segment_ok(const char * s, size_t n) {
  size_t i;
  if (n == 0 || n > VIEWS_NAME_MAX) {
    return 0;
  }
  for (i = 0; i < n; i++) {
    char c = s[i];
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) {
      return 0;
    }
  }
  return 1;
}

/* @p n bytes of @p s as text of at most @p cap bytes, NUL included. One that
 * does not fit, or holds a zero byte, or a line break where the input is one
 * line, sets @p unfit: a save of it is refused, never cut. */
static void fit(char * dst, size_t cap, const char * s, size_t n, int one_line,
    int * unfit) {
  size_t i;
  if (n >= cap) {
    *unfit = 1;
    n = cap - 1;
  }
  for (i = 0; i < n; i++) {
    if (s[i] == '\0' || (one_line && (s[i] == '\r' || s[i] == '\n'))) {
      *unfit = 1;
    }
  }
  if (n > 0) {
    memcpy(dst, s, n);
  }
  dst[n] = '\0';
}

/* The posted value of @p name, copied into @p dst; an absent value is empty. */
static void body_text(const char * body, size_t body_len, const char * name, char * dst,
    size_t cap, int * unfit) {
  char * v = NULL;
  size_t n = 0;
  dst[0] = '\0';
  if (form_field_alloc(body, body_len, name, 0, &v, &n) == 0) {
    fit(dst, cap, v, n, 1, unfit);
  }
  free(v);
}

/* The posted condition. A text area sends each line break as CR LF. */
static void body_condition(const char * body, size_t body_len, char * dst, size_t cap,
    int * unfit) {
  char * v = NULL;
  size_t n = 0;
  size_t at = 0;
  size_t i;
  dst[0] = '\0';
  if (form_field_alloc(body, body_len, "condition", 0, &v, &n) == 0) {
    for (i = 0; i < n; i++) {
      if (v[i] != '\r' || i + 1 >= n || v[i + 1] != '\n') {
        v[at++] = v[i];
      }
    }
    fit(dst, cap, v, at, 0, unfit);
  }
  free(v);
}

static int body_has(const char * body, size_t body_len, const char * name) {
  char * v = NULL;
  size_t n = 0;
  int has = form_field_alloc(body, body_len, name, 0, &v, &n) == 0;
  free(v);
  return has;
}

static int token_for(struct Ctx * c, const char * body, size_t body_len, const char * form_id,
    char target[GDEFCORE_PUBLIC_ID_LEN + 1], uint64_t * base) {
  char * token = NULL;
  size_t token_n = 0;
  unsigned char raw[3072];
  size_t raw_n = 0;
  char got_form[32];
  size_t got_len = 0;
  uint64_t b = 0;
  int ok = 0;
  if (form_field_alloc(body, body_len, "token", 0, &token, &token_n) == 0 &&
      b64_decode(token, raw, sizeof raw, &raw_n) == 0 &&
      gdefcore_form_check(c->catalog, c->request, c->keyring, c->root, c->root_len,
          c->session, c->session_len, (const char *)raw, raw_n, NULL) == GDEFCORE_OK &&
      token_meta(raw, raw_n, got_form, sizeof got_form, &got_len, target, &b) == 0 &&
      got_len == strlen(form_id) && memcmp(got_form, form_id, got_len) == 0) {
    ok = 1;
    if (base != NULL) {
      *base = b;
    }
  }
  if (token != NULL) {
    wipe(token, token_n);
  }
  free(token);
  wipe(raw, sizeof raw);
  return ok;
}

/* Sign a form for @p target (an entity id: a view's, or the person's own for a
 * new one). The core holds a form to the required fields of the target's type,
 * so the token carries each of them empty, as the other forms do. */
static int sign_for(struct Ctx * c, const char * form_id, const char * target, char ** out) {
  enum { kMax = 32 };
  char * type = NULL;
  size_t type_n = 0;
  size_t nfields = 0;
  size_t i;
  size_t n = 0;
  GDEFCORE_Value values[kMax];
  const char * slots[kMax];
  size_t lens[kMax];
  char * names[kMax];
  int rc = -1;
  if (gdefcore_entity_type(c->catalog, target, GDEFCORE_PUBLIC_ID_LEN, &type, &type_n) !=
      GDEFCORE_OK) {
    return -1;
  }
  if (gdefcore_type_field_count(c->catalog, type, type_n, &nfields) == GDEFCORE_OK) {
    for (i = 0; i < nfields && n < kMax; i++) {
      char * name = NULL;
      size_t name_n = 0;
      int required = 0;
      int many = 0;
      if (gdefcore_type_field(c->catalog, type, type_n, i, &name, &name_n, &required, &many) !=
          GDEFCORE_OK) {
        continue;
      }
      if (!required) {
        gdefcore_text_free(c->catalog, name);
        continue;
      }
      names[n] = name;
      memset(&values[n], 0, sizeof values[n]);
      values[n].size = sizeof values[n];
      values[n].field = name;
      values[n].field_len = name_n;
      slots[n] = "";
      lens[n] = 0;
      values[n].texts = &slots[n];
      values[n].text_lens = &lens[n];
      values[n].count = 1;
      n++;
    }
  }
  rc = sign_b64(c->alloc, c->catalog, c->request, c->keyring, c->root, c->root_len, c->session,
      c->session_len, form_id, target, values, n, out);
  for (i = 0; i < n; i++) {
    gdefcore_text_free(c->catalog, names[i]);
  }
  gdefcore_text_free(c->catalog, type);
  return rc;
}

static int hidden_token(struct Ctx * c, struct Page * page, const char * form_id,
    const char * target) {
  char * token = NULL;
  int rc;
  if (sign_for(c, form_id, target, &token) != 0) {
    return -1;
  }
  rc = page_token(page, token);
  gcu_allocator_free(c->alloc, token);
  return rc;
}

/* The id of the entity of the stored view @p name; 0 when there is none. */
static int view_entity(struct Ctx * c, const char * name, char id[GDEFCORE_PUBLIC_ID_LEN + 1]) {
  char ** ids = NULL;
  size_t count = 0;
  size_t i;
  int found = 0;
  if (gdefcore_entity_ids(c->catalog, kViewType, sizeof kViewType - 1, &ids, &count) !=
      GDEFCORE_OK) {
    return 0;
  }
  for (i = 0; i < count && !found; i++) {
    char ** texts = NULL;
    size_t * lens = NULL;
    size_t n = 0;
    if (strlen(ids[i]) != GDEFCORE_PUBLIC_ID_LEN) {
      continue;
    }
    if (gdefcore_entity_values(c->catalog, NULL, GDEFCORE_VIEW_CURRENT, ids[i],
            GDEFCORE_PUBLIC_ID_LEN, "en", 2, "name", 4, &texts, &lens, &n) == GDEFCORE_OK) {
      if (n > 0 && lens[0] == strlen(name) && memcmp(texts[0], name, lens[0]) == 0) {
        memcpy(id, ids[i], GDEFCORE_PUBLIC_ID_LEN + 1);
        found = 1;
      }
      gdefcore_values_free(c->catalog, texts, lens, n);
    }
  }
  gdefcore_ids_free(c->catalog, ids, count);
  return found;
}

static int principal_id(struct Ctx * c, char out[GDEFCORE_PUBLIC_ID_LEN + 1]) {
  size_t n = 0;
  const char * who = gdefcore_request_principal(c->request, &n);
  if (who == NULL || n != GDEFCORE_PUBLIC_ID_LEN) {
    return 0;
  }
  memcpy(out, who, n);
  out[n] = '\0';
  return 1;
}

/* ---- the draft ------------------------------------------------------------------ */

static int source_of(const char * s) {
  int i;
  for (i = 1; i <= 4; i++) {
    if (strcmp(s, kSourceName[i]) == 0) {
      return i;
    }
  }
  return 0;
}

static int format_of(const char * s) {
  int i;
  for (i = 0; i < 3; i++) {
    if (strcmp(s, kFormatName[i]) == 0) {
      return i;
    }
  }
  return -1;
}

static void draft_new(struct Draft * d) {
  memset(d, 0, sizeof *d);
  d->published = 1;
  d->format = GDEFCORE_VIEWDEF_PAGE;
  snprintf(d->limit, sizeof d->limit, "%d", VIEWS_LIMIT_DEFAULT);
}

static void draft_from_body(struct Draft * d, const char * body, size_t body_len) {
  size_t i;
  char key[32];
  char text[16];
  memset(d, 0, sizeof *d);
  body_text(body, body_len, "name", d->name, sizeof d->name, &d->unfit);
  body_text(body, body_len, "type", d->type, sizeof d->type, &d->unfit);
  body_condition(body, body_len, d->condition, sizeof d->condition, &d->unfit);
  d->published = body_has(body, body_len, "published");
  body_text(body, body_len, "sort", d->sort, sizeof d->sort, &d->unfit);
  body_text(body, body_len, "sort2", d->sort2, sizeof d->sort2, &d->unfit);
  d->desc = body_has(body, body_len, "desc");
  d->desc2 = body_has(body, body_len, "desc2");
  body_text(body, body_len, "format", text, sizeof text, &d->unfit);
  d->format = format_of(text);
  body_text(body, body_len, "template", d->tmpl, sizeof d->tmpl, &d->unfit);
  body_text(body, body_len, "limit", d->limit, sizeof d->limit, &d->unfit);
  for (i = 0; i < VIEWS_PATHS; i++) {
    snprintf(key, sizeof key, "col%zu_field", i);
    body_text(body, body_len, key, d->col[d->ncol].path, sizeof d->col[0].path, &d->unfit);
    snprintf(key, sizeof key, "col%zu_label", i);
    body_text(body, body_len, key, d->col[d->ncol].label, sizeof d->col[0].label, &d->unfit);
    if (d->col[d->ncol].path[0] != '\0' || d->col[d->ncol].label[0] != '\0') {
      d->ncol += 1;
    }
  }
  for (i = 0; i < VIEWS_ARGS; i++) {
    snprintf(key, sizeof key, "arg%zu_name", i);
    body_text(body, body_len, key, d->arg[d->narg].name, sizeof d->arg[0].name, &d->unfit);
    snprintf(key, sizeof key, "arg%zu_source", i);
    body_text(body, body_len, key, text, sizeof text, &d->unfit);
    d->arg[d->narg].source = source_of(text);
    snprintf(key, sizeof key, "arg%zu_fixed", i);
    body_text(body, body_len, key, d->arg[d->narg].value, sizeof d->arg[0].value, &d->unfit);
    if (d->arg[d->narg].name[0] != '\0' || d->arg[d->narg].value[0] != '\0') {
      d->narg += 1;
    }
  }
}

/* The form as filled from a stored definition. What the form has no input for
 * is left out here and found by expressible(). */
static void draft_from_def(struct Draft * d, const GDEFCORE_ViewDef * def) {
  size_t i;
  int * unfit;
  memset(d, 0, sizeof *d);
  unfit = &d->unfit;
  fit(d->name, sizeof d->name, def->name, def->name_len, 1, unfit);
  fit(d->type, sizeof d->type, def->base, def->base_len, 1, unfit);
  fit(d->tmpl, sizeof d->tmpl, def->template_name, def->template_name_len, 1, unfit);
  d->format = def->format;
  snprintf(d->limit, sizeof d->limit, "%llu", (unsigned long long)def->page_size);
  for (i = 0; i < def->filter_count; i++) {
    const GDEFCORE_ViewDef_Filter * f = &def->filters[i];
    if (f->condition == NULL || f->optional) {
      continue;
    }
    if (!d->published && f->condition_len == sizeof kPublished - 1 &&
        memcmp(f->condition, kPublished, f->condition_len) == 0) {
      d->published = 1;
    } else if (d->condition[0] == '\0') {
      fit(d->condition, sizeof d->condition, f->condition, f->condition_len, 0, unfit);
      /* A browser would send a lone CR back as a line feed. */
      if (memchr(f->condition, '\r', f->condition_len) != NULL) {
        d->unfit = 1;
      }
    }
  }
  if (def->sort_count > 0) {
    const GDEFCORE_ViewDef_Sort * sort = &def->sorts[0];
    if (sort->key_count > 0) {
      fit(d->sort, sizeof d->sort, sort->keys[0].path, sort->keys[0].path_len, 1, unfit);
      d->desc = sort->keys[0].descending != 0;
    }
    if (sort->key_count > 1) {
      fit(d->sort2, sizeof d->sort2, sort->keys[1].path, sort->keys[1].path_len, 1, unfit);
      d->desc2 = sort->keys[1].descending != 0;
    }
  }
  for (i = 0; i < def->field_count && i < VIEWS_PATHS; i++) {
    const GDEFCORE_ViewDef_Field * f = &def->fields[i];
    fit(d->col[i].path, sizeof d->col[i].path, f->path, f->path_len, 1, unfit);
    fit(d->col[i].label, sizeof d->col[i].label, f->label, f->label_len, 1, unfit);
    d->ncol += 1;
  }
  for (i = 0; i < def->arg_count && i < VIEWS_ARGS; i++) {
    const GDEFCORE_ViewDef_Arg * a = &def->args[i];
    fit(d->arg[i].name, sizeof d->arg[i].name, a->name, a->name_len, 1, unfit);
    d->arg[i].source = a->source;
    fit(d->arg[i].value, sizeof d->arg[i].value, a->value, a->value_len, 1, unfit);
    d->narg += 1;
  }
}

struct Built {
  GDEFCORE_ViewDef_Field fields[VIEWS_PATHS];
  GDEFCORE_ViewDef_Filter filters[2];
  GDEFCORE_ViewDef_SortKey keys[2];
  GDEFCORE_ViewDef_Sort sort;
  GDEFCORE_ViewDef_Arg args[VIEWS_ARGS];
  GDEFCORE_ViewDef def;
};

static void add_filter(struct Built * b, const char * condition) {
  GDEFCORE_ViewDef_Filter * f = &b->filters[b->def.filter_count++];
  f->size = sizeof *f;
  f->condition = condition;
  f->condition_len = strlen(condition);
}

static void add_key(struct Built * b, const char * path, int descending) {
  GDEFCORE_ViewDef_SortKey * k = &b->keys[b->sort.key_count++];
  k->size = sizeof *k;
  k->path = path;
  k->path_len = strlen(path);
  k->descending = descending;
}

/* The core's definition of what the draft says. A limit that is not a number is
 * 0, which the core refuses with its reason. */
static void build_def(const struct Draft * d, struct Built * b) {
  size_t i;
  char * end = NULL;
  unsigned long long limit = strtoull(d->limit, &end, 10);
  memset(b, 0, sizeof *b);
  b->def.size = sizeof b->def;
  b->def.name = d->name;
  b->def.name_len = strlen(d->name);
  b->def.base = d->type;
  b->def.base_len = strlen(d->type);
  for (i = 0; i < d->ncol; i++) {
    b->fields[i].size = sizeof b->fields[i];
    b->fields[i].path = d->col[i].path;
    b->fields[i].path_len = strlen(d->col[i].path);
    b->fields[i].label = d->col[i].label;
    b->fields[i].label_len = strlen(d->col[i].label);
  }
  b->def.fields = b->fields;
  b->def.field_count = d->ncol;
  if (d->published) {
    add_filter(b, kPublished);
  }
  if (d->condition[0] != '\0') {
    add_filter(b, d->condition);
  }
  b->def.filters = b->filters;
  if (d->sort[0] != '\0' || d->sort2[0] != '\0') {
    add_key(b, d->sort, d->desc);
    if (d->sort2[0] != '\0') {
      add_key(b, d->sort2, d->desc2);
    }
    b->sort.size = sizeof b->sort;
    b->sort.name = "default";
    b->sort.name_len = 7;
    b->sort.label = "Default";
    b->sort.label_len = 7;
    b->sort.keys = b->keys;
    b->def.sorts = &b->sort;
    b->def.sort_count = 1;
  }
  for (i = 0; i < d->narg; i++) {
    b->args[i].size = sizeof b->args[i];
    b->args[i].name = d->arg[i].name;
    b->args[i].name_len = strlen(d->arg[i].name);
    b->args[i].source = d->arg[i].source;
    b->args[i].value = d->arg[i].value;
    b->args[i].value_len = strlen(d->arg[i].value);
  }
  b->def.args = b->args;
  b->def.arg_count = d->narg;
  b->def.format = d->format;
  b->def.template_name = d->tmpl;
  b->def.template_name_len = strlen(d->tmpl);
  b->def.page_size = (end != NULL && *end == '\0' && d->limit[0] != '\0') ? limit : 0;
}

/* Whether a save from the form filled from @p def would keep all it says: 1,
 * 0 (the view is read-only here), or -1 when it cannot be told. A view that no
 * longer resolves cannot be explained, so it is compared member by member:
 * one the form can say is repaired here. */
static int expressible(struct Ctx * c, const GDEFCORE_ViewDef * def) {
  struct Draft d;
  struct Built b;
  char * stored = NULL;
  char * again = NULL;
  size_t stored_n = 0;
  size_t again_n = 0;
  GDEFCORE_Result rc;
  int same = 0;
  draft_from_def(&d, def);
  if (d.unfit) {
    return 0;
  }
  build_def(&d, &b);
  rc = gdefcore_viewdef_explain(c->catalog, def, &stored, &stored_n, NULL, 0);
  if (rc == GDEFCORE_ERR_INVALID) {
    return gdefcore_viewdef_same(def, &b.def);
  }
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_viewdef_explain(c->catalog, &b.def, &again, &again_n, NULL, 0);
  }
  if (rc == GDEFCORE_OK) {
    same = stored_n == again_n && memcmp(stored, again, stored_n) == 0;
  }
  gdefcore_text_free(c->catalog, stored);
  gdefcore_text_free(c->catalog, again);
  return rc == GDEFCORE_OK || rc == GDEFCORE_ERR_INVALID ? same : -1;
}

/* ---- drawing ----------------------------------------------------------------- */

static int attr(struct Page * page, const char * name, const char * value) {
  return page_str(page, " ") != 0 || page_str(page, name) != 0 ||
         page_str(page, "=\"") != 0 || page_esc(page, value, strlen(value)) != 0 ||
         page_str(page, "\"") != 0;
}

static int text_input(struct Page * page, const char * label, const char * name,
    const char * value, int readonly) {
  return page_str(page, "<p><label>") != 0 || page_esc(page, label, strlen(label)) != 0 ||
         page_str(page, " <input type=\"text\"") != 0 || attr(page, "name", name) != 0 ||
         attr(page, "value", value) != 0 || (readonly && page_str(page, " readonly") != 0) ||
         page_str(page, "></label></p>");
}

static int select_of(struct Page * page, const char * name, const char * const * options,
    size_t first, size_t last, const char * current) {
  size_t i;
  if (page_str(page, "<select") != 0 || attr(page, "name", name) != 0 ||
      page_str(page, ">") != 0) {
    return -1;
  }
  for (i = first; i <= last; i++) {
    if (page_str(page, "<option") != 0 || attr(page, "value", options[i]) != 0 ||
        (strcmp(options[i], current) == 0 && page_str(page, " selected") != 0) ||
        page_str(page, ">") != 0 || page_esc(page, options[i], strlen(options[i])) != 0 ||
        page_str(page, "</option>") != 0) {
      return -1;
    }
  }
  return page_str(page, "</select>");
}

/* What may be written for the type: each field and the operators its kind takes,
 * from the core's own table. */
static int field_table(struct Ctx * c, struct Page * page, const char * type) {
  size_t count = 0;
  size_t i;
  if (type[0] == '\0' ||
      gdefcore_type_tree_field_count(c->catalog, type, strlen(type), &count) != GDEFCORE_OK) {
    return 0;
  }
  if (page_str(page, "<h2>Fields of ") != 0 || page_esc(page, type, strlen(type)) != 0 ||
      page_str(page, "</h2><table><thead><tr><th>Field</th><th>Operators</th>"
                     "</tr></thead><tbody>") != 0) {
    return -1;
  }
  for (i = 0; i < count; i++) {
    GDEFCORE_FieldInfo info;
    size_t n;
    size_t k;
    const char * const * ops;
    memset(&info, 0, sizeof info);
    info.size = sizeof info;
    if (gdefcore_type_tree_field(c->catalog, type, strlen(type), i, &info) != GDEFCORE_OK) {
      continue;
    }
    if (page_str(page, "<tr><td>") != 0 || page_esc(page, info.path, info.path_len) != 0 ||
        page_str(page, "</td><td>") != 0) {
      return -1;
    }
    if (info.type == GDEFSTOR_FIELD_GROUP) {
      if (page_str(page, "not in a condition") != 0) {
        return -1;
      }
    } else {
      ops = gdefcore_view_operators(info.type, &n);
      for (k = 0; k < n; k++) {
        /* A personal value is compared for equality only. */
        if (info.personal && strcmp(ops[k], "=") != 0 && strcmp(ops[k], "!=") != 0 &&
            strcmp(ops[k], "in") != 0) {
          continue;
        }
        if ((k > 0 && page_str(page, " ") != 0) || page_esc(page, ops[k], strlen(ops[k])) != 0) {
          return -1;
        }
      }
    }
    if (page_str(page, "</td></tr>") != 0) {
      return -1;
    }
  }
  return page_str(page, "</tbody></table>");
}

/* A view's preview: the saved view run as the signed-in editor. What the
 * template drew goes in a frame that runs nothing and posts nothing. */
/* A run's result, its body overwritten before it is given back. */
static void result_free(GDEFCORE_Catalog * catalog, GDEFCORE_ViewRun_Result * run) {
  if (run->body != NULL) {
    wipe(run->body, run->body_len);
  }
  gdefcore_viewrun_result_free(catalog, run);
}

static int preview_frame(struct Page * page, const GDEFCORE_ViewRun_Result * run) {
  return page_str(page, "<iframe class=\"preview\" title=\"Preview\" sandbox "
                        "width=\"100%\" height=\"400\" srcdoc=\"") != 0 ||
                 page_esc(page, run->body, run->body_len) != 0 ||
                 page_str(page, "\"></iframe>") != 0
             ? -1
             : 0;
}

static int preview_section(struct Ctx * c, struct Page * page, const GDEFCORE_ViewDef * def,
    const char * body, size_t body_len) {
  GDEFCORE_ViewRun_Value values[GDEFCORE_VIEWDEF_MAX_ARGS];
  char texts[GDEFCORE_VIEWDEF_MAX_ARGS][VIEWS_VALUE_MAX + 1];
  GDEFCORE_ViewRun_Options options;
  GDEFCORE_ViewRun_Result run;
  size_t i;
  size_t n = 0;
  int unfit = 0;
  int failed;
  GDEFCORE_Result rc;
  if (page_str(page, "<h2>Preview</h2>") != 0) {
    return -1;
  }
  for (i = 0; i < def->arg_count && n < GDEFCORE_VIEWDEF_MAX_ARGS; i++) {
    const GDEFCORE_ViewDef_Arg * a = &def->args[i];
    char key[VIEWS_NAME_MAX + 4];
    if (a->source != GDEFCORE_VIEW_SOURCE_URL && a->source != GDEFCORE_VIEW_SOURCE_EXPOSED) {
      continue;
    }
    snprintf(key, sizeof key, "p_%.*s", (int)a->name_len, a->name);
    body_text(body, body_len, key, texts[n], sizeof texts[n], &unfit);
    if (texts[n][0] == '\0') {
      continue;
    }
    memset(&values[n], 0, sizeof values[n]);
    values[n].size = sizeof values[n];
    values[n].name = a->name;
    values[n].name_len = a->name_len;
    values[n].value = texts[n];
    values[n].value_len = strlen(texts[n]);
    n += 1;
  }
  if (unfit) {
    return page_str(page, "<p>An example value is longer than a view takes.</p>");
  }
  memset(&options, 0, sizeof options);
  options.size = sizeof options;
  options.values = values;
  options.value_count = n;
  options.as_page = 1;
  memset(&run, 0, sizeof run);
  run.size = sizeof run;
  /* What the form edits: the current revision, published or not. */
  rc = gdefcore_viewrun_def(c->catalog, c->request, def, &options, &run);
  if (rc == GDEFCORE_OK) {
    char count[64];
    snprintf(count, sizeof count, "<p>%llu rows match; %llu are shown.</p>",
        (unsigned long long)run.total, (unsigned long long)run.rows);
    failed = page_str(page, count) != 0 || preview_frame(page, &run) != 0;
  } else if (run.refusal == GDEFCORE_VIEWRUN_BAD_ARGUMENT) {
    failed = page_str(page, "<p>") != 0 ||
             page_esc(page, run.refusal_text, strlen(run.refusal_text)) != 0 ||
             page_str(page, "</p>") != 0 ||
             (run.body != NULL && preview_frame(page, &run) != 0);
  } else if (run.refusal == GDEFCORE_VIEWRUN_OVER_BUDGET ||
             run.refusal == GDEFCORE_VIEWRUN_TOO_LARGE) {
    failed = page_str(page, "<p>") != 0 ||
             page_esc(page, run.refusal_text, strlen(run.refusal_text)) != 0 ||
             page_str(page, "</p>") != 0;
  } else if (run.refusal == GDEFCORE_VIEWRUN_NOT_FOUND) {
    char why[512];
    why[0] = '\0';
    if (gdefcore_viewdef_validate(c->catalog, def, why, sizeof why) != GDEFCORE_OK &&
        why[0] != '\0') {
      failed = page_str(page, "<p>The saved view does not run: ") != 0 ||
               page_esc(page, why, strlen(why)) != 0 || page_str(page, "</p>") != 0;
    } else {
      failed = page_str(page, "<p>The saved view shows you nothing.</p>") != 0;
    }
  } else {
    failed = rc == GDEFCORE_ERR_OOM ||
             page_str(page, "<p>The saved view does not run.</p>") != 0;
  }
  result_free(c->catalog, &run);
  return failed ? -1 : 0;
}

/* That the stored view no longer runs, and why; nothing when it does. */
static int broken_note(struct Ctx * c, struct Page * page, const GDEFCORE_ViewDef * def) {
  char why[512];
  why[0] = '\0';
  if (gdefcore_viewdef_validate(c->catalog, def, why, sizeof why) != GDEFCORE_ERR_INVALID ||
      why[0] == '\0') {
    return 0;
  }
  return page_str(page, "<p class=\"notice\">This view does not run: ") != 0 ||
                 page_esc(page, why, strlen(why)) != 0 ||
                 page_str(page, " Change it and save.</p>") != 0
             ? -1
             : 0;
}

/* Why a view is read-only here, and all it says. */
static int read_only_note(struct Ctx * c, struct Page * page, const GDEFCORE_ViewDef * def) {
  char why[512];
  char * text = NULL;
  size_t n = 0;
  int failed;
  why[0] = '\0';
  if (page_str(page, "<p class=\"notice\">This view says more than this form can. It is "
                     "shown read-only and cannot be saved from here.</p>") != 0) {
    return -1;
  }
  if (gdefcore_viewdef_explain(c->catalog, def, &text, &n, why, sizeof why) != GDEFCORE_OK) {
    return why[0] != '\0' && (page_str(page, "<p>The view does not run now: ") != 0 ||
                                 page_esc(page, why, strlen(why)) != 0 ||
                                 page_str(page, "</p>") != 0)
               ? -1
               : 0;
  }
  failed = page_str(page, "<p>What it says:</p><pre>") != 0 || page_esc(page, text, n) != 0 ||
           page_str(page, "</pre>") != 0;
  gdefcore_text_free(c->catalog, text);
  return failed ? -1 : 0;
}

static int checkbox(struct Page * page, const char * name, int on, const char * label) {
  return page_str(page, "<p><label><input type=\"checkbox\" value=\"1\"") != 0 ||
         attr(page, "name", name) != 0 || (on && page_str(page, " checked") != 0) ||
         page_str(page, "> ") != 0 || page_str(page, label) != 0 ||
         page_str(page, "</label></p>") != 0;
}

/* The inputs of the view's form, from @p d. */
static int form_inputs(struct Page * page, const struct Draft * d, int named) {
  size_t i;
  char key[32];
  int format = d->format < 0 || d->format > 2 ? 0 : d->format;
  if (text_input(page, "Name", "name", d->name, named) != 0 ||
      text_input(page, "Type", "type", d->type, 0) != 0 ||
      page_str(page, "<h2>Columns</h2>") != 0) {
    return -1;
  }
  for (i = 0; i < VIEWS_PATHS; i++) {
    snprintf(key, sizeof key, "col%zu_field", i);
    if (page_str(page, "<p><label>Path <input type=\"text\"") != 0 ||
        attr(page, "name", key) != 0 ||
        attr(page, "value", i < d->ncol ? d->col[i].path : "") != 0 ||
        page_str(page, "></label> ") != 0) {
      return -1;
    }
    snprintf(key, sizeof key, "col%zu_label", i);
    if (page_str(page, "<label>Heading <input type=\"text\"") != 0 ||
        attr(page, "name", key) != 0 ||
        attr(page, "value", i < d->ncol ? d->col[i].label : "") != 0 ||
        page_str(page, "></label></p>") != 0) {
      return -1;
    }
  }
  /* The parser drops the line break that follows a text area's tag. */
  if (page_str(page, "<h2>Which entries</h2>") != 0 ||
      checkbox(page, "published", d->published, "Published entries only") != 0 ||
      page_str(page, "<p><label>Condition <textarea name=\"condition\" rows=\"4\" cols=\"60\">\n") != 0 ||
      page_esc(page, d->condition, strlen(d->condition)) != 0 ||
      page_str(page, "</textarea></label> Written as the condition language does: "
                     "<code>(and (= field.kind \"news\") (= field.author $who))</code>. "
                     "An argument is <code>$name</code> and is declared below.</p>") != 0 ||
      text_input(page, "Sort by", "sort", d->sort, 0) != 0 ||
      checkbox(page, "desc", d->desc, "Descending") != 0 ||
      text_input(page, "Then by", "sort2", d->sort2, 0) != 0 ||
      checkbox(page, "desc2", d->desc2, "Descending") != 0 ||
      page_str(page, "<h2>Arguments</h2>") != 0) {
    return -1;
  }
  for (i = 0; i < VIEWS_ARGS; i++) {
    int src = i < d->narg ? d->arg[i].source : GDEFCORE_VIEW_SOURCE_URL;
    snprintf(key, sizeof key, "arg%zu_name", i);
    if (page_str(page, "<p><label>Name <input type=\"text\"") != 0 ||
        attr(page, "name", key) != 0 ||
        attr(page, "value", i < d->narg ? d->arg[i].name : "") != 0 ||
        page_str(page, "></label> <label>Source ") != 0) {
      return -1;
    }
    snprintf(key, sizeof key, "arg%zu_source", i);
    if (select_of(page, key, kSourceName, 1, 4, kSourceName[src < 1 || src > 4 ? 1 : src]) != 0 ||
        page_str(page, "</label> ") != 0) {
      return -1;
    }
    snprintf(key, sizeof key, "arg%zu_fixed", i);
    if (page_str(page, "<label>Value or default <input type=\"text\"") != 0 ||
        attr(page, "name", key) != 0 ||
        attr(page, "value", i < d->narg ? d->arg[i].value : "") != 0 ||
        page_str(page, "></label></p>") != 0) {
      return -1;
    }
  }
  return page_str(page, "<h2>Output</h2><p><label>A run gives ") != 0 ||
         select_of(page, "format", kFormatName, 0, 2, kFormatName[format]) != 0 ||
         page_str(page, "</label></p>") != 0 ||
         text_input(page, "Template (empty for view-table)", "template", d->tmpl, 0) != 0 ||
         text_input(page, "Rows in a page", "limit", d->limit, 0) != 0;
}

/* The form of a view: new when @p entity is empty, else @p def is what is
 * stored. @p reason is a refusal, drawn above the buttons; with @p with_preview
 * the posted preview values are in @p body. */
static int form_page(struct Ctx * c, const struct Draft * d, const char * entity,
    const GDEFCORE_ViewDef * def, const char * reason, const char * notice,
    int with_preview, const char * body, size_t body_len,
    struct GDEFWEB_Admin_Reply * out) {
  struct Page page;
  struct Draft kept;
  char principal[GDEFCORE_PUBLIC_ID_LEN + 1];
  const char * target = entity[0] != '\0' ? entity : principal;
  int editable = 1;
  size_t i;
  memset(&page, 0, sizeof page);
  page.alloc = c->alloc;
  if (!principal_id(c, principal)) {
    return unknown_admin("GET", out);
  }
  if (def != NULL) {
    editable = expressible(c, def);
    if (editable < 0) {
      return -1;
    }
    if (!editable) {
      draft_from_def(&kept, def);
      d = &kept;
    }
  }
  if (page_begin(&page, entity[0] != '\0' ? "Edit a view" : "New view") != 0 ||
      page_str(&page, "<h1>") != 0 ||
      page_str(&page, entity[0] != '\0' ? "Edit a view" : "New view") != 0 ||
      page_str(&page, "</h1>") != 0) {
    goto fail;
  }
  if (notice != NULL && (page_str(&page, "<p class=\"notice\" role=\"alert\">") != 0 ||
                            page_esc(&page, notice, strlen(notice)) != 0 ||
                            page_str(&page, "</p>") != 0)) {
    goto fail;
  }
  if (editable) {
    if (def != NULL && broken_note(c, &page, def) != 0) {
      goto fail;
    }
    if (page_str(&page, "<form method=\"post\" action=\"" VIEWS_BASE "/") != 0 ||
        page_esc(&page, entity[0] != '\0' ? d->name : "new",
            entity[0] != '\0' ? strlen(d->name) : 3) != 0 ||
        page_str(&page, "\">") != 0 || hidden_token(c, &page, "view-save", target) != 0 ||
        form_inputs(&page, d, entity[0] != '\0') != 0) {
      goto fail;
    }
    if (reason != NULL &&
        (page_str(&page, "<p class=\"notice\" role=\"alert\">Not saved: ") != 0 ||
            page_esc(&page, reason, strlen(reason)) != 0 || page_str(&page, "</p>") != 0)) {
      goto fail;
    }
    if (page_str(&page, "<p><button type=\"submit\" name=\"do\" value=\"save\">Save</button></p></form>") != 0) {
      goto fail;
    }
  } else {
    if (read_only_note(c, &page, def) != 0 || page_str(&page, "<fieldset disabled>") != 0 ||
        form_inputs(&page, d, 1) != 0 || page_str(&page, "</fieldset>") != 0) {
      goto fail;
    }
  }
  if (entity[0] != '\0') {
    char loc[VIEWS_NAME_MAX + 8];
    snprintf(loc, sizeof loc, "/v/%s", d->name);
    if (page_str(&page, "<p><a href=\"") != 0 || page_esc(&page, loc, strlen(loc)) != 0 ||
        page_str(&page, "\">The public page of this view</a></p>") != 0) {
      goto fail;
    }
    /* A preview: the saved view, with example values for what it asks. */
    if (page_str(&page, "<form method=\"post\" action=\"" VIEWS_BASE "/") != 0 ||
        page_esc(&page, d->name, strlen(d->name)) != 0 || page_str(&page, "\">") != 0 ||
        hidden_token(c, &page, "view-preview", target) != 0) {
      goto fail;
    }
    for (i = 0; def != NULL && i < def->arg_count; i++) {
      const GDEFCORE_ViewDef_Arg * a = &def->args[i];
      char key[VIEWS_NAME_MAX + 4];
      char sample[VIEWS_VALUE_MAX + 1];
      int ignore = 0;
      if (a->source != GDEFCORE_VIEW_SOURCE_URL && a->source != GDEFCORE_VIEW_SOURCE_EXPOSED) {
        continue;
      }
      snprintf(key, sizeof key, "p_%.*s", (int)a->name_len, a->name);
      body_text(with_preview ? body : "", with_preview ? body_len : 0, key, sample,
          sizeof sample, &ignore);
      if (page_str(&page, "<p><label>Example for ") != 0 ||
          page_esc(&page, a->name, a->name_len) != 0 ||
          page_str(&page, " <input type=\"text\"") != 0 || attr(&page, "name", key) != 0 ||
          attr(&page, "value", sample) != 0 || page_str(&page, "></label></p>") != 0) {
        goto fail;
      }
    }
    if (page_str(&page, "<p><button type=\"submit\" name=\"do\" value=\"preview\">Preview</button></p></form>") != 0) {
      goto fail;
    }
    if (with_preview && def != NULL && preview_section(c, &page, def, body, body_len) != 0) {
      goto fail;
    }
    if (page_str(&page, "<form method=\"post\" action=\"" VIEWS_BASE "/") != 0 ||
        page_esc(&page, d->name, strlen(d->name)) != 0 || page_str(&page, "\">") != 0 ||
        hidden_token(c, &page, "view-delete", target) != 0 ||
        page_str(&page, "<p><label>To delete this view type its name: <input type=\"text\" "
                        "name=\"confirm\"></label> <button type=\"submit\" name=\"do\" "
                        "value=\"delete\">Delete</button></p></form>") != 0) {
      goto fail;
    }
  }
  if (field_table(c, &page, d->type) != 0) {
    goto fail;
  }
  return take_page(&page, out);
fail:
  page_free(&page);
  return -1;
}

static int list_page(struct Ctx * c, struct GDEFWEB_Admin_Reply * out) {
  struct Page page;
  char ** names = NULL;
  size_t count = 0;
  size_t i;
  memset(&page, 0, sizeof page);
  page.alloc = c->alloc;
  if (page_begin(&page, "Views") != 0 || page_str(&page, "<h1>Views</h1>") != 0 ||
      page_str(&page, "<p><a href=\"" VIEWS_BASE "/new\">New view</a></p>") != 0) {
    goto fail;
  }
  if (gdefcore_viewdef_names(c->catalog, &names, &count) != GDEFCORE_OK) {
    goto fail;
  }
  if (count == 0 && page_str(&page, "<p>There is no view yet.</p>") != 0) {
    goto fail;
  }
  if (count > 0 && page_str(&page, "<ul>") != 0) {
    goto fail;
  }
  for (i = 0; i < count; i++) {
    if (page_str(&page, "<li><a href=\"" VIEWS_BASE "/") != 0 ||
        page_esc(&page, names[i], strlen(names[i])) != 0 || page_str(&page, "\">") != 0 ||
        page_esc(&page, names[i], strlen(names[i])) != 0 || page_str(&page, "</a></li>") != 0) {
      goto fail;
    }
  }
  if (count > 0 && page_str(&page, "</ul>") != 0) {
    goto fail;
  }
  gdefcore_viewdef_names_free(c->catalog, names, count);
  return take_page(&page, out);
fail:
  gdefcore_viewdef_names_free(c->catalog, names, count);
  page_free(&page);
  return -1;
}

/* ---- writes ------------------------------------------------------------------- */

static int apply_changeset(struct Ctx * c, GDEFCORE_Changeset * cs, char * why, size_t why_cap) {
  int risk = 0;
  GDEFCORE_Result r = gdefcore_changeset_rate(cs, &risk);
  if (r == GDEFCORE_OK) {
    if (risk == GDEFCORE_RISK_HIGH) {
      char confirm[256];
      size_t n = touched_confirm(cs, confirm, sizeof confirm);
      r = n > 0 ? gdefcore_changeset_apply(cs, confirm, n) : GDEFCORE_ERR_INVALID;
    } else {
      r = gdefcore_changeset_apply(cs, NULL, 0);
    }
  }
  if (r != GDEFCORE_OK) {
    size_t n = 0;
    const char * text = gdefcore_changeset_refusal(cs, &n);
    if (text != NULL && n > 0) {
      snprintf(why, why_cap, "%.*s", (int)n, text);
    }
  }
  (void)c;
  return r == GDEFCORE_OK ? 0 : (r == GDEFCORE_ERR_OOM ? -1 : 1);
}

static int save_post(struct Ctx * c, const char * entity, const char * route_name,
    const char * body, size_t body_len, struct GDEFWEB_Admin_Reply * out) {
  struct Draft d;
  struct Built b;
  GDEFCORE_ViewDef * stored = NULL;
  char target[GDEFCORE_PUBLIC_ID_LEN + 1];
  char principal[GDEFCORE_PUBLIC_ID_LEN + 1];
  char own[GDEFCORE_PUBLIC_ID_LEN + 1];
  char why[512];
  const char * reason = NULL;
  const char * notice = NULL;
  uint64_t base = 0;
  GDEFCORE_Changeset * cs = NULL;
  const char * who;
  size_t who_n = 0;
  int editable = 1;
  int rc;
  GDEFCORE_Result r;
  why[0] = '\0';
  if (!principal_id(c, principal)) {
    return unknown_admin("POST", out);
  }
  draft_from_body(&d, body, body_len);
  if (entity[0] != '\0') {
    /* An edit keeps the name the view has; the form shows it and cannot change it. */
    int ignore = 0;
    fit(d.name, sizeof d.name, route_name, strlen(route_name), 1, &ignore);
    if (gdefcore_viewdef_get(c->catalog, route_name, strlen(route_name), &stored) !=
        GDEFCORE_OK) {
      return unknown_admin("POST", out);
    }
    editable = expressible(c, stored);
    if (editable < 0) {
      gdefcore_viewdef_def_free(stored);
      return -1;
    }
  }
  if (!editable) {
    notice = "Not saved: this view is read-only here. Nothing was changed.";
  } else if (!token_for(c, body, body_len, "view-save", target, &base) ||
             (entity[0] != '\0' ? strncmp(target, entity, GDEFCORE_PUBLIC_ID_LEN) != 0
                                : strncmp(target, principal, GDEFCORE_PUBLIC_ID_LEN) != 0)) {
    notice = "Not saved: the form was out of date. Nothing was changed.";
  } else if (entity[0] != '\0' && !base_matches(c->catalog, entity, base)) {
    notice = "Not saved: this was changed while you were editing. Nothing was changed.";
  } else if (entity[0] == '\0' && view_entity(c, d.name, own)) {
    reason = "a view of that name exists already; open it to change it";
  } else if (d.unfit) {
    reason = "a value is longer than this form takes, or holds a line break";
  } else if (d.format < 0) {
    reason = "the output is page, csv or json";
  }
  if (reason == NULL && notice == NULL) {
    build_def(&d, &b);
    who = gdefcore_request_principal(c->request, &who_n);
    if (gdefcore_changeset_prepare(c->catalog, who, who_n, &cs) != GDEFCORE_OK) {
      gdefcore_viewdef_def_free(stored);
      return -1;
    }
    gdefcore_changeset_set_request(cs, c->request);
    r = gdefcore_viewdef_stage(cs, &b.def);
    if (r == GDEFCORE_OK) {
      rc = apply_changeset(c, cs, why, sizeof why);
      r = rc == 0 ? GDEFCORE_OK : (rc < 0 ? GDEFCORE_ERR_OOM : GDEFCORE_ERR_INVALID);
    } else {
      size_t n = 0;
      const char * text = gdefcore_changeset_refusal(cs, &n);
      if (text != NULL && n > 0) {
        snprintf(why, sizeof why, "%.*s", (int)n, text);
      }
    }
    gdefcore_changeset_destroy(cs);
    if (r == GDEFCORE_ERR_OOM) {
      gdefcore_viewdef_def_free(stored);
      return -1;
    }
    if (r != GDEFCORE_OK) {
      reason = why[0] != '\0' ? why : "the view could not be saved";
    }
  }
  if (reason != NULL || notice != NULL) {
    rc = form_page(c, &d, entity, stored, reason, notice, 0, NULL, 0, out);
    gdefcore_viewdef_def_free(stored);
    return rc;
  }
  gdefcore_viewdef_def_free(stored);
  say(c->catalog, c->request, GDEFCORE_MESSAGE_STATUS, "Saved.");
  {
    char loc[VIEWS_NAME_MAX + sizeof VIEWS_BASE + 4];
    snprintf(loc, sizeof loc, VIEWS_BASE "/%s", d.name);
    return redirect_to(out, loc);
  }
}

static int delete_post(struct Ctx * c, const char * entity, const char * name,
    const GDEFCORE_ViewDef * def, const char * body, size_t body_len,
    struct GDEFWEB_Admin_Reply * out) {
  struct Draft d;
  char target[GDEFCORE_PUBLIC_ID_LEN + 1];
  char typed[VIEWS_NAME_MAX + 1];
  char why[256];
  uint64_t base = 0;
  GDEFCORE_Changeset * cs = NULL;
  const char * who;
  size_t who_n = 0;
  int unfit = 0;
  int rc;
  why[0] = '\0';
  draft_from_def(&d, def);
  if (!token_for(c, body, body_len, "view-delete", target, &base) ||
      strncmp(target, entity, GDEFCORE_PUBLIC_ID_LEN) != 0 ||
      !base_matches(c->catalog, entity, base)) {
    return form_page(c, &d, entity, def, NULL,
        "Not deleted: the form was out of date. Nothing was changed.", 0, NULL, 0, out);
  }
  body_text(body, body_len, "confirm", typed, sizeof typed, &unfit);
  if (unfit || strcmp(typed, name) != 0) {
    return form_page(c, &d, entity, def, NULL,
        "Not deleted: the name typed does not match. Nothing was changed.", 0, NULL, 0, out);
  }
  who = gdefcore_request_principal(c->request, &who_n);
  if (gdefcore_changeset_prepare(c->catalog, who, who_n, &cs) != GDEFCORE_OK) {
    return -1;
  }
  gdefcore_changeset_set_request(cs, c->request);
  rc = gdefcore_viewdef_delete(cs, name, strlen(name)) == GDEFCORE_OK
           ? apply_changeset(c, cs, why, sizeof why)
           : 1;
  gdefcore_changeset_destroy(cs);
  if (rc < 0) {
    return -1;
  }
  say(c->catalog, c->request, rc == 0 ? GDEFCORE_MESSAGE_STATUS : GDEFCORE_MESSAGE_ERROR,
      rc == 0 ? "Deleted." : "Not deleted.");
  return redirect_to(out, VIEWS_BASE);
}

static int preview_post(struct Ctx * c, const char * entity, const GDEFCORE_ViewDef * def,
    const char * body, size_t body_len, struct GDEFWEB_Admin_Reply * out) {
  struct Draft d;
  char target[GDEFCORE_PUBLIC_ID_LEN + 1];
  uint64_t base = 0;
  draft_from_def(&d, def);
  if (!token_for(c, body, body_len, "view-preview", target, &base) ||
      strncmp(target, entity, GDEFCORE_PUBLIC_ID_LEN) != 0) {
    return form_page(c, &d, entity, def, NULL, "Not shown: the form was out of date.", 0, NULL, 0,
        out);
  }
  return form_page(c, &d, entity, def, NULL, NULL, 1, body, body_len, out);
}

/* ---- dispatch ----------------------------------------------------------------- */

int gdefweb_views_path(const char * path) {
  return strcmp(path, VIEWS_BASE) == 0 || strncmp(path, VIEWS_BASE "/", sizeof VIEWS_BASE) == 0;
}

int gdefweb_views_serve(const GDEFWEB_Allocator * alloc, GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, GDEFCORE_Keyring * keyring, const uint8_t * root,
    size_t root_len, const char * session, size_t session_len, GDEFCORE_Routes * routes,
    const char * method, const char * path, const char * body, size_t body_len,
    struct GDEFWEB_Admin_Reply * out) {
  struct Ctx c;
  int is_get = strcmp(method, "GET") == 0;
  const char * seg;
  char name[VIEWS_NAME_MAX + 1];
  char entity[GDEFCORE_PUBLIC_ID_LEN + 1];
  c.alloc = alloc;
  c.catalog = catalog;
  c.request = request;
  c.keyring = keyring;
  c.root = root;
  c.root_len = root_len;
  c.session = session;
  c.session_len = session_len;
  /* The route's own check is the permission, and the answer to one a person
   * lacks is the answer to a page that is not there. */
  if (!gdefweb_nav_follows(routes, request, VIEWS_BASE, "core.admin-views") ||
      !gdefweb_views_path(path)) {
    return unknown_admin(method, out);
  }
  if (strcmp(path, VIEWS_BASE) == 0) {
    return is_get ? list_page(&c, out) : unknown_admin(method, out);
  }
  seg = path + sizeof VIEWS_BASE;
  if (!name_segment_ok(seg, strlen(seg))) {
    return unknown_admin(method, out);
  }
  memcpy(name, seg, strlen(seg) + 1);
  if (strcmp(name, "new") == 0) {
    struct Draft d;
    draft_new(&d);
    if (is_get) {
      return form_page(&c, &d, "", NULL, NULL, NULL, 0, NULL, 0, out);
    }
    if (strcmp(method, "POST") != 0) {
      return unknown_admin(method, out);
    }
    return save_post(&c, "", "", body, body_len, out);
  }
  if (!view_entity(&c, name, entity)) {
    return unknown_admin(method, out);
  }
  {
    GDEFCORE_ViewDef * def = NULL;
    struct Draft d;
    char action[16];
    int ignore = 0;
    int rc;
    action[0] = '\0';
    if (!is_get) {
      body_text(body, body_len, "do", action, sizeof action, &ignore);
    }
    if (strcmp(action, "save") == 0) {
      return save_post(&c, entity, name, body, body_len, out);
    }
    if (!is_get && strcmp(action, "delete") != 0 && strcmp(action, "preview") != 0) {
      return unknown_admin(method, out);
    }
    if (gdefcore_viewdef_get(catalog, name, strlen(name), &def) != GDEFCORE_OK) {
      return unknown_admin(method, out);
    }
    if (is_get) {
      draft_from_def(&d, def);
      rc = form_page(&c, &d, entity, def, NULL, NULL, 0, NULL, 0, out);
    } else if (strcmp(action, "delete") == 0) {
      rc = delete_post(&c, entity, name, def, body, body_len, out);
    } else {
      rc = preview_post(&c, entity, def, body, body_len, out);
    }
    gdefcore_viewdef_def_free(def);
    return rc;
  }
}

/* ---- the public page --------------------------------------------------------- */

int gdefweb_views_public_path(const char * path) {
  return path != NULL && strncmp(path, "/v/", 3) == 0 && path[3] != '\0';
}

/* What a request's query asks of a view. */
struct Query {
  GDEFCORE_ViewRun_Value values[VIEWS_QUERY_MAX];
  char names[VIEWS_QUERY_MAX][VIEWS_NAME_MAX + 1];
  char texts[VIEWS_QUERY_MAX][VIEWS_VALUE_MAX + 1];
  size_t count;
  char sort[VIEWS_VALUE_MAX + 1];
  size_t sort_len;
  uint64_t page;
};

/* A page number: 1 to nine digits. */
static int page_number(const char * s, size_t n, uint64_t * out) {
  uint64_t v = 0;
  size_t i;
  if (n == 0 || n > 9) {
    return -1;
  }
  for (i = 0; i < n; i++) {
    if (s[i] < '0' || s[i] > '9') {
      return -1;
    }
    v = v * 10 + (uint64_t)(s[i] - '0');
  }
  *out = v;
  return 0;
}

/* One value of an argument, the last one given for its name. */
static int query_add(struct Query * q, const char * name, size_t name_len,
    const char * value, size_t value_len) {
  size_t i;
  for (i = 0; i < q->count; i++) {
    if (q->values[i].name_len == name_len && memcmp(q->names[i], name, name_len) == 0) {
      break;
    }
  }
  if (i == VIEWS_QUERY_MAX) {
    return -1;
  }
  memcpy(q->names[i], name, name_len);
  memcpy(q->texts[i], value, value_len);
  q->values[i].size = sizeof q->values[i];
  q->values[i].name = q->names[i];
  q->values[i].name_len = name_len;
  q->values[i].value = q->texts[i];
  q->values[i].value_len = value_len;
  q->count += i == q->count;
  return 0;
}

/*
 * Read a raw query string: `sort`, `page`, and every other pair as a value for
 * an argument, which the run ignores where the view has none of that name. An
 * empty value is one not given. -1 for what does not decode, is longer than a
 * view takes, or is more than one run takes: nothing is dropped, since a
 * dropped filter would widen the result.
 */
static int read_query(const char * query, struct Query * q) {
  const char * p = query;
  while (*p != '\0') {
    const char * amp = strchr(p, '&');
    size_t seg = amp == NULL ? strlen(p) : (size_t)(amp - p);
    const char * eq = (const char *)memchr(p, '=', seg);
    char name[VIEWS_VALUE_MAX + 1];
    char value[VIEWS_VALUE_MAX + 1];
    size_t name_len = 0;
    size_t value_len = 0;
    if (pct_decode(p, eq == NULL ? seg : (size_t)(eq - p), name, sizeof name, &name_len) != 0 ||
        (eq != NULL && pct_decode(eq + 1, seg - (size_t)(eq + 1 - p), value, sizeof value,
                           &value_len) != 0)) {
      return -1;
    }
    if (memchr(name, '\0', name_len) != NULL || memchr(value, '\0', value_len) != NULL) {
      return -1;
    }
    p += seg + (amp != NULL);
    /* A name longer than an argument's, and the language a link carries, are
     * no argument. */
    if (value_len == 0 || name_len == 0 || name_len > VIEWS_NAME_MAX ||
        (name_len == 8 && memcmp(name, "language", 8) == 0)) {
      continue;
    }
    if (name_len == 4 && memcmp(name, "page", 4) == 0) {
      if (page_number(value, value_len, &q->page) != 0) {
        return -1;
      }
    } else if (name_len == 4 && memcmp(name, "sort", 4) == 0) {
      memcpy(q->sort, value, value_len);
      q->sort_len = value_len;
    } else if (query_add(q, name, name_len, value, value_len) != 0) {
      return -1;
    }
  }
  return 0;
}

/* <head>, in the language the request is shown in. */
static int html_head(struct Page * page, const char * lang,
    const char * title) {
  return page_str(page, "<!doctype html><html") != 0 ||
         attr(page, "lang", lang) != 0 ||
         page_str(page, "><head><meta charset=\"utf-8\"><title>") != 0 ||
         page_esc(page, title, strlen(title)) != 0 || page_str(page, "</title></head><body>") != 0;
}

/* A view that is not there for this reader: one answer for every reason. */
static int view_not_found(struct GDEFWEB_Admin_Reply * out) {
  out->status = 404;
  out->reason = "Not Found";
  out->type = "text/plain; charset=utf-8";
  return 0;
}

/* A copy of @p n bytes, and @p more after them, as the reply's body. */
static int reply_text(const GDEFWEB_Allocator * alloc, struct GDEFWEB_Admin_Reply * out,
    const char * text, size_t n, const char * more) {
  size_t m = strlen(more);
  char * copy = (char *)gcu_allocator_malloc(alloc, n + m + 1);
  if (copy == NULL) {
    return -1;
  }
  if (n > 0) {
    memcpy(copy, text, n);
  }
  memcpy(copy + n, more, m + 1);
  out->body = copy;
  out->len = n + m;
  return 0;
}

/* The site's page around what the view's template drew. */
static int view_shell(const GDEFWEB_Allocator * alloc, GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const char * name, const GDEFCORE_ViewRun_Result * run,
    struct GDEFWEB_Admin_Reply * out) {
  const char * notice = run->refusal == GDEFCORE_VIEWRUN_BAD_ARGUMENT ? run->refusal_text : NULL;
  struct Page page;
  char lang[GDEFCORE_LANGUAGE_TAG_SIZE];
  size_t lang_n = 0;
  const char * set = gdefcore_request_language(request, &lang_n);
  memset(&page, 0, sizeof page);
  page.alloc = alloc;
  if (set != NULL && lang_n > 0 && lang_n < sizeof lang) {
    memcpy(lang, set, lang_n);
  } else if (gdefcore_language_default(catalog, lang, &lang_n) != GDEFCORE_OK) {
    return -1;
  }
  lang[lang_n] = '\0';
  if (html_head(&page, lang, name) != 0 || page_str(&page, "<h1>") != 0 ||
      page_esc(&page, name, strlen(name)) != 0 || page_str(&page, "</h1>") != 0 ||
      (notice != NULL &&
          (page_str(&page, "<p class=\"notice\" role=\"alert\">") != 0 ||
              page_esc(&page, notice, strlen(notice)) != 0 || page_str(&page, "</p>") != 0)) ||
      page_add(&page, run->body, run->body_len) != 0 ||
      page_str(&page, "</body></html>") != 0) {
    page_free(&page);
    return -1;
  }
  out->status = 200;
  out->reason = "OK";
  out->type = "text/html; charset=utf-8";
  out->body = page.p;
  out->len = page.n;
  return 0;
}

int gdefweb_views_public(const GDEFWEB_Allocator * alloc, GDEFCORE_Catalog * catalog,
    GDEFCORE_Request * request, const char * path, const char * query,
    struct GDEFWEB_Admin_Reply * out) {
  const char * name = path + 3;
  struct Query * q;
  GDEFCORE_ViewRun_Options options;
  GDEFCORE_ViewRun_Result run;
  GDEFCORE_Result rc;
  int result;
  memset(out, 0, sizeof *out);
  if (!name_segment_ok(name, strlen(name))) {
    return view_not_found(out);
  }
  q = (struct Query *)gcu_allocator_malloc(alloc, sizeof *q);
  if (q == NULL) {
    return -1;
  }
  q->count = 0;
  q->sort_len = 0;
  q->page = 0;
  if (read_query(query == NULL ? "" : query, q) != 0) {
    gcu_allocator_free(alloc, q);
    return view_not_found(out);
  }
  /* A visitor chooses arguments, a sort and a page: never a cap or a budget. */
  memset(&options, 0, sizeof options);
  options.size = sizeof options;
  options.values = q->values;
  options.value_count = q->count;
  options.sort = q->sort;
  options.sort_len = q->sort_len;
  options.page = q->page;
  options.base_path = path;
  options.base_path_len = strlen(path);
  memset(&run, 0, sizeof run);
  run.size = sizeof run;
  rc = gdefcore_viewrun(catalog, request, name, strlen(name), &options, &run);
  gcu_allocator_free(alloc, q);
  if (rc != GDEFCORE_OK) {
    if (run.refusal == GDEFCORE_VIEWRUN_NOT_FOUND) {
      result = view_not_found(out);
    } else if (run.refusal == GDEFCORE_VIEWRUN_BAD_ARGUMENT && run.body != NULL) {
      /* The page with its form, so the value can be put right. */
      result = view_shell(alloc, catalog, request, name, &run, out);
      if (result == 0) {
        out->status = 422;
        out->reason = "Unprocessable Content";
      }
    } else if (run.refusal == GDEFCORE_VIEWRUN_OVER_BUDGET ||
               run.refusal == GDEFCORE_VIEWRUN_TOO_LARGE ||
               run.refusal == GDEFCORE_VIEWRUN_BAD_ARGUMENT) {
      out->status = 422;
      out->reason = "Unprocessable Content";
      out->type = "text/plain; charset=utf-8";
      result = reply_text(alloc, out, run.refusal_text, strlen(run.refusal_text), "\n");
    } else {
      result = -1;
    }
  } else if (run.format == GDEFCORE_VIEWRUN_PAGE) {
    result = view_shell(alloc, catalog, request, name, &run, out);
  } else {
    const int csv = run.format == GDEFCORE_VIEWRUN_CSV;
    out->status = 200;
    out->reason = "OK";
    out->type = csv ? "text/csv; charset=utf-8" : "application/json; charset=utf-8";
    /* The name is of letters, digits, `-` and `_`, checked above. */
    snprintf(out->disposition, sizeof out->disposition, "attachment; filename=\"%s.%s\"", name,
        csv ? "csv" : "json");
    result = reply_text(alloc, out, run.body, run.body_len, "");
  }
  result_free(catalog, &run);
  return result;
}

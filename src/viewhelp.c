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
 * The help of the view editor (viewhelp.h). Each type is read once. The paths
 * are gathered into sets and then drawn: the same sets fill the datalists and
 * the help beside the form. The closed types and fields are the ones the
 * core's viewdef.h states; what a module declares is offered only when the
 * core accepts it now.
 */

#include "viewhelp.h"

#include <ghoti.io/defiant-core/access.h>
#include <ghoti.io/defiant-core/module.h>
#include <ghoti.io/defiant-core/viewdef.h>

#include <stdio.h>
#include <string.h>

static const char kAccount[] = "core.account";

/* The modules of one tenant. */
struct Modules {
  GDEFCORE_Host * host;
  const uint8_t * tenant;
  size_t tenant_len;
};

/* Where a gathered path goes. */
enum Set {
  S_PATH,    /* a column */
  S_SORT,    /* a sort key: a path through no list */
  S_LIST,    /* a list that has settings */
  S_RECORD,  /* a path a rule names for a record */
  S_FILTER,  /* a named filter */
  S_TYPE,    /* a base type */
  S_TEMPLATE,
  S_VALUE, /* a value template */
  /* Only said beside the form. */
  S_THROUGH, /* paths through one reference */
  S_REVERSE, /* paths through a reverse step */
  S_NAMED,   /* paths through a named path */
  S_SIGNED,  /* a named filter with its parameters */
  S_COUNT
};

struct Strings {
  char ** at;
  size_t n;
  size_t cap;
};

/* A field of a type, as far as the help needs it. */
struct HelpField {
  char * path;
  int type;
  int scale;
  int many;      /* it holds a list */
  int lists;     /* the lists on its path, its own included */
  int personal;
  int hidden;    /* closed or governed: never said */
  struct Strings targets;
};

struct HelpType {
  char * name;
  struct HelpField * fields;
  size_t count;
};

struct Help {
  const GDEFWEB_Allocator * alloc;
  GDEFCORE_Catalog * catalog;
  const char * base;
  struct Strings sets[S_COUNT];
  struct HelpType ** types; /* those read so far */
  size_t ntypes;
  size_t captypes;
  int oom;
};

/* ---- texts ---------------------------------------------------------------- */

static char * copy(struct Help * h, const char * a, size_t an, const char * b) {
  const size_t bn = strlen(b);
  char * out = (char *)gcu_allocator_malloc(h->alloc, an + bn + 1);
  if (out == NULL) {
    h->oom = 1;
    return NULL;
  }
  memcpy(out, a, an);
  memcpy(out + an, b, bn + 1);
  return out;
}

static int has(const struct Strings * s, const char * text) {
  size_t i;
  for (i = 0; i < s->n; i++) {
    if (strcmp(s->at[i], text) == 0) {
      return 1;
    }
  }
  return 0;
}

/* Add the first @p n bytes of @p a followed by @p b, unless it is there. */
static void put(struct Help * h, struct Strings * s, const char * a, size_t n, const char * b) {
  char * text = copy(h, a, n, b);
  if (text == NULL) {
    return;
  }
  if (has(s, text)) {
    gcu_allocator_free(h->alloc, text);
    return;
  }
  if (s->n == s->cap) {
    const size_t cap = s->cap == 0 ? 16 : s->cap * 2;
    char ** at = (char **)gcu_allocator_realloc(h->alloc, s->at, cap * sizeof *at);
    if (at == NULL) {
      h->oom = 1;
      gcu_allocator_free(h->alloc, text);
      return;
    }
    s->at = at;
    s->cap = cap;
  }
  s->at[s->n++] = text;
}

static void add(struct Help * h, enum Set set, const char * text) {
  put(h, &h->sets[set], text, strlen(text), "");
}

static void strings_free(struct Help * h, struct Strings * s) {
  size_t i;
  for (i = 0; i < s->n; i++) {
    gcu_allocator_free(h->alloc, s->at[i]);
  }
  gcu_allocator_free(h->alloc, s->at);
  memset(s, 0, sizeof *s);
}

/* ---- the schema ----------------------------------------------------------- */

/* Types no definition reaches (viewdef.h). */
static int closed_type(const char * name) {
  return strcmp(name, "core.changeset") == 0 || strcmp(name, "core.account_epoch") == 0 ||
         strcmp(name, "core.entity_type") == 0 || strcmp(name, "core.relation_row") == 0 ||
         strcmp(name, "core.relation") == 0;
}

/* Fields no definition reaches, and those that are secrets of an account. */
static int closed_field(const char * type, const char * field) {
  if (strcmp(type, kAccount) == 0) {
    return strcmp(field, "password") == 0 || strcmp(field, "epoch_id") == 0;
  }
  return strcmp(type, "core.setting") == 0 && strcmp(field, "value") == 0;
}

/* Whether a callback governs @p path of @p type or a group it is in. */
static int governed(struct Help * h, const char * type, const char * path) {
  const size_t len = strlen(path);
  size_t i;
  for (i = 1; i <= len; i++) {
    if ((i == len || path[i] == '.') &&
        gdefcore_access_field_governed(h->catalog, type, strlen(type), path, i)) {
      return 1;
    }
  }
  return 0;
}

static void type_free(struct Help * h, struct HelpType * t) {
  size_t i;
  for (i = 0; i < t->count; i++) {
    gcu_allocator_free(h->alloc, t->fields[i].path);
    strings_free(h, &t->fields[i].targets);
  }
  gcu_allocator_free(h->alloc, t->fields);
  gcu_allocator_free(h->alloc, t->name);
  gcu_allocator_free(h->alloc, t);
}

/* How many lists the path of @p field of @p t goes through. */
static int lists_of(const struct HelpType * t, const struct HelpField * field) {
  int n = field->many;
  size_t i;
  for (i = 0; i < t->count; i++) {
    const size_t len = strlen(t->fields[i].path);
    if (t->fields[i].many && strncmp(field->path, t->fields[i].path, len) == 0 &&
        field->path[len] == '.') {
      n++;
    }
  }
  return n;
}

/* The type called @p name, read once; one that is not there has no field.
 * NULL only for no memory. */
static const struct HelpType * type_of(struct Help * h, const char * name) {
  struct HelpType * t;
  size_t count = 0;
  size_t i;
  for (i = 0; i < h->ntypes; i++) {
    if (strcmp(h->types[i]->name, name) == 0) {
      return h->types[i];
    }
  }
  if (h->ntypes == h->captypes) {
    const size_t cap = h->captypes == 0 ? 16 : h->captypes * 2;
    struct HelpType ** at =
        (struct HelpType **)gcu_allocator_realloc(h->alloc, h->types, cap * sizeof *at);
    if (at == NULL) {
      h->oom = 1;
      return NULL;
    }
    h->types = at;
    h->captypes = cap;
  }
  t = (struct HelpType *)gcu_allocator_calloc(h->alloc, 1, sizeof *t);
  if (t == NULL) {
    h->oom = 1;
    return NULL;
  }
  t->name = copy(h, name, strlen(name), "");
  if (t->name == NULL) {
    gcu_allocator_free(h->alloc, t);
    return NULL;
  }
  h->types[h->ntypes++] = t;
  if (closed_type(name) ||
      gdefcore_type_tree_field_count(h->catalog, name, strlen(name), &count) != GDEFCORE_OK ||
      count == 0) {
    return t;
  }
  t->fields = (struct HelpField *)gcu_allocator_calloc(h->alloc, count, sizeof *t->fields);
  if (t->fields == NULL) {
    h->oom = 1;
    return NULL;
  }
  for (i = 0; i < count; i++) {
    GDEFCORE_FieldInfo info;
    struct HelpField * f = &t->fields[t->count];
    size_t k;
    memset(&info, 0, sizeof info);
    info.size = sizeof info;
    if (gdefcore_type_tree_field(h->catalog, name, strlen(name), i, &info) != GDEFCORE_OK) {
      continue;
    }
    f->path = copy(h, info.path, info.path_len, "");
    if (f->path == NULL) {
      return NULL;
    }
    t->count++;
    f->type = info.type;
    f->scale = info.scale;
    f->many = info.many != 0 || info.per_language != 0;
    f->personal = info.personal != 0;
    f->hidden = closed_field(name, f->path) || governed(h, name, f->path);
    for (k = 0; k < info.target_count; k++) {
      char * target = NULL;
      size_t target_len = 0;
      if (gdefcore_type_tree_field_target(h->catalog, name, strlen(name), i, k, &target,
              &target_len) == GDEFCORE_OK) {
        put(h, &f->targets, target, target_len, "");
        gdefcore_text_free(h->catalog, target);
      }
    }
  }
  for (i = 0; i < t->count; i++) {
    t->fields[i].lists = lists_of(t, &t->fields[i]);
  }
  return t;
}

/* Whether a step may follow @p f: a reference to types a view reaches. */
static int followed(const struct HelpField * f) {
  size_t i;
  if (f->hidden || f->type != GDEFSTOR_FIELD_REFERENCE || f->personal || f->targets.n == 0) {
    return 0;
  }
  for (i = 0; i < f->targets.n; i++) {
    if (closed_type(f->targets.at[i])) {
      return 0;
    }
  }
  return 1;
}

/* ---- gathering ------------------------------------------------------------ */

/* The parts of @p path between the dots. */
static size_t dotted_parts(const char * path) {
  size_t n = 1;
  for (; *path != '\0'; path++) {
    n += *path == '.';
  }
  return n;
}

/* Gather what can be written for field @p f of @p t after the @p prefix (""
 * or a path and a dot), which is @p steps steps and goes through @p lists
 * lists. @p said is the set it is also said in, or S_COUNT. */
static void gather(struct Help * h, const struct HelpType * t, const struct HelpField * f,
    const char * prefix, size_t steps, int lists, enum Set said) {
  const size_t at = strlen(prefix);
  const size_t len = strlen(f->path);
  const int through = lists + f->lists;
  char * path;
  size_t i;
  if (f->hidden || f->type == GDEFSTOR_FIELD_GROUP ||
      steps + dotted_parts(f->path) > GDEFCORE_VIEWDEF_MAX_STEPS ||
      at + len > GDEFCORE_VIEWDEF_MAX_PATH || through > GDEFCORE_VIEWDEF_MAX_LIST_DEPTH) {
    return;
  }
  path = copy(h, prefix, at, f->path);
  if (path == NULL) {
    return;
  }
  add(h, S_PATH, path);
  if (said != S_COUNT) {
    add(h, said, path);
  }
  /* The lists on the way, the field itself included. */
  for (i = 0; i < t->count; i++) {
    const size_t n = strlen(t->fields[i].path);
    if (t->fields[i].many && strncmp(f->path, t->fields[i].path, n) == 0 &&
        (f->path[n] == '.' || f->path[n] == '\0')) {
      put(h, &h->sets[S_LIST], path, at + n, "");
    }
  }
  /* An item of a list of plain values. */
  if (f->many && f->type != GDEFSTOR_FIELD_REFERENCE &&
      steps + dotted_parts(f->path) < GDEFCORE_VIEWDEF_MAX_STEPS &&
      at + len + 7 <= GDEFCORE_VIEWDEF_MAX_PATH) {
    char * item = copy(h, path, at + len, ".@value");
    if (item != NULL) {
      add(h, S_PATH, item);
      if (said != S_COUNT) {
        add(h, said, item);
      }
      gcu_allocator_free(h->alloc, item);
    }
  }
  /* A rule for a record: a reference of the base, or a step (gather_step()). */
  if (followed(f) && said == S_COUNT) {
    add(h, S_RECORD, path);
  }
  if (through == 0 && !f->personal) {
    add(h, S_SORT, path);
  }
  gcu_allocator_free(h->alloc, path);
}

/* Every field the types @p types agree on, after @p prefix: a step through
 * them takes a name only when it is one kind of value in each that has it. */
static void gather_types(struct Help * h, const struct Strings * types, const char * prefix,
    size_t steps, int lists, enum Set said) {
  size_t a;
  for (a = 0; a < types->n; a++) {
    const struct HelpType * t = type_of(h, types->at[a]);
    size_t i;
    for (i = 0; t != NULL && i < t->count; i++) {
      const struct HelpField * f = &t->fields[i];
      int agreed = 1;
      size_t b;
      for (b = 0; b < types->n && agreed; b++) {
        const struct HelpType * other = type_of(h, types->at[b]);
        size_t k;
        for (k = 0; other != NULL && k < other->count; k++) {
          const struct HelpField * g = &other->fields[k];
          if (strcmp(g->path, f->path) == 0) {
            agreed = !g->hidden && g->type == f->type && g->scale == f->scale &&
                     g->many == f->many && g->personal == f->personal;
          }
        }
      }
      if (agreed) {
        gather(h, t, f, prefix, steps, lists, said);
      }
    }
  }
}

/* The record facts, the base's own fields and what one reference away of each
 * holds. */
static void gather_base(struct Help * h) {
  static const char * const kFacts[] = {"@id", "@creator", "@created", "@published"};
  const struct HelpType * t = type_of(h, h->base);
  size_t i;
  for (i = 0; i < sizeof kFacts / sizeof kFacts[0]; i++) {
    add(h, S_PATH, kFacts[i]);
    add(h, S_SORT, kFacts[i]);
  }
  for (i = 0; t != NULL && i < t->count; i++) {
    gather(h, t, &t->fields[i], "", 0, 0, S_COUNT);
  }
  for (i = 0; t != NULL && i < t->count; i++) {
    const struct HelpField * f = &t->fields[i];
    char * prefix;
    if (!followed(f)) {
      continue;
    }
    prefix = copy(h, f->path, strlen(f->path), ".");
    if (prefix != NULL) {
      gather_types(h, &f->targets, prefix, dotted_parts(f->path), f->lists, S_THROUGH);
      gcu_allocator_free(h->alloc, prefix);
    }
  }
  /* The creator's account, which is found by its principal. */
  if (!governed(h, kAccount, "principal")) {
    const struct HelpType * account = type_of(h, kAccount);
    if (account != NULL && account->count > 0) {
      add(h, S_RECORD, "@creator");
      for (i = 0; i < account->count; i++) {
        gather(h, account, &account->fields[i], "@creator.", 1, 0, S_THROUGH);
      }
    }
  }
}

/* A step that reaches records of @p types: its id and their fields. */
static void gather_step(struct Help * h, const char * step, const struct Strings * types,
    int list, enum Set said) {
  char * prefix = copy(h, step, strlen(step), ".");
  /* The step fits; the path to its id is longer and may not. */
  char * id = strlen(step) + sizeof ".@id" - 1 <= GDEFCORE_VIEWDEF_MAX_PATH
                  ? copy(h, step, strlen(step), ".@id")
                  : NULL;
  add(h, S_RECORD, step);
  if (list) {
    add(h, S_LIST, step);
  }
  if (id != NULL) {
    add(h, S_PATH, id);
    add(h, said, id);
    if (!list) {
      add(h, S_SORT, id);
    }
  }
  if (prefix != NULL) {
    gather_types(h, types, prefix, 1, list, said);
  }
  gcu_allocator_free(h->alloc, id);
  gcu_allocator_free(h->alloc, prefix);
}

/* The reverse steps into the base: every reference field of a type that names
 * it, written in full. */
static void gather_reverse(struct Help * h) {
  size_t a;
  for (a = 0; a < h->sets[S_TYPE].n; a++) {
    const char * name = h->sets[S_TYPE].at[a];
    const struct HelpType * t = type_of(h, name);
    struct Strings one = {NULL, 0, 0};
    size_t i;
    put(h, &one, name, strlen(name), "");
    for (i = 0; t != NULL && !h->oom && i < t->count; i++) {
      const struct HelpField * f = &t->fields[i];
      char step[GDEFCORE_VIEWDEF_MAX_PATH + 1];
      int n;
      if (f->hidden || f->type != GDEFSTOR_FIELD_REFERENCE || f->personal ||
          !has(&f->targets, h->base)) {
        continue;
      }
      n = snprintf(step, sizeof step, "<%s:%s>", name, f->path);
      if (n > 0 && (size_t)n < sizeof step) {
        gather_step(h, step, &one, 1, S_REVERSE);
      }
    }
    strings_free(h, &one);
  }
}

/* ---- what modules declare ------------------------------------------------- */

/* Whether the core takes a view of the base of the one path @p path, with the
 * filter @p filter where given. */
static int accepted(struct Help * h, const char * path,
    const GDEFCORE_ViewDef_Filter * filter, const GDEFCORE_ViewDef_Arg * args, size_t nargs) {
  GDEFCORE_ViewDef_Field field = {sizeof field, path, strlen(path), NULL, 0, NULL, 0, 0};
  GDEFCORE_ViewDef def;
  GDEFCORE_Result rc;
  gdefcore_viewdef_init(&def);
  def.name = "help";
  def.name_len = 4;
  def.base = h->base;
  def.base_len = strlen(h->base);
  def.fields = &field;
  def.field_count = 1;
  def.filters = filter;
  def.filter_count = filter != NULL;
  def.args = args;
  def.arg_count = nargs;
  rc = gdefcore_viewdef_validate(h->catalog, &def, NULL, 0);
  h->oom |= rc == GDEFCORE_ERR_OOM;
  return rc == GDEFCORE_OK;
}

/* A hop of a named path, kept from a provider, which keeps nothing. */
struct Hop {
  int kind;
  char * field;
  char * type;
  char * relation;
  char * far_column;
};

struct Named {
  char * name;
  struct Hop * hops;
  size_t nhops;
};

struct Paths {
  struct Help * h;
  struct Named * at;
  size_t n;
  size_t cap;
};

static char * span(struct Help * h, const char * s, size_t n) {
  return copy(h, s == NULL ? "" : s, s == NULL ? 0 : n, "");
}

/* Keep @p path when it starts at the base. */
static GDEFCORE_Result keep_path(void * ctx, const GDEFCORE_Module_Path * path) {
  struct Paths * p = (struct Paths *)ctx;
  struct Help * h = p->h;
  struct Named * named;
  size_t i;
  if (path->type_len != strlen(h->base) || memcmp(path->type, h->base, path->type_len) != 0) {
    return GDEFCORE_OK;
  }
  if (p->n == p->cap) {
    const size_t cap = p->cap == 0 ? 8 : p->cap * 2;
    struct Named * at = (struct Named *)gcu_allocator_realloc(h->alloc, p->at, cap * sizeof *at);
    if (at == NULL) {
      h->oom = 1;
      return GDEFCORE_ERR_OOM;
    }
    p->at = at;
    p->cap = cap;
  }
  named = &p->at[p->n];
  memset(named, 0, sizeof *named);
  named->hops = (struct Hop *)gcu_allocator_calloc(h->alloc, path->nhops + 1, sizeof *named->hops);
  if (named->hops == NULL) {
    h->oom = 1;
    return GDEFCORE_ERR_OOM;
  }
  p->n++;
  named->name = span(h, path->name, path->name_len);
  named->nhops = path->nhops;
  for (i = 0; i < path->nhops; i++) {
    const GDEFCORE_Module_Hop * in = &path->hops[i];
    struct Hop * out = &named->hops[i];
    out->kind = in->kind;
    out->field = span(h, in->field, in->field_len);
    out->type = span(h, in->type, in->type_len);
    out->relation = span(h, in->relation, in->relation_len);
    out->far_column = span(h, in->far, in->far_len);
  }
  return h->oom ? GDEFCORE_ERR_OOM : GDEFCORE_OK;
}

/* The types a path reaches, and whether it goes through a list. */
static void walk_hops(struct Help * h, const struct Named * p,
    const GDEFCORE_Module_Declared_Relation ** relations, size_t nrelations,
    struct Strings * types, int * list) {
  size_t i;
  put(h, types, h->base, strlen(h->base), "");
  for (i = 0; i < p->nhops && !h->oom; i++) {
    const struct Hop * hop = &p->hops[i];
    struct Strings next = {NULL, 0, 0};
    size_t a;
    size_t k;
    if (hop->kind == GDEFCORE_HOP_REVERSE) {
      put(h, &next, hop->type, strlen(hop->type), "");
      *list = 1;
    } else if (hop->kind == GDEFCORE_HOP_FIELD) {
      for (a = 0; a < types->n; a++) {
        const struct HelpType * t = type_of(h, types->at[a]);
        for (k = 0; t != NULL && k < t->count; k++) {
          const struct HelpField * f = &t->fields[k];
          size_t at;
          if (strcmp(f->path, hop->field) != 0) {
            continue;
          }
          *list |= f->lists > 0;
          for (at = 0; at < f->targets.n; at++) {
            put(h, &next, f->targets.at[at], strlen(f->targets.at[at]), "");
          }
        }
      }
    } else {
      *list = 1;
      for (a = 0; a < nrelations; a++) {
        if (relations[a]->name_len != strlen(hop->relation) ||
            memcmp(relations[a]->name, hop->relation, relations[a]->name_len) != 0) {
          continue;
        }
        for (k = 0; k < relations[a]->ncolumns; k++) {
          const GDEFCORE_Module_Relation_Column * column = &relations[a]->columns[k];
          size_t at;
          if (column->name_len != strlen(hop->far_column) ||
              memcmp(column->name, hop->far_column, column->name_len) != 0) {
            continue;
          }
          for (at = 0; at < column->target_count; at++) {
            put(h, &next, column->targets[at], column->target_lens[at], "");
          }
        }
      }
    }
    strings_free(h, types);
    *types = next;
  }
}

static void gather_named(struct Help * h, const struct Modules * ref) {
  struct Paths paths = {h, NULL, 0, 0};
  const GDEFCORE_Module_Path ** declared = NULL;
  const GDEFCORE_Module_Declared_Relation ** relations = NULL;
  size_t ndeclared = 0;
  size_t nrelations = 0;
  size_t i;
  size_t k;
  if (gdefcore_module_paths(ref->host, ref->tenant, ref->tenant_len, NULL, &declared,
          &ndeclared) == GDEFCORE_OK) {
    for (i = 0; i < ndeclared && keep_path(&paths, declared[i]) == GDEFCORE_OK; i++) {
    }
    gdefcore_module_declared_free(ref->host, declared);
  }
  /* A provider that fails leaves its paths unsaid; they can still be typed. */
  (void)gdefcore_module_paths_each(h->catalog, NULL, keep_path, &paths);
  if (gdefcore_module_relations(ref->host, ref->tenant, ref->tenant_len, NULL, &relations,
          &nrelations) != GDEFCORE_OK) {
    relations = NULL;
    nrelations = 0;
  }
  for (i = 0; i < paths.n && !h->oom; i++) {
    const struct Named * p = &paths.at[i];
    char step[GDEFCORE_VIEWDEF_MAX_PATH + 1];
    char id[GDEFCORE_VIEWDEF_MAX_PATH + 8];
    struct Strings types = {NULL, 0, 0};
    int list = 0;
    const int n = snprintf(step, sizeof step, "{%s}", p->name);
    snprintf(id, sizeof id, "%s.@id", step);
    if (n > 0 && (size_t)n < sizeof step && accepted(h, id, NULL, NULL, 0)) {
      walk_hops(h, p, relations, nrelations, &types, &list);
      gather_step(h, step, &types, list, S_NAMED);
    }
    strings_free(h, &types);
  }
  if (relations != NULL) {
    gdefcore_module_declared_free(ref->host, relations);
  }
  for (i = 0; i < paths.n; i++) {
    for (k = 0; k < paths.at[i].nhops; k++) {
      gcu_allocator_free(h->alloc, paths.at[i].hops[k].field);
      gcu_allocator_free(h->alloc, paths.at[i].hops[k].type);
      gcu_allocator_free(h->alloc, paths.at[i].hops[k].relation);
      gcu_allocator_free(h->alloc, paths.at[i].hops[k].far_column);
    }
    gcu_allocator_free(h->alloc, paths.at[i].hops);
    gcu_allocator_free(h->alloc, paths.at[i].name);
  }
  gcu_allocator_free(h->alloc, paths.at);
}

static const char * kind_name(int type) {
  static const char * const kNames[] = {"", "text", "integer", "decimal", "float", "boolean",
      "date", "date and time", "reference"};
  return type > 0 && type <= GDEFSTOR_FIELD_REFERENCE ? kNames[type] : "";
}

/* The named filters of the base, each tried with an argument for every
 * parameter it declares. */
static void gather_filters(struct Help * h, const struct Modules * ref) {
  const GDEFCORE_Module_Filter ** items = NULL;
  size_t count = 0;
  size_t i;
  if (gdefcore_module_filters(ref->host, ref->tenant, ref->tenant_len, NULL, &items, &count) !=
      GDEFCORE_OK) {
    return;
  }
  for (i = 0; i < count && !h->oom; i++) {
    const GDEFCORE_Module_Filter * in = items[i];
    GDEFCORE_ViewDef_Binding bindings[GDEFCORE_VIEWDEF_MAX_ARGS];
    GDEFCORE_ViewDef_Arg args[GDEFCORE_VIEWDEF_MAX_ARGS];
    char names[GDEFCORE_VIEWDEF_MAX_ARGS][8];
    GDEFCORE_ViewDef_Filter filter;
    char said[512];
    char * name;
    size_t used = 0;
    size_t p;
    if (in->type_len != strlen(h->base) || memcmp(in->type, h->base, in->type_len) != 0 ||
        in->nparams > GDEFCORE_VIEWDEF_MAX_ARGS) {
      continue;
    }
    name = span(h, in->name, in->name_len);
    if (name == NULL) {
      break;
    }
    memset(bindings, 0, sizeof bindings);
    memset(args, 0, sizeof args);
    memset(&filter, 0, sizeof filter);
    used = (size_t)snprintf(said, sizeof said, "%s", name);
    for (p = 0; p < in->nparams; p++) {
      snprintf(names[p], sizeof names[p], "a%zu", p);
      args[p].size = sizeof args[p];
      args[p].name = names[p];
      args[p].name_len = strlen(names[p]);
      args[p].source = GDEFCORE_VIEW_SOURCE_EXPOSED;
      bindings[p].size = sizeof bindings[p];
      bindings[p].param = in->params[p].name;
      bindings[p].param_len = in->params[p].name_len;
      bindings[p].arg = names[p];
      bindings[p].arg_len = strlen(names[p]);
      if (used < sizeof said) {
        used += (size_t)snprintf(said + used, sizeof said - used, "%s%.*s: %s",
            p == 0 ? " (" : ", ", (int)in->params[p].name_len, in->params[p].name,
            kind_name(in->params[p].type));
      }
    }
    if (in->nparams > 0 && used < sizeof said) {
      snprintf(said + used, sizeof said - used, ")");
    }
    filter.size = sizeof filter;
    filter.name = name;
    filter.name_len = strlen(name);
    filter.bindings = bindings;
    filter.binding_count = in->nparams;
    if (accepted(h, "@id", &filter, args, in->nparams)) {
      add(h, S_FILTER, name);
      add(h, S_SIGNED, said);
    }
    gcu_allocator_free(h->alloc, name);
  }
  gdefcore_module_declared_free(ref->host, items);
}

/* ---- types and templates -------------------------------------------------- */

static void gather_type_names(struct Help * h) {
  static const int kKinds[] = {GDEFCORE_TYPE_CONTENT, GDEFCORE_TYPE_CONFIG};
  size_t k;
  for (k = 0; k < 2; k++) {
    char ** names = NULL;
    size_t * lens = NULL;
    size_t count = 0;
    size_t i;
    if (gdefcore_type_names(h->catalog, kKinds[k], &names, &lens, &count) != GDEFCORE_OK) {
      continue;
    }
    for (i = 0; i < count; i++) {
      char * name = span(h, names[i], lens[i]);
      if (name != NULL && !closed_type(name)) {
        add(h, S_TYPE, name);
      }
      gcu_allocator_free(h->alloc, name);
    }
    gdefcore_values_free(h->catalog, names, lens, count);
  }
}

/* The published templates a view can be drawn with, and those a column's value
 * can be written with. */
static void gather_templates(struct Help * h) {
  char ** ids = NULL;
  size_t count = 0;
  size_t i;
  if (gdefcore_entity_ids(h->catalog, "core.template", 13, &ids, &count) != GDEFCORE_OK) {
    return;
  }
  for (i = 0; i < count && !h->oom; i++) {
    char ** texts = NULL;
    size_t * lens = NULL;
    size_t n = 0;
    enum Set set = S_COUNT;
    if (gdefcore_entity_values(h->catalog, NULL, GDEFCORE_VIEW_PUBLISHED, ids[i], strlen(ids[i]),
            "en", 2, "kind", 4, &texts, &lens, &n) != GDEFCORE_OK) {
      continue;
    }
    if (n > 0 && lens[0] == 15 && memcmp(texts[0], "core.viewresult", 15) == 0) {
      set = S_TEMPLATE;
    } else if (n > 0 && lens[0] == 14 && memcmp(texts[0], "core.viewvalue", 14) == 0) {
      set = S_VALUE;
    }
    gdefcore_values_free(h->catalog, texts, lens, n);
    if (set == S_COUNT ||
        gdefcore_entity_values(h->catalog, NULL, GDEFCORE_VIEW_PUBLISHED, ids[i], strlen(ids[i]),
            "en", 2, "name", 4, &texts, &lens, &n) != GDEFCORE_OK) {
      continue;
    }
    if (n > 0) {
      put(h, &h->sets[set], texts[0], lens[0], "");
    }
    gdefcore_values_free(h->catalog, texts, lens, n);
  }
  gdefcore_ids_free(h->catalog, ids, count);
}

/* ---- drawing -------------------------------------------------------------- */

static int esc(struct Page * page, const char * s) {
  return page_esc(page, s, strlen(s));
}

static int datalist(struct Page * page, const char * id, const struct Strings * s) {
  size_t i;
  if (page_str(page, "<datalist id=\"") != 0 || page_str(page, id) != 0 ||
      page_str(page, "\">") != 0) {
    return -1;
  }
  for (i = 0; i < s->n; i++) {
    if (page_str(page, "<option value=\"") != 0 || esc(page, s->at[i]) != 0 ||
        page_str(page, "\"></option>") != 0) {
      return -1;
    }
  }
  return page_str(page, "</datalist>");
}

static int said_list(struct Page * page, const char * heading, const struct Strings * s) {
  size_t i;
  if (s->n == 0) {
    return 0;
  }
  if (page_str(page, "<h3>") != 0 || page_str(page, heading) != 0 ||
      page_str(page, "</h3><ul>") != 0) {
    return -1;
  }
  for (i = 0; i < s->n; i++) {
    if (page_str(page, "<li><code>") != 0 || esc(page, s->at[i]) != 0 ||
        page_str(page, "</code></li>") != 0) {
      return -1;
    }
  }
  return page_str(page, "</ul>");
}

/* Each of the base's fields and the operators its kind takes, from the core's
 * own table. */
static int field_table(struct Help * h, struct Page * page) {
  const struct HelpType * t = type_of(h, h->base);
  size_t i;
  if (t == NULL || page_str(page, "<h2>Fields of ") != 0 || esc(page, h->base) != 0 ||
      page_str(page, "</h2><table><thead><tr><th>Field</th><th>Operators</th>"
                     "</tr></thead><tbody>") != 0) {
    return -1;
  }
  for (i = 0; i < t->count; i++) {
    const struct HelpField * f = &t->fields[i];
    size_t n = 0;
    size_t k;
    const char * const * ops;
    if (f->hidden || f->type == GDEFSTOR_FIELD_GROUP) {
      continue;
    }
    if (page_str(page, "<tr><td>") != 0 || esc(page, f->path) != 0 ||
        page_str(page, "</td><td>") != 0) {
      return -1;
    }
    ops = gdefcore_view_operators(f->type, &n);
    for (k = 0; k < n; k++) {
      /* A personal value is compared for equality only. */
      if (f->personal && strcmp(ops[k], "=") != 0 && strcmp(ops[k], "!=") != 0 &&
          strcmp(ops[k], "in") != 0) {
        continue;
      }
      if ((k > 0 && page_str(page, " ") != 0) || esc(page, ops[k]) != 0) {
        return -1;
      }
    }
    if (page_str(page, "</td></tr>") != 0) {
      return -1;
    }
  }
  return page_str(page, "</tbody></table>");
}

static int draw(struct Help * h, struct Page * page, int known) {
  static const struct {
    const char * id;
    enum Set set;
  } kLists[] = {{"view-paths", S_PATH}, {"view-sorts", S_SORT}, {"view-lists", S_LIST},
      {"view-records", S_RECORD}, {"view-filters", S_FILTER}, {"view-types", S_TYPE},
      {"view-templates", S_TEMPLATE}, {"view-value-templates", S_VALUE}};
  size_t i;
  for (i = 0; i < sizeof kLists / sizeof kLists[0]; i++) {
    if (datalist(page, kLists[i].id, &h->sets[kLists[i].set]) != 0) {
      return -1;
    }
  }
  if (!known) {
    return 0;
  }
  return field_table(h, page) != 0 ||
                 page_str(page, "<h2>What else can be written</h2><p>Record facts: "
                                "<code>@id</code>, <code>@creator</code>, <code>@created</code>, "
                                "<code>@published</code>. <code>@value</code> is an item of a list "
                                "of plain values, in that list's order and condition.</p>") != 0 ||
                 said_list(page, "Through a reference", &h->sets[S_THROUGH]) != 0 ||
                 said_list(page, "Records that refer to these", &h->sets[S_REVERSE]) != 0 ||
                 said_list(page, "Named paths", &h->sets[S_NAMED]) != 0 ||
                 said_list(page, "Lists", &h->sets[S_LIST]) != 0 ||
                 said_list(page, "Named filters", &h->sets[S_SIGNED]) != 0
             ? -1
             : 0;
}

int gdefweb_viewhelp_draw(struct Page * page, GDEFCORE_Catalog * catalog,
    const GDEFWEB_Allocator * alloc, const char * base) {
  struct Help h;
  struct Modules ref;
  size_t i;
  int known;
  int rc = -1;
  memset(&h, 0, sizeof h);
  h.alloc = alloc;
  h.catalog = catalog;
  h.base = base;
  ref.host = gdefcore_catalog_host(catalog);
  ref.tenant = NULL;
  ref.tenant_len = 0;
  gather_type_names(&h);
  gather_templates(&h);
  /* Only a type the names hold: none that is closed or not there. */
  known = has(&h.sets[S_TYPE], base);
  if (known) {
    gather_base(&h);
    gather_reverse(&h);
    if (ref.host != NULL) {
      ref.tenant = gdefcore_catalog_tenant(catalog, &ref.tenant_len);
      gather_named(&h, &ref);
      gather_filters(&h, &ref);
    }
  }
  if (!h.oom) {
    rc = draw(&h, page, known);
  }
  for (i = 0; i < S_COUNT; i++) {
    strings_free(&h, &h.sets[i]);
  }
  for (i = 0; i < h.ntypes; i++) {
    type_free(&h, h.types[i]);
  }
  gcu_allocator_free(alloc, h.types);
  return rc;
}

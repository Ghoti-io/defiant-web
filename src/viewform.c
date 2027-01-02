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
 * The form of a view (viewform.h). Each group of rows is an array as long as
 * the core's cap for it. A posted row goes to the slot its index names, so a
 * missing index hides nothing after it; the slots are then closed up.
 */

#include "viewform.h"

#include <ghoti.io/defiant-core/module.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VIEWFORM_LIMIT_DEFAULT "25"

static const char kPublished[] = "(= state \"published\")";
static const char * const kSourceName[] = {"", "url", "exposed", "principal", "fixed"};
static const char * const kFormatName[] = {"page", "csv", "json"};

static const char kNoPlace[] = "the form holds a field it does not have";
static const char kPastCap[] = "the form holds more rows than a view takes";
static const char kTwice[] = "the form holds a field twice";

/* A text as typed: NULL where there is none (or, while a body is read, where
 * the pair has not been seen). */
struct Column {
  char * path;
  char * label;
  char * value_template; /* a file view's; none is the value as it is */
  int each;              /* the template runs for each item of a list */
};

/* One parameter of a named filter, bound to an argument or a constant. */
struct Binding {
  char * param;
  char * arg;
  char * constant;
};

struct Filter {
  char * condition;
  char * name; /* of a module's filter, where there is no condition */
  struct Binding bind[GDEFCORE_VIEWDEF_MAX_ARGS];
  size_t nbind;
  int optional;
};

struct Key {
  char * path;
  int descending;
};

struct Sort {
  char * name;
  char * label;
  struct Key key[GDEFCORE_VIEWDEF_MAX_SORT_KEYS];
  size_t nkey;
};

struct List {
  char * path;
  char * cap; /* as typed; none is the site's default */
  char * trim;
  struct Key key[GDEFCORE_VIEWDEF_MAX_SORT_KEYS];
  size_t nkey;
  int optional;
};

struct Arg {
  char * name;
  int source; /* 0 for one the core does not have */
  char * value;
};

/* A path rule: how one path of the view is checked. */
struct Rule {
  char * path;
  int unchecked;
  int unpublished;
};

struct Action {
  char * name;
};

enum Group { G_COL, G_LIST, G_FILTER, G_SORT, G_ARG, G_RULE, G_ACTION, G_COUNT };

static const char * const kGroupName[G_COUNT] = {"col", "list", "filter", "sort", "arg", "rule",
    "action"};
static const size_t kGroupCap[G_COUNT] = {GDEFCORE_VIEWDEF_MAX_FIELDS, GDEFCORE_VIEWDEF_MAX_LISTS,
    GDEFCORE_VIEWDEF_MAX_FILTERS, GDEFCORE_VIEWDEF_MAX_SORTS, GDEFCORE_VIEWDEF_MAX_ARGS,
    GDEFCORE_VIEWDEF_MAX_RULES, GDEFCORE_VIEWDEF_MAX_ACTIONS};

struct ViewForm {
  const GDEFWEB_Allocator * alloc;
  int no_buttons; /* drawn outside any form, with nothing to press */
  char * name;
  char * type;
  char * format_text; /* as posted */
  char * tmpl;
  char * limit;
  int format; /* -1 for one the core does not have */
  int unchecked; /* access checks off for the whole view */
  char * permission;
  /* What a save that turns checks off was shown, and the name typed back.
   * Neither is part of the definition. */
  char * confirm_lines;
  char * confirm_name;
  char * old_name; /* the view's present name, typed to rename it */
  struct Column col[GDEFCORE_VIEWDEF_MAX_FIELDS];
  struct List list[GDEFCORE_VIEWDEF_MAX_LISTS];
  struct Filter filter[GDEFCORE_VIEWDEF_MAX_FILTERS];
  struct Sort sort[GDEFCORE_VIEWDEF_MAX_SORTS];
  struct Arg arg[GDEFCORE_VIEWDEF_MAX_ARGS];
  struct Rule rule[GDEFCORE_VIEWDEF_MAX_RULES];
  struct Action act[GDEFCORE_VIEWDEF_MAX_ACTIONS];
  size_t count[G_COUNT];
  size_t spare[G_COUNT]; /* empty rows to draw below them */
  int unfit;

  /* What gdefweb_viewform_def() builds. */
  GDEFCORE_ViewDef def;
  GDEFCORE_ViewDef_Field fields[GDEFCORE_VIEWDEF_MAX_FIELDS];
  GDEFCORE_ViewDef_List lists[GDEFCORE_VIEWDEF_MAX_LISTS];
  GDEFCORE_ViewDef_SortKey list_keys[GDEFCORE_VIEWDEF_MAX_LISTS][GDEFCORE_VIEWDEF_MAX_SORT_KEYS];
  GDEFCORE_ViewDef_Filter filters[GDEFCORE_VIEWDEF_MAX_FILTERS];
  GDEFCORE_ViewDef_Binding bindings[GDEFCORE_VIEWDEF_MAX_FILTERS][GDEFCORE_VIEWDEF_MAX_ARGS];
  GDEFCORE_ViewDef_Sort sorts[GDEFCORE_VIEWDEF_MAX_SORTS];
  GDEFCORE_ViewDef_SortKey keys[GDEFCORE_VIEWDEF_MAX_SORTS][GDEFCORE_VIEWDEF_MAX_SORT_KEYS];
  GDEFCORE_ViewDef_Arg args[GDEFCORE_VIEWDEF_MAX_ARGS];
  GDEFCORE_ViewDef_PathRule rules[GDEFCORE_VIEWDEF_MAX_RULES];
  GDEFCORE_ViewDef_Action actions[GDEFCORE_VIEWDEF_MAX_ACTIONS];
};

/* ---- texts ---------------------------------------------------------------- */

static const char * str(const char * s) {
  return s == NULL ? "" : s;
}

static int empty(const char * s) {
  return s == NULL || s[0] == '\0';
}

static void drop(struct ViewForm * f, char * s) {
  gcu_allocator_free(f->alloc, s);
}

static char * copy(struct ViewForm * f, const char * s, size_t n) {
  char * out = (char *)gcu_allocator_malloc(f->alloc, n + 1);
  if (out != NULL) {
    if (n > 0) {
      memcpy(out, s, n);
    }
    out[n] = '\0';
  }
  return out;
}

static void col_clear(struct ViewForm * f, struct Column * c) {
  drop(f, c->path);
  drop(f, c->label);
  drop(f, c->value_template);
  memset(c, 0, sizeof *c);
}

static void bind_clear(struct ViewForm * f, struct Binding * b) {
  drop(f, b->param);
  drop(f, b->arg);
  drop(f, b->constant);
  memset(b, 0, sizeof *b);
}

static void filter_clear(struct ViewForm * f, struct Filter * r) {
  size_t i;
  for (i = 0; i < GDEFCORE_VIEWDEF_MAX_ARGS; i++) {
    bind_clear(f, &r->bind[i]);
  }
  drop(f, r->condition);
  drop(f, r->name);
  memset(r, 0, sizeof *r);
}

static void list_clear(struct ViewForm * f, struct List * l) {
  size_t i;
  drop(f, l->path);
  drop(f, l->cap);
  drop(f, l->trim);
  for (i = 0; i < GDEFCORE_VIEWDEF_MAX_SORT_KEYS; i++) {
    drop(f, l->key[i].path);
  }
  memset(l, 0, sizeof *l);
}

static void sort_clear(struct ViewForm * f, struct Sort * s) {
  size_t i;
  drop(f, s->name);
  drop(f, s->label);
  for (i = 0; i < GDEFCORE_VIEWDEF_MAX_SORT_KEYS; i++) {
    drop(f, s->key[i].path);
  }
  memset(s, 0, sizeof *s);
}

static void arg_clear(struct ViewForm * f, struct Arg * a) {
  drop(f, a->name);
  drop(f, a->value);
  memset(a, 0, sizeof *a);
}

static void rule_clear(struct ViewForm * f, struct Rule * r) {
  drop(f, r->path);
  memset(r, 0, sizeof *r);
}

static void action_clear(struct ViewForm * f, struct Action * a) {
  drop(f, a->name);
  memset(a, 0, sizeof *a);
}

struct ViewForm * gdefweb_viewform_create(const GDEFWEB_Allocator * alloc) {
  struct ViewForm * f = (struct ViewForm *)gcu_allocator_malloc(alloc, sizeof *f);
  size_t g;
  if (f == NULL) {
    return NULL;
  }
  memset(f, 0, sizeof *f);
  f->alloc = alloc;
  for (g = 0; g < G_COUNT; g++) {
    f->spare[g] = 1;
  }
  return f;
}

void gdefweb_viewform_destroy(struct ViewForm * f) {
  size_t i;
  if (f == NULL) {
    return;
  }
  drop(f, f->name);
  drop(f, f->type);
  drop(f, f->format_text);
  drop(f, f->tmpl);
  drop(f, f->limit);
  drop(f, f->permission);
  drop(f, f->confirm_lines);
  drop(f, f->confirm_name);
  drop(f, f->old_name);
  for (i = 0; i < GDEFCORE_VIEWDEF_MAX_RULES; i++) {
    rule_clear(f, &f->rule[i]);
  }
  for (i = 0; i < GDEFCORE_VIEWDEF_MAX_ACTIONS; i++) {
    action_clear(f, &f->act[i]);
  }
  for (i = 0; i < GDEFCORE_VIEWDEF_MAX_FIELDS; i++) {
    col_clear(f, &f->col[i]);
  }
  for (i = 0; i < GDEFCORE_VIEWDEF_MAX_LISTS; i++) {
    list_clear(f, &f->list[i]);
  }
  for (i = 0; i < GDEFCORE_VIEWDEF_MAX_FILTERS; i++) {
    filter_clear(f, &f->filter[i]);
  }
  for (i = 0; i < GDEFCORE_VIEWDEF_MAX_SORTS; i++) {
    sort_clear(f, &f->sort[i]);
  }
  for (i = 0; i < GDEFCORE_VIEWDEF_MAX_ARGS; i++) {
    arg_clear(f, &f->arg[i]);
  }
  gcu_allocator_free(f->alloc, f);
}

int gdefweb_viewform_new_view(struct ViewForm * f) {
  f->format = GDEFCORE_VIEWDEF_PAGE;
  f->limit = copy(f, VIEWFORM_LIMIT_DEFAULT, strlen(VIEWFORM_LIMIT_DEFAULT));
  f->filter[0].condition = copy(f, kPublished, sizeof kPublished - 1);
  f->count[G_FILTER] = 1;
  return f->limit != NULL && f->filter[0].condition != NULL ? 0 : -1;
}

/* ---- from a stored definition --------------------------------------------- */

/* The stored text @p s in @p out. A one-line input cannot send back a line
 * break, and a text area sends a carriage return as part of one: either, like a
 * zero byte, marks the form. */
static int take(struct ViewForm * f, char ** out, const char * s, size_t n, int one_line) {
  size_t i;
  for (i = 0; i < n; i++) {
    if (s[i] == '\0' || s[i] == '\r' || (one_line && s[i] == '\n')) {
      f->unfit = 1;
    }
  }
  if (n == 0) {
    return 0;
  }
  *out = copy(f, s, n);
  return *out == NULL ? -1 : 0;
}

int gdefweb_viewform_from_def(struct ViewForm * f, const GDEFCORE_ViewDef * def) {
  size_t i;
  size_t k;
  char limit[24];
  int failed = 0;
  failed |= take(f, &f->name, def->name, def->name_len, 1);
  failed |= take(f, &f->type, def->base, def->base_len, 1);
  failed |= take(f, &f->tmpl, def->template_name, def->template_name_len, 1);
  f->format = def->format;
  snprintf(limit, sizeof limit, "%llu", (unsigned long long)def->page_size);
  failed |= take(f, &f->limit, limit, strlen(limit), 1);
  for (i = 0; i < def->field_count && i < GDEFCORE_VIEWDEF_MAX_FIELDS; i++) {
    const GDEFCORE_ViewDef_Field * in = &def->fields[i];
    struct Column * c = &f->col[f->count[G_COL]++];
    failed |= take(f, &c->path, in->path, in->path_len, 1);
    failed |= take(f, &c->label, in->label, in->label_len, 1);
    failed |= take(f, &c->value_template, in->value_template, in->value_template_len, 1);
    c->each = in->value_each != 0;
  }
  for (i = 0; i < def->list_count && i < GDEFCORE_VIEWDEF_MAX_LISTS; i++) {
    const GDEFCORE_ViewDef_List * in = &def->lists[i];
    struct List * l = &f->list[f->count[G_LIST]++];
    failed |= take(f, &l->path, in->path, in->path_len, 1);
    if (in->cap != 0) {
      snprintf(limit, sizeof limit, "%llu", (unsigned long long)in->cap);
      failed |= take(f, &l->cap, limit, strlen(limit), 1);
    }
    for (k = 0; k < in->sort_count && k < GDEFCORE_VIEWDEF_MAX_SORT_KEYS; k++) {
      struct Key * key = &l->key[l->nkey++];
      failed |= take(f, &key->path, in->sorts[k].path, in->sorts[k].path_len, 1);
      key->descending = in->sorts[k].descending != 0;
    }
    failed |= take(f, &l->trim, in->trim, in->trim_len, 0);
    l->optional = in->optional != 0;
  }
  for (i = 0; i < def->filter_count && i < GDEFCORE_VIEWDEF_MAX_FILTERS; i++) {
    const GDEFCORE_ViewDef_Filter * in = &def->filters[i];
    struct Filter * r = &f->filter[f->count[G_FILTER]++];
    failed |= take(f, &r->condition, in->condition, in->condition_len, 0);
    failed |= take(f, &r->name, in->name, in->name_len, 1);
    for (k = 0; k < in->binding_count && k < GDEFCORE_VIEWDEF_MAX_ARGS; k++) {
      const GDEFCORE_ViewDef_Binding * from = &in->bindings[k];
      struct Binding * bind = &r->bind[r->nbind++];
      failed |= take(f, &bind->param, from->param, from->param_len, 1);
      failed |= take(f, &bind->arg, from->arg, from->arg_len, 1);
      failed |= take(f, &bind->constant, from->constant, from->constant_len, 0);
    }
    r->optional = in->optional != 0;
  }
  for (i = 0; i < def->sort_count && i < GDEFCORE_VIEWDEF_MAX_SORTS; i++) {
    const GDEFCORE_ViewDef_Sort * in = &def->sorts[i];
    struct Sort * s = &f->sort[f->count[G_SORT]++];
    failed |= take(f, &s->name, in->name, in->name_len, 1);
    failed |= take(f, &s->label, in->label, in->label_len, 1);
    for (k = 0; k < in->key_count && k < GDEFCORE_VIEWDEF_MAX_SORT_KEYS; k++) {
      struct Key * key = &s->key[s->nkey++];
      failed |= take(f, &key->path, in->keys[k].path, in->keys[k].path_len, 1);
      key->descending = in->keys[k].descending != 0;
    }
  }
  for (i = 0; i < def->arg_count && i < GDEFCORE_VIEWDEF_MAX_ARGS; i++) {
    const GDEFCORE_ViewDef_Arg * in = &def->args[i];
    struct Arg * a = &f->arg[f->count[G_ARG]++];
    failed |= take(f, &a->name, in->name, in->name_len, 1);
    a->source = in->source;
    failed |= take(f, &a->value, in->value, in->value_len, 0);
  }
  f->unchecked = def->unchecked != 0;
  failed |= take(f, &f->permission, def->permission, def->permission_len, 1);
  for (i = 0; i < def->rule_count && i < GDEFCORE_VIEWDEF_MAX_RULES; i++) {
    const GDEFCORE_ViewDef_PathRule * in = &def->rules[i];
    struct Rule * r = &f->rule[f->count[G_RULE]++];
    failed |= take(f, &r->path, in->path, in->path_len, 1);
    r->unchecked = in->unchecked != 0;
    r->unpublished = in->unpublished != 0;
  }
  for (i = 0; i < def->action_count && i < GDEFCORE_VIEWDEF_MAX_ACTIONS; i++) {
    const GDEFCORE_ViewDef_Action * in = &def->actions[i];
    struct Action * a = &f->act[f->count[G_ACTION]++];
    failed |= take(f, &a->name, in->name, in->name_len, 1);
  }
  return failed ? -1 : 0;
}

/* Set by a test: no definition the core stores makes a form unfit, and what a
 * page does with one must still be seen to work. */
static int report_unfit;

void gdefweb_viewform_test_unfit(int on) {
  report_unfit = on;
}

int gdefweb_viewform_unfit(const struct ViewForm * f) {
  return f->unfit || report_unfit;
}

/* ---- from a posted body ----------------------------------------------------- */

/* A row's index: digits with no leading zero, so one row has one spelling. */
static int row_index(const char ** p, size_t * out) {
  const char * s = *p;
  size_t v = 0;
  size_t n = 0;
  while (s[n] >= '0' && s[n] <= '9' && n < 6) {
    v = v * 10 + (size_t)(s[n] - '0');
    n++;
  }
  if (n == 0 || (s[0] == '0' && n > 1) || (s[n] >= '0' && s[n] <= '9')) {
    return -1;
  }
  *p = s + n;
  *out = v;
  return 0;
}

struct RowAction {
  int op; /* 0 none, 'a' add, 'r' remove, 'u' up, 's' only draw again */
  int group;
  size_t at;
};

static struct RowAction row_action(const char * action) {
  static const char * const kVerb[] = {"add-", "remove-", "up-"};
  struct RowAction none = {0, 0, 0};
  struct RowAction out = {0, 0, 0};
  const char * p = action;
  int v;
  int g;
  /* Draws the form again for the type now typed; no row changes. */
  if (strcmp(action, "show-paths") == 0) {
    out.op = 's';
    out.group = G_COUNT;
    return out;
  }
  for (v = 0; v < 3 && strncmp(p, kVerb[v], strlen(kVerb[v])) != 0; v++) {
  }
  if (v == 3) {
    return none;
  }
  p += strlen(kVerb[v]);
  for (g = 0; g < G_COUNT && strncmp(p, kGroupName[g], strlen(kGroupName[g])) != 0; g++) {
  }
  if (g == G_COUNT) {
    return none;
  }
  p += strlen(kGroupName[g]);
  out.op = kVerb[v][0];
  out.group = g;
  if (out.op != 'a' && (*p++ != '-' || row_index(&p, &out.at) != 0)) {
    return none;
  }
  return *p == '\0' ? out : none;
}

int gdefweb_viewform_row_action(const char * action) {
  return row_action(action).op != 0;
}

/* How a pair's value is read. */
enum Kind {
  K_LINE,    /* a one-line input */
  K_TEXT,    /* a text area: CR LF is read as LF */
  K_CHECK,   /* a checkbox */
  K_SOURCE,  /* the source of an argument */
  K_IGNORED  /* the form's token and the button, read by the caller */
};

struct Slot {
  int kind;
  char ** text;
  int * flag; /* a checkbox's; -1 until seen */
};

/* The checkboxes and sources of a body, until the rows they belong to are
 * known to be there. */
struct Seen {
  int each[GDEFCORE_VIEWDEF_MAX_FIELDS];
  int optional[GDEFCORE_VIEWDEF_MAX_FILTERS];
  int list_optional[GDEFCORE_VIEWDEF_MAX_LISTS];
  int list_desc[GDEFCORE_VIEWDEF_MAX_LISTS][GDEFCORE_VIEWDEF_MAX_SORT_KEYS];
  int sort_desc[GDEFCORE_VIEWDEF_MAX_SORTS][GDEFCORE_VIEWDEF_MAX_SORT_KEYS];
  int sources[GDEFCORE_VIEWDEF_MAX_ARGS];
  int unchecked;
  int rule_unchecked[GDEFCORE_VIEWDEF_MAX_RULES];
  int rule_unpublished[GDEFCORE_VIEWDEF_MAX_RULES];
};

/* What follows a row's `<group><i>_`, when it is `<part><k>_<rest>` with @p k
 * below @p cap: NULL, or why there is no place. */
static const char * nested(const char ** p, const char * part, size_t cap, size_t * k) {
  if (strncmp(*p, part, strlen(part)) != 0) {
    return kNoPlace;
  }
  *p += strlen(part);
  if (row_index(p, k) != 0 || *(*p)++ != '_') {
    return kNoPlace;
  }
  return *k >= cap ? kPastCap : NULL;
}

static void checked(struct Slot * slot, int * flag) {
  slot->kind = K_CHECK;
  slot->flag = flag;
}

/* The slot of `key<k>_path` or `key<k>_desc`. */
static const char * place_key(const char * p, struct Key * keys, int * desc, struct Slot * slot) {
  size_t k = 0;
  const char * why = nested(&p, "key", GDEFCORE_VIEWDEF_MAX_SORT_KEYS, &k);
  if (why != NULL) {
    return why;
  }
  if (strcmp(p, "path") == 0) {
    slot->text = &keys[k].path;
  } else if (strcmp(p, "desc") == 0) {
    checked(slot, &desc[k]);
  } else {
    return kNoPlace;
  }
  return NULL;
}

/* The slot of a filter row's input. */
static const char * place_filter(struct ViewForm * f, size_t i, const char * p,
    struct Seen * seen, struct Slot * slot) {
  struct Filter * r = &f->filter[i];
  size_t k = 0;
  const char * why;
  if (strcmp(p, "condition") == 0) {
    slot->kind = K_TEXT;
    slot->text = &r->condition;
  } else if (strcmp(p, "name") == 0) {
    slot->text = &r->name;
  } else if (strcmp(p, "optional") == 0) {
    checked(slot, &seen->optional[i]);
  } else {
    why = nested(&p, "bind", GDEFCORE_VIEWDEF_MAX_ARGS, &k);
    if (why != NULL) {
      return why;
    }
    if (strcmp(p, "param") == 0) {
      slot->text = &r->bind[k].param;
    } else if (strcmp(p, "arg") == 0) {
      slot->text = &r->bind[k].arg;
    } else if (strcmp(p, "constant") == 0) {
      slot->kind = K_TEXT;
      slot->text = &r->bind[k].constant;
    } else {
      return kNoPlace;
    }
  }
  return NULL;
}

/* The slot of a list row's input. */
static const char * place_list(struct ViewForm * f, size_t i, const char * p,
    struct Seen * seen, struct Slot * slot) {
  struct List * l = &f->list[i];
  if (strcmp(p, "path") == 0) {
    slot->text = &l->path;
  } else if (strcmp(p, "cap") == 0) {
    slot->text = &l->cap;
  } else if (strcmp(p, "trim") == 0) {
    slot->kind = K_TEXT;
    slot->text = &l->trim;
  } else if (strcmp(p, "optional") == 0) {
    checked(slot, &seen->list_optional[i]);
  } else {
    return place_key(p, l->key, seen->list_desc[i], slot);
  }
  return NULL;
}

/* Where the pair called @p name goes; NULL, or why there is no place. */
static const char * place(struct ViewForm * f, const char * name, struct Slot * slot,
    struct Seen * seen) {
  const char * p = name;
  size_t i = 0;
  int g;
  slot->kind = K_LINE;
  slot->text = NULL;
  /* `p_...` is an example value of the preview, which is read by its caller. */
  if (strcmp(name, "token") == 0 || strcmp(name, "do") == 0 || strncmp(name, "p_", 2) == 0) {
    slot->kind = K_IGNORED;
    return NULL;
  }
  if (strcmp(name, "name") == 0) {
    slot->text = &f->name;
  } else if (strcmp(name, "type") == 0) {
    slot->text = &f->type;
  } else if (strcmp(name, "format") == 0) {
    slot->text = &f->format_text;
  } else if (strcmp(name, "template") == 0) {
    slot->text = &f->tmpl;
  } else if (strcmp(name, "limit") == 0) {
    slot->text = &f->limit;
  } else if (strcmp(name, "permission") == 0) {
    slot->text = &f->permission;
  } else if (strcmp(name, "old_name") == 0) {
    slot->text = &f->old_name;
  } else if (strcmp(name, "confirm_name") == 0) {
    slot->text = &f->confirm_name;
  } else if (strcmp(name, "confirm_lines") == 0) {
    slot->kind = K_TEXT;
    slot->text = &f->confirm_lines;
  } else if (strcmp(name, "unchecked") == 0) {
    checked(slot, &seen->unchecked);
    return NULL;
  }
  if (slot->text != NULL) {
    return NULL;
  }
  for (g = 0; g < G_COUNT && strncmp(p, kGroupName[g], strlen(kGroupName[g])) != 0; g++) {
  }
  if (g == G_COUNT) {
    return kNoPlace;
  }
  p += strlen(kGroupName[g]);
  if (row_index(&p, &i) != 0 || *p++ != '_') {
    return kNoPlace;
  }
  if (i >= kGroupCap[g]) {
    return kPastCap;
  }
  if (g == G_COL) {
    if (strcmp(p, "field") == 0) {
      slot->text = &f->col[i].path;
    } else if (strcmp(p, "label") == 0) {
      slot->text = &f->col[i].label;
    } else if (strcmp(p, "template") == 0) {
      slot->text = &f->col[i].value_template;
    } else if (strcmp(p, "each") == 0) {
      checked(slot, &seen->each[i]);
      return NULL;
    }
  } else if (g == G_LIST) {
    return place_list(f, i, p, seen, slot);
  } else if (g == G_FILTER) {
    return place_filter(f, i, p, seen, slot);
  } else if (g == G_RULE) {
    if (strcmp(p, "path") == 0) {
      slot->text = &f->rule[i].path;
    } else if (strcmp(p, "unchecked") == 0) {
      checked(slot, &seen->rule_unchecked[i]);
      return NULL;
    } else if (strcmp(p, "unpublished") == 0) {
      checked(slot, &seen->rule_unpublished[i]);
      return NULL;
    }
  } else if (g == G_ACTION) {
    if (strcmp(p, "name") == 0) {
      slot->text = &f->act[i].name;
    }
  } else if (g == G_SORT) {
    if (strcmp(p, "name") == 0) {
      slot->text = &f->sort[i].name;
    } else if (strcmp(p, "label") == 0) {
      slot->text = &f->sort[i].label;
    } else {
      return place_key(p, f->sort[i].key, seen->sort_desc[i], slot);
    }
  } else if (strcmp(p, "name") == 0) {
    slot->text = &f->arg[i].name;
  } else if (strcmp(p, "value") == 0) {
    slot->kind = K_TEXT;
    slot->text = &f->arg[i].value;
  } else if (strcmp(p, "source") == 0) {
    slot->kind = K_SOURCE;
    slot->flag = &seen->sources[i];
    return NULL;
  }
  return slot->text != NULL ? NULL : kNoPlace;
}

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

/* A page size is digits: anything else would be read as a number it is not. */
static int digits(const char * s) {
  size_t i;
  for (i = 0; s != NULL && s[i] >= '0' && s[i] <= '9'; i++) {
  }
  return s != NULL && i > 0 && s[i] == '\0';
}

/* One pair of the body. 0, or -1 for no memory. */
static int read_pair(struct ViewForm * f, const char * pair, size_t n, struct Seen * seen,
    const char ** refused, const char ** unsavable) {
  const char * eq = (const char *)memchr(pair, '=', n);
  const size_t key_n = eq == NULL ? n : (size_t)(eq - pair);
  const size_t raw_n = eq == NULL ? 0 : n - key_n - 1;
  char name[64];
  size_t name_len = 0;
  char * value;
  size_t len = 0;
  size_t i;
  size_t at = 0;
  struct Slot slot;
  const char * why;
  if (pct_decode(pair, key_n, name, sizeof name, &name_len) != 0 ||
      memchr(name, '\0', name_len) != NULL) {
    *refused = kNoPlace;
    return 0;
  }
  memset(&slot, 0, sizeof slot);
  why = place(f, name, &slot, seen);
  if (why != NULL) {
    *refused = why;
    return 0;
  }
  if (slot.kind == K_IGNORED) {
    return 0;
  }
  value = (char *)gcu_allocator_malloc(f->alloc, raw_n + 1);
  if (value == NULL) {
    return -1;
  }
  if (pct_decode(eq == NULL ? "" : eq + 1, raw_n, value, raw_n + 1, &len) != 0) {
    *refused = "a value does not decode";
  } else if (memchr(value, '\0', len) != NULL) {
    *refused = "a value holds a zero byte";
  }
  if (*refused != NULL) {
    drop(f, value);
    return 0;
  }
  if (slot.kind == K_CHECK || slot.kind == K_SOURCE) {
    if (*slot.flag >= 0) {
      *refused = kTwice;
    } else {
      *slot.flag = slot.kind == K_CHECK ? 1 : source_of(value);
    }
    drop(f, value);
    return 0;
  }
  if (*slot.text != NULL) {
    *refused = kTwice;
    drop(f, value);
    return 0;
  }
  if (slot.kind == K_TEXT) {
    for (i = 0; i < len; i++) {
      if (value[i] != '\r' || i + 1 >= len || value[i + 1] != '\n') {
        value[at++] = value[i];
      }
    }
    value[at] = '\0';
  } else if (strpbrk(value, "\r\n") != NULL) {
    *unsavable = "a value of one line holds a line break";
  }
  *slot.text = value;
  return 0;
}

/* What of one row is there: nothing posted, posted with its texts empty, or
 * something typed. */
enum { ROW_ABSENT, ROW_BLANK, ROW_FILLED };

static int row_state(const struct ViewForm * f, int g, size_t i) {
  size_t k;
  if (g == G_COL) {
    const struct Column * c = &f->col[i];
    /* A box ticked is a setting as a typed text is: its row is kept. */
    if (c->each) {
      return ROW_FILLED;
    }
    if (c->path == NULL && c->label == NULL && c->value_template == NULL) {
      return ROW_ABSENT;
    }
    return empty(c->path) && empty(c->label) && empty(c->value_template) ? ROW_BLANK : ROW_FILLED;
  }
  if (g == G_LIST) {
    const struct List * l = &f->list[i];
    int posted = l->path != NULL || l->cap != NULL || l->trim != NULL;
    /* A box ticked is a setting as a typed text is: its row is kept, to be
     * refused by name rather than dropped. */
    int filled = !empty(l->path) || !empty(l->cap) || !empty(l->trim) || l->optional;
    for (k = 0; k < GDEFCORE_VIEWDEF_MAX_SORT_KEYS; k++) {
      posted |= l->key[k].path != NULL;
      filled |= !empty(l->key[k].path) || l->key[k].descending;
    }
    return filled ? ROW_FILLED : (posted ? ROW_BLANK : ROW_ABSENT);
  }
  if (g == G_FILTER) {
    const struct Filter * r = &f->filter[i];
    int posted = r->condition != NULL || r->name != NULL;
    /* A parameter's name alone is nothing typed: the form wrote it. */
    int filled = !empty(r->condition) || !empty(r->name) || r->optional;
    for (k = 0; k < GDEFCORE_VIEWDEF_MAX_ARGS; k++) {
      posted |= r->bind[k].param != NULL || r->bind[k].arg != NULL || r->bind[k].constant != NULL;
      filled |= !empty(r->bind[k].arg) || !empty(r->bind[k].constant);
    }
    return filled ? ROW_FILLED : (posted ? ROW_BLANK : ROW_ABSENT);
  }
  if (g == G_RULE || g == G_ACTION) {
    const char * text = g == G_RULE ? f->rule[i].path : f->act[i].name;
    if (g == G_RULE && (f->rule[i].unchecked || f->rule[i].unpublished)) {
      return ROW_FILLED;
    }
    if (text == NULL) {
      return ROW_ABSENT;
    }
    return empty(text) ? ROW_BLANK : ROW_FILLED;
  }
  if (g == G_ARG) {
    const struct Arg * a = &f->arg[i];
    /* The source an empty row is drawn with says nothing; another one does. */
    if (a->source > GDEFCORE_VIEW_SOURCE_URL) {
      return ROW_FILLED;
    }
    if (a->name == NULL && a->value == NULL) {
      return ROW_ABSENT;
    }
    return empty(a->name) && empty(a->value) ? ROW_BLANK : ROW_FILLED;
  }
  {
    const struct Sort * s = &f->sort[i];
    int posted = s->name != NULL || s->label != NULL;
    int filled = !empty(s->name) || !empty(s->label);
    for (k = 0; k < GDEFCORE_VIEWDEF_MAX_SORT_KEYS; k++) {
      posted |= s->key[k].path != NULL;
      filled |= !empty(s->key[k].path) || s->key[k].descending;
    }
    return filled ? ROW_FILLED : (posted ? ROW_BLANK : ROW_ABSENT);
  }
}

static void row_clear(struct ViewForm * f, int g, size_t i) {
  if (g == G_COL) {
    col_clear(f, &f->col[i]);
  } else if (g == G_LIST) {
    list_clear(f, &f->list[i]);
  } else if (g == G_FILTER) {
    filter_clear(f, &f->filter[i]);
  } else if (g == G_SORT) {
    sort_clear(f, &f->sort[i]);
  } else if (g == G_RULE) {
    rule_clear(f, &f->rule[i]);
  } else if (g == G_ACTION) {
    action_clear(f, &f->act[i]);
  } else {
    arg_clear(f, &f->arg[i]);
  }
}

static char * row_at(struct ViewForm * f, int g, size_t i, size_t * size) {
  if (g == G_COL) {
    *size = sizeof f->col[0];
    return (char *)&f->col[i];
  }
  if (g == G_LIST) {
    *size = sizeof f->list[0];
    return (char *)&f->list[i];
  }
  if (g == G_FILTER) {
    *size = sizeof f->filter[0];
    return (char *)&f->filter[i];
  }
  if (g == G_SORT) {
    *size = sizeof f->sort[0];
    return (char *)&f->sort[i];
  }
  if (g == G_RULE) {
    *size = sizeof f->rule[0];
    return (char *)&f->rule[i];
  }
  if (g == G_ACTION) {
    *size = sizeof f->act[0];
    return (char *)&f->act[i];
  }
  *size = sizeof f->arg[0];
  return (char *)&f->arg[i];
}

/* Move the row in slot @p from, which holds its texts, to the empty slot
 * @p to, or exchange the two. */
static void row_swap(struct ViewForm * f, int g, size_t from, size_t to) {
  union {
    struct Column col;
    struct List list;
    struct Filter filter;
    struct Sort sort;
    struct Arg arg;
    struct Rule rule;
    struct Action act;
  } held;
  size_t size = 0;
  char * a = row_at(f, g, from, &size);
  char * b = row_at(f, g, to, &size);
  if (from != to) {
    memcpy(&held, a, size);
    memcpy(a, b, size);
    memcpy(b, &held, size);
  }
}

/* Close up the keys of a sort or a list: one with nothing in it is none. */
static void keys_settle(struct ViewForm * f, struct Key * key, size_t * nkey) {
  size_t k;
  size_t n = 0;
  for (k = 0; k < GDEFCORE_VIEWDEF_MAX_SORT_KEYS; k++) {
    if (empty(key[k].path) && !key[k].descending) {
      drop(f, key[k].path);
      key[k].path = NULL;
      key[k].descending = 0;
      continue;
    }
    if (k != n) {
      key[n] = key[k];
      key[k].path = NULL;
      key[k].descending = 0;
    }
    n++;
  }
  *nkey = n;
}

/* Close up a filter's bindings: one with nothing in it is none. */
static void binds_settle(struct ViewForm * f, struct Filter * r) {
  size_t k;
  size_t n = 0;
  for (k = 0; k < GDEFCORE_VIEWDEF_MAX_ARGS; k++) {
    struct Binding * b = &r->bind[k];
    if (empty(b->param) && empty(b->arg) && empty(b->constant)) {
      bind_clear(f, b);
      continue;
    }
    if (k != n) {
      r->bind[n] = *b;
      memset(b, 0, sizeof *b);
    }
    n++;
  }
  r->nbind = n;
}

/* Whether @p filter, which may be none, declares the parameter @p name. */
static int declares(const GDEFCORE_Module_Filter * filter, const char * name) {
  size_t p;
  for (p = 0; filter != NULL && p < filter->nparams; p++) {
    if (filter->params[p].name_len == strlen(str(name)) &&
        memcmp(filter->params[p].name, str(name), filter->params[p].name_len) == 0) {
      return 1;
    }
  }
  return 0;
}

/* One filter row against @p filter, the one it names (NULL when it names
 * none). 0, or -1 for no memory. */
static int bind_row(struct ViewForm * f, struct Filter * r,
    const GDEFCORE_Module_Filter * filter, int add) {
  size_t k;
  size_t n = 0;
  size_t p;
  for (k = 0; k < r->nbind; k++) {
    struct Binding * b = &r->bind[k];
    if (empty(b->arg) && empty(b->constant) && !declares(filter, b->param)) {
      bind_clear(f, b);
      continue;
    }
    if (k != n) {
      r->bind[n] = *b;
      memset(b, 0, sizeof *b);
    }
    n++;
  }
  r->nbind = n;
  for (p = 0; add && filter != NULL && p < filter->nparams; p++) {
    const GDEFCORE_Module_Filter_Param * q = &filter->params[p];
    for (k = 0; k < r->nbind; k++) {
      if (strlen(str(r->bind[k].param)) == q->name_len &&
          memcmp(str(r->bind[k].param), q->name, q->name_len) == 0) {
        break;
      }
    }
    if (k == r->nbind && r->nbind < GDEFCORE_VIEWDEF_MAX_ARGS) {
      r->bind[r->nbind].param = copy(f, q->name, q->name_len);
      if (r->bind[r->nbind].param == NULL) {
        return -1;
      }
      r->nbind++;
    }
  }
  return 0;
}

int gdefweb_viewform_bind(struct ViewForm * f, GDEFCORE_Catalog * catalog, int add) {
  GDEFCORE_Host * host = gdefcore_catalog_host(catalog);
  const GDEFCORE_Module_Filter ** items = NULL;
  size_t count = 0;
  size_t i;
  size_t k;
  int rc = 0;
  if (host != NULL) {
    size_t tenant_len = 0;
    const uint8_t * tenant = gdefcore_catalog_tenant(catalog, &tenant_len);
    const GDEFCORE_Result r =
        gdefcore_module_filters(host, tenant, tenant_len, NULL, &items, &count);
    if (r != GDEFCORE_OK) {
      items = NULL;
      count = 0;
      rc = r == GDEFCORE_ERR_OOM ? -1 : 0;
    }
  }
  for (i = 0; rc == 0 && i < f->count[G_FILTER]; i++) {
    struct Filter * r = &f->filter[i];
    const GDEFCORE_Module_Filter * found = NULL;
    for (k = 0; !empty(r->name) && k < count; k++) {
      if (items[k]->name_len == strlen(r->name) &&
          memcmp(items[k]->name, r->name, items[k]->name_len) == 0) {
        found = items[k];
      }
    }
    /* A name no enabled module has says nothing of what it declares: a view
     * whose module is disabled keeps what it binds. */
    if (empty(r->name) || found != NULL) {
      rc = bind_row(f, r, found, add);
    }
  }
  if (items != NULL) {
    gdefcore_module_declared_free(host, items);
  }
  return rc;
}

/* The reason a row is refused for having settings and nothing to hang them
 * on, or NULL. The core would say less, and of a sort key nothing at all. */
static const char * unnamed_row(const struct ViewForm * f) {
  size_t i;
  size_t k;
  for (i = 0; i < f->count[G_LIST]; i++) {
    if (empty(f->list[i].path)) {
      return "a list row has settings and no path";
    }
    for (k = 0; k < f->list[i].nkey; k++) {
      if (empty(f->list[i].key[k].path)) {
        return "a list's order is marked descending and has no path";
      }
    }
  }
  for (i = 0; i < f->count[G_FILTER]; i++) {
    if (empty(f->filter[i].condition) && empty(f->filter[i].name)) {
      return "a filter row has settings and neither a condition nor a name";
    }
  }
  for (i = 0; i < f->count[G_SORT]; i++) {
    for (k = 0; k < f->sort[i].nkey; k++) {
      if (empty(f->sort[i].key[k].path)) {
        return "a sort key is marked descending and has no path";
      }
    }
  }
  for (i = 0; i < f->count[G_RULE]; i++) {
    if (empty(f->rule[i].path)) {
      return "a path rule row has a box ticked and no path";
    }
  }
  return NULL;
}

/* Drop the empty rows of group @p g, apply @p action to it, and close up what
 * is left. A button names the row by the index it was drawn with, which is the
 * one it was posted with. */
static void settle(struct ViewForm * f, int g, const struct RowAction * action) {
  const int op = action->op != 0 && action->group == g ? action->op : 0;
  size_t blank = 0;
  size_t n = 0;
  size_t moved = 0;
  int found = 0;
  size_t i;
  for (i = 0; i < kGroupCap[g]; i++) {
    const int state = row_state(f, g, i);
    if (state != ROW_FILLED || (op == 'r' && i == action->at)) {
      blank += state == ROW_BLANK;
      row_clear(f, g, i);
      continue;
    }
    if (i == action->at) {
      moved = n;
      found = 1;
    }
    row_swap(f, g, i, n);
    n++;
  }
  f->count[g] = n;
  /* Keep the empty rows the page had, and add one where asked. */
  f->spare[g] = (blank > 0 ? blank : 1) + (op == 'a');
  if (op == 'u' && found && moved > 0) {
    row_swap(f, g, moved, moved - 1);
  }
}

int gdefweb_viewform_from_body(struct ViewForm * f, const char * body, size_t body_len,
    const char * action, const char ** refused, const char ** unsavable) {
  const struct RowAction op = row_action(action);
  struct Seen seen;
  size_t i = 0;
  size_t g;
  *refused = NULL;
  *unsavable = NULL;
  /* All bits set: -1, not seen. */
  memset(&seen, 0xff, sizeof seen);
  while (i < body_len) {
    const char * amp = (const char *)memchr(body + i, '&', body_len - i);
    const size_t n = amp == NULL ? body_len - i : (size_t)(amp - (body + i));
    if (n > 0 && read_pair(f, body + i, n, &seen, refused, unsavable) != 0) {
      return -1;
    }
    if (*refused != NULL) {
      return 0;
    }
    i += n + 1;
  }
  for (i = 0; i < GDEFCORE_VIEWDEF_MAX_FILTERS; i++) {
    f->filter[i].optional = seen.optional[i] > 0;
  }
  for (i = 0; i < GDEFCORE_VIEWDEF_MAX_LISTS; i++) {
    f->list[i].optional = seen.list_optional[i] > 0;
    for (g = 0; g < GDEFCORE_VIEWDEF_MAX_SORT_KEYS; g++) {
      f->list[i].key[g].descending = seen.list_desc[i][g] > 0;
    }
  }
  for (i = 0; i < GDEFCORE_VIEWDEF_MAX_SORTS; i++) {
    for (g = 0; g < GDEFCORE_VIEWDEF_MAX_SORT_KEYS; g++) {
      f->sort[i].key[g].descending = seen.sort_desc[i][g] > 0;
    }
  }
  for (i = 0; i < GDEFCORE_VIEWDEF_MAX_ARGS; i++) {
    f->arg[i].source = seen.sources[i] > 0 ? seen.sources[i] : 0;
  }
  f->unchecked = seen.unchecked > 0;
  for (i = 0; i < GDEFCORE_VIEWDEF_MAX_FIELDS; i++) {
    f->col[i].each = seen.each[i] > 0;
  }
  /* Set before the rows are closed up, so that each box goes with its row. */
  for (i = 0; i < GDEFCORE_VIEWDEF_MAX_RULES; i++) {
    f->rule[i].unchecked = seen.rule_unchecked[i] > 0;
    f->rule[i].unpublished = seen.rule_unpublished[i] > 0;
  }
  for (g = 0; g < G_COUNT; g++) {
    settle(f, (int)g, &op);
  }
  for (i = 0; i < f->count[G_SORT]; i++) {
    keys_settle(f, f->sort[i].key, &f->sort[i].nkey);
  }
  for (i = 0; i < f->count[G_LIST]; i++) {
    keys_settle(f, f->list[i].key, &f->list[i].nkey);
  }
  for (i = 0; i < f->count[G_FILTER]; i++) {
    binds_settle(f, &f->filter[i]);
  }
  if (unnamed_row(f) != NULL) {
    *unsavable = unnamed_row(f);
  }
  f->format = format_of(str(f->format_text));
  if (f->format < 0) {
    *unsavable = "the output is page, csv or json";
  } else if (!digits(f->limit)) {
    *unsavable = "the rows in a page are written in digits";
  }
  for (i = 0; i < f->count[G_LIST]; i++) {
    if (!empty(f->list[i].cap) && !digits(f->list[i].cap)) {
      *unsavable = "a list's cap is written in digits";
    }
  }
  return 0;
}

/* ---- the definition ------------------------------------------------------- */

/* A member the form leaves empty is NULL: the resolver tells one kind of row
 * from another by the pointer. */
static void member(const char ** p, size_t * n, const char * text) {
  *p = empty(text) ? NULL : text;
  *n = empty(text) ? 0 : strlen(text);
}

const GDEFCORE_ViewDef * gdefweb_viewform_def(struct ViewForm * f) {
  size_t i;
  size_t k;
  GDEFCORE_ViewDef * def = &f->def;
  memset(def, 0, sizeof *def);
  memset(f->fields, 0, sizeof f->fields);
  memset(f->lists, 0, sizeof f->lists);
  memset(f->list_keys, 0, sizeof f->list_keys);
  memset(f->filters, 0, sizeof f->filters);
  memset(f->bindings, 0, sizeof f->bindings);
  memset(f->sorts, 0, sizeof f->sorts);
  memset(f->keys, 0, sizeof f->keys);
  memset(f->args, 0, sizeof f->args);
  memset(f->rules, 0, sizeof f->rules);
  memset(f->actions, 0, sizeof f->actions);
  def->size = sizeof *def;
  member(&def->name, &def->name_len, f->name);
  member(&def->base, &def->base_len, f->type);
  for (i = 0; i < f->count[G_COL]; i++) {
    GDEFCORE_ViewDef_Field * out = &f->fields[i];
    out->size = sizeof *out;
    member(&out->path, &out->path_len, f->col[i].path);
    member(&out->label, &out->label_len, f->col[i].label);
    member(&out->value_template, &out->value_template_len, f->col[i].value_template);
    out->value_each = f->col[i].each;
  }
  def->fields = f->fields;
  def->field_count = f->count[G_COL];
  for (i = 0; i < f->count[G_LIST]; i++) {
    GDEFCORE_ViewDef_List * out = &f->lists[i];
    out->size = sizeof *out;
    member(&out->path, &out->path_len, f->list[i].path);
    out->cap = digits(f->list[i].cap) ? strtoull(f->list[i].cap, NULL, 10) : 0;
    for (k = 0; k < f->list[i].nkey; k++) {
      GDEFCORE_ViewDef_SortKey * key = &f->list_keys[i][k];
      key->size = sizeof *key;
      member(&key->path, &key->path_len, f->list[i].key[k].path);
      key->descending = f->list[i].key[k].descending;
    }
    out->sorts = f->list_keys[i];
    out->sort_count = f->list[i].nkey;
    member(&out->trim, &out->trim_len, f->list[i].trim);
    out->optional = f->list[i].optional;
  }
  def->lists = f->lists;
  def->list_count = f->count[G_LIST];
  for (i = 0; i < f->count[G_FILTER]; i++) {
    GDEFCORE_ViewDef_Filter * out = &f->filters[i];
    out->size = sizeof *out;
    member(&out->condition, &out->condition_len, f->filter[i].condition);
    member(&out->name, &out->name_len, f->filter[i].name);
    for (k = 0; k < f->filter[i].nbind; k++) {
      const struct Binding * from = &f->filter[i].bind[k];
      GDEFCORE_ViewDef_Binding * b = &f->bindings[i][k];
      b->size = sizeof *b;
      member(&b->param, &b->param_len, from->param);
      member(&b->arg, &b->arg_len, from->arg);
      member(&b->constant, &b->constant_len, from->constant);
    }
    out->bindings = f->bindings[i];
    out->binding_count = f->filter[i].nbind;
    out->optional = f->filter[i].optional;
  }
  def->filters = f->filters;
  def->filter_count = f->count[G_FILTER];
  for (i = 0; i < f->count[G_SORT]; i++) {
    GDEFCORE_ViewDef_Sort * out = &f->sorts[i];
    out->size = sizeof *out;
    member(&out->name, &out->name_len, f->sort[i].name);
    member(&out->label, &out->label_len, f->sort[i].label);
    for (k = 0; k < f->sort[i].nkey; k++) {
      GDEFCORE_ViewDef_SortKey * key = &f->keys[i][k];
      key->size = sizeof *key;
      member(&key->path, &key->path_len, f->sort[i].key[k].path);
      key->descending = f->sort[i].key[k].descending;
    }
    out->keys = f->keys[i];
    out->key_count = f->sort[i].nkey;
  }
  def->sorts = f->sorts;
  def->sort_count = f->count[G_SORT];
  for (i = 0; i < f->count[G_ARG]; i++) {
    GDEFCORE_ViewDef_Arg * out = &f->args[i];
    out->size = sizeof *out;
    member(&out->name, &out->name_len, f->arg[i].name);
    out->source = f->arg[i].source;
    member(&out->value, &out->value_len, f->arg[i].value);
  }
  def->args = f->args;
  def->arg_count = f->count[G_ARG];
  for (i = 0; i < f->count[G_RULE]; i++) {
    GDEFCORE_ViewDef_PathRule * out = &f->rules[i];
    out->size = sizeof *out;
    member(&out->path, &out->path_len, f->rule[i].path);
    out->unchecked = f->rule[i].unchecked;
    out->unpublished = f->rule[i].unpublished;
  }
  def->rules = f->rules;
  def->rule_count = f->count[G_RULE];
  def->unchecked = f->unchecked;
  member(&def->permission, &def->permission_len, f->permission);
  for (i = 0; i < f->count[G_ACTION]; i++) {
    GDEFCORE_ViewDef_Action * out = &f->actions[i];
    out->size = sizeof *out;
    member(&out->name, &out->name_len, f->act[i].name);
  }
  def->actions = f->actions;
  def->action_count = f->count[G_ACTION];
  def->format = f->format;
  member(&def->template_name, &def->template_name_len, f->tmpl);
  def->page_size = digits(f->limit) ? strtoull(f->limit, NULL, 10) : 0;
  return def;
}

const char * gdefweb_viewform_name(const struct ViewForm * f) {
  return str(f->name);
}

const char * gdefweb_viewform_type(const struct ViewForm * f) {
  return str(f->type);
}

const char * gdefweb_viewform_confirm_lines(const struct ViewForm * f) {
  return str(f->confirm_lines);
}

const char * gdefweb_viewform_confirm_name(const struct ViewForm * f) {
  return str(f->confirm_name);
}

const char * gdefweb_viewform_old_name(const struct ViewForm * f) {
  return str(f->old_name);
}

/* ---- drawing -------------------------------------------------------------- */

static int esc(struct Page * page, const char * s) {
  return page_esc(page, str(s), strlen(str(s)));
}

static int input(struct Page * page, const char * label, const char * name, const char * value,
    int readonly) {
  return page_str(page, "<label>") != 0 || esc(page, label) != 0 ||
         page_str(page, " <input type=\"text\" name=\"") != 0 || esc(page, name) != 0 ||
         page_str(page, "\" value=\"") != 0 || esc(page, value) != 0 ||
         page_str(page, readonly ? "\" readonly></label> " : "\"></label> ");
}

/* An input that offers the `<datalist>` @p list (viewhelp.h). */
static int offering(struct Page * page, const char * label, const char * name, const char * value,
    const char * list) {
  return page_str(page, "<label>") != 0 || esc(page, label) != 0 ||
         page_str(page, " <input type=\"text\" name=\"") != 0 || esc(page, name) != 0 ||
         page_str(page, "\" value=\"") != 0 || esc(page, value) != 0 ||
         page_str(page, "\" list=\"") != 0 || page_str(page, list) != 0 ||
         page_str(page, "\"></label> ");
}

/* The parser drops the line break that follows a text area's tag. */
static int area(struct Page * page, const char * label, const char * name, const char * value,
    const char * rows) {
  return page_str(page, "<label>") != 0 || esc(page, label) != 0 ||
         page_str(page, " <textarea name=\"") != 0 || esc(page, name) != 0 ||
         page_str(page, "\" rows=\"") != 0 || page_str(page, rows) != 0 ||
         page_str(page, "\" cols=\"60\">\n") != 0 || esc(page, value) != 0 ||
         page_str(page, "</textarea></label> ");
}

static int checkbox(struct Page * page, const char * name, int on, const char * label) {
  return page_str(page, "<label><input type=\"checkbox\" value=\"1\" name=\"") != 0 ||
         esc(page, name) != 0 || page_str(page, on ? "\" checked> " : "\"> ") != 0 ||
         esc(page, label) != 0 || page_str(page, "</label> ");
}

static int select_of(struct Page * page, const char * name, const char * const * options,
    int first, int last, int current) {
  int i;
  if (page_str(page, "<select name=\"") != 0 || esc(page, name) != 0 ||
      page_str(page, "\">") != 0) {
    return -1;
  }
  for (i = first; i <= last; i++) {
    if (page_str(page, "<option value=\"") != 0 || esc(page, options[i]) != 0 ||
        page_str(page, i == current ? "\" selected>" : "\">") != 0 ||
        esc(page, options[i]) != 0 || page_str(page, "</option>") != 0) {
      return -1;
    }
  }
  return page_str(page, "</select>");
}

static int button(struct Page * page, const struct ViewForm * f, const char * action,
    const char * label) {
  if (f->no_buttons) {
    return 0;
  }
  return page_str(page, "<button type=\"submit\" name=\"do\" value=\"") != 0 ||
         esc(page, action) != 0 || page_str(page, "\">") != 0 || esc(page, label) != 0 ||
         page_str(page, "</button> ");
}

/* A row's own buttons: none on an empty one. */
static int row_buttons(struct Page * page, const struct ViewForm * f, int g, size_t i,
    size_t count) {
  char action[32];
  if (i >= count) {
    return 0;
  }
  if (i > 0) {
    snprintf(action, sizeof action, "up-%s-%zu", kGroupName[g], i);
    if (button(page, f, action, "Move up") != 0) {
      return -1;
    }
  }
  snprintf(action, sizeof action, "remove-%s-%zu", kGroupName[g], i);
  return button(page, f, action, "Remove");
}

/* The rows of a group to draw: those it holds, and its empty ones within the
 * cap. */
static size_t drawn(const struct ViewForm * f, int g) {
  const size_t room = kGroupCap[g] - f->count[g];
  return f->count[g] + (f->spare[g] < room ? f->spare[g] : room);
}

static int add_button(struct Page * page, const struct ViewForm * f, int g, const char * label) {
  char action[32];
  if (f->count[g] >= kGroupCap[g]) {
    return 0;
  }
  snprintf(action, sizeof action, "add-%s", kGroupName[g]);
  return page_str(page, "<p>") != 0 || button(page, f, action, label) != 0 ||
         page_str(page, "</p>") != 0;
}

static int draw_columns(struct Page * page, const struct ViewForm * f) {
  size_t i;
  char key[32];
  if (page_str(page, "<h2>Columns</h2>") != 0) {
    return -1;
  }
  for (i = 0; i < drawn(f, G_COL); i++) {
    snprintf(key, sizeof key, "col%zu_field", i);
    if (page_str(page, "<p>") != 0 || offering(page, "Path", key, f->col[i].path, "view-paths") != 0) {
      return -1;
    }
    snprintf(key, sizeof key, "col%zu_label", i);
    if (input(page, "Heading", key, f->col[i].label, 0) != 0) {
      return -1;
    }
    snprintf(key, sizeof key, "col%zu_template", i);
    if (offering(page, "Value template (CSV and JSON)", key, f->col[i].value_template,
            "view-value-templates") != 0) {
      return -1;
    }
    snprintf(key, sizeof key, "col%zu_each", i);
    if (checkbox(page, key, f->col[i].each, "For each item of a list") != 0 ||
        row_buttons(page, f, G_COL, i, f->count[G_COL]) != 0 || page_str(page, "</p>") != 0) {
      return -1;
    }
  }
  return add_button(page, f, G_COL, "Add column");
}

/* A row's sort keys, and an empty one below them while there is room. */
static int draw_keys(struct Page * page, const char * group, size_t i, const struct Key * keys,
    size_t nkey, const char * first, const char * list) {
  const size_t shown = nkey < GDEFCORE_VIEWDEF_MAX_SORT_KEYS ? nkey + 1 : nkey;
  size_t k;
  char key[32];
  for (k = 0; k < shown; k++) {
    snprintf(key, sizeof key, "%s%zu_key%zu_path", group, i, k);
    if (page_str(page, "<p>") != 0 ||
        (list != NULL
                ? offering(page, k == 0 ? first : "Then by", key, keys[k].path, list)
                : input(page, k == 0 ? first : "Then by", key, keys[k].path, 0)) != 0) {
      return -1;
    }
    snprintf(key, sizeof key, "%s%zu_key%zu_desc", group, i, k);
    if (checkbox(page, key, keys[k].descending, "Descending") != 0 ||
        page_str(page, "</p>") != 0) {
      return -1;
    }
  }
  return 0;
}

static int draw_lists(struct Page * page, const struct ViewForm * f) {
  size_t i;
  char key[32];
  if (page_str(page, "<h2>Lists</h2><p>The settings of a list a column goes through, named by "
                     "the path up to it. The order and the condition are written with paths from "
                     "an item; <code>@value</code> is an item of a list of plain values.</p>") != 0) {
    return -1;
  }
  for (i = 0; i < drawn(f, G_LIST); i++) {
    const struct List * l = &f->list[i];
    snprintf(key, sizeof key, "list%zu_path", i);
    if (page_str(page, "<fieldset><p>") != 0 || offering(page, "List", key, l->path, "view-lists") != 0) {
      return -1;
    }
    snprintf(key, sizeof key, "list%zu_cap", i);
    if (input(page, "Most items (empty for the site's default)", key, l->cap, 0) != 0 ||
        row_buttons(page, f, G_LIST, i, f->count[G_LIST]) != 0 || page_str(page, "</p>") != 0 ||
        draw_keys(page, "list", i, l->key, l->nkey, "Order by", NULL) != 0) {
      return -1;
    }
    snprintf(key, sizeof key, "list%zu_trim", i);
    if (page_str(page, "<p>") != 0 || area(page, "Only items where", key, l->trim, "2") != 0) {
      return -1;
    }
    snprintf(key, sizeof key, "list%zu_optional", i);
    if (checkbox(page, key, l->optional,
            "Optional: dropped when an argument it uses has no value") != 0 ||
        page_str(page, "</p></fieldset>") != 0) {
      return -1;
    }
  }
  return add_button(page, f, G_LIST, "Add list");
}

static int draw_bindings(struct Page * page, size_t i, const struct Filter * r) {
  size_t k;
  char key[32];
  for (k = 0; k < r->nbind; k++) {
    const struct Binding * b = &r->bind[k];
    snprintf(key, sizeof key, "filter%zu_bind%zu_param", i, k);
    if (page_str(page, "<p>") != 0 || input(page, "Parameter", key, b->param, 1) != 0) {
      return -1;
    }
    snprintf(key, sizeof key, "filter%zu_bind%zu_arg", i, k);
    if (input(page, "Argument", key, b->arg, 0) != 0) {
      return -1;
    }
    snprintf(key, sizeof key, "filter%zu_bind%zu_constant", i, k);
    if (area(page, "or constant", key, b->constant, "1") != 0 || page_str(page, "</p>") != 0) {
      return -1;
    }
  }
  return 0;
}

static int draw_filters(struct Page * page, const struct ViewForm * f) {
  size_t i;
  char key[32];
  if (page_str(page, "<h2>Which entries</h2><p>Every filter holds. A condition is written as "
                     "the condition language does: <code>(and (= field.kind \"news\") "
                     "(= field.author $who))</code>. An argument is <code>$name</code> and is "
                     "declared below. In place of a condition, name a filter a module has; its "
                     "parameters are listed when the form is next drawn, and each takes an "
                     "argument or a constant.</p>") != 0) {
    return -1;
  }
  for (i = 0; i < drawn(f, G_FILTER); i++) {
    const struct Filter * r = &f->filter[i];
    snprintf(key, sizeof key, "filter%zu_condition", i);
    if (page_str(page, "<fieldset><p>") != 0 ||
        area(page, "Condition", key, r->condition, "3") != 0) {
      return -1;
    }
    snprintf(key, sizeof key, "filter%zu_name", i);
    if (offering(page, "or named filter", key, r->name, "view-filters") != 0 || page_str(page, "</p>") != 0 ||
        draw_bindings(page, i, r) != 0) {
      return -1;
    }
    snprintf(key, sizeof key, "filter%zu_optional", i);
    if (page_str(page, "<p>") != 0 ||
        checkbox(page, key, r->optional,
            "Optional: dropped when an argument it uses has no value") != 0 ||
        (!r->optional && strcmp(str(r->condition), kPublished) == 0 &&
            page_str(page, "<em>The published filter: only published entries are listed.</em> ") !=
                0) ||
        row_buttons(page, f, G_FILTER, i, f->count[G_FILTER]) != 0 ||
        page_str(page, "</p></fieldset>") != 0) {
      return -1;
    }
  }
  return add_button(page, f, G_FILTER, "Add filter");
}

static int draw_sorts(struct Page * page, const struct ViewForm * f) {
  size_t i;
  char key[32];
  if (page_str(page, "<h2>Sorts offered</h2><p>The first is the default.</p>") != 0) {
    return -1;
  }
  for (i = 0; i < drawn(f, G_SORT); i++) {
    const struct Sort * s = &f->sort[i];
    snprintf(key, sizeof key, "sort%zu_name", i);
    if (page_str(page, "<fieldset><p>") != 0 || input(page, "Sort name", key, s->name, 0) != 0) {
      return -1;
    }
    snprintf(key, sizeof key, "sort%zu_label", i);
    if (input(page, "Label", key, s->label, 0) != 0 ||
        row_buttons(page, f, G_SORT, i, f->count[G_SORT]) != 0 || page_str(page, "</p>") != 0 ||
        draw_keys(page, "sort", i, s->key, s->nkey, "By", "view-sorts") != 0 ||
        page_str(page, "</fieldset>") != 0) {
      return -1;
    }
  }
  return add_button(page, f, G_SORT, "Add sort");
}

static int draw_args(struct Page * page, const struct ViewForm * f) {
  size_t i;
  char key[32];
  if (page_str(page, "<h2>Arguments</h2>") != 0) {
    return -1;
  }
  for (i = 0; i < drawn(f, G_ARG); i++) {
    const struct Arg * a = &f->arg[i];
    /* An empty row offers the first source. */
    const int source = i >= f->count[G_ARG] ? GDEFCORE_VIEW_SOURCE_URL : a->source;
    snprintf(key, sizeof key, "arg%zu_name", i);
    if (page_str(page, "<p>") != 0 || input(page, "Name", key, a->name, 0) != 0 ||
        page_str(page, "<label>Source ") != 0) {
      return -1;
    }
    snprintf(key, sizeof key, "arg%zu_source", i);
    if (select_of(page, key, kSourceName, 1, 4, source) != 0 ||
        page_str(page, "</label> ") != 0) {
      return -1;
    }
    snprintf(key, sizeof key, "arg%zu_value", i);
    if (area(page, "Value or default", key, a->value, "1") != 0 ||
        row_buttons(page, f, G_ARG, i, f->count[G_ARG]) != 0 || page_str(page, "</p>") != 0) {
      return -1;
    }
  }
  return add_button(page, f, G_ARG, "Add argument");
}

static int draw_access(struct Page * page, const struct ViewForm * f) {
  size_t i;
  char key[32];
  if (page_str(page, "<h2>Who sees what</h2><p>A reader sees only what their permissions let "
                     "them, unless checks are off here. Turning them off takes the permission "
                     "<code>" GDEFCORE_VIEW_UNCHECKED "</code>, and a save that does asks to be "
                     "confirmed.</p><p>") != 0 ||
      checkbox(page, "unchecked", f->unchecked, "Access checks off for the whole view") != 0 ||
      page_str(page, "</p><p>") != 0 ||
      input(page, "Permission needed to run it (an action; empty for none)", "permission",
          f->permission, 0) != 0 ||
      page_str(page, "</p><h3>Path rules</h3>") != 0) {
    return -1;
  }
  for (i = 0; i < drawn(f, G_RULE); i++) {
    const struct Rule * r = &f->rule[i];
    snprintf(key, sizeof key, "rule%zu_path", i);
    if (page_str(page, "<p>") != 0 || offering(page, "Path", key, r->path, "view-records") != 0) {
      return -1;
    }
    snprintf(key, sizeof key, "rule%zu_unchecked", i);
    if (checkbox(page, key, r->unchecked, "Access checks off") != 0) {
      return -1;
    }
    snprintf(key, sizeof key, "rule%zu_unpublished", i);
    if (checkbox(page, key, r->unpublished, "Records need not be published") != 0 ||
        row_buttons(page, f, G_RULE, i, f->count[G_RULE]) != 0 || page_str(page, "</p>") != 0) {
      return -1;
    }
  }
  if (add_button(page, f, G_RULE, "Add path rule") != 0 ||
      page_str(page, "<h3>Actions</h3><p>A run says of each row whether the reader may do "
                     "these.</p>") != 0) {
    return -1;
  }
  for (i = 0; i < drawn(f, G_ACTION); i++) {
    snprintf(key, sizeof key, "action%zu_name", i);
    if (page_str(page, "<p>") != 0 || input(page, "Action", key, f->act[i].name, 0) != 0 ||
        row_buttons(page, f, G_ACTION, i, f->count[G_ACTION]) != 0 || page_str(page, "</p>") != 0) {
      return -1;
    }
  }
  return add_button(page, f, G_ACTION, "Add action");
}

/* The name, and for the view stored as @p served what renaming it takes. */
static int draw_name(struct Page * page, const struct ViewForm * f, const char * served) {
  if (page_str(page, "<p>") != 0 || input(page, "Name", "name", f->name, 0) != 0 ||
      page_str(page, "</p>") != 0) {
    return -1;
  }
  if (served == NULL) {
    return 0;
  }
  return page_str(page, "<p>") != 0 ||
                 input(page, "Present name, typed to rename the view", "old_name", f->old_name,
                     0) != 0 ||
                 page_str(page, "</p><p>After a rename <code>/v/") != 0 || esc(page, served) != 0 ||
                 page_str(page, "</code> stops answering, and placements naming it show nothing."
                                "</p>") != 0
             ? -1
             : 0;
}

void gdefweb_viewform_without_buttons(struct ViewForm * form) {
  form->no_buttons = 1;
}

int gdefweb_viewform_draw(struct Page * page, const struct ViewForm * f, const char * served) {
  const int format = f->format < 0 || f->format > 2 ? 0 : f->format;
  if (draw_name(page, f, served) != 0 || page_str(page, "<p>") != 0 || offering(page, "Type", "type", f->type, "view-types") != 0 ||
      button(page, f, "show-paths", "Show paths") != 0 ||
      page_str(page, "</p>") != 0 || draw_columns(page, f) != 0 || draw_lists(page, f) != 0 || draw_filters(page, f) != 0 ||
      draw_sorts(page, f) != 0 || draw_args(page, f) != 0 || draw_access(page, f) != 0 ||
      page_str(page, "<h2>Output</h2><p><label>A run gives ") != 0 ||
      select_of(page, "format", kFormatName, 0, 2, format) != 0 ||
      page_str(page, "</label></p><p>") != 0 ||
      offering(page, "Template (empty for view-table)", "template", f->tmpl,
          "view-templates") != 0 ||
      page_str(page, "</p><p>") != 0 ||
      input(page, "Rows in a page", "limit", f->limit, 0) != 0 || page_str(page, "</p>") != 0) {
    return -1;
  }
  return 0;
}

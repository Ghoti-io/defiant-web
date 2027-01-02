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
 * Views in the browser. /admin/views lists the stored view definitions and
 * draws one form for a view (viewform.h): every member of a definition, with
 * what can be written for its type beside it (viewhelp.h). The page only builds
 * a GDEFCORE_ViewDef; the core validates it and decides who may write it
 * (GDEFCORE_VIEW_EDIT, asked of the changeset as well as the route), and a
 * refusal comes back in the core's words with the form as it was typed.
 *
 * Every action is a signed form that works with scripts off. A row button draws
 * the form again and saves nothing, and every redraw of a posted form carries
 * the token it was posted with, so the revision it was opened at still holds.
 * A post whose token does not check, or whose view has been renamed or deleted,
 * is answered with what was typed in no form and with no token: nothing of it
 * can be sent again from that page.
 * A save is one changeset. One that turns checks off is shown the core's
 * confirmation and applied only when that comes back with the view's name
 * typed. A stored view's name is changed with the present one typed: the same
 * view, renamed. A new view's form is at /admin/views/+new, which is no view's
 * name.
 *
 * The form holds every member the core stores. As a backstop a save still
 * never drops one: the form is filled from the stored view, a definition is
 * built from it, and unless the two say the same the view is shown read-only.
 *
 * Preview is a button of the view's form, so what is typed is still there
 * afterwards. It runs the saved view, published or not, as the signed-in editor
 * with example argument values, and shows what it drew in a sandboxed frame: a
 * template is site data and nothing it prints acts on the admin page. A preview
 * of a view with checks off takes the permission to write one. /v/<name> serves
 * the published view to a visitor (gdefcore_viewrun()).
 */

#include "views.h"

#include "adminkit.h"
#include "nav.h"
#include "viewform.h"
#include "viewhelp.h"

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
/* The address of the form of a new view. No view has a `+` in its name. */
#define VIEWS_NEW "+new"
#define SAVE_BUTTON "<p><button type=\"submit\" name=\"do\" value=\"save\">Save</button></p>"
#define VIEWS_NAME_MAX 64
/* A value of a query, and of an argument: the most a visitor may send. */
#define VIEWS_VALUE_MAX 256
/* The most of a file a preview shows. */
#define VIEWS_FILE_SHOWN (64u * 1024u)
/* The most values one run is given (viewrun.h). */
#define VIEWS_QUERY_MAX (GDEFCORE_VIEWDEF_MAX_ARGS * 4)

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

/* Whether @p body carries a good token of the form @p form_id. With @p echo,
 * a good one is given back as posted, to be freed by the caller. */
static int token_for(struct Ctx * c, const char * body, size_t body_len, const char * form_id,
    char target[GDEFCORE_PUBLIC_ID_LEN + 1], uint64_t * base, char ** echo) {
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
  if (ok && echo != NULL) {
    *echo = token;
    token = NULL;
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

/* Whether a save from the form filled from @p def would keep all it says: 1,
 * 0 (the view is read-only here), or -1 when it cannot be told. A view that no
 * longer resolves cannot be explained, so it is compared member by member:
 * one the form can say is repaired here. */
static int expressible(struct Ctx * c, const GDEFCORE_ViewDef * def) {
  struct ViewForm * form = gdefweb_viewform_create(c->alloc);
  const GDEFCORE_ViewDef * built;
  char * stored = NULL;
  char * again = NULL;
  size_t stored_n = 0;
  size_t again_n = 0;
  GDEFCORE_Result rc;
  int same = 0;
  if (form == NULL || gdefweb_viewform_from_def(form, def) != 0) {
    gdefweb_viewform_destroy(form);
    return -1;
  }
  if (gdefweb_viewform_unfit(form)) {
    gdefweb_viewform_destroy(form);
    return 0;
  }
  built = gdefweb_viewform_def(form);
  rc = gdefcore_viewdef_explain(c->catalog, def, &stored, &stored_n, NULL, 0);
  if (rc == GDEFCORE_ERR_INVALID) {
    same = gdefcore_viewdef_same(def, built);
    gdefweb_viewform_destroy(form);
    return same;
  }
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_viewdef_explain(c->catalog, built, &again, &again_n, NULL, 0);
  }
  if (rc == GDEFCORE_OK) {
    same = stored_n == again_n && memcmp(stored, again, stored_n) == 0;
  }
  gdefcore_text_free(c->catalog, stored);
  gdefcore_text_free(c->catalog, again);
  gdefweb_viewform_destroy(form);
  return rc == GDEFCORE_OK || rc == GDEFCORE_ERR_INVALID ? same : -1;
}

/* ---- drawing ----------------------------------------------------------------- */

static int attr(struct Page * page, const char * name, const char * value) {
  return page_str(page, " ") != 0 || page_str(page, name) != 0 ||
         page_str(page, "=\"") != 0 || page_esc(page, value, strlen(value)) != 0 ||
         page_str(page, "\"") != 0;
}

/* Whether the view turns access checks off anywhere: for the whole view, or on
 * a path. */
static int checks_off(const GDEFCORE_ViewDef * def) {
  int off = def->unchecked != 0;
  size_t i;
  for (i = 0; i < def->rule_count; i++) {
    off |= def->rules[i].unchecked != 0;
  }
  return off;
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

/* The start of the file a CSV or JSON view writes for the editor, as text: what
 * its value templates print and why one fails are seen before the view is
 * published. @p options are the page preview's. */
static int preview_file(struct Ctx * c, struct Page * page, const GDEFCORE_ViewDef * def,
    GDEFCORE_ViewRun_Options * options) {
  GDEFCORE_ViewRun_Result file;
  GDEFCORE_Result rc;
  int failed;
  options->as_page = 0;
  memset(&file, 0, sizeof file);
  file.size = sizeof file;
  rc = gdefcore_viewrun_def(c->catalog, c->request, def, options, &file);
  if (page_str(page, "<h3>The file</h3>") != 0) {
    failed = 1;
  } else if (rc == GDEFCORE_OK) {
    size_t n = file.body_len;
    if (n > VIEWS_FILE_SHOWN) {
      /* Cut before a character, not within one. */
      n = VIEWS_FILE_SHOWN;
      while (n > 0 && ((unsigned char)file.body[n] & 0xC0) == 0x80) {
        n--;
      }
    }
    failed = (n < file.body_len &&
                 page_str(page, "<p>The file is longer than is shown here: it is cut for "
                                "display.</p>") != 0) ||
             page_str(page, "<pre class=\"file\">") != 0 ||
             page_esc(page, file.body, n) != 0 || page_str(page, "</pre>") != 0;
  } else if (file.refusal == GDEFCORE_VIEWRUN_NOT_FOUND) {
    failed = page_str(page, "<p>No file is written for you: either you may not export these "
                            "records, or a value template the view names is gone or of "
                            "another kind.</p>") != 0;
  } else if (file.refusal_text[0] != '\0') {
    failed = page_str(page, "<p>") != 0 ||
             page_esc(page, file.refusal_text, strlen(file.refusal_text)) != 0 ||
             page_str(page, "</p>") != 0;
  } else {
    failed = rc == GDEFCORE_ERR_OOM || page_str(page, "<p>The file is not written.</p>") != 0;
  }
  result_free(c->catalog, &file);
  return failed ? -1 : 0;
}

static int preview_section(struct Ctx * c, struct Page * page, const char * entity,
    const GDEFCORE_ViewDef * def, const char * body, size_t body_len) {
  GDEFCORE_ViewRun_Value values[GDEFCORE_VIEWDEF_MAX_ARGS];
  char texts[GDEFCORE_VIEWDEF_MAX_ARGS][VIEWS_VALUE_MAX + 1];
  GDEFCORE_ViewRun_Options options;
  GDEFCORE_ViewRun_Result run;
  size_t i;
  size_t n = 0;
  int unfit = 0;
  int failed;
  int unresolved = 0;
  int with_file;
  GDEFCORE_Result rc;
  if (page_str(page, "<h2>Preview</h2>") != 0) {
    return -1;
  }
  /* A view with checks off shows the editor what their own permissions do not,
   * so a preview takes the permission writing it would. A question that cannot
   * be answered is a refusal. */
  if (checks_off(def)) {
    int allowed = 0;
    if (gdefcore_access_can(c->catalog, c->request, GDEFCORE_VIEW_UNCHECKED,
            sizeof GDEFCORE_VIEW_UNCHECKED - 1, kViewType, sizeof kViewType - 1, entity,
            &allowed) != GDEFCORE_OK ||
        !allowed) {
      return page_str(page, "<p>This view runs with access checks off, so a preview of it takes "
                            "the permission " GDEFCORE_VIEW_UNCHECKED ".</p>");
    }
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
      unresolved = 1;
      failed = page_str(page, "<p>The saved view does not run: ") != 0 ||
               page_esc(page, why, strlen(why)) != 0 || page_str(page, "</p>") != 0;
    } else {
      failed = page_str(page, "<p>The saved view shows you nothing.</p>") != 0;
    }
  } else {
    failed = rc == GDEFCORE_ERR_OOM ||
             page_str(page, "<p>The saved view does not run.</p>") != 0;
  }
  /* A file is not drawn by the view's template, so what fails the page above
   * says nothing about it. Only what stops both is left out: a view that does
   * not resolve, a value that cannot be used, and the row budget, said once. */
  with_file = def->format != GDEFCORE_VIEWDEF_PAGE && !unresolved && rc != GDEFCORE_ERR_OOM &&
              run.refusal != GDEFCORE_VIEWRUN_BAD_ARGUMENT &&
              run.refusal != GDEFCORE_VIEWRUN_OVER_BUDGET;
  result_free(c->catalog, &run);
  if (!failed && with_file) {
    failed = preview_file(c, page, def, &options) != 0;
  }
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

/* All of what the core says a save that turns checks off does, sent back with
 * the form, and where the view's name is typed to confirm it. */
static int confirm_block(struct Page * page, const char * lines) {
  const size_t n = strlen(lines);
  return page_str(page, "<fieldset><legend>High risk: access checks off</legend><pre>") != 0 ||
                 page_esc(page, lines, n) != 0 ||
                 page_str(page, "</pre><input type=\"hidden\" name=\"confirm_lines\" value=\"") != 0 ||
                 page_esc(page, lines, n) != 0 ||
                 page_str(page, "\"><p><label>To save this, type the view's name: <input "
                                "type=\"text\" name=\"confirm_name\"></label></p></fieldset>") != 0
             ? -1
             : 0;
}

/* What a preview of the stored view takes, inside a form: an example value for
 * each argument a visitor gives, as @p body held it, and the button. */
static int preview_inputs(struct Page * page, const GDEFCORE_ViewDef * def, const char * body,
    size_t body_len) {
  size_t i;
  if (page_str(page, "<fieldset><legend>Preview</legend><p>A preview runs the view as it is "
                     "saved, not what is typed in this form and not yet saved.</p>") != 0) {
    return -1;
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
    body_text(body, body_len, key, sample, sizeof sample, &ignore);
    if (page_str(page, "<p><label>Example for ") != 0 ||
        page_esc(page, a->name, a->name_len) != 0 ||
        page_str(page, " <input type=\"text\"") != 0 || attr(page, "name", key) != 0 ||
        attr(page, "value", sample) != 0 || page_str(page, "></label></p>") != 0) {
      return -1;
    }
  }
  return page_str(page, "<p><button type=\"submit\" name=\"do\" value=\"preview\">Preview"
                        "</button></p></fieldset>") != 0
             ? -1
             : 0;
}

/* The answer to a post that is not saved and must not be sent again: @p why,
 * a link to the form of the view @p back (the list when empty), and what was
 * typed, to be copied from. It is drawn in no form, so no button on the page
 * posts it, and no token is with it. */
static int unsaved_page(struct Ctx * c, struct ViewForm * d, const char * back,
    const char * why, struct GDEFWEB_Admin_Reply * out) {
  struct Page page;
  memset(&page, 0, sizeof page);
  page.alloc = c->alloc;
  gdefweb_viewform_without_buttons(d);
  if (page_begin(&page, "Not saved") != 0 ||
      page_str(&page, "<h1>Not saved</h1><p class=\"notice\" role=\"alert\">") != 0 ||
      page_esc(&page, why, strlen(why)) != 0 ||
      page_str(&page, "</p><p><a href=\"" VIEWS_BASE) != 0 ||
      (back[0] != '\0' &&
          (page_str(&page, "/") != 0 || page_esc(&page, back, strlen(back)) != 0)) ||
      page_str(&page, "\">") != 0 ||
      page_str(&page, back[0] != '\0' ? "Open the form again" : "The list of views") != 0 ||
      page_str(&page, "</a></p><p>What was typed is below, to copy from. It cannot be saved "
                      "from this page.</p><div>") != 0 ||
      gdefweb_viewform_draw(&page, d, NULL) != 0 || page_str(&page, "</div>") != 0) {
    page_free(&page);
    return -1;
  }
  return take_page(&page, out);
}

/* The form of a view: new when @p entity is empty, else @p def is what is
 * stored under @p stored_name. @p d is what the form shows, or NULL for what is
 * stored. @p token is the posted one to carry on, or NULL to sign a new one.
 * @p reason is a refusal; with @p lines, what a save that turns checks off must
 * be shown, which the form posts back. @p body is what was posted, or NULL, for
 * the example values of a preview; with @p with_preview the saved view is run
 * with them. */
static int form_page(struct Ctx * c, const struct ViewForm * d, const char * entity,
    const char * stored_name, const GDEFCORE_ViewDef * def, const char * token,
    const char * reason, const char * notice, const char * lines, int with_preview,
    const char * body, size_t body_len, struct GDEFWEB_Admin_Reply * out) {
  struct Page page;
  struct ViewForm * kept = NULL;
  char principal[GDEFCORE_PUBLIC_ID_LEN + 1];
  const char * target = entity[0] != '\0' ? entity : principal;
  int editable = 1;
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
  }
  if (d == NULL || !editable) {
    kept = gdefweb_viewform_create(c->alloc);
    if (kept == NULL ||
        (def != NULL ? gdefweb_viewform_from_def(kept, def)
                     : gdefweb_viewform_new_view(kept)) != 0) {
      gdefweb_viewform_destroy(kept);
      return -1;
    }
    d = kept;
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
    if (reason != NULL &&
        (page_str(&page, "<p class=\"notice\" role=\"alert\">Not saved: ") != 0 ||
            page_esc(&page, reason, strlen(reason)) != 0 || page_str(&page, "</p>") != 0)) {
      goto fail;
    }
    /* Save is the form's first button, which is what Enter presses. */
    if (page_str(&page, "<form method=\"post\" action=\"" VIEWS_BASE "/") != 0 ||
        page_esc(&page, entity[0] != '\0' ? stored_name : VIEWS_NEW,
            entity[0] != '\0' ? strlen(stored_name) : sizeof VIEWS_NEW - 1) != 0 ||
        page_str(&page, "\">") != 0 ||
        (token != NULL ? page_token(&page, token)
                       : hidden_token(c, &page, "view-save", target)) != 0 ||
        (lines != NULL && confirm_block(&page, lines) != 0) ||
        page_str(&page, SAVE_BUTTON) != 0 ||
        gdefweb_viewform_draw(&page, d, entity[0] != '\0' ? stored_name : NULL) != 0 ||
        (entity[0] != '\0' && preview_inputs(&page, def, body, body_len) != 0) ||
        page_str(&page, SAVE_BUTTON "</form>") != 0) {
      goto fail;
    }
  } else {
    if (read_only_note(c, &page, def) != 0 || page_str(&page, "<fieldset disabled>") != 0 ||
        gdefweb_viewform_draw(&page, d, stored_name) != 0 || page_str(&page, "</fieldset>") != 0) {
      goto fail;
    }
  }
  if (entity[0] != '\0') {
    char loc[VIEWS_NAME_MAX + 8];
    snprintf(loc, sizeof loc, "/v/%s", stored_name);
    if (page_str(&page, "<p><a href=\"") != 0 || page_esc(&page, loc, strlen(loc)) != 0 ||
        page_str(&page, "\">The public page of this view</a></p>") != 0) {
      goto fail;
    }
    /* A view shown read-only has no form of its own to preview from. */
    if (!editable &&
        (page_str(&page, "<form method=\"post\" action=\"" VIEWS_BASE "/") != 0 ||
            page_esc(&page, stored_name, strlen(stored_name)) != 0 ||
            page_str(&page, "\">") != 0 || hidden_token(c, &page, "view-save", target) != 0 ||
            preview_inputs(&page, def, body, body_len) != 0 ||
            page_str(&page, "</form>") != 0)) {
      goto fail;
    }
    if (with_preview && def != NULL && preview_section(c, &page, entity, def, body, body_len) != 0) {
      goto fail;
    }
    if (page_str(&page, "<form method=\"post\" action=\"" VIEWS_BASE "/") != 0 ||
        page_esc(&page, stored_name, strlen(stored_name)) != 0 || page_str(&page, "\">") != 0 ||
        hidden_token(c, &page, "view-delete", target) != 0 ||
        page_str(&page, "<p><label>To delete this view type its name: <input type=\"text\" "
                        "name=\"confirm\"></label> <button type=\"submit\" name=\"do\" "
                        "value=\"delete\">Delete</button></p></form>") != 0) {
      goto fail;
    }
  }
  if (gdefweb_viewhelp_draw(&page, c->catalog, c->alloc, gdefweb_viewform_type(d)) != 0) {
    goto fail;
  }
  gdefweb_viewform_destroy(kept);
  return take_page(&page, out);
fail:
  gdefweb_viewform_destroy(kept);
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
      page_str(&page, "<p><a href=\"" VIEWS_BASE "/" VIEWS_NEW "\">New view</a></p>") != 0) {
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

/* Apply @p cs: 0, 1 with the core's words in @p why, or -1. With @p confirm, the
 * lines an editor was shown and sent back, those are what is confirmed, so the
 * core refuses a change that has become another one since. */
static int apply_changeset(struct Ctx * c, GDEFCORE_Changeset * cs, const char * confirm,
    size_t confirm_n, char * why, size_t why_cap) {
  int risk = 0;
  GDEFCORE_Result r = GDEFCORE_OK;
  if (confirm != NULL) {
    r = gdefcore_changeset_apply(cs, confirm, confirm_n);
  } else {
    r = gdefcore_changeset_rate(cs, &risk);
    if (r == GDEFCORE_OK && risk == GDEFCORE_RISK_HIGH) {
      /* The core's own text: nothing of it is for a person to read first. */
      char * own = NULL;
      size_t n = 0;
      r = gdefcore_changeset_confirmation(cs, &own, &n);
      if (r == GDEFCORE_OK) {
        r = gdefcore_changeset_apply(cs, own, n);
        gdefcore_text_free(c->catalog, own);
      }
    } else if (r == GDEFCORE_OK) {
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
  return r == GDEFCORE_OK ? 0 : (r == GDEFCORE_ERR_OOM ? -1 : 1);
}

/* The page of a post the form has no place for: nothing of it is used, so
 * nothing of it is drawn back. */
static int refused_page(struct Ctx * c, const char * route_name, const char * why,
    struct GDEFWEB_Admin_Reply * out) {
  struct Page page;
  memset(&page, 0, sizeof page);
  page.alloc = c->alloc;
  if (page_begin(&page, "Not saved") != 0 ||
      page_str(&page, "<h1>Not saved</h1><p class=\"notice\" role=\"alert\">Not saved: ") != 0 ||
      page_esc(&page, why, strlen(why)) != 0 ||
      page_str(&page, ". Nothing was changed.</p><p><a href=\"" VIEWS_BASE "/") != 0 ||
      page_esc(&page, route_name, strlen(route_name)) != 0 ||
      page_str(&page, "\">Back to the form</a></p>") != 0) {
    page_free(&page);
    return -1;
  }
  return take_page(&page, out);
}

/* Stage and apply @p def, as the view now called @p old_name or, when that is
 * NULL, as a new one: 0, 1 with the core's words in @p why, or -1. One that
 * turns checks off is applied only when @p shown is the confirmation the core
 * gives for it now and @p typed is its name; else nothing is applied, the
 * answer is 2, and @p out_lines receives that text, to be freed with
 * gdefcore_text_free(), with why it was not taken in @p out_notice. */
static int store(struct Ctx * c, const char * old_name, const GDEFCORE_ViewDef * def,
    const char * shown, const char * typed, char ** out_lines, const char ** out_notice, char * why,
    size_t why_cap) {
  GDEFCORE_Changeset * cs = NULL;
  size_t who_n = 0;
  const char * who = gdefcore_request_principal(c->request, &who_n);
  GDEFCORE_Result r;
  int rc;
  if (gdefcore_changeset_prepare(c->catalog, who, who_n, &cs) != GDEFCORE_OK) {
    return -1;
  }
  gdefcore_changeset_set_request(cs, c->request);
  /* An edit keeps the view's entity, under the same name or another. */
  r = old_name != NULL ? gdefcore_viewdef_rename(cs, old_name, strlen(old_name), def)
                       : gdefcore_viewdef_stage(cs, def);
  if (r == GDEFCORE_OK && checks_off(def)) {
    char * lines = NULL;
    size_t n = 0;
    if (gdefcore_changeset_confirmation(cs, &lines, &n) != GDEFCORE_OK) {
      rc = -1;
    } else {
      const int same_lines = strlen(shown) == n && memcmp(shown, lines, n) == 0;
      const int named = strlen(typed) == def->name_len &&
                        memcmp(typed, def->name, def->name_len) == 0;
      if (same_lines && named) {
        rc = apply_changeset(c, cs, lines, n, why, why_cap);
        gdefcore_text_free(c->catalog, lines);
      } else {
        *out_notice =
            shown[0] == '\0' ? "Not saved yet: this turns access checks off. Read what it does, "
                               "type the view's name and press Save."
            : !same_lines ? "Not saved: what this does is not what was shown. Read it again, "
                            "type the view's name and press Save."
                          : "Not saved: the view's name was not typed. Nothing was changed.";
        *out_lines = lines;
        rc = 2;
      }
    }
  } else if (r == GDEFCORE_OK) {
    rc = apply_changeset(c, cs, NULL, 0, why, why_cap);
  } else {
    size_t n = 0;
    const char * text = gdefcore_changeset_refusal(cs, &n);
    if (text != NULL && n > 0) {
      snprintf(why, why_cap, "%.*s", (int)n, text);
    }
    rc = r == GDEFCORE_ERR_OOM ? -1 : 1;
  }
  gdefcore_changeset_destroy(cs);
  return rc;
}

static const char kOutOfDate[] =
    "Not saved: the form was out of date. Nothing was changed. Compare with the stored view "
    "before saving.";
static const char kGone[] =
    "Not saved: this view was renamed or deleted while you were editing. Nothing was saved.";

/* A post of the form of a view whose name no view has now. What was typed is
 * given back to one whose token says they were editing a view; anyone else is
 * answered as for a page that is not there. */
static int gone_post(struct Ctx * c, const char * action, const char * body, size_t body_len,
    struct GDEFWEB_Admin_Reply * out) {
  struct ViewForm * d;
  char target[GDEFCORE_PUBLIC_ID_LEN + 1];
  char principal[GDEFCORE_PUBLIC_ID_LEN + 1];
  const char * refused = NULL;
  const char * unsavable = NULL;
  int result = -1;
  if (!principal_id(c, principal) ||
      !token_for(c, body, body_len, "view-save", target, NULL, NULL) ||
      strncmp(target, principal, GDEFCORE_PUBLIC_ID_LEN) == 0) {
    return unknown_admin("POST", out);
  }
  d = gdefweb_viewform_create(c->alloc);
  if (d != NULL &&
      gdefweb_viewform_from_body(d, body, body_len, action, &refused, &unsavable) == 0) {
    result = refused != NULL ? unknown_admin("POST", out) : unsaved_page(c, d, "", kGone, out);
  }
  gdefweb_viewform_destroy(d);
  return result;
}

/* A post of the view's form: Save, Preview, or a row button named by
 * @p action. */
static int form_post(struct Ctx * c, const char * entity, const char * route_name,
    const char * action, const char * body, size_t body_len,
    struct GDEFWEB_Admin_Reply * out) {
  struct ViewForm * d = NULL;
  GDEFCORE_ViewDef * stored = NULL;
  const GDEFCORE_ViewDef * built;
  char target[GDEFCORE_PUBLIC_ID_LEN + 1];
  char principal[GDEFCORE_PUBLIC_ID_LEN + 1];
  char own[GDEFCORE_PUBLIC_ID_LEN + 1];
  char why[512];
  char * token = NULL;
  const char * reason = NULL;
  const char * notice = NULL;
  const char * refused = NULL;
  const char * unsavable = NULL;
  char * lines = NULL;
  const int save = strcmp(action, "save") == 0;
  const int preview = strcmp(action, "preview") == 0;
  uint64_t base = 0;
  int editable = 1;
  int renamed = 0;
  int valid = 0;
  int result = -1;
  int rc;
  why[0] = '\0';
  if (!principal_id(c, principal)) {
    return unknown_admin("POST", out);
  }
  if (entity[0] != '\0') {
    if (gdefcore_viewdef_get(c->catalog, route_name, strlen(route_name), &stored) !=
        GDEFCORE_OK) {
      return unknown_admin("POST", out);
    }
    editable = expressible(c, stored);
    if (editable < 0) {
      goto done;
    }
  }
  /* The token before any row is read. */
  valid = token_for(c, body, body_len, "view-save", target, &base, &token);
  d = gdefweb_viewform_create(c->alloc);
  if (d == NULL || gdefweb_viewform_from_body(d, body, body_len, action, &refused,
                       &unsavable) != 0) {
    goto done;
  }
  if (refused != NULL) {
    result = refused_page(c, entity[0] != '\0' ? route_name : VIEWS_NEW, refused, out);
    goto done;
  }
  if (gdefweb_viewform_bind(d, c->catalog, 0) != 0) {
    goto done;
  }
  if (!valid ||
      strncmp(target, entity[0] != '\0' ? entity : principal, GDEFCORE_PUBLIC_ID_LEN) != 0) {
    /* A good token for another view: the one it was signed for is not under
     * this name any more. */
    result = valid && entity[0] != '\0'
                 ? unsaved_page(c, d, "", kGone, out)
                 : unsaved_page(c, d, entity[0] != '\0' ? route_name : VIEWS_NEW, kOutOfDate, out);
    goto done;
  }
  if (!save) {
    /* A row button draws the form again, and Preview the saved view: neither
     * stores anything. */
  } else if (!editable) {
    notice = "Not saved: this view is read-only here. Nothing was changed.";
  } else if (entity[0] != '\0' && !base_matches(c->catalog, entity, base)) {
    notice = "Not saved: this was changed while you were editing. Nothing was changed.";
  } else if (entity[0] == '\0' && view_entity(c, gdefweb_viewform_name(d), own)) {
    reason = "a view of that name exists already; open it to change it";
  } else {
    reason = unsavable;
    renamed = entity[0] != '\0' && strcmp(gdefweb_viewform_name(d), route_name) != 0;
    if (reason == NULL && renamed && strcmp(gdefweb_viewform_old_name(d), route_name) != 0) {
      reason = "to rename the view, type its present name in the box for that";
    }
  }
  if (save && reason == NULL && notice == NULL) {
    built = gdefweb_viewform_def(d);
    rc = store(c, entity[0] != '\0' ? route_name : NULL, built,
        gdefweb_viewform_confirm_lines(d), gdefweb_viewform_confirm_name(d), &lines, &notice,
        why, sizeof why);
    if (rc < 0) {
      goto done;
    }
    if (rc == 1) {
      reason = why[0] != '\0' ? why : "the view could not be saved";
    }
  }
  if (!save || reason != NULL || notice != NULL) {
    /* A redraw offers each parameter of a named filter that is not bound. */
    if (d != NULL && gdefweb_viewform_bind(d, c->catalog, 1) != 0) {
      goto done;
    }
    result = form_page(c, d, entity, route_name, stored, valid ? token : NULL, reason, notice,
        lines, preview, body, body_len, out);
    goto done;
  }
  say(c->catalog, c->request, GDEFCORE_MESSAGE_STATUS, "Saved.");
  {
    char loc[VIEWS_NAME_MAX + sizeof VIEWS_BASE + 4];
    /* The core took the name, so it is one a path can hold. */
    snprintf(loc, sizeof loc, VIEWS_BASE "/%.*s", VIEWS_NAME_MAX, gdefweb_viewform_name(d));
    result = redirect_to(out, loc);
  }
done:
  if (token != NULL) {
    wipe(token, strlen(token));
  }
  free(token);
  gdefcore_text_free(c->catalog, lines);
  gdefweb_viewform_destroy(d);
  gdefcore_viewdef_def_free(stored);
  return result;
}

static int delete_post(struct Ctx * c, const char * entity, const char * name,
    const GDEFCORE_ViewDef * def, const char * body, size_t body_len,
    struct GDEFWEB_Admin_Reply * out) {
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
  if (!token_for(c, body, body_len, "view-delete", target, &base, NULL) ||
      strncmp(target, entity, GDEFCORE_PUBLIC_ID_LEN) != 0 ||
      !base_matches(c->catalog, entity, base)) {
    return form_page(c, NULL, entity, name, def, NULL, NULL,
        "Not deleted: the form was out of date. Nothing was changed.", NULL, 0, NULL, 0, out);
  }
  body_text(body, body_len, "confirm", typed, sizeof typed, &unfit);
  if (unfit || strcmp(typed, name) != 0) {
    return form_page(c, NULL, entity, name, def, NULL, NULL,
        "Not deleted: the name typed does not match. Nothing was changed.", NULL, 0, NULL, 0, out);
  }
  who = gdefcore_request_principal(c->request, &who_n);
  if (gdefcore_changeset_prepare(c->catalog, who, who_n, &cs) != GDEFCORE_OK) {
    return -1;
  }
  gdefcore_changeset_set_request(cs, c->request);
  rc = gdefcore_viewdef_delete(cs, name, strlen(name)) == GDEFCORE_OK
           ? apply_changeset(c, cs, NULL, 0, why, sizeof why)
           : 1;
  gdefcore_changeset_destroy(cs);
  if (rc < 0) {
    return -1;
  }
  say(c->catalog, c->request, rc == 0 ? GDEFCORE_MESSAGE_STATUS : GDEFCORE_MESSAGE_ERROR,
      rc == 0 ? "Deleted." : "Not deleted.");
  return redirect_to(out, VIEWS_BASE);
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
  /* Asked before the segment is checked as a name, which it cannot be. */
  const int is_new = strcmp(seg, VIEWS_NEW) == 0;
  if (!is_new && !name_segment_ok(seg, strlen(seg))) {
    return unknown_admin(method, out);
  }
  snprintf(name, sizeof name, "%s", seg);
  {
    GDEFCORE_ViewDef * def = NULL;
    char action[32];
    int unfit = 0;
    int posted_form;
    int rc;
    action[0] = '\0';
    if (!is_get) {
      if (strcmp(method, "POST") != 0) {
        return unknown_admin(method, out);
      }
      body_text(body, body_len, "do", action, sizeof action, &unfit);
    }
    posted_form = !unfit && (strcmp(action, "save") == 0 || gdefweb_viewform_row_action(action) ||
                                (!is_new && strcmp(action, "preview") == 0));
    if (!is_new && !view_entity(&c, name, entity)) {
      /* Renamed or deleted since its form was drawn? */
      return posted_form ? gone_post(&c, action, body, body_len, out)
                         : unknown_admin(method, out);
    }
    if (is_new) {
      if (is_get) {
        return form_page(&c, NULL, "", "", NULL, NULL, NULL, NULL, NULL, 0, NULL, 0, out);
      }
      return posted_form ? form_post(&c, "", "", action, body, body_len, out)
                         : unknown_admin(method, out);
    }
    if (posted_form) {
      return form_post(&c, entity, name, action, body, body_len, out);
    }
    if (!is_get && strcmp(action, "delete") != 0) {
      return unknown_admin(method, out);
    }
    if (gdefcore_viewdef_get(catalog, name, strlen(name), &def) != GDEFCORE_OK) {
      return unknown_admin(method, out);
    }
    if (is_get) {
      rc = form_page(&c, NULL, entity, name, def, NULL, NULL, NULL, NULL, 0, NULL, 0, out);
    } else {
      rc = delete_post(&c, entity, name, def, body, body_len, out);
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
               run.refusal == GDEFCORE_VIEWRUN_TEMPLATE_FAILED ||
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

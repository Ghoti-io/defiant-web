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
 * Views in the browser (web content admin story 5), through the real server:
 * the editor under /admin/views, a view's public page under /v/<name>, the
 * permission that decides who may write a view, and what a hostile value does
 * in each. The types are defined by the test and named nowhere in the library.
 */

#include "edge_fixture.h"

#include <ghoti.io/defiant-core/entity.h>
#include <ghoti.io/defiant-core/negotiate.h>
#include <ghoti.io/defiant-core/settings.h>
#include <ghoti.io/defiant-core/subject.h>
#include <ghoti.io/defiant-core/viewdef.h>
#include <ghoti.io/defiant-storage/value.h>

#include <algorithm>
#include <map>

/* src/viewform.h, for the read-only page alone. */
extern "C" {
#include "../src/viewform.h"
}

namespace {

std::string Enc(const std::string & in) {
  std::string out;
  for (unsigned char c : in) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
        c == '-' || c == '_' || c == '.') {
      out += (char)c;
    } else {
      char buf[4];
      snprintf(buf, sizeof buf, "%%%02X", c);
      out += buf;
    }
  }
  return out;
}

const char kType[] = "site.recipe";

/* An allocator that looks in every block given back for a text that must not
 * be left there. It keeps each block's size in front of it. */
struct Looking {
  const char * text = "";
  size_t freed = 0;
  size_t left = 0;

  static void * Malloc(void * self, size_t n) {
    (void)self;
    char * p = (char *)malloc(n + 16);
    if (p == NULL) {
      return NULL;
    }
    memcpy(p, &n, sizeof n);
    return p + 16;
  }

  static void * Calloc(void * self, size_t count, size_t size) {
    if (size != 0 && count > (size_t)-1 / size) {
      return NULL;
    }
    void * p = Malloc(self, count * size);
    if (p != NULL) {
      memset(p, 0, count * size);
    }
    return p;
  }

  static void Free(void * self, void * p) {
    Looking * me = static_cast<Looking *>(self);
    if (p == NULL) {
      return;
    }
    char * block = (char *)p - 16;
    size_t n = 0;
    memcpy(&n, block, sizeof n);
    me->freed++;
    me->left += std::string((const char *)p, n).find(me->text) != std::string::npos;
    free(block);
  }

  static void * Realloc(void * self, void * p, size_t n) {
    void * next = Malloc(self, n);
    if (next != NULL && p != NULL) {
      size_t had = 0;
      memcpy(&had, (char *)p - 16, sizeof had);
      memcpy(next, p, had < n ? had : n);
      Free(self, p);
    }
    return next;
  }
};

/* The C library's allocator, which can be told to refuse. What it gives is
 * freed by whoever shares that allocator, as a key store's caller does. */
struct Refusing {
  static bool & fail() {
    static bool on = false;
    return on;
  }
  static void * Malloc(void *, size_t n) {
    return fail() ? NULL : malloc(n);
  }
  static void * Calloc(void *, size_t count, size_t size) {
    return fail() ? NULL : calloc(count, size);
  }
  static void * Realloc(void *, void * p, size_t n) {
    return fail() ? NULL : realloc(p, n);
  }
  static void Free(void *, void * p) {
    free(p);
  }
};
const char kHostile[] = "<script>alert(1)</script>\"><img src=x onerror=1>";

#define VIEWS_STR2(x) #x
#define VIEWS_STR(x) VIEWS_STR2(x)

/* The module `extra`: one named path, from a recipe to the reviews of it. */
const GDEFCORE_Module_Manifest * ExtraModule(void) {
  static const char kCore[] = VIEWS_STR(GHOTIIO_DEFCORE_NAME);
  static GDEFCORE_Module_Manifest m;
  static GDEFCORE_Module_Hop hop;
  static GDEFCORE_Module_Path path;
  memset(&m, 0, sizeof m);
  memset(&hop, 0, sizeof hop);
  memset(&path, 0, sizeof path);
  hop.size = sizeof hop;
  hop.kind = GDEFCORE_HOP_REVERSE;
  hop.type = "site.review";
  hop.type_len = 11;
  hop.field = "about";
  hop.field_len = 5;
  path.size = sizeof path;
  path.name = "extra.reviews";
  path.name_len = 13;
  path.type = kType;
  path.type_len = strlen(kType);
  path.hops = &hop;
  path.nhops = 1;
  m.size = sizeof m;
  m.core_token = kCore;
  m.core_token_len = strlen(kCore);
  m.name = "extra";
  m.name_len = 5;
  m.schema_version = 1;
  m.paths = &path;
  m.npaths = 1;
  return &m;
}

/* The module `pick`: named filters over recipes, of two parameters, of one of
 * them, and of as many as a filter declares. */
const GDEFCORE_Module_Manifest * PickModule(void) {
  static const char kCore[] = VIEWS_STR(GHOTIIO_DEFCORE_NAME);
  static const char kOnly[] = "(and (= field.course $course) (!= field.title $not))";
  static const char kCourse[] = "(= field.course $course)";
  static GDEFCORE_Module_Manifest m;
  static GDEFCORE_Module_Filter filters[3];
  static GDEFCORE_Module_Filter_Param two[2];
  static GDEFCORE_Module_Filter_Param wide[GDEFCORE_MODULE_FILTER_PARAMS_MAX];
  static char names[GDEFCORE_MODULE_FILTER_PARAMS_MAX][2];
  static std::string any;
  memset(&m, 0, sizeof m);
  memset(filters, 0, sizeof filters);
  auto param = [](GDEFCORE_Module_Filter_Param * p, const char * name) {
    memset(p, 0, sizeof *p);
    p->size = sizeof *p;
    p->name = name;
    p->name_len = strlen(name);
    p->type = GDEFSTOR_FIELD_TEXT;
  };
  param(&two[0], "course");
  param(&two[1], "not");
  any = "(and";
  for (int i = 0; i < GDEFCORE_MODULE_FILTER_PARAMS_MAX; i++) {
    names[i][0] = (char)('a' + i);
    names[i][1] = '\0';
    param(&wide[i], names[i]);
    any += std::string(" (!= field.title $") + names[i] + ")";
  }
  any += ")";
  auto filter = [](GDEFCORE_Module_Filter * f, const char * name,
      const GDEFCORE_Module_Filter_Param * params, size_t n, const char * condition) {
    f->size = sizeof *f;
    f->name = name;
    f->name_len = strlen(name);
    f->type = kType;
    f->type_len = strlen(kType);
    f->params = params;
    f->nparams = n;
    f->condition = condition;
    f->condition_len = strlen(condition);
  };
  filter(&filters[0], "pick.only", two, 2, kOnly);
  filter(&filters[1], "pick.course", two, 1, kCourse);
  filter(&filters[2], "pick.wide", wide, GDEFCORE_MODULE_FILTER_PARAMS_MAX, any.c_str());
  m.size = sizeof m;
  m.core_token = kCore;
  m.core_token_len = strlen(kCore);
  m.name = "pick";
  m.name_len = 4;
  m.schema_version = 1;
  m.filters = filters;
  m.nfilters = 3;
  return &m;
}

/* The module `help`: named paths of each kind of hop, one given by a provider,
 * named filters, and the relation one path crosses. */
struct HelpModule {
  GDEFCORE_Module_Relation_Column columns[2];
  GDEFCORE_Module_Relation relation;
  GDEFCORE_Module_Hop hops[5];
  GDEFCORE_Module_Path paths[4];
  GDEFCORE_Module_Path given;
  GDEFCORE_Module_Filter_Param params[2];
  GDEFCORE_Module_Filter filters[3];
  GDEFCORE_Module_Path_Provider provider;
  GDEFCORE_Module_Service service;
  GDEFCORE_Module_Manifest manifest;
};

void Path(GDEFCORE_Module_Path * p, const char * name, GDEFCORE_Module_Hop * hop, int kind,
    const char * type, const char * field) {
  memset(hop, 0, sizeof *hop);
  hop->size = sizeof *hop;
  hop->kind = kind;
  if (type != NULL) {
    hop->type = type;
    hop->type_len = strlen(type);
  }
  if (field != NULL) {
    hop->field = field;
    hop->field_len = strlen(field);
  }
  memset(p, 0, sizeof *p);
  p->size = sizeof *p;
  p->name = name;
  p->name_len = strlen(name);
  p->type = "site.dish";
  p->type_len = 9;
  p->hops = hop;
  p->nhops = 1;
}

GDEFCORE_Result HelpGet(GDEFCORE_Catalog *, const char * name, size_t name_len,
    GDEFCORE_Module_Path_Emit_Fn emit, void * ctx, void * user) {
  HelpModule * m = static_cast<HelpModule *>(user);
  return std::string(name, name_len) == "help.given" ? emit(ctx, &m->given) : GDEFCORE_OK;
}

GDEFCORE_Result HelpEach(GDEFCORE_Catalog *, GDEFCORE_Module_Path_Emit_Fn emit, void * ctx,
    void * user) {
  return emit(ctx, &static_cast<HelpModule *>(user)->given);
}

const GDEFCORE_Module_Manifest * HelpManifest(void) {
  static const char kCore[] = VIEWS_STR(GHOTIIO_DEFCORE_NAME);
  static const char * const kDish[] = {"site.dish"};
  static const char * const kReview[] = {"site.review"};
  static const size_t kDishLen[] = {9};
  static const size_t kReviewLen[] = {11};
  static HelpModule h;
  memset(&h, 0, sizeof h);
  auto column = [](GDEFCORE_Module_Relation_Column * c, const char * name,
      const char * const * targets, const size_t * lens) {
    c->size = sizeof *c;
    c->name = name;
    c->name_len = strlen(name);
    c->kind = GDEFCORE_RELATION_ENTITY;
    c->targets = targets;
    c->target_lens = lens;
    c->target_count = 1;
  };
  column(&h.columns[0], "dish", kDish, kDishLen);
  column(&h.columns[1], "review", kReview, kReviewLen);
  h.relation.size = sizeof h.relation;
  h.relation.name = "help.pairs";
  h.relation.name_len = 10;
  h.relation.columns = h.columns;
  h.relation.ncolumns = 2;
  Path(&h.paths[0], "help.paired", &h.hops[0], GDEFCORE_HOP_RELATION, NULL, NULL);
  h.hops[0].relation = "help.pairs";
  h.hops[0].relation_len = 10;
  h.hops[0].near = "dish";
  h.hops[0].near_len = 4;
  h.hops[0].far = "review";
  h.hops[0].far_len = 6;
  Path(&h.paths[1], "help.cook", &h.hops[1], GDEFCORE_HOP_FIELD, NULL, "chef");
  Path(&h.paths[2], "help.rated", &h.hops[2], GDEFCORE_HOP_REVERSE, "site.review", "rated");
  Path(&h.paths[3], "help.reviews", &h.hops[3], GDEFCORE_HOP_REVERSE, "site.review", "about");
  Path(&h.given, "help.given", &h.hops[4], GDEFCORE_HOP_FIELD, NULL, "chef");
  auto filter = [](GDEFCORE_Module_Filter * f, const char * name, const char * type,
      const GDEFCORE_Module_Filter_Param * param, const char * condition) {
    f->size = sizeof *f;
    f->name = name;
    f->name_len = strlen(name);
    f->type = type;
    f->type_len = strlen(type);
    f->params = param;
    f->nparams = 1;
    f->condition = condition;
    f->condition_len = strlen(condition);
  };
  for (int i = 0; i < 2; i++) {
    h.params[i].size = sizeof h.params[i];
    h.params[i].name = i == 0 ? "t" : "s";
    h.params[i].name_len = 1;
    h.params[i].type = GDEFSTOR_FIELD_TEXT;
  }
  filter(&h.filters[0], "help.titled", "site.dish", &h.params[0], "(= field.title $t)");
  filter(&h.filters[1], "help.secret", "site.dish", &h.params[1], "(= field.secret $s)");
  filter(&h.filters[2], "help.chefs", "site.chef", &h.params[0], "(= field.name $t)");
  h.provider.size = sizeof h.provider;
  h.provider.get = HelpGet;
  h.provider.each = HelpEach;
  h.provider.user = &h;
  h.service.size = sizeof h.service;
  h.service.name = "help.paths";
  h.service.name_len = 10;
  h.service.version = GDEFCORE_MODULE_PATH_PROVIDER_VERSION;
  h.service.table = &h.provider;
  h.manifest.size = sizeof h.manifest;
  h.manifest.core_token = kCore;
  h.manifest.core_token_len = strlen(kCore);
  h.manifest.name = "help";
  h.manifest.name_len = 4;
  h.manifest.schema_version = 1;
  h.manifest.relations = &h.relation;
  h.manifest.nrelations = 1;
  h.manifest.paths = h.paths;
  h.manifest.npaths = 4;
  h.manifest.filters = h.filters;
  h.manifest.nfilters = 3;
  h.manifest.services = &h.service;
  h.manifest.nservices = 1;
  h.manifest.path_provider = "help.paths";
  h.manifest.path_provider_len = 10;
  return &h.manifest;
}

GDEFCORE_Result GuardNoAnswer(GDEFCORE_Callback_Call *, GDEFCORE_Request *,
    const GDEFCORE_Callback_Question *, GDEFCORE_Callback_Answer *, void *) {
  return GDEFCORE_OK;
}

/* The module `guard`: an access callback on a field of each type, which
 * governs it. */
const GDEFCORE_Module_Manifest * GuardManifest(void) {
  static const char kCore[] = VIEWS_STR(GHOTIIO_DEFCORE_NAME);
  struct One {
    const char * label, * type, * field, * name, * service;
  };
  static const One kOnes[4] = {
      {"guard.secret", "site.dish", "secret", "secret", "guard.cb.secret"},
      {"guard.private", "site.dish", "private", "private", "guard.cb.private"},
      {"guard.pin", "site.chef", "pin", "pin", "guard.cb.pin"},
      {"guard.rated", "site.review", "rated", "rated", "guard.cb.rated"}};
  static GDEFCORE_Module_Access_Callback table;
  static GDEFCORE_Module_Service services[4];
  static GDEFCORE_Module_Perm perms[4];
  static GDEFCORE_Module_Callback callbacks[4];
  static GDEFCORE_Module_Manifest m;
  memset(&m, 0, sizeof m);
  memset(services, 0, sizeof services);
  memset(perms, 0, sizeof perms);
  memset(callbacks, 0, sizeof callbacks);
  table.size = sizeof table;
  table.fn = GuardNoAnswer;
  table.user = NULL;
  for (int i = 0; i < 4; i++) {
    const One & one = kOnes[i];
    services[i].size = sizeof services[i];
    services[i].name = one.service;
    services[i].name_len = strlen(one.service);
    services[i].version = GDEFCORE_MODULE_ACCESS_CALLBACK_VERSION;
    services[i].table = &table;
    perms[i].size = sizeof perms[i];
    perms[i].label = one.label;
    perms[i].label_len = strlen(one.label);
    perms[i].action = "read";
    perms[i].action_len = 4;
    perms[i].condition = GDEFCORE_ACCESS_ANY;
    perms[i].type_name = one.type;
    perms[i].type_name_len = strlen(one.type);
    perms[i].field = one.field;
    perms[i].field_len = strlen(one.field);
    callbacks[i].size = sizeof callbacks[i];
    callbacks[i].name = one.name;
    callbacks[i].name_len = strlen(one.name);
    callbacks[i].scope = GDEFCORE_CALLBACK_FIELD;
    callbacks[i].permission = one.label;
    callbacks[i].permission_len = strlen(one.label);
    callbacks[i].type_name = one.type;
    callbacks[i].type_name_len = strlen(one.type);
    callbacks[i].field = one.field;
    callbacks[i].field_len = strlen(one.field);
    callbacks[i].service = one.service;
    callbacks[i].service_len = strlen(one.service);
    callbacks[i].fuel = 100;
    callbacks[i].timeout_ms = 500;
    callbacks[i].cache = GDEFCORE_CALLBACK_CACHE_TOKEN;
  }
  m.size = sizeof m;
  m.core_token = kCore;
  m.core_token_len = strlen(kCore);
  m.name = "guard";
  m.name_len = 5;
  m.schema_version = 1;
  m.services = services;
  m.nservices = 4;
  m.perms = perms;
  m.nperms = 4;
  m.callbacks = callbacks;
  m.ncallbacks = 4;
  return &m;
}

/* ---- a drawn form, submitted as a browser would ------------------------- */

using Fields = std::vector<std::pair<std::string, std::string>>;

void Replace(std::string & in, const std::string & from, const std::string & to) {
  for (size_t at = in.find(from); at != std::string::npos; at = in.find(from, at + to.size())) {
    in.replace(at, from.size(), to);
  }
}

std::string Unesc(std::string in) {
  Replace(in, "&lt;", "<");
  Replace(in, "&gt;", ">");
  Replace(in, "&quot;", "\"");
  Replace(in, "&amp;", "&");
  return in;
}

std::string Attr(const std::string & tag, const char * name) {
  const std::string needle = std::string(" ") + name + "=\"";
  const size_t at = tag.find(needle);
  if (at == std::string::npos) {
    return std::string();
  }
  const size_t from = at + needle.size();
  return Unesc(tag.substr(from, tag.find('"', from) - from));
}

bool Flag(const std::string & tag, const char * name) {
  const std::string needle = std::string(" ") + name;
  const size_t at = tag.rfind(needle);
  return at != std::string::npos &&
         (at + needle.size() == tag.size() || tag[at + needle.size()] == ' ');
}

/* The successful controls of the form of @p page that has the button @p button,
 * with @p set typed over them. */
struct Submitted {
  bool found = false;
  std::string action;
  Fields pairs;
  std::vector<std::string> missing; /* names of @p set the form has no control for */
};

Submitted Submit(const std::string & page, const std::string & button, const Fields & set = {}) {
  Submitted out;
  const size_t at = page.find("name=\"do\" value=\"" + button + "\"");
  if (at == std::string::npos) {
    return out;
  }
  const size_t start = page.rfind("<form", at);
  const std::string form = page.substr(start, page.find("</form>", at) - start);
  out.found = true;
  out.action = Attr(form.substr(0, form.find('>')), "action");
  std::map<std::string, std::string> typed(set.begin(), set.end());
  std::vector<std::string> seen;
  auto take = [&](const std::string & name, std::string value, bool area) {
    seen.push_back(name);
    if (typed.count(name)) {
      value = typed[name];
    }
    Replace(value, "\r\n", "\n");
    if (area) {
      Replace(value, "\n", "\r\n");
    } else {
      Replace(value, "\n", "");
    }
    out.pairs.push_back({name, value});
  };
  for (size_t i = form.find('<', 1); i != std::string::npos; i = form.find('<', i + 1)) {
    const size_t end = form.find('>', i);
    const std::string tag = form.substr(i, end - i);
    if (tag.compare(0, 7, "<input ") == 0) {
      const std::string name = Attr(tag, "name");
      if (Attr(tag, "type") == "checkbox") {
        const bool on = typed.count(name) ? !typed[name].empty() : Flag(tag, "checked");
        seen.push_back(name);
        if (on) {
          out.pairs.push_back({name, "1"});
        }
      } else {
        /* A hidden value keeps its line breaks, which are posted as CR LF. */
        take(name, Attr(tag, "value"), Attr(tag, "type") == "hidden");
      }
    } else if (tag.compare(0, 10, "<textarea ") == 0) {
      std::string value = form.substr(end + 1, form.find("</textarea>", end) - end - 1);
      /* The parser drops the line break that follows the tag. */
      if (!value.empty() && value[0] == '\n') {
        value.erase(0, 1);
      }
      take(Attr(tag, "name"), Unesc(value), true);
    } else if (tag.compare(0, 8, "<select ") == 0) {
      const std::string options = form.substr(end + 1, form.find("</select>", end) - end - 1);
      std::string chosen;
      bool first = true;
      for (size_t o = options.find("<option "); o != std::string::npos;
           o = options.find("<option ", o + 1)) {
        const std::string option = options.substr(o, options.find('>', o) - o);
        if (first || Flag(option, "selected")) {
          chosen = Attr(option, "value");
          first = false;
        }
      }
      take(Attr(tag, "name"), chosen, false);
    }
  }
  out.pairs.push_back({"do", button});
  for (const auto & one : set) {
    if (std::find(seen.begin(), seen.end(), one.first) == seen.end()) {
      out.missing.push_back(one.first);
    }
  }
  return out;
}

std::string Body(const Fields & pairs) {
  std::string out;
  for (const auto & one : pairs) {
    out += (out.empty() ? "" : "&") + Enc(one.first) + "=" + Enc(one.second);
  }
  return out;
}

class ViewsAdmin : public Edge {
 protected:
  char id_[GDEFCORE_PUBLIC_ID_LEN + 1];
  std::string ada_;

  bool HasKeys() const override { return true; }

  GDEFCORE_Catalog * Catalog() {
    GDEFCORE_Catalog * catalog = NULL;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_inst_catalog_open(inst_, id_, strlen(id_), &catalog));
    if (host_ != NULL) {
      gdefcore_catalog_bind_host(catalog, host_);
    }
    return catalog;
  }

  /* Enable or disable an installed module. */
  void Module(const char * name, bool on) {
    GDEFCORE_Catalog * catalog = Catalog();
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK, on ? gdefcore_module_enable(host_, cs, name, strlen(name))
                              : gdefcore_module_disable(host_, cs, name, strlen(name)));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, name, strlen(name)));
    gdefcore_changeset_destroy(cs);
    gdefcore_catalog_destroy(catalog);
  }

  void UsePick() {
    UseHost();
    ASSERT_EQ(GDEFCORE_OK, gdefcore_module_install_guest(host_, PickModule));
    Module("pick", true);
  }

  /* A published recipe with several notes, made as the system. */
  void Noted(const std::string & title, const std::vector<std::string> & notes) {
    GDEFCORE_Catalog * catalog = Catalog();
    char id[GDEFCORE_PUBLIC_ID_LEN + 1] = "";
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_create(catalog, kType, strlen(kType), id, NULL));
    std::vector<const char *> texts;
    std::vector<size_t> lens;
    for (const std::string & one : notes) {
      texts.push_back(one.data());
      lens.push_back(one.size());
    }
    const char * name = title.data();
    const size_t name_len = title.size();
    GDEFCORE_Value values[2];
    memset(values, 0, sizeof values);
    values[0].size = values[1].size = sizeof values[0];
    values[0].field = "title";
    values[0].field_len = 5;
    values[0].texts = &name;
    values[0].text_lens = &name_len;
    values[0].count = 1;
    values[1].field = "notes";
    values[1].field_len = 5;
    values[1].texts = texts.data();
    values[1].text_lens = lens.data();
    values[1].count = texts.size();
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_save(cs, id, strlen(id), "en", 2, values, 2));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
    gdefcore_changeset_destroy(cs);
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_publish(cs, id, strlen(id)));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
    gdefcore_changeset_destroy(cs);
    gdefcore_catalog_destroy(catalog);
  }

  static GDEFCORE_Field Field(const char * name, int required, int many) {
    GDEFCORE_Field f;
    memset(&f, 0, sizeof f);
    f.size = sizeof f;
    f.name = name;
    f.name_len = strlen(name);
    f.required = required;
    f.many = many;
    return f;
  }

  static void Allow(GDEFCORE_Catalog * catalog, const char * type, const char * action,
      const std::vector<std::string> & roles) {
    const std::string label = std::string(action) + " " + type;
    GDEFCORE_Permission p;
    memset(&p, 0, sizeof p);
    p.size = sizeof p;
    p.label = label.c_str();
    p.label_len = label.size();
    p.module_name = "site";
    p.module_name_len = 4;
    p.action = action;
    p.action_len = strlen(action);
    p.condition = GDEFCORE_ACCESS_ANY;
    p.type_name = type;
    p.type_name_len = strlen(type);
    ASSERT_EQ(GDEFCORE_OK, gdefcore_access_declare(catalog, &p));
    for (const std::string & role : roles) {
      ASSERT_EQ(GDEFCORE_OK,
          gdefcore_access_grant(catalog, role.c_str(), role.size(), label.c_str(),
              label.size(), "core.role", 9));
    }
  }

  void Open() {
    Site(id_);
    GDEFCORE_Catalog * catalog = Catalog();
    GDEFCORE_Field recipe[3] = {Field("title", 1, 0), Field("course", 0, 0), Field("notes", 0, 1)};
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_type_define(catalog, kType, strlen(kType), GDEFCORE_TYPE_CONTENT, recipe, 3));
    for (const char * action : {"create", "read", "update", "delete", "publish"}) {
      Allow(catalog, kType, action, {"admin"});
    }
    /* A program's first start declares and grants this; the fixture leaves it to the test. */
    ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_declare(catalog));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_view_declare_edit(catalog));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_access_grant(catalog, "admin", 5, GDEFCORE_VIEW_EDIT_LABEL,
            strlen(GDEFCORE_VIEW_EDIT_LABEL), "core.role", 9));
    gdefcore_catalog_destroy(catalog);
    ada_ = CookieLine(Login("ada", "secret"));
  }

  /* A signed-in person with the admin area and, if asked, the permission to edit views. */
  std::string Person(const char * name, bool may_edit_views) {
    GDEFCORE_Catalog * catalog = Catalog();
    GDEFCORE_Keyring * keyring = gdefcore_inst_tenant_keyring(inst_, id_, strlen(id_));
    char principal[GDEFCORE_PUBLIC_ID_LEN + 1];
    char account[GDEFCORE_PUBLIC_ID_LEN + 1];
    const std::string role = std::string("role-") + name;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_access_principal_create(catalog, principal));
    EXPECT_EQ(GDEFCORE_OK, gdefcore_access_role_create(catalog, role.c_str(), role.size(), NULL));
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_access_grant(catalog, role.c_str(), role.size(), GDEFCORE_ADMIN_USE_LABEL,
            strlen(GDEFCORE_ADMIN_USE_LABEL), "core.role", 9));
    if (may_edit_views) {
      EXPECT_EQ(GDEFCORE_OK,
          gdefcore_access_grant(catalog, role.c_str(), role.size(), GDEFCORE_VIEW_EDIT_LABEL,
              strlen(GDEFCORE_VIEW_EDIT_LABEL), "core.role", 9));
    }
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_access_principal_add_role(catalog, principal, strlen(principal), role.c_str(),
            role.size()));
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_account_bind(catalog, keyring, root_, sizeof root_, principal, strlen(principal),
            name, strlen(name), "pw-pw-pw", 8, account));
    gdefcore_catalog_destroy(catalog);
    return CookieLine(Login(name, "pw-pw-pw"));
  }

  static bool NotThere(const Reply & r) {
    return r.status == 404 && r.body == "Not found\n";
  }

  static std::string TokenOf(const std::string & page, const char * value) {
    return FormToken(page, (std::string("value=\"") + value + "\"").c_str());
  }

  /* A recipe, made through the content forms. */
  void Recipe(const std::string & title, const std::string & course = "main",
      const std::string & notes = std::string()) {
    Reply list = Get("/admin/content/site.recipe", ada_);
    Reply made = PostRaw("/admin/content/site.recipe", ada_,
        "token=" + TokenOf(list.body, "new") + "&do=new");
    ASSERT_EQ(303, made.status) << list.body;
    const std::string path = HeaderValue(made, "Location");
    Reply form = Get(path.c_str(), ada_);
    Reply saved = PostRaw(path.c_str(), ada_,
        "token=" + TokenOf(form.body, "save") + "&do=publish&title=" + Enc(title) +
            "&course=" + Enc(course) + "&notes=" + Enc(notes));
    ASSERT_EQ(303, saved.status) << saved.body;
  }

  static size_t Count(const std::string & hay, const char * needle) {
    size_t n = 0;
    for (size_t at = hay.find(needle); at != std::string::npos; at = hay.find(needle, at + 1)) {
      n++;
    }
    return n;
  }

  /* Press @p button on the form of @p page, with @p set typed into it. */
  Reply Press(const std::string & page, const std::string & button, const std::string & cookie,
      const Fields & set = {}) {
    const Submitted form = Submit(page, button, set);
    EXPECT_TRUE(form.found) << "no button " << button << " on " << page;
    EXPECT_TRUE(form.missing.empty())
        << "no control " << (form.missing.empty() ? "" : form.missing[0]) << " on " << page;
    return PostRaw(form.action.c_str(), cookie, Body(form.pairs));
  }

  /* Type @p fields into the form at @p path and press Save, first adding the
   * rows it does not draw yet. */
  Reply SaveForm(const std::string & path, const std::string & cookie, Fields fields) {
    Reply page = Get(path.c_str(), cookie);
    for (int i = 0; i < 80; i++) {
      const std::vector<std::string> missing = Submit(page.body, "save", fields).missing;
      if (missing.empty()) {
        return Press(page.body, "save", cookie, fields);
      }
      Fields here;
      Fields later;
      for (const auto & one : fields) {
        const bool absent =
            std::find(missing.begin(), missing.end(), one.first) != missing.end();
        (absent ? later : here).push_back(one);
      }
      const std::string group = later[0].first.substr(0, later[0].first.find_first_of("0123456789"));
      page = Press(page.body, "add-" + group, cookie, here);
      fields = later;
    }
    ADD_FAILURE() << "the form never draws " << fields[0].first;
    return page;
  }

  Reply SaveNew(const std::string & cookie, const Fields & fields) {
    return SaveForm("/admin/views/+new", cookie, fields);
  }

  /* A view of recipes named @p name, and @p more of it. */
  static Fields Of(const std::string & name, const Fields & more = {}) {
    Fields out = {{"name", name}, {"type", "site.recipe"}};
    out.insert(out.end(), more.begin(), more.end());
    return out;
  }

  static Fields Recipes() {
    return Of("recipes", {{"col0_field", "title"}, {"col0_label", "Title"}, {"col1_field", "course"}});
  }

  /* A sort of one key, as the form's only sort. */
  static Fields By(const std::string & path) {
    return {{"sort0_name", "default"}, {"sort0_label", "Default"}, {"sort0_key0_path", path}};
  }

  /* What a browser posts for a view of recipes, after its name, written out
   * for the posts no drawn form makes. */
  static std::string Form(const std::string & rest) {
    return "&type=site.recipe&filter0_condition=%28%3D+state+%22published%22%29"
           "&format=page&limit=25" +
           rest;
  }

  /* The entity of the stored view @p name, and its version. */
  std::string ViewId(const std::string & name) {
    GDEFCORE_Catalog * catalog = Catalog();
    char ** ids = NULL;
    size_t count = 0;
    std::string found;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_entity_ids(catalog, "core.viewdef", 12, &ids, &count));
    for (size_t i = 0; i < count; i++) {
      char ** texts = NULL;
      size_t * lens = NULL;
      size_t n = 0;
      if (gdefcore_entity_values(catalog, NULL, GDEFCORE_VIEW_CURRENT, ids[i], strlen(ids[i]),
              "en", 2, "name", 4, &texts, &lens, &n) == GDEFCORE_OK) {
        if (n > 0 && std::string(texts[0], lens[0]) == name) {
          found = ids[i];
        }
        gdefcore_values_free(catalog, texts, lens, n);
      }
    }
    gdefcore_ids_free(catalog, ids, count);
    gdefcore_catalog_destroy(catalog);
    return found;
  }

  uint64_t Version(const std::string & name) {
    const std::string id = ViewId(name);
    GDEFCORE_Catalog * catalog = Catalog();
    uint64_t version = 0;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_entity_version(catalog, id.data(), id.size(), &version));
    gdefcore_catalog_destroy(catalog);
    return version;
  }

  GDEFCORE_ViewDef * Definition(const std::string & name) {
    GDEFCORE_Catalog * catalog = Catalog();
    GDEFCORE_ViewDef * def = NULL;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_viewdef_get(catalog, name.data(), name.size(), &def)) << name;
    gdefcore_catalog_destroy(catalog);
    return def;
  }

  /* Save the stored view @p name from its form as drawn: it is saved, as a new
   * version, and says what it said. */
  void SavedUnchanged(const std::string & name) {
    const std::string path = "/admin/views/" + name;
    const std::string before = Stored(name);
    ASSERT_FALSE(before.empty()) << name;
    GDEFCORE_ViewDef * was = Definition(name);
    const uint64_t version = Version(name);
    const Reply edit = Get(path.c_str(), ada_);
    ASSERT_TRUE(Has(edit.body, "value=\"save\"")) << name << " is read-only: " << edit.body;
    Reply saved = Press(edit.body, "save", ada_);
    if (was != NULL && ChecksOff(was)) {
      ASSERT_TRUE(Asks(saved)) << name << saved.body;
      EXPECT_EQ(version, Version(name)) << name << ": nothing before it is confirmed";
      saved = Press(saved.body, "save", ada_, {{"confirm_name", name}});
    } else {
      EXPECT_FALSE(Has(saved.body, "confirm_lines")) << name << saved.body;
    }
    ASSERT_EQ(303, saved.status) << name << saved.body;
    EXPECT_NE(version, Version(name)) << name;
    GDEFCORE_ViewDef * is = Definition(name);
    EXPECT_TRUE(was != NULL && is != NULL && gdefcore_viewdef_same(was, is)) << name;
    EXPECT_EQ(before, Stored(name)) << name;
    gdefcore_viewdef_def_free(was);
    gdefcore_viewdef_def_free(is);
  }

  void Stage(const GDEFCORE_ViewDef & def) {
    GDEFCORE_Catalog * catalog = Catalog();
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog, NULL, 0, &cs));
    const GDEFCORE_Result rc = gdefcore_viewdef_stage(cs, &def);
    size_t n = 0;
    const char * why = gdefcore_changeset_refusal(cs, &n);
    ASSERT_EQ(GDEFCORE_OK, rc) << std::string(def.name, def.name_len) << ": "
                               << std::string(why ? why : "", n);
    char * confirm = NULL;
    size_t confirm_n = 0;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_confirmation(cs, &confirm, &confirm_n));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, confirm, confirm_n));
    gdefcore_text_free(catalog, confirm);
    gdefcore_changeset_destroy(cs);
    gdefcore_catalog_destroy(catalog);
  }

  static bool ChecksOff(const GDEFCORE_ViewDef * def) {
    bool off = def->unchecked != 0;
    for (size_t i = 0; i < def->rule_count; i++) {
      off = off || def->rules[i].unchecked != 0;
    }
    return off;
  }

  /* A page that asks to confirm a save with checks off. */
  static bool Asks(const Reply & r) {
    return r.status == 200 && Has(r.body, "name=\"confirm_lines\"") &&
           Has(r.body, "name=\"confirm_name\"");
  }

  /* A code-built view of recipes, saved as the system would. */
  struct Def {
    std::string base = kType;
    /* What the core adds to the confirmation of a view with checks off. */
    std::string confirm_more;
    std::vector<std::pair<std::string, std::string>> fields = {{"title", "Title"}};
    std::vector<std::string> conditions = {"(= state \"published\")"};
    std::vector<int> optional;
    std::vector<std::pair<std::string, std::string>> sorts; /* name, path */
    std::vector<std::pair<std::string, std::string>> args;  /* name, default */
    int source = GDEFCORE_VIEW_SOURCE_EXPOSED;
    std::string action, permission, rule;
    uint64_t page = 25;
    int unchecked = 0;
    int format = GDEFCORE_VIEWDEF_PAGE;
  };

  void Save(const std::string & name, const Def & d) {
    std::vector<GDEFCORE_ViewDef_Field> fields;
    std::vector<GDEFCORE_ViewDef_Filter> filters;
    std::vector<GDEFCORE_ViewDef_Sort> sorts;
    std::vector<GDEFCORE_ViewDef_SortKey> keys(d.sorts.size());
    std::vector<GDEFCORE_ViewDef_Arg> args;
    GDEFCORE_ViewDef_Action action = {sizeof action, d.action.data(), d.action.size()};
    GDEFCORE_ViewDef_PathRule rule = {};
    GDEFCORE_ViewDef def;
    gdefcore_viewdef_init(&def);
    def.name = name.data();
    def.name_len = name.size();
    def.base = d.base.data();
    def.base_len = d.base.size();
    for (const auto & f : d.fields) {
      fields.push_back({sizeof(GDEFCORE_ViewDef_Field), f.first.data(), f.first.size(),
          f.second.data(), f.second.size(), NULL, 0, 0});
    }
    def.fields = fields.data();
    def.field_count = fields.size();
    for (size_t i = 0; i < d.conditions.size(); i++) {
      GDEFCORE_ViewDef_Filter f = {};
      f.size = sizeof f;
      f.condition = d.conditions[i].data();
      f.condition_len = d.conditions[i].size();
      f.optional = i < d.optional.size() ? d.optional[i] : 0;
      filters.push_back(f);
    }
    def.filters = filters.data();
    def.filter_count = filters.size();
    for (size_t i = 0; i < d.sorts.size(); i++) {
      keys[i] = {sizeof keys[i], d.sorts[i].second.data(), d.sorts[i].second.size(), 0};
      const bool only = d.sorts[i].first == "default";
      sorts.push_back({sizeof(GDEFCORE_ViewDef_Sort), d.sorts[i].first.data(),
          d.sorts[i].first.size(), only ? "Default" : d.sorts[i].first.data(),
          only ? 7 : d.sorts[i].first.size(), &keys[i], 1});
    }
    def.sorts = sorts.data();
    def.sort_count = sorts.size();
    for (const auto & a : d.args) {
      args.push_back({sizeof(GDEFCORE_ViewDef_Arg), a.first.data(), a.first.size(), d.source,
          a.second.data(), a.second.size()});
    }
    def.args = args.data();
    def.arg_count = args.size();
    if (!d.action.empty()) {
      def.actions = &action;
      def.action_count = 1;
    }
    if (!d.rule.empty()) {
      rule.size = sizeof rule;
      rule.path = d.rule.data();
      rule.path_len = d.rule.size();
      rule.unchecked = 1;
      def.rules = &rule;
      def.rule_count = 1;
    }
    def.permission = d.permission.data();
    def.permission_len = d.permission.size();
    def.page_size = d.page;
    def.unchecked = d.unchecked;
    def.format = d.format;
    GDEFCORE_Catalog * catalog = Catalog();
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog, NULL, 0, &cs));
    GDEFCORE_Result rc = gdefcore_viewdef_stage(cs, &def);
    size_t n = 0;
    const char * why = gdefcore_changeset_refusal(cs, &n);
    ASSERT_EQ(GDEFCORE_OK, rc) << name << ": " << std::string(why ? why : "", n);
    /* One with checks off is applied only with what is off said back. */
    std::string confirm = "core.viewdef";
    if (d.unchecked || !d.rule.empty()) {
      confirm += "\nView `" + name + "`: access checks are off for " +
                 (d.unchecked ? std::string("the whole view") : "`" + d.rule + "`") + "." +
                 d.confirm_more;
    }
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, confirm.data(), confirm.size())) << name;
    gdefcore_changeset_destroy(cs);
    gdefcore_catalog_destroy(catalog);
  }

  /* Everything the stored view @p name says. */
  std::string Stored(const std::string & name) {
    GDEFCORE_Catalog * catalog = Catalog();
    GDEFCORE_ViewDef * def = NULL;
    char * text = NULL;
    size_t n = 0;
    std::string out;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_viewdef_get(catalog, name.data(), name.size(), &def)) << name;
    if (def != NULL) {
      EXPECT_EQ(GDEFCORE_OK, gdefcore_viewdef_explain(catalog, def, &text, &n, NULL, 0)) << name;
      out.assign(text == NULL ? "" : text, n);
      gdefcore_text_free(catalog, text);
      gdefcore_viewdef_def_free(def);
    }
    gdefcore_catalog_destroy(catalog);
    return out;
  }

  void Unpublish(const std::string & name) {
    GDEFCORE_Catalog * catalog = Catalog();
    char ** ids = NULL;
    size_t count = 0;
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_ids(catalog, "core.viewdef", 12, &ids, &count));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog, NULL, 0, &cs));
    for (size_t i = 0; i < count; i++) {
      char ** texts = NULL;
      size_t * lens = NULL;
      size_t n = 0;
      if (gdefcore_entity_values(catalog, NULL, GDEFCORE_VIEW_PUBLISHED, ids[i], strlen(ids[i]),
              "en", 2, "name", 4, &texts, &lens, &n) == GDEFCORE_OK) {
        if (n > 0 && std::string(texts[0], lens[0]) == name) {
          ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_unpublish(cs, ids[i], strlen(ids[i])));
        }
        gdefcore_values_free(catalog, texts, lens, n);
      }
    }
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, "core.viewdef", 12));
    gdefcore_changeset_destroy(cs);
    gdefcore_ids_free(catalog, ids, count);
    gdefcore_catalog_destroy(catalog);
  }

  void Budget(const char * value) {
    GDEFCORE_Catalog * catalog = Catalog();
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_settings_declare(catalog));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_settings_stage(cs, GDEFCORE_SETTING_VIEW_ROW_BUDGET,
            strlen(GDEFCORE_SETTING_VIEW_ROW_BUDGET), value, strlen(value), NULL));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, "core.setting", 12));
    gdefcore_changeset_destroy(cs);
    gdefcore_catalog_destroy(catalog);
  }

  /* A permission of its own name on the recipes, on one field where given, granted to @p roles. */
  void Permit(const char * label, const char * action, const char * field,
      const std::vector<std::string> & roles) {
    GDEFCORE_Catalog * catalog = Catalog();
    GDEFCORE_Permission p;
    memset(&p, 0, sizeof p);
    p.size = sizeof p;
    p.label = label;
    p.label_len = strlen(label);
    p.module_name = "site";
    p.module_name_len = 4;
    p.action = action;
    p.action_len = strlen(action);
    p.condition = GDEFCORE_ACCESS_ANY;
    p.type_name = kType;
    p.type_name_len = strlen(kType);
    p.field = field;
    p.field_len = field == NULL ? 0 : strlen(field);
    ASSERT_EQ(GDEFCORE_OK, gdefcore_access_declare(catalog, &p));
    for (const std::string & role : roles) {
      ASSERT_EQ(GDEFCORE_OK, gdefcore_access_grant(catalog, role.c_str(), role.size(), label,
                                 strlen(label), "core.role", 9));
    }
    gdefcore_catalog_destroy(catalog);
  }

  void Grant(const std::string & role, const std::string & label) {
    GDEFCORE_Catalog * catalog = Catalog();
    ASSERT_EQ(GDEFCORE_OK, gdefcore_access_grant(catalog, role.c_str(), role.size(),
                               label.c_str(), label.size(), "core.role", 9));
    gdefcore_catalog_destroy(catalog);
  }

  Reply Preview(const std::string & name, const std::string & cookie, const std::string & rest = "") {
    Reply edit = Get(("/admin/views/" + name).c_str(), cookie);
    return PostRaw(("/admin/views/" + name).c_str(), cookie,
        "token=" + TokenOf(edit.body, "preview") + "&do=preview" + rest);
  }

  void Toggle(const char * name, bool on) {
    GDEFCORE_Catalog * catalog = Catalog();
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK, on ? gdefcore_module_enable(host_, cs, name, strlen(name))
                              : gdefcore_module_disable(host_, cs, name, strlen(name)));
    char * confirm = NULL;
    size_t n = 0;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_confirmation(cs, &confirm, &n));
    const GDEFCORE_Result rc = gdefcore_changeset_apply(cs, confirm, n);
    size_t why_n = 0;
    const char * why = gdefcore_changeset_refusal(cs, &why_n);
    ASSERT_EQ(GDEFCORE_OK, rc) << name << ": " << std::string(why ? why : "", why_n);
    gdefcore_text_free(catalog, confirm);
    gdefcore_changeset_destroy(cs);
    gdefcore_catalog_destroy(catalog);
  }

  static GDEFCORE_Field Reference(const char * name, const char * const * to, const size_t * len) {
    GDEFCORE_Field f = Field(name, 0, 0);
    f.type = GDEFSTOR_FIELD_REFERENCE;
    f.targets = to;
    f.target_lens = len;
    f.target_count = 1;
    return f;
  }

  void Define(const char * type, const std::vector<GDEFCORE_Field> & fields) {
    GDEFCORE_Catalog * catalog = Catalog();
    ASSERT_EQ(GDEFCORE_OK, gdefcore_type_define(catalog, type, strlen(type),
                               GDEFCORE_TYPE_CONTENT, fields.data(), fields.size()));
    gdefcore_catalog_destroy(catalog);
  }

  /* Dishes, chefs and reviews, with the two modules over them. */
  void Kitchen() {
    static const char * const chef[] = {"site.chef"};
    static const char * const dish[] = {"site.dish"};
    static const char * const account[] = {"core.account"};
    static const size_t chef_len[] = {9};
    static const size_t dish_len[] = {9};
    static const size_t account_len[] = {12};
    Open();
    GDEFCORE_Field stars = Field("stars", 0, 0);
    stars.type = GDEFSTOR_FIELD_INTEGER;
    Define("site.chef", {Field("name", 0, 0), stars, Field("pin", 0, 0)});
    GDEFCORE_Field sku = Field("sku", 0, 0);
    GDEFCORE_Field lines = Field("lines", 0, 1);
    lines.type = GDEFSTOR_FIELD_GROUP;
    lines.children = &sku;
    lines.child_count = 1;
    Define("site.dish", {Field("title", 0, 0), Field("tags", 0, 1), Field("secret", 0, 0),
                            Reference("chef", chef, chef_len),
                            Reference("private", chef, chef_len), lines});
    Define("site.review", {Field("body", 0, 0), Reference("about", dish, dish_len),
                              Reference("also", dish, dish_len), Reference("rated", dish, dish_len),
                              Reference("by", account, account_len)});
    UseHost();
    ASSERT_EQ(GDEFCORE_OK, gdefcore_module_install_guest(host_, HelpManifest));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_module_install_guest(host_, GuardManifest));
    Toggle("help", true);
    Toggle("guard", true);
  }

  /* The form of a new view of @p type, after its button for the paths. */
  std::string Help(const char * type) {
    const Reply blank = Get("/admin/views/+new", ada_);
    const Reply shown = Press(blank.body, "show-paths", ada_, {{"type", type}});
    EXPECT_EQ(200, shown.status) << shown.body;
    return shown.body;
  }

  /* Whether the core accepts @p d, a view of @p base; its reason if not. */
  std::string Why(const char * base, const GDEFCORE_ViewDef & d) {
    GDEFCORE_Catalog * catalog = Catalog();
    GDEFCORE_ViewDef def = d;
    char why[512] = "";
    def.name = "offered";
    def.name_len = 7;
    def.base = base;
    def.base_len = strlen(base);
    const GDEFCORE_Result rc = gdefcore_viewdef_validate(catalog, &def, why, sizeof why);
    gdefcore_catalog_destroy(catalog);
    return rc == GDEFCORE_OK ? std::string() : std::string("refused: ") + why;
  }
};

/* French for a request that says `where`, and links that say it. */
GDEFCORE_Result DetectWhere(GDEFCORE_Language_Call * call, void * user) {
  char value[16];
  size_t n = 0;
  (void)user;
  if (gdefcore_language_call_parameter(
          call, "where", 5, value, sizeof value, &n)) {
    gdefcore_language_report_tag(call, "fr", 2);
  }
  return GDEFCORE_OK;
}

GDEFCORE_Result LinkWhere(const GDEFCORE_Language_Call * call,
    const char * tag, size_t tag_len, GDEFCORE_Language_Reference * reference,
    void * user) {
  (void)call;
  (void)tag;
  (void)user;
  return gdefcore_language_reference_set_parameter(
      reference, "where", 5, "a b", tag_len > 0 ? 3 : 0);
}

const char kClient[] = "site.client";

/* A type whose records are people, with a value only some may read. */
void DefineClients(GDEFCORE_Catalog * catalog) {
  GDEFCORE_Field fields[2];
  memset(fields, 0, sizeof fields);
  const char * names[2] = {"title", "email"};
  for (int i = 0; i < 2; i++) {
    fields[i].size = sizeof fields[i];
    fields[i].name = names[i];
    fields[i].name_len = strlen(names[i]);
  }
  fields[1].personal = 1;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_type_define(catalog, kClient, strlen(kClient),
          GDEFCORE_TYPE_CONTENT | GDEFCORE_TYPE_SUBJECTS, fields, 2));
}

/* A published client called @p title with @p email, made as the system, with
 * the tenant's subjects bound: its id, and in @p subject whose it is. */
std::string Client(GDEFCORE_Catalog * catalog, GDEFCORE_Subjects * subjects,
    const std::string & title, const std::string & email, std::string * subject) {
  char id[GDEFCORE_PUBLIC_ID_LEN + 1] = "";
  char whose[GDEFCORE_PUBLIC_ID_LEN + 1] = "";
  gdefcore_catalog_bind_subjects(catalog, subjects);
  EXPECT_EQ(GDEFCORE_OK,
      gdefcore_entity_create(catalog, kClient, strlen(kClient), id, NULL));
  EXPECT_EQ(GDEFCORE_OK,
      gdefcore_entity_subject(catalog, id, strlen(id), whose));
  const char * text = title.data();
  const size_t len = title.size();
  GDEFCORE_Value value;
  memset(&value, 0, sizeof value);
  value.size = sizeof value;
  value.field = "title";
  value.field_len = 5;
  value.texts = &text;
  value.text_lens = &len;
  value.count = 1;
  GDEFCORE_Changeset * cs = NULL;
  EXPECT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog, NULL, 0, &cs));
  EXPECT_EQ(GDEFCORE_OK,
      gdefcore_entity_save(cs, id, strlen(id), "en", 2, &value, 1));
  EXPECT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
  gdefcore_changeset_destroy(cs);
  EXPECT_EQ(GDEFCORE_OK,
      gdefcore_subject_save(subjects, catalog, NULL, 0, id, strlen(id), "email",
          5, "en", 2, email.data(), email.size()));
  if (subject != NULL) {
    *subject = whose;
  }
  return id;
}

/* The stored, sealed text of the client's email. */
std::string Sealed(GDEFCORE_Catalog * catalog, const std::string & id) {
  char ** texts = NULL;
  size_t * lens = NULL;
  size_t n = 0;
  std::string out;
  EXPECT_EQ(GDEFCORE_OK,
      gdefcore_entity_values(catalog, NULL, GDEFCORE_VIEW_PUBLISHED, id.data(),
          id.size(), "en", 2, "email", 5, &texts, &lens, &n));
  if (n > 0) {
    out.assign(texts[0], lens[0]);
    gdefcore_values_free(catalog, texts, lens, n);
  }
  return out;
}

/* CAP-8 through the web alone: a value template is written, named by columns of
 * a view built in the editor, and the file is what it prints. */
TEST_F(ViewsAdmin, ATemplatedColumnIsBuiltInTheEditorAndExported) {
  Open();
  GrantTemplateKinds(id_, {"core.viewvalue"});
  Recipe("Soup", "main", "one");
  auto make = [&](const std::string & name, const std::string & body) {
    const Reply list = Get("/admin/templates", ada_);
    ASSERT_TRUE(Has(list.body, "href=\"/admin/templates/+new\"")) << list.body;
    const Reply form = Get("/admin/templates/+new", ada_);
    const Reply sent = Press(form.body, "create", ada_,
        {{"name", name}, {"kind", "core.viewvalue"}, {"body", body}});
    ASSERT_EQ(303, sent.status) << sent.raw;
    const Reply shown = Get(HeaderValue(sent, "Location").c_str(), ada_);
    ASSERT_TRUE(Has(shown.body, "Saved.")) << shown.body;
  };
  make("value-shout", "<% use cell; use upper; print(upper(cell.value)); %>");
  make("value-boom", "<% use cell; x = 1 / 0; if (x) {} %>");
  ASSERT_FALSE(HasFailure());
  const Reply blank = Get("/admin/views/+new", ada_);
  EXPECT_TRUE(Has(blank.body, "list=\"view-value-templates\""));
  const size_t at = blank.body.find("<datalist id=\"view-value-templates\">");
  ASSERT_NE(std::string::npos, at) << blank.body;
  const std::string offered = blank.body.substr(at, blank.body.find("</datalist>", at) - at);
  EXPECT_TRUE(Has(offered, "value-shout")) << offered;
  EXPECT_TRUE(Has(offered, "value-upper")) << offered;
  EXPECT_FALSE(Has(offered, "view-table")) << offered;

  const Reply built = SaveNew(ada_,
      Of("shout", {{"col0_field", "title"}, {"col0_template", "value-shout"}, {"col1_field", "notes"},
                      {"col1_template", "value-shout"}, {"col1_each", "1"}, {"format", "csv"}}));
  ASSERT_EQ(303, built.status) << built.body;
  SavedUnchanged("shout");
  /* The preview says why there is no file, and shows it once there is a grant. */
  const Reply blind = Preview("shout", ada_);
  EXPECT_TRUE(Has(blind.body, "either you may not export these records, or a value template"))
      << blind.body;
  EXPECT_FALSE(Has(blind.body, "SOUP"));
  Permit("Export recipes", "export", NULL, {"admin"});
  const Reply file = Get("/v/shout", ada_);
  ASSERT_EQ(200, file.status) << file.raw;
  EXPECT_EQ("title,notes\r\nSOUP,ONE\r\n", file.body);
  const Reply seen = Preview("shout", ada_);
  EXPECT_TRUE(Has(seen.body, "<pre class=\"file\">title,notes\r\nSOUP,ONE\r\n</pre>"))
      << seen.body;
  EXPECT_FALSE(Has(seen.body, "cut for display"));

  /* A template that fails: 422 with the column, and the preview says the same. */
  ASSERT_EQ(303, SaveNew(ada_, Of("boom", {{"col0_field", "title"},
                                      {"col0_template", "value-boom"}, {"format", "csv"}}))
                     .status);
  const Reply failed = Get("/v/boom", ada_);
  EXPECT_EQ(422, failed.status) << failed.raw;
  EXPECT_EQ("The template for column `title` failed.\n", failed.body);
  const Reply why = Preview("boom", ada_);
  EXPECT_TRUE(Has(why.body, "The template for column `title` failed.")) << why.body;

  /* What a template prints is text on the admin page. */
  Recipe("<i>x</i>");
  const Reply inert = Preview("shout", ada_);
  EXPECT_TRUE(Has(inert.body, "&lt;I&gt;X&lt;/I&gt;")) << "escaped in the file preview";
  EXPECT_FALSE(Has(inert.body, "<I>X</I>")) << inert.body;
}

/* The file is shown whether or not the page above it could be drawn: its
 * template draws the page and has no part in the file. */
TEST_F(ViewsAdmin, AFileIsPreviewedWhenItsPageTemplateFails) {
  Open();
  GrantTemplateKinds(id_, {"core.viewresult"});
  Recipe("Soup", "main", "one");
  Permit("Export recipes", "export", NULL, {"admin"});
  const Reply form = Get("/admin/templates/+new", ada_);
  const Reply sent = Press(form.body, "create", ada_, {{"name", "spin-page"},
      {"kind", "core.viewresult"}, {"body", "<% while (true) {} %>"}});
  ASSERT_EQ(303, sent.status) << sent.raw;
  ASSERT_TRUE(Has(Get(HeaderValue(sent, "Location").c_str(), ada_).body, "Saved."));
  const std::string file = "<pre class=\"file\">title\r\nSoup\r\n</pre>";
  /* A page its template cannot finish. */
  ASSERT_EQ(303, SaveNew(ada_, Of("spun", {{"col0_field", "title"}, {"format", "csv"},
                                      {"template", "spin-page"}})).status);
  const Reply large = Preview("spun", ada_);
  EXPECT_TRUE(Has(large.body, "more than its template has the budget to draw")) << large.body;
  EXPECT_TRUE(Has(large.body, file.c_str())) << large.body;
  /* A view the editor may not run draws nothing, and the file says why none
   * is written. */
  Permit("Browse recipes", "browse", NULL, {});
  ASSERT_EQ(303, SaveNew(ada_, Of("closed", {{"col0_field", "title"}, {"format", "csv"},
                                      {"permission", "browse"}})).status);
  const Reply closed = Preview("closed", ada_);
  EXPECT_TRUE(Has(closed.body, "The saved view shows you nothing.")) << closed.body;
  EXPECT_TRUE(Has(closed.body, "<h3>The file</h3>")) << closed.body;
  EXPECT_TRUE(Has(closed.body, "No file is written for you")) << closed.body;
  /* A page view has no file. */
  ASSERT_EQ(303, SaveNew(ada_, Of("paged", {{"col0_field", "title"}})).status);
  const Reply page = Preview("paged", ada_);
  EXPECT_TRUE(Has(page.body, "<iframe class=\"preview\"")) << page.body;
  EXPECT_FALSE(Has(page.body, "<h3>The file</h3>")) << page.body;
}

/* A long file is cut for display, between characters. */
TEST_F(ViewsAdmin, ALongFileIsCutForDisplayBetweenCharacters) {
  Open();
  std::string long_note;
  for (int i = 0; i < 500; i++) {
    long_note += "\xC3\xA9";
  }
  for (int i = 0; i < 70; i++) {
    Noted("Soup", {long_note});
  }
  Permit("Export recipes", "export", NULL, {"admin"});
  ASSERT_EQ(303, SaveNew(ada_, Of("long", {{"col0_field", "notes"}, {"format", "csv"}})).status);
  const Reply seen = Preview("long", ada_);
  EXPECT_TRUE(Has(seen.body, "it is cut for display"));
  const std::string open = "<pre class=\"file\">";
  const size_t at = seen.body.find(open);
  ASSERT_NE(std::string::npos, at);
  const std::string shown =
      seen.body.substr(at + open.size(), seen.body.find("</pre>", at) - at - open.size());
  /* A line of the header's seven bytes and then rows of 1002: the 64 KiB end
   * within a character. */
  EXPECT_EQ(65535u, shown.size());
  EXPECT_EQ("\xC3\xA9", shown.substr(shown.size() - 2));
}

/* No stored view is read-only here, so the form is told to say it is. */
TEST_F(ViewsAdmin, AViewTheFormCannotHoldIsReadOnlyAndNotSaved) {
  Open();
  ASSERT_EQ(303, SaveNew(ada_, Recipes()).status);
  const std::string before = Stored("recipes");
  const Reply edit = Get("/admin/views/recipes", ada_);
  ASSERT_TRUE(Has(edit.body, "value=\"save\""));
  struct Unfit {
    Unfit() { gdefweb_viewform_test_unfit(1); }
    ~Unfit() { gdefweb_viewform_test_unfit(0); }
  } unfit;
  const Reply shown = Get("/admin/views/recipes", ada_);
  EXPECT_TRUE(Has(shown.body, "It is shown read-only and cannot be saved from here."));
  EXPECT_TRUE(Has(shown.body, "<fieldset disabled>"));
  EXPECT_FALSE(Has(shown.body, "value=\"save\""));
  const Reply posted = Press(edit.body, "save", ada_, {{"col0_label", "Changed"}});
  EXPECT_EQ(200, posted.status) << posted.raw;
  EXPECT_TRUE(Has(posted.body, "Not saved: this view is read-only here.")) << posted.body;
  EXPECT_EQ(before, Stored("recipes"));
}

/* A box ticked on a column with no path keeps the row, to be refused. */
TEST_F(ViewsAdmin, ATickedColumnRowWithNoPathIsNotDropped) {
  Open();
  const Reply sent = SaveNew(ada_, Of("ticked", {{"col0_field", "title"}, {"col1_each", "1"}}));
  EXPECT_EQ(200, sent.status) << sent.raw;
  EXPECT_TRUE(Has(sent.body, "Not saved")) << sent.body;
  EXPECT_EQ("", ViewId("ticked"));
}
}  // namespace

/* The web host gives each request its tenant's subject keys: a personal value
 * shows to who may read it and to nobody else, never crosses to another
 * tenant, is written to no log and kept in no cache, and is gone once the
 * person is erased. */
TEST_F(ViewsAdmin, APersonalValueShowsToWhoMayReadItAndIsGoneOnceErased) {
  Open();
  ASSERT_FALSE(HasFatalFailure());
  const std::string mine = "ada-client-7f3a@example.org";
  const std::string theirs = "other-client-0c4e@example.org";
  GDEFCORE_Catalog * catalog = Catalog();
  DefineClients(catalog);
  ASSERT_FALSE(HasFatalFailure());
  Allow(catalog, kClient, "read", {"admin"});
  gdefcore_catalog_destroy(catalog);
  const std::string bo = Person("bo", false);
  Grant("role-bo", std::string("read ") + kClient);
  {
    catalog = Catalog();
    GDEFCORE_Permission p;
    memset(&p, 0, sizeof p);
    p.size = sizeof p;
    p.label = "Read client email";
    p.label_len = strlen(p.label);
    p.module_name = "site";
    p.module_name_len = 4;
    p.action = "read";
    p.action_len = 4;
    p.condition = GDEFCORE_ACCESS_ANY;
    p.type_name = kClient;
    p.type_name_len = strlen(kClient);
    p.field = "email";
    p.field_len = 5;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_access_declare(catalog, &p));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_access_grant(catalog, "admin", 5, p.label, p.label_len,
            "core.role", 9));
    gdefcore_catalog_destroy(catalog);
  }
  GDEFCORE_Subjects * subjects = NULL;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_inst_tenant_subjects(inst_, id_, strlen(id_), &subjects));
  ASSERT_NE(nullptr, subjects);
  catalog = Catalog();
  std::string subject;
  const std::string client = Client(catalog, subjects, "Ada", mine, &subject);
  ASSERT_FALSE(HasFailure());
  const std::string sealed = Sealed(catalog, client);
  ASSERT_FALSE(sealed.empty());
  ASSERT_EQ(std::string::npos, sealed.find(mine));
  gdefcore_catalog_destroy(catalog);
  Def d;
  d.base = kClient;
  d.fields = {{"title", "Title"}, {"email", "Email"}};
  Save("clients", d);
  Def found = d;
  found.conditions.push_back("(= field.email $e)");
  found.args = {{"e", ""}};
  found.source = GDEFCORE_VIEW_SOURCE_URL;
  Save("found", found);
  ASSERT_FALSE(HasFatalFailure());

  /* A second tenant of the same installation, with a client of its own. */
  char first[GDEFCORE_PUBLIC_ID_LEN + 1];
  char second[GDEFCORE_PUBLIC_ID_LEN + 1];
  memcpy(first, id_, sizeof first);
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_inst_tenant_create(inst_, "other.example", 13, "", 0, second));
  InstallKit(second);
  memcpy(id_, second, sizeof second);
  GDEFCORE_Subjects * others = NULL;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_inst_tenant_subjects(inst_, id_, strlen(id_), &others));
  ASSERT_NE(subjects, others);
  catalog = Catalog();
  ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_declare(catalog));
  DefineClients(catalog);
  Client(catalog, others, "Bea", theirs, NULL);
  gdefcore_catalog_destroy(catalog);
  Def open = d;
  open.unchecked = 1;
  open.confirm_more = " Personal values it reads: `email`.";
  Save("clients", open);
  ASSERT_FALSE(HasFailure());
  memcpy(id_, first, sizeof first);
  auto other = [&]() {
    return Ask(Req("GET", "/v/clients", "other.example", "", NULL), 20000);
  };

  testing::internal::CaptureStdout();
  testing::internal::CaptureStderr();
  const Reply shown = Get("/v/clients", ada_);
  const Reply hidden = Get("/v/clients", bo);
  const Reply anonymous = Get("/v/clients", std::string());
  const Reply elsewhere = other();
  const Reply matched = Get(("/v/found?e=" + Enc(mine)).c_str(), ada_);
  const std::string out = testing::internal::GetCapturedStdout();
  const std::string err = testing::internal::GetCapturedStderr();

  EXPECT_EQ(200, shown.status) << shown.raw;
  EXPECT_TRUE(Has(shown.body, mine.c_str())) << shown.body;
  EXPECT_TRUE(HasHeader(shown, "Cache-Control", "no-store")) << shown.headers;
  EXPECT_EQ(200, hidden.status) << hidden.raw;
  EXPECT_TRUE(Has(hidden.body, "Ada")) << hidden.body;
  EXPECT_FALSE(Has(hidden.body, mine.c_str())) << hidden.body;
  EXPECT_FALSE(Has(anonymous.body, mine.c_str())) << anonymous.body;
  EXPECT_EQ(200, elsewhere.status) << elsewhere.raw;
  EXPECT_TRUE(Has(elsewhere.body, theirs.c_str())) << elsewhere.body;
  EXPECT_FALSE(Has(elsewhere.body, mine.c_str())) << elsewhere.body;
  EXPECT_FALSE(Has(shown.body, theirs.c_str())) << shown.body;
  EXPECT_EQ(200, matched.status) << matched.raw;
  EXPECT_TRUE(Has(matched.body, "Ada")) << matched.body;
  for (const Reply * r : {&shown, &hidden, &anonymous, &elsewhere, &matched}) {
    EXPECT_FALSE(Has(r->raw, sealed.c_str())) << r->raw;
  }
  /* What the server wrote down holds the requests and none of the values. */
  EXPECT_TRUE(Has(out, "path=/v/clients")) << out;
  EXPECT_FALSE(Has(out + err, "-client-")) << out << err;

  /* A person who may not read the field has nothing decrypted for them. */
  const uint64_t opened = gdefcore_subject_open_count(subjects);
  EXPECT_EQ(200, Get("/v/clients", bo).status);
  EXPECT_EQ(opened, gdefcore_subject_open_count(subjects));

  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_subject_erase(subjects, subject.data(), subject.size(),
          subject.data(), subject.size()));
  const Reply after = Get("/v/clients", ada_);
  EXPECT_EQ(200, after.status) << after.raw;
  EXPECT_FALSE(Has(after.body, mine.c_str())) << after.body;
  EXPECT_TRUE(Has(after.body, GDEFCORE_SUBJECT_ERASED)) << after.body;
  EXPECT_TRUE(Has(other().body, theirs.c_str()));
}

TEST_F(ViewsAdmin, AnEditorBuildsAViewAndItsPublicPageShowsTheRowsThePrincipalMaySee) {
  Open();
  Recipe("Soup");
  Recipe("Stew");
  { Reply l = Get("/admin/views", ada_); EXPECT_TRUE(Has(l.body, "There is no view yet.")) << l.body; }
  Reply blank = Get("/admin/views/+new", ada_);
  EXPECT_TRUE(Has(blank.body, "<textarea name=\"filter0_condition\" rows=\"3\" cols=\"60\">\n"
                              "(= state &quot;published&quot;)</textarea>"))
      << "a new view has the published filter: " << blank.body;
  EXPECT_TRUE(Has(blank.body, "The published filter")) << blank.body;
  EXPECT_TRUE(Has(blank.body, "value=\"remove-filter-0\"")) << "and it can be removed";
  const size_t form = blank.body.find("action=\"/admin/views/+new\"");
  ASSERT_NE(std::string::npos, form);
  EXPECT_EQ(blank.body.find("<button type=\"submit\" name=\"do\" value=\"save\">", form),
      blank.body.find("<button ", form))
      << "Enter saves";
  Reply made = SaveNew(ada_, Recipes());
  ASSERT_EQ(303, made.status) << made.body;
  EXPECT_EQ("/admin/views/recipes", HeaderValue(made, "Location"));
  EXPECT_TRUE(Has(Get("/admin/views", ada_).body, "href=\"/admin/views/recipes\""));
  Reply edit = Get("/admin/views/recipes", ada_);
  EXPECT_TRUE(Has(edit.body, "name=\"name\" value=\"recipes\">"));
  EXPECT_TRUE(Has(edit.body, "name=\"col0_field\" value=\"title\""));
  EXPECT_TRUE(Has(edit.body, "value=\"save\"")) << "what the form made, it can save: " << edit.body;
  EXPECT_FALSE(Has(edit.body, "fieldset disabled"));
  EXPECT_TRUE(Has(edit.body, "<h2>Fields of site.recipe</h2>")) << "the type's fields are listed";
  Reply page = Get("/v/recipes", ada_);
  EXPECT_EQ(200, page.status);
  EXPECT_TRUE(Has(page.body, "<h1>recipes</h1>")) << page.body;
  EXPECT_TRUE(Has(page.body, "<th>Title</th>")) << page.body;
  EXPECT_TRUE(Has(page.body, "<td>Soup</td>")) << page.body;
  EXPECT_TRUE(Has(page.body, "<td>Stew</td>"));
  EXPECT_EQ("no-store", HeaderValue(page, "Cache-Control"));
  EXPECT_EQ("nosniff", HeaderValue(page, "X-Content-Type-Options"));
  EXPECT_EQ("", HeaderValue(page, "Content-Disposition"));
  Reply visitor = Get("/v/recipes", "");
  EXPECT_EQ(200, visitor.status);
  EXPECT_FALSE(Has(visitor.body, "Soup")) << "a visitor sees the rows the access filter lets them";
  EXPECT_FALSE(Has(visitor.body, "Stew"));
  EXPECT_TRUE(Has(visitor.body, "No results.")) << visitor.body;
  EXPECT_EQ(404, Get("/v/nothing", ada_).status);
  EXPECT_EQ(404, Get("/v/Bad%20Name", ada_).status);
  /* Nothing is kept: a row added is on the next request. */
  Recipe("Roast");
  EXPECT_TRUE(Has(Get("/v/recipes", ada_).body, "<td>Roast</td>"));
}

TEST_F(ViewsAdmin, ARefusedSaveShowsTheCoresReasonAndGivesWhatWasTypedBack) {
  Open();
  Reply bad = SaveNew(ada_, Of("recipes", {{"col0_field", "nope"}}));
  EXPECT_EQ(200, bad.status);
  EXPECT_TRUE(Has(bad.body, "Not saved: ")) << bad.body;
  EXPECT_TRUE(Has(bad.body, "nope")) << "the reason names the field";
  EXPECT_TRUE(Has(bad.body, "name=\"col0_field\" value=\"nope\"")) << "what was typed comes back";
  EXPECT_TRUE(NotThere(Get("/admin/views/recipes", ada_))) << "nothing was stored";
  const Fields title = {{"col0_field", "title"}};
  auto with = [&](const Fields & more) {
    Fields out = Of("recipes", title);
    out.insert(out.end(), more.begin(), more.end());
    return SaveNew(ada_, out);
  };
  Reply cond = with({{"filter1_condition", "(= field.nope \"x\")"}});
  EXPECT_EQ(200, cond.status);
  EXPECT_TRUE(Has(cond.body, "Not saved: "));
  /* A page size that is not digits is the form's to refuse, never 0. */
  for (const char * limit : {"abc", "", "-1", "5 "}) {
    Reply r = with({{"limit", limit}});
    EXPECT_TRUE(Has(r.body, "Not saved: the rows in a page are written in digits")) << limit;
  }
  /* The form has no length of its own below the core's: the core refuses. */
  const std::string label(121, 'h');
  Reply long_ = with({{"col0_label", label}});
  EXPECT_EQ(200, long_.status);
  EXPECT_TRUE(Has(long_.body, "Not saved: ")) << long_.body;
  EXPECT_TRUE(Has(long_.body, ("name=\"col0_label\" value=\"" + label + "\"").c_str()))
      << "never cut";
  /* A browser cannot send a line break in a one-line input; a post that does is refused. */
  Reply form = Get("/admin/views/+new", ada_);
  Reply lines = PostRaw("/admin/views/+new", ada_, "token=" + TokenOf(form.body, "save") +
      "&do=save&name=recipes" + Form("&col0_field=title&col0_label=two%0Alines"));
  EXPECT_TRUE(Has(lines.body, "Not saved: a value of one line holds a line break")) << lines.body;
  Reply format = with({{"format", "xml"}});
  EXPECT_TRUE(Has(format.body, "Not saved: the output is page, csv or json"));
  /* A partly filled row, and a view with no name, are the core's to judge. */
  Reply labelled = with({{"col1_label", "Alone"}});
  EXPECT_TRUE(Has(labelled.body, "Not saved: ")) << labelled.body;
  EXPECT_TRUE(Has(labelled.body, "name=\"col1_label\" value=\"Alone\"")) << labelled.body;
  EXPECT_TRUE(Has(SaveNew(ada_, Of("", title)).body, "Not saved: "));
  EXPECT_TRUE(NotThere(Get("/admin/views/recipes", ada_)));
  /* A name that is already a view is not silently replaced from the new form. */
  ASSERT_EQ(303, SaveNew(ada_, Recipes()).status);
  Reply again = SaveNew(ada_, Recipes());
  EXPECT_EQ(200, again.status);
  EXPECT_TRUE(Has(again.body, "a view of that name exists already"));
}

TEST_F(ViewsAdmin, WhoMayEditViewsDecidesWhatIsThereAndAnAreaWithoutItSeesNothing) {
  Open();
  const std::string reader = Person("nina", false);
  const std::string maker = Person("max", true);
  EXPECT_TRUE(NotThere(Get("/admin/views", reader)));
  EXPECT_TRUE(NotThere(Get("/admin/views/+new", reader)));
  Reply form = Get("/admin/views/+new", maker);
  ASSERT_FALSE(NotThere(form)) << "a holder of the permission has the page";
  const std::string plain = "&do=save&name=recipes" + Form("&col0_field=title");
  EXPECT_EQ(404, PostRaw("/admin/views/+new", reader,
      "token=" + TokenOf(form.body, "save") + plain).status)
      << "a token taken from another person's form is no way in";
  EXPECT_TRUE(NotThere(Get("/admin/views/recipes", maker))) << "and nothing was written";
  EXPECT_EQ(303, PostRaw("/admin/views/+new", maker,
      "token=" + TokenOf(form.body, "save") + plain).status);
  EXPECT_TRUE(NotThere(Get("/admin/views/recipes", reader)));
  EXPECT_FALSE(NotThere(Get("/admin/views/recipes", maker)));
  EXPECT_TRUE(NotThere(Get("/admin/views", "")));
  /* The menu does not offer the page to one who cannot follow it. */
  EXPECT_FALSE(Has(Get("/admin", reader).body, "/admin/views"));
  EXPECT_TRUE(Has(Get("/admin", maker).body, "/admin/views"));
}

/* The copies the web layer makes of a drawn body are overwritten before their
 * memory is given back. */
TEST_F(ViewsAdmin, NoDrawnBodyIsLeftInMemoryTheServerGivesBack) {
  static Looking looking;
  static const GDEFWEB_Allocator alloc = {&looking, Looking::Malloc, Looking::Calloc,
      Looking::Realloc, Looking::Free};
  const char * sentinel = "SENTINEL-7f3a-body";
  looking = Looking();
  looking.text = sentinel;
  /* A server of our own allocator in place of the fixture's. */
  gdefweb_server_destroy(server_);
  server_ = NULL;
  alloc_ = &alloc;
  Listen(NULL);
  Open();
  Recipe(sentinel);
  ASSERT_EQ(303, SaveNew(ada_, Recipes()).status);
  Def file;
  file.format = GDEFCORE_VIEWDEF_CSV;
  Save("sheet", file);
  Permit("Export recipes", "export", NULL, {"admin"});
  ASSERT_FALSE(HasFatalFailure());
  const Reply edit = Get("/admin/views/recipes", ada_);
  const std::string token = TokenOf(edit.body, "preview");
  /* From here a block that holds the title is one of a drawn body. */
  looking.freed = looking.left = 0;
  const Reply page = Get("/v/recipes", ada_);
  const Reply sheet = Get("/v/sheet", ada_);
  const Reply preview =
      PostRaw("/admin/views/recipes", ada_, "token=" + token + "&do=preview");
  EXPECT_TRUE(Has(page.body, sentinel)) << page.raw;
  EXPECT_TRUE(Has(sheet.body, sentinel)) << sheet.raw;
  EXPECT_TRUE(Has(preview.body, sentinel)) << preview.raw;
  EXPECT_GT(looking.freed, 10u) << "CONTROL: the server's memory went through it";
  EXPECT_EQ(0u, looking.left);
  /* The server goes before the allocator is done with. */
  gdefweb_server_destroy(server_);
  server_ = NULL;
}

TEST_F(ViewsAdmin, AValueThatIsNotTheArgumentsKindKeepsTheFormAndSaysWhich) {
  Open();
  Recipe("Soup");
  Def d;
  d.conditions.push_back("(= field.title $t)");
  d.args = {{"t", ""}};
  Save("named", d);
  ASSERT_FALSE(HasFatalFailure());
  /* CONTROL: a title is any text, so take the kind from a state time. */
  Def when = d;
  when.conditions = {"(>= created $t)"};
  Save("since", when);
  ASSERT_FALSE(HasFatalFailure());
  const Reply bad = Get("/v/since?t=soon", ada_);
  EXPECT_EQ(422, bad.status) << bad.raw;
  EXPECT_TRUE(HasHeader(bad, "Content-Type", "text/html; charset=utf-8")) << bad.headers;
  EXPECT_TRUE(Has(bad.body, "The value given for `t` cannot be used.")) << bad.body;
  EXPECT_TRUE(Has(bad.body, "name=\"t\" value=\"soon\"")) << bad.body;
  EXPECT_FALSE(Has(bad.body, "Soup")) << bad.body;
  /* A name that is no argument is not read. */
  EXPECT_EQ(200, Get("/v/since?nonsense=soon", ada_).status);
  /* A file has no form. */
  when.format = GDEFCORE_VIEWDEF_CSV;
  Save("sheet", when);
  Permit("Export recipes", "export", NULL, {"admin"});
  const Reply file = Get("/v/sheet?t=soon", ada_);
  EXPECT_EQ(422, file.status) << file.raw;
  EXPECT_EQ("The value given for `t` cannot be used.\n", file.body);
  /* The preview says the same. */
  const Reply preview = Preview("since", ada_, "&p_t=soon");
  EXPECT_TRUE(Has(preview.body, "The value given for `t` cannot be used.")) << preview.body;
  EXPECT_TRUE(Has(preview.body, "<iframe")) << preview.body;
  EXPECT_FALSE(Has(preview.body, "Soup"));
}

TEST_F(ViewsAdmin, APreviewRunsWhatIsBeingEditedAndADraftIsPublishedBySavingIt) {
  Open();
  Recipe("Soup");
  ASSERT_EQ(303, SaveNew(ada_, Recipes()).status);
  Unpublish("recipes");
  EXPECT_EQ(404, Get("/v/recipes", ada_).status);
  const Reply preview = Preview("recipes", ada_);
  EXPECT_TRUE(Has(preview.body, "<p>1 rows match; 1 are shown.</p>")) << preview.body;
  EXPECT_TRUE(Has(preview.body, "Soup")) << preview.body;
  EXPECT_EQ(404, Get("/v/recipes", ada_).status) << "a preview publishes nothing";
  const Reply edit = Get("/admin/views/recipes", ada_);
  const Reply saved = Press(edit.body, "save", ada_);
  ASSERT_EQ(303, saved.status) << saved.body;
  EXPECT_TRUE(Has(Get("/v/recipes", ada_).body, "Soup"));
}

TEST_F(ViewsAdmin, AViewThatNoLongerRunsIsRepairedFromTheForm) {
  Open();
  UseHost();
  Recipe("Soup");
  ASSERT_EQ(GDEFCORE_OK, gdefcore_module_install_guest(host_, ExtraModule));
  GDEFCORE_Catalog * catalog = Catalog();
  gdefcore_catalog_bind_host(catalog, host_);
  /* Reviews that name a recipe, which the module's path reaches. */
  static const char * const targets[] = {"site.recipe"};
  static const size_t target_lens[] = {11};
  GDEFCORE_Field review[2] = {Field("title", 0, 0), Field("about", 0, 0)};
  review[1].type = GDEFSTOR_FIELD_REFERENCE;
  review[1].targets = targets;
  review[1].target_lens = target_lens;
  review[1].target_count = 1;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_type_define(catalog, "site.review", 11, GDEFCORE_TYPE_CONTENT, review, 2));
  auto module = [&](bool on) {
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK, on ? gdefcore_module_enable(host_, cs, "extra", 5)
                              : gdefcore_module_disable(host_, cs, "extra", 5));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, "extra", 5));
    gdefcore_changeset_destroy(cs);
  };
  module(true);
  ASSERT_FALSE(HasFatalFailure());
  ASSERT_EQ(303, SaveNew(ada_, Of("recipes", {{"col0_field", "title"}, {"col0_label", "Title"},
                                                  {"col1_field", "{extra.reviews}.title"}}))
                     .status);
  EXPECT_TRUE(Has(Get("/v/recipes", ada_).body, "Soup"));
  module(false);
  ASSERT_FALSE(HasFatalFailure());
  gdefcore_catalog_destroy(catalog);
  EXPECT_EQ(404, Get("/v/recipes", ada_).status);
  const Reply edit = Get("/admin/views/recipes", ada_);
  EXPECT_TRUE(Has(edit.body, "This view does not run: ")) << edit.body;
  EXPECT_TRUE(Has(edit.body, "value=\"save\"")) << edit.body;
  EXPECT_FALSE(Has(edit.body, "<fieldset disabled>")) << edit.body;
  const Reply saved = Press(edit.body, "save", ada_, {{"col1_field", ""}});
  ASSERT_EQ(303, saved.status) << saved.body;
  EXPECT_TRUE(Has(Get("/v/recipes", ada_).body, "Soup"));
  EXPECT_FALSE(Has(Get("/admin/views/recipes", ada_).body, "This view does not run"));
}

TEST_F(ViewsAdmin, PublishedOffDescendingAndASecondSortAreSavedFromTheForm) {
  Open();
  Recipe("apple", "z");
  Recipe("berry", "y");
  Recipe("cherry", "y");
  auto order = [&](const std::string & body) {
    std::vector<std::pair<size_t, char>> at;
    for (const char * title : {"apple", "berry", "cherry", "draft"}) {
      const size_t where = body.find(std::string("<td>") + title);
      if (where != std::string::npos) {
        at.push_back({where, title[0]});
      }
    }
    std::sort(at.begin(), at.end());
    std::string out;
    for (const auto & one : at) {
      out += one.second;
    }
    return out;
  };
  /* A recipe never published. */
  {
    const Reply list = Get("/admin/content/site.recipe", ada_);
    const Reply made = PostRaw("/admin/content/site.recipe", ada_,
        "token=" + TokenOf(list.body, "new") + "&do=new");
    const std::string path = HeaderValue(made, "Location");
    const Reply form = Get(path.c_str(), ada_);
    ASSERT_EQ(303, PostRaw(path.c_str(), ada_, "token=" + TokenOf(form.body, "save") +
        "&do=save&title=draft&course=y&notes=").status);
  }
  auto view = [&](const std::string & name, const Fields & more) {
    Fields out = Of(name, {{"col0_field", "title"}});
    out.insert(out.end(), more.begin(), more.end());
    return SaveNew(ada_, out).status;
  };
  auto sorted = [&](Fields more) {
    more.push_back({"sort0_name", "default"});
    more.push_back({"sort0_label", "Default"});
    return more;
  };
  ASSERT_EQ(303, view("first", sorted({{"sort0_key0_path", "title"}, {"sort0_key0_desc", "1"}})));
  EXPECT_EQ("cba", order(Get("/v/first", ada_).body));
  ASSERT_EQ(303, view("second", sorted({{"sort0_key0_path", "course"},
                                    {"sort0_key1_path", "title"}, {"sort0_key1_desc", "1"}})));
  EXPECT_EQ("cba", order(Get("/v/second", ada_).body));
  ASSERT_EQ(303, view("both", sorted({{"sort0_key0_path", "course"}, {"sort0_key0_desc", "1"},
                                  {"sort0_key1_path", "title"}})));
  EXPECT_EQ("abc", order(Get("/v/both", ada_).body));
  /* The published filter, emptied, is no filter. */
  ASSERT_EQ(303, view("all", sorted({{"filter0_condition", ""}, {"sort0_key0_path", "title"},
                                 {"sort0_key0_desc", "1"}})));
  EXPECT_EQ("dcba", order(Get("/v/all", ada_).body));
  /* The form comes back as it was posted, and saving it again changes nothing. */
  const Reply edit = Get("/admin/views/all", ada_);
  EXPECT_FALSE(Has(edit.body, "The published filter")) << edit.body;
  EXPECT_TRUE(Has(edit.body, "name=\"sort0_key0_desc\" checked")) << edit.body;
  SavedUnchanged("all");
  EXPECT_TRUE(Has(Get("/admin/views/second", ada_).body, "name=\"sort0_key1_desc\" checked"));
}

TEST_F(ViewsAdmin, AViewWidgetThatIsLeftOutIsLogged) {
  Open();
  Recipe("Soup");
  Recipe("Stew");
  ASSERT_EQ(303, SaveNew(ada_, Recipes()).status);
  GDEFCORE_Catalog * catalog = Catalog();
  char ** ids = NULL;
  size_t n = 0;
  std::string front;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_ids(catalog, "core.display", 12, &ids, &n));
  for (size_t i = 0; i < n && front.empty(); i++) {
    char ** t = NULL;
    size_t * l = NULL;
    size_t c = 0;
    if (gdefcore_entity_values(catalog, NULL, GDEFCORE_VIEW_PUBLISHED, ids[i],
            strlen(ids[i]), "en", 2, "name", 4, &t, &l, &c) == GDEFCORE_OK) {
      if (c > 0 && std::string(t[0], l[0]) == "front") {
        front = ids[i];
      }
      gdefcore_values_free(catalog, t, l, c);
    }
  }
  gdefcore_ids_free(catalog, ids, n);
  ASSERT_FALSE(front.empty());
  const char * panes[2] = {"main sitename", "side view recipes"};
  size_t lens[2] = {strlen(panes[0]), strlen(panes[1])};
  GDEFCORE_Value v;
  memset(&v, 0, sizeof v);
  v.size = sizeof v;
  v.field = "panes";
  v.field_len = 5;
  v.texts = panes;
  v.text_lens = lens;
  v.count = 2;
  GDEFCORE_Changeset * cs = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog, NULL, 0, &cs));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_save(cs, front.data(), front.size(), "en", 2, &v, 1));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, "core.display", 12));
  gdefcore_changeset_destroy(cs);
  gdefcore_catalog_destroy(catalog);
  testing::internal::CaptureStdout();
  const Reply drawn = Get("/", ada_);
  std::string out = testing::internal::GetCapturedStdout();
  EXPECT_TRUE(Has(drawn.body, "Soup")) << "CONTROL: " << drawn.raw;
  EXPECT_FALSE(Has(out, "defiant-web view ")) << out;
  Budget("1");
  testing::internal::CaptureStdout();
  const Reply left = Get("/", ada_);
  out = testing::internal::GetCapturedStdout();
  EXPECT_EQ(200, left.status) << left.raw;
  EXPECT_FALSE(Has(left.body, "Soup"));
  EXPECT_TRUE(Has(out, ("defiant-web view tenant=" + std::string(id_) +
                           " refused=recipes\n").c_str()))
      << out;
}

/* A site whose subject keys do not open is served to nobody, and the operator
 * is told why. */
TEST_F(ViewsAdmin, SubjectKeysThatDoNotOpenCloseTheSiteAndAreLogged) {
  Site(id_);
  EXPECT_EQ(200, Get("/", std::string()).status) << "CONTROL: its keys open";
  /* The installation started again over a key store that can be made to fail,
   * as one that cannot be read would. */
  static const GDEFWEB_Allocator alloc = {NULL, Refusing::Malloc, Refusing::Calloc,
      Refusing::Realloc, Refusing::Free};
  gdefweb_server_destroy(server_);
  server_ = NULL;
  gdefcore_inst_destroy(inst_);
  inst_ = NULL;
  gdefstor_keystore_destroy(keys_);
  keys_ = NULL;
  static GDEFSTOR_KeyCipher cipher;
  gdefcore_subject_cipher(&cipher);
  ASSERT_EQ(GDEFSMEMORY_OK, gdefsmemory_keystore_create(&alloc, &cipher, &keys_));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_inst_open_keys(registry_, site_, keys_, root_, sizeof root_, "",
          0, NULL, &inst_));
  Listen(NULL);
  Refusing::fail() = true;
  testing::internal::CaptureStdout();
  const Reply reply = Get("/", std::string());
  const std::string out = testing::internal::GetCapturedStdout();
  Refusing::fail() = false;
  EXPECT_EQ(500, reply.status) << reply.raw;
  EXPECT_TRUE(Has(out, ("defiant-web subjects tenant=" + std::string(id_) +
                           " error=").c_str()))
      << out;
  EXPECT_EQ(200, Get("/", std::string()).status) << "it is tried again";
}

TEST_F(ViewsAdmin, AHostileValueIsInertInThePageThePreviewTheListAndTheFormats) {
  Open();
  Recipe(kHostile, kHostile);
  ASSERT_EQ(303, SaveNew(ada_, Of("bad", {{"col0_field", "title"}, {"col0_label", "<b>Head"},
                                             {"col1_field", "notes"}}))
                     .status);
  Reply page = Get("/v/bad", ada_);
  EXPECT_FALSE(Has(page.body, "<script>alert")) << page.body;
  EXPECT_FALSE(Has(page.body, "<b>Head"));
  EXPECT_TRUE(Has(page.body, "&lt;script&gt;"));
  /* The preview is what the template drew, as the text of a frame that runs and
   * posts nothing: none of it is markup of the admin page. */
  Reply prev = Preview("bad", ada_);
  EXPECT_EQ(200, prev.status);
  EXPECT_TRUE(Has(prev.body, "<h2>Preview</h2>"));
  EXPECT_TRUE(Has(prev.body, "<iframe class=\"preview\" title=\"Preview\" sandbox "
                             "width=\"100%\" height=\"400\" srcdoc=\"")) << prev.body;
  EXPECT_TRUE(Has(prev.body, "&amp;lt;script&amp;gt;")) << "escaped in the frame too";
  EXPECT_TRUE(Has(prev.body, "&lt;table class=&quot;view&quot;&gt;")) << prev.body;
  EXPECT_FALSE(Has(prev.body, "<table class=\"view\">")) << prev.body;
  EXPECT_FALSE(Has(prev.body, "<script>alert"));
  /* A hostile name is not a view's name and a hostile condition is refused, not run. */
  EXPECT_FALSE(Has(Get("/admin/views/%3Cscript%3E", ada_).body, "<script>"));
  Reply hostile_cond = SaveNew(ada_, Of("x", {{"col0_field", "title"},
      {"col0_label", "\"><script>l"}, {"filter1_condition", "</textarea><script>c"},
      {"sort0_name", "\"><script>n"}, {"sort0_label", "\"><script>s"},
      {"sort0_key0_path", "\"><script>k"}, {"arg0_name", "\"><script>a"},
      {"arg0_value", "</textarea><script>v"}, {"template", "\"><script>t"},
      {"list0_path", "\"><script>p"}, {"list0_trim", "</textarea><script>r"},
      {"filter2_name", "\"><script>f"}, {"permission", "\"><script>q"},
      {"rule0_path", "\"><script>u"}, {"action0_name", "\"><script>x"}}));
  EXPECT_TRUE(Has(hostile_cond.body, "Not saved: ")) << hostile_cond.body;
  EXPECT_TRUE(Has(hostile_cond.body, "&lt;/textarea&gt;&lt;script&gt;v")) << "typed text is kept";
  for (const char * raw : {"<script>l", "<script>c", "<script>n", "<script>s", "<script>k",
           "<script>a", "<script>v", "<script>t", "<script>p", "<script>r", "<script>f",
           "<script>q", "<script>u", "<script>x"}) {
    EXPECT_FALSE(Has(hostile_cond.body, raw)) << raw << " comes back escaped";
  }
  /* The list template, a CSV and a JSON of the same rows. */
  ASSERT_EQ(303, SaveNew(ada_, Of("bad-list", {{"col0_field", "title"}, {"template", "view-list"}}))
                     .status);
  Reply list = Get("/v/bad-list", ada_);
  EXPECT_TRUE(Has(list.body, "<ul class=\"view\">")) << list.body;
  EXPECT_FALSE(Has(list.body, "<script>alert")) << list.body;
  Permit("Export recipes", "export", NULL, {"admin"});
  ASSERT_EQ(303, SaveNew(ada_, Of("bad-json", {{"col0_field", "title"}, {"format", "json"}}))
                     .status);
  Reply json = Get("/v/bad-json", ada_);
  ASSERT_EQ(200, json.status) << json.raw;
  EXPECT_EQ("application/json; charset=utf-8", HeaderValue(json, "Content-Type"));
  EXPECT_EQ("attachment; filename=\"bad-json.json\"", HeaderValue(json, "Content-Disposition"));
  EXPECT_EQ("nosniff", HeaderValue(json, "X-Content-Type-Options"));
  EXPECT_EQ("no-store", HeaderValue(json, "Cache-Control"));
  EXPECT_FALSE(Has(json.body, "<script>")) << json.body;
}

TEST_F(ViewsAdmin, AFileIsWrittenOnlyForAnExportGrantAndAPreviewShowsItAsATable) {
  Open();
  Recipe("=1+1");
  ASSERT_EQ(303, SaveNew(ada_, Of("sheet", {{"col0_field", "title"}, {"format", "csv"}}))
                     .status);
  /* With no grant a file is a view that is not there, and the editor still previews it. */
  Reply none = Get("/v/sheet", ada_);
  EXPECT_EQ(404, none.status);
  EXPECT_EQ(Get("/v/nothing", ada_).raw, none.raw);
  EXPECT_EQ("", HeaderValue(none, "Content-Disposition"));
  Reply prev = Preview("sheet", ada_);
  EXPECT_TRUE(Has(prev.body, "&lt;td&gt;=1+1&lt;/td&gt;")) << prev.body;
  Permit("Export recipes", "export", NULL, {"admin"});
  Reply csv = Get("/v/sheet", ada_);
  ASSERT_EQ(200, csv.status) << csv.raw;
  EXPECT_EQ("text/csv; charset=utf-8", HeaderValue(csv, "Content-Type"));
  EXPECT_EQ("attachment; filename=\"sheet.csv\"", HeaderValue(csv, "Content-Disposition"));
  EXPECT_EQ("nosniff", HeaderValue(csv, "X-Content-Type-Options"));
  EXPECT_EQ("no-store", HeaderValue(csv, "Cache-Control"));
  EXPECT_EQ("title\r\n\"'=1+1\"\r\n", csv.body);
  EXPECT_EQ(404, Get("/v/sheet", "").status);
}

TEST_F(ViewsAdmin, AnArgumentNarrowsTheRowsFromTheUrlAndAPreviewTakesExampleValues) {
  Open();
  Recipe("Soup", "starter");
  Recipe("Stew", "main");
  Recipe("Roast", "main");
  ASSERT_EQ(303, SaveNew(ada_, Of("bycourse", {{"filter1_condition", "(= field.course $c)"},
                                    {"col0_field", "title"}, {"arg0_name", "c"},
                                    {"arg0_source", "exposed"}, {"arg0_value", "main"}}))
                     .status);
  Reply defaulted = Get("/v/bycourse", ada_);
  EXPECT_TRUE(Has(defaulted.body, "<td>Stew</td>")) << "the default of the argument" << defaulted.body;
  EXPECT_FALSE(Has(defaulted.body, "<td>Soup</td>"));
  Reply starters = Get("/v/bycourse?c=starter", ada_);
  EXPECT_TRUE(Has(starters.body, "<td>Soup</td>"));
  EXPECT_FALSE(Has(starters.body, "<td>Stew</td>"));
  EXPECT_TRUE(Has(starters.body, "method=\"get\" action=\"/v/bycourse\">"))
      << "an exposed argument is a form: " << starters.body;
  /* An empty value is one not given; a pair the view has no argument for changes nothing. */
  EXPECT_EQ(defaulted.body, Get("/v/bycourse?c=&utm_source=x", ada_).body);
  /* A value that tries to be part of the condition is only a value. */
  Reply sly = Get("/v/bycourse?c=%22%29%20%28%3D%20field.title%20%22Soup", ada_);
  EXPECT_EQ(200, sly.status);
  EXPECT_FALSE(Has(sly.body, "<td>Soup</td>")) << sly.body;
  Reply markup = Get("/v/bycourse?c=%22%3E%3Cscript%3E", ada_);
  EXPECT_EQ(200, markup.status);
  EXPECT_FALSE(Has(markup.body, "<script>")) << markup.body;
  Reply prev = Preview("bycourse", ada_, "&p_c=starter");
  EXPECT_TRUE(Has(prev.body, "&lt;td&gt;Soup&lt;/td&gt;")) << prev.body;
  EXPECT_FALSE(Has(prev.body, "&lt;td&gt;Stew&lt;/td&gt;"));
  Reply over = Preview("bycourse", ada_, "&p_c=" + std::string(257, 'a'));
  EXPECT_TRUE(Has(over.body, "An example value is longer")) << over.body;
  EXPECT_FALSE(Has(over.body, "<iframe"));
}

/* A query that cannot be read whole is not read at all: dropping a filter would widen. */
TEST_F(ViewsAdmin, AQueryThatCannotBeReadWholeIsNotFound) {
  Open();
  Recipe("Soup", "starter");
  Recipe("Stew", "main");
  Def d;
  d.conditions.push_back("(= field.course $c)");
  d.optional = {0, 1};
  d.args = {{"c", ""}};
  Save("narrow", d);
  /* CONTROL: without the argument both rows show, with it one. */
  Reply all = Get("/v/narrow", ada_);
  EXPECT_TRUE(Has(all.body, "Soup") && Has(all.body, "Stew")) << all.body;
  EXPECT_FALSE(Has(Get("/v/narrow?c=main", ada_).body, "Soup"));
  const Reply missing = Get("/v/nothing", ada_);
  EXPECT_EQ(200, Get(("/v/narrow?c=" + std::string(256, 'a')).c_str(), ada_).status);
  std::string many = "/v/narrow?c=main";
  for (int i = 0; i < 70; i++) {
    many += "&x" + std::to_string(i) + "=1";
  }
  for (const std::string & path : {"/v/narrow?c=" + std::string(257, 'a'),
           std::string("/v/narrow?c=%zz"), std::string("/v/narrow?c=%4"),
           std::string("/v/narrow?%zz=1"), std::string("/v/narrow?c=%FF"),
           std::string("/v/narrow?c=a%00b"), std::string("/v/narrow?page=x"),
           std::string("/v/narrow?page=-1"), std::string("/v/narrow?page=1000000000"),
           std::string("/v/narrow?sort=nope"), many}) {
    Reply r = Get(path.c_str(), ada_);
    EXPECT_EQ(404, r.status) << path;
    EXPECT_EQ(missing.raw, r.raw) << path;
  }
}

TEST_F(ViewsAdmin, EveryReasonAViewIsNotThereIsOneAnswer) {
  Open();
  Recipe("Soup", "main");
  const std::string nina = Person("nina", false);
  Grant("role-nina", std::string("read ") + kType);
  Permit("See course", "read", "course", {"admin"});
  Permit("See specials", "see.special", NULL, {"admin"});
  Def hidden;
  hidden.conditions.push_back("(= field.course \"main\")");
  Save("hidden", hidden);
  Def special;
  special.permission = "see.special";
  Save("special", special);
  Save("down", Def());
  Save("gone", Def());
  /* CONTROL: someone entitled has each of them, and nina a plain one. */
  for (const char * path : {"/v/hidden", "/v/special", "/v/down", "/v/gone"}) {
    EXPECT_EQ(200, Get(path, ada_).status) << path;
  }
  EXPECT_EQ(200, Get("/v/down", nina).status);
  Unpublish("down");
  Reply edit = Get("/admin/views/gone", ada_);
  ASSERT_EQ(303, PostRaw("/admin/views/gone", ada_,
      "token=" + TokenOf(edit.body, "delete") + "&do=delete&confirm=gone").status);
  const Reply missing = Get("/v/nothing", nina);
  ASSERT_EQ(404, missing.status);
  for (const char * path : {"/v/hidden", "/v/special", "/v/down", "/v/gone"}) {
    Reply r = Get(path, nina);
    EXPECT_EQ(404, r.status) << path;
    EXPECT_EQ(missing.raw, r.raw) << path;
  }
  /* Unpublished is not there for the editor either, and the preview still runs
   * what the form edits. */
  EXPECT_EQ(404, Get("/v/down", ada_).status);
  Reply prev = Preview("down", ada_);
  EXPECT_TRUE(Has(prev.body, "Soup")) << prev.body;
}

TEST_F(ViewsAdmin, AViewOverItsBudgetIsRefusedWithItsReasonAndOnlyToOneWhoMayRunIt) {
  Open();
  Recipe("Soup", "main", "one");
  Recipe("Stew", "main", "two");
  const std::string nina = Person("nina", false);
  Permit("See specials", "see.special", NULL, {"admin"});
  Def special;
  special.permission = "see.special";
  Save("special", special);
  Def all;
  all.fields.push_back({"notes", ""});
  Save("all", all);
  const Reply whole = Get("/v/all", ada_);
  ASSERT_EQ(200, whole.status);
  /* A visitor chooses no cap and no budget. */
  for (const char * path : {"/v/all?row_budget=1", "/v/all?list_cap=1", "/v/all?cap=1",
           "/v/all?limit=1"}) {
    Reply r = Get(path, ada_);
    EXPECT_EQ(200, r.status) << path;
    EXPECT_EQ(whole.body, r.body) << path;
  }
  Budget("1");
  Reply over = Get("/v/all", ada_);
  EXPECT_EQ(422, over.status) << over.raw;
  EXPECT_EQ("The view returns more rows than the site allows in one run.\n", over.body);
  EXPECT_EQ("text/plain; charset=utf-8", HeaderValue(over, "Content-Type"));
  EXPECT_EQ("no-store", HeaderValue(over, "Cache-Control"));
  EXPECT_EQ("nosniff", HeaderValue(over, "X-Content-Type-Options"));
  EXPECT_EQ(422, Get("/v/special", ada_).status);
  Reply blind = Get("/v/special", nina);
  EXPECT_EQ(404, blind.status) << "a 422 tells no one a view is there who may not run it";
  EXPECT_EQ(Get("/v/nothing", nina).raw, blind.raw);
  EXPECT_EQ(404, Get("/v/nothing", ada_).status);
  Reply prev = Preview("all", ada_);
  EXPECT_TRUE(Has(prev.body, "The view returns more rows than the site allows")) << prev.body;
  EXPECT_FALSE(Has(prev.body, "Soup"));
}

TEST_F(ViewsAdmin, APreviewRunsAsTheEditorAndSaysWhyABrokenViewDoesNotRun) {
  Open();
  Recipe("Soup");
  const std::string maker = Person("max", true);
  ASSERT_EQ(303, SaveNew(ada_, Recipes()).status);
  EXPECT_TRUE(Has(Preview("recipes", ada_).body, "Soup"));
  /* One who may edit views and read no recipe sees none. */
  Reply blind = Preview("recipes", maker);
  EXPECT_TRUE(Has(blind.body, "<p>0 rows match; 0 are shown.</p>")) << blind.body;
  EXPECT_FALSE(Has(blind.body, "Soup"));
  /* The type loses a field the view shows, by a restore or by a module; here the
   * definition stops resolving with the permission it names. */
  Permit("See specials", "see.special", NULL, {"admin"});
  Def d;
  d.permission = "see.special";
  Save("broken", d);
  GDEFCORE_Catalog * catalog = Catalog();
  ASSERT_EQ(GDEFCORE_OK, gdefcore_access_revoke(catalog, "admin", 5, "See specials", 12));
  gdefcore_catalog_destroy(catalog);
  Reply refused = Preview("broken", ada_);
  EXPECT_TRUE(Has(refused.body, "The saved view shows you nothing.")) << refused.body;
  EXPECT_FALSE(Has(refused.body, "Soup"));
}

/* Every member the form has an input for, set by code, is held by the form and
 * saved as it was; and so is a view at each of the core's caps. */
TEST_F(ViewsAdmin, WhatCodeCanBuildTheFormHoldsAndSavesUnchanged) {
  Open();
  UsePick();
  ASSERT_FALSE(HasFatalFailure());
  Permit("See specials", "see.special", NULL, {"admin"});
  Grant("admin", GDEFCORE_VIEW_UNCHECKED_LABEL);
  auto rule = [](const char * path, int unchecked, int unpublished) {
    GDEFCORE_ViewDef_PathRule r = {sizeof r, path, strlen(path), unchecked, unpublished};
    return r;
  };
  auto action = [](const char * name) {
    GDEFCORE_ViewDef_Action a = {sizeof a, name, strlen(name)};
    return a;
  };
  auto field = [](const char * path, const char * label) {
    GDEFCORE_ViewDef_Field f = {};
    f.size = sizeof f;
    f.path = path;
    f.path_len = strlen(path);
    f.label = label;
    f.label_len = label == NULL ? 0 : strlen(label);
    return f;
  };
  auto filter = [](const std::string & condition, int optional) {
    GDEFCORE_ViewDef_Filter f = {};
    f.size = sizeof f;
    f.condition = condition.data();
    f.condition_len = condition.size();
    f.optional = optional;
    return f;
  };
  auto key = [](const char * path, int descending) {
    GDEFCORE_ViewDef_SortKey k = {sizeof k, path, strlen(path), descending};
    return k;
  };
  auto sort = [](const char * name, const char * label, const GDEFCORE_ViewDef_SortKey * keys,
      size_t n) {
    GDEFCORE_ViewDef_Sort s = {sizeof s, name, strlen(name), label, strlen(label), keys, n};
    return s;
  };
  auto arg = [](const char * name, int source, const std::string & value) {
    GDEFCORE_ViewDef_Arg a = {sizeof a, name, strlen(name), source,
        value.empty() ? NULL : value.data(), value.size()};
    return a;
  };
  auto definition = [](const char * name, const char * base) {
    GDEFCORE_ViewDef def;
    gdefcore_viewdef_init(&def);
    def.name = name;
    def.name_len = strlen(name);
    def.base = base;
    def.base_len = strlen(base);
    return def;
  };

  /* Every member. */
  const std::string published = "(= state \"published\")";
  const std::string course = "(= field.course $c)";
  const std::string title = "(or (= field.title $t) (= field.title $f) (= (path \"@creator\") $me))";
  /* A line break a browser returns as CR LF, and one at the very start, which
   * the parser of a text area would drop. */
  const std::string lines = "two\nlines";
  const std::string leading = "\nled";
  const std::string none;
  const GDEFCORE_ViewDef_Field fields[3] = {field("title", "Heading A"), field("course", NULL),
      field("notes", "Notes")};
  /* A named filter, one parameter bound to an argument and one to a constant
   * of several lines. */
  const std::string constant = "\nnot\nthis";
  GDEFCORE_ViewDef_Binding bound[2] = {};
  bound[0] = {sizeof bound[0], "course", 6, "c", 1, NULL, 0};
  bound[1] = {sizeof bound[1], "not", 3, NULL, 0, constant.data(), constant.size()};
  GDEFCORE_ViewDef_Filter named = {};
  named.size = sizeof named;
  named.name = "pick.only";
  named.name_len = 9;
  named.bindings = bound;
  named.binding_count = 2;
  named.optional = 1;
  const GDEFCORE_ViewDef_Filter filters[4] = {filter(published, 0), filter(course, 1),
      filter(title, 0), named};
  /* A list with every setting. */
  const GDEFCORE_ViewDef_SortKey by_note[1] = {key("@value", 1)};
  const std::string trim = "(!= (path \"@value\") $t)";
  GDEFCORE_ViewDef_List notes = {};
  notes.size = sizeof notes;
  notes.path = "notes";
  notes.path_len = 5;
  notes.cap = 3;
  notes.sorts = by_note;
  notes.sort_count = 1;
  notes.trim = trim.data();
  notes.trim_len = trim.size();
  notes.optional = 1;
  const GDEFCORE_ViewDef_SortKey first[2] = {key("title", 1), key("course", 0)};
  const GDEFCORE_ViewDef_SortKey second[1] = {key("course", 1)};
  const GDEFCORE_ViewDef_Sort sorts[2] = {sort("by-title", "By title", first, 2),
      sort("by-course", "By course", second, 1)};
  const GDEFCORE_ViewDef_Arg args[4] = {arg("c", GDEFCORE_VIEW_SOURCE_EXPOSED, lines),
      arg("t", GDEFCORE_VIEW_SOURCE_URL, leading), arg("f", GDEFCORE_VIEW_SOURCE_FIXED, "x"),
      arg("me", GDEFCORE_VIEW_SOURCE_PRINCIPAL, none)};
  GDEFCORE_ViewDef every = definition("every", kType);
  every.fields = fields;
  every.field_count = 3;
  every.filters = filters;
  every.filter_count = 4;
  every.lists = &notes;
  every.list_count = 1;
  every.sorts = sorts;
  every.sort_count = 2;
  every.args = args;
  every.arg_count = 4;
  every.page_size = 7;
  every.template_name = "view-list";
  every.template_name_len = 9;
  const GDEFCORE_ViewDef_PathRule rules[2] = {rule("title", 1, 0), rule("@creator", 0, 1)};
  const GDEFCORE_ViewDef_Action actions[2] = {action("update"), action("delete")};
  every.rules = rules;
  every.rule_count = 2;
  every.actions = actions;
  every.action_count = 2;
  every.permission = "see.special";
  every.permission_len = 11;
  Stage(every);
  ASSERT_FALSE(HasFailure());
  SavedUnchanged("every");
  for (const auto & one : {std::make_pair("as-json", GDEFCORE_VIEWDEF_JSON),
           std::make_pair("as-csv", GDEFCORE_VIEWDEF_CSV)}) {
    GDEFCORE_ViewDef file = definition(one.first, kType);
    /* A file view's columns name value templates, one of them for each item. */
    GDEFCORE_ViewDef_Field written[2] = {field("title", NULL), field("notes", "Notes")};
    for (GDEFCORE_ViewDef_Field & w : written) {
      w.value_template = "value-upper";
      w.value_template_len = 11;
    }
    written[1].value_each = 1;
    file.fields = written;
    file.field_count = 2;
    file.filter_count = 0;
    file.filters = NULL;
    file.format = one.second;
    Stage(file);
    SavedUnchanged(one.first);
  }

  /* Checks off for the whole view, and for a path alone with nothing else. */
  {
    GDEFCORE_ViewDef off = definition("all-off", kType);
    off.fields = fields;
    off.field_count = 1;
    off.unchecked = 1;
    Stage(off);
    SavedUnchanged("all-off");
  }

  /* One edit of one member changes only it. */
  const std::string before = Stored("every");
  const Reply edit = Get("/admin/views/every", ada_);
  const Reply asked = Press(edit.body, "save", ada_, {{"col0_label", "Heading Z"}});
  ASSERT_TRUE(Asks(asked)) << asked.body;
  ASSERT_EQ(303, Press(asked.body, "save", ada_, {{"confirm_name", "every"}}).status);
  std::string after = Stored("every");
  EXPECT_NE(before, after);
  Replace(after, "Heading Z", "Heading A");
  EXPECT_EQ(before, after);

  /* At the caps, one view to a dimension. */
  std::vector<std::string> names;
  std::vector<GDEFCORE_Field> many;
  for (int i = 0; i < GDEFCORE_VIEWDEF_MAX_FIELDS; i++) {
    char name[8];
    snprintf(name, sizeof name, "f%02d", i);
    names.push_back(name);
  }
  for (const std::string & name : names) {
    many.push_back(Field(name.c_str(), 0, 0));
  }
  {
    GDEFCORE_Catalog * catalog = Catalog();
    ASSERT_EQ(GDEFCORE_OK, gdefcore_type_define(catalog, "site.wide", 9, GDEFCORE_TYPE_CONTENT,
                               many.data(), many.size()));
    Allow(catalog, "site.wide", "read", {"admin"});
    gdefcore_catalog_destroy(catalog);
  }
  std::vector<GDEFCORE_ViewDef_Field> wide;
  for (const std::string & name : names) {
    wide.push_back(field(name.c_str(), name.c_str()));
  }
  {
    GDEFCORE_ViewDef def = definition("cap-fields", "site.wide");
    def.fields = wide.data();
    def.field_count = wide.size();
    def.filter_count = 0;
    def.filters = NULL;
    Stage(def);
    SavedUnchanged("cap-fields");
    const Reply full = Get("/admin/views/cap-fields", ada_);
    EXPECT_TRUE(Has(full.body, "name=\"col63_field\""));
    EXPECT_FALSE(Has(full.body, "name=\"col64_field\"")) << "a full group draws no empty row";
    EXPECT_FALSE(Has(full.body, "value=\"add-col\""));
  }
  {
    /* Sixteen conditions of 4096 bytes: the body is over a form's 64 KiB.
     * A text constant is at most 256 bytes, so each is sixteen of them. */
    std::vector<std::string> conditions;
    std::vector<GDEFCORE_ViewDef_Filter> sixteen;
    for (int i = 0; i < GDEFCORE_VIEWDEF_MAX_FILTERS; i++) {
      std::string c = "(or";
      for (int k = 0; k < 15; k++) {
        c += " (= field.title \"" + std::string(236, (char)('a' + i)) + "\")";
      }
      const size_t rest = GDEFCORE_CONDITION_MAX_BYTES - c.size() - strlen(" (= field.title \"\"))");
      c += " (= field.title \"" + std::string(rest, 'x') + "\"))";
      conditions.push_back(c);
    }
    for (const std::string & c : conditions) {
      ASSERT_EQ((size_t)GDEFCORE_CONDITION_MAX_BYTES, c.size());
      sixteen.push_back(filter(c, 0));
    }
    GDEFCORE_ViewDef def = definition("cap-filters", kType);
    def.fields = fields;
    def.field_count = 1;
    def.filters = sixteen.data();
    def.filter_count = sixteen.size();
    Stage(def);
    SavedUnchanged("cap-filters");
    const Reply full = Get("/admin/views/cap-filters", ada_);
    EXPECT_FALSE(Has(full.body, "name=\"filter16_condition\""));
    EXPECT_FALSE(Has(full.body, "value=\"add-filter\""));
  }
  {
    std::vector<std::string> arg_names;
    std::vector<GDEFCORE_ViewDef_Arg> sixteen;
    const std::string value(4096, 'v');
    std::string any = "(or";
    for (int i = 0; i < GDEFCORE_VIEWDEF_MAX_ARGS; i++) {
      arg_names.push_back(std::string(1, (char)('a' + i)));
      any += " (= field.title $" + arg_names.back() + ")";
    }
    any += ")";
    for (const std::string & name : arg_names) {
      sixteen.push_back(arg(name.c_str(), GDEFCORE_VIEW_SOURCE_EXPOSED, value));
    }
    const GDEFCORE_ViewDef_Filter one = filter(any, 0);
    GDEFCORE_ViewDef def = definition("cap-args", kType);
    def.fields = fields;
    def.field_count = 1;
    def.filters = &one;
    def.filter_count = 1;
    def.args = sixteen.data();
    def.arg_count = sixteen.size();
    Stage(def);
    SavedUnchanged("cap-args");
    EXPECT_FALSE(Has(Get("/admin/views/cap-args", ada_).body, "value=\"add-arg\""));
  }
  {
    GDEFCORE_ViewDef_SortKey keys[GDEFCORE_VIEWDEF_MAX_SORTS][GDEFCORE_VIEWDEF_MAX_SORT_KEYS];
    std::vector<std::string> sort_names;
    std::vector<GDEFCORE_ViewDef_Sort> eight;
    for (int i = 0; i < GDEFCORE_VIEWDEF_MAX_SORTS; i++) {
      sort_names.push_back("s" + std::to_string(i));
      for (int k = 0; k < GDEFCORE_VIEWDEF_MAX_SORT_KEYS; k++) {
        keys[i][k] = key(names[(size_t)(i * 4 + k)].c_str(), k % 2);
      }
    }
    for (int i = 0; i < GDEFCORE_VIEWDEF_MAX_SORTS; i++) {
      eight.push_back(sort(sort_names[(size_t)i].c_str(), sort_names[(size_t)i].c_str(), keys[i],
          GDEFCORE_VIEWDEF_MAX_SORT_KEYS));
    }
    GDEFCORE_ViewDef def = definition("cap-sorts", "site.wide");
    def.fields = wide.data();
    def.field_count = 1;
    def.filter_count = 0;
    def.filters = NULL;
    def.sorts = eight.data();
    def.sort_count = eight.size();
    Stage(def);
    SavedUnchanged("cap-sorts");
    const Reply full = Get("/admin/views/cap-sorts", ada_);
    EXPECT_FALSE(Has(full.body, "value=\"add-sort\""));
    EXPECT_FALSE(Has(full.body, "name=\"sort0_key4_path\""));
  }
  {
    /* As many lists as a view takes, the first with as many keys. */
    std::vector<std::string> list_names;
    std::vector<GDEFCORE_Field> types;
    for (int i = 0; i < GDEFCORE_VIEWDEF_MAX_LISTS; i++) {
      char name[8];
      snprintf(name, sizeof name, "m%02d", i);
      list_names.push_back(name);
    }
    for (const std::string & name : list_names) {
      types.push_back(Field(name.c_str(), 0, 1));
    }
    GDEFCORE_Catalog * catalog = Catalog();
    ASSERT_EQ(GDEFCORE_OK, gdefcore_type_define(catalog, "site.lists", 10, GDEFCORE_TYPE_CONTENT,
                               types.data(), types.size()));
    Allow(catalog, "site.lists", "read", {"admin"});
    gdefcore_catalog_destroy(catalog);
    std::vector<GDEFCORE_ViewDef_Field> shown;
    std::vector<GDEFCORE_ViewDef_List> settings;
    const GDEFCORE_ViewDef_SortKey four[GDEFCORE_VIEWDEF_MAX_SORT_KEYS] = {key("@value", 1),
        key("@value", 0), key("@value", 1), key("@value", 0)};
    for (size_t i = 0; i < list_names.size(); i++) {
      shown.push_back(field(list_names[i].c_str(), NULL));
      GDEFCORE_ViewDef_List l = {};
      l.size = sizeof l;
      l.path = list_names[i].data();
      l.path_len = list_names[i].size();
      l.cap = i + 1;
      if (i == 0) {
        l.sorts = four;
        l.sort_count = GDEFCORE_VIEWDEF_MAX_SORT_KEYS;
      }
      settings.push_back(l);
    }
    GDEFCORE_ViewDef def = definition("cap-lists", "site.lists");
    def.fields = shown.data();
    def.field_count = shown.size();
    def.filter_count = 0;
    def.filters = NULL;
    def.lists = settings.data();
    def.list_count = settings.size();
    Stage(def);
    SavedUnchanged("cap-lists");
    const Reply full = Get("/admin/views/cap-lists", ada_);
    EXPECT_TRUE(Has(full.body, "name=\"list31_path\""));
    EXPECT_FALSE(Has(full.body, "name=\"list32_path\""));
    EXPECT_FALSE(Has(full.body, "value=\"add-list\""));
    EXPECT_FALSE(Has(full.body, "name=\"list0_key4_path\""));
  }
  {
    /* As many path rules and actions as a view takes. */
    std::vector<GDEFCORE_ViewDef_PathRule> off;
    for (int i = 0; i < GDEFCORE_VIEWDEF_MAX_RULES; i++) {
      off.push_back(rule(names[(size_t)i].c_str(), 1, 0));
    }
    GDEFCORE_ViewDef def = definition("cap-rules", "site.wide");
    def.fields = wide.data();
    def.field_count = wide.size();
    def.rules = off.data();
    def.rule_count = off.size();
    Stage(def);
    SavedUnchanged("cap-rules");
    const Reply full = Get("/admin/views/cap-rules", ada_);
    EXPECT_TRUE(Has(full.body, "name=\"rule31_path\""));
    EXPECT_FALSE(Has(full.body, "name=\"rule32_path\""));
    EXPECT_FALSE(Has(full.body, "value=\"add-rule\""));

    std::vector<std::string> action_names;
    std::vector<GDEFCORE_ViewDef_Action> eight;
    for (int i = 0; i < GDEFCORE_VIEWDEF_MAX_ACTIONS; i++) {
      action_names.push_back("act" + std::to_string(i));
    }
    for (const std::string & one : action_names) {
      eight.push_back(action(one.c_str()));
    }
    GDEFCORE_ViewDef acts = definition("cap-actions", kType);
    acts.fields = fields;
    acts.field_count = 1;
    acts.actions = eight.data();
    acts.action_count = eight.size();
    Stage(acts);
    SavedUnchanged("cap-actions");
    const Reply all = Get("/admin/views/cap-actions", ada_);
    EXPECT_TRUE(Has(all.body, "name=\"action7_name\""));
    EXPECT_FALSE(Has(all.body, "name=\"action8_name\""));
    EXPECT_FALSE(Has(all.body, "value=\"add-action\""));
  }
  {
    /* As many bindings as a module's filter declares parameters. */
    std::vector<std::string> params;
    std::vector<GDEFCORE_ViewDef_Binding> all;
    for (int i = 0; i < GDEFCORE_MODULE_FILTER_PARAMS_MAX; i++) {
      params.push_back(std::string(1, (char)('a' + i)));
    }
    for (const std::string & p : params) {
      all.push_back({sizeof(GDEFCORE_ViewDef_Binding), p.data(), p.size(), NULL, 0, "v", 1});
    }
    GDEFCORE_ViewDef_Filter one = {};
    one.size = sizeof one;
    one.name = "pick.wide";
    one.name_len = 9;
    one.bindings = all.data();
    one.binding_count = all.size();
    GDEFCORE_ViewDef def = definition("cap-bindings", kType);
    def.fields = fields;
    def.field_count = 1;
    def.filters = &one;
    def.filter_count = 1;
    Stage(def);
    SavedUnchanged("cap-bindings");
    const Reply full = Get("/admin/views/cap-bindings", ada_);
    EXPECT_TRUE(Has(full.body, "name=\"filter0_bind7_param\" value=\"h\" readonly"));
    EXPECT_FALSE(Has(full.body, "name=\"filter0_bind8_param\""));
  }
}

TEST_F(ViewsAdmin, ANamedFilterTakesARowForEachParameterItDeclares) {
  Open();
  UsePick();
  ASSERT_FALSE(HasFatalFailure());
  Recipe("Soup", "main");
  Recipe("Stew", "main");
  Recipe("Cake", "sweet");
  const Fields start = Of("picked", {{"col0_field", "title"}, {"arg0_name", "c"},
      {"arg0_source", "exposed"}, {"arg0_value", "main"}});
  /* A button draws a row for each parameter. */
  Fields typed = start;
  typed.push_back({"filter1_name", "pick.only"});
  const Reply blank = Get("/admin/views/+new", ada_);
  Reply page = Press(Press(blank.body, "add-filter", ada_).body, "add-col", ada_, typed);
  EXPECT_TRUE(Has(page.body, "name=\"filter1_bind0_param\" value=\"course\" readonly"))
      << page.body;
  EXPECT_TRUE(Has(page.body, "name=\"filter1_bind1_param\" value=\"not\" readonly"));
  EXPECT_FALSE(Has(page.body, "name=\"filter1_bind2_param\""));
  /* So does a refusal. */
  const Reply refused = SaveNew(ada_, typed);
  EXPECT_TRUE(Has(refused.body, "Not saved: ")) << refused.body;
  ASSERT_TRUE(Has(refused.body, "name=\"filter1_bind1_param\" value=\"not\"")) << refused.body;
  const Reply made = Press(refused.body, "save", ada_,
      {{"filter1_bind0_arg", "c"}, {"filter1_bind1_constant", "Stew"}});
  ASSERT_EQ(303, made.status) << made.body;
  const Reply shown = Get("/v/picked", ada_);
  EXPECT_TRUE(Has(shown.body, "<td>Soup</td>")) << shown.body;
  EXPECT_FALSE(Has(shown.body, "<td>Stew</td>")) << "the constant: " << shown.body;
  EXPECT_FALSE(Has(shown.body, "<td>Cake</td>")) << "the argument: " << shown.body;
  EXPECT_TRUE(Has(Get("/v/picked?c=sweet", ada_).body, "<td>Cake</td>"));
  SavedUnchanged("picked");

  const Reply edit = Get("/admin/views/picked", ada_);
  /* Another filter: a filled binding it does not have is kept for the core to
   * judge, an empty one goes. */
  const Reply kept = Press(edit.body, "save", ada_, {{"filter1_name", "pick.course"}});
  EXPECT_TRUE(Has(kept.body, "takes no parameter `not`")) << kept.body;
  EXPECT_TRUE(Has(kept.body, "name=\"filter1_bind1_param\" value=\"not\"")) << kept.body;
  const Reply dropped = Press(edit.body, "add-col", ada_,
      {{"filter1_name", "pick.course"}, {"filter1_bind1_constant", ""}});
  EXPECT_TRUE(Has(dropped.body, "name=\"filter1_bind0_param\" value=\"course\"")) << dropped.body;
  EXPECT_FALSE(Has(dropped.body, "name=\"filter1_bind1_param\"")) << dropped.body;
  const uint64_t version = Version("picked");
  const Reply narrowed = Press(edit.body, "save", ada_,
      {{"filter1_name", "pick.course"}, {"filter1_bind1_constant", ""}});
  ASSERT_EQ(303, narrowed.status) << narrowed.body;
  EXPECT_NE(version, Version("picked"));
  EXPECT_TRUE(Has(Get("/v/picked", ada_).body, "<td>Stew</td>"));
  /* Back to a condition: the rows of no filter go. */
  const Reply again = Get("/admin/views/picked", ada_);
  const Reply plain = Press(again.body, "save", ada_, {{"filter1_name", ""},
      {"filter1_condition", "(= field.course $c)"}, {"filter1_bind0_arg", ""}});
  ASSERT_EQ(303, plain.status) << plain.body;
  EXPECT_FALSE(Has(Get("/admin/views/picked", ada_).body, "filter1_bind0_param"));

  /* A view whose module is disabled keeps what it binds. */
  const Reply back = Press(Get("/admin/views/picked", ada_).body, "add-col", ada_,
      {{"filter1_name", "pick.only"}, {"filter1_condition", ""}});
  ASSERT_EQ(303, Press(back.body, "save", ada_,
                     {{"filter1_bind0_arg", "c"}, {"filter1_bind1_constant", "Stew"}})
                     .status);
  Module("pick", false);
  ASSERT_FALSE(HasFatalFailure());
  const Reply broken = Get("/admin/views/picked", ada_);
  EXPECT_TRUE(Has(broken.body, "This view does not run: ")) << broken.body;
  EXPECT_TRUE(Has(broken.body, "value=\"save\"")) << broken.body;
  const Reply button = Press(broken.body, "add-col", ada_, {{"filter1_bind1_constant", ""}});
  EXPECT_TRUE(Has(button.body, "name=\"filter1_bind0_arg\" value=\"c\"")) << button.body;
  EXPECT_TRUE(Has(button.body, "name=\"filter1_bind1_param\" value=\"not\"")) << button.body;
  const Reply no = Press(broken.body, "save", ada_);
  EXPECT_TRUE(Has(no.body, "there is no filter `pick.only`")) << no.body;
  EXPECT_TRUE(Has(no.body, "name=\"filter1_bind1_param\" value=\"not\"")) << no.body;
}

TEST_F(ViewsAdmin, ATrimmedAndCappedListShowsWhatItsSettingsSay) {
  Open();
  Noted("Soup", {"note-a", "note-x", "note-c", "note-b"});
  ASSERT_FALSE(HasFatalFailure());
  const Fields list = Of("noted", {{"col0_field", "title"}, {"col1_field", "notes"},
      {"list0_path", "notes"}, {"list0_cap", "2"}, {"list0_key0_path", "@value"},
      {"list0_key0_desc", "1"}, {"list0_trim", "(!= (path \"@value\") \"note-x\")"}});
  /* A cap that is not digits is the form's to refuse, never 0. */
  Fields bad = list;
  bad[5].second = "2x";
  const Reply refused = SaveNew(ada_, bad);
  EXPECT_TRUE(Has(refused.body, "Not saved: a list&#39;s cap is written in digits") ||
              Has(refused.body, "Not saved: a list's cap is written in digits"))
      << refused.body;
  EXPECT_TRUE(Has(refused.body, "name=\"list0_cap\" value=\"2x\"")) << refused.body;
  EXPECT_TRUE(NotThere(Get("/admin/views/noted", ada_)));
  const Reply made = SaveNew(ada_, list);
  ASSERT_EQ(303, made.status) << made.body;
  const Reply shown = Get("/v/noted", ada_);
  EXPECT_TRUE(Has(shown.body, "note-c")) << shown.body;
  EXPECT_TRUE(Has(shown.body, "note-b")) << shown.body;
  EXPECT_LT(shown.body.find("note-c"), shown.body.find("note-b")) << "the order: " << shown.body;
  EXPECT_FALSE(Has(shown.body, "note-a")) << "the cap: " << shown.body;
  EXPECT_FALSE(Has(shown.body, "note-x")) << "the trim: " << shown.body;
  SavedUnchanged("noted");

  /* The list's rows are added, moved and removed as the others are; one with
   * no text in it is none. */
  const Reply edit = Get("/admin/views/noted", ada_);
  Reply page = Press(edit.body, "add-list", ada_, {{"list1_path", "other"}});
  page = Press(page.body, "up-list-1", ada_, {{"list1_optional", "1"}});
  EXPECT_TRUE(Has(page.body, "name=\"list0_path\" value=\"other\"")) << page.body;
  EXPECT_TRUE(Has(page.body, "name=\"list1_key0_desc\" checked")) << page.body;
  EXPECT_FALSE(Has(page.body, "name=\"list1_optional\" checked")) << page.body;
  page = Press(page.body, "remove-list-0", ada_);
  EXPECT_TRUE(Has(page.body, "name=\"list0_path\" value=\"notes\"")) << page.body;
  /* An empty cap is the site's default, and an emptied row is no list. */
  ASSERT_EQ(303, Press(page.body, "save", ada_, {{"list0_cap", ""}}).status);
  EXPECT_TRUE(Has(Get("/admin/views/noted", ada_).body, "name=\"list0_cap\" value=\"\""));
  EXPECT_TRUE(Has(Get("/v/noted", ada_).body, "note-a"));
  const Reply last = Get("/admin/views/noted", ada_);
  /* A ticked box is a setting, so the row is not an empty one with it. */
  const Fields emptied = {{"list0_path", ""}, {"list0_key0_path", ""}, {"list0_trim", ""}};
  const Reply ticked = Press(last.body, "save", ada_, emptied);
  EXPECT_TRUE(Has(ticked.body, "a list row has settings and no path")) << ticked.body;
  Fields cleared = emptied;
  cleared.push_back({"list0_key0_desc", ""});
  ASSERT_EQ(303, Press(last.body, "save", ada_, cleared).status);
  EXPECT_TRUE(Has(Get("/v/noted", ada_).body, "note-x"));
}

TEST_F(ViewsAdmin, ARowButtonSavesNothingAndKeepsTheBaseRevision) {
  Open();
  ASSERT_EQ(303, SaveNew(ada_, Recipes()).status);
  const std::string stored = Stored("recipes");
  const uint64_t version = Version("recipes");
  const Reply edit = Get("/admin/views/recipes", ada_);
  const std::string token = TokenOf(edit.body, "save");
  ASSERT_FALSE(token.empty());
  const Reply added = Press(edit.body, "add-col", ada_, {{"col0_label", "Typed"}});
  ASSERT_EQ(200, added.status) << added.body;
  EXPECT_EQ(stored, Stored("recipes"));
  EXPECT_EQ(version, Version("recipes"));
  EXPECT_EQ(token, TokenOf(added.body, "save")) << "the token it was posted with";
  EXPECT_TRUE(Has(added.body, "name=\"col0_label\" value=\"Typed\"")) << added.body;
  EXPECT_TRUE(Has(added.body, "name=\"col3_field\"")) << "two empty rows now";
  EXPECT_FALSE(Has(added.body, "Not saved")) << added.body;
  /* The core's refusal carries the same token on. */
  const Reply refused = Press(added.body, "save", ada_, {{"col2_field", "nope"}});
  EXPECT_TRUE(Has(refused.body, "Not saved: ")) << refused.body;
  EXPECT_EQ(token, TokenOf(refused.body, "save"));

  /* Another editor saves. A row button, then Save, still does not overwrite it. */
  Def other;
  other.fields = {{"title", "Theirs"}};
  Save("recipes", other);
  const std::string theirs = Stored("recipes");
  const Reply later = Press(added.body, "add-filter", ada_);
  EXPECT_EQ(token, TokenOf(later.body, "save"));
  const Reply stale = Press(later.body, "save", ada_);
  EXPECT_TRUE(Has(stale.body, "changed while you were editing")) << stale.body;
  EXPECT_TRUE(Has(stale.body, "name=\"col0_label\" value=\"Typed\"")) << stale.body;
  EXPECT_EQ(token, TokenOf(stale.body, "save"));
  const Reply again = Press(stale.body, "save", ada_);
  EXPECT_TRUE(Has(again.body, "changed while you were editing")) << again.body;
  EXPECT_EQ(theirs, Stored("recipes"));

  /* A token that does not check is not answered with a good one around what it
   * posted: what was typed is shown in no form, and the page says so. */
  for (const char * path : {"/admin/views/recipes", "/admin/views/+new"}) {
    for (const char * button : {"save", "add-col", "preview"}) {
      if (std::string(path) == "/admin/views/+new" && std::string(button) == "preview") {
        continue;
      }
      Submitted form = Submit(added.body, button);
      ASSERT_TRUE(form.found) << button;
      for (auto & one : form.pairs) {
        if (one.first == "token") {
          one.second = "AAAA";
        }
      }
      const Reply bad = PostRaw(path, ada_, Body(form.pairs));
      EXPECT_EQ(200, bad.status) << button << bad.raw;
      EXPECT_TRUE(Has(bad.body, "out of date")) << button << bad.body;
      EXPECT_TRUE(Has(bad.body, "Compare with the stored view")) << button;
      EXPECT_TRUE(Has(bad.body, "name=\"col0_label\" value=\"Typed\"")) << button << bad.body;
      const std::string signed_again = "name=\"token\" value=\"" + token;
      EXPECT_FALSE(Has(bad.body, signed_again.c_str())) << button;
      EXPECT_FALSE(Has(bad.body, "name=\"do\"")) << "a redraw that can be saved: " << bad.body;
      EXPECT_EQ(theirs, Stored("recipes")) << button;
    }
  }
}

/* A form whose view another editor has renamed, or renamed and replaced, keeps
 * what was typed and saves nothing. */
TEST_F(ViewsAdmin, AFormOfARenamedViewKeepsWhatWasTypedAndSavesNothing) {
  Open();
  ASSERT_EQ(303, SaveNew(ada_, Recipes()).status);
  const Reply edit = Get("/admin/views/recipes", ada_);
  ASSERT_EQ(303,
      Press(edit.body, "save", ada_, {{"name", "dishes"}, {"old_name", "recipes"}}).status);
  const std::string theirs = Stored("dishes");
  for (int reused = 0; reused < 2; reused++) {
    if (reused) {
      ASSERT_EQ(303, SaveNew(ada_, Of("recipes", {{"col0_field", "course"}})).status);
    }
    const std::string other = reused ? Stored("recipes") : std::string();
    for (const char * button : {"save", "add-col", "preview"}) {
      const Reply gone = Press(edit.body, button, ada_, {{"col0_label", "Typed"}});
      EXPECT_EQ(200, gone.status) << button << reused << gone.raw;
      EXPECT_TRUE(Has(gone.body, "renamed or deleted")) << button << reused << gone.body;
      EXPECT_TRUE(Has(gone.body, "Nothing was saved")) << button << reused;
      EXPECT_TRUE(Has(gone.body, "name=\"col0_label\" value=\"Typed\"")) << button << gone.body;
      EXPECT_FALSE(Has(gone.body, "name=\"do\"")) << button << gone.body;
    }
    EXPECT_EQ(theirs, Stored("dishes"));
    if (reused) {
      EXPECT_EQ(other, Stored("recipes"));
    } else {
      EXPECT_TRUE(ViewId("recipes").empty());
    }
  }
  /* A post with no good token is told nothing of a view that is not there. */
  const Reply never = PostRaw("/admin/views/gone", ada_, "token=AAAA&do=delete");
  const Reply unsigned_ = PostRaw("/admin/views/gone", ada_, "token=AAAA&do=save");
  EXPECT_EQ(never.status, unsigned_.status) << unsigned_.body;
  EXPECT_EQ(never.body, unsigned_.body);
}

/* Preview is a button of the view's form: what is typed stays, and the saved
 * view is what runs. */
TEST_F(ViewsAdmin, APreviewKeepsWhatIsTypedAndRunsTheSavedView) {
  Open();
  Recipe("Soup");
  ASSERT_EQ(303, SaveNew(ada_, Recipes()).status);
  const std::string stored = Stored("recipes");
  const Reply edit = Get("/admin/views/recipes", ada_);
  const std::string token = TokenOf(edit.body, "save");
  const Reply shown =
      Press(edit.body, "preview", ada_, {{"col0_label", "Unsaved"}, {"limit", "7"}});
  ASSERT_EQ(200, shown.status) << shown.raw;
  EXPECT_TRUE(Has(shown.body, "<iframe")) << shown.body;
  EXPECT_TRUE(Has(shown.body, "not what is typed")) << shown.body;
  EXPECT_TRUE(Has(shown.body, "name=\"col0_label\" value=\"Unsaved\"")) << shown.body;
  EXPECT_TRUE(Has(shown.body, "name=\"limit\" value=\"7\"")) << shown.body;
  EXPECT_EQ(token, TokenOf(shown.body, "save")) << "the revision it was opened at";
  EXPECT_EQ(stored, Stored("recipes"));
  ASSERT_EQ(303, Press(shown.body, "save", ada_).status);
  EXPECT_TRUE(Has(Get("/admin/views/recipes", ada_).body, "value=\"Unsaved\""));
}

/* A ticked box or another setting on a row with no path or name is a reason to
 * refuse the save, not a row to drop. */
TEST_F(ViewsAdmin, ASettingOnARowWithNoPathOrNameIsRefused) {
  Open();
  const Reply form = Get("/admin/views/+new", ada_);
  const std::string token = "token=" + TokenOf(form.body, "save") + "&do=save&name=recipes";
  const std::pair<const char *, const char *> bad[] = {
      {"&rule0_unchecked=1", "a path rule row has a box ticked and no path"},
      {"&rule1_unpublished=1", "a path rule row has a box ticked and no path"},
      {"&filter1_optional=1", "neither a condition nor a name"},
      {"&list0_optional=1", "a list row has settings and no path"},
      {"&list0_path=tags&list0_key0_desc=1", "marked descending and has no path"},
      {"&sort0_key0_desc=1", "a sort key is marked descending and has no path"},
      {"&sort0_name=default&sort0_label=D&sort0_key0_path=title&sort0_key1_desc=1",
          "a sort key is marked descending and has no path"},
      {"&arg0_source=principal", "Not saved: "},
  };
  for (const auto & one : bad) {
    const Reply r = PostRaw("/admin/views/+new", ada_,
        token + Form(std::string("&col0_field=title") + one.first));
    EXPECT_EQ(200, r.status) << one.first;
    EXPECT_TRUE(Has(r.body, "Not saved: ")) << one.first << r.body;
    EXPECT_TRUE(Has(r.body, one.second)) << one.first << r.body;
    EXPECT_TRUE(ViewId("recipes").empty()) << one.first;
  }
  /* CONTROL: the rows as they are drawn empty are no setting. */
  ASSERT_EQ(303, PostRaw("/admin/views/+new", ada_,
                     token + Form("&col0_field=title&arg0_source=url&sort0_key0_path="))
                     .status);
}

/* A name taken out in a rename is said to be needed. */
TEST_F(ViewsAdmin, ARenameToNoNameSaysWhy) {
  Open();
  ASSERT_EQ(303, SaveNew(ada_, Recipes()).status);
  const Reply edit = Get("/admin/views/recipes", ada_);
  const Reply no = Press(edit.body, "save", ada_, {{"name", ""}, {"old_name", "recipes"}});
  EXPECT_EQ(200, no.status) << no.raw;
  EXPECT_TRUE(Has(no.body, "a view needs a name.")) << no.body;
}

/* Only one who may open these pages is given room for a view: anyone else's
 * post is held to a form's size. */
TEST_F(ViewsAdmin, APostOfAStrangersSizeIsHeldToAForms) {
  Open();
  const std::string eve = Person("eve", true);
  const std::string bob = Person("bob", false);
  const std::string body = "token=x&do=save&name=" + std::string(66u * 1024u, 'a');
  EXPECT_EQ(200, PostRaw("/admin/views/+new", ada_, body).status);
  EXPECT_EQ(200, PostRaw("/admin/views/+new", eve, body).status);
  EXPECT_EQ(400, PostRaw("/admin/views/+new", bob, body).status) << "no permission";
  EXPECT_EQ(400, PostRaw("/admin/views/+new", "", body).status) << "no session";
}

/* The preview of checks off is judged on the view previewed: a grant of it on
 * one view is none on another. */
TEST_F(ViewsAdmin, APreviewPermissionIsJudgedOnTheViewItself) {
  Open();
  Recipe("Soup", "main");
  const std::string eve = Person("eve", true);
  Def all;
  all.unchecked = 1;
  Save("one", all);
  Save("two", all);
  GDEFCORE_Catalog * catalog = Catalog();
  const std::string when = "(= field.name \"one\")";
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_access_grant_when(catalog, "role-eve", 8, GDEFCORE_VIEW_UNCHECKED_LABEL,
          strlen(GDEFCORE_VIEW_UNCHECKED_LABEL), when.data(), when.size(), "core.role", 9));
  gdefcore_catalog_destroy(catalog);
  EXPECT_TRUE(Has(Preview("one", eve).body, "<iframe")) << Preview("one", eve).body;
  const Reply no = Preview("two", eve);
  EXPECT_TRUE(Has(no.body, "a preview of it takes the permission")) << no.body;
  EXPECT_FALSE(Has(no.body, "<iframe")) << no.body;
}

/* A changed name, with the present one typed, renames the stored view: the
 * same entity, served under the new name only. */
TEST_F(ViewsAdmin, ARenameKeepsTheViewAndFreesTheOldName) {
  Open();
  Recipe("Soup");
  ASSERT_EQ(303, SaveNew(ada_, Recipes()).status);
  const std::string id = ViewId("recipes");
  ASSERT_FALSE(id.empty());
  const std::string stored = Stored("recipes");
  const Reply edit = Get("/admin/views/recipes", ada_);
  EXPECT_TRUE(Has(edit.body, "name=\"name\" value=\"recipes\">")) << edit.body;
  EXPECT_TRUE(Has(edit.body, "<code>/v/recipes</code> stops answering")) << edit.body;
  EXPECT_FALSE(Has(Get("/admin/views/+new", ada_).body, "name=\"old_name\""));

  /* Without the present name, or with another, nothing changes. */
  for (const char * typed : {"", "dishes", "recipe", "Recipes"}) {
    const Reply no = Press(edit.body, "save", ada_, {{"name", "dishes"}, {"old_name", typed}});
    EXPECT_EQ(200, no.status) << "a rename without the present name: " << typed << no.body;
    EXPECT_TRUE(Has(no.body, "type its present name")) << typed << no.body;
    EXPECT_EQ(stored, Stored("recipes")) << typed;
    EXPECT_TRUE(ViewId("dishes").empty()) << typed;
    EXPECT_TRUE(Has(no.body, "action=\"/admin/views/recipes\"")) << typed << no.body;
    EXPECT_TRUE(Has(no.body, "name=\"name\" value=\"dishes\">")) << typed << no.body;
    EXPECT_FALSE(Has(no.body, "action=\"/admin/views/dishes\"")) << typed << no.body;
    EXPECT_TRUE(Has(no.body, "href=\"/v/recipes\"")) << typed << no.body;
  }
  /* A row button keeps what was typed for it. */
  const Reply button =
      Press(edit.body, "add-col", ada_, {{"name", "dishes"}, {"old_name", "recipes"}});
  EXPECT_TRUE(Has(button.body, "name=\"old_name\" value=\"recipes\">")) << button.body;
  EXPECT_EQ(stored, Stored("recipes"));

  const Reply renamed = Press(button.body, "save", ada_);
  ASSERT_EQ(303, renamed.status) << renamed.body;
  EXPECT_EQ("/admin/views/dishes", HeaderValue(renamed, "Location"));
  ASSERT_EQ(id, ViewId("dishes")) << "the entity the view had";
  EXPECT_TRUE(ViewId("recipes").empty()) << "no second view";
  EXPECT_TRUE(Has(Get("/v/dishes", ada_).body, "<td>Soup</td>"));
  EXPECT_EQ(404, Get("/v/recipes", ada_).status);
  EXPECT_TRUE(NotThere(Get("/admin/views/recipes", ada_)));

  /* A name another view has is the core's to refuse; the form still posts to
   * the view's own page, where another name is then taken. */
  ASSERT_EQ(303, SaveNew(ada_, Of("other", {{"col0_field", "title"}})).status);
  const std::string other = Stored("other");
  const Reply second = Get("/admin/views/dishes", ada_);
  const Reply taken =
      Press(second.body, "save", ada_, {{"name", "other"}, {"old_name", "dishes"}});
  EXPECT_EQ(200, taken.status) << taken.body;
  EXPECT_TRUE(Has(taken.body, "Not saved: ")) << taken.body;
  EXPECT_TRUE(Has(taken.body, "action=\"/admin/views/dishes\"")) << taken.body;
  EXPECT_EQ(other, Stored("other"));
  EXPECT_EQ(id, ViewId("dishes"));
  const Reply soups = Press(taken.body, "save", ada_, {{"name", "soups"}});
  ASSERT_EQ(303, soups.status) << soups.body;
  EXPECT_EQ(id, ViewId("soups"));

  /* A view code called `new` is a view; a new one is made at `+new`. */
  Def built;
  Save("new", built);
  const std::string its = ViewId("new");
  const Reply page = Get("/admin/views/new", ada_);
  ASSERT_TRUE(Has(page.body, "action=\"/admin/views/new\"")) << page.body;
  EXPECT_TRUE(Has(page.body, "value=\"delete\"")) << page.body;
  SavedUnchanged("new");
  const Reply moved =
      Press(Get("/admin/views/new", ada_).body, "save", ada_,
          {{"name", "old"}, {"old_name", "new"}});
  ASSERT_EQ(303, moved.status) << moved.body;
  EXPECT_EQ(its, ViewId("old"));
  EXPECT_TRUE(NotThere(Get("/admin/views/new", ada_)));
  ASSERT_EQ(303, SaveNew(ada_, Of("new", {{"col0_field", "title"}})).status);
  EXPECT_NE(its, ViewId("new"));

  /* Renaming a view with checks off is confirmed as any save of it is, by the
   * new name. */
  Grant("admin", GDEFCORE_VIEW_UNCHECKED_LABEL);
  ASSERT_EQ(303, Press(SaveNew(ada_, Of("open", {{"col0_field", "title"}, {"unchecked", "1"}})).body,
                     "save", ada_, {{"confirm_name", "open"}})
                     .status);
  const std::string open = ViewId("open");
  const Reply asked = Press(Get("/admin/views/open", ada_).body, "save", ada_,
      {{"name", "wide"}, {"old_name", "open"}});
  ASSERT_TRUE(Asks(asked)) << asked.body;
  EXPECT_TRUE(Has(asked.body, "View `wide`: access checks are off")) << asked.body;
  EXPECT_TRUE(ViewId("wide").empty());
  const Reply early = Press(asked.body, "save", ada_, {{"confirm_name", "open"}});
  ASSERT_TRUE(Asks(early)) << early.body;
  EXPECT_TRUE(ViewId("wide").empty());
  const Reply done = Press(early.body, "save", ada_, {{"confirm_name", "wide"}});
  ASSERT_EQ(303, done.status) << done.body;
  EXPECT_EQ(open, ViewId("wide"));
  EXPECT_TRUE(ViewId("open").empty());
}

/* A save that turns access checks off stores nothing until what the core says it
 * does has been shown and sent back with the view's name typed. */
TEST_F(ViewsAdmin, ChecksOffIsSavedOnlyAfterItsLinesAreShownAndTheNameTyped) {
  Open();
  Recipe("Soup", "main");
  Grant("admin", GDEFCORE_VIEW_UNCHECKED_LABEL);
  const std::string eve = Person("eve", true);
  const Fields open = Of("open", {{"col0_field", "title"}, {"unchecked", "1"}});
  const std::string lines =
      "core.viewdef\nView `open`: access checks are off for the whole view.";
  Reply asked = SaveNew(ada_, open);
  ASSERT_TRUE(Asks(asked)) << asked.body;
  EXPECT_TRUE(Has(asked.body, "High risk")) << asked.body;
  EXPECT_TRUE(Has(asked.body, ("<pre>" + lines + "</pre>").c_str())) << asked.body;
  EXPECT_TRUE(Has(asked.body, "Not saved yet")) << asked.body;
  EXPECT_TRUE(NotThere(Get("/admin/views/open", ada_)));
  /* The lines sent back with no name, and with a wrong one. */
  for (const char * typed : {"", "ope", "open ", "Open"}) {
    const Reply again = Press(asked.body, "save", ada_, {{"confirm_name", typed}});
    ASSERT_TRUE(Asks(again)) << typed << again.body;
    EXPECT_TRUE(Has(again.body, "name was not typed")) << typed << again.body;
    EXPECT_TRUE(NotThere(Get("/admin/views/open", ada_))) << typed;
  }
  /* A row button keeps nothing of it and stores nothing. */
  const Reply button = Press(asked.body, "add-col", ada_, {{"confirm_name", "open"}});
  EXPECT_FALSE(Has(button.body, "confirm_lines")) << button.body;
  EXPECT_TRUE(NotThere(Get("/admin/views/open", ada_)));
  const Reply saved = Press(asked.body, "save", ada_, {{"confirm_name", "open"}});
  ASSERT_EQ(303, saved.status) << saved.body;
  GDEFCORE_ViewDef * made = Definition("open");
  ASSERT_NE(nullptr, made);
  EXPECT_EQ(1, made->unchecked);
  gdefcore_viewdef_def_free(made);

  /* The definition changed after its lines were shown: new lines, not a save. */
  Reply ruled = SaveNew(ada_, Of("ruled",
      {{"col0_field", "title"}, {"col1_field", "course"}, {"rule0_path", "title"},
          {"rule0_unchecked", "1"}}));
  ASSERT_TRUE(Asks(ruled)) << ruled.body;
  const Reply changed = Press(ruled.body, "save", ada_,
      {{"rule0_path", "course"}, {"confirm_name", "ruled"}});
  ASSERT_TRUE(Asks(changed)) << changed.body;
  EXPECT_TRUE(Has(changed.body, "is not what was shown")) << changed.body;
  EXPECT_TRUE(Has(changed.body, "are off for `course`.</pre>")) << changed.body;
  EXPECT_TRUE(NotThere(Get("/admin/views/ruled", ada_)));
  ASSERT_EQ(303, Press(changed.body, "save", ada_, {{"confirm_name", "ruled"}}).status);

  /* The confirmation keeps the token, so another editor's save is not lost. */
  const Reply edit = Get("/admin/views/ruled", ada_);
  const Reply second = Press(edit.body, "save", ada_);
  ASSERT_TRUE(Asks(second)) << second.body;
  EXPECT_EQ(TokenOf(edit.body, "save"), TokenOf(second.body, "save"));
  Def other;
  other.fields = {{"title", "Theirs"}};
  Save("ruled", other);
  const std::string theirs = Stored("ruled");
  const Reply stale = Press(second.body, "save", ada_, {{"confirm_name", "ruled"}});
  EXPECT_TRUE(Has(stale.body, "changed while you were editing")) << stale.body;
  EXPECT_EQ(theirs, Stored("ruled"));

  /* Without the permission the core refuses before a line is built. */
  const Reply refused = SaveNew(eve, Of("mine", {{"col0_field", "title"}, {"unchecked", "1"}}));
  EXPECT_TRUE(Has(refused.body, "Not saved: ")) << refused.body;
  EXPECT_TRUE(Has(refused.body, GDEFCORE_VIEW_UNCHECKED)) << refused.body;
  EXPECT_FALSE(Has(refused.body, "confirm_lines")) << refused.body;
  EXPECT_TRUE(NotThere(Get("/admin/views/mine", ada_)));
  const std::string stored = Stored("open");
  const uint64_t version = Version("open");
  const Reply theirs_open = Get("/admin/views/open", eve);
  const Reply no = Press(theirs_open.body, "save", eve);
  EXPECT_TRUE(Has(no.body, "Not saved: ")) << no.body;
  EXPECT_FALSE(Has(no.body, "confirm_lines")) << no.body;
  /* Nor with the lines and the name made up. */
  Submitted forged = Submit(theirs_open.body, "save");
  forged.pairs.push_back({"confirm_lines", lines});
  forged.pairs.push_back({"confirm_name", "open"});
  EXPECT_TRUE(Has(PostRaw("/admin/views/open", eve, Body(forged.pairs)).body, "Not saved: "));
  EXPECT_EQ(stored, Stored("open"));
  EXPECT_EQ(version, Version("open"));
}

/* A confirmation line holds what a path holds: a reverse step's angle brackets
 * are text in it, and it comes back as it was. */
TEST_F(ViewsAdmin, ConfirmationLinesAreShownAsText) {
  Open();
  Grant("admin", GDEFCORE_VIEW_UNCHECKED_LABEL);
  static const char * const targets[] = {"site.recipe"};
  static const size_t lens[] = {11};
  GDEFCORE_Field review[2] = {Field("body", 0, 0), Field("about", 0, 0)};
  review[1].type = GDEFSTOR_FIELD_REFERENCE;
  review[1].targets = targets;
  review[1].target_lens = lens;
  review[1].target_count = 1;
  GDEFCORE_Catalog * catalog = Catalog();
  ASSERT_EQ(GDEFCORE_OK, gdefcore_type_define(catalog, "site.review", 11, GDEFCORE_TYPE_CONTENT,
                             review, 2));
  Allow(catalog, "site.review", "read", {"admin"});
  gdefcore_catalog_destroy(catalog);
  const Reply asked = SaveNew(ada_, Of("reviewed",
      {{"col0_field", "title"}, {"col1_field", "<site.review:about>.body"},
          {"rule0_path", "<site.review:about>"}, {"rule0_unchecked", "1"}}));
  ASSERT_TRUE(Asks(asked)) << asked.body;
  EXPECT_TRUE(Has(asked.body, "off for `&lt;site.review:about&gt;`")) << asked.body;
  EXPECT_FALSE(Has(asked.body, "<site.review")) << asked.body;
  const Reply saved = Press(asked.body, "save", ada_, {{"confirm_name", "reviewed"}});
  ASSERT_EQ(303, saved.status) << saved.body;
}

/* A preview of a view with checks off takes the permission writing one would:
 * to anyone else it shows no row. */
TEST_F(ViewsAdmin, APreviewWithChecksOffTakesThePermission) {
  Open();
  Recipe("Soup", "main");
  const std::string eve = Person("eve", true);
  Def all;
  all.unchecked = 1;
  Save("all", all);
  Def path;
  path.rule = "title";
  Save("path", path);
  Def plain;
  Save("plain", plain);
  for (const char * name : {"all", "path"}) {
    const Reply no = Preview(name, eve);
    ASSERT_EQ(200, no.status) << name;
    EXPECT_TRUE(Has(no.body, "a preview of it takes the permission " GDEFCORE_VIEW_UNCHECKED)) << name << no.body;
    EXPECT_FALSE(Has(no.body, "<iframe")) << name << no.body;
    EXPECT_FALSE(Has(no.body, "rows match")) << name << no.body;
    EXPECT_FALSE(Has(no.body, "Soup")) << name << no.body;
  }
  /* CONTROL: checks on, the same person is shown the view as run for them. */
  EXPECT_FALSE(Has(Preview("plain", eve).body, "a preview of it takes"));
  Grant("admin", GDEFCORE_VIEW_UNCHECKED_LABEL);
  for (const char * name : {"all", "path"}) {
    const Reply yes = Preview(name, ada_);
    EXPECT_TRUE(Has(yes.body, "<iframe")) << name << yes.body;
    EXPECT_TRUE(Has(yes.body, "1 rows match")) << name << yes.body;
  }
}

TEST_F(ViewsAdmin, RowsAreAddedRemovedAndMovedInOrder) {
  Open();
  /* What the named inputs of a page hold, in order. */
  auto held = [](const Reply & page, const std::string & prefix, const std::string & suffix) {
    std::string out;
    for (const auto & one : Submit(page.body, "save").pairs) {
      const std::string & n = one.first;
      if (n.size() > prefix.size() + suffix.size() && n.compare(0, prefix.size(), prefix) == 0 &&
          n.compare(n.size() - suffix.size(), suffix.size(), suffix) == 0 && !one.second.empty()) {
        out += one.second + ";";
      }
    }
    return out;
  };
  const Reply blank = Get("/admin/views/+new", ada_);
  EXPECT_FALSE(Has(blank.body, "name=\"col1_field\"")) << "one empty row";
  Reply page = Press(blank.body, "add-col", ada_, {{"col0_field", "title"}});
  page = Press(page.body, "add-col", ada_, {{"col1_field", "course"}});
  page = Press(page.body, "add-col", ada_, {{"col2_field", "notes"}});
  EXPECT_EQ("title;course;notes;", held(page, "col", "_field"));
  page = Press(page.body, "up-col-2", ada_);
  EXPECT_EQ("title;notes;course;", held(page, "col", "_field"));
  page = Press(page.body, "remove-col-0", ada_);
  EXPECT_EQ("notes;course;", held(page, "col", "_field"));
  EXPECT_FALSE(Has(page.body, "value=\"up-col-0\""));
  /* A row emptied by hand goes, and a button still means the row it was on. */
  page = Press(page.body, "add-col", ada_, {{"col2_field", "title"}});
  page = Press(page.body, "remove-col-2", ada_, {{"col0_field", ""}});
  EXPECT_EQ("course;", held(page, "col", "_field"));

  page = Press(page.body, "add-filter", ada_, {{"filter1_condition", "(= field.course \"a\")"}});
  page = Press(page.body, "up-filter-1", ada_, {{"filter1_optional", "1"}});
  EXPECT_EQ("(= field.course \"a\");(= state \"published\");", held(page, "filter", "_condition"));
  EXPECT_TRUE(Has(page.body, "name=\"filter0_optional\" checked")) << "its box goes with it";
  EXPECT_FALSE(Has(page.body, "name=\"filter1_optional\" checked"));
  page = Press(page.body, "remove-filter-1", ada_);
  EXPECT_EQ("(= field.course \"a\");", held(page, "filter", "_condition"));

  page = Press(page.body, "add-sort", ada_,
      {{"sort0_name", "one"}, {"sort0_label", "One"}, {"sort0_key0_path", "title"}});
  page = Press(page.body, "add-sort", ada_,
      {{"sort1_name", "two"}, {"sort1_label", "Two"}, {"sort1_key0_path", "course"},
          {"sort1_key0_desc", "1"}});
  page = Press(page.body, "up-sort-1", ada_);
  EXPECT_EQ("two;one;", held(page, "sort", "_name"));
  EXPECT_EQ("course;title;", held(page, "sort", "_path"));
  EXPECT_TRUE(Has(page.body, "name=\"sort0_key0_desc\" checked"));
  page = Press(page.body, "remove-sort-0", ada_);
  EXPECT_EQ("one;", held(page, "sort", "_name"));

  page = Press(page.body, "add-arg", ada_, {{"arg0_name", "a"}, {"arg0_source", "fixed"}});
  page = Press(page.body, "add-arg", ada_, {{"arg1_name", "b"}});
  page = Press(page.body, "up-arg-1", ada_);
  EXPECT_EQ("b;a;", held(page, "arg", "_name"));
  EXPECT_EQ("url;fixed;", held(page, "arg", "_source").substr(0, 10));
  page = Press(page.body, "remove-arg-0", ada_);
  EXPECT_EQ("a;", held(page, "arg", "_name"));
  page = Press(page.body, "add-rule", ada_, {{"rule0_path", "title"}, {"rule0_unchecked", "1"}});
  page = Press(page.body, "add-rule", ada_,
      {{"rule1_path", "@creator"}, {"rule1_unpublished", "1"}});
  page = Press(page.body, "up-rule-1", ada_);
  EXPECT_EQ("@creator;title;", held(page, "rule", "_path"));
  EXPECT_TRUE(Has(page.body, "name=\"rule0_unpublished\" checked")) << page.body;
  EXPECT_TRUE(Has(page.body, "name=\"rule1_unchecked\" checked")) << page.body;
  EXPECT_FALSE(Has(page.body, "name=\"rule0_unchecked\" checked"));
  EXPECT_FALSE(Has(page.body, "name=\"rule1_unpublished\" checked"));
  page = Press(page.body, "remove-rule-0", ada_);
  EXPECT_EQ("title;", held(page, "rule", "_path"));
  page = Press(page.body, "add-action", ada_, {{"action0_name", "update"}});
  page = Press(page.body, "add-action", ada_, {{"action1_name", "delete"}});
  page = Press(page.body, "up-action-1", ada_);
  EXPECT_EQ("delete;update;", held(page, "action", "_name"));
  page = Press(page.body, "remove-action-0", ada_);
  EXPECT_EQ("update;", held(page, "action", "_name"));
  EXPECT_TRUE(NotThere(Get("/admin/views/recipes", ada_))) << "nothing was stored";
}

/* A post that no drawn form makes: every pair is accounted for. */
TEST_F(ViewsAdmin, APostTheFormHasNoPlaceForIsRefused) {
  Open();
  const Reply form = Get("/admin/views/+new", ada_);
  const std::string token = "token=" + TokenOf(form.body, "save") + "&do=save&name=recipes";
  const std::pair<const char *, const char *> bad[] = {
      {"&published=1", "a field it does not have"},
      {"&col0_fields=title", "a field it does not have"},
      {"&col00_label=x", "a field it does not have"},
      {"&sort0_keyx_path=title", "a field it does not have"},
      {"&col1_field=course&col1_field=notes", "a field twice"},
      {"&filter0_optional=1&filter0_optional=1", "a field twice"},
      {"&name=other", "a field twice"},
      {"&col64_field=course", "more rows than a view takes"},
      {"&filter16_condition=x", "more rows than a view takes"},
      {"&sort8_name=x", "more rows than a view takes"},
      {"&sort0_key4_path=x", "more rows than a view takes"},
      {"&arg16_name=x", "more rows than a view takes"},
      {"&col1_field=a%00b", "a zero byte"},
      {"&col1_field=%zz", "does not decode"},
      {"&list32_path=x", "more rows than a view takes"},
      {"&list0_key4_path=x", "more rows than a view takes"},
      {"&filter0_bind16_arg=x", "more rows than a view takes"},
      {"&filter0_bind0_other=x", "a field it does not have"},
      {"&filter0_bind0_arg=x&filter0_bind0_arg=y", "a field twice"},
      {"&list0_optional=1&list0_optional=1", "a field twice"},
      {"&rule32_path=x", "more rows than a view takes"},
      {"&action8_name=x", "more rows than a view takes"},
      {"&rule0_other=1", "a field it does not have"},
      {"&action0_path=x", "a field it does not have"},
      {"&unchecked=1&unchecked=1", "a field twice"},
      {"&rule0_unchecked=1&rule0_unchecked=1", "a field twice"},
      {"&rule0_unpublished=1&rule0_unpublished=1", "a field twice"},
      {"&confirm_name=a&confirm_name=b", "a field twice"},
      {"&confirm_lines=a&confirm_lines=b", "a field twice"},
  };
  for (const auto & one : bad) {
    const Reply r = PostRaw("/admin/views/+new", ada_,
        token + Form(std::string("&col0_field=title") + one.first));
    EXPECT_EQ(200, r.status) << one.first;
    EXPECT_TRUE(Has(r.body, "Not saved: ")) << one.first << r.body;
    EXPECT_TRUE(Has(r.body, one.second)) << one.first << r.body;
    EXPECT_TRUE(NotThere(Get("/admin/views/recipes", ada_))) << one.first;
  }
  /* A missing index hides nothing after it. */
  const Reply gap = PostRaw("/admin/views/+new", ada_,
      token + Form("&col0_field=title&col5_field=course"));
  ASSERT_EQ(303, gap.status) << gap.body;
  EXPECT_TRUE(Has(Get("/admin/views/recipes", ada_).body, "name=\"col1_field\" value=\"course\""));
}

TEST_F(ViewsAdmin, APagerAndAFilterFormKeepTheVisitorsLanguage) {
  Open();
  for (int i = 0; i < 3; i++) {
    Recipe("Dish " + std::to_string(i), "a&b");
  }
  ASSERT_EQ(303, SaveNew(ada_, Of("small", {{"limit", "2"},
                                    {"filter1_condition", "(= field.course $c)"},
                                    {"col0_field", "title"}, {"arg0_name", "c"},
                                    {"arg0_source", "exposed"}, {"arg0_value", "main"}}))
                     .status);
  GDEFCORE_Catalog * catalog = Catalog();
  Languages(catalog, "en fr");
  Reply page = Get("/fr/v/small?c=a%26b", ada_);
  ASSERT_EQ(200, page.status) << page.raw;
  EXPECT_EQ("fr", HeaderValue(page, "Content-Language"));
  EXPECT_TRUE(Has(page.body, "<html lang=\"fr\">")) << page.body;
  EXPECT_TRUE(Has(page.body, "method=\"get\" action=\"/fr/v/small\">")) << page.body;
  /* What the visitor chose goes on to the next page, encoded. */
  EXPECT_TRUE(Has(page.body, "href=\"/fr/v/small?c=a%26b&amp;page=2\"")) << page.body;
  /* With the language in the query, the form carries it too. */
  GDEFCORE_Changeset * cs = NULL;
  const char * methods = "core.url_prefix core.query core.browser";
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog, NULL, 0, &cs));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_settings_stage(cs, GDEFCORE_SETTING_LANGUAGE_METHODS,
          strlen(GDEFCORE_SETTING_LANGUAGE_METHODS), methods, strlen(methods),
          NULL));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, "core.setting", 12));
  gdefcore_changeset_destroy(cs);
  page = Get("/v/small?c=a%26b&language=fr", ada_);
  ASSERT_EQ(200, page.status) << page.raw;
  EXPECT_TRUE(Has(page.body, "action=\"/v/small\"><input type=\"hidden\" name=\"language\" "
                             "value=\"fr\">"))
      << page.body;
  EXPECT_TRUE(Has(page.body, "href=\"/v/small?c=a%26b&amp;page=2&amp;language=fr\""))
      << page.body;
  gdefcore_catalog_destroy(catalog);
}

TEST_F(ViewsAdmin, AFilterFormDoesNotEncodeAQueryValueTwice) {
  Open();
  Recipe("Soup", "a");
  ASSERT_EQ(303, SaveNew(ada_, Of("small", {{"filter1_condition", "(= field.course $c)"},
                                    {"col0_field", "title"}, {"arg0_name", "c"},
                                    {"arg0_source", "exposed"}, {"arg0_value", "a"}}))
                     .status);
  GDEFCORE_Catalog * catalog = Catalog();
  Languages(catalog, "en fr");
  UseHost();
  GDEFCORE_Language_Method m;
  memset(&m, 0, sizeof m);
  m.size = sizeof m;
  m.name = "host.where";
  m.name_len = 10;
  m.label = "Where";
  m.detect = DetectWhere;
  m.link = LinkWhere;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_host_add_language_method(host_, &m));
  GDEFCORE_Changeset * cs = NULL;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog, NULL, 0, &cs));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_settings_stage(cs, GDEFCORE_SETTING_LANGUAGE_METHODS,
          strlen(GDEFCORE_SETTING_LANGUAGE_METHODS), "host.where", 10, NULL));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, "core.setting", 12));
  gdefcore_changeset_destroy(cs);
  const Reply page = Get("/v/small?where=x", ada_);
  ASSERT_EQ(200, page.status) << page.raw;
  EXPECT_TRUE(Has(page.body, "<input type=\"hidden\" name=\"where\" "
                             "value=\"a b\">"))
      << page.body;
  gdefcore_catalog_destroy(catalog);
}

TEST_F(ViewsAdmin, APagePagesAndADeleteNeedsItsNameTypedAndAFreshForm) {
  Open();
  for (int i = 0; i < 5; i++) {
    Recipe("Dish" + std::to_string(i));
  }
  Fields small = Of("small", {{"col0_field", "title"}, {"limit", "2"}});
  for (const auto & one : By("title")) {
    small.push_back(one);
  }
  ASSERT_EQ(303, SaveNew(ada_, small).status);
  Reply first = Get("/v/small", ada_);
  EXPECT_TRUE(Has(first.body, "rel=\"next\" href=\"/v/small?page=2\"")) << first.body;
  EXPECT_FALSE(Has(first.body, "rel=\"prev\""));
  Reply last = Get("/v/small?page=3", ada_);
  EXPECT_TRUE(Has(last.body, "rel=\"prev\""));
  EXPECT_FALSE(Has(last.body, "rel=\"next\""));
  EXPECT_EQ(1u, Count(last.body, "<td>")) << "the last page holds the one row left";
  EXPECT_TRUE(Has(last.body, "<td>Dish4</td>")) << last.body;
  EXPECT_EQ(2u, Count(first.body, "<td>"));
  Reply past = Get("/v/small?page=99", ada_);
  EXPECT_EQ(200, past.status);
  EXPECT_TRUE(Has(past.body, "No results.")) << past.body;
  EXPECT_TRUE(Has(past.body, "rel=\"prev\"")) << past.body;
  Reply edit = Get("/admin/views/small", ada_);
  const std::string drop = TokenOf(edit.body, "delete");
  Reply wrong = PostRaw("/admin/views/small", ada_, "token=" + drop + "&do=delete&confirm=other");
  EXPECT_EQ(200, wrong.status);
  EXPECT_TRUE(Has(wrong.body, "Nothing was changed"));
  EXPECT_FALSE(NotThere(Get("/admin/views/small", ada_)));
  /* A save changes the view, so a form drawn before it is out of date. */
  Reply saved = Press(edit.body, "save", ada_, {{"limit", "3"}});
  ASSERT_EQ(303, saved.status) << saved.body;
  Reply stale = PostRaw("/admin/views/small", ada_, "token=" + drop + "&do=delete&confirm=small");
  EXPECT_EQ(200, stale.status);
  EXPECT_TRUE(Has(stale.body, "out of date"));
  EXPECT_FALSE(NotThere(Get("/admin/views/small", ada_)));
  Reply fresh = Get("/admin/views/small", ada_);
  Reply gone = PostRaw("/admin/views/small", ada_,
      "token=" + TokenOf(fresh.body, "delete") + "&do=delete&confirm=small");
  EXPECT_EQ(303, gone.status);
  EXPECT_TRUE(NotThere(Get("/admin/views/small", ada_)));
  EXPECT_EQ(404, Get("/v/small", ada_).status);
}

/* The content form (story 2) shows the core's own refusal of a save, with the path of a nested field. */
TEST_F(ViewsAdmin, TheContentFormShowsTheCoresRefusalOfANestedFieldByItsPath) {
  Open();
  GDEFCORE_Catalog * catalog = Catalog();
  GDEFCORE_Field sku[1] = {Field("sku", 0, 0)};
  sku[0].max_len = 3;
  GDEFCORE_Field order[2] = {Field("title", 1, 0), Field("lines", 0, 1)};
  order[1].type = GDEFSTOR_FIELD_GROUP;
  order[1].children = sku;
  order[1].child_count = 1;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_type_define(catalog, "site.order", 10, GDEFCORE_TYPE_CONTENT, order, 2));
  for (const char * action : {"create", "read", "update", "delete"}) {
    Allow(catalog, "site.order", action, {"admin"});
  }
  gdefcore_catalog_destroy(catalog);
  Reply list = Get("/admin/content/site.order", ada_);
  Reply made = PostRaw("/admin/content/site.order", ada_,
      "token=" + TokenOf(list.body, "new") + "&do=new");
  ASSERT_EQ(303, made.status) << list.body;
  const std::string path = HeaderValue(made, "Location");
  Reply form = Get(path.c_str(), ada_);
  Reply saved = PostRaw(path.c_str(), ada_,
      "token=" + TokenOf(form.body, "save") + "&do=save&title=T&lines-0--i=0&lines-0-sku=ABCDEFG");
  EXPECT_EQ(200, saved.status) << "a value over its field's length is refused, not stored";
  EXPECT_TRUE(Has(saved.body, "lines.sku")) << saved.body;
}

/* What the help of a type offers, read from the lists the inputs name. */
std::vector<std::string> Offered(const std::string & page, const char * list) {
  std::vector<std::string> out;
  const std::string open = std::string("<datalist id=\"") + list + "\">";
  const size_t at = page.find(open);
  if (at == std::string::npos) {
    return out;
  }
  const std::string in = page.substr(at + open.size(), page.find("</datalist>", at) - at - open.size());
  for (size_t o = in.find("<option "); o != std::string::npos; o = in.find("<option ", o + 1)) {
    out.push_back(Attr(in.substr(o, in.find('>', o) - o), "value"));
  }
  std::sort(out.begin(), out.end());
  return out;
}

std::vector<std::string> Sorted(std::vector<std::string> in) {
  std::sort(in.begin(), in.end());
  return in;
}

std::vector<std::string> Join(std::initializer_list<std::vector<std::string>> parts) {
  std::vector<std::string> out;
  for (const auto & part : parts) {
    out.insert(out.end(), part.begin(), part.end());
  }
  return Sorted(out);
}

const std::vector<std::string> kFacts = {"@created", "@creator", "@id", "@published"};
const std::vector<std::string> kCreator = {"@creator.principal", "@creator.username"};

/* What of a review is reached by a step, which is named before it. */
std::vector<std::string> Review(const std::string & step) {
  std::vector<std::string> out;
  for (const char * field : {".@id", ".about", ".also", ".body", ".by"}) {
    out.push_back(step + field);
  }
  return out;
}

/* The offered paths, lists, records and filters of a type are these and no
 * others: nothing closed, nothing governed, nothing of a disabled module. */
TEST_F(ViewsAdmin, TheHelpOffersWhatAViewOfTheTypeCanBeWrittenWith) {
  Kitchen();
  ASSERT_FALSE(HasFatalFailure());
  const std::string page = Help("site.dish");
  const std::vector<std::string> own = {"chef", "chef.name", "chef.stars", "lines.sku", "tags",
      "tags.@value", "title"};
  std::vector<std::string> paths = Join({kFacts, kCreator, own,
      Review("<site.review:about>"), Review("<site.review:also>"), Review("{help.paired}"),
      Review("{help.reviews}"), {"{help.cook}.@id", "{help.cook}.name", "{help.cook}.stars",
          "{help.given}.@id", "{help.given}.name", "{help.given}.stars"}});
  EXPECT_EQ(paths, Offered(page, "view-paths")) << "the paths offered";
  EXPECT_EQ(Sorted({"lines", "tags", "<site.review:about>", "<site.review:also>", "{help.paired}",
                "{help.reviews}"}),
      Offered(page, "view-lists"))
      << "the lists offered";
  EXPECT_EQ(Sorted({"chef", "@creator", "<site.review:about>", "<site.review:also>",
                "{help.paired}", "{help.reviews}", "{help.cook}", "{help.given}"}),
      Offered(page, "view-records"))
      << "the records offered";
  EXPECT_EQ(Sorted({"@created", "@creator", "@id", "@published", "@creator.principal",
                "@creator.username", "chef", "chef.name", "chef.stars", "title", "{help.cook}.@id",
                "{help.cook}.name", "{help.cook}.stars", "{help.given}.@id", "{help.given}.name",
                "{help.given}.stars"}),
      Offered(page, "view-sorts"))
      << "the sort keys offered";
  EXPECT_EQ(std::vector<std::string>{"help.titled"}, Offered(page, "view-filters"))
      << "the filters offered";
  EXPECT_TRUE(Has(page, "<code>help.titled (t: text)</code>")) << page;
  EXPECT_TRUE(Has(page, "<h2>Fields of site.dish</h2>")) << page;
  EXPECT_TRUE(Has(page, "<tr><td>title</td><td>= != in contains starts-with</td></tr>")) << page;
  EXPECT_FALSE(Has(page, "secret")) << "a governed field or a filter over one: " << page;
  EXPECT_FALSE(Has(page, "<td>private</td>")) << page;
  EXPECT_FALSE(Has(page, "review:rated")) << "a governed reverse step: " << page;
  EXPECT_FALSE(Has(page, ".rated")) << page;
  EXPECT_FALSE(Has(page, ".pin")) << "a governed field one reference away: " << page;

  /* The inputs name the lists. */
  for (const char * input : {"col0_field\" value=\"\" list=\"view-paths\"",
           "sort0_key0_path\" value=\"\" list=\"view-sorts\"",
           "list0_path\" value=\"\" list=\"view-lists\"",
           "rule0_path\" value=\"\" list=\"view-records\"",
           "filter1_name\" value=\"\" list=\"view-filters\"",
           "name=\"type\" value=\"site.dish\" list=\"view-types\"",
           "name=\"template\" value=\"\" list=\"view-templates\""}) {
    EXPECT_TRUE(Has(page, input)) << input << page;
  }
  const std::vector<std::string> types = Offered(page, "view-types");
  for (const char * type : {"core.account", "site.chef", "site.dish", "site.review"}) {
    EXPECT_TRUE(std::find(types.begin(), types.end(), type) != types.end()) << type;
  }
  for (const char * type : {"core.account_epoch", "core.relation", "core.relation_row"}) {
    EXPECT_TRUE(std::find(types.begin(), types.end(), type) == types.end()) << type;
  }
  const std::vector<std::string> templates = Offered(page, "view-templates");
  EXPECT_TRUE(std::find(templates.begin(), templates.end(), "view-table") != templates.end())
      << page;

  /* An account's secrets are not among its fields. */
  const std::string account = Help("core.account");
  EXPECT_EQ(Join({kFacts, kCreator, {"principal", "username"}, Review("<site.review:by>")}),
      Offered(account, "view-paths"))
      << "the paths of an account";
  EXPECT_FALSE(Has(account, "password")) << account;
  EXPECT_FALSE(Has(account, "epoch_id")) << account;

  /* A type that is not there has no help. */
  const std::string none = Help("core.account_epoch");
  EXPECT_TRUE(Offered(none, "view-paths").empty()) << none;
  EXPECT_FALSE(Has(none, "<h2>Fields of")) << none;

  Toggle("guard", false);
  Toggle("help", false);
  ASSERT_FALSE(HasFatalFailure());
  const std::string without = Help("site.dish");
  EXPECT_TRUE(Offered(without, "view-filters").empty()) << "a disabled module's filter: " << without;
  EXPECT_FALSE(Has(without, "{help.")) << "a disabled module's path: " << without;
  EXPECT_TRUE(Has(without, "<code>&lt;site.review:rated&gt;.body</code>")) << without;
}

/* A personal field is shown and compared for equality only, and is no sort
 * key. */
TEST_F(ViewsAdmin, TheHelpKeepsAPersonalFieldToWhatItMayDo) {
  Kitchen();
  ASSERT_FALSE(HasFatalFailure());
  GDEFCORE_Catalog * catalog = Catalog();
  GDEFCORE_Field fields[2] = {Field("title", 0, 0), Field("email", 0, 0)};
  fields[1].personal = 1;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_type_define(catalog, "site.visit", 10,
                             GDEFCORE_TYPE_CONTENT | GDEFCORE_TYPE_SUBJECTS, fields, 2));
  gdefcore_catalog_destroy(catalog);
  const std::string page = Help("site.visit");
  const std::vector<std::string> paths = Offered(page, "view-paths");
  const std::vector<std::string> sorts = Offered(page, "view-sorts");
  auto in = [](const std::vector<std::string> & all, const char * one) {
    return std::find(all.begin(), all.end(), one) != all.end();
  };
  EXPECT_TRUE(in(paths, "email")) << page;
  EXPECT_TRUE(in(sorts, "title")) << "CONTROL: " << page;
  EXPECT_FALSE(in(sorts, "email")) << "a personal sort key: " << page;
  EXPECT_TRUE(Has(page, "<tr><td>email</td><td>= != in</td></tr>")) << page;
}

/* A reference to more than one type offers the fields its types agree on, and
 * a reference to a closed type is not followed. */
TEST_F(ViewsAdmin, TheHelpOffersWhatTheTargetsOfAReferenceAgreeOn) {
  Kitchen();
  ASSERT_FALSE(HasFatalFailure());
  static const char * const two[] = {"site.chef", "site.critic"};
  static const size_t two_len[] = {9, 11};
  static const char * const shut[] = {"core.account_epoch"};
  static const size_t shut_len[] = {18};
  GDEFCORE_Field stars = Field("stars", 0, 0);
  stars.type = GDEFSTOR_FIELD_INTEGER;
  GDEFCORE_Field name = Field("name", 0, 0);
  name.type = GDEFSTOR_FIELD_INTEGER;
  Define("site.critic", {name, stars});
  GDEFCORE_Field pick = Reference("pick", two, two_len);
  pick.target_count = 2;
  Define("site.choice", {pick, Reference("epoch", shut, shut_len)});
  const std::string page = Help("site.choice");
  const std::vector<std::string> paths = Offered(page, "view-paths");
  auto in = [&paths](const char * one) {
    return std::find(paths.begin(), paths.end(), one) != paths.end();
  };
  EXPECT_TRUE(in("pick.stars")) << "CONTROL: " << page;
  EXPECT_FALSE(in("pick.name")) << "text on one target, a number on the other: " << page;
  EXPECT_TRUE(in("epoch")) << page;
  const std::vector<std::string> records = Offered(page, "view-records");
  EXPECT_NE(records.end(), std::find(records.begin(), records.end(), "pick")) << "CONTROL: " << page;
  EXPECT_EQ(records.end(), std::find(records.begin(), records.end(), "epoch"))
      << "a closed type followed: " << page;
  for (const std::string & one : paths) {
    EXPECT_NE(0u, one.rfind("epoch.", 0)) << "a closed type followed: " << one;
    GDEFCORE_ViewDef d;
    GDEFCORE_ViewDef_Field field = {sizeof field, one.data(), one.size(), NULL, 0, NULL, 0, 0};
    gdefcore_viewdef_init(&d);
    d.fields = &field;
    d.field_count = 1;
    d.filters = NULL;
    d.filter_count = 0;
    EXPECT_EQ("", Why("site.choice", d)) << one;
  }
}

/* A step whose own name fits may have an id whose path does not. */
TEST_F(ViewsAdmin, TheHelpOffersNoPathOverTheCap) {
  Kitchen();
  ASSERT_FALSE(HasFatalFailure());
  const std::string type = "site." + std::string(123, 'a');
  const std::string group(61, 'g');
  const std::string ref(61, 'r');
  static const char * const chef[] = {"site.chef"};
  static const size_t chef_len[] = {9};
  GDEFCORE_Field inner = Reference(ref.c_str(), chef, chef_len);
  GDEFCORE_Field outer = Field(group.c_str(), 0, 0);
  outer.type = GDEFSTOR_FIELD_GROUP;
  outer.children = &inner;
  outer.child_count = 1;
  Define(type.c_str(), {outer});
  ASSERT_FALSE(HasFatalFailure());
  const std::string step = "<" + type + ":" + group + "." + ref + ">";
  ASSERT_EQ(254u, step.size());
  const std::string page = Help("site.chef");
  /* The page writes the step as text. */
  const std::string written = "&lt;" + type + ":" + group + "." + ref + "&gt;";
  EXPECT_TRUE(Has(page, written.c_str())) << "CONTROL: the step itself is offered: " << page;
  EXPECT_FALSE(Has(page, (written + ".@id").c_str())) << "a path over the cap: " << page;
}

/* Every path, sort key, list, record and filter offered is one the core takes
 * in a view of one column. */
TEST_F(ViewsAdmin, EveryOfferedPathIsAccepted) {
  Kitchen();
  ASSERT_FALSE(HasFatalFailure());
  for (const char * base : {"site.dish", "core.account"}) {
    const std::string page = Help(base);
    const std::vector<std::string> paths = Offered(page, "view-paths");
    ASSERT_FALSE(paths.empty()) << base;
    if (std::string(base) == "site.dish") {
      for (const char * list : {"view-sorts", "view-lists", "view-records", "view-filters"}) {
        ASSERT_FALSE(Offered(page, list).empty()) << list;
      }
    }
    /* A column under @p prefix, which a list's or a record's rule is for. */
    auto under = [&paths](const std::string & prefix) {
      for (const std::string & one : paths) {
        if (one.compare(0, prefix.size() + 1, prefix + ".") == 0) {
          return one;
        }
      }
      return std::find(paths.begin(), paths.end(), prefix) != paths.end() ? prefix
                                                                          : std::string();
    };
    auto view = [](GDEFCORE_ViewDef * d, GDEFCORE_ViewDef_Field * field, const std::string & path) {
      gdefcore_viewdef_init(d);
      *field = {sizeof *field, path.data(), path.size(), NULL, 0, NULL, 0, 0};
      d->fields = field;
      d->field_count = 1;
      d->filters = NULL;
      d->filter_count = 0;
    };
    GDEFCORE_ViewDef d;
    GDEFCORE_ViewDef_Field field;
    for (const std::string & path : paths) {
      view(&d, &field, path);
      EXPECT_EQ("", Why(base, d)) << "column " << path;
    }
    for (const std::string & path : Offered(page, "view-sorts")) {
      const std::string column = "@id";
      GDEFCORE_ViewDef_SortKey key = {sizeof key, path.data(), path.size(), 0};
      GDEFCORE_ViewDef_Sort sort = {sizeof sort, "by", 2, "By", 2, &key, 1};
      view(&d, &field, column);
      d.sorts = &sort;
      d.sort_count = 1;
      EXPECT_EQ("", Why(base, d)) << "sort " << path;
    }
    for (const std::string & path : Offered(page, "view-lists")) {
      const std::string column = under(path);
      GDEFCORE_ViewDef_List list = {};
      list.size = sizeof list;
      list.path = path.data();
      list.path_len = path.size();
      list.cap = 3;
      ASSERT_FALSE(column.empty()) << "no column goes through " << path;
      view(&d, &field, column);
      d.lists = &list;
      d.list_count = 1;
      EXPECT_EQ("", Why(base, d)) << "list " << path;
    }
    for (const std::string & path : Offered(page, "view-records")) {
      const std::string column = under(path);
      GDEFCORE_ViewDef_PathRule rule = {};
      rule.size = sizeof rule;
      rule.path = path.data();
      rule.path_len = path.size();
      rule.unpublished = 1;
      ASSERT_FALSE(column.empty()) << "no column goes through " << path;
      view(&d, &field, column);
      d.rules = &rule;
      d.rule_count = 1;
      EXPECT_EQ("", Why(base, d)) << "record " << path;
    }
    for (const std::string & name : Offered(page, "view-filters")) {
      const std::string column = "@id";
      GDEFCORE_ViewDef_Arg arg = {sizeof arg, "a", 1, GDEFCORE_VIEW_SOURCE_EXPOSED, NULL, 0};
      GDEFCORE_ViewDef_Binding bind = {};
      bind.size = sizeof bind;
      bind.param = "t";
      bind.param_len = 1;
      bind.arg = "a";
      bind.arg_len = 1;
      GDEFCORE_ViewDef_Filter filter = {};
      filter.size = sizeof filter;
      filter.name = name.data();
      filter.name_len = name.size();
      filter.bindings = &bind;
      filter.binding_count = 1;
      view(&d, &field, column);
      d.filters = &filter;
      d.filter_count = 1;
      d.args = &arg;
      d.arg_count = 1;
      EXPECT_EQ("", Why(base, d)) << "filter " << name;
    }
  }
}

/* Every editor page is usable with scripts off: its forms carry no handler, and
 * the one script it may load is the one every admin page does. */
void Scriptless(const std::string & page) {
  size_t scripts = 0;
  size_t shared = 0;
  for (size_t at = page.find('<'); at != std::string::npos; at = page.find('<', at + 1)) {
    const size_t end = page.find('>', at);
    ASSERT_NE(std::string::npos, end) << page;
    const std::string tag = page.substr(at, end - at);
    scripts += tag.compare(0, 7, "<script") == 0;
    shared += tag.compare(0, 37, "<script defer src=\"/defiant.js\" integ") == 0;
    /* Each attribute's name, its quoted value passed over. */
    for (size_t i = tag.find(' '); i != std::string::npos && i < tag.size();) {
      i = tag.find_first_not_of(" \n", i);
      if (i == std::string::npos) {
        break;
      }
      const size_t stop = tag.find_first_of("= \n", i);
      EXPECT_NE(0, tag.compare(i, 2, "on")) << "an event handler: " << tag;
      i = stop;
      if (i != std::string::npos && tag[i] == '=') {
        const size_t close = tag.find('"', i + 2);
        i = close == std::string::npos ? close : close + 1;
      }
    }
  }
  EXPECT_EQ(shared, scripts) << "a script of the editor's own: " << page;
}

/* The success signal: posts, their tags, their co-authors and those writers'
 * tags, built from an empty form by posting it, is the view code would build,
 * and its page shows each reader what they may read. Then it is previewed,
 * renamed and deleted, all by forms. */
TEST_F(ViewsAdmin, TheBlogViewIsBuiltInTheEditorAndItsPageShowsIt) {
  Open();
  const std::string editor = Person("editor", false);
  const std::string limited = Person("limited", false);

  /* The schema of the core's blog tests. */
  static const char * const tag[] = {"blog.tag"};
  static const size_t tag_len[] = {8};
  static const char * const writer[] = {"blog.writer"};
  static const size_t writer_len[] = {11};
  auto refs = [](const char * name, const char * const * to, const size_t * len) {
    GDEFCORE_Field f = Field(name, 0, 1);
    f.type = GDEFSTOR_FIELD_REFERENCE;
    f.targets = to;
    f.target_lens = len;
    f.target_count = 1;
    return f;
  };
  GDEFCORE_Field label = Field("label", 0, 0);
  label.translatable = 1;
  GDEFCORE_Field title = Field("title", 0, 0);
  title.translatable = 1;
  title.indexed = 1;
  GDEFCORE_Field rank = Field("rank", 0, 0);
  rank.type = GDEFSTOR_FIELD_INTEGER;
  GDEFCORE_Catalog * catalog = Catalog();
  auto define = [&](const char * type, const std::vector<GDEFCORE_Field> & fields) {
    ASSERT_EQ(GDEFCORE_OK, gdefcore_type_define(catalog, type, strlen(type),
                               GDEFCORE_TYPE_CONTENT, fields.data(), fields.size()));
  };
  define("blog.tag", {label});
  define("blog.writer", {Field("name", 0, 0), refs("tags", tag, tag_len)});
  define("blog.article", {title, rank, Field("note", 0, 0), refs("tags", tag, tag_len),
                             refs("coauthors", writer, writer_len)});
  ASSERT_FALSE(HasFatalFailure());

  /* The editor and the area's administrator read all of it; the other reader
   * reads no green tag and not the fifth article. */
  Allow(catalog, "blog.tag", "read", {"admin", "role-editor"});
  Allow(catalog, "blog.writer", "read", {"admin", "role-editor", "role-limited"});
  Allow(catalog, "blog.article", "read", {"admin", "role-editor"});
  auto narrowed = [&](const char * name, const char * type, const char * condition) {
    GDEFCORE_Permission p;
    memset(&p, 0, sizeof p);
    p.size = sizeof p;
    p.label = name;
    p.label_len = strlen(name);
    p.module_name = "site";
    p.module_name_len = 4;
    p.action = "read";
    p.action_len = 4;
    p.type_name = type;
    p.type_name_len = strlen(type);
    p.condition_text = condition;
    p.condition_text_len = strlen(condition);
    ASSERT_EQ(GDEFCORE_OK, gdefcore_access_declare(catalog, &p));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_access_grant(catalog, "role-limited", 12, name, strlen(name),
                               "core.role", 9));
  };
  narrowed("Read tags but green", "blog.tag", "(not (= field.label \"green\"))");
  narrowed("Read articles but 4", "blog.article", "(not (= field.rank 4))");
  ASSERT_FALSE(HasFatalFailure());

  /* The template the core's blog page is drawn with. */
  {
    static const char * const names[3] = {"name", "body", "kind"};
    const char * texts[3] = {"blog-lines",
        "<% use view; for (row : view.rows) {\n"
        "  print(row.title.value); print(\" [\");\n"
        "  for (t : row.tags.items) { print(t.label.value); print(\",\"); }\n"
        "  print(\"]\");\n"
        "  for (c : row.coauthors.items) {\n"
        "    print(\" \"); print(c.name.value); print(\"(\");\n"
        "    for (t : c.tags.items) { print(t.label.value); print(\",\"); }\n"
        "    print(\")\");\n"
        "  }\n"
        "  print(\";\\n\");\n"
        "} %>",
        "core.viewresult"};
    char id[GDEFCORE_PUBLIC_ID_LEN + 1] = "";
    GDEFCORE_Value values[3];
    size_t lens[3];
    memset(values, 0, sizeof values);
    for (int i = 0; i < 3; i++) {
      lens[i] = strlen(texts[i]);
      values[i].size = sizeof values[i];
      values[i].field = names[i];
      values[i].field_len = strlen(names[i]);
      values[i].texts = &texts[i];
      values[i].text_lens = &lens[i];
      values[i].count = 1;
    }
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_create(catalog, "core.template", 13, id, NULL));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_save(cs, id, strlen(id), "en", 2, values, 3));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, "core.template", 13));
    gdefcore_changeset_destroy(cs);
  }

  /* A published record of @p type. */
  using Content = std::vector<std::pair<const char *, std::vector<std::string>>>;
  auto make = [&](const char * type, const Content & content) {
    char id[GDEFCORE_PUBLIC_ID_LEN + 1] = "";
    std::vector<std::vector<const char *>> texts(content.size());
    std::vector<std::vector<size_t>> lens(content.size());
    std::vector<GDEFCORE_Value> values(content.size());
    for (size_t i = 0; i < content.size(); i++) {
      for (const std::string & one : content[i].second) {
        texts[i].push_back(one.data());
        lens[i].push_back(one.size());
      }
      values[i] = {sizeof(GDEFCORE_Value), content[i].first, strlen(content[i].first),
          texts[i].data(), lens[i].data(), texts[i].size()};
    }
    GDEFCORE_Changeset * cs = NULL;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_entity_create(catalog, type, strlen(type), id, NULL));
    EXPECT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog, NULL, 0, &cs));
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_save(cs, id, strlen(id), "en", 2, values.data(), values.size()));
    EXPECT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
    gdefcore_changeset_destroy(cs);
    EXPECT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog, NULL, 0, &cs));
    EXPECT_EQ(GDEFCORE_OK, gdefcore_entity_publish(cs, id, strlen(id)));
    EXPECT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
    gdefcore_changeset_destroy(cs);
    return std::string(id);
  };
  const std::string red = make("blog.tag", {{"label", {"red"}}});
  const std::string blue = make("blog.tag", {{"label", {"blue"}}});
  const std::string green = make("blog.tag", {{"label", {"green"}}});
  const std::vector<std::string> tags = {red, blue, green};
  const std::vector<std::string> writers = {
      make("blog.writer", {{"name", {"ann"}}, {"tags", {red}}}),
      make("blog.writer", {{"name", {"bo"}}, {"tags", {blue, green}}}),
      make("blog.writer", {{"name", {"cy"}}})};
  /* Each has two of the three tags and two of the three writers. */
  for (int i = 0; i < 5; i++) {
    make("blog.article",
        {{"title", {"a00" + std::to_string(i)}}, {"rank", {std::to_string(i)}},
            {"note", {"n" + std::to_string(i)}}, {"tags", {tags[i % 3], tags[(i + 1) % 3]}},
            {"coauthors", {writers[i % 2], writers[2]}}});
  }
  ASSERT_FALSE(HasFailure());
  gdefcore_catalog_destroy(catalog);

  /* From the empty form, by its buttons alone. */
  const Reply blank = Get("/admin/views/+new", ada_);
  Scriptless(blank.body);
  Reply page = Press(blank.body, "show-paths", ada_, {{"name", "blog"}, {"type", "blog.article"}});
  Scriptless(page.body);
  page = Press(page.body, "remove-filter-0", ada_);
  page = Press(page.body, "add-col", ada_, {{"col0_field", "title"}});
  page = Press(page.body, "add-col", ada_, {{"col1_field", "tags.label"}});
  page = Press(page.body, "add-col", ada_, {{"col2_field", "coauthors.name"}});
  Scriptless(page.body);
  const Reply made = Press(page.body, "save", ada_,
      {{"col3_field", "coauthors.tags.label"}, {"sort0_name", "rank"}, {"sort0_label", "By rank"},
          {"sort0_key0_path", "rank"}, {"template", "blog-lines"}, {"limit", "200"}});
  ASSERT_EQ(303, made.status) << made.body;

  /* What code would build. */
  const char * const paths[4] = {"title", "tags.label", "coauthors.name", "coauthors.tags.label"};
  GDEFCORE_ViewDef_Field fields[4] = {};
  for (int i = 0; i < 4; i++) {
    fields[i].size = sizeof fields[i];
    fields[i].path = paths[i];
    fields[i].path_len = strlen(paths[i]);
  }
  const GDEFCORE_ViewDef_SortKey key = {sizeof key, "rank", 4, 0};
  const GDEFCORE_ViewDef_Sort sort = {sizeof sort, "rank", 4, "By rank", 7, &key, 1};
  GDEFCORE_ViewDef built;
  gdefcore_viewdef_init(&built);
  built.name = "blog";
  built.name_len = 4;
  built.base = "blog.article";
  built.base_len = 12;
  built.fields = fields;
  built.field_count = 4;
  built.filters = NULL;
  built.filter_count = 0;
  built.sorts = &sort;
  built.sort_count = 1;
  built.template_name = "blog-lines";
  built.template_name_len = 10;
  built.page_size = 200;
  {
    GDEFCORE_Catalog * c = Catalog();
    char * text = NULL;
    size_t n = 0;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_explain(c, &built, &text, &n, NULL, 0));
    EXPECT_EQ(std::string(text, n), Stored("blog"));
    gdefcore_text_free(c, text);
    gdefcore_catalog_destroy(c);
    GDEFCORE_ViewDef * stored = Definition("blog");
    ASSERT_NE(nullptr, stored);
    EXPECT_TRUE(gdefcore_viewdef_same(&built, stored));
    gdefcore_viewdef_def_free(stored);
  }

  /* Each reader's page; the second is shown strictly less. */
  const std::string all =
      "a000 [red,blue,] ann(red,) cy();\n"
      "a001 [blue,green,] bo(blue,green,) cy();\n"
      "a002 [green,red,] ann(red,) cy();\n"
      "a003 [red,blue,] bo(blue,green,) cy();\n"
      "a004 [blue,green,] ann(red,) cy();\n";
  const std::string less =
      "a000 [red,blue,] ann(red,) cy();\n"
      "a001 [blue,] bo(blue,) cy();\n"
      "a002 [red,] ann(red,) cy();\n"
      "a003 [red,blue,] bo(blue,) cy();\n";
  const Reply whole = Get("/v/blog", editor);
  ASSERT_EQ(200, whole.status) << whole.raw;
  EXPECT_TRUE(Has(whole.body, ("<h1>blog</h1>" + all + "</body>").c_str())) << whole.body;
  const Reply part = Get("/v/blog", limited);
  ASSERT_EQ(200, part.status) << part.raw;
  EXPECT_TRUE(Has(part.body, ("<h1>blog</h1>" + less + "</body>").c_str())) << part.body;

  /* Previewed, renamed and deleted, each by a form. */
  const Reply edit = Get("/admin/views/blog", ada_);
  Scriptless(edit.body);
  const Reply preview = Press(edit.body, "preview", ada_);
  Scriptless(preview.body);
  EXPECT_TRUE(Has(preview.body, "<p>5 rows match; 5 are shown.</p>")) << preview.body;
  EXPECT_TRUE(Has(preview.body, "a004 [blue,green,] ann(red,) cy();")) << preview.body;
  const Reply renamed =
      Press(edit.body, "save", ada_, {{"name", "journal"}, {"old_name", "blog"}});
  ASSERT_EQ(303, renamed.status) << renamed.body;
  EXPECT_EQ(404, Get("/v/blog", editor).status);
  EXPECT_TRUE(Has(Get("/v/journal", editor).body, all.c_str()));
  const Reply moved = Get("/admin/views/journal", ada_);
  Scriptless(moved.body);
  const Reply deleted = Press(moved.body, "delete", ada_, {{"confirm", "journal"}});
  ASSERT_EQ(303, deleted.status) << deleted.body;
  EXPECT_EQ(404, Get("/v/journal", editor).status);
  EXPECT_TRUE(NotThere(Get("/admin/views/journal", ada_)));
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

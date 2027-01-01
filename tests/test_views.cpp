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

class ViewsAdmin : public Edge {
 protected:
  char id_[GDEFCORE_PUBLIC_ID_LEN + 1];
  std::string ada_;

  bool HasKeys() const override { return true; }

  GDEFCORE_Catalog * Catalog() {
    GDEFCORE_Catalog * catalog = NULL;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_inst_catalog_open(inst_, id_, strlen(id_), &catalog));
    return catalog;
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

  /* The form of a new view, then its post; the reply of the post. */
  Reply SaveNew(const std::string & cookie, const std::string & rest) {
    Reply form = Get("/admin/views/new", cookie);
    return PostRaw("/admin/views/new", cookie,
        "token=" + TokenOf(form.body, "save") + "&do=save" + rest);
  }

  /* What the form posts for a view of recipes, after its name. */
  static std::string Form(const std::string & rest) {
    return "&type=site.recipe&published=1&format=page&limit=25" + rest;
  }

  const std::string kRecipes = "&name=recipes" +
      Form("&col0_field=title&col0_label=Title&col1_field=course");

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
    std::string trim; /* of the list `notes` */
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
    GDEFCORE_ViewDef_List list = {};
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
          f.second.data(), f.second.size()});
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
    if (!d.trim.empty()) {
      list.size = sizeof list;
      list.path = "notes";
      list.path_len = 5;
      list.trim = d.trim.data();
      list.trim_len = d.trim.size();
      def.lists = &list;
      def.list_count = 1;
    }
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
  Reply blank = Get("/admin/views/new", ada_);
  EXPECT_TRUE(Has(blank.body, "value=\"1\" name=\"published\" checked")) << "on for a new view";
  Reply made = SaveNew(ada_, kRecipes);
  ASSERT_EQ(303, made.status) << made.body;
  EXPECT_EQ("/admin/views/recipes", HeaderValue(made, "Location"));
  EXPECT_TRUE(Has(Get("/admin/views", ada_).body, "href=\"/admin/views/recipes\""));
  Reply edit = Get("/admin/views/recipes", ada_);
  EXPECT_TRUE(Has(edit.body, "name=\"name\" value=\"recipes\" readonly"));
  EXPECT_TRUE(Has(edit.body, "name=\"col0_field\" value=\"title\""));
  EXPECT_TRUE(Has(edit.body, "value=\"save\"")) << "what the form made, it can save: " << edit.body;
  EXPECT_FALSE(Has(edit.body, "fieldset"));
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
  Reply bad = SaveNew(ada_, "&name=recipes" + Form("&col0_field=nope"));
  EXPECT_EQ(200, bad.status);
  EXPECT_TRUE(Has(bad.body, "Not saved: ")) << bad.body;
  EXPECT_TRUE(Has(bad.body, "nope")) << "the reason names the field";
  EXPECT_TRUE(Has(bad.body, "name=\"col0_field\" value=\"nope\"")) << "what was typed comes back";
  EXPECT_TRUE(NotThere(Get("/admin/views/recipes", ada_))) << "nothing was stored";
  Reply cond = SaveNew(ada_, "&name=recipes" +
                                 Form("&condition=%28%3D+field.nope+%22x%22%29&col0_field=title"));
  EXPECT_EQ(200, cond.status);
  EXPECT_TRUE(Has(cond.body, "Not saved: "));
  Reply limit = SaveNew(ada_, "&name=recipes&type=site.recipe&col0_field=title&format=page&limit=abc");
  EXPECT_TRUE(Has(limit.body, "Not saved: "));
  /* A value too long for its input, or with a line break, is refused, never cut. */
  for (const std::string & value : {std::string(121, 'h'), std::string("two%0Alines")}) {
    Reply long_ = SaveNew(ada_, "&name=recipes" + Form("&col0_field=title&col0_label=" + value));
    EXPECT_EQ(200, long_.status);
    EXPECT_TRUE(Has(long_.body, "Not saved: a value is longer than this form takes")) << long_.body;
  }
  Reply format = SaveNew(ada_, "&name=recipes&type=site.recipe&col0_field=title&format=xml&limit=5");
  EXPECT_TRUE(Has(format.body, "Not saved: "));
  EXPECT_TRUE(NotThere(Get("/admin/views/recipes", ada_)));
  /* A name that is already a view is not silently replaced from the new form. */
  ASSERT_EQ(303, SaveNew(ada_, kRecipes).status);
  Reply again = SaveNew(ada_, kRecipes);
  EXPECT_EQ(200, again.status);
  EXPECT_TRUE(Has(again.body, "a view of that name exists already"));
}

TEST_F(ViewsAdmin, WhoMayEditViewsDecidesWhatIsThereAndAnAreaWithoutItSeesNothing) {
  Open();
  const std::string reader = Person("nina", false);
  const std::string maker = Person("max", true);
  EXPECT_TRUE(NotThere(Get("/admin/views", reader)));
  EXPECT_TRUE(NotThere(Get("/admin/views/new", reader)));
  Reply form = Get("/admin/views/new", maker);
  ASSERT_FALSE(NotThere(form)) << "a holder of the permission has the page";
  EXPECT_EQ(404, PostRaw("/admin/views/new", reader,
      "token=" + TokenOf(form.body, "save") + "&do=save" + kRecipes).status)
      << "a token taken from another person's form is no way in";
  EXPECT_TRUE(NotThere(Get("/admin/views/recipes", maker))) << "and nothing was written";
  EXPECT_EQ(303, PostRaw("/admin/views/new", maker,
      "token=" + TokenOf(form.body, "save") + "&do=save" + kRecipes).status);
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
  ASSERT_EQ(303, SaveNew(ada_, kRecipes).status);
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
  ASSERT_EQ(303, SaveNew(ada_, kRecipes).status);
  Unpublish("recipes");
  EXPECT_EQ(404, Get("/v/recipes", ada_).status);
  const Reply preview = Preview("recipes", ada_);
  EXPECT_TRUE(Has(preview.body, "<p>1 rows match; 1 are shown.</p>")) << preview.body;
  EXPECT_TRUE(Has(preview.body, "Soup")) << preview.body;
  EXPECT_EQ(404, Get("/v/recipes", ada_).status) << "a preview publishes nothing";
  const Reply edit = Get("/admin/views/recipes", ada_);
  const Reply saved = PostRaw("/admin/views/recipes", ada_,
      "token=" + TokenOf(edit.body, "save") + "&do=save" + kRecipes);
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
  ASSERT_EQ(303, SaveNew(ada_, "&name=recipes" +
                                   Form("&col0_field=title&col0_label=Title&col1_field=" +
                                        Enc("{extra.reviews}.title"))).status);
  EXPECT_TRUE(Has(Get("/v/recipes", ada_).body, "Soup"));
  module(false);
  ASSERT_FALSE(HasFatalFailure());
  gdefcore_catalog_destroy(catalog);
  EXPECT_EQ(404, Get("/v/recipes", ada_).status);
  const Reply edit = Get("/admin/views/recipes", ada_);
  EXPECT_TRUE(Has(edit.body, "This view does not run: ")) << edit.body;
  EXPECT_TRUE(Has(edit.body, "value=\"save\"")) << edit.body;
  EXPECT_FALSE(Has(edit.body, "<fieldset disabled>")) << edit.body;
  const Reply saved = PostRaw("/admin/views/recipes", ada_,
      "token=" + TokenOf(edit.body, "save") + "&do=save&name=recipes" +
          Form("&col0_field=title&col0_label=Title"));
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
  const std::string columns = "&type=site.recipe&format=page&limit=25&col0_field=title";
  ASSERT_EQ(303, SaveNew(ada_, "&name=first&published=1" + columns +
                                   "&sort=title&desc=1").status);
  EXPECT_EQ("cba", order(Get("/v/first", ada_).body));
  ASSERT_EQ(303, SaveNew(ada_, "&name=second&published=1" + columns +
                                   "&sort=course&sort2=title&desc2=1").status);
  EXPECT_EQ("cba", order(Get("/v/second", ada_).body));
  ASSERT_EQ(303, SaveNew(ada_, "&name=both&published=1" + columns +
                                   "&sort=course&desc=1&sort2=title").status);
  EXPECT_EQ("abc", order(Get("/v/both", ada_).body));
  ASSERT_EQ(303, SaveNew(ada_, "&name=all" + columns + "&sort=title&desc=1").status);
  EXPECT_EQ("dcba", order(Get("/v/all", ada_).body));
  /* The form comes back as it was posted, and saving it again changes nothing. */
  const std::string before = Stored("all");
  const Reply edit = Get("/admin/views/all", ada_);
  EXPECT_FALSE(Has(edit.body, "name=\"published\" checked")) << edit.body;
  EXPECT_TRUE(Has(edit.body, "name=\"desc\" checked")) << edit.body;
  ASSERT_EQ(303, PostRaw("/admin/views/all", ada_, "token=" + TokenOf(edit.body, "save") +
      "&do=save&name=all" + columns + "&sort=title&desc=1").status);
  EXPECT_EQ(before, Stored("all"));
  EXPECT_TRUE(Has(Get("/admin/views/second", ada_).body, "name=\"desc2\" checked"));
}

TEST_F(ViewsAdmin, AViewWidgetThatIsLeftOutIsLogged) {
  Open();
  Recipe("Soup");
  Recipe("Stew");
  ASSERT_EQ(303, SaveNew(ada_, kRecipes).status);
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
  ASSERT_EQ(303, SaveNew(ada_, "&name=bad" + Form("&col0_field=title&col0_label=%3Cb%3EHead"
                                                  "&col1_field=notes")).status);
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
  Reply hostile_cond = SaveNew(ada_, "&name=x" + Form("&condition=" + Enc(kHostile) +
                                                      "&col0_field=title"));
  EXPECT_FALSE(Has(hostile_cond.body, "<script>alert(1)</script>\"><img"))
      << "the condition comes back escaped";
  /* The list template, a CSV and a JSON of the same rows. */
  ASSERT_EQ(303, SaveNew(ada_, "&name=bad-list" + Form("&col0_field=title&template=view-list")).status);
  Reply list = Get("/v/bad-list", ada_);
  EXPECT_TRUE(Has(list.body, "<ul class=\"view\">")) << list.body;
  EXPECT_FALSE(Has(list.body, "<script>alert")) << list.body;
  Permit("Export recipes", "export", NULL, {"admin"});
  ASSERT_EQ(303, SaveNew(ada_, "&name=bad-json&type=site.recipe&published=1&col0_field=title"
                               "&format=json&limit=25").status);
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
  ASSERT_EQ(303, SaveNew(ada_, "&name=sheet&type=site.recipe&published=1&col0_field=title"
                               "&format=csv&limit=25").status);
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
  ASSERT_EQ(303, SaveNew(ada_, "&name=bycourse" +
                                   Form("&condition=%28%3D+field.course+%24c%29&col0_field=title"
                                        "&arg0_name=c&arg0_source=exposed&arg0_fixed=main")).status);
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
  ASSERT_EQ(303, SaveNew(ada_, kRecipes).status);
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

TEST_F(ViewsAdmin, ARicherViewCannotBeSavedFromTheForm) {
  Open();
  Recipe("Soup", "main", "one");
  Permit("See specials", "see.special", NULL, {"admin"});
  std::vector<std::pair<std::string, Def>> rich;
  {
    Def d;
    d.fields.push_back({"notes", ""});
    d.trim = "(= (path \"@value\") \"one\")";
    rich.push_back({"trim", d});
  }
  {
    Def d;
    d.conditions.push_back("(= field.course \"main\")");
    d.conditions.push_back("(= field.title \"Soup\")");
    rich.push_back({"two-conditions", d});
  }
  {
    Def d;
    d.conditions.push_back("(= field.course $c)");
    d.optional = {0, 1};
    d.args = {{"c", ""}};
    rich.push_back({"optional", d});
  }
  { Def d; d.unchecked = 1; rich.push_back({"unchecked", d}); }
  { Def d; d.rule = "title"; rich.push_back({"rule", d}); }
  { Def d; d.action = "update"; rich.push_back({"action", d}); }
  { Def d; d.permission = "see.special"; rich.push_back({"permission", d}); }
  { Def d; d.sorts = {{"default", "title"}, {"other", "course"}}; rich.push_back({"sorts", d}); }
  { Def d; d.sorts = {{"by-title", "title"}}; rich.push_back({"sort-name", d}); }
  {
    Def d;
    std::string any = "(or";
    for (char n = 'a'; n <= 'i'; n++) {
      any += std::string(" (= field.title $") + n + ")";
      d.args.push_back({std::string(1, n), "x"});
    }
    d.conditions.push_back(any + ")");
    rich.push_back({"nine-arguments", d});
  }
  {
    Def d;
    d.conditions.push_back("(= field.course $c)");
    d.args = {{"c", std::string(257, 'v')}};
    rich.push_back({"long-default", d});
  }
  {
    Def d;
    d.conditions.push_back("(= field.course $c)");
    d.args = {{"c", "two\nlines"}};
    rich.push_back({"line-break", d});
  }
  /* CONTROL: a code-built view the form can express is saved from it, and says the same after. */
  {
    Def d;
    d.fields.push_back({"notes", "Notes"});
    d.conditions.push_back("(= field.course $c)");
    d.args = {{"c", "main"}};
    d.sorts = {{"default", "title"}};
    Save("plain", d);
    const std::string before = Stored("plain");
    Reply edit = Get("/admin/views/plain", ada_);
    ASSERT_TRUE(Has(edit.body, "value=\"save\"")) << edit.body;
    Reply saved = PostRaw("/admin/views/plain", ada_, "token=" + TokenOf(edit.body, "save") +
        "&do=save&name=plain" +
        Form("&col0_field=title&col0_label=Title&col1_field=notes&col1_label=Notes"
             "&condition=%28%3D+field.course+%24c%29&sort=title"
             "&arg0_name=c&arg0_source=exposed&arg0_fixed=main"));
    ASSERT_EQ(303, saved.status) << saved.body;
    EXPECT_EQ(before, Stored("plain"));
  }
  for (const auto & one : rich) {
    const std::string & name = one.first;
    const std::string path = "/admin/views/" + name;
    Save(name, one.second);
    const std::string before = Stored(name);
    Reply edit = Get(path.c_str(), ada_);
    ASSERT_EQ(200, edit.status) << name;
    EXPECT_TRUE(Has(edit.body, "cannot be saved from here")) << name << edit.body;
    EXPECT_TRUE(Has(edit.body, "<fieldset disabled>")) << name;
    EXPECT_TRUE(Has(edit.body, "What it says:")) << name;
    EXPECT_FALSE(Has(edit.body, "value=\"save\"")) << name;
    /* A post that tries all the same, as a plain view under its name. */
    Reply posted = PostRaw(path.c_str(), ada_, "token=" + TokenOf(edit.body, "delete") +
        "&do=save&name=" + name + Form("&col0_field=title"));
    EXPECT_EQ(200, posted.status) << name;
    EXPECT_TRUE(Has(posted.body, "Not saved: this view is read-only here.")) << name << posted.body;
    EXPECT_EQ(before, Stored(name)) << name;
  }
  /* A read-only view can still be previewed and deleted. */
  EXPECT_TRUE(Has(Preview("trim", ada_).body, "<iframe"));
  Reply edit = Get("/admin/views/trim", ada_);
  EXPECT_EQ(303, PostRaw("/admin/views/trim", ada_,
      "token=" + TokenOf(edit.body, "delete") + "&do=delete&confirm=trim").status);
  EXPECT_TRUE(NotThere(Get("/admin/views/trim", ada_)));
}

TEST_F(ViewsAdmin, APagerAndAFilterFormKeepTheVisitorsLanguage) {
  Open();
  for (int i = 0; i < 3; i++) {
    Recipe("Dish " + std::to_string(i), "a&b");
  }
  ASSERT_EQ(303, SaveNew(ada_, "&name=small&type=site.recipe&published=1&format=page&limit=2"
                               "&condition=%28%3D+field.course+%24c%29&col0_field=title"
                               "&arg0_name=c&arg0_source=exposed&arg0_fixed=main").status);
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
  ASSERT_EQ(303, SaveNew(ada_, "&name=small" +
                                   Form("&condition=%28%3D+field.course+%24c%29&col0_field=title"
                                        "&arg0_name=c&arg0_source=exposed&arg0_fixed=a")).status);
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
  ASSERT_EQ(303, SaveNew(ada_, "&name=small&type=site.recipe&published=1&col0_field=title"
                               "&sort=title&format=page&limit=2").status);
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
  Reply saved = PostRaw("/admin/views/small", ada_, "token=" + TokenOf(edit.body, "save") +
      "&do=save&name=small&type=site.recipe&published=1&col0_field=title&sort=title"
      "&format=page&limit=3");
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

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

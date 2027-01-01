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
 * The content administration (web content admin story 1), through the real
 * server. The types here are defined by the test, at run time, and are named
 * nowhere in the library: the pages are made from what a type declares, and
 * what a person may do on them is what the core's access answers say.
 */

#include "edge_fixture.h"

#include <ghoti.io/defiant-core/entity.h>
#include <ghoti.io/defiant-storage/value.h>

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

const char kContent[] = "site.recipe";
const char kConfig[] = "site.banner";
const char kHostile[] = "<script>alert(1)</script>\"><img src=x onerror=1>";

size_t CountOf(const std::string & page, const std::string & needle) {
  size_t n = 0;
  for (size_t at = page.find(needle); at != std::string::npos; at = page.find(needle, at + 1)) {
    n++;
  }
  return n;
}

class ContentAdmin : public Edge {
 protected:
  char id_[GDEFCORE_PUBLIC_ID_LEN + 1];
  std::string ada_;

  /* The pages run as the `defiant` program serves them, with subject keys. */
  bool HasKeys() const override { return true; }

  GDEFCORE_Catalog * Catalog() {
    GDEFCORE_Catalog * catalog = NULL;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_inst_catalog_open(inst_, id_, strlen(id_), &catalog));
    return catalog;
  }

  static GDEFCORE_Field Field(const char * name, int required, int many, size_t max_len) {
    GDEFCORE_Field f;
    memset(&f, 0, sizeof f);
    f.size = sizeof f;
    f.name = name;
    f.name_len = strlen(name);
    f.required = required;
    f.many = many;
    f.max_len = max_len;
    return f;
  }

  /* A permission of one action on one type, granted to the roles named. */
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

  /* The site, the two types (nothing in the library names them), and the
   * administrator's grants on both. */
  void Open() {
    Site(id_);
    GDEFCORE_Catalog * catalog = Catalog();
    GDEFCORE_Field recipe[3] = {Field("title", 1, 0, 80), Field("notes", 0, 1, 0),
        Field("summary", 0, 0, 400)};
    GDEFCORE_Field banner[1] = {Field("text", 1, 0, 0)};
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_type_define(catalog, kContent, strlen(kContent), GDEFCORE_TYPE_CONTENT,
            recipe, 3));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_type_define(catalog, kConfig, strlen(kConfig), GDEFCORE_TYPE_CONFIG,
            banner, 1));
    /* A decision holds a bounded number of grants, and these tests fill the
     * administrator's: nothing here exports, so the kit's grant makes room. */
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_access_revoke(catalog, "admin", 5, "Export posts", 12));
    for (const char * type : {kContent, kConfig}) {
      for (const char * action : {"create", "read", "update", "delete"}) {
        Allow(catalog, type, action, {"admin"});
      }
    }
    /* Content is published by its own button; configuration has no such one. */
    Allow(catalog, kContent, "publish", {"admin"});
    gdefcore_catalog_destroy(catalog);
    ada_ = CookieLine(Login("ada", "secret"));
  }

  /* A signed-in person who holds exactly these permissions on the content type. */
  std::string Person(const char * name, const std::vector<const char *> & actions,
      const char * type = kContent, bool area = true) {
    GDEFCORE_Catalog * catalog = Catalog();
    GDEFCORE_Keyring * keyring = gdefcore_inst_tenant_keyring(inst_, id_, strlen(id_));
    char principal[GDEFCORE_PUBLIC_ID_LEN + 1];
    char account[GDEFCORE_PUBLIC_ID_LEN + 1];
    const std::string role = std::string("role-") + name;
    EXPECT_EQ(GDEFCORE_OK, gdefcore_access_principal_create(catalog, principal));
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_access_role_create(catalog, role.c_str(), role.size(), NULL));
    for (const char * action : actions) {
      const std::string label = std::string(action) + " " + type;
      EXPECT_EQ(GDEFCORE_OK,
          gdefcore_access_grant(catalog, role.c_str(), role.size(), label.c_str(),
              label.size(), "core.role", 9));
    }
    /* Whoever may use the admin area, as the kit's editors may. */
    if (area) {
      EXPECT_EQ(GDEFCORE_OK,
          gdefcore_access_grant(catalog, role.c_str(), role.size(),
              GDEFCORE_ADMIN_USE_LABEL, strlen(GDEFCORE_ADMIN_USE_LABEL), "core.role", 9));
    }
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_access_principal_add_role(catalog, principal, strlen(principal),
            role.c_str(), role.size()));
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_account_bind(catalog, keyring, root_, sizeof root_, principal,
            strlen(principal), name, strlen(name), "pw-pw-pw", 8, account));
    gdefcore_catalog_destroy(catalog);
    return CookieLine(Login(name, "pw-pw-pw"));
  }

  /* A page the server answers as it answers one that does not exist. */
  static bool NotThere(const Reply & r) {
    return r.status == 404 && r.body == "Not found\n";
  }

  static std::string TokenOf(const std::string & page, const char * value) {
    return FormToken(page, (std::string("value=\"") + value + "\"").c_str());
  }

  Reply Post(const std::string & path, const std::string & cookie, const std::string & token,
      const std::string & rest) {
    return PostRaw(path.c_str(), cookie, "token=" + token + rest);
  }

  /* The "New" button of a type's list, then the form it leads to; the path of it. */
  std::string StartNew(const std::string & cookie, const char * type = kContent) {
    const std::string base = std::string("/admin/content/") + type;
    Reply list = Get(base.c_str(), cookie);
    const std::string token = TokenOf(list.body, "new");
    Reply made = Post(base, cookie, token, "&do=new");
    EXPECT_EQ(303, made.status) << list.body;
    return HeaderValue(made, "Location");
  }

  /* Make one published entity of the content type by the forms; the path of its
   * page. */
  std::string Make(const std::string & cookie, const std::string & title,
      const std::string & notes = std::string()) {
    const std::string path = StartNew(cookie);
    Reply form = Get(path.c_str(), cookie);
    EXPECT_EQ(200, form.status) << path;
    Reply saved = Post(path, cookie, TokenOf(form.body, "save"),
        "&do=publish&title=" + Enc(title) + "&notes=" + Enc(notes));
    EXPECT_EQ(303, saved.status) << saved.body;
    return path;
  }
};

}  // namespace

TEST_F(ContentAdmin, ATypeTheLibraryNeverHeardOfHasItsListCreateEditAndDeletePages) {
  Open();
  /* The index offers both defined types, the list is there, and there is a way in. */
  Reply index = Get("/admin/content", ada_);
  EXPECT_EQ(200, index.status);
  EXPECT_TRUE(Has(index.body, "href=\"/admin/content/site.recipe\""));
  EXPECT_TRUE(Has(index.body, "href=\"/admin/content/site.banner\""));
  Reply list = Get("/admin/content/site.recipe", ada_);
  EXPECT_FALSE(NotThere(list));
  EXPECT_TRUE(Has(list.body, "Nothing here yet.")) << list.body;
  EXPECT_FALSE(NotThere(Get("/admin/content/site.banner", ada_))) << "the other type as well";
  /* Create: the button reserves an entity and leads to its form. */
  const std::string path = StartNew(ada_);
  EXPECT_TRUE(Has(path, "/admin/content/site.recipe/")) << "[" << path << "]";
  Reply form = Get(path.c_str(), ada_);
  EXPECT_EQ(200, form.status);
  EXPECT_TRUE(Has(form.body, "name=\"title\""));
  EXPECT_TRUE(Has(form.body, "name=\"notes\""));
  EXPECT_TRUE(Has(form.body, "<textarea name=\"summary\"")) << "a long field is a text area";
  EXPECT_FALSE(Has(form.body, "Delete")) << "nothing is stored yet, so nothing to delete";
  Reply saved = Post(path, ada_, TokenOf(form.body, "save"),
      "&do=save&title=Soup&notes=stock&notes=salt&notes=&notes=pepper&summary=");
  EXPECT_EQ(303, saved.status) << saved.body;
  EXPECT_EQ("/admin/content/site.recipe", HeaderValue(saved, "Location"));
  /* The list shows it, with a way to edit it. */
  Reply listed = Get("/admin/content/site.recipe", ada_);
  EXPECT_TRUE(Has(listed.body, ">Soup</td>"));
  EXPECT_TRUE(Has(listed.body, path.c_str()));
  /* Edit: the form shows what is stored, one control to each value of a many field. */
  Reply edit = Get(path.c_str(), ada_);
  EXPECT_TRUE(Has(edit.body, "value=\"Soup\""));
  EXPECT_TRUE(Has(edit.body, "name=\"notes\" value=\"stock\"")) << edit.body;
  EXPECT_TRUE(Has(edit.body, "name=\"notes\" value=\"salt\""));
  EXPECT_TRUE(Has(edit.body, "name=\"notes\" value=\"pepper\""));
  Reply changed = Post(path, ada_, TokenOf(edit.body, "save"),
      "&do=save&title=Broth&notes=stock");
  EXPECT_EQ(303, changed.status);
  EXPECT_TRUE(Has(Get("/admin/content/site.recipe", ada_).body, ">Broth</td>"));
  EXPECT_FALSE(Has(Get("/admin/content/site.recipe", ada_).body, ">Soup</td>"));
  /* Delete: refused without the box ticked, then done, and the list is empty. */
  Reply page = Get(path.c_str(), ada_);
  const std::string drop = TokenOf(page.body, "delete");
  ASSERT_FALSE(drop.empty());
  Reply unticked = Post(path, ada_, drop, "&do=delete&confirm=no");
  EXPECT_EQ(200, unticked.status);
  EXPECT_TRUE(Has(unticked.body, "Nothing was changed"));
  EXPECT_TRUE(Has(Get("/admin/content/site.recipe", ada_).body, ">Broth</td>"));
  Reply deleted = Post(path, ada_, drop, "&do=delete&confirm=yes");
  EXPECT_EQ(303, deleted.status);
  EXPECT_FALSE(Has(Get("/admin/content/site.recipe", ada_).body, ">Broth</td>"));
  EXPECT_TRUE(Has(Get("/admin/content/site.recipe", ada_).body, "Nothing here yet."));
}

TEST_F(ContentAdmin, ARequiredFieldAndALimitRefuseTheFormAndGiveWhatWasTypedBack) {
  Open();
  const std::string path = StartNew(ada_);
  Reply form = Get(path.c_str(), ada_);
  Reply empty = Post(path, ada_, TokenOf(form.body, "save"), "&do=publish&title=&notes=a");
  EXPECT_EQ(200, empty.status);
  EXPECT_TRUE(Has(empty.body, "does not fit the field"));
  EXPECT_TRUE(Has(empty.body, "name=\"notes\" value=\"a\"")) << "what was typed comes back";
  Reply form2 = Get(path.c_str(), ada_);
  Reply long_title = Post(path, ada_, TokenOf(form2.body, "save"),
      "&do=save&title=" + Enc(std::string(200, 'x')));
  EXPECT_EQ(200, long_title.status);
  EXPECT_TRUE(Has(long_title.body, "does not fit the field"));
  EXPECT_TRUE(Has(long_title.body, "check its length, range or form")) << "beside the field";
  EXPECT_TRUE(Has(long_title.body, std::string(200, 'x').c_str()));
  EXPECT_TRUE(Has(Get("/admin/content/site.recipe", ada_).body, "Nothing here yet."));
  /* CONTROL: the same form with a value that fits. */
  Reply form3 = Get(path.c_str(), ada_);
  EXPECT_EQ(303, Post(path, ada_, TokenOf(form3.body, "save"), "&do=save&title=ok").status);
}

TEST_F(ContentAdmin, AValueIsInertInTheListTheFormAndTheMessages) {
  Open();
  const std::string path = Make(ada_, kHostile, kHostile);
  Reply listed = Get("/admin/content/site.recipe", ada_);
  EXPECT_FALSE(Has(listed.body, "<script>alert(1)"));
  EXPECT_FALSE(Has(listed.body, "<img src=x"));
  EXPECT_TRUE(Has(listed.body, "&lt;script&gt;alert(1)&lt;/script&gt;"));
  Reply edit = Get(path.c_str(), ada_);
  EXPECT_FALSE(Has(edit.body, "<script>alert(1)"));
  EXPECT_FALSE(Has(edit.body, "\"><img"));
  EXPECT_TRUE(Has(edit.body, "&lt;script&gt;alert(1)&lt;/script&gt;&quot;&gt;&lt;img"));
}

TEST_F(ContentAdmin, WhoMayDoWhatDecidesWhatIsThereAndAnythingElseIsNotThere) {
  Open();
  const std::string made = Make(ada_, "Soup");
  Reply gone = Get("/admin/content/site.nosuch", ada_);
  EXPECT_TRUE(NotThere(gone)) << "CONTROL: what not being there looks like";
  EXPECT_TRUE(NotThere(Get("/admin/content/core.role", ada_))) << "a built-in type";
  std::string reader = Person("reader", {"read"});
  std::string maker = Person("maker", {"create", "read"});
  std::string editor = Person("editor", {"update", "read"});
  std::string cleaner = Person("cleaner", {"delete", "read"});
  std::string nothing = Person("nothing", {});
  /* A person with only read has nothing to manage: the type is not there. */
  EXPECT_TRUE(NotThere(Get("/admin/content/site.recipe", reader)));
  EXPECT_EQ(gone.body, Get("/admin/content/site.recipe", reader).body);
  EXPECT_EQ(gone.body, Get("/admin/content/site.recipe", nothing).body);
  EXPECT_FALSE(Has(Get("/admin/content", reader).body, "site.recipe"));
  EXPECT_TRUE(Has(Get("/admin/content", reader).body, "There is no type you may manage."));
  EXPECT_FALSE(Has(Get("/admin/content", ada_).body, "There is no type you may manage."));
  /* Signed out: no admin page at all. */
  Reply out = Get("/admin/content/site.recipe", std::string());
  EXPECT_TRUE(out.status != 200 || NotThere(out));
  /* Create without update: the list and the button, no edit link, no way into
   * an entity made by someone else. */
  Reply make_list = Get("/admin/content/site.recipe", maker);
  EXPECT_FALSE(NotThere(make_list));
  EXPECT_TRUE(Has(make_list.body, "value=\"new\""));
  EXPECT_FALSE(Has(make_list.body, ">Edit</a>"));
  EXPECT_TRUE(NotThere(Get(made.c_str(), maker)));
  EXPECT_EQ(303, Post("/admin/content/site.recipe", maker,
                     TokenOf(make_list.body, "new"), "&do=new").status);
  /* Update without create: the edit link, no button; a new entity cannot be made. */
  Reply edit_list = Get("/admin/content/site.recipe", editor);
  EXPECT_FALSE(NotThere(edit_list));
  EXPECT_TRUE(Has(edit_list.body, ">Edit</a>"));
  EXPECT_FALSE(Has(edit_list.body, "value=\"new\""));
  Reply as_editor = Get(made.c_str(), editor);
  EXPECT_FALSE(NotThere(as_editor));
  EXPECT_FALSE(Has(as_editor.body, "value=\"delete\"")) << "no delete grant, no delete form";
  Reply not_made = PostRaw("/admin/content/site.recipe", editor,
      "token=" + TokenOf(Get("/admin/content/site.recipe", ada_).body, "new") + "&do=new");
  EXPECT_EQ(404, not_made.status) << "a token of another sign-in, and no grant";
  /* A token of the button is not a grant: someone who may create banners holds
   * such a token, and may update recipes (so the type is there for them), but may
   * not create one. */
  std::string mixed = Person("mixed", {"update", "read"});
  {
    GDEFCORE_Catalog * catalog = Catalog();
    const std::string role = "role-mixed";
    const std::string label = "create site.banner";
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_access_grant(catalog, role.c_str(), role.size(), label.c_str(), label.size(),
            "core.role", 9));
    gdefcore_catalog_destroy(catalog);
  }
  const std::string banner_list = Get("/admin/content/site.banner", mixed).body;
  const std::string borrowed = TokenOf(banner_list, "new");
  ASSERT_FALSE(borrowed.empty());
  EXPECT_EQ(404, Post("/admin/content/site.recipe", mixed, borrowed, "&do=new").status)
      << "a create grant on another type";
  /* Delete without update: the list is there and so is the entity's page. */
  Reply clean_page = Get(made.c_str(), cleaner);
  EXPECT_TRUE(Has(clean_page.body, "value=\"delete\""));
  EXPECT_FALSE(Has(clean_page.body, "value=\"save\"")) << "cannot update";
  /* A post of someone who may not is refused as a page that is not there, and writes nothing. */
  Reply form = Get(made.c_str(), ada_);
  Reply refused = Post(made, nothing, TokenOf(form.body, "save"), "&do=save&title=Mine");
  EXPECT_EQ(404, refused.status);
  Reply refused_reader = Post(made, reader, TokenOf(form.body, "save"), "&do=save&title=Mine");
  EXPECT_EQ(404, refused_reader.status);
  EXPECT_TRUE(Has(Get("/admin/content/site.recipe", ada_).body, ">Soup</td>"));
  EXPECT_FALSE(Has(Get("/admin/content/site.recipe", ada_).body, ">Mine</td>"));
}

TEST_F(ContentAdmin, EveryFormIsSignedForItsSessionItsPurposeAndItsEntity) {
  Open();
  const std::string one = Make(ada_, "One");
  const std::string two = Make(ada_, "Two");
  const std::string page = Get(one.c_str(), ada_).body;
  const std::string save = TokenOf(page, "save");
  const std::string drop = TokenOf(page, "delete");
  ASSERT_FALSE(save.empty());
  ASSERT_FALSE(drop.empty());
  for (const char * bad : {"", "x", "AAAA", "%00"}) {
    Reply r = Post(one, ada_, bad, "&do=save&title=Zzz");
    EXPECT_EQ(200, r.status) << bad;
    EXPECT_TRUE(Has(r.body, "was changed while you were editing")) << bad;
  }
  Reply none = PostRaw(one.c_str(), ada_, "do=save&title=Zzz");
  EXPECT_TRUE(Has(none.body, "was changed while you were editing"));
  /* The delete token is not a save token, nor the other entity's token. */
  EXPECT_TRUE(Has(Post(one, ada_, drop, "&do=save&title=Zzz").body, "while you were editing"));
  const std::string two_save = TokenOf(Get(two.c_str(), ada_).body, "save");
  EXPECT_TRUE(Has(Post(one, ada_, two_save, "&do=save&title=Zzz").body, "while you were editing"));
  EXPECT_TRUE(Has(Post(one, ada_, save, "&do=delete&confirm=yes").body, "while you were editing"));
  /* A token made for another sign-in. */
  std::string other = CookieLine(Login("ada", "secret"));
  EXPECT_TRUE(Has(Post(one, other, save, "&do=save&title=Zzz").body, "while you were editing"));
  EXPECT_FALSE(Has(Get("/admin/content/site.recipe", ada_).body, ">Zzz</td>"));
  /* A page of a type whose token was made for another path, or an Origin that is not ours. */
  Reply cross = PostRaw(one.c_str(), ada_, "token=" + save + "&do=save&title=Zzz",
      "http://evil.example");
  EXPECT_NE(303, cross.status);
  EXPECT_FALSE(Has(Get("/admin/content/site.recipe", ada_).body, ">Zzz</td>"));
  /* CONTROL: the right token. */
  EXPECT_EQ(303, Post(one, ada_, save, "&do=save&title=Fine").status);
  EXPECT_TRUE(Has(Get("/admin/content/site.recipe", ada_).body, ">Fine</td>"));
}

TEST_F(ContentAdmin, AFormOpenedBeforeAnotherSaveIsStaleAndWritesNothing) {
  Open();
  const std::string path = Make(ada_, "v1");
  const std::string first = TokenOf(Get(path.c_str(), ada_).body, "save");
  const std::string second = TokenOf(Get(path.c_str(), ada_).body, "save");
  ASSERT_EQ(303, Post(path, ada_, second, "&do=save&title=v2").status);
  Reply stale = Post(path, ada_, first, "&do=save&title=mine");
  EXPECT_EQ(200, stale.status);
  EXPECT_TRUE(Has(stale.body, "was changed while you were editing"));
  EXPECT_TRUE(Has(stale.body, "value=\"mine\"")) << "the text typed is given back";
  EXPECT_FALSE(Has(Get("/admin/content/site.recipe", ada_).body, ">mine</td>"));
  EXPECT_TRUE(Has(Get("/admin/content/site.recipe", ada_).body, ">v2</td>"));
  /* The same token twice: the second finds the entity moved. */
  ASSERT_EQ(303, Post(path, ada_, TokenOf(Get(path.c_str(), ada_).body, "save"),
                     "&do=save&title=v3").status);
}

TEST_F(ContentAdmin, ConfigurationIsChangedAndDeletedOnlyWithTheTypeNameTyped) {
  Open();
  const std::string path = StartNew(ada_, kConfig);
  Reply form = Get(path.c_str(), ada_);
  EXPECT_TRUE(Has(form.body, "type the type's name to confirm"));
  Reply unconfirmed = Post(path, ada_, TokenOf(form.body, "save"), "&do=save&text=Hello");
  EXPECT_EQ(200, unconfirmed.status);
  EXPECT_TRUE(Has(unconfirmed.body, "type name typed does not match"));
  EXPECT_TRUE(Has(Get("/admin/content/site.banner", ada_).body, "Nothing here yet."));
  Reply wrong = Post(path, ada_, TokenOf(Get(path.c_str(), ada_).body, "save"),
      "&do=save&text=Hello&confirm=site.recipe");
  EXPECT_EQ(200, wrong.status);
  Reply right = Post(path, ada_, TokenOf(Get(path.c_str(), ada_).body, "save"),
      "&do=save&text=Hello&confirm=site.banner");
  EXPECT_EQ(303, right.status) << right.body;
  EXPECT_TRUE(Has(Get("/admin/content/site.banner", ada_).body, ">Hello</td>"));
  Reply page = Get(path.c_str(), ada_);
  Reply wrong_drop = Post(path, ada_, TokenOf(page.body, "delete"), "&do=delete&confirm=yes");
  EXPECT_EQ(200, wrong_drop.status);
  EXPECT_TRUE(Has(Get("/admin/content/site.banner", ada_).body, ">Hello</td>"));
  Reply dropped = Post(path, ada_, TokenOf(Get(path.c_str(), ada_).body, "delete"),
      "&do=delete&confirm=site.banner");
  EXPECT_EQ(303, dropped.status);
  EXPECT_FALSE(Has(Get("/admin/content/site.banner", ada_).body, ">Hello</td>"));
}

TEST_F(ContentAdmin, ALongListIsPagedByPath) {
  Open();
  for (int i = 0; i < 27; i++) {
    Make(ada_, "item-" + std::to_string(100 + i));
  }
  Reply first = Get("/admin/content/site.recipe", ada_);
  EXPECT_TRUE(Has(first.body, "href=\"/admin/content/site.recipe/page/2\""));
  EXPECT_FALSE(Has(first.body, "rel=\"prev\""));
  Reply second = Get("/admin/content/site.recipe/page/2", ada_);
  EXPECT_FALSE(NotThere(second));
  EXPECT_TRUE(Has(second.body, "rel=\"prev\""));
  EXPECT_FALSE(Has(second.body, "rel=\"next\""));
  size_t rows_first = 0;
  size_t rows_second = 0;
  for (size_t at = 0; (at = first.body.find(">Edit</a>", at)) != std::string::npos; at++) {
    rows_first++;
  }
  for (size_t at = 0; (at = second.body.find(">Edit</a>", at)) != std::string::npos; at++) {
    rows_second++;
  }
  EXPECT_EQ(25u, rows_first);
  EXPECT_EQ(2u, rows_second);
  EXPECT_TRUE(NotThere(Get("/admin/content/site.recipe/page/0", ada_)));
  EXPECT_TRUE(NotThere(Get("/admin/content/site.recipe/page/x", ada_)));
}

TEST_F(ContentAdmin, AnEntityOfAnotherTypeIsNotThereUnderThisOne) {
  Open();
  const std::string recipe = Make(ada_, "Soup");
  const std::string id = recipe.substr(recipe.rfind('/') + 1);
  EXPECT_FALSE(NotThere(Get(recipe.c_str(), ada_)));
  EXPECT_TRUE(NotThere(Get(("/admin/content/site.banner/" + id).c_str(), ada_)));
  EXPECT_TRUE(NotThere(Get("/admin/content/site.recipe/not-an-id", ada_)));
  EXPECT_TRUE(NotThere(Get((recipe + "/extra").c_str(), ada_)));
  EXPECT_TRUE(NotThere(Get("/admin/content/site.recipe/..", ada_)));
}

TEST_F(ContentAdmin, TheAdminAreaPermissionIsStillWhatOpensThePages) {
  Open();
  const std::string made = Make(ada_, "Soup");
  /* Every grant on the type, and no right to the area: nothing is there. */
  std::string outsider = Person("outsider", {"create", "read", "update", "delete"}, kContent,
      false);
  EXPECT_TRUE(NotThere(Get("/admin/content", outsider)));
  EXPECT_TRUE(NotThere(Get("/admin/content/site.recipe", outsider)));
  EXPECT_TRUE(NotThere(Get(made.c_str(), outsider)));
  /* CONTROL: the same grants with the area. */
  std::string insider = Person("insider", {"create", "read", "update", "delete"});
  EXPECT_FALSE(NotThere(Get("/admin/content/site.recipe", insider)));
}

TEST_F(ContentAdmin, EmptyingAFieldClearsItAndTheMenuLeadsToTheAdmin) {
  Open();
  const std::string path = Make(ada_, "Soup", "stock\nsalt");
  Reply form = Get(path.c_str(), ada_);
  EXPECT_TRUE(Has(form.body, "stock\nsalt"));
  ASSERT_EQ(303, Post(path, ada_, TokenOf(form.body, "save"),
                     "&do=save&title=Soup&notes=&summary=").status);
  Reply after = Get(path.c_str(), ada_);
  EXPECT_FALSE(Has(after.body, "stock"));
  EXPECT_TRUE(Has(after.body, "value=\"Soup\""));
  /* The admin menu carries the way in. */
  EXPECT_TRUE(Has(Get("/admin", ada_).body, "href=\"/admin/content\""));
}


/* ---- every field type, rows and groups (web content admin story 2) -------- */

namespace {

const char kInvoice[] = "site.invoice";
const char kOrder[] = "site.order";
const char kPrivate[] = "site.diary";

const char * const kRecipeTarget[] = {"site.recipe"};
const size_t kRecipeTargetLen[] = {11};

/* @p f as a reference that names a recipe. */
GDEFCORE_Field ToRecipe(GDEFCORE_Field f) {
  f.targets = kRecipeTarget;
  f.target_lens = kRecipeTargetLen;
  f.target_count = 1;
  return f;
}

/* The value of the first control of this name on a page. */
std::string ValueOf(const std::string & page, const std::string & name) {
  const std::string key = "name=\"" + name + "\"";
  size_t at = page.find(key);
  if (at == std::string::npos) {
    return "<none>";
  }
  size_t end = page.find('>', at);
  size_t v = page.find(" value=\"", at);
  if (v == std::string::npos || v > end) {
    return "<none>";
  }
  v += 8;
  return page.substr(v, page.find('"', v) - v);
}

class ContentFields : public ContentAdmin {
 protected:
  static GDEFCORE_Field Typed(const char * name, int type, int required = 0, int many = 0) {
    GDEFCORE_Field f = Field(name, required, many, 0);
    f.type = type;
    return f;
  }

  static GDEFCORE_Field Group(const char * name, const GDEFCORE_Field * kids, size_t n,
      int required = 0, int many = 0) {
    GDEFCORE_Field f = Field(name, required, many, 0);
    f.type = GDEFSTOR_FIELD_GROUP;
    f.children = kids;
    f.child_count = n;
    return f;
  }

  void OpenTyped() {
    Open();
    GDEFCORE_Catalog * catalog = Catalog();
    GDEFCORE_Field invoice[8] = {Field("title", 1, 0, 0), Typed("qty", GDEFSTOR_FIELD_INTEGER),
        Typed("price", GDEFSTOR_FIELD_DECIMAL), Typed("paid", GDEFSTOR_FIELD_BOOLEAN),
        Typed("due", GDEFSTOR_FIELD_DATE), Typed("at", GDEFSTOR_FIELD_DATETIME),
        ToRecipe(Typed("customer", GDEFSTOR_FIELD_REFERENCE)),
        Typed("ratio", GDEFSTOR_FIELD_FLOAT)};
    invoice[1].has_range = 1;
    invoice[1].range_min = 1;
    invoice[1].range_max = 100;
    invoice[2].scale = 2;
    GDEFCORE_Field taxes[2] = {Typed("rate", GDEFSTOR_FIELD_DECIMAL, 1), Field("note", 0, 0, 0)};
    taxes[0].scale = 2;
    GDEFCORE_Field line_kids[4] = {Field("item", 1, 0, 0), Typed("qty", GDEFSTOR_FIELD_INTEGER),
        Field("tags", 0, 1, 0), Group("taxes", taxes, 2, 0, 1)};
    GDEFCORE_Field ship_kids[1] = {Field("city", 1, 0, 0)};
    GDEFCORE_Field order[4] = {Field("number", 1, 0, 0), Group("lines", line_kids, 4, 1, 1),
        Group("ship", ship_kids, 1, 0, 0), Field("memo", 0, 0, 0)};
    GDEFCORE_Field diary[4] = {Field("title", 1, 0, 0), Typed("owner", GDEFSTOR_FIELD_REFERENCE),
        Field("secret", 0, 0, 0), Group("entries", ship_kids, 1, 0, 1)};
    diary[2].personal = 1;
    diary[2].subject = "owner";
    diary[2].subject_len = 5;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_type_define(catalog, kInvoice, strlen(kInvoice),
                               GDEFCORE_TYPE_CONTENT, invoice, 8));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_type_define(catalog, kOrder, strlen(kOrder),
                               GDEFCORE_TYPE_CONTENT, order, 4));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_type_define(catalog, kPrivate, strlen(kPrivate),
                               GDEFCORE_TYPE_CONTENT, diary, 4));
    for (const char * type : {kInvoice, kOrder, kPrivate}) {
      for (const char * action : {"create", "read", "update", "delete", "publish"}) {
        Allow(catalog, type, action, {"admin"});
      }
    }
    gdefcore_catalog_destroy(catalog);
  }

  /* A form of a fresh entity, published: the path of its page and the reply. */
  Reply SaveNew(const char * type, const std::string & rest, std::string * path_out = NULL) {
    const std::string path = StartNew(ada_, type);
    Reply form = Get(path.c_str(), ada_);
    EXPECT_EQ(200, form.status) << path;
    if (path_out != NULL) {
      *path_out = path;
    }
    return Post(path, ada_, TokenOf(form.body, "save"), "&do=publish" + rest);
  }
};

}  // namespace

TEST_F(ContentFields, EveryFieldTypeHasTheControlItNeeds) {
  OpenTyped();
  Reply form = Get(StartNew(ada_, kInvoice).c_str(), ada_);
  EXPECT_TRUE(Has(form.body, "name=\"qty\" type=\"number\" step=\"1\" min=\"1\" max=\"100\""))
      << form.body;
  EXPECT_TRUE(Has(form.body, "name=\"price\" type=\"text\" inputmode=\"decimal\" "
                              "title=\"a number with at most 2 digits after the point\""));
  EXPECT_TRUE(Has(form.body, "<select name=\"paid\">"));
  EXPECT_TRUE(Has(form.body, "name=\"due\" type=\"date\""));
  EXPECT_TRUE(Has(form.body, "name=\"at\" type=\"text\" placeholder=\"2026-11-12T09:30:00Z\""));
  EXPECT_TRUE(Has(form.body, "name=\"customer\" type=\"text\" list=\"content-refs-1\""))
      << form.body;
  EXPECT_TRUE(Has(form.body, "name=\"ratio\" type=\"text\" inputmode=\"decimal\""));
  EXPECT_TRUE(Has(form.body, "<datalist id=\"content-refs-1\">"));
  EXPECT_FALSE(Has(form.body, "<datalist id=\"content-refs\">")) << "no field names every type";
}

TEST_F(ContentFields, AReferenceOffersAndAcceptsOnlyItsTargetTypes) {
  OpenTyped();
  const std::string recipe = Make(ada_, "Soup");
  const std::string rid = recipe.substr(recipe.rfind('/') + 1);
  GDEFCORE_Catalog * catalog = Catalog();
  static const char * const both[] = {"site.invoice", "site.recipe"};
  static const size_t both_len[] = {12, 11};
  static const char * const bills[] = {"site.invoice"};
  static const size_t bills_len[] = {12};
  GDEFCORE_Field card[5] = {Field("title", 1, 0, 0), ToRecipe(Typed("dish", GDEFSTOR_FIELD_REFERENCE)),
      Typed("either", GDEFSTOR_FIELD_REFERENCE), Typed("bill", GDEFSTOR_FIELD_REFERENCE),
      ToRecipe(Typed("side", GDEFSTOR_FIELD_REFERENCE))};
  card[2].targets = both;
  card[2].target_lens = both_len;
  card[2].target_count = 2;
  card[3].targets = bills;
  card[3].target_lens = bills_len;
  card[3].target_count = 1;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_type_define(catalog, "site.card", 9, GDEFCORE_TYPE_CONTENT, card, 5));
  /* A role holds a bounded number of grants, and the administrator's is full
   * with the typed records'. */
  char principal[GDEFCORE_PUBLIC_ID_LEN + 1];
  ASSERT_EQ(GDEFCORE_OK, gdefcore_access_admin_principal(catalog, principal));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_access_role_create(catalog, "cards", 5, NULL));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_access_principal_add_role(catalog, principal, strlen(principal), "cards", 5));
  for (const char * action : {"create", "read", "update", "delete"}) {
    Allow(catalog, "site.card", action, {"cards"});
  }
  gdefcore_catalog_destroy(catalog);

  const std::string path = StartNew(ada_, "site.card");
  Reply form = Get(path.c_str(), ada_);
  /* One datalist to each distinct list, shared by the fields that have it. */
  EXPECT_TRUE(Has(form.body, "name=\"dish\" type=\"text\" list=\"content-refs-1\"")) << form.body;
  EXPECT_TRUE(Has(form.body, "name=\"either\" type=\"text\" list=\"content-refs-2\""));
  EXPECT_TRUE(Has(form.body, "name=\"bill\" type=\"text\" list=\"content-refs-3\""));
  EXPECT_TRUE(Has(form.body, "name=\"side\" type=\"text\" list=\"content-refs-1\""));
  EXPECT_EQ(3u, CountOf(form.body, "<datalist "));
  /* The recipe is offered by the two lists that name recipes, and not by the
   * list of invoices. */
  EXPECT_EQ(2u, CountOf(form.body, "value=\"" + rid + "\" label=")) << form.body;
  Reply typed = Post(path, ada_, TokenOf(form.body, "save"), "&do=save&title=A&bill=" + rid);
  EXPECT_EQ(200, typed.status) << typed.body;
  EXPECT_TRUE(Has(typed.body, "must be the id of one of the entities offered"));
  Reply ok = Post(path, ada_, TokenOf(Get(path.c_str(), ada_).body, "save"),
      "&do=save&title=A&dish=" + rid + "&either=" + rid);
  EXPECT_EQ(303, ok.status) << ok.body;
}

TEST_F(ContentFields, EveryTypeOfALongListIsOffered) {
  Open();
  static const char * const types[5] = {"site.ra", "site.rb", "site.rc",
      "site.rd", "site.re"};
  static const size_t lens[5] = {7, 7, 7, 7, 7};
  std::string last;
  GDEFCORE_Catalog * catalog = Catalog();
  for (size_t t = 0; t < 5; t++) {
    GDEFCORE_Field title = Field("title", 1, 0, 0);
    ASSERT_EQ(GDEFCORE_OK, gdefcore_type_define(catalog, types[t], lens[t],
        GDEFCORE_TYPE_CONTENT, &title, 1));
    Allow(catalog, types[t], "read", {"admin"});
    /* The first four fill the list by themselves, were each given 40. */
    for (int i = 0; i < (t < 4 ? 40 : 1); i++) {
      char id[GDEFCORE_PUBLIC_ID_LEN + 1];
      GDEFCORE_Changeset * cs = NULL;
      const char * text = "x";
      const size_t len = 1;
      GDEFCORE_Value v;
      memset(&v, 0, sizeof v);
      v.size = sizeof v;
      v.field = "title";
      v.field_len = 5;
      v.texts = &text;
      v.text_lens = &len;
      v.count = 1;
      ASSERT_EQ(GDEFCORE_OK,
          gdefcore_entity_create(catalog, types[t], lens[t], id, NULL));
      ASSERT_EQ(GDEFCORE_OK,
          gdefcore_changeset_prepare(catalog, NULL, 0, &cs));
      ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_save(cs, id,
          GDEFCORE_PUBLIC_ID_LEN, "en", 2, &v, 1));
      ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
      gdefcore_changeset_destroy(cs);
      last = id;
    }
  }
  GDEFCORE_Field ref = Field("any", 0, 0, 0);
  ref.type = GDEFSTOR_FIELD_REFERENCE;
  ref.targets = types;
  ref.target_lens = lens;
  ref.target_count = 5;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_type_define(catalog, "site.holder", 11,
      GDEFCORE_TYPE_CONTENT, &ref, 1));
  for (const char * action : {"create", "read", "update"}) {
    Allow(catalog, "site.holder", action, {"admin"});
  }
  gdefcore_catalog_destroy(catalog);

  Reply form = Get(StartNew(ada_, "site.holder").c_str(), ada_);
  const std::string fifth = "value=\"" + last + "\" label=\"site.re: x\"";
  EXPECT_TRUE(Has(form.body, fifth.c_str())) << form.body;
  EXPECT_EQ(30u, CountOf(form.body, "label=\"site.ra: "));
  EXPECT_EQ(30u + 30u + 30u + 30u + 1u, CountOf(form.body, " label=\"site.r"));
}

/* A subject reference names no targets: it offers any content, and takes an id
 * typed in. */
TEST_F(ContentFields, ASubjectReferenceOffersAnyContentAndSaves) {
  OpenTyped();
  const std::string recipe = Make(ada_, "Soup");
  const std::string rid = recipe.substr(recipe.rfind('/') + 1);
  std::string path;
  Reply form = Get(StartNew(ada_, kPrivate).c_str(), ada_);
  EXPECT_TRUE(Has(form.body, "name=\"owner\" type=\"text\" list=\"content-refs\""))
      << form.body;
  EXPECT_TRUE(Has(form.body, "<datalist id=\"content-refs\">"));
  const std::string offered = "value=\"" + rid + "\" label=\"site.recipe: Soup\"";
  EXPECT_TRUE(Has(form.body, offered.c_str()));
  Reply saved = SaveNew(kPrivate, "&title=Day+one&owner=" + rid, &path);
  EXPECT_EQ(303, saved.status) << saved.body;
  EXPECT_EQ(rid, ValueOf(Get(path.c_str(), ada_).body, "owner"));
}

TEST_F(ContentFields, AValueOfTheWrongKindIsToldBesideItsFieldAndWhatWasTypedComesBack) {
  OpenTyped();
  std::string path;
  Reply bad = SaveNew(kInvoice,
      "&title=Rent&qty=abc&price=1.234&paid=maybe&due=2026-13-45&at=yesterday"
      "&customer=not-an-id&ratio=lots",
      &path);
  EXPECT_EQ(200, bad.status);
  for (const char * msg : {"must be a whole number", "has more digits after the point",
           "must be yes or no", "must be a date, as 2026-11-12",
           "must be a date and time", "must be the id of one of the entities offered",
           "must be a number"}) {
    EXPECT_TRUE(Has(bad.body, msg)) << msg;
  }
  EXPECT_EQ("abc", ValueOf(bad.body, "qty"));
  EXPECT_EQ("1.234", ValueOf(bad.body, "price"));
  EXPECT_EQ("Rent", ValueOf(bad.body, "title"));
  EXPECT_TRUE(Has(bad.body, "aria-invalid=\"true\""));
  EXPECT_TRUE(Has(Get("/admin/content/site.invoice", ada_).body, "Nothing here yet."))
      << "nothing was written";
  /* A value the core's range refuses is told beside its field too. */
  Reply form = Get(path.c_str(), ada_);
  Reply range = Post(path, ada_, TokenOf(form.body, "save"), "&do=save&title=Rent&qty=500");
  EXPECT_EQ(200, range.status);
  EXPECT_TRUE(Has(range.body, "does not fit the field: check its length, range or form"));
  EXPECT_EQ("500", ValueOf(range.body, "qty"));
}

TEST_F(ContentFields, EveryTypedValueIsSavedAndShownAsTheCoreHoldsIt) {
  OpenTyped();
  const std::string made = Make(ada_, "Soup");  /* a recipe, to refer to */
  Reply recipes = Get("/admin/content/site.recipe", ada_);
  ASSERT_TRUE(Has(recipes.body, "Soup"));
  std::string path;
  Reply listed = Get(StartNew(ada_, kInvoice).c_str(), ada_);
  const std::string rid = made.substr(made.rfind('/') + 1);
  EXPECT_TRUE(Has(listed.body, ("value=\"" + rid + "\"").c_str())) << "the entity is offered by its id";
  EXPECT_TRUE(Has(listed.body, "label=\"site.recipe: Soup\"")) << "and known by its name";
  Reply saved = SaveNew(kInvoice,
      "&title=Rent&qty=5&price=12.5&paid=true&due=2026-11-12&at=2026-11-12T09:30:00Z"
      "&customer=" + rid + "&ratio=0.25",
      &path);
  EXPECT_EQ(303, saved.status) << saved.body;
  Reply edit = Get(path.c_str(), ada_);
  EXPECT_EQ("5", ValueOf(edit.body, "qty"));
  EXPECT_EQ("12.50", ValueOf(edit.body, "price"));
  EXPECT_TRUE(Has(edit.body, "<option value=\"true\" selected>"));
  EXPECT_EQ("2026-11-12", ValueOf(edit.body, "due"));
  EXPECT_EQ("2026-11-12T09:30:00Z", ValueOf(edit.body, "at"));
  EXPECT_EQ(rid, ValueOf(edit.body, "customer"));
  /* Blank an optional field: it is cleared; the rest stays. */
  Reply cleared = Post(path, ada_, TokenOf(edit.body, "save"), "&do=save&title=Rent&qty=5");
  EXPECT_EQ(303, cleared.status) << cleared.body;
  Reply again = Get(path.c_str(), ada_);
  EXPECT_EQ("5", ValueOf(again.body, "qty"));
  EXPECT_EQ("", ValueOf(again.body, "customer")) << "a reference left blank is cleared";
  EXPECT_EQ("", ValueOf(again.body, "price"));
  EXPECT_TRUE(Has(again.body, "<option value=\"\" selected>") ||
              !Has(again.body, "<option value=\"true\" selected>"));
}

TEST_F(ContentFields, AReferenceLabelTooLongToShowIsCutBetweenCharacters) {
  OpenTyped();
  /* "site.recipe: " is 13 bytes of the 80 a label holds, leaving 67 for the
   * name. 66 ASCII bytes and then two-byte characters put a character across
   * the 67th byte, which a byte cut would split. */
  const std::string name = std::string(66, 'a') + "\xC3\xA9\xC3\xA9\xC3\xA9";
  const std::string made = Make(ada_, name);
  const std::string rid = made.substr(made.rfind('/') + 1);
  Reply listed = Get(StartNew(ada_, kInvoice).c_str(), ada_);
  ASSERT_TRUE(Has(listed.body, ("value=\"" + rid + "\"").c_str()));
  EXPECT_TRUE(Has(listed.body, ("label=\"site.recipe: " + std::string(66, 'a') + "\"").c_str()))
      << "the character that does not fit is left out whole";
  EXPECT_FALSE(Has(listed.body, ("site.recipe: " + std::string(66, 'a') + "\xC3\"").c_str()))
      << "never half of it";
}

TEST_F(ContentFields, ACustomerOnlyTheEditorMaySeeIsNotOfferedAndNotAccepted) {
  OpenTyped();
  const std::string made = Make(ada_, "Secret soup");
  const std::string rid = made.substr(made.rfind('/') + 1);
  /* Bob may write invoices and read them, and may not read recipes. */
  std::string bob = Person("bob", {"create", "read", "update"}, kInvoice);
  const std::string path = StartNew(bob, kInvoice);
  Reply form = Get(path.c_str(), bob);
  EXPECT_EQ(200, form.status);
  EXPECT_FALSE(Has(form.body, rid.c_str())) << "not offered";
  EXPECT_FALSE(Has(form.body, "Secret soup"));
  Reply typed = Post(path, bob, TokenOf(form.body, "save"),
      "&do=save&title=Rent&customer=" + rid);
  EXPECT_EQ(200, typed.status);
  EXPECT_TRUE(Has(typed.body, "must be the id of one of the entities offered"));
  EXPECT_TRUE(Has(Get("/admin/content/site.invoice", ada_).body, "Nothing here yet."));
  /* CONTROL: the editor, who may read recipes, may name it. */
  Reply ok = Post(path, ada_, TokenOf(Get(path.c_str(), ada_).body, "save"),
      "&do=save&title=Rent&customer=" + rid);
  EXPECT_EQ(303, ok.status) << ok.body;
}

TEST_F(ContentFields, AManyFieldIsARowToEachValueAndRowsCanBeAddedWithoutSaving) {
  OpenTyped();
  std::string path;
  Reply saved = SaveNew("site.recipe", "&title=Soup&notes=stock&notes=salt", &path);
  EXPECT_EQ(303, saved.status);
  Reply edit = Get(path.c_str(), ada_);
  EXPECT_EQ(4u, CountOf(edit.body, "name=\"notes\"")) << "two values and two blank rows";
  /* Add rows: the typed values stay, two more rows come, and nothing is written. */
  Reply more = Post(path, ada_, TokenOf(edit.body, "save"),
      "&do=more&title=Changed&notes=stock&notes=salt&notes=&notes=");
  EXPECT_EQ(200, more.status);
  EXPECT_EQ(6u, CountOf(more.body, "name=\"notes\""));
  EXPECT_EQ("Changed", ValueOf(more.body, "title"));
  EXPECT_FALSE(Has(more.body, "does not fit"));
  EXPECT_TRUE(Has(Get("/admin/content/site.recipe", ada_).body, ">Soup</td>"))
      << "adding rows wrote nothing";
  /* Take a value away by blanking its row; the blanks are not values. */
  Reply form = Get(path.c_str(), ada_);
  Reply dropped = Post(path, ada_, TokenOf(form.body, "save"),
      "&do=save&title=Soup&notes=&notes=salt&notes=&notes=");
  EXPECT_EQ(303, dropped.status);
  Reply after = Get(path.c_str(), ada_);
  EXPECT_FALSE(Has(after.body, "value=\"stock\""));
  EXPECT_TRUE(Has(after.body, "name=\"notes\" value=\"salt\""));
  EXPECT_EQ(3u, CountOf(after.body, "name=\"notes\"")) << "one value and two blank rows";
  /* More rows needs the form's token as every post does. */
  Reply forged = PostRaw(path.c_str(), ada_, "token=x&do=more&title=Soup");
  EXPECT_TRUE(Has(forged.body, "this was changed while you were editing"));
}

TEST_F(ContentFields, AGroupIsItemsThatKeepTheirIdentityAndCanBeAddedAndTakenAway) {
  OpenTyped();
  std::string path;
  Reply start = Get(StartNew(ada_, kOrder).c_str(), ada_);
  EXPECT_TRUE(Has(start.body, "name=\"lines-0--i\" value=\"0\"")) << "one blank item to fill";
  EXPECT_TRUE(Has(start.body, "name=\"lines-0-item\""));
  EXPECT_TRUE(Has(start.body, "name=\"lines-0-taxes-0-rate\"")) << "a group in a group";
  EXPECT_FALSE(Has(start.body, "name=\"lines-1-item\""));
  /* A group that is required wants an item. */
  Reply none = SaveNew(kOrder, "&number=1", &path);
  EXPECT_EQ(200, none.status);
  EXPECT_TRUE(Has(none.body, "at least one is required"));
  /* Two items, tags, a tax and a single group. */
  Reply form = Get(path.c_str(), ada_);
  Reply saved = Post(path, ada_, TokenOf(form.body, "save"),
      "&do=publish&number=1&memo=hi"
      "&lines-0--i=0&lines-0-item=Pipe&lines-0-qty=2&lines-0-tags=a&lines-0-tags=b"
      "&lines-0-taxes-0--i=0&lines-0-taxes-0-rate=7.5&lines-0-taxes-0-note=VAT"
      "&lines-1--i=0&lines-1-item=Tap&lines-1-qty=1"
      "&lines-2--i=0&lines-2-item=&lines-2-qty="
      "&ship-0--i=0&ship-0-city=Oslo");
  EXPECT_EQ(303, saved.status) << saved.body;
  Reply edit = Get(path.c_str(), ada_);
  EXPECT_EQ("Pipe", ValueOf(edit.body, "lines-0-item")) << edit.body;
  EXPECT_EQ("Tap", ValueOf(edit.body, "lines-1-item"));
  EXPECT_EQ("<none>", ValueOf(edit.body, "lines-3-item")) << "a blank row was not an item";
  EXPECT_EQ("7.50", ValueOf(edit.body, "lines-0-taxes-0-rate"));
  EXPECT_EQ("Oslo", ValueOf(edit.body, "ship-0-city"));
  EXPECT_TRUE(Has(edit.body, "name=\"lines-2-item\"")) << "and a blank item to add";
  EXPECT_EQ("hi", ValueOf(edit.body, "memo"));
  const std::string id0 = ValueOf(edit.body, "lines-0--i");
  const std::string id1 = ValueOf(edit.body, "lines-1--i");
  EXPECT_NE("0", id0);
  EXPECT_NE(id0, id1);
  /* Save again, changing one item and taking the other away: the one that
   * stays keeps its identity. */
  Reply second = Post(path, ada_, TokenOf(edit.body, "save"),
      "&do=save&number=1&memo=hi"
      "&lines-0--i=" + id0 + "&lines-0-item=Pipe&lines-0-qty=3&lines-0-tags=a"
      "&lines-0-taxes-0--i=" + ValueOf(edit.body, "lines-0-taxes-0--i") +
      "&lines-0-taxes-0-rate=7.5"
      "&lines-1--i=" + id1 + "&lines-1--rm=1&lines-1-item=Tap"
      "&ship-0--i=" + ValueOf(edit.body, "ship-0--i") + "&ship-0-city=Oslo");
  EXPECT_EQ(303, second.status) << second.body;
  Reply last = Get(path.c_str(), ada_);
  EXPECT_EQ("3", ValueOf(last.body, "lines-0-qty"));
  EXPECT_EQ(id0, ValueOf(last.body, "lines-0--i"));
  EXPECT_EQ("", ValueOf(last.body, "lines-1-item")) << "the one taken away is gone; a blank one is to fill";
  EXPECT_FALSE(Has(last.body, "value=\"Tap\""));
  /* A value of the wrong kind inside an item is told beside it. */
  Reply wrong = Post(path, ada_, TokenOf(last.body, "save"),
      "&do=save&number=1&lines-0--i=" + id0 + "&lines-0-item=Pipe&lines-0-qty=many"
      "&lines-0-taxes-0--i=0&lines-0-taxes-0-rate=lots");
  EXPECT_EQ(200, wrong.status);
  EXPECT_TRUE(Has(wrong.body, "must be a whole number"));
  EXPECT_TRUE(Has(wrong.body, "must be a number"));
  EXPECT_EQ("many", ValueOf(wrong.body, "lines-0-qty"));
  /* A required field of an item that is there is wanted. */
  Reply missing = Post(path, ada_, TokenOf(Get(path.c_str(), ada_).body, "save"),
      "&do=save&number=1&lines-0--i=" + id0 + "&lines-0-item=&lines-0-qty=1");
  EXPECT_EQ(200, missing.status);
  EXPECT_TRUE(Has(missing.body, "is required"));
  /* More items without saving. */
  Reply more = Post(path, ada_, TokenOf(Get(path.c_str(), ada_).body, "save"),
      "&do=more&number=1&lines-0--i=" + id0 + "&lines-0-item=Pipe&lines-0-qty=3");
  EXPECT_EQ(200, more.status);
  EXPECT_TRUE(Has(more.body, "name=\"lines-1-item\""));
  EXPECT_EQ("Pipe", ValueOf(more.body, "lines-0-item"));
}

TEST_F(ContentFields, ATypeWithAPersonalFieldKeepsItsGroupsAsTheyAreAndSaysSo) {
  OpenTyped();
  std::string path;
  Reply saved = SaveNew(kPrivate, "&title=Day+one", &path);
  EXPECT_EQ(303, saved.status) << saved.body;
  Reply edit = Get(path.c_str(), ada_);
  EXPECT_TRUE(Has(edit.body, "entries is kept as it is: this type holds personal values"));
  EXPECT_FALSE(Has(edit.body, "name=\"entries-0-city\""));
  EXPECT_FALSE(Has(edit.body, "name=\"secret\""));
  Reply changed = Post(path, ada_, TokenOf(edit.body, "save"), "&do=save&title=Day+two");
  EXPECT_EQ(303, changed.status);
  EXPECT_TRUE(Has(Get(path.c_str(), ada_).body, "value=\"Day two\""));
}

TEST_F(ContentFields, AFieldThePersonMayNotUpdateIsNotOnTheirFormAndIsKeptAsItWas) {
  OpenTyped();
  {
    /* The memo of an order is the editor's alone: a permission of its own. */
    GDEFCORE_Catalog * catalog = Catalog();
    GDEFCORE_Permission p;
    memset(&p, 0, sizeof p);
    p.size = sizeof p;
    p.label = "update memo of order";
    p.label_len = strlen(p.label);
    p.module_name = "site";
    p.module_name_len = 4;
    p.action = "update";
    p.action_len = 6;
    p.condition = GDEFCORE_ACCESS_ANY;
    p.type_name = kOrder;
    p.type_name_len = strlen(kOrder);
    p.field = "memo";
    p.field_len = 4;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_access_declare(catalog, &p));
    /* A role of its own: the administrator's holds as many grants as one may. */
    char principal[GDEFCORE_PUBLIC_ID_LEN + 1];
    ASSERT_EQ(GDEFCORE_OK, gdefcore_access_admin_principal(catalog, principal));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_access_role_create(catalog, "memos", 5, NULL));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_access_principal_add_role(catalog, principal, strlen(principal), "memos", 5));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_access_grant(catalog, "memos", 5, p.label, p.label_len, "core.role", 9));
    gdefcore_catalog_destroy(catalog);
  }
  std::string path;
  Reply made = SaveNew(kOrder,
      "&number=1&memo=keep&lines-0--i=0&lines-0-item=Pipe&lines-0-qty=1"
      "&lines-0-tags=a&ship-0--i=0&ship-0-city=Oslo",
      &path);
  ASSERT_EQ(303, made.status) << made.body;
  const std::string eve = Person("eve", {"read", "update"}, kOrder);
  Reply form = Get(path.c_str(), eve);
  EXPECT_EQ(200, form.status);
  EXPECT_TRUE(Has(form.body, "name=\"number\""));
  EXPECT_FALSE(Has(form.body, "name=\"memo\"")) << "not hers to change, so not on her form";
  Reply saved = Post(path, eve, TokenOf(form.body, "save"),
      "&do=save&number=2&lines-0--i=" + ValueOf(form.body, "lines-0--i") +
      "&lines-0-item=Pipe&lines-0-qty=1&lines-0-tags=a&ship-0--i=" +
      ValueOf(form.body, "ship-0--i") + "&ship-0-city=Oslo");
  EXPECT_EQ(303, saved.status) << saved.body;
  Reply after = Get(path.c_str(), ada_);
  EXPECT_EQ("2", ValueOf(after.body, "number"));
  EXPECT_EQ("keep", ValueOf(after.body, "memo")) << "what she could not change is as it was";
  EXPECT_EQ("Pipe", ValueOf(after.body, "lines-0-item"));
  EXPECT_EQ("Oslo", ValueOf(after.body, "ship-0-city"));
  /* A memo she posts anyway is not taken. */
  Reply forged = Post(path, eve, TokenOf(Get(path.c_str(), eve).body, "save"),
      "&do=save&number=2&memo=forged&lines-0--i=" + ValueOf(after.body, "lines-0--i") +
      "&lines-0-item=Pipe&lines-0-qty=1&ship-0--i=" + ValueOf(after.body, "ship-0--i") +
      "&ship-0-city=Oslo");
  EXPECT_EQ(303, forged.status);
  EXPECT_EQ("keep", ValueOf(Get(path.c_str(), ada_).body, "memo"));
}

/* ---- the language of a record (fallback reads) ----------------------------- */

namespace {

class ContentLanguages : public ContentAdmin {
 protected:
  /* A type whose title, summary and note are each language's own, and one with
   * a group, which the form saves as a tree. */
  void Define(GDEFCORE_Catalog * catalog) {
    GDEFCORE_Field story[3] = {Field("title", 1, 0, 80), Field("summary", 0, 0, 80),
        Field("note", 0, 0, 80)};
    for (GDEFCORE_Field & f : story) {
      f.translatable = 1;
    }
    GDEFCORE_Field text = Field("text", 0, 0, 80);
    text.translatable = 1;
    GDEFCORE_Field steps[2] = {Field("title", 1, 0, 80), Field("steps", 0, 1, 0)};
    steps[0].translatable = 1;
    steps[1].type = GDEFSTOR_FIELD_GROUP;
    steps[1].children = &text;
    steps[1].child_count = 1;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_type_define(catalog, "site.story", 10,
        GDEFCORE_TYPE_CONTENT, story, 3));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_type_define(catalog, "site.howto", 10,
        GDEFCORE_TYPE_CONTENT, steps, 2));
    for (const char * type : {"site.story", "site.howto"}) {
      for (const char * action : {"create", "read", "update", "delete", "publish"}) {
        Allow(catalog, type, action, {"admin"});
      }
    }
  }

  static void Save(GDEFCORE_Catalog * catalog, const std::string & entity, const char * lang,
      const std::vector<std::pair<const char *, const char *>> & values) {
    std::vector<GDEFCORE_Value> v(values.size());
    std::vector<const char *> slots(values.size());
    std::vector<size_t> lens(values.size());
    for (size_t i = 0; i < values.size(); i++) {
      OneValue(&v[i], values[i].first, values[i].second, &slots[i], &lens[i]);
    }
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_entity_save(cs, entity.data(), entity.size(), lang,
        strlen(lang), v.data(), v.size()));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
    gdefcore_changeset_destroy(cs);
  }

  /* What @p lang itself holds for the field, or "" for nothing. */
  static std::string Own(GDEFCORE_Catalog * catalog, const std::string & entity,
      const char * lang, const char * field) {
    char ** texts = NULL;
    size_t * lens = NULL;
    size_t count = 0;
    std::string out;
    if (gdefcore_entity_values(catalog, NULL, GDEFCORE_VIEW_CURRENT, entity.data(),
            entity.size(), lang, strlen(lang), field, strlen(field), &texts, &lens,
            &count) == GDEFCORE_OK && count > 0) {
      out.assign(texts[0], lens[0]);
    }
    gdefcore_values_free(catalog, texts, lens, count);
    return out;
  }

  static std::string Create(GDEFCORE_Catalog * catalog, const char * type) {
    char entity[GDEFCORE_PUBLIC_ID_LEN + 1] = {0};
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_create(catalog, type, strlen(type), entity, NULL));
    return entity;
  }
};

}  // namespace

TEST_F(ContentLanguages, ARecordIsListedInTheSitesLanguageAndEditedInItsOwn) {
  Open();
  GDEFCORE_Catalog * catalog = Catalog();
  Define(catalog);
  Languages(catalog, "en fr");
  const std::string made = Create(catalog, "site.story");
  Save(catalog, made, "fr", {{"title", "Soupe"}, {"note", "bouillon"}});
  Save(catalog, made, "en", {{"summary", "A broth"}});
  const std::string path = "/admin/content/site.story/" + made;
  /* The list shows each value in the site's default, else the record's own. */
  Reply listed = Get("/admin/content/site.story", ada_);
  EXPECT_TRUE(Has(listed.body, ">Soupe</td>")) << listed.body;
  EXPECT_TRUE(Has(listed.body, ">A broth</td>"));
  /* The form holds what the record's language holds, and nothing else. */
  Reply edit = Get(path.c_str(), ada_);
  EXPECT_TRUE(Has(edit.body, "value=\"Soupe\"")) << edit.body;
  EXPECT_TRUE(Has(edit.body, "value=\"bouillon\""));
  EXPECT_FALSE(Has(edit.body, "A broth"));
  /* An empty input clears what French holds, and writes nothing where French
   * holds nothing, whatever the list shows. */
  Reply saved = Post(path, ada_, TokenOf(edit.body, "save"),
      "&do=save&title=Potage&summary=&note=");
  EXPECT_EQ(303, saved.status) << saved.body;
  EXPECT_EQ("fr", SourceOf(catalog, made));
  EXPECT_EQ("Potage", Own(catalog, made, "fr", "title"));
  EXPECT_EQ("", Own(catalog, made, "fr", "note"));
  EXPECT_EQ("", Own(catalog, made, "fr", "summary"));
  EXPECT_EQ("A broth", Own(catalog, made, "en", "summary"));
  EXPECT_EQ("", Own(catalog, made, "en", "title"));
  EXPECT_TRUE(Has(Get("/admin/content/site.story", ada_).body, ">Potage</td>"));
  gdefcore_catalog_destroy(catalog);
}

TEST_F(ContentLanguages, ATypeWithAGroupIsEditedInTheRecordsOwnLanguage) {
  Open();
  GDEFCORE_Catalog * catalog = Catalog();
  Define(catalog);
  Languages(catalog, "en fr");
  const std::string made = Create(catalog, "site.howto");
  Save(catalog, made, "fr", {{"title", "Recette"}});
  const std::string path = "/admin/content/site.howto/" + made;
  Reply edit = Get(path.c_str(), ada_);
  EXPECT_TRUE(Has(edit.body, "value=\"Recette\"")) << edit.body;
  Reply saved = Post(path, ada_, TokenOf(edit.body, "save"), "&do=save&title=Potage");
  EXPECT_EQ(303, saved.status) << saved.body;
  EXPECT_EQ("fr", SourceOf(catalog, made));
  EXPECT_EQ("Potage", Own(catalog, made, "fr", "title"));
  EXPECT_EQ("", Own(catalog, made, "en", "title"));
  gdefcore_catalog_destroy(catalog);
}

TEST_F(ContentLanguages, ANewRecordIsWrittenInTheSitesDefaultLanguage) {
  Open();
  GDEFCORE_Catalog * catalog = Catalog();
  Define(catalog);
  Languages(catalog, "fr en");
  const std::string path = StartNew(ada_, "site.story");
  Reply form = Get(path.c_str(), ada_);
  Reply saved = Post(path, ada_, TokenOf(form.body, "save"), "&do=save&title=Soupe");
  EXPECT_EQ(303, saved.status) << saved.body;
  const std::string made = path.substr(path.rfind('/') + 1);
  EXPECT_EQ("fr", SourceOf(catalog, made));
  EXPECT_EQ("Soupe", Own(catalog, made, "fr", "title"));
  gdefcore_catalog_destroy(catalog);
}

/* A new record's form is filled and saved in the site's default. One signed
 * before the default changed would be saved under another language than it was
 * filled in, so it is out of date. */
TEST_F(ContentLanguages, ANewRecordsFormSignedBeforeTheDefaultChangedIsStale) {
  Open();
  GDEFCORE_Catalog * catalog = Catalog();
  Define(catalog);
  Languages(catalog, "fr en");
  const std::string path = StartNew(ada_, "site.story");
  Reply form = Get(path.c_str(), ada_);
  Languages(catalog, "en fr");
  Reply saved = Post(path, ada_, TokenOf(form.body, "save"), "&do=save&title=Soupe");
  EXPECT_EQ(200, saved.status) << saved.body;
  EXPECT_TRUE(Has(saved.body, "this was changed while you were editing")) << saved.body;
  const std::string made = path.substr(path.rfind('/') + 1);
  EXPECT_EQ("", SourceOf(catalog, made));
  /* The form drawn with the refusal is the current one. */
  Reply again = Post(path, ada_, TokenOf(saved.body, "save"), "&do=save&title=Soup");
  EXPECT_EQ(303, again.status) << again.body;
  EXPECT_EQ("en", SourceOf(catalog, made));
  gdefcore_catalog_destroy(catalog);
}

TEST_F(ContentLanguages, AReferenceIsLabelledInTheSitesDefault) {
  Open();
  GDEFCORE_Catalog * catalog = Catalog();
  Define(catalog);
  GDEFCORE_Field pick[2] = {Field("title", 1, 0, 80), Field("story", 0, 0, 0)};
  pick[1].type = GDEFSTOR_FIELD_REFERENCE;
  static const char * const stories[] = {"site.story"};
  static const size_t stories_len[] = {10};
  pick[1].targets = stories;
  pick[1].target_lens = stories_len;
  pick[1].target_count = 1;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_type_define(catalog, "site.pick", 9, GDEFCORE_TYPE_CONTENT, pick, 2));
  for (const char * action : {"create", "read", "update", "delete"}) {
    Allow(catalog, "site.pick", action, {"admin"});
  }
  Languages(catalog, "en fr");
  const std::string made = Create(catalog, "site.story");
  Save(catalog, made, "en", {{"title", "Soup"}});
  Save(catalog, made, "fr", {{"title", "Soupe"}});
  Languages(catalog, "fr en");
  Reply form = Get(StartNew(ada_, "site.pick").c_str(), ada_);
  EXPECT_TRUE(Has(form.body, "label=\"site.story: Soupe\"")) << form.body;
  gdefcore_catalog_destroy(catalog);
}

/* A field the person may not read is drawn empty, so saving the form empty
 * leaves it as it is. */
TEST_F(ContentLanguages, AFieldThePersonMayNotReadIsNotClearedByAnEmptyInput) {
  Open();
  GDEFCORE_Catalog * catalog = Catalog();
  Define(catalog);
  const std::string made = Create(catalog, "site.story");
  Save(catalog, made, "en", {{"title", "Soup"}, {"note", "secret"}});
  GDEFCORE_Permission see;
  memset(&see, 0, sizeof see);
  see.size = sizeof see;
  see.label = "See story notes";
  see.label_len = strlen(see.label);
  see.module_name = "site";
  see.module_name_len = 4;
  see.action = "read";
  see.action_len = 4;
  see.condition = GDEFCORE_ACCESS_ANY;
  see.type_name = "site.story";
  see.type_name_len = 10;
  see.field = "note";
  see.field_len = 4;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_access_declare(catalog, &see));
  const std::string path = "/admin/content/site.story/" + made;
  Reply edit = Get(path.c_str(), ada_);
  EXPECT_FALSE(Has(edit.body, "secret")) << edit.body;
  Reply saved = Post(path, ada_, TokenOf(edit.body, "save"), "&do=save&title=Broth&note=");
  EXPECT_EQ(303, saved.status) << saved.body;
  EXPECT_EQ("Broth", Own(catalog, made, "en", "title"));
  EXPECT_EQ("secret", Own(catalog, made, "en", "note"));
  gdefcore_catalog_destroy(catalog);
}

/* ---- content that is not published ------------------------------------------ */

TEST_F(ContentAdmin, ANewPostIsSavedWithoutItsRequiredFieldAndPublishedByItsButton) {
  Open();
  const std::string first = Make(ada_, "Anise");
  const std::string path = StartNew(ada_);
  Reply form = Get(path.c_str(), ada_);
  EXPECT_TRUE(Has(form.body, "value=\"save\" formnovalidate>Save</button>")) << form.body;
  EXPECT_TRUE(Has(form.body, "value=\"more\" formnovalidate>Add rows</button>"));
  EXPECT_TRUE(Has(form.body, "value=\"publish\">Publish</button>"))
      << "publishing checks the required fields in the browser too";
  /* Rows are added to an unfinished form without its required field. */
  Reply more = Post(path, ada_, TokenOf(form.body, "save"), "&do=more&title=&notes=a");
  EXPECT_EQ(200, more.status);
  EXPECT_FALSE(Has(more.body, "is required"));
  Reply saved = Post(path, ada_, TokenOf(more.body, "save"), "&do=save&title=&notes=a");
  EXPECT_EQ(303, saved.status) << saved.body;
  const std::string last = Make(ada_, "Cumin");
  Reply list = Get("/admin/content/site.recipe", ada_);
  EXPECT_TRUE(Has(list.body, "<th>Status</th>")) << list.body;
  EXPECT_EQ(2u, CountOf(list.body, "<td>Published</td>"));
  EXPECT_EQ(1u, CountOf(list.body, "<td>Unpublished</td>"));
  /* With the others, in its place. */
  EXPECT_LT(list.body.find(first), list.body.find(path)) << list.body;
  EXPECT_LT(list.body.find(path), list.body.find(last)) << list.body;
  /* Publishing asks for the title, and writes nothing without it. */
  Reply edit = Get(path.c_str(), ada_);
  Reply refused = Post(path, ada_, TokenOf(edit.body, "save"), "&do=publish&title=&notes=b");
  EXPECT_EQ(200, refused.status);
  EXPECT_TRUE(Has(refused.body, "is required")) << refused.body;
  EXPECT_TRUE(Has(refused.body, "name=\"notes\" value=\"b\"")) << "what was typed comes back";
  EXPECT_TRUE(Has(refused.body, "value=\"publish\""));
  EXPECT_EQ(1u, CountOf(Get("/admin/content/site.recipe", ada_).body, "<td>Unpublished</td>"));
  EXPECT_TRUE(Has(Get(path.c_str(), ada_).body, "name=\"notes\" value=\"a\""));
  Reply published = Post(path, ada_, TokenOf(refused.body, "save"),
      "&do=publish&title=Basil&notes=b");
  EXPECT_EQ(303, published.status) << published.body;
  Reply listed = Get("/admin/content/site.recipe", ada_);
  EXPECT_TRUE(Has(listed.body, ">Basil</td>"));
  EXPECT_EQ(3u, CountOf(listed.body, "<td>Published</td>"));
  EXPECT_EQ(0u, CountOf(listed.body, "<td>Unpublished</td>"));
  /* Published: one button saves, and a required field cannot be emptied. */
  Reply after = Get(path.c_str(), ada_);
  EXPECT_FALSE(Has(after.body, "formnovalidate")) << after.body;
  EXPECT_FALSE(Has(after.body, "value=\"publish\""));
  Reply emptied = Post(path, ada_, TokenOf(after.body, "save"), "&do=save&title=&notes=b");
  EXPECT_EQ(200, emptied.status);
  EXPECT_TRUE(Has(emptied.body, "is required"));
  EXPECT_TRUE(Has(Get("/admin/content/site.recipe", ada_).body, ">Basil</td>"));
}

TEST_F(ContentAdmin, ADraftIsRefusedForWhatIsWrongInItAndNotForWhatIsMissing) {
  Open();
  const std::string path = StartNew(ada_);
  Reply form = Get(path.c_str(), ada_);
  Reply bad = Post(path, ada_, TokenOf(form.body, "save"),
      "&do=save&title=&summary=" + Enc(std::string(500, 'x')));
  EXPECT_EQ(200, bad.status);
  EXPECT_EQ(1u, CountOf(bad.body, "check its length, range or form"))
      << "beside the field that does not fit, and not beside the empty title: " << bad.body;
  EXPECT_FALSE(Has(bad.body, "is required"));
  EXPECT_TRUE(Has(Get("/admin/content/site.recipe", ada_).body, "Nothing here yet."));
}

TEST_F(ContentAdmin, OnlyWhoMayPublishIsOfferedItAndMayDoIt) {
  Open();
  const std::string writer = Person("writer", {"create", "read", "update"});
  const std::string chief = Person("chief", {"create", "read", "update", "publish"});
  const std::string path = StartNew(writer);
  Reply form = Get(path.c_str(), writer);
  EXPECT_TRUE(Has(form.body, "value=\"save\" formnovalidate")) << form.body;
  EXPECT_FALSE(Has(form.body, "value=\"publish\""));
  EXPECT_EQ(404, Post(path, writer, TokenOf(form.body, "save"), "&do=publish&title=Mine").status);
  EXPECT_TRUE(Has(Get("/admin/content/site.recipe", ada_).body, "Nothing here yet."));
  EXPECT_EQ(303, Post(path, writer, TokenOf(form.body, "save"), "&do=save&title=Mine").status);
  Reply stored = Get(path.c_str(), writer);
  EXPECT_FALSE(Has(stored.body, "value=\"publish\""));
  EXPECT_EQ(404, Post(path, writer, TokenOf(stored.body, "save"), "&do=publish&title=Mine").status);
  EXPECT_EQ(1u, CountOf(Get("/admin/content/site.recipe", ada_).body, "<td>Unpublished</td>"));
  /* Who may publish is offered it on a new record and on a stored one. */
  EXPECT_TRUE(Has(Get(StartNew(chief).c_str(), chief).body, "value=\"publish\""));
  Reply theirs = Get(path.c_str(), chief);
  EXPECT_TRUE(Has(theirs.body, "value=\"publish\"")) << theirs.body;
  EXPECT_EQ(303, Post(path, chief, TokenOf(theirs.body, "save"), "&do=publish&title=Mine").status);
  EXPECT_EQ(1u, CountOf(Get("/admin/content/site.recipe", ada_).body, "<td>Published</td>"));
  /* A published record is saved by whoever may update it, as before. */
  Reply later = Get(path.c_str(), writer);
  EXPECT_EQ(303, Post(path, writer, TokenOf(later.body, "save"), "&do=save&title=Ours").status);
  EXPECT_TRUE(Has(Get("/admin/content/site.recipe", ada_).body, ">Ours</td>"));
  /* Configuration has no publish: its Save does it. */
  const std::string banner = StartNew(ada_, kConfig);
  Reply config = Get(banner.c_str(), ada_);
  EXPECT_FALSE(Has(config.body, "formnovalidate")) << config.body;
  EXPECT_EQ(404,
      Post(banner, ada_, TokenOf(config.body, "save"), "&do=publish&text=x&confirm=site.banner")
          .status);
}

TEST_F(ContentFields, AnEmptiedFieldIsClearedWhateverItsKind) {
  OpenTyped();
  const std::string path = StartNew(ada_, kInvoice);
  Reply form = Get(path.c_str(), ada_);
  ASSERT_EQ(303, Post(path, ada_, TokenOf(form.body, "save"),
                     "&do=save&title=Rent&qty=5&price=1.50&paid=true&due=2026-11-12")
                     .status);
  /* Unpublished: every field may be emptied, the required one too. */
  Reply edit = Get(path.c_str(), ada_);
  Reply cleared = Post(path, ada_, TokenOf(edit.body, "save"),
      "&do=save&title=&qty=&price=&paid=&due=2026-11-12");
  ASSERT_EQ(303, cleared.status) << cleared.body;
  Reply again = Get(path.c_str(), ada_);
  EXPECT_EQ("", ValueOf(again.body, "title")) << again.body;
  EXPECT_EQ("", ValueOf(again.body, "qty"));
  EXPECT_EQ("", ValueOf(again.body, "price"));
  EXPECT_FALSE(Has(again.body, "<option value=\"true\" selected>"));
  EXPECT_EQ("2026-11-12", ValueOf(again.body, "due"));
  /* Published: a field that is not required is emptied, a required one is not. */
  ASSERT_EQ(303, Post(path, ada_, TokenOf(again.body, "save"),
                     "&do=publish&title=Rent&qty=5&due=2026-11-12")
                     .status);
  Reply live = Get(path.c_str(), ada_);
  ASSERT_EQ(303, Post(path, ada_, TokenOf(live.body, "save"), "&do=save&title=Rent&qty=&due=")
                     .status);
  Reply last = Get(path.c_str(), ada_);
  EXPECT_EQ("", ValueOf(last.body, "qty"));
  EXPECT_EQ("", ValueOf(last.body, "due"));
  Reply no = Post(path, ada_, TokenOf(last.body, "save"), "&do=save&title=");
  EXPECT_EQ(200, no.status);
  EXPECT_TRUE(Has(no.body, "is required"));
}

TEST_F(ContentFields, AnUnpublishedRecordIsOfferedToWhoWorksOnItsTypeAlone) {
  OpenTyped();
  const std::string live = Make(ada_, "Live soup");
  const std::string lid = live.substr(live.rfind('/') + 1);
  const std::string draft = StartNew(ada_);
  const std::string did = draft.substr(draft.rfind('/') + 1);
  Reply blank = Get(draft.c_str(), ada_);
  ASSERT_EQ(303, Post(draft, ada_, TokenOf(blank.body, "save"), "&do=save&title=Draft+soup").status);
  /* Both write invoices and may read recipes; carol may also update recipes. */
  const std::string bob = Person("bob", {"create", "read", "update"}, kInvoice);
  const std::string carol = Person("carol", {"create", "read", "update"}, kInvoice);
  {
    GDEFCORE_Catalog * catalog = Catalog();
    for (const auto & [role, label] : std::vector<std::pair<std::string, std::string>>{
             {"role-bob", "read site.recipe"}, {"role-carol", "read site.recipe"},
             {"role-carol", "update site.recipe"}}) {
      ASSERT_EQ(GDEFCORE_OK,
          gdefcore_access_grant(catalog, role.c_str(), role.size(), label.c_str(), label.size(),
              "core.role", 9));
    }
    gdefcore_catalog_destroy(catalog);
  }
  const std::string offered = "value=\"" + did + "\" label=\"site.recipe: Draft soup\"";
  const std::string at = StartNew(carol, kInvoice);
  Reply hers = Get(at.c_str(), carol);
  EXPECT_TRUE(Has(hers.body, offered.c_str())) << hers.body;
  EXPECT_TRUE(Has(hers.body, lid.c_str()));
  EXPECT_EQ(303, Post(at, carol, TokenOf(hers.body, "save"),
                     "&do=save&title=Rent&customer=" + did).status);
  const std::string his_at = StartNew(bob, kInvoice);
  Reply his = Get(his_at.c_str(), bob);
  EXPECT_TRUE(Has(his.body, lid.c_str())) << "CONTROL: a published one is offered: " << his.body;
  EXPECT_FALSE(Has(his.body, did.c_str())) << his.body;
  EXPECT_FALSE(Has(his.body, "Draft soup"));
  Reply typed = Post(his_at, bob, TokenOf(his.body, "save"),
      "&do=save&title=Rent&customer=" + did);
  EXPECT_EQ(200, typed.status);
  EXPECT_TRUE(Has(typed.body, "must be the id of one of the entities offered")) << typed.body;
}

namespace {

/* Define a type whose records are people, which the administrator may create. */
void DefinePeople(GDEFCORE_Catalog * catalog) {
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
      gdefcore_type_define(catalog, "site.person", 11,
          GDEFCORE_TYPE_CONTENT | GDEFCORE_TYPE_SUBJECTS, fields, 2));
}

/* An installation with no key store, which can make no subject. */
class ContentNoKeys : public ContentAdmin {
 protected:
  bool HasKeys() const override { return false; }
};

}  // namespace

TEST_F(ContentAdmin, ARecordThatIsAPersonIsMadeByTheButtonWithItsSubject) {
  Open();
  GDEFCORE_Catalog * catalog = Catalog();
  DefinePeople(catalog);
  for (const char * action : {"create", "read", "update", "publish"}) {
    Allow(catalog, "site.person", action, {"admin"});
  }
  gdefcore_catalog_destroy(catalog);
  const std::string path = StartNew(ada_, "site.person");
  Reply form = Get(path.c_str(), ada_);
  ASSERT_EQ(200, form.status) << form.body;
  EXPECT_FALSE(Has(form.body, "name=\"email\""));
  Reply saved = Post(path, ada_, TokenOf(form.body, "save"), "&do=publish&title=Grace");
  EXPECT_EQ(303, saved.status) << saved.body;
  const std::string id = path.substr(path.rfind('/') + 1);
  char subject[GDEFCORE_PUBLIC_ID_LEN + 1] = "";
  catalog = Catalog();
  EXPECT_EQ(GDEFCORE_OK,
      gdefcore_entity_subject(catalog, id.data(), id.size(), subject));
  EXPECT_NE('\0', subject[0]);
  gdefcore_catalog_destroy(catalog);
}

TEST_F(ContentNoKeys, ARecordThatIsAPersonCannotBeMadeWithoutAKeyStore) {
  Open();
  GDEFCORE_Catalog * catalog = Catalog();
  DefinePeople(catalog);
  for (const char * action : {"create", "read"}) {
    Allow(catalog, "site.person", action, {"admin"});
  }
  gdefcore_catalog_destroy(catalog);
  Reply list = Get("/admin/content/site.person", ada_);
  Reply made = Post("/admin/content/site.person", ada_, TokenOf(list.body, "new"), "&do=new");
  EXPECT_EQ(303, made.status) << made.body;
  EXPECT_EQ("/admin/content/site.person", HeaderValue(made, "Location").substr(0, 26));
  EXPECT_TRUE(Has(Get("/admin/content/site.person", ada_).body,
      "entities of this type cannot be made here."));
}

TEST_F(ContentFields, ARequiredGroupAndAPersonalTypeMayBeSavedUnfinished) {
  OpenTyped();
  for (const auto & [type, rest] : std::vector<std::pair<const char *, const char *>>{
           {kOrder, "&do=save&number=N1"}, {kPrivate, "&do=save&title=Day+one"}}) {
    const std::string path = StartNew(ada_, type);
    Reply form = Get(path.c_str(), ada_);
    Reply saved = Post(path, ada_, TokenOf(form.body, "save"), rest);
    EXPECT_EQ(303, saved.status) << type << ": " << saved.body;
    const std::string listed = Get((std::string("/admin/content/") + type).c_str(), ada_).body;
    EXPECT_EQ(1u, CountOf(listed, "<td>Unpublished</td>")) << type << ": " << listed;
  }
}

/* A reference the record already holds was chosen by who could choose it, and
 * whoever edits the record afterwards need not be able to. */
TEST_F(ContentFields, AStoredReferenceIsKeptByWhoCouldNotChooseIt) {
  OpenTyped();
  GDEFCORE_Catalog * catalog = Catalog();
  GDEFCORE_Field kid[1] = {ToRecipe(Typed("dish", GDEFSTOR_FIELD_REFERENCE))};
  GDEFCORE_Field menu[2] = {Field("title", 1, 0, 0), Group("courses", kid, 1, 0, 1)};
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_type_define(catalog, "site.menu", 9, GDEFCORE_TYPE_CONTENT, menu, 2));
  /* A role holds a bounded number of grants, and the administrator's is full
   * with the typed records'. */
  char principal[GDEFCORE_PUBLIC_ID_LEN + 1];
  ASSERT_EQ(GDEFCORE_OK, gdefcore_access_admin_principal(catalog, principal));
  ASSERT_EQ(GDEFCORE_OK, gdefcore_access_role_create(catalog, "menus", 5, NULL));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_access_principal_add_role(catalog, principal, strlen(principal), "menus", 5));
  for (const char * action : {"create", "read", "update"}) {
    Allow(catalog, "site.menu", action, {"menus"});
  }
  gdefcore_catalog_destroy(catalog);
  std::string ids[2];
  for (std::string & id : ids) {
    const std::string path = StartNew(ada_);
    id = path.substr(path.rfind('/') + 1);
    Reply blank = Get(path.c_str(), ada_);
    ASSERT_EQ(303, Post(path, ada_, TokenOf(blank.body, "save"), "&do=save&title=Soup").status);
  }
  const std::string invoice = StartNew(ada_, kInvoice);
  Reply form = Get(invoice.c_str(), ada_);
  ASSERT_EQ(303, Post(invoice, ada_, TokenOf(form.body, "save"),
                     "&do=save&title=Rent&customer=" + ids[0])
                     .status);
  const std::string card = StartNew(ada_, "site.menu");
  form = Get(card.c_str(), ada_);
  Reply made = Post(card, ada_, TokenOf(form.body, "save"),
      "&do=save&title=Lunch&courses-0--i=0&courses-0-dish=" + ids[0]);
  ASSERT_EQ(303, made.status) << made.body;
  /* bob works on both types and has nothing of recipes. */
  const std::string bob = Person("bob", {"create", "read", "update"}, kInvoice);
  {
    GDEFCORE_Catalog * again = Catalog();
    for (const char * label : {"read site.menu", "update site.menu"}) {
      ASSERT_EQ(GDEFCORE_OK,
          gdefcore_access_grant(again, "role-bob", 8, label, strlen(label), "core.role", 9));
    }
    gdefcore_catalog_destroy(again);
  }
  Reply edit = Get(invoice.c_str(), bob);
  Reply kept = Post(invoice, bob, TokenOf(edit.body, "save"),
      "&do=save&title=Rates&customer=" + ids[0]);
  EXPECT_EQ(303, kept.status) << kept.body;
  edit = Get(invoice.c_str(), bob);
  Reply changed = Post(invoice, bob, TokenOf(edit.body, "save"),
      "&do=save&title=Rates&customer=" + ids[1]);
  EXPECT_EQ(200, changed.status);
  EXPECT_TRUE(Has(changed.body, "must be the id of one of the entities offered"));
  edit = Get(card.c_str(), bob);
  const std::string item = ValueOf(edit.body, "courses-0--i");
  Reply same = Post(card, bob, TokenOf(edit.body, "save"),
      "&do=save&title=Dinner&courses-0--i=" + item + "&courses-0-dish=" + ids[0]);
  EXPECT_EQ(303, same.status) << same.body;
  edit = Get(card.c_str(), bob);
  Reply other = Post(card, bob, TokenOf(edit.body, "save"),
      "&do=save&title=Dinner&courses-0--i=" + item + "&courses-0-dish=" + ids[1]);
  EXPECT_EQ(200, other.status);
  EXPECT_TRUE(Has(other.body, "must be the id of one of the entities offered"));
}

TEST_F(ContentAdmin, AnEmptiedOptionalTextIsStoredAsNoValue) {
  Open();
  const std::string path = StartNew(ada_);
  const std::string id = path.substr(path.rfind('/') + 1);
  Reply form = Get(path.c_str(), ada_);
  ASSERT_EQ(303, Post(path, ada_, TokenOf(form.body, "save"),
                     "&do=save&title=Soup&summary=Warm")
                     .status);
  auto held = [this, &id]() {
    GDEFCORE_Catalog * catalog = Catalog();
    GDEFCORE_Field_Values read;
    memset(&read, 0, sizeof read);
    read.size = sizeof read;
    read.field = "summary";
    read.field_len = 7;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_entity_values_many(
            catalog, NULL, GDEFCORE_VIEW_CURRENT, id.data(), id.size(), "en", 2, &read, 1));
    size_t count = read.count;
    gdefcore_values_free(catalog, read.texts, read.lens, read.count);
    gdefcore_catalog_destroy(catalog);
    return count;
  };
  EXPECT_EQ(1u, held());
  form = Get(path.c_str(), ada_);
  ASSERT_EQ(303, Post(path, ada_, TokenOf(form.body, "save"), "&do=save&title=Soup&summary=")
                     .status);
  EXPECT_EQ(0u, held());
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

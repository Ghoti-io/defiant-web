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
 * A web request's language, end to end: the prefix, the browser, the query
 * and the cookie; the links a page writes; the paths that have no prefixed
 * form; and the origins a form may come from.
 */

#include "edge_fixture.h"

#include <ghoti.io/defiant-core/language.h>
#include <ghoti.io/defiant-core/negotiate.h>
#include <ghoti.io/defiant-core/viewdef.h>

#include <map>

namespace {

/* A page layout that links to the post in the request's language and in
 * French. */
const char kLayout[] =
    "<% use region; use url; use url_in; %>"
    "<a class=\"here\" href=\"<%= url(\"/hello-title\") %>\">here</a>"
    "<a class=\"fr\" href=\"<%= url_in(\"/hello-title\", \"fr\") %>\">fr</a>"
    "<div class=\"main\"><%= region(\"main\") %></div>"
    "<div class=\"side\"><%= region(\"side\") %></div>";

/* Consults a header only for a French path, which only a switcher's trial of
 * an English page asks about. */
GDEFCORE_Result DetectFrenchPath(GDEFCORE_Language_Call * call, void * user) {
  size_t n = 0;
  const char * path = gdefcore_language_call_path(call, &n);
  (void)user;
  if (std::string(path, n).rfind("/fr/", 0) == 0) {
    gdefcore_language_report_vary(call, "X-Trial", 7);
  }
  return GDEFCORE_OK;
}

class Language : public Edge {
 protected:
  char id_[GDEFCORE_PUBLIC_ID_LEN + 1];
  GDEFCORE_Catalog * catalog_ = NULL;

  /* The tenant the test is about, into id_. */
  virtual void Tenant() { Site(id_); }

  void SetUp() override {
    Edge::SetUp();
    Tenant();
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_inst_catalog_open(inst_, id_, strlen(id_), &catalog_));
    Restyle("layout", kLayout);
  }

  void TearDown() override {
    gdefcore_catalog_destroy(catalog_);
    Edge::TearDown();
  }

  /* Replace the body of the stored template @p name. */
  void Restyle(const std::string & name, const char * body) {
    char ** ids = NULL;
    size_t n = 0;
    std::string found;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_entity_ids(catalog_, "core.template", 13, &ids, &n));
    for (size_t i = 0; i < n && found.empty(); i++) {
      char ** t = NULL;
      size_t * l = NULL;
      size_t c = 0;
      if (gdefcore_entity_values(catalog_, NULL, GDEFCORE_VIEW_PUBLISHED,
              ids[i], strlen(ids[i]), "en", 2, "name", 4, &t, &l, &c) ==
          GDEFCORE_OK) {
        if (c > 0 && std::string(t[0], l[0]) == name) {
          found = ids[i];
        }
        gdefcore_values_free(catalog_, t, l, c);
      }
    }
    gdefcore_ids_free(catalog_, ids, n);
    ASSERT_FALSE(found.empty()) << name;
    GDEFCORE_Changeset * cs = NULL;
    GDEFCORE_Value values[3];
    const char * slots[3];
    size_t lens[3];
    OneValue(&values[0], "name", name.c_str(), &slots[0], &lens[0]);
    OneValue(&values[1], "body", body, &slots[1], &lens[1]);
    OneValue(&values[2], "kind", "core.page", &slots[2], &lens[2]);
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_entity_save(
            cs, found.data(), found.size(), "en", 2, values, 3));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_changeset_apply(cs, "core.template", 13));
    gdefcore_changeset_destroy(cs);
  }

  void Methods(const char * list) {
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_settings_declare(catalog_));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_settings_stage(cs, GDEFCORE_SETTING_LANGUAGE_METHODS,
            strlen(GDEFCORE_SETTING_LANGUAGE_METHODS), list, strlen(list),
            NULL));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_changeset_apply(cs, "core.setting", 12));
    gdefcore_changeset_destroy(cs);
  }

  static std::string Link(const char * which, const std::string & to) {
    return std::string("class=\"") + which + "\" href=\"" + to + "\"";
  }

  /* The page at @p path is shown in @p lang, and links to the post as
   * @p here and, for French, as @p french. */
  void Shows(const Reply & page, const char * lang, const std::string & here,
      const std::string & french) {
    EXPECT_EQ(200, page.status) << page.raw;
    EXPECT_EQ(lang, HeaderValue(page, "Content-Language")) << page.raw;
    EXPECT_NE(std::string::npos, page.body.find(Link("here", here)))
        << page.body;
    EXPECT_NE(std::string::npos, page.body.find(Link("fr", french)))
        << page.body;
  }

  /* Put the language switcher in the side region of a post's page. */
  void PlaceSwitcher() {
    char ** ids = NULL;
    size_t n = 0;
    std::string found;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_entity_ids(catalog_, "core.display", 12, &ids, &n));
    for (size_t i = 0; i < n && found.empty(); i++) {
      char ** t = NULL;
      size_t * l = NULL;
      size_t c = 0;
      if (gdefcore_entity_values(catalog_, NULL, GDEFCORE_VIEW_PUBLISHED,
              ids[i], strlen(ids[i]), "en", 2, "name", 4, &t, &l, &c) ==
          GDEFCORE_OK) {
        if (c > 0 && std::string(t[0], l[0]) == "post") {
          found = ids[i];
        }
        gdefcore_values_free(catalog_, t, l, c);
      }
    }
    gdefcore_ids_free(catalog_, ids, n);
    ASSERT_FALSE(found.empty());
    const char * name = "post";
    const char * layout = "layout";
    const char * panes[2] = {"side core.language_switcher", "main content"};
    size_t name_n = 4;
    size_t layout_n = 6;
    size_t pane_n[2] = {strlen(panes[0]), strlen(panes[1])};
    GDEFCORE_Value values[3];
    memset(values, 0, sizeof values);
    const char * fields[3] = {"name", "layout", "panes"};
    for (int i = 0; i < 3; i++) {
      values[i].size = sizeof values[i];
      values[i].field = fields[i];
      values[i].field_len = strlen(fields[i]);
      values[i].count = 1;
    }
    values[0].texts = &name;
    values[0].text_lens = &name_n;
    values[1].texts = &layout;
    values[1].text_lens = &layout_n;
    values[2].texts = panes;
    values[2].text_lens = pane_n;
    values[2].count = 2;
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog_, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_entity_save(
            cs, found.data(), found.size(), "en", 2, values, 3));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_changeset_apply(cs, "core.display", 12));
    gdefcore_changeset_destroy(cs);
  }

  /* The switcher a page drew, or "". */
  static std::string Switcher(const Reply & page) {
    const size_t at = page.body.find("<ul class=\"languages\">");
    if (at == std::string::npos) {
      return "";
    }
    return page.body.substr(at, page.body.find("</ul>", at) - at);
  }

  Reply Switch(const std::string & cookie, const std::string & body) {
    return PostRaw("/language", cookie, body);
  }

  /* ada, who may now edit the settings. */
  std::string Editor() {
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_access_grant(catalog_, "admin", 5,
            GDEFCORE_SETTINGS_EDIT_LABEL, strlen(GDEFCORE_SETTINGS_EDIT_LABEL),
            "core.role", 9));
    return CookieLine(Login("ada", "secret"));
  }

  /* Post @p fields to the language settings form, as it was just drawn. */
  Reply SaveLanguage(const std::string & cookie, const std::string & fields) {
    const Reply form = Get("/admin/settings/core/language", cookie);
    EXPECT_EQ(200, form.status) << form.raw;
    return PostForm("/admin/settings/core/language", cookie,
        "token=" + InputValue(form.body, "token", 0) + "&version=" +
            InputValue(form.body, "version", 0) + fields);
  }

  std::string Setting(const char * name) {
    char * v = NULL;
    size_t n = 0;
    if (gdefcore_settings_get(catalog_, name, strlen(name), &v, &n, NULL) !=
        GDEFCORE_OK) {
      return "<invalid>";
    }
    std::string out(v, n);
    gdefcore_text_free(catalog_, v);
    return out;
  }

  static bool NotFound(const Reply & reply) {
    return reply.status == 404 && reply.body == "Not found\n";
  }
};

TEST_F(Language, APrefixWinsOverTheBrowserAndTheLinksKeepIt) {
  Languages(catalog_, "en fr pt-BR");
  Reply page = Get("/fr/hello-title", "Accept-Language: en\r\n");
  Shows(page, "fr", "/fr/hello-title", "/fr/hello-title");
  /* The alias resolves under the prefix, and a value no one translated is the
   * default language's. */
  EXPECT_NE(std::string::npos, page.body.find("Hello Title")) << page.body;
  EXPECT_TRUE(HeaderAll(page, "Vary").empty()) << page.headers;
  page = Get("/en/hello-title", "Accept-Language: fr\r\n");
  Shows(page, "en", "/en/hello-title", "/fr/hello-title");
  for (const char * front : {"/fr", "/fr/"}) {
    page = Get(front, "Accept-Language: en\r\n");
    EXPECT_EQ(200, page.status) << front;
    EXPECT_EQ("fr", HeaderValue(page, "Content-Language")) << front;
    EXPECT_NE(std::string::npos,
        page.body.find(Link("here", "/fr/hello-title")))
        << page.body;
  }
}

TEST_F(Language, WithNoPrefixTheBrowserIsAskedAndTheAnswerVaries) {
  Languages(catalog_, "en fr pt-BR");
  Reply page = Get("/hello-title",
      "Accept-Language: de, fr-CA;q=0.9, en;q=0.5\r\n");
  Shows(page, "fr", "/hello-title", "/fr/hello-title");
  ASSERT_EQ(1u, HeaderAll(page, "Vary").size()) << page.headers;
  EXPECT_EQ("Accept-Language", HeaderValue(page, "Vary"));
  /* Every line of the header is read. */
  page = Get("/hello-title",
      "Accept-Language: de\r\nAccept-Language: pt-br\r\n");
  Shows(page, "pt-BR", "/hello-title", "/fr/hello-title");
  /* Nothing named: the default, which still varies. */
  page = Get("/hello-title", "");
  Shows(page, "en", "/hello-title", "/fr/hello-title");
  EXPECT_EQ("Accept-Language", HeaderValue(page, "Vary"));
}

TEST_F(Language, ASiteWithOneLanguageSendsNoVary) {
  Reply page = Get("/hello-title", "Accept-Language: fr\r\n");
  EXPECT_EQ(200, page.status);
  EXPECT_EQ("en", HeaderValue(page, "Content-Language"));
  EXPECT_TRUE(HeaderAll(page, "Vary").empty()) << page.headers;
}

TEST_F(Language, TheQueryAndTheCookieWhenEnabled) {
  Languages(catalog_, "en fr pt-BR");
  Methods("core.url_prefix core.query core.cookie core.browser");
  Reply page = Get("/hello-title?language=FR-ca", "");
  Shows(page, "fr", "/hello-title?language=fr", "/fr/hello-title");
  EXPECT_EQ(std::string::npos, page.body.find("FR-ca")) << "no echo";
  /* Junk names nothing: the next method is asked. */
  page = Get("/hello-title?language=%3Cx%3E", "Cookie: __Host-lang=pt-BR\r\n");
  Shows(page, "pt-BR", "/hello-title", "/fr/hello-title");
  EXPECT_EQ(std::string::npos, page.body.find("<x>"));
  page = Get("/hello-title", "Cookie: __Host-lang=fr\r\nAccept-Language: en\r\n");
  Shows(page, "fr", "/hello-title", "/fr/hello-title");
  EXPECT_EQ("Cookie", HeaderValue(page, "Vary"));
  page = Get("/hello-title", "Accept-Language: fr\r\n");
  EXPECT_EQ("Cookie, Accept-Language", HeaderValue(page, "Vary"));
}

TEST_F(Language, TheBrowserAboveThePrefixWinsAndTheLinksKeepAPrefix) {
  Languages(catalog_, "en fr");
  Methods("core.browser core.url_prefix");
  Reply page = Get("/fr/hello-title", "Accept-Language: en\r\n");
  Shows(page, "en", "/en/hello-title", "/fr/hello-title");
  EXPECT_EQ("Accept-Language", HeaderValue(page, "Vary"));
}

TEST_F(Language, APathThatIsNoPageIsNotFoundAndNeverAnEmptyPage) {
  Languages(catalog_, "en fr");
  for (const char * path : {"/no-such-path", "/de/hello-title", "/fr/no-such",
           "/fr/admin", "/fr/admin/users", "/fr/login", "/fr/assets/x/y",
           "/fr/files/1", "/fr/defiant.css", "/fr//evil.example",
           "/fr/\\evil.example", "//evil.example"}) {
    Reply reply = Get(path, "");
    EXPECT_TRUE(NotFound(reply)) << path << "\n" << reply.raw;
    EXPECT_TRUE(HeaderAll(reply, "Location").empty()) << path;
  }
  /* The pages of the program itself are where they were. */
  EXPECT_EQ(200, Get("/login", "").status);
  EXPECT_EQ(200, Get("/defiant.css", "").status);
}

TEST_F(Language, AnOriginWithAPortIsTheSitesByNameAndByAddress) {
  char by_four[GDEFCORE_PUBLIC_ID_LEN + 1];
  char by_six[GDEFCORE_PUBLIC_ID_LEN + 1];
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_inst_tenant_create(inst_, "192.0.2.7", 9, "", 0, by_four));
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_inst_tenant_create(inst_, "2001:db8::7", 11, "", 0, by_six));
  /* A POST to no route: 404 once its origin is taken, 403 before. */
  auto post = [this](const char * host, const std::string & origin) {
    return Ask(Req("POST", "/nothing", host,
                   ("Origin: " + origin + "\r\n").c_str(), ""),
               20000)
        .status;
  };
  const std::pair<const char *, const char *> own[] = {
      {"site.example:8080", "http://site.example:8080"},
      {"site.example", "https://site.example:443"},
      {"192.0.2.7:8080", "http://192.0.2.7:8080"},
      {"192.0.2.7", "http://192.0.2.7"},
      {"[2001:db8::7]:8080", "http://[2001:db8::7]:8080"},
      {"[2001:db8::7]", "https://[2001:db8::7]"}};
  for (const auto & one : own) {
    EXPECT_EQ(404, post(one.first, one.second)) << one.second;
  }
  const std::pair<const char *, const char *> other[] = {
      {"site.example", "http://evil.example"},
      {"site.example", "http://site.example.evil.example"},
      {"site.example", "http://[site.example]"},
      {"192.0.2.7:8080", "http://192.0.2.70:8080"},
      {"[2001:db8::7]", "http://2001:db8::7"},
      {"[2001:db8::7]", "http://[2001:db8::8]"},
      {"[2001:db8::7]", "http://[2001:db8::7]x"},
      {"[2001:db8::7]", "http://[2001:db8::7].evil.example"},
      {"[2001:db8::7]", "http://[2001:db8::7"}};
  for (const auto & one : other) {
    EXPECT_EQ(403, post(one.first, one.second)) << one.second;
  }
}

TEST_F(Language, ASignedInPersonSavesAPreferenceOfTheirOwn) {
  Languages(catalog_, "en fr pt-BR");
  Methods("core.url_prefix core.account core.browser");
  EXPECT_TRUE(NotFound(Get("/account/language", "")));
  const Reply refused =
      PostRaw("/account/language", "", "token=x&language=fr");
  EXPECT_TRUE(NotFound(refused)) << refused.raw;
  const std::string cookie = CookieLine(Login("ada", "secret"));
  Reply form = Get("/account/language", cookie);
  ASSERT_EQ(200, form.status) << form.raw;
  EXPECT_NE(std::string::npos,
      form.body.find("<option value=\"\">No preference</option>"))
      << form.body;
  EXPECT_NE(std::string::npos, form.body.find("<option value=\"pt-BR\">"))
      << form.body;
  const std::string token = InputValue(form.body, "token", 0);
  ASSERT_FALSE(token.empty());
  /* A token that is not this page's writes nothing. */
  for (const std::string & bad : {std::string("x"), Corrupt(token)}) {
    EXPECT_EQ(403,
        PostRaw("/account/language", cookie, Form(bad, "&language=fr")).status);
  }
  EXPECT_EQ(403, PostRaw("/account/language", cookie,
                     Form(token, "&language=fr"), "http://evil.example")
                     .status);
  EXPECT_EQ(400,
      PostRaw("/account/language", cookie, Form(token, "&language=de"))
          .status);
  Shows(Get("/hello-title", cookie), "en", "/hello-title", "/fr/hello-title");
  Reply saved =
      PostRaw("/account/language", cookie, Form(token, "&language=fr"));
  ASSERT_EQ(303, saved.status) << saved.raw;
  EXPECT_EQ("/fr/", HeaderValue(saved, "Location"));
  EXPECT_TRUE(HeaderAll(saved, "Set-Cookie").empty()) << saved.headers;
  Reply page = Get("/hello-title", cookie);
  Shows(page, "fr", "/hello-title", "/fr/hello-title");
  EXPECT_EQ("Cookie", HeaderValue(page, "Vary"));
  /* It is theirs and nobody else's. */
  Shows(Get("/hello-title", ""), "en", "/hello-title", "/fr/hello-title");
  form = Get("/account/language", cookie);
  EXPECT_NE(std::string::npos,
      form.body.find("<option value=\"fr\" selected>"))
      << form.body;
  /* Somebody with no admin page is not sent to one. */
  GDEFCORE_Keyring * keyring =
      gdefcore_inst_tenant_keyring(inst_, id_, strlen(id_));
  char principal[GDEFCORE_PUBLIC_ID_LEN + 1];
  char account[GDEFCORE_PUBLIC_ID_LEN + 1];
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_account_create(catalog_, keyring, root_, sizeof root_, "bea", 3,
          "secret", 6, principal, account));
  const Reply plain =
      Get("/account/language", CookieLine(Login("bea", "secret")));
  EXPECT_NE(std::string::npos, plain.body.find("<a href=\"/\">Home</a>"))
      << plain.body;
  /* Every admin page leads there, beside Sign out. */
  EXPECT_NE(std::string::npos,
      Get("/admin", cookie).body.find("href=\"/account/language\""));
  /* With the cookie enabled, a save sets it and no preference clears it. */
  Methods("core.url_prefix core.cookie core.account core.browser");
  saved = PostRaw("/account/language", cookie, Form(token, "&language=pt-BR"));
  ASSERT_EQ(303, saved.status) << saved.raw;
  EXPECT_EQ("/pt-br/", HeaderValue(saved, "Location"));
  EXPECT_TRUE(HasHeader(saved, "Set-Cookie", "lang=pt-BR;")) << saved.headers;
  EXPECT_TRUE(HasHeader(saved, "Set-Cookie", "SameSite=Lax; Path=/"));
  saved = PostRaw("/account/language", cookie, Form(token, "&language="));
  ASSERT_EQ(303, saved.status) << saved.raw;
  EXPECT_EQ("/", HeaderValue(saved, "Location"));
  EXPECT_TRUE(HasHeader(saved, "Set-Cookie", "Max-Age=0")) << saved.headers;
  Shows(Get("/hello-title", cookie), "en", "/hello-title", "/fr/hello-title");
}

TEST_F(Language, TheSwitcherOffersOnlyWhatWouldTakeEffect) {
  Languages(catalog_, "en fr");
  PlaceSwitcher();
  const std::string french = "Accept-Language: fr\r\n";
  /* The browser above the prefix: following /en/... would still show French. */
  Methods("core.browser core.url_prefix");
  Reply page = Get("/hello-title", french);
  Shows(page, "fr", "/hello-title", "/fr/hello-title");
  EXPECT_EQ("", Switcher(page)) << page.body;
  /* The prefix above the browser: it takes. */
  Methods("core.url_prefix core.browser");
  page = Get("/hello-title", french);
  const std::string offered = Switcher(page);
  EXPECT_NE(std::string::npos, offered.find("href=\"/en/hello-title\""))
      << page.body;
  EXPECT_EQ(std::string::npos, offered.find(">fr<")) << offered;
  EXPECT_EQ(std::string::npos, offered.find("<form")) << offered;
  EXPECT_NE(std::string::npos,
      HeaderValue(page, "Vary").find("Accept-Language"));
  Shows(Get("/en/hello-title", french), "en", "/en/hello-title",
      "/fr/hello-title");
}

TEST_F(Language, TheSwitcherPostsAChoiceTheCookieOrTheAccountCanKeep) {
  Languages(catalog_, "en fr");
  PlaceSwitcher();
  for (const char * list : {"core.cookie core.url_prefix",
           "core.url_prefix core.cookie"}) {
    Methods(list);
    const Reply page = Get("/hello-title", "");
    const std::string offered = Switcher(page);
    EXPECT_NE(std::string::npos,
        offered.find("<form method=\"post\" action=\"/language\">"))
        << list << page.body;
    EXPECT_NE(std::string::npos,
        offered.find("name=\"to\" value=\"/hello-title\""))
        << offered;
    EXPECT_EQ(std::string::npos, offered.find("name=\"token\"")) << offered;
    const Reply moved = Switch("", "language=fr&to=%2Fhello-title");
    ASSERT_EQ(303, moved.status) << moved.raw;
    EXPECT_EQ("/fr/hello-title", HeaderValue(moved, "Location")) << list;
    EXPECT_TRUE(HasHeader(moved, "Set-Cookie", "lang=fr;")) << moved.headers;
    EXPECT_TRUE(HasHeader(moved, "Set-Cookie", "HttpOnly; SameSite=Lax"));
    EXPECT_TRUE(HasHeader(moved, "Set-Cookie", "Max-Age=31536000"));
  }
  /* A target that is not a path of this site, or a language it has not. */
  for (const char * bad : {"language=fr&to=%2F%2Fe.x", "language=fr&to=%2F%5Ce.x",
           "language=fr&to=%2F%09%2Fe.x", "language=fr&to=%2Fa%0d%0aX%3A",
           "language=fr&to=https%3A%2F%2Fe.x", "language=de&to=%2F",
           "language=&to=%2F", "language=fr", "to=%2F"}) {
    const Reply refused = Switch("", bad);
    EXPECT_EQ(400, refused.status) << bad << refused.raw;
    EXPECT_TRUE(HeaderAll(refused, "Set-Cookie").empty()) << bad;
  }
  EXPECT_EQ(403,
      PostRaw("/language", "", "language=fr&to=%2F", "http://evil.example")
          .status);
  /* Without the cookie a link does it, and with no URL method nothing does. */
  Methods("core.url_prefix");
  const Reply page = Get("/hello-title", "");
  EXPECT_NE(std::string::npos,
      Switcher(page).find("href=\"/fr/hello-title\""))
      << page.body;
  Reply moved = Switch("", "language=fr&to=%2Fhello-title");
  ASSERT_EQ(303, moved.status) << moved.raw;
  EXPECT_EQ("/fr/hello-title", HeaderValue(moved, "Location"));
  EXPECT_TRUE(HeaderAll(moved, "Set-Cookie").empty());
  Methods("core.browser");
  EXPECT_EQ("", Switcher(Get("/hello-title", "")));
  EXPECT_TRUE(NotFound(Switch("", "language=fr&to=%2Fhello-title")));
}

TEST_F(Language, ASignedInSwitchCarriesATokenAndSavesThePreference) {
  Languages(catalog_, "en fr");
  PlaceSwitcher();
  Methods("core.url_prefix core.account");
  const std::string cookie = CookieLine(Login("ada", "secret"));
  Reply page = Get("/hello-title", cookie);
  const std::string offered = Switcher(page);
  const std::string token = InputValue(offered, "token", 0);
  ASSERT_FALSE(token.empty()) << page.body;
  EXPECT_NE(std::string::npos, offered.find("href=\"/account/language\""))
      << offered;
  EXPECT_EQ(403, Switch(cookie, "language=fr&to=%2Fhello-title").status);
  EXPECT_EQ(403, Switch(cookie, Form(Corrupt(token),
                                    "&language=fr&to=%2Fhello-title"))
                     .status);
  Shows(Get("/hello-title", cookie), "en", "/hello-title", "/fr/hello-title");
  const Reply moved =
      Switch(cookie, Form(token, "&language=fr&to=%2Fhello-title"));
  ASSERT_EQ(303, moved.status) << moved.raw;
  EXPECT_EQ("/fr/hello-title", HeaderValue(moved, "Location"));
  Shows(Get("/hello-title", cookie), "fr", "/hello-title", "/fr/hello-title");
}

TEST_F(Language, TheChoiceIsACookieOfThisSiteUnderEitherTransport) {
  Languages(catalog_, "en fr");
  Methods("core.url_prefix core.cookie core.browser");
  for (const bool plain : {false, true}) {
    const std::string name = plain ? "lang" : "__Host-lang";
    if (plain) {
      GDEFWEB_Server_Options options;
      gdefweb_server_options_default(&options);
      options.transport = GDEFWEB_COOKIE_TRANSPORT_PLAIN_LOOPBACK;
      gdefweb_server_destroy(server_);
      server_ = NULL;
      ListenWith(NULL, &options);
    }
    const Reply moved = Switch("", "language=fr&to=%2Fhello-title");
    ASSERT_EQ(303, moved.status) << moved.raw;
    EXPECT_EQ(name + "=fr;" + (plain ? "" : " Secure;") +
                  " HttpOnly; SameSite=Lax; Path=/; Max-Age=31536000",
        SetCookieLine(moved, name.c_str()));
    const Reply page =
        Get("/hello-title", "Cookie: " + name + "=fr\r\n");
    Shows(page, "fr", "/hello-title", "/fr/hello-title");
  }
}

TEST_F(Language, ASwitcherForAVisitorWhoAlreadyChoseOffersTheOthers) {
  Languages(catalog_, "en fr");
  PlaceSwitcher();
  Methods("core.cookie core.url_prefix");
  const Reply page = Get("/hello-title", "Cookie: __Host-lang=fr\r\n");
  Shows(page, "fr", "/hello-title", "/fr/hello-title");
  const std::string offered = Switcher(page);
  EXPECT_NE(std::string::npos, offered.find("value=\"en\"")) << offered;
  EXPECT_EQ(std::string::npos, offered.find("value=\"fr\"")) << offered;
}

TEST_F(Language, VaryNamesWhatOnlyTheSwitcherConsulted) {
  Languages(catalog_, "en fr");
  PlaceSwitcher();
  UseHost();
  GDEFCORE_Language_Method m;
  memset(&m, 0, sizeof m);
  m.size = sizeof m;
  m.name = "host.trial";
  m.name_len = 10;
  m.label = "Trial";
  m.detect = DetectFrenchPath;
  ASSERT_EQ(GDEFCORE_OK, gdefcore_host_add_language_method(host_, &m));
  Methods("host.trial core.url_prefix");
  const Reply page = Get("/en/hello-title", "");
  ASSERT_EQ(200, page.status) << page.raw;
  EXPECT_EQ("X-Trial", HeaderValue(page, "Vary")) << page.raw;
}

TEST_F(Language, TheMethodTableKeepsTheOrderShownAndEveryRow) {
  Languages(catalog_, "en fr");
  const std::string cookie = Editor();
  /* Two share a number and two have none. */
  Reply page = SaveLanguage(cookie,
      "&m.rows=core.query+core.url_prefix+core.browser+core.cookie"
      "&m.on.core.query=on&m.on.core.url_prefix=on&m.on.core.browser=on"
      "&m.on.core.cookie=on&m.order.core.url_prefix=1"
      "&m.order.core.browser=1&m.order.core.cookie=");
  ASSERT_NE(std::string::npos, page.body.find("Saved.")) << page.body;
  EXPECT_EQ("core.url_prefix core.browser core.query core.cookie",
      Setting(GDEFCORE_SETTING_LANGUAGE_METHODS));
  /* A ticked row after many others is not lost. */
  std::string rows = "&m.rows=";
  for (int i = 0; i < 80; i++) {
    rows += "x.m" + std::to_string(i) + "+";
  }
  page = SaveLanguage(cookie, rows + "core.query&m.on.core.query=on");
  ASSERT_NE(std::string::npos, page.body.find("Saved.")) << page.body;
  EXPECT_EQ("core.query", Setting(GDEFCORE_SETTING_LANGUAGE_METHODS));
}

/* A tenant with a name of its own, beside another. */
class NamedLanguageHosts : public Language {
 protected:
  void Tenant() override {
    Listen(NULL);
    char other[GDEFCORE_PUBLIC_ID_LEN + 1];
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_inst_tenant_create(inst_, "alpha.example", 13, "", 0, id_));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_inst_tenant_create(inst_, "beta.example", 12, "", 0, other));
    InstallKit(id_);
    Publish(id_, "hello-title", "Hello Title");
  }

  Reply At(const std::string & cookie, const char * method, const char * path,
      const std::string & body) {
    std::string extra = cookie;
    if (!body.empty()) {
      extra += "Origin: http://alpha.example\r\n"
               "Content-Type: application/x-www-form-urlencoded\r\n";
    }
    return Ask(Req(method, path, "alpha.example", extra.c_str(),
                   body.empty() ? NULL : body.c_str()),
        20000);
  }
};

TEST_F(NamedLanguageHosts, ATenantCannotNameAnotherTenantsHost) {
  Languages(catalog_, "en fr");
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_access_grant(catalog_, "admin", 5, GDEFCORE_SETTINGS_EDIT_LABEL,
          strlen(GDEFCORE_SETTINGS_EDIT_LABEL), "core.role", 9));
  const std::string cookie = CookieLine(
      At("", "POST", "/login", "username=ada&password=secret"));
  auto save = [&](const char * hosts) {
    const Reply form = At(cookie, "GET", "/admin/settings/core/language", "");
    EXPECT_EQ(200, form.status) << form.raw;
    const Reply sent = At(cookie, "POST", "/admin/settings/core/language",
        "token=" + InputValue(form.body, "token", 0) + "&version=" +
            InputValue(form.body, "version", 0) +
            "&s.core.language_hosts=" + hosts);
    EXPECT_EQ(303, sent.status) << sent.raw;
    return At(cookie, "GET", "/admin/settings/core/language", "");
  };
  const Reply foreign = save("en%3Dbeta.example");
  EXPECT_NE(std::string::npos,
      foreign.body.find("is not one this site answers to"))
      << foreign.body;
  EXPECT_EQ("", Setting(GDEFCORE_SETTING_LANGUAGE_HOSTS));
  const Reply own = save("en%3Dalpha.example");
  EXPECT_NE(std::string::npos, own.body.find("Saved.")) << own.body;
}

/* The default tenant, which answers to two names. */
class LanguageHosts : public Language {
 protected:
  void Tenant() override {
    SetEnv("DEFIANT_SITE_HOSTS", "site.example,fr.site.example");
    Listen(NULL);
    ASSERT_EQ(GDEFCORE_OK, gdefcore_inst_default(inst_, id_));
    InstallKit(id_);
    Publish(id_, "hello-title", "Hello Title");
  }

  Reply At(const char * host, const char * path) {
    return Ask(Req("GET", path, host, "", NULL), 20000);
  }
};

TEST_F(LanguageHosts, ALanguageIsServedAtItsOwnHostAndLinkedThere) {
  Languages(catalog_, "en fr");
  Methods("core.url_prefix core.subdomain core.browser");
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_access_grant(catalog_, "admin", 5,
          GDEFCORE_SETTINGS_EDIT_LABEL, strlen(GDEFCORE_SETTINGS_EDIT_LABEL),
          "core.role", 9));
  const std::string cookie = CookieLine(Login("ada", "secret"));
  auto save = [&](const char * hosts) {
    const Reply form = Get("/admin/settings/core/language", cookie);
    EXPECT_EQ(200, form.status) << form.raw;
    return PostForm("/admin/settings/core/language", cookie,
        "token=" + InputValue(form.body, "token", 0) + "&version=" +
            InputValue(form.body, "version", 0) +
            "&s.core.language_hosts=" + hosts);
  };
  /* A name this site does not answer to would send visitors away. */
  Reply page = save("en%3Dsite.example+fr%3Dother.example");
  EXPECT_NE(std::string::npos,
      page.body.find("is not one this site answers to"))
      << page.body;
  EXPECT_EQ(std::string::npos, page.body.find("other.example")) << page.body;
  /* The core parts the pairs at a tab or a line end too. */
  for (const char * gap : {"%09", "%0A", "%0D%0A"}) {
    const std::string hosts =
        std::string("en%3Dsite.example") + gap + "fr%3Dother.example";
    page = save(hosts.c_str());
    EXPECT_NE(std::string::npos,
        page.body.find("is not one this site answers to"))
        << gap << page.body;
    EXPECT_EQ("", Setting(GDEFCORE_SETTING_LANGUAGE_HOSTS)) << gap;
  }
  page = save("fr%3Dfr.site.example");
  EXPECT_NE(std::string::npos, page.body.find("default language"))
      << page.body;
  page = save("en%3Dsite.example+fr%3Dfr.site.example");
  ASSERT_NE(std::string::npos, page.body.find("Saved.")) << page.body;
  Shows(At("FR.site.example.", "/hello-title"), "fr", "/hello-title",
      "/hello-title");
  Shows(At("site.example", "/hello-title"), "en", "/hello-title",
      "https://fr.site.example/hello-title");
  /* A prefix wins over the default language's host. */
  Shows(At("site.example", "/fr/hello-title"), "fr", "/fr/hello-title",
      "https://fr.site.example/hello-title");
}

TEST_F(LanguageHosts, AnotherHostIsOfferedOnlyForWhatItShowsWithoutCookies) {
  Languages(catalog_, "en fr");
  PlaceSwitcher();
  const std::string cookie = Editor();
  Methods("core.cookie core.browser core.subdomain");
  const Reply saved = SaveLanguage(
      cookie, "&s.core.language_hosts=en%3Dsite.example+fr%3Dfr.site.example");
  ASSERT_NE(std::string::npos, saved.body.find("Saved.")) << saved.body;
  auto at = [this](const char * headers) {
    return Switcher(
        Ask(Req("GET", "/hello-title", "site.example", headers, NULL), 20000));
  };
  /* The other host asks the browser before its name: the cookie a form would
   * set here never gets there. */
  EXPECT_EQ("", at("Accept-Language: en\r\n"));
  EXPECT_EQ("", at("Accept-Language: en\r\nCookie: __Host-lang=en\r\n"));
  /* With nothing above its name, it is French there. */
  EXPECT_NE(std::string::npos, at("").find("value=\"fr\""));
}

}  // namespace

namespace {

const char kItem[] = "site.item";

#define LANG_STR2(x) #x
#define LANG_STR(x) LANG_STR2(x)
const char kCoreToken[] = LANG_STR(GHOTIIO_DEFCORE_NAME);

GDEFCORE_Result NothingToMove(GDEFCORE_Migration *, void *) {
  return GDEFCORE_OK;
}

/* The module `news` at version 2: a tenant holding its data at 1 waits for
 * the step, and is in maintenance until then. */
const GDEFCORE_Module_Manifest * NewsAtTwo(void) {
  static GDEFCORE_Module_Manifest m;
  static GDEFCORE_Module_Step step;
  memset(&m, 0, sizeof m);
  memset(&step, 0, sizeof step);
  step.size = sizeof step;
  step.from = 1;
  step.fn = NothingToMove;
  m.size = sizeof m;
  m.core_token = kCoreToken;
  m.core_token_len = strlen(kCoreToken);
  m.name = "news";
  m.name_len = 4;
  m.schema_version = 2;
  m.steps = &step;
  m.nsteps = 1;
  return &m;
}

/* The state of one tenant's copies: chain, and whether it is ready. */
typedef std::map<std::string, int> States;

void OneCopy(void * user, const GDEFCORE_Language_Copy * c) {
  (*static_cast<States *>(user))[std::string(c->chain, c->chain_len)] = c->ready;
}

/* Two tenants, alpha and beta, beside the default one, each with a translated
 * list and a view of it sorted by the translated name. */
class Copies : public Language {
 protected:
  char beta_[GDEFCORE_PUBLIC_ID_LEN + 1];

  void Tenant() override {
    Listen(NULL);
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_inst_tenant_create(inst_, "alpha.example", 13, "", 0, id_));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_inst_tenant_create(inst_, "beta.example", 12, "", 0, beta_));
    for (const char * id : {(const char *)id_, (const char *)beta_}) {
      InstallKit(id);
    }
  }

  void SetUp() override {
    Language::SetUp();
    if (HasFatalFailure()) {
      return;
    }
    Fill(id_);
    Fill(beta_);
  }

  GDEFCORE_Catalog * Of(const char * id) {
    GDEFCORE_Catalog * catalog = NULL;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_inst_catalog_open(inst_, id, strlen(id), &catalog));
    return catalog;
  }

  static void Name(GDEFCORE_Catalog * catalog, const std::string & id,
      const char * lang, const char * name) {
    GDEFCORE_Value value;
    const char * slot = NULL;
    size_t len = 0;
    OneValue(&value, "name", name, &slot, &len);
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_entity_save(
            cs, id.data(), id.size(), lang, strlen(lang), &value, 1));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_apply(cs, NULL, 0));
    gdefcore_changeset_destroy(cs);
  }

  void Fill(const char * id) {
    GDEFCORE_Catalog * catalog = Of(id);
    Languages(catalog, "en fr");
    GDEFCORE_Field name;
    memset(&name, 0, sizeof name);
    name.size = sizeof name;
    name.name = "name";
    name.name_len = 4;
    name.translatable = 1;
    name.indexed = 1;
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_type_define(
            catalog, kItem, strlen(kItem), GDEFCORE_TYPE_CONTENT, &name, 1));
    /* Sorted one way in English and the other in French. */
    const char * names[2][2] = {{"Apple", "Zebre"}, {"Banana", "Banane"}};
    for (const auto & pair : names) {
      char item[GDEFCORE_PUBLIC_ID_LEN + 1] = "";
      ASSERT_EQ(GDEFCORE_OK,
          gdefcore_entity_create(catalog, kItem, strlen(kItem), item, NULL));
      Name(catalog, item, "en", pair[0]);
      Name(catalog, item, "fr", pair[1]);
    }
    ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_declare(catalog));
    GDEFCORE_ViewDef_Field field = {sizeof field, "name", 4, "Name", 4, NULL, 0, 0};
    GDEFCORE_ViewDef_SortKey key = {sizeof key, "name", 4, 0};
    GDEFCORE_ViewDef_Sort sort = {
        sizeof sort, "default", 7, "Default", 7, &key, 1};
    GDEFCORE_ViewDef def;
    gdefcore_viewdef_init(&def);
    def.name = "items";
    def.name_len = 5;
    def.base = kItem;
    def.base_len = strlen(kItem);
    def.fields = &field;
    def.field_count = 1;
    def.sorts = &sort;
    def.sort_count = 1;
    def.unchecked = 1;
    const char * confirm =
        "core.viewdef\nView `items`: access checks are off for the whole view.";
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK, gdefcore_viewdef_stage(cs, &def));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_changeset_apply(cs, confirm, strlen(confirm)));
    gdefcore_changeset_destroy(cs);
    gdefcore_catalog_destroy(catalog);
  }

  States State(const char * id) {
    GDEFCORE_Catalog * catalog = Of(id);
    States out;
    EXPECT_EQ(GDEFCORE_OK,
        gdefcore_language_copies_state(catalog, OneCopy, &out));
    gdefcore_catalog_destroy(catalog);
    return out;
  }

  std::string Page(const char * host) {
    const Reply reply =
        Ask(Req("GET", "/fr/v/items", host, "", NULL), 20000);
    EXPECT_EQ(200, reply.status) << reply.raw;
    return reply.body;
  }

  int Turn() {
    int remaining = -1;
    EXPECT_EQ(GDEFWEB_OK, gdefweb_server_maintain(server_, &remaining));
    return remaining;
  }

  /* Turns until a whole round has found nothing; how many that took. */
  int Rest() {
    int turns = 1;
    while (Turn() != 0 && turns < 50) {
      turns++;
    }
    EXPECT_LT(turns, 50);
    return turns;
  }

  void CopiesOff(const char * id) {
    GDEFCORE_Catalog * catalog = Of(id);
    GDEFCORE_Changeset * cs = NULL;
    ASSERT_EQ(GDEFCORE_OK, gdefcore_changeset_prepare(catalog, NULL, 0, &cs));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_settings_stage(cs, GDEFCORE_SETTING_LANGUAGE_COPIES,
            strlen(GDEFCORE_SETTING_LANGUAGE_COPIES), "false", 5, NULL));
    ASSERT_EQ(GDEFCORE_OK,
        gdefcore_changeset_apply(cs, "core.setting", 12));
    gdefcore_changeset_destroy(cs);
    gdefcore_catalog_destroy(catalog);
  }

  const States kPending{{"fr", 0}};
  const States kReady{{"fr", 1}};
};

}  // namespace

TEST_F(Language, TheHostBuildsNothingWithoutAnInstallation) {
  int remaining = 1;
  EXPECT_EQ(GDEFWEB_ERR_INVALID, gdefweb_server_maintain(NULL, &remaining));
  EXPECT_EQ(GDEFWEB_ERR_INVALID, gdefweb_server_maintain(server_, NULL));
  ASSERT_EQ(GDEFWEB_OK, gdefweb_server_set_inst(server_, NULL, NULL, 0));
  EXPECT_EQ(GDEFWEB_OK, gdefweb_server_maintain(server_, &remaining));
  EXPECT_EQ(0, remaining);
}

TEST_F(Copies, TheHostBuildsTheCopiesAndTheAnswersDoNotChange) {
  ASSERT_FALSE(HasFatalFailure());
  ASSERT_EQ(kPending, State(id_));
  ASSERT_EQ(kPending, State(beta_));
  const std::string alpha = Page("alpha.example");
  const std::string beta = Page("beta.example");
  EXPECT_LT(alpha.find("Banane"), alpha.find("Zebre")) << alpha;

  /* One tenant to a turn: the default first, then alpha, then beta. */
  EXPECT_NE(0, Turn());
  EXPECT_NE(0, Turn());
  EXPECT_EQ(kPending, State(beta_));
  Rest();
  EXPECT_EQ(kReady, State(id_));
  EXPECT_EQ(kReady, State(beta_));
  EXPECT_EQ(alpha, Page("alpha.example"));
  EXPECT_EQ(beta, Page("beta.example"));
  /* The next round takes one turn for each of the three tenants. */
  EXPECT_EQ(3, Rest());

  CopiesOff(id_);
  ASSERT_FALSE(HasFatalFailure());
  Rest();
  EXPECT_EQ(States{}, State(id_));
  EXPECT_EQ(kReady, State(beta_));
  EXPECT_EQ(alpha, Page("alpha.example"));
}

/* A client that writes the first part of its request, and the rest only when
 * the test says. */
struct HalfClient {
  Exchange ex;
  std::string rest;
  bool waiting = false;

  static void Run(void * arg) {
    HalfClient * me = static_cast<HalfClient *>(arg);
    Exchange * ex = &me->ex;
    GCU_Socket * sock = NULL;
    GCU_Socket_Address addr;
    GCU_Loop_Op op;
    const uint8_t ip[4] = {127, 0, 0, 1};
    char buf[4096];
    gcu_socket_address_ipv4(&addr, ip, ex->port);
    gcu_loop_op_init(&op, NULL, NULL);
    ex->fail = 1;
    if (gcu_socket_create(&sock, GCU_SOCKET_IPV4, GCU_SOCKET_STREAM, NULL) ==
            GCU_SOCKET_OK &&
        gcu_loop_connect(ex->loop, &op, sock, &addr) == GCU_LOOP_OK &&
        gcu_loop_fiber_wait(&op) == GCU_LOOP_OK &&
        gcu_loop_write(ex->loop, &op, sock, ex->request.data(),
            ex->request.size()) == GCU_LOOP_OK &&
        gcu_loop_fiber_wait(&op) == GCU_LOOP_OK) {
      me->waiting = true;
      (void)gcu_fiber_yield();
      if (gcu_loop_write(ex->loop, &op, sock, me->rest.data(),
              me->rest.size()) == GCU_LOOP_OK &&
          gcu_loop_fiber_wait(&op) == GCU_LOOP_OK) {
        ex->fail = 0;
        while (gcu_loop_read(ex->loop, &op, sock, buf, sizeof buf) ==
                   GCU_LOOP_OK &&
               gcu_loop_fiber_wait(&op) == GCU_LOOP_OK &&
               op.result.status == GCU_LOOP_OK && op.result.bytes != 0) {
          ex->response.append(buf, op.result.bytes);
        }
      }
    }
    gcu_socket_close(sock);
    ex->client_done = 1;
  }
};

/* Maintenance waits for a request that is waiting on its socket. */
TEST_F(Copies, NoWorkIsDoneWhileARequestIsWaiting) {
  ASSERT_FALSE(HasFatalFailure());
  GCU_Socket_Address local;
  ASSERT_EQ(GDEFWEB_OK, gdefweb_server_local(server_, &local));
  ASSERT_EQ(GCU_SOCKET_IPV4, local.family);
  HalfClient client;
  client.ex.loop = gdefweb_server_loop(server_);
  client.ex.port = local.port;
  client.ex.request = "GET /fr/v/items HTTP/1.1\r\nHost: alpha.example\r\n";
  client.ex.client_done = 0;
  client.rest = "\r\n";
  GCU_Fiber * fiber = NULL;
  ASSERT_EQ(GDEFWEB_OK, gdefweb_server_accept_one(server_));
  ASSERT_EQ(GCU_FIBER_OK,
      gcu_fiber_create(&fiber, HalfClient::Run, &client,
          GCU_FIBER_DEFAULT_STACK_SIZE, NULL));
  ASSERT_EQ(GCU_FIBER_OK, gcu_fiber_switch_to(fiber));
  for (int i = 0;
       i < 500 && !(client.waiting && gdefweb_server_serving(server_)); i++) {
    ASSERT_EQ(GCU_LOOP_OK, gcu_loop_run_once(client.ex.loop, 10));
  }
  ASSERT_TRUE(client.waiting);
  ASSERT_NE(0, gdefweb_server_serving(server_));
  for (int i = 0; i < 20; i++) {
    EXPECT_NE(0, Turn());
  }
  EXPECT_EQ(kPending, State(id_));
  EXPECT_EQ(kPending, State(beta_));
  ASSERT_EQ(GCU_FIBER_OK, gcu_fiber_switch_to(fiber));
  ASSERT_TRUE(Pump(&client.ex, 20000));
  EXPECT_EQ(0, client.ex.fail);
  EXPECT_EQ(200, Parse(client.ex.response).status) << client.ex.response;
  if (gcu_fiber_is_finished(fiber)) {
    gcu_fiber_destroy(fiber);
  }
  /* CONTROL: between requests the same turns do the work. */
  Rest();
  EXPECT_EQ(kReady, State(beta_));
}

TEST_F(Copies, AFailedBatchIsSaidAndTriedAgainAndTheOthersStillDone) {
  ASSERT_FALSE(HasFatalFailure());
  uint8_t key[16];
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_inst_storage_key(inst_, id_, strlen(id_), key));
  auto record = [&](bool put) {
    GDEFSTOR_Write * w = NULL;
    ASSERT_EQ(GDEFSTOR_OK,
        gdefstor_write_begin(site_, (const char *)key, sizeof key, NULL, &w));
    /* A stored-data version that is no number. */
    if (put) {
      ASSERT_EQ(GDEFSTOR_OK,
          gdefstor_record_put(w, GDEFCORE_SCHEMA_TYPE,
              strlen(GDEFCORE_SCHEMA_TYPE), "torn", 4,
              GDEFCORE_SCHEMA_CORE_STAMP, strlen(GDEFCORE_SCHEMA_CORE_STAMP),
              (const uint8_t *)"x", 1));
    } else {
      ASSERT_EQ(GDEFSTOR_OK,
          gdefstor_record_delete(w, GDEFCORE_SCHEMA_TYPE,
              strlen(GDEFCORE_SCHEMA_TYPE), "torn", 4, NULL));
    }
    ASSERT_EQ(GDEFSTOR_OK, gdefstor_write_commit(w));
  };
  record(true);
  ASSERT_FALSE(HasFatalFailure());
  int failures = 0;
  testing::internal::CaptureStdout();
  int remaining = 1;
  for (int i = 0; i < 50 && remaining != 0; i++) {
    const GDEFWEB_Result rc = gdefweb_server_maintain(server_, &remaining);
    EXPECT_TRUE(rc == GDEFWEB_OK || rc == GDEFWEB_ERR_IO) << rc;
    failures += rc == GDEFWEB_ERR_IO;
  }
  const std::string out = testing::internal::GetCapturedStdout();
  EXPECT_EQ(0, remaining) << "a failing tenant does not keep the host awake";
  EXPECT_GT(failures, 0);
  EXPECT_NE(std::string::npos,
      out.find("defiant-web maintain tenant=" + std::string(id_) + " error="))
      << out;
  EXPECT_EQ(kPending, State(id_));
  EXPECT_EQ(kReady, State(beta_));
  record(false);
  Rest();
  EXPECT_EQ(kReady, State(id_));
}

TEST_F(Copies, ATenantInMaintenanceIsPassedOverAndTheOtherStillServed) {
  ASSERT_FALSE(HasFatalFailure());
  UseHost();
  ASSERT_EQ(GDEFCORE_OK, gdefcore_module_install_guest(host_, NewsAtTwo));
  uint8_t key[16];
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_inst_storage_key(inst_, id_, strlen(id_), key));
  GDEFSTOR_Write * w = NULL;
  ASSERT_EQ(GDEFSTOR_OK,
      gdefstor_write_begin(
          site_, (const char *)key, sizeof key, NULL, &w));
  ASSERT_EQ(GDEFSTOR_OK,
      gdefstor_record_put(w, GDEFCORE_SCHEMA_TYPE,
          strlen(GDEFCORE_SCHEMA_TYPE), "news", 4, GDEFCORE_SCHEMA_CORE_STAMP,
          strlen(GDEFCORE_SCHEMA_CORE_STAMP), (const uint8_t *)"1", 1));
  ASSERT_EQ(GDEFSTOR_OK, gdefstor_write_commit(w));
  Rest();
  EXPECT_EQ(kPending, State(id_));
  EXPECT_EQ(kReady, State(beta_));
  size_t moved = 0;
  ASSERT_EQ(GDEFCORE_OK,
      gdefcore_schema_migrate(
          host_, site_, key, sizeof key, 1000, &moved, NULL, NULL));
  Rest();
  EXPECT_EQ(kReady, State(id_));
}

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

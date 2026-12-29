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

#include <ghoti.io/defiant-core/negotiate.h>

namespace {

/* A page layout that links to the post in the request's language and in
 * French. */
const char kLayout[] =
    "<% use region; use url; use url_in; %>"
    "<a class=\"here\" href=\"<%= url(\"/hello-title\") %>\">here</a>"
    "<a class=\"fr\" href=\"<%= url_in(\"/hello-title\", \"fr\") %>\">fr</a>"
    "<div class=\"main\"><%= region(\"main\") %></div>"
    "<div class=\"side\"><%= region(\"side\") %></div>";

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

}  // namespace

int main(int argc, char ** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

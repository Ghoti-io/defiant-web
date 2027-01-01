# Running a server

This page covers the `defiant` program, the session cookie and signing out. The
pages an administrator uses are in [The admin pages](admin.md).

## Settings

The `defiant` program takes no arguments. It reads these environment variables:

| Variable | What it does | When it is not set |
| --- | --- | --- |
| `DEFIANT_LISTEN` | The address and port to listen on, such as `127.0.0.1:8080` | Nothing is bound and the program stops |
| `DEFIANT_SITE_HOSTS` | Host names the first site answers to, separated by commas, such as `example.com,www.example.com` | Only the names under [Which site answers](#which-site-answers) |
| `DEFIANT_DATA` | The directory for the SQLite files; it is created if its parent exists | Everything is kept in memory and lost when the program stops |
| `DEFIANT_SECRET_FILE` | A file of exactly 32 random bytes, the key that protects every other key | See below |
| `DEFIANT_SECRET` | The same key as 64 hex characters; it wins over the file | See below |
| `DEFIANT_ADMIN_USER`, `DEFIANT_ADMIN_PASSWORD` | The first administrator, used only while the site has no account | A site with no account does not start |
| `DEFIANT_COOKIE_SAMESITE` | `strict` or `lax` | `strict` |
| `DEFIANT_COOKIE_TRANSPORT` | `secure` or `plain-loopback` | `secure` |
| `DEFIANT_TRUSTED_PROXIES` | The proxies whose forwarded headers are believed | None are |
| `DEFIANT_CONFIG` | A TOML file with settings in it | No file is read |

The TOML file can hold `LISTEN`, `SITE_HOSTS`, `TRUSTED_PROXIES`, `SECRET` and
`SECRET_FILE`:
the names above without `DEFIANT_`. The environment wins over the file. The
other settings are read only from the environment.

With `DEFIANT_DATA` set, a secret is required, and it has to be the same one
each time. **Data written with one secret cannot be opened with another**, so
keep a copy of it apart from the data. In memory, the program makes up a random
secret.

The data directory holds three directories: `registry` (the installation),
`site` (the content) and `keys` (the encryption keys).

`SIGINT` and `SIGTERM` stop the program after the request it is serving, or
after five seconds if that request is still running.

Where the platform has `SIGUSR1`, the program answers it with one line on
standard error, `defiant: stats compiled=N rendered=M maintained=K`: the
template bodies it has compiled and the ones it has run since it started, and
the maintenance turns (below) that succeeded. A stored template is read
and compiled each time a page is drawn, so an edit shows on the very next
request and nothing is built ahead; the two counts move together, and a program
that compiled ahead of its requests would show the first ahead of the second.

## Background work

Between requests the program builds the saved language copies of each site (see
"Saved language copies" in the core's documentation): one batch for one site a
second while there is work, and a look once a minute when a whole round of the
sites has found none. A site in maintenance is left alone. A batch that fails is
logged to standard output as `defiant-web maintain ...` and tried again on the
site's next turn. Reads give the same answers whether a copy is built yet or
not.

A turn that falls while a request is waiting on its socket does nothing, and
comes round again: the work never runs in the middle of a request.

A program built on the server calls `gdefweb_server_maintain()` itself.

A copy build on PostgreSQL can make a user's save fail with a serialization
conflict, which the user retries. The `defiant` program uses SQLite or memory,
which do not.

## Personal values

Each site's subject keys are in the key store, the `keys` directory of
`DEFIANT_DATA` (in memory without it). The server gives a request its own
site's keys and no other's, so a person who may read a personal field sees it,
and a person's erasure removes it. Back up the key store apart from the data.

## What is logged beside the requests

- `defiant-web subjects tenant=<id> error=<n>`: a site's subject keys could not
  be opened, and every request to that site answers 500 until they can. The
  server does not serve a site without them, since an erasure recorded after a
  snapshot may not yet have been applied again to what was restored. It tries
  again on the next request.
- `defiant-web view tenant=<id> refused=<names>` and `failed=<names>`: a page
  was drawn without the view widgets named, because a view was over a budget or
  a limit, or failed. The page says nothing of it.

## Which site answers

A request is matched to a site by the host name in its `Host` header, or in
`X-Forwarded-Host` from a trusted proxy. The port is ignored. A site made with
`gdefcore_inst_tenant_create()` answers to the name it was given. The `defiant`
program has no command that makes one.

The first site answers to:

- the address in `DEFIANT_LISTEN`
- `localhost`, when that address is a loopback one (`127.x.x.x` or `::1`)
- each name in `DEFIANT_SITE_HOSTS`, in any letter case

Any other name is a 404. To serve the first site under a domain, name it:

```bash
export DEFIANT_SITE_HOSTS=example.com,www.example.com
```

Write names without a port, a scheme or a trailing dot. A server listening on
every address (`0.0.0.0` or `::`) needs the names too.

`/alive` and `/ready` are answered before a site is chosen. `/alive` is 200
while the server is listening, and `/ready` is 200 once an installation is
attached.

## A visitor's language

A site that declares more than one language (`core.languages`) chooses one for
each public page and view. The setting `core.language_methods` lists, in order,
how it is asked; by default a prefix on the path (`/fr/about`) wins and
otherwise the browser's `Accept-Language` does. A query parameter
(`?language=fr`) and a cookie (`__Host-lang`) can be enabled. The methods, the
prefixes and the settings' rules are in the core's documentation, under
"Choosing a web request's language". A module can add methods, and so can a
program that builds on the server, with `gdefcore_host_add_language_method()`
before it serves; the administrator's language page lists them all.

Every declared language has a prefix, the default too, and `/fr` is the French
front page. A negotiated response says which language it is in with
`Content-Language`, and names in `Vary` what was consulted to choose it. Pages
are still served `Cache-Control: no-store`.

A language can have a host of its own (`core.subdomain` and the setting
`core.language_hosts`). That is for the default site: each host is one of
`DEFIANT_SITE_HOSTS`, and the admin refuses to save one this site does not
answer to. A trailing dot on a `Host` is ignored. Neither the session cookie nor
the language cookie crosses hosts, so a person signed in at one language's host
is signed out at another's, and a choice made with the cookie is that host's.

A visitor chooses with the language switcher (the `core.language_switcher`
widget), which posts `language` and `to` to `/language`. The post's Origin is
checked, and a signed-in person's post carries their token. A language the site
does not declare, or a `to` that is not a path of this site, is a 400. The
choice saves a signed-in person's preference, sets the language cookie when the
site reads one (`__Host-lang`, or `lang` over plain loopback; `Secure;
HttpOnly; SameSite=Lax; Path=/`, for a year), and answers 303 to `to` as
written for the choice. It is a 404 when there is nothing to save and no link
says the language. The cookie, like the session, is one host's.

The links a page writes stay in the language of the request when its URL said
which: menus, tabs, breadcrumbs, a view's pager and filter form, and any
`url()` in a template. A link typed by hand into a template without `url()`, or
into content, is not rewritten.

The program's own pages have no prefixed form and are never negotiated:
`/admin`, `/login`, `/logout`, `/language`, `/account`, `/assets`, `/files`,
`/alive`, `/ready`, `/defiant.js` and `/defiant.css`. So `/fr/admin` is a 404,
as is every path at which there is no page.

## The session cookie

Signing in sets one cookie and nothing else holds a session. A server made with
no options sets exactly

    __Host-session=<token>; Secure; HttpOnly; SameSite=Strict; Path=/

`Secure` keeps it to HTTPS, `HttpOnly` keeps it from scripts, and the `__Host-`
prefix with `Path=/` and no `Domain` makes a browser accept it only from this
host and refuse one set for it by a sibling host of the domain. The server reads
only the cookie of that name. Signing out (below) clears it with the attributes
it was set with.

`gdefweb_server_create()` takes the cookie policy as `GDEFWEB_Server_Options` in
[`server.h`](../include/ghoti.io/defiant-web/server.h) (start from
`gdefweb_server_options_default()`; NULL is the same thing). Each relaxation is
a named option, and each is limited to where it is needed:

| Option | Value | Cookie | When it is for |
|---|---|---|---|
| `same_site` | `GDEFWEB_COOKIE_SAME_SITE_STRICT` (default) | `SameSite=Strict` | Everything that can be Strict |
| `same_site` | `GDEFWEB_COOKIE_SAME_SITE_LAX` | `SameSite=Lax` | A deployment whose people arrive by links from other sites (see below) |
| `transport` | `GDEFWEB_COOKIE_TRANSPORT_SECURE` (default) | `__Host-session`, `Secure` | Every deployment, including one behind a proxy that ends TLS |
| `transport` | `GDEFWEB_COOKIE_TRANSPORT_PLAIN_LOOPBACK` | `session`, no `Secure` | Development over plain HTTP on the same machine |

A browser ignores a `__Host-` cookie that is not `Secure`, so the plain-HTTP
mode cannot keep the prefix and sets `session`. Because that cookie is readable
by anyone who can see the connection, creation fails with `GDEFWEB_ERR_INSECURE`
unless `DEFIANT_LISTEN` is a loopback address (127.0.0.0/8 or `[::1]`); a server
with no listener is refused too, since nothing says where it would be reached
from. A server behind a TLS-terminating proxy listens on loopback and keeps the
secure policy: the browser's connection is HTTPS, which is what `Secure` is
about.

### Why Strict, and what to do about it

With `SameSite=Strict` a browser does not send the cookie on a request that
started on another site. A person who follows a link to a page of this site from
an email, a chat or another web page arrives signed out on that first request,
and signed in on the next, because the next starts from this site. If that is
wrong for a deployment (the front page of a signed-in people's site, say),
choose Lax: the cookie is then sent on a top-level navigation by GET from
anywhere. Nothing that changes anything depends on SameSite either way: every
state-changing request is checked for its Origin and for the signed form token
the session's own page carried.

The `defiant` program reads `DEFIANT_COOKIE_SAMESITE` (`strict` or `lax`) and
`DEFIANT_COOKIE_TRANSPORT` (`secure` or `plain-loopback`); anything else, or
`plain-loopback` on a listener that is not loopback, is refused at start before
anything is created.

## Signing out

Every signed-in admin page carries a "Sign out" form that posts to `/logout`
with a signed token bound to that session, made for that purpose. `/logout`
checks the Origin first: a request from another origin, or with none, is
answered 403 and sets nothing, whatever its cookie is.

- *A live session.* The token is required. A request without one, with a damaged
  one, or with one signed for a different sign-in or another form, is answered
  403 and the session is left as it was. With the token, the session is **ended
  on the server**, not only forgotten by the browser: the server asks the core to
  revoke this one session (`gdefcore_account_session_revoke`), so the token stops
  working at once for every later request, wherever it was copied, on the public
  pages as on the admin ones. Only this session ends. The person's other
  sign-ins (another browser, another device) and everyone else's are not touched;
  signing out of all of them is a separate act (`gdefcore_account_logout_everywhere`),
  which sign-out does not do. The answer is 303 to `/login` with the cookie
  cleared, carrying exactly the attributes it was set with.
- *A cookie that names no live session* (absent, damaged, expired, or already
  revoked or ended). There is nothing to forge and nothing to end, so no token is
  asked for and the server changes nothing; the answer is still 303 to `/login`
  with the clearing cookie, so a dead cookie is not left in the browser. A second
  sign-out of a session already signed out is this case.
- *When the session cannot be ended.* If the core cannot record the revocation, or
  the store cannot say whether the session is live, the answer is 500 with a
  small fixed HTML page whose first line says "You are still signed in", and the
  cookie is **not** cleared: nothing is reported as signed out that is not. The
  page asks nothing of the store (it is what failed), carries no form (a retry
  needs a fresh signed token), and links back to `/admin`. Trying again is safe.
  Every response carries `Cache-Control: no-store`.

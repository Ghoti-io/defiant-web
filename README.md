# Ghoti.io Defiant Web

Serves a Defiant site over the web: the public pages, the sign-in page and an
admin area where you edit content, templates, layouts, menus and settings.
Defiant is a framework for websites and applications you run on your own server.
This library comes with `defiant`, a program that runs a site, and you can also
put the server inside a program of your own.

It is written in C17, works from C++, and is part of the
[Ghoti.io suite](https://github.com/Ghoti-io/suite).

> **Early development.** Do not use Defiant for anything real yet. Its API and
> the way it stores data can still change.

**Contents:** [A first look](#a-first-look) · [How it fits together](#how-the-defiant-libraries-fit-together) · [Get it](#get-it) · [What's in the box](#whats-in-the-box) · [More examples](#more-examples) · [Good to know](#good-to-know) · [Learn more](#learn-more) · [Platforms](#platforms-and-status) · [Working on Defiant Web](#working-on-defiant-web)

## A first look

Start a site on your own machine, kept only in memory:

```bash
export DEFIANT_LISTEN=127.0.0.1:8080
export DEFIANT_COOKIE_TRANSPORT=plain-loopback   # allow sign-in without HTTPS
export DEFIANT_ADMIN_USER=ada
export DEFIANT_ADMIN_PASSWORD='choose a password'
defiant
```

It prints:

```
defiant: created the first admin account
defiant: memory backend; nothing is kept when this stops
defiant: listening on port 8080
```

Open <http://127.0.0.1:8080/login> and sign in. The front page is empty until you
write a post. Press Ctrl+C to stop.

## How the Defiant libraries fit together

Defiant is a self-hosted framework: software for building websites and
applications that you run on your own server. It looks after accounts,
permissions, content with its full history, page templates and add-on modules.
One installation can hold several separate sites, and keeps their data apart. The
web is its first front end.

It is split into libraries, each building on the ones below it:

| If you want to... | Start with |
| --- | --- |
| Run a Defiant site, or see what it does | [Defiant Web](https://github.com/Ghoti-io/defiant-web) |
| Work with accounts, permissions, content and templates from C | [Defiant Core](https://github.com/Ghoti-io/defiant-core) |
| Store content with its history, without the rest of the framework | [Defiant Storage](https://github.com/Ghoti-io/defiant-storage), plus one of the next three |
| ...in memory, for tests | [Defiant Storage Memory](https://github.com/Ghoti-io/defiant-storage-memory) |
| ...in SQLite files | [Defiant Storage SQLite](https://github.com/Ghoti-io/defiant-storage-sqlite) |
| ...in PostgreSQL | [Defiant Storage Postgres](https://github.com/Ghoti-io/defiant-storage-postgres) |
| Add support for another SQL database | [Defiant Storage SQL](https://github.com/Ghoti-io/defiant-storage-sql) |
| Check that a page does not reveal internal ids | [Defiant Test](https://github.com/Ghoti-io/defiant-test) |

[Vendor SQLite](https://github.com/Ghoti-io/vendor-sqlite) is SQLite itself, packaged to build with the
rest. If you are new here, start with Defiant Web.

## Get it

Defiant Web comes with the Ghoti.io suite. Follow the
[suite's instructions](https://github.com/Ghoti-io/suite) to build and install
the libraries. After a local install, the `defiant` program is in `.local/bin/`.

To use the server in a program of your own, compile it with:

```bash
cc -o show show.c $(pkg-config --cflags --libs ghoti.io-defiant-web-0)
```

The suite's "Use a library in your program" section covers the setup this
command needs.

## What's in the box

| I want to... | Start with |
| --- | --- |
| Run a site | the `defiant` program, and [its settings](documentation/running.md#settings) |
| Put the server in my own program | `gdefweb_server_create()` in [`server.h`](include/ghoti.io/defiant-web/server.h) |
| Accept uploaded files | `gdefweb_uploads_bind()` in [`uploads.h`](include/ghoti.io/defiant-web/uploads.h) |
| Run modules | `gdefweb_server_set_host()` in [`server.h`](include/ghoti.io/defiant-web/server.h) |

[`app/defiant.c`](app/defiant.c) is the `defiant` program. It is the best example
of using the library: it opens the storage, creates the server and runs the loop.

The admin area is at `/admin`:

| Page | What it is for |
| --- | --- |
| `/admin/content`, `/admin/post` | Write and edit content |
| `/admin/views` | Make lists of content and publish them |
| `/admin/files` | Upload files, when the server allows it |
| `/admin/layouts`, `/admin/structures`, `/admin/layout-rules` | Arrange pages |
| `/admin/templates`, `/admin/stylesheets`, `/admin/scripts` | Change how pages look |
| `/admin/menus`, `/admin/settings` | Change navigation and settings |
| `/admin/access` | See who may do what |
| `/admin/undo` | Take a change back |

Every page works without JavaScript. A script adds dragging and keyboard
shortcuts.

## More examples

### Keep the site on disk

Give it a directory for its data and a secret key, on top of the settings above:

```bash
head -c 32 /dev/urandom > secret.key
export DEFIANT_SECRET_FILE=secret.key
export DEFIANT_DATA=site-data
defiant
```

Create `secret.key` once and use the same one every time. Without it, the data
cannot be opened.

## Good to know

- **Name your domain.** The site answers to the address it listens on, and to
  `localhost` when that is a loopback address. For any other name, set
  [`DEFIANT_SITE_HOSTS`](documentation/running.md#which-site-answers).
- **There is no HTTPS.** By default the sign-in cookie is sent only over HTTPS, so
  signing in over plain HTTP needs `plain-loopback`, which works only on your own
  machine.
- **It handles one connection at a time.** Each connection carries one request.
- **A link from another site arrives signed out.** The cookie is not sent on the
  first request that starts elsewhere. `DEFIANT_COOKIE_SAMESITE=lax` changes that.
- **Refusals look like missing pages.** If you may not use an admin page, you get
  a 404 and no reason.
- **In your own program, you run the loop.** Do it on the thread that created the
  server. The installation and its stores have to outlive the server.

## Learn more

- [Running a server](documentation/running.md): settings, the sign-in cookie and
  signing out
- [The admin pages](documentation/admin.md): what each page does and which
  permission it needs

For the full reference, run `make docs` and open `docs/html/index.html`.

## Platforms and status

Defiant Web has not had its first release, so its API can still change. The
`defiant` program is for trying Defiant on your own machine. It does not do these
things yet:

- create a second site
- use PostgreSQL (it uses SQLite, or memory)
- accept uploads or run modules (the library can, from a program of your own)

| Platform | State |
| --- | --- |
| Linux | The main platform |
| Windows | Cross-built with MinGW and tested under Wine, not on Windows itself |
| macOS | Not tested |

## Working on Defiant Web

Defiant Web needs [Defiant Core](https://github.com/Ghoti-io/defiant-core),
[HTTP](https://github.com/Ghoti-io/http) (reading requests) and [CUtil](https://github.com/Ghoti-io/cutil) (sockets and the
event loop). The `defiant` program adds [Security](https://github.com/Ghoti-io/security) (random keys)
and the memory and SQLite storage libraries, and the tests add
[Defiant Test](https://github.com/Ghoti-io/defiant-test). The suite installs them for you. The
tests also need [GoogleTest](https://github.com/google/googletest).

From the directory that holds `suite/` and `libs/`, after a local install:

```bash
export PKG_CONFIG_PATH="$PWD/.local/share/pkgconfig"
make -C libs/defiant-web test PREFIX="$PWD/.local"
```

| Command | What it does |
| --- | --- |
| `make test` | Runs the tests and the other checks |
| `make demo` | Runs a site through several days of use, and checks each step (Linux only) |
| `make check-layoutjs` | Checks the drag and keyboard script (needs Node.js; not part of `make test`) |
| `make test-asan` | Runs the tests with memory and undefined-behavior checks |
| `make test-valgrind` | Runs the tests under Valgrind (Linux only) |
| `make docs` | Builds the reference manual |

## License

LGPL-3.0-only. See [COPYING.LESSER](COPYING.LESSER), and [COPYING](COPYING) for
the GPL text it builds on.

Contributions are not being accepted at this time.
[CONTRIBUTING.md](CONTRIBUTING.md) says what helps instead.

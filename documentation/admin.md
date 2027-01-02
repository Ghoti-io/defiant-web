# The admin pages

How the server's admin area behaves, page by page. "The core" is [Defiant
Core](https://github.com/Ghoti-io/defiant-core), which decides who may do what;
pages described as "there" are in its `documentation/`.

`/admin` is the server-rendered admin. Who may use a page is decided by the
page's own route check and by nothing else: a signed-in session says who someone
is, never what they may do, and the role named `admin` is asked nothing. Every
page has a permission:

| Page | Permission |
| --- | --- |
| `/admin`, `/admin/more`, `/admin/content`, `/admin/files` | Use the admin area (`core.admin.use`) |
| `/admin/post` | Write posts (`core.post.write`) |
| `/admin/front`, `/admin/layouts`, `/admin/layout-rules` | Edit layouts (`core.layout.edit`) |
| `/admin/templates`, `/admin/structures` | Edit templates (`core.template.edit`) |
| `/admin/stylesheets` | Edit stylesheets (`core.asset.css.edit`) |
| `/admin/scripts` | Edit scripts (`core.asset.js.edit`) |
| `/admin/views` | Edit views (`core.view.edit`) |
| `/admin/menus` | Edit menu entries and overrides (`core.menu.edit`) |
| `/admin/settings` | Edit settings (`core.settings.edit`) |
| `/admin/access` | See what is granted (`core.access.read`) |
| `/admin/undo` | Undo changes (`core.admin.undo`), and per thing undone the permission of that thing |

The core declares these permissions (its [access
page](https://github.com/Ghoti-io/defiant-core/blob/master/documentation/access.md))
and the program grants them all to the `admin` role on its first start, as
ordinary grants a changeset can take away. A page the check refuses answers as a
page that does not exist, and a refusal never says which permission was missing.
Signing in sets one cookie, `__Host-session`, and sends a person who has an
admin page to go to to the first such page (a person granted only
`core.menu.edit` lands on `/admin/menus`); anyone else goes to `/`. There is no
second cookie for the admin area: the session says who someone is, each page's
own check says what they may do and is asked on every request, so a grant made
after signing in takes effect on the next request with no new sign-in. Every
state-changing admin request must also carry the signed form token the page gave
that session for that purpose, whatever the cookie's SameSite; a request without
one, or with another form's or another sign-in's, changes nothing. The menu
hangs under the admin home, so a person without `core.admin.use` reaches a page
they hold the permission of but is not shown the menu.

Every action is a signed form that answers with a 303, and none needs
JavaScript.

## Content and files

`/admin/content` lists the kinds of content a person may manage, and the pages
under it list, edit and delete the entries of one. The forms are made from the
fields each type declares, so a type defined at any time has them. A type is
shown only to someone who may create, update or delete some entry of it; to
anyone else it does not exist.

### Saving and publishing

Content that is not published, a new entry included, has **Save**, **Add
rows** and, for whoever may publish it, **Publish**. Save stores what is typed
without publishing it and asks for no required field; what is wrong in a value
that is there (its length, range or form) is still refused. Publish saves and
publishes, and asks for every required field and group. A published entry has
**Save**, which saves and publishes, so a required field cannot be emptied
there. Configuration has only that Save.

Publishing needs the `publish` permission on the type. No permission is
declared for a type by itself, so until a site declares one and grants it,
entries of the type can be saved here and not published. On an entry not stored
yet the question is what the person may do to one they are creating (the core's
`gdefcore_access_can_new()`): an unconditioned grant or an `own` one offers the
button, a grant that depends on the entry's values does not until it has been
saved once. Editing needs `update` as before; `publish` alone does not.

A type's list shows every saved entry the person may read, published or not,
and says which each one is. Emptying an input clears the field, whatever its
type.

A reference field offers, by name, the entries of its target types that the
person may read, and refuses an id of any other; a value the entry already holds
is kept as it is, whoever saves it. Unpublished entries are offered
and accepted only for a target type the person may manage; for any other type,
published ones alone. A field that declares no
target (a personal field's subject, for one) offers every kind of content. The
list offered is bounded, and an id typed in is checked when the form is saved.

The admin pages do not choose a language from the request (the public pages
do; see [A visitor's language](running.md#a-visitors-language)). A
list, a reference's label and the Files page show each value in that default
language (the first tag of `core.languages`, `en` until changed), falling back
to the record's own. The edit form is filled from, and saves to, the record's
**source** language, so an empty input clears only what that language holds. A
new record, and a post written at `/admin/post`, take the site's default
language as their source; the undo page names a post in the post's own
language, and only to whoever may read that post. The built-in `core.` types are written in `en`. There is no editor
for translations.

`/admin/files` takes uploads, and `/files/<id>/<name>` gives one to a visitor
who may have it. A post to `/admin/files` may hold as much as the upload policy
allows only from someone signed in who may open the page; anyone else's is held
to the size of any form. Uploads are off until the host calls `gdefweb_uploads_bind()`
([`uploads.h`](../include/ghoti.io/defiant-web/uploads.h)), and the `defiant`
program does not call it.

## Views

`/admin/views` edits views: stored lists of content, which are the core's view
definitions (defiant-core, `documentation/views.md`). `/v/<name>` serves one.
Writing one takes the permission `core.view.edit` (Edit views); to anyone
without it the pages do not exist. The editor only builds a definition; every
check on one is the core's, and a refusal is shown in the core's words with
what was typed kept. `/admin/views` lists the stored views, and
`/admin/views/+new` is the form of a new one. No view's name has a `+`, so no
name is reserved.

### The form

The form holds every member of a view definition:

| Group | What a row, or the input, says |
| --- | --- |
| Name and type | 1 to 64 of `a-z`, `0-9`, `-` and `_`; the type listed |
| Columns | a field path, a heading, and for a CSV or JSON view a value template and whether it runs for each item of a list; 64 |
| Lists | the list's path, the most items shown, up to four keys for the items' order, a condition on an item and whether that is dropped without a value; 32 |
| Filters | a condition, or a module's named filter with its bindings, and whether it is dropped when an argument it uses has no value; 16 |
| Sorts | a name, a label and up to four keys, each ascending or descending; 8 |
| Arguments | a name, where the value comes from and a value or default; 16 |
| Output | a page, a CSV file or a JSON file; the template's name; the rows in a page |
| Who sees what | access checks off for the whole view; a permission needed to run it |
| Path rules | a path, checks off, records need not be published; 32 |
| Actions | an action a run answers for each row; 8 |

Each group draws its rows and one empty row, up to the most the core takes.
Buttons add a row, remove one and move one up. They are submit buttons: they
draw the form again and save nothing, and no step on these pages needs
JavaScript. Enter saves. A row with nothing typed or ticked is dropped; a
partly filled one is the core's to judge. A save is refused, with a reason, when
a row has a box ticked and no path or name to hang it on. The rows in a page and a list's cap
are written in digits, and a cap left empty is the site's default. A new view
starts with a filter that lists published entries only, which can be changed
or removed. A form posted by someone signed in who may open these pages may
hold 4 MiB (anyone else's post is held to the size of any form), and one with a
field the form does not have, a field twice or a row past its group's most is
refused whole.

A named filter is typed by its name, `module.name`. When the form is drawn
again, by a button or by a refused save, each parameter of the filter gets a
row that takes one of the view's arguments or a constant. A row with neither,
for a parameter the named filter does not have, is dropped. While the module is
disabled the rows are kept as they are.

### What can be written

Beside the form is what can be written for the type in it: its fields and the
operators each takes, the record facts, `@value`, the paths through a
reference, the reverse steps into the type, the named paths and named filters
of the enabled modules, and the lists. The inputs for a type, a template, a
column, a sort key, a list, a path rule and a named filter offer the same to
choose from, and a column's value template offers the published `core.viewvalue`
templates. "Show paths" draws them for a type just typed. Closed types and
fields, an account's `password` and `epoch_id` among them, and fields an access
callback governs are not listed. Paths more than one reference away and the
keys of a list's order are not listed either. What is not listed may still be
typed; the core judges it.

### Saving

A form carries the revision of the view it was opened at, through every button
and every refusal. If someone else has saved the view since, it is not saved:
open the view again. A form whose signature no longer checks, and a form of a
view that someone else has since renamed or deleted, is answered with a page
that shows what was typed, to copy from, in no form and with no new signature:
nothing can be saved from it. A new view cannot take the name of one that
exists.

A view's name can be changed in its form. A changed name is saved only with
the present one typed in the box beside it. The view stays the one it was, so
its history and what is granted on it stay with it; `/v/<old name>` stops
answering, and layouts, menus and links that name the old one are not
rewritten and show nothing. A name another view has is refused.

Turning access checks off, for the whole view or on a path, takes the
permission `core.view.unchecked`, and a save takes two steps. The first saves
nothing and shows what the core says the change does, marked high risk. The
second saves it, when the view's name (the new one, for a rename) is typed and
the change is still the one that was shown; otherwise the lines are shown
again. What is confirmed to the core is the text that was shown, so it refuses a
change that has become another one since. Without the permission the first step
is refused.

A view is deleted with its name typed. `/admin/undo` does not take a view
back.

A view that no longer runs, because a type or a module it names has changed,
is said so at the head of its form, and is changed and saved there. Should a
stored view ever say something the form cannot give back, it is shown
read-only with all it says and a save is refused, so nothing is dropped from
it; it can still be previewed and deleted.

### Preview and the public page

Preview is a button of the view's form: what is typed stays in the form, and
the page says that it is not what ran. A preview runs the saved view, published
or not, as the signed-in editor, so it shows that person's rows and no one else's, drawn as a page whatever the
view gives. It takes an example value for each argument a visitor or the
address supplies. A view with checks off shows more than the editor's own
permissions would, so a preview of it takes `core.view.unchecked` on the view.
It is shown in a sandboxed frame: what a template prints runs and posts
nothing on the admin page.

A preview of a CSV or JSON view also shows the first 64 KiB of the file, as
text, whether or not the page above it could be drawn, so what its value
templates print is seen before the view is published,
and says when the file is cut for display. Where the file is refused, the
reason is shown; where none is written for this reader, the page says that
either they may not export these records or a value template the view names is
gone or is of another kind.

`/v/<name>` runs the published view for whoever asks. The query carries the
arguments, `sort` and `page`; it sets no cap and no row budget. A page is the
site's shell around what the view's template drew. A CSV or JSON view is sent
as a download and needs the `export` permission. The answers are:

- 200 with the rows the reader may see;
- 404 where there is no view for this reader, whatever the reason (none of
  that name, unpublished, not permitted, a filter on a field they may not
  read), and for a query that does not decode or holds a value longer than 256
  bytes, which is never left out;
- 422 with the reason where the result is over the site's row budget, more
  than one run holds, or a page its template cannot finish;
- 422 where a column's value template fails in a file, naming the column;
- 422 where a value does not read as its argument's type, naming the argument.
  A page still has its form, with no row, so the value can be put right. A name
  that is no argument of the view is ignored.

Nothing is cached: every response is `Cache-Control: no-store`.

## Templates

`/admin/templates` is the template editor. It lists the templates the principal
may edit (the permission `core.template.edit`, which nobody holds until a
changeset grants it, with a condition that names the templates it covers: a
kind, or a classification), `/admin/templates/<name>` edits one (Validate,
Preview, Save with the template's name typed), and
`/admin/templates/<name>/history` lists its revisions and reverts the latest. A
template the principal may not edit is answered like one that does not exist.

`/admin/templates/+new` makes one: a name (1 to 64 of `a-z`, `0-9`, `-` and
`_`), a kind from those the principal may edit, and a body, with Validate,
Preview and Create. The write carries the request, so whether this person may
make this template is the core's decision. A name another template has is
refused, whether or not this person may see that one. A template that code
stored under the name `+new` is linked to as `/admin/templates/%2Bnew`.
Nothing denies: a module can add a grant (the pages of one classification, for
its people), once `gdefweb_server_set_host()` has given the server the process's
module host, and cannot take one away. The rules are in defiant-core's
`documentation/templates.md`.

## What is granted

`/admin/access` is the access matrix: a read-only table of what each role and
each enabled module grants (who grants it, the permission, the action, the type,
the condition in plain words and a risk of low, medium or high). It is there for
whoever holds `core.access.read`; to anyone else it is a page that does not
exist. Every text in it was written by someone, a module's author included, and
is escaped. The rows and their order are defiant-core's
(`gdefcore_access_matrix()`, `documentation/access.md`).

## Navigation

Every admin page carries its navigation: the admin menu, the breadcrumbs and,
where a page has them, tabs (a template's Edit and History). They are the core's
widgets (`documentation/menus.md` there), drawn from the admin pages as routes
in a route table of their own, each with the permission its page already depends
on. An entry is shown when its route's own check passes for the page's values,
so the Templates entry is there for someone who may edit a template and the
Menus entry for someone who may edit menus (`core.menu.edit`); every page asks a
permission of its own, in the table above. The widgets are drawn with stored
templates (`menu`, `tabs`, `breadcrumbs`), so a site restyles them like any
other.

## Menus

`/admin/menus` lists every entry of every menu and tab, with whether the site
hid it, changed it, and whether the administrator would see it. A generated
entry is changed with an override that stores only what is filled in (a label, a
weight, a parent, a menu, hide or show), and Reset takes it away; an entry the
site made is added, edited and removed. The page is there for whoever may follow
its route (`core.menu.edit`); to anyone else it is a page that does not exist.
Each change is a signed form and a changeset that carries the request, so the
core decides again, entry by entry, when it is applied.

Every action on an entry is a form that works with scripts off: add, rename,
hide or show, remove (a site entry; a generated one is hidden), move up or down,
indent under the entry above, outdent out from under the parent, and move to a
parent and a position. Each posts, redirects to the entry's place on the page
and leaves a message, and each is one changeset (a move that has to number its
siblings again writes them in the same one), taken back whole by the button on
`/admin/undo`. A form names the version of the menus its page showed; if the
menus have changed since, nothing is written, a message says so, and the page
shown is the menus as they are. A move under the entry itself or one of its own
entries, or under an entry that is not in the menu, is refused the same way. The
one script the library serves (`/defiant.js`, hashed in the page and in the
policy, no other script) adds a drag, onto the upper part of a row to go above
it, the middle to go under it, the lower part to go below it, and the keys Alt
and Shift with Up, Down, Right and Left to move, indent and outdent a focused
row; both fill in and submit the page's one move form, so a drag, a key and the
form are the same post. The script says what it is doing in a live region, shows
the messages a post left in the same region, and writes text only as text.

## Files a module ships

`GET /assets/<owner>/<name>` serves a file a module ships (`asset.h` in
defiant-core), to the tenant that has the module enabled and to nobody else: a
disabled module's files, another owner's, a name with an encoded form, a dot
segment, a backslash or a second slash, and an unknown host are all the same
fixed 404. The type is the one the module declared for the file, sent with
`X-Content-Type-Options: nosniff`, never one made from the name or the bytes;
the bytes are exactly the declared ones, binary included. The hash is the
`ETag`, and `If-None-Match` is answered 304 with no body. An address that
carries the matching `?v=<hash>` is cached for a year as immutable; any other
(none, an old hash, another file's) is `no-cache`, so a link written before an
edit never serves old text from a cache. An SVG is sent with a `sandbox` policy
of its own. A page names a file with `asset("owner/name")`, which writes the
hash address. An asset is public: it is sent to anyone who asks, so nothing
secret belongs in one.

## Content policy

A page is sent one of two content policies. A public page's lets it load the
site's own stylesheets, scripts, images and fonts from this origin (`default-src
'none'; style-src 'self'; script-src 'self' ...; img-src 'self'; font-src
'self'; frame-ancestors 'none'`): no inline script or style, no `eval` and no
other origin. An admin page, the sign-in page and the library's own two files
keep the admin's, which allows one script by hash and no site file, so a script
a site ships can never run where an admin form's token is.

## Layouts

`/admin/layouts` is the layout editor: the layouts the principal may edit, and
for one layout the regions its page template names (in the template's order,
each with its label and description from the region descriptors), the placements
in each, a form to place a widget, and the Not placed list. Every action is a
form that needs no script: place a widget, move a placement to a region and a
position, configure its title and when it shows (a path, a type, some roles),
set it aside, remove it, place one that was set aside, and undo the last change.
Each is one signed post, one changeset and one revision of the one layout. A
form carries the version of the layout the page drew and is signed against the
layout's own version, so a layout that changed since is refused ("This layout
changed. Showing the current layout.") and the answer is the layout as it is
now; the other refusals each say why and write nothing. The one script the
library serves adds a drag of a placement onto a region and the keys Alt and
Shift with the arrows (up and down within a region, left and right to the next
region), Enter to open a placement's settings, Delete to set a placement aside
(nothing is lost) and Shift and Delete to remove it, a drag of a widget from the
catalog onto a region (the catalog is hidden until the script shows it; without
the script the Place form's select is the way, and Enter on a catalog widget
chooses it and moves to the region), and a live region that says what it is
doing; each fills in the placement's own form (move, set aside, remove or place)
and submits it, so the post is the form's. Who may edit a layout is the core's
one decision about it, so a layout someone may not edit is not in the list and
is the page that does not exist. Every text on the page is escaped.

`/admin/layouts/<name>/preview` draws a layout as one kind of visitor would see
it: every region of its template outlined and labelled, with the placements that
visitor would see, each marked as sample content. A form on it chooses the
visitor (not signed in, anyone signed in, or one of the site's roles) and the
page and type being shown, and posts to the same address. It is a read: nothing
is stored or cached, and a placement the visitor does not see is counted and
never named, so a hidden one cannot be found out by previewing as another role.
A role that does not exist is previewed as a visitor who is not signed in. It is
there for whoever may edit the layout.

## Page structures

`/admin/structures` is the page structure editor: the page templates the
principal may edit and a form that makes a new one (a name and a first region),
and for one template its structure drawn as rows of cells. A preview shows the
structure at the width a slider says, folding each row where the generated
stylesheet would (a script of a few lines, which changes only the preview's
width and classes); under it every row has forms to change its behavior and
breakpoint, to move or remove it, and every cell forms to set its width and its
place when folded, to rename it (every layout's placements follow the region),
to move it earlier, later or into another row, and to remove it, with a form to
add a cell and a row, and a list of starting points to start from. The one
script the library serves adds a drag of a cell onto a row (the pointer's place
among the row's cells is the place it goes to) and of a row by its heading onto
another heading (above or below it), and the keys Alt and Shift with the arrows
(left and right within a row, up and down to the next row, and a row's heading
up and down); plain arrows move the focus between cells, and Enter goes to a
cell's width. Both fill in and submit the cell's or the row's own move form, so
a drag, a key and the form make the same post, and a live region says what is
being done. Every action is a signed form that needs no script and one
changeset: the structure, the template's source, its stylesheet and each layout
that draws with it. A region a change removes has its placements set aside in
that layout's Not placed list, and the page says which. A form that was drawn
before another change is refused, a refusal says why and writes nothing, and a
template written by hand is not edited here; it is handed over by typing its
name, and only a new start takes it back. The page needs the permission to edit
templates of the page kind, and the apply asks for the stylesheet and layout
permissions as it writes them.

The template editor (`/admin/templates/<name>`) carries the layouts too: saving
a page template whose body no longer calls a region some layout places widgets
in sets those placements aside in the layout's Not placed list, in the same
changeset and with the confirmation built from the types touched, and the page
says which placements were set aside.

Both are taken back whole from `/admin/undo`, under *Page structure*: the core
keeps a record of the last such change (the template, its stylesheet and every
layout it moved), and the undo puts each back as it was in one changeset,
returning the placements it set aside to their regions. It is refused, with a
sentence and nothing written, if any of them has been written since, so it never
overwrites a later edit; it is a change undone once; and it is offered only to
who may edit layouts or page templates, with each write decided again when it is
applied.

## Layout rules

`/admin/layout-rules` lists the site's selector rules in the order the engine
uses (the more specific pattern first, then the lower weight, then the name),
each with the rank the engine gives its pattern as a plain number, and adds,
changes and removes one by a signed form; the type a rule is for is a choice
among the content types the site has defined (a type that is not defined, kept
by an old rule, is shown as it is and never dropped unseen), and so is the type
of a placement's settings and of the preview. A form about a rule carries a
fingerprint of the rule the page drew and is refused when the rule has changed
since. Beside the list is the question an editor asks of it: which layout does
this path get? The checker answers as the renderer would (it runs the one
decision the renderer runs, resolving an alias as the server does, so a rule
that names a type is tried), as a visitor who is not signed in or as the person
signed in, with every offer in the engine's order and why each other lost: a
less specific pattern, a heavier weight at the same specificity, or a later
place at the same specificity and weight; it says when a module's refinement
changed the choice, though not which module. A module's own rules are not
listed.

## Stylesheets and scripts

`/admin/stylesheets` and `/admin/scripts` are the editor of the site's own files
(`siteasset.h` in defiant-core): the site's files, the new-file form, and the
files modules ship, read only, with their owner. They are two pages because they
are two permissions (`core.asset.css.edit` and `core.asset.js.edit`), so someone
who may write a stylesheet is not offered a script. One file has its own page
with its public address and its history, which reverts the latest change. Every
action is a signed form bound to the sign-in, its purpose and its file; a form
opened before another save is stale and writes nothing; a script is saved only
with its name typed (it runs with the authority of whoever loads it), and a
delete and a revert type the name for both kinds. A refused form is drawn again
with the text typed, so nothing is lost to a redirect. The form holds up to 32
KiB of text; a larger file is shipped by a module or written through the core. A
name in an address is spelled as a file name or the page is not there, and a
grant narrowed to some files lists and opens only those. A file a page
template's structure generates (`layout-<template>.css`) is listed with the
template that made it, and its page shows the text with no form: it is changed
by changing the structure, or by marking the template custom.

## Settings

`/admin/settings` is the settings pages. The core generates the form of a group
(`documentation/settings.md` there); this library draws the page around it,
signs it for the session and the administrator, and reads the post: a value is
checked before anything is written and a bad one refuses the whole form with a
sentence that names the setting, a form drawn before another save is refused as
stale, and a save that changes nothing says so and writes nothing. A page exists
where a route placed one in the admin menu: the kernel's
(`/admin/settings/core`, with a tab for its group) or a route an enabled module
declares at `/admin/settings/<module>` with tabs
`/admin/settings/<module>/<group>`; a group no route placed has none. The routes
ask `core.settings.edit`, which nobody holds until a changeset grants it, and
the write is decided again by the core for each setting (`core.settings.edit`
may carry a condition on the setting's group). An environment-local secret is
shown as Set or Not set and never again.

## The language methods

On `/admin/settings/core/language` the methods for choosing a visitor's
language are a table, one row for each there is (the built-in ones, the host
program's and the enabled modules'), with a box to use it and its order number.
The listed ones come first, and rows with equal numbers keep the order shown. A
listed method whose module is not enabled stays in the table, shown as
unavailable. The page says which orders keep the language switcher from
visitors: a method they cannot change, placed above one they can.

## Your language

`/account/language` is for any signed-in person, with or without a permission:
the site's declared languages and "No preference". Saving stores the person's
preference (the core's `accounts.md`), sets the language cookie when the site
reads one (`core.cookie`), or removes it for no preference, and goes to the
front page as written for the choice. The form is signed for the session and
its post is checked for its Origin. Every admin page links to it beside "Sign
out". Signed out, the path is a 404. The preference chooses a page's language
only where `core.account` is among the site's language methods.

## The directory and messages

`/admin/more` is the admin directory. It lists the pages the admin menu leads to
for this administrator, grouped under the module that declared each (the
kernel's are under `core`), and nothing in it is named here: an enabled module's
links appear under its own heading, and a link whose route the administrator's
own check refuses is absent. A save, an error or a refusal on any admin page
answers with a 303 and leaves a message for the session
(`documentation/messages.md` there): the next page the same session is shown
says it once, escaped, in the page's navigation, and a different session is
never shown it. A public page shows it too when its layout places the messages
widget.

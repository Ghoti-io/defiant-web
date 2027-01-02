#!/bin/sh
#
# SPDX-License-Identifier: LGPL-3.0-only
#
# Show that each planted defect in the views pages turns its test red, by name
# (web content admin story 5).
#
# The gate is ViewsAdmin.* (a type defined by the test and named nowhere in the
# library, through the real server), and for the server's subject keys and its
# building of the saved language copies, Copies.* as well. Each plant is an exact text edit to a
# scratch copy of this library; nothing is planted in the library. The control
# comes first: the unpatched copy must pass, or a red result below would be a
# broken build, not a caught defect.
#
# Usage: check-views-admin.sh <make> <build-dir> [make args]

set -u

. "$(dirname "$0")/plant-load.sh"
PLANT_TAG=check-views-admin
PLANT_RUN_FILTER='*'
PLANT_TREE_DIRS='src include tests tools pkgconfig documentation examples app'

plant_hook_control() { # exe filter
  plant_say "check-views-admin: control passes (ViewsAdmin on the unpatched copy)"
}

plant_hook_caught() { # name expect log
  printf 'check-views-admin: %s: planted defect turned %s red (%s)\n' "$1" "$2" "$PLANT_NEED_TEXT"
}

plant_hook_done() {
  printf 'check-views-admin: every planted defect turned its named test red\n'
}

plant_setup "$@"
plant_control 'testViews' '*'
plant_control 'testLanguage' '*'

V=src/views.c
T_WHO='ViewsAdmin.WhoMayEditViewsDecidesWhatIsThereAndAnAreaWithoutItSeesNothing'
T_HOSTILE='ViewsAdmin.AHostileValueIsInertInThePageThePreviewTheListAndTheFormats'
T_PAGE='ViewsAdmin.APagePagesAndADeleteNeedsItsNameTypedAndAFreshForm'
T_REFUSE='ViewsAdmin.ARefusedSaveShowsTheCoresReasonAndGivesWhatWasTypedBack'
T_GONE='ViewsAdmin.EveryReasonAViewIsNotThereIsOneAnswer'
T_BUDGET='ViewsAdmin.AViewOverItsBudgetIsRefusedWithItsReasonAndOnlyToOneWhoMayRunIt'
T_FILE='ViewsAdmin.AFileIsWrittenOnlyForAnExportGrantAndAPreviewShowsItAsATable'
T_QUERY='ViewsAdmin.AQueryThatCannotBeReadWholeIsNotFound'
T_AS='ViewsAdmin.APreviewRunsAsTheEditorAndSaysWhyABrokenViewDoesNotRun'

# The route's own check, which is the permission, is not asked.
PLANT_NEED_TEXT='NotThere(Get("/admin/views", reader))'
plant route-check-skipped $V testViews "$T_WHO" \
  '  if (!gdefweb_nav_follows(routes, request, VIEWS_BASE, "core.admin-views") ||
      !gdefweb_views_path(path)) {' \
  '  if (routes == NULL || !gdefweb_views_path(path)) {'

# What the template drew is put on the admin page as its own markup.
PLANT_NEED_TEXT='escaped in the frame'
plant preview-not-escaped $V testViews "$T_HOSTILE" \
  '                 page_esc(page, run->body, run->body_len) != 0 ||' \
  '                 page_add(page, run->body, run->body_len) != 0 ||'

# The preview's frame lets what it holds act.
PLANT_NEED_TEXT='iframe class'
plant preview-not-sandboxed $V testViews "$T_HOSTILE" \
  'title=\"Preview\" sandbox "' \
  'title=\"Preview\" "'

# The preview runs as the system, not as the editor.
PLANT_NEED_TEXT='0 rows match'
plant preview-as-the-system $V testViews "$T_AS" \
  '  rc = gdefcore_viewrun_def(c->catalog, c->request, def, &options, &run);' \
  '  rc = gdefcore_viewrun_def(c->catalog, NULL, def, &options, &run);'

# The preview writes the view's file, which takes an export grant.
PLANT_NEED_TEXT='=1+1'
plant preview-not-as-a-page $V testViews "$T_FILE" \
  '  options.as_page = 1;' \
  '  options.as_page = 0;'

# A view that is not there answers as one over its budget does.
PLANT_NEED_TEXT='missing.status'
plant not-found-as-refused $V testViews "$T_GONE" \
  '      result = view_not_found(out);
    } else if' \
  '      result = view_not_found(out);
      out->status = 422;
    } else if'

# A visitor's query sets the row budget.
PLANT_NEED_TEXT='row_budget=1'
plant budget-from-the-query $V testViews "$T_BUDGET" \
  '  options.page = q->page;' \
  '  options.page = q->page;
  options.row_budget = query != NULL && strstr(query, "row_budget=") != NULL ? 1 : 0;'

# An argument too long to read is left out, which widens what is listed.
PLANT_NEED_TEXT='narrow?c=aaaa'
plant over-long-argument-dropped $V testViews "$T_QUERY" \
  '                           &value_len) != 0)) {
      return -1;
    }' \
  '                           &value_len) != 0)) {
      p += seg + (amp != NULL);
      continue;
    }'

# A CSV is sent with no name to save it under.
PLANT_NEED_TEXT='Content-Disposition'
plant disposition-dropped src/server.c testViews "$T_FILE" \
  '      pub.csp = policy;
      pub.nosniff = 1;
      pub.disposition = page.disposition[0] != '"'"'\0'"'"' ? page.disposition : NULL;' \
  '      pub.csp = policy;
      pub.nosniff = 1;
      pub.disposition = NULL;'

# A CSV or a JSON may be sniffed as a page.
PLANT_NEED_TEXT='X-Content-Type-Options'
plant formats-sniffable src/server.c testViews "$T_FILE" \
  '      pub.csp = policy;
      pub.nosniff = 1;
      pub.disposition' \
  '      pub.csp = policy;
      pub.nosniff = 0;
      pub.disposition'

# The core's reason for a refusal is not shown.
PLANT_NEED_TEXT='Not saved: '
plant reason-dropped $V testViews "$T_REFUSE" \
  '    if (reason != NULL &&
        (page_str(&page, "<p class=\"notice\" role=\"alert\">Not saved: ") != 0 ||' \
  '    if (0 &&
        (page_str(&page, "<p class=\"notice\" role=\"alert\">Not saved: ") != 0 ||'

# A new form may replace a view that is there.
PLANT_NEED_TEXT='a view of that name exists already'
plant new-replaces-existing $V testViews "$T_REFUSE" \
  '  } else if (entity[0] == '"'"'\0'"'"' && view_entity(c, gdefweb_viewform_name(d), own)) {' \
  '  } else if (0 && view_entity(c, gdefweb_viewform_name(d), own)) {'

# A delete does not need the name typed.
PLANT_NEED_TEXT='Nothing was changed'
plant delete-without-the-name $V testViews "$T_PAGE" \
  '  if (unfit || strcmp(typed, name) != 0) {' \
  '  if (0) {'

# A delete form drawn before a save is still good.
PLANT_NEED_TEXT='out of date'
plant delete-stale-accepted $V testViews "$T_PAGE" \
  '      strncmp(target, entity, GDEFCORE_PUBLIC_ID_LEN) != 0 ||
      !base_matches(c->catalog, entity, base)) {
    return form_page(c, NULL, entity, name, def, NULL, NULL,' \
  '      strncmp(target, entity, GDEFCORE_PUBLIC_ID_LEN) != 0) {
    return form_page(c, NULL, entity, name, def, NULL, NULL,'

# The page asked for is not the page given.
PLANT_NEED_TEXT='the one row left'
plant public-page-ignored $V testViews "$T_PAGE" \
  '  options.page = q->page;' \
  '  options.page = 1;'

# The content form drops the core's words for a refused save.
PLANT_NEED_TEXT='lines.sku'
plant content-refusal-dropped src/content.c testViews 'ViewsAdmin.TheContentFormShowsTheCoresRefusalOfANestedFieldByItsPath' \
  '        if (why != NULL && why_n > 0) {
          snprintf(c->reason, sizeof c->reason, "%.*s", (int)why_n, why);' \
  '        if (0) {
          snprintf(c->reason, sizeof c->reason, "%.*s", (int)why_n, why);'

T_PERSONAL='ViewsAdmin.APersonalValueShowsToWhoMayReadItAndIsGoneOnceErased'
T_COPIES='Copies.TheHostBuildsTheCopiesAndTheAnswersDoNotChange'
T_PASSED='Copies.ATenantInMaintenanceIsPassedOverAndTheOtherStillServed'

# A request's catalog is given no subject keys.
PLANT_NEED_TEXT='Has(shown.body'
plant subjects-not-bound src/server.c testViews "$T_PERSONAL" \
  '    gdefcore_catalog_bind_subjects(catalog, subjects);' \
  '    (void)subjects;'

# A request's catalog is given another tenant's subject keys.
PLANT_NEED_TEXT='Has(shown.body'
plant another-tenants-subjects src/server.c testViews "$T_PERSONAL" \
  '    const GDEFCORE_Result opened = gdefcore_inst_tenant_subjects(server->inst,
        id, strlen(id), &subjects);' \
  '    char whose[GDEFCORE_PUBLIC_ID_LEN + 1] = "";
    (void)gdefcore_inst_default(server->inst, whose);
    const GDEFCORE_Result opened = gdefcore_inst_tenant_subjects(server->inst,
        whose, strlen(whose), &subjects);'

# The host never runs the copy build.
PLANT_NEED_TEXT='kReady'
plant copies-never-run src/server.c testLanguage "$T_COPIES" \
  '    rc = gdefcore_language_copies_run(catalog, 0, out_left);' \
  '    rc = GDEFCORE_OK;'

# The copy build runs for a tenant waiting for its migration.
PLANT_NEED_TEXT='kPending'
plant maintenance-not-passed-over src/server.c testLanguage "$T_PASSED" \
  '  if (rc == GDEFCORE_ERR_MAINTENANCE || rc == GDEFCORE_ERR_UNSUPPORTED) {
    *out_served = 0;
    rc = GDEFCORE_OK;
  } else if (rc == GDEFCORE_OK) {' \
  '  if (rc == GDEFCORE_ERR_MAINTENANCE) {
    rc = GDEFCORE_OK;
  }
  if (rc == GDEFCORE_OK) {'

# Every turn is the first tenant's.
PLANT_NEED_TEXT='kReady'
plant round-robin-stuck src/server.c testLanguage "$T_COPIES" \
  '    server->maintain_next = at + 1;' \
  '    server->maintain_next = at;'

# The preview runs the published revision, not what the form edits.
PLANT_NEED_TEXT='rows match'
plant preview-of-the-published $V testViews \
  'ViewsAdmin.APreviewRunsWhatIsBeingEditedAndADraftIsPublishedBySavingIt' \
  '  rc = gdefcore_viewrun_def(c->catalog, c->request, def, &options, &run);' \
  '  rc = gdefcore_viewrun(c->catalog, c->request, def->name, def->name_len, &options, &run);'

# A view that no longer resolves cannot be changed here.
PLANT_NEED_TEXT='fieldset disabled'
plant broken-view-read-only $V testViews \
  'ViewsAdmin.AViewThatNoLongerRunsIsRepairedFromTheForm' \
  '    same = gdefcore_viewdef_same(def, built);' \
  '    same = 0;'

# The copies of a drawn body are given back as they are.
PLANT_NEED_TEXT='looking.left'
plant bodies-not-wiped src/server.c testViews \
  'ViewsAdmin.NoDrawnBodyIsLeftInMemoryTheServerGivesBack' \
  '  GDEFWEB_Allocator wiping = gcu_allocator_wiping_over(server->alloc);
  char peer_addr[80];' \
  '  GDEFWEB_Allocator wiping = *server->alloc;
  char peer_addr[80];'

# Maintenance runs in the middle of a request.
PLANT_NEED_TEXT='kPending'
plant maintenance-while-serving src/server.c testLanguage \
  'Copies.NoWorkIsDoneWhileARequestIsWaiting' \
  '  if (server->serving) {
    *out_remaining = 1;' \
  '  if (server->serving && server->inst == NULL) {
    *out_remaining = 1;'

# ---- the form's rows ------------------------------------------------------

F=src/viewform.c
T_ROUND='ViewsAdmin.WhatCodeCanBuildTheFormHoldsAndSavesUnchanged'
T_BUTTON='ViewsAdmin.ARowButtonSavesNothingAndKeepsTheBaseRevision'
T_ROWS='ViewsAdmin.RowsAreAddedRemovedAndMovedInOrder'
T_POST='ViewsAdmin.APostTheFormHasNoPlaceForIsRefused'

# One member the form holds is not in what it builds.
PLANT_NEED_TEXT='is read-only'
plant filter-optional-dropped $F testViews "$T_ROUND" \
  '    out->optional = f->filter[i].optional;' \
  '    out->optional = 0;'
PLANT_NEED_TEXT='is read-only'
plant sort-label-dropped $F testViews "$T_ROUND" \
  '    member(&out->label, &out->label_len, f->sort[i].label);' \
  '    member(&out->label, &out->label_len, f->sort[i].name);'
PLANT_NEED_TEXT='is read-only'
plant second-sort-dropped $F testViews "$T_ROUND" \
  '  def->sort_count = f->count[G_SORT];' \
  '  def->sort_count = f->count[G_SORT] > 1 ? 1 : f->count[G_SORT];'
PLANT_NEED_TEXT='is read-only'
plant key-descending-dropped $F testViews "$T_ROUND" \
  '      key->descending = f->sort[i].key[k].descending;' \
  '      key->descending = 0;'

# The guard is skipped, and what the form dropped is saved.
PLANT_NEED_TEXT='Stored(name)'
plantm dropped-and-not-compared testViews "$T_ROUND" \
  $V '    same = stored_n == again_n && memcmp(stored, again, stored_n) == 0;' \
  '    same = 1;' \
  $F '    out->optional = f->filter[i].optional;' \
  '    out->optional = 0;'

# A row button stores what is on the form.
PLANT_NEED_TEXT='added.status'
plant row-button-saves $V testViews "$T_BUTTON" \
  '  const int save = strcmp(action, "save") == 0;' \
  '  const int save = strcmp(action, "save") == 0 || (entity[0] != '"'"'\0'"'"' && action[0] != '"'"'\0'"'"');'

# A row button's redraw is signed again, with the revision of now.
PLANT_NEED_TEXT='changed while you were editing'
plant row-button-re-signs $V testViews "$T_BUTTON" \
  'stored, valid ? token : NULL,' \
  'stored, valid && save ? token : NULL,'

# So is a refusal's.
PLANT_NEED_TEXT='changed while you were editing'
plant refusal-re-signs $V testViews "$T_BUTTON" \
  'stored, valid ? token : NULL,' \
  'stored, valid && reason == NULL && notice == NULL ? token : NULL,'

# The rows are read up to the first missing index.
PLANT_NEED_TEXT='col1_field'
plant stops-at-a-missing-row $F testViews "$T_POST" \
  '    const int state = row_state(f, g, i);' \
  '    const int state = row_state(f, g, i);
    if (state == ROW_ABSENT) {
      break;
    }'

# A posted name the form does not have is passed over.
PLANT_NEED_TEXT='&published=1'
plant unknown-name-ignored $F testViews "$T_POST" \
  '    *refused = why;' \
  '    *refused = why == kNoPlace ? NULL : why;'

# A row past its cap is passed over.
PLANT_NEED_TEXT='&col64_field'
plant past-cap-ignored $F testViews "$T_POST" \
  '  if (i >= kGroupCap[g]) {
    return kPastCap;' \
  '  if (i >= kGroupCap[g]) {
    slot->kind = K_IGNORED;
    return NULL;'

# A page size that is not a number is read as 0.
PLANT_NEED_TEXT='written in digits'
plant bad-number-read-as-0 $F testViews "$T_REFUSE" \
  '  } else if (!digits(f->limit)) {' \
  '  } else if (f->format > 2 && !digits(f->limit)) {'

# A view's form is held to the size of any other.
PLANT_NEED_TEXT='cap-filters'
plant body-limit-of-a-form src/server.c testViews "$T_ROUND" \
  '            body_cap = kViewsBodyCap;' \
  '            body_cap = kBodyCap;'

# Move up moves the row down.
PLANT_NEED_TEXT='title;notes;course;'
plant move-up-moves-down $F testViews "$T_ROWS" \
  '    row_swap(f, g, moved, moved - 1);' \
  '    row_swap(f, g, moved, moved + 1 < n ? moved + 1 : moved);'

# The CR LF a browser sends is not read as LF.
PLANT_NEED_TEXT='saved.status'
plant line-breaks-not-folded $F testViews "$T_ROUND" \
  '      if (value[i] != '"'"'\r'"'"' || i + 1 >= len || value[i + 1] != '"'"'\n'"'"') {' \
  '      if (len > 0) {'

# ---- named filters and lists -----------------------------------------------

T_NAMED='ViewsAdmin.ANamedFilterTakesARowForEachParameterItDeclares'
T_LIST='ViewsAdmin.ATrimmedAndCappedListShowsWhatItsSettingsSay'

PLANT_NEED_TEXT='is read-only'
plant list-cap-dropped $F testViews "$T_ROUND" \
  '    out->cap = digits(f->list[i].cap) ? strtoull(f->list[i].cap, NULL, 10) : 0;' \
  '    out->cap = 0;'
PLANT_NEED_TEXT='is read-only'
plant list-sort-dropped $F testViews "$T_ROUND" \
  '    out->sort_count = f->list[i].nkey;' \
  '    out->sort_count = 0;'
PLANT_NEED_TEXT='is read-only'
plant trim-dropped $F testViews "$T_ROUND" \
  '    member(&out->trim, &out->trim_len, f->list[i].trim);' \
  '    member(&out->trim, &out->trim_len, NULL);'
PLANT_NEED_TEXT='is read-only'
plant list-optional-dropped $F testViews "$T_ROUND" \
  '    out->optional = f->list[i].optional;' \
  '    out->optional = 0;'
PLANT_NEED_TEXT='is read-only'
plant binding-constant-dropped $F testViews "$T_ROUND" \
  '      member(&b->constant, &b->constant_len, from->constant);' \
  '      member(&b->constant, &b->constant_len, NULL);'

# A list's cap that is not a number is read as 0.
PLANT_NEED_TEXT='written in digits'
plant bad-list-cap-read-as-0 $F testViews "$T_LIST" \
  '    if (!empty(f->list[i].cap) && !digits(f->list[i].cap)) {' \
  '    if (0) {'

# A redraw offers no row for a parameter.
PLANT_NEED_TEXT='filter1_bind0_param'
plant parameters-not-offered $V testViews "$T_NAMED" \
  '    if (d != NULL && gdefweb_viewform_bind(d, c->catalog, 1) != 0) {' \
  '    if (d != NULL && gdefweb_viewform_bind(d, c->catalog, 0) != 0) {'

# An empty binding the filter does not declare stays.
PLANT_NEED_TEXT='filter1_bind1_param'
plant stale-binding-kept $F testViews "$T_NAMED" \
  '    if (empty(b->arg) && empty(b->constant) && !declares(filter, b->param)) {' \
  '    if (0 && !declares(filter, b->param)) {'

# The bindings of a filter no module has are dropped with it.
PLANT_NEED_TEXT='filter1_bind1_param'
plant disabled-module-loses-bindings $F testViews "$T_NAMED" \
  '    if (empty(r->name) || found != NULL) {' \
  '    if (1) {'

# ---- who sees what ---------------------------------------------------------

T_OFF='ViewsAdmin.ChecksOffIsSavedOnlyAfterItsLinesAreShownAndTheNameTyped'
T_LINES='ViewsAdmin.ConfirmationLinesAreShownAsText'
T_PREVIEW_OFF='ViewsAdmin.APreviewWithChecksOffTakesThePermission'

PLANT_NEED_TEXT='is read-only'
plant rule-unchecked-dropped $F testViews "$T_ROUND" \
  '    out->unchecked = f->rule[i].unchecked;' \
  '    out->unchecked = 0;'
PLANT_NEED_TEXT='is read-only'
plant rule-unpublished-dropped $F testViews "$T_ROUND" \
  '    out->unpublished = f->rule[i].unpublished;' \
  '    out->unpublished = 0;'
PLANT_NEED_TEXT='is read-only'
plant unchecked-dropped $F testViews "$T_ROUND" \
  '  def->unchecked = f->unchecked;' \
  '  def->unchecked = 0;'
PLANT_NEED_TEXT='is read-only'
plant action-dropped $F testViews "$T_ROUND" \
  '  def->action_count = f->count[G_ACTION];' \
  '  def->action_count = f->count[G_ACTION] > 1 ? 1 : f->count[G_ACTION];'
PLANT_NEED_TEXT='is read-only'
plant permission-dropped $F testViews "$T_ROUND" \
  '  member(&def->permission, &def->permission_len, f->permission);' \
  '  member(&def->permission, &def->permission_len, NULL);'

# Checks off is applied without the view's name typed.
PLANT_NEED_TEXT='Asks(again)'
plant confirmed-without-the-name $V testViews "$T_OFF" \
  '      if (same_lines && named) {' \
  '      if (same_lines && (named || 1)) {'

# Checks off is applied whatever was shown.
PLANT_NEED_TEXT='Asks(changed)'
plant shown-lines-not-compared $V testViews "$T_OFF" \
  '      if (same_lines && named) {' \
  '      if ((same_lines || 1) && named) {'

# What the core says is put on the page as markup.
PLANT_NEED_TEXT='&lt;site.review:about&gt;'
plant confirmation-not-escaped $V testViews "$T_LINES" \
  '                 page_esc(page, lines, n) != 0 ||
                 page_str(page, "</pre>' \
  '                 page_add(page, lines, n) != 0 ||
                 page_str(page, "</pre>'

# A preview with checks off asks nobody's permission.
PLANT_NEED_TEXT='a preview of it takes'
plant preview-off-not-asked $V testViews "$T_PREVIEW_OFF" \
  '  if (checks_off(def)) {
    int allowed = 0;' \
  '  if (0 && checks_off(def)) {
    int allowed = 0;'

# ---- rename ----------------------------------------------------------------

T_RENAME='ViewsAdmin.ARenameKeepsTheViewAndFreesTheOldName'

# A view is renamed with nothing typed to say so.
PLANT_NEED_TEXT='a rename without the present name'
plant rename-without-the-name $V testViews "$T_RENAME" \
  '    if (reason == NULL && renamed && strcmp(gdefweb_viewform_old_name(d), route_name) != 0) {' \
  '    if (0 && reason == NULL && renamed) {'

# A changed name saves a second view beside the first.
PLANT_NEED_TEXT='the entity the view had'
plant rename-as-a-new-save $V testViews "$T_RENAME" \
  '  r = old_name != NULL ? gdefcore_viewdef_rename(cs, old_name, strlen(old_name), def)' \
  '  r = 0 && old_name != NULL ? gdefcore_viewdef_rename(cs, old_name, strlen(old_name), def)'

# ---- what can be written -----------------------------------------------------

H=src/viewhelp.c
T_HELP='ViewsAdmin.TheHelpOffersWhatAViewOfTheTypeCanBeWrittenWith'
T_EVERY='ViewsAdmin.EveryOfferedPathIsAccepted'

# A governed reference is offered as a way to the records it names.
PLANT_NEED_TEXT='a governed reverse step'
plant help-offers-a-governed-reverse-step $H testViews "$T_HELP" \
  '      if (f->hidden || f->type != GDEFSTOR_FIELD_REFERENCE || f->personal ||' \
  '      if (f->type != GDEFSTOR_FIELD_REFERENCE || f->personal ||'

# A governed field is listed.
PLANT_NEED_TEXT='the paths offered'
plant help-offers-a-governed-field $H testViews "$T_HELP" \
  '    f->hidden = closed_field(name, f->path) || governed(h, name, f->path);' \
  '    f->hidden = closed_field(name, f->path);'

# An account's password is listed.
PLANT_NEED_TEXT='the paths of an account'
plant help-offers-a-closed-field $H testViews "$T_HELP" \
  '    return strcmp(field, "password") == 0 || strcmp(field, "epoch_id") == 0;' \
  '    return strcmp(field, "epoch_id") == 0;'

# A filter the core refuses is offered.
PLANT_NEED_TEXT='the filters offered'
plant help-filter-not-tried $H testViews "$T_HELP" \
  '    if (accepted(h, "@id", &filter, args, in->nparams)) {' \
  '    if (1) {'

# A path through a list is offered as a sort key.
PLANT_NEED_TEXT='refused: '
plant help-sorts-by-a-list $H testViews "$T_EVERY" \
  '  if (through == 0 && !f->personal) {' \
  '  if (!f->personal) {'

# ---- the blog view, built by forms -------------------------------------------

# The editor needs a script after all.
PLANT_NEED_TEXT='an event handler'
plant editor-takes-a-handler $V testViews \
  'ViewsAdmin.TheBlogViewIsBuiltInTheEditorAndItsPageShowsIt' \
  '#define SAVE_BUTTON "<p><button' \
  '#define SAVE_BUTTON "<p onclick=\"s()\"><button'

# A stranger's post is given room for a view.
PLANT_NEED_TEXT='no session'
plant stranger-given-room src/server.c testViews \
  'ViewsAdmin.APostOfAStrangersSizeIsHeldToAForms' \
  '              may_post_large(server, peer_addr, head_req, "/admin/views",
                  "core.admin-views")) {' \
  '              (may_post_large(server, peer_addr, head_req, "/admin/views",
                  "core.admin-views") || 1)) {'

# A post whose token does not check is redrawn with a good one.
PLANT_NEED_TEXT='a redraw that can be saved'
plant bad-token-redrawn $V testViews \
  'ViewsAdmin.ARowButtonSavesNothingAndKeepsTheBaseRevision' \
  '  if (!valid ||' \
  '  if (valid &&'

# A form of a view that is gone is dropped.
PLANT_NEED_TEXT='renamed or deleted'
plant gone-form-dropped $V testViews \
  'ViewsAdmin.AFormOfARenamedViewKeepsWhatWasTypedAndSavesNothing' \
  '      return posted_form ? gone_post(' \
  '      return 0 ? gone_post('

# A token signed for another view is taken.
PLANT_NEED_TEXT='renamed or deleted'
plant another-views-token-taken $V testViews \
  'ViewsAdmin.AFormOfARenamedViewKeepsWhatWasTypedAndSavesNothing' \
  '      strncmp(target, entity[0] != '"'"'\0'"'"' ? entity : principal, GDEFCORE_PUBLIC_ID_LEN) != 0) {' \
  '      0) {'

# A preview draws the stored view over what was typed.
PLANT_NEED_TEXT='Unsaved'
plant preview-drops-the-edits $V testViews \
  'ViewsAdmin.APreviewKeepsWhatIsTypedAndRunsTheSavedView' \
  '    result = form_page(c, d, entity,' \
  '    result = form_page(c, preview ? NULL : d, entity,'

# A ticked list row with no path is dropped.
PLANT_NEED_TEXT='&list0_optional=1'
plant ticked-list-row-dropped $F testViews \
  'ViewsAdmin.ASettingOnARowWithNoPathOrNameIsRefused' \
  '|| !empty(l->trim) || l->optional;' \
  '|| !empty(l->trim);'

# A ticked path rule with no path is dropped.
PLANT_NEED_TEXT='&rule0_unchecked=1'
plant ticked-rule-dropped $F testViews \
  'ViewsAdmin.ASettingOnARowWithNoPathOrNameIsRefused' \
  '    if (g == G_RULE && (f->rule[i].unchecked || f->rule[i].unpublished)) {' \
  '    if (0) {'

# A row with settings and no path is not said.
PLANT_NEED_TEXT='&sort0_key0_desc=1'
plant unnamed-row-not-said $F testViews \
  'ViewsAdmin.ASettingOnARowWithNoPathOrNameIsRefused' \
  '  if (unnamed_row(f) != NULL) {' \
  '  if (0) {'

# The preview permission is asked of views at large.
PLANT_NEED_TEXT='takes the permission'
plant preview-permission-not-of-the-view $V testViews \
  'ViewsAdmin.APreviewPermissionIsJudgedOnTheViewItself' \
  'sizeof GDEFCORE_VIEW_UNCHECKED - 1, kViewType, sizeof kViewType - 1, entity,' \
  'sizeof GDEFCORE_VIEW_UNCHECKED - 1, kViewType, sizeof kViewType - 1, (0 ? entity : NULL),'

# A personal field is offered as a sort key.
PLANT_NEED_TEXT='a personal sort key'
plant help-sorts-by-a-personal-field $H testViews \
  'ViewsAdmin.TheHelpKeepsAPersonalFieldToWhatItMayDo' \
  '  if (through == 0 && !f->personal) {' \
  '  if (through == 0) {'

# Fields the targets do not agree on are offered.
PLANT_NEED_TEXT='a number on the other'
plant help-targets-need-not-agree $H testViews \
  'ViewsAdmin.TheHelpOffersWhatTheTargetsOfAReferenceAgreeOn' \
  '            agreed = !g->hidden && g->type == f->type' \
  '            agreed = !g->hidden && 1'

# A reference to a closed type is followed.
PLANT_NEED_TEXT='a closed type followed'
plant help-follows-a-closed-type $H testViews \
  'ViewsAdmin.TheHelpOffersWhatTheTargetsOfAReferenceAgreeOn' \
  '    if (closed_type(f->targets.at[i])) {' \
  '    if (0) {'

# A step's id is offered over the cap.
PLANT_NEED_TEXT='a path over the cap'
plant help-offers-a-path-over-the-cap $H testViews \
  'ViewsAdmin.TheHelpOffersNoPathOverTheCap' \
  '  char * id = strlen(step) + sizeof ".@id" - 1 <= GDEFCORE_VIEWDEF_MAX_PATH' \
  '  char * id = strlen(step) <= GDEFCORE_VIEWDEF_MAX_PATH'

# ---- value templates of a file view's columns ------------------------------

T_BUILT='ViewsAdmin.ATemplatedColumnIsBuiltInTheEditorAndExported'
T_NEW='TplAdmin.ANewTemplateIsMadeByWhoMayEditItsKindAndUnderAFreeName'
plant_control 'testTpladmin' '*'

PLANT_NEED_TEXT='is read-only'
plant value-template-dropped $F testViews "$T_ROUND" \
  '    member(&out->value_template, &out->value_template_len, f->col[i].value_template);' \
  '    member(&out->value_template, &out->value_template_len, NULL);'
PLANT_NEED_TEXT='is read-only'
plant value-each-dropped $F testViews "$T_ROUND" \
  '    out->value_each = f->col[i].each;' \
  '    out->value_each = 0;'
PLANT_NEED_TEXT='Not saved'
plant ticked-each-row-dropped $F testViews \
  'ViewsAdmin.ATickedColumnRowWithNoPathIsNotDropped' \
  '    if (c->each) {
      return ROW_FILLED;
    }' \
  ''
PLANT_NEED_TEXT='failed.status'
plant template-failure-not-422 $V testViews "$T_BUILT" \
  '               run.refusal == GDEFCORE_VIEWRUN_TEMPLATE_FAILED ||
' \
  ''
PLANT_NEED_TEXT='why.body'
plant file-preview-shows-nothing-of-a-failure $V testViews "$T_BUILT" \
  '             page_esc(page, file.refusal_text, strlen(file.refusal_text)) != 0 ||' \
  '             page_esc(page, file.refusal_text, 0) != 0 ||'
PLANT_NEED_TEXT='escaped in the file preview'
plant file-preview-not-escaped $V testViews "$T_BUILT" \
  '             page_esc(page, file.body, n) != 0' \
  '             page_add(page, file.body, n) != 0'
PLANT_NEED_TEXT='closed.body'
plant file-preview-skipped-when-the-page-fails $V testViews \
  'ViewsAdmin.AFileIsPreviewedWhenItsPageTemplateFails' \
  '  with_file = def->format != GDEFCORE_VIEWDEF_PAGE && !unresolved && rc != GDEFCORE_ERR_OOM &&' \
  '  with_file = def->format != GDEFCORE_VIEWDEF_PAGE && !unresolved && rc == GDEFCORE_OK &&'
PLANT_NEED_TEXT='unsigned'
plant new-template-created-unsigned src/admin.c testTpladmin "$T_NEW" \
  '      gdefcore_form_check(catalog, request, keyring, root, root_len, session, session_len,
          (const char *)raw, raw_n, NULL) != GDEFCORE_OK ||
      token_meta(raw, raw_n, form_id, sizeof form_id, &form_len, target, &base) != 0 ||
      memcmp(target, self, GDEFCORE_PUBLIC_ID_LEN) != 0 ||
      strlen(act == A_SAVE ? "tpl-create" : "tpl-new-check") != form_len ||' \
  '      token_meta(raw, raw_n, form_id, sizeof form_id, &form_len, target, &base) != 0 ||
      memcmp(target, self, GDEFCORE_PUBLIC_ID_LEN) != 0 ||
      strlen(act == A_SAVE ? "tpl-create" : "tpl-new-check") != form_len ||'
PLANT_NEED_TEXT='read-only here'
plant read-only-save-not-refused $V testViews \
  'ViewsAdmin.AViewTheFormCannotHoldIsReadOnlyAndNotSaved' \
  '  } else if (!editable) {' \
  '  } else if (0) {'
PLANT_NEED_TEXT='forbidden'
plantm new-template-saved-without-the-request testTpladmin "$T_NEW" \
  src/admin.c '  gdefcore_changeset_set_request(cs, request);
  rc = gdefcore_entity_save(cs, id, GDEFCORE_PUBLIC_ID_LEN, "en", 2, values, 3);' \
  '  rc = gdefcore_entity_save(cs, id, GDEFCORE_PUBLIC_ID_LEN, "en", 2, values, 3);' \
  src/admin.c '  rc = gdefcore_template_authorize(cs, request);
  if (rc != GDEFCORE_OK) {' \
  '  rc = GDEFCORE_OK;
  if (rc != GDEFCORE_OK) {'
PLANT_NEED_TEXT='value-lower'
plant new-template-over-a-name-in-use src/admin.c testTpladmin "$T_NEW" \
  '  if (found == 0) {
    notice = N_NAME_TAKEN;' \
  '  if (0) {
    notice = N_NAME_TAKEN;'

plant_finish

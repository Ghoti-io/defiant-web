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
 * One listener. HTTP/1.1 in, a tenant page out. The kernel decides the
 * tenant, the session and the page. This file decides the connection.
 */

#define _POSIX_C_SOURCE 200809L

#include <ghoti.io/defiant-web/server.h>
#include <ghoti.io/defiant-core/access.h>
#include <ghoti.io/defiant-core/asset.h>
#include <ghoti.io/defiant-core/account.h>
#include <ghoti.io/defiant-core/entity.h>
#include <ghoti.io/defiant-core/form.h>
#include <ghoti.io/defiant-core/language.h>
#include <ghoti.io/defiant-core/module.h>
#include <ghoti.io/defiant-core/negotiate.h>
#include <ghoti.io/defiant-core/render.h>
#include <ghoti.io/defiant-core/request.h>
#include <ghoti.io/defiant-core/settings.h>
#include <ghoti.io/defiant-core/upload.h>
#include "admin.h"
#include "nav.h"
#include "files.h"
#include "views.h"
#include <ghoti.io/cutil/fiber.h>
#include <ghoti.io/http/parser.h>
#include <ghoti.io/http/writer.h>

#include <stdio.h>
#include <string.h>
#include <time.h>

#define kAttempts 64
#define kAttemptKey 512
#define kBodyCap (64u * 1024u)
/* The most a posted view form holds: every text of a view at the core's caps,
 * encoded, is far over a form's. */
#define kViewsBodyCap (4u * 1024u * 1024u)
/* Room for a file's form besides the file (files.c). */
#define kUploadRoom (16u * 1024u)
#define kStack (1024u * 1024u)
#define kSessionLife ((uint64_t)24 * 60 * 60)

static const char kFixed[] = "Not found\n";
static const char kActive[] = "active";

struct Attempt {
  char key[kAttemptKey];
  size_t key_len;
  int fails;
  uint64_t until_ms;
  int used;
};

struct GDEFWEB_Server {
  const GDEFWEB_Allocator * alloc;
  GCU_Loop * loop;
  GCU_Socket * listener;
  GCU_Socket_Address local;
  char * listen;
  size_t listen_len;
  char * proxies;
  size_t proxies_len;
  char * site_hosts;
  size_t site_hosts_len;
  GDEFCORE_Inst * inst;
  GDEFCORE_Host * host;
  uint8_t root[GDEFCORE_ACCOUNT_ROOT_LEN];
  int has_root;
  GDEFWEB_Cookie_SameSite same_site;
  GDEFWEB_Cookie_Transport transport;
  GCU_Fiber * fiber;
  GCU_Loop_Op op;
  struct Attempt attempts[kAttempts];
  int done;
  int serving;
  /* gdefweb_server_maintain(): the tenant whose turn is next, and how many
   * turns in a row have had nothing left to do. */
  size_t maintain_next;
  size_t maintain_quiet;
};

/* A header as a language method may ask for it: all of its lines in one. */
struct InField {
  char * name;
  char * value;
};

struct InReq {
  char * method;
  char * path;
  char * host;
  char * xhost;
  char * xfor;
  char * cookie;
  char * origin;
  char * ctype;
  char * query;
  char * inm;
  /* Every header but those that carry credentials. */
  struct InField * fields;
  size_t nfields;
  char * body;
  size_t body_len;
};

static void wipe(void * p, size_t n) {
  volatile unsigned char * b = (volatile unsigned char *)p;
  size_t i;
  for (i = 0; i < n; i++) {
    b[i] = 0;
  }
}

static void * mem_alloc(const GDEFWEB_Allocator * alloc, size_t n) {
  return alloc->malloc_fn(alloc->ctx, n == 0 ? 1 : n);
}

static void mem_free(const GDEFWEB_Allocator * alloc, void * p) {
  if (p != NULL) {
    alloc->free_fn(alloc->ctx, p);
  }
}

static char * dup_n(const GDEFWEB_Allocator * alloc, const char * s, size_t n) {
  char * out = (char *)mem_alloc(alloc, n + 1);
  if (out == NULL) {
    return NULL;
  }
  if (n > 0 && s != NULL) {
    memcpy(out, s, n);
  }
  out[n] = '\0';
  return out;
}

static uint64_t now_ms(void) {
  struct timespec ts;
  if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
    return 0;
  }
  return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static int setting(const GDEFCORE_Inst_Config * config, const char * name,
    const char ** out, size_t * out_len) {
  const char * source = NULL;
  return gdefcore_inst_config_setting(config, name, strlen(name), out, out_len,
      &source) == GDEFCORE_OK;
}

static int parse_listen(const char * text, size_t n, GCU_Socket_Address * out);
static int site_hosts_valid(const char * list, size_t list_len);

void gdefweb_server_options_default(GDEFWEB_Server_Options * out) {
  if (out == NULL) {
    return;
  }
  memset(out, 0, sizeof *out);
  out->size = sizeof *out;
  out->same_site = GDEFWEB_COOKIE_SAME_SITE_STRICT;
  out->transport = GDEFWEB_COOKIE_TRANSPORT_SECURE;
}

/* Whether the address is one only this machine can reach: 127.0.0.0/8 or ::1.
 * An IPv4-mapped IPv6 address is not accepted; name 127.x.x.x. */
static int address_is_loopback(const GCU_Socket_Address * addr) {
  size_t i;
  if (addr->family == GCU_SOCKET_IPV4) {
    return addr->bytes[0] == 127u;
  }
  if (addr->family == GCU_SOCKET_IPV6) {
    for (i = 0; i < 15; i++) {
      if (addr->bytes[i] != 0u) {
        return 0;
      }
    }
    return addr->bytes[15] == 1u;
  }
  return 0;
}

/* Whether the listener is a loopback address. A listener that binds nothing, or
 * one that does not parse, is not. */
static int listen_is_loopback(const char * listen, size_t listen_len) {
  GCU_Socket_Address addr;
  if (listen_len == 0 || !parse_listen(listen, listen_len, &addr)) {
    return 0;
  }
  return address_is_loopback(&addr);
}

GDEFWEB_Result gdefweb_server_create(const GDEFCORE_Inst_Config * config,
    const GDEFWEB_Server_Options * options, const GDEFWEB_Allocator * allocator,
    GDEFWEB_Server ** out) {
  const char * listen = NULL;
  const char * proxies = NULL;
  const char * site_hosts = NULL;
  size_t listen_len = 0;
  size_t proxies_len = 0;
  size_t site_hosts_len = 0;
  GDEFWEB_Server_Options chosen;
  GDEFWEB_Server * server;
  if (config == NULL || out == NULL) {
    return GDEFWEB_ERR_INVALID;
  }
  gdefweb_server_options_default(&chosen);
  if (options != NULL) {
    if (options->size != sizeof *options ||
        (options->same_site != GDEFWEB_COOKIE_SAME_SITE_STRICT &&
            options->same_site != GDEFWEB_COOKIE_SAME_SITE_LAX) ||
        (options->transport != GDEFWEB_COOKIE_TRANSPORT_SECURE &&
            options->transport != GDEFWEB_COOKIE_TRANSPORT_PLAIN_LOOPBACK)) {
      return GDEFWEB_ERR_INVALID;
    }
    chosen = *options;
  }
  if (!setting(config, "DEFIANT_LISTEN", &listen, &listen_len) ||
      !setting(config, "DEFIANT_TRUSTED_PROXIES", &proxies, &proxies_len) ||
      !setting(config, "DEFIANT_SITE_HOSTS", &site_hosts, &site_hosts_len) ||
      !site_hosts_valid(site_hosts, site_hosts_len)) {
    return GDEFWEB_ERR_INVALID;
  }
  /* A cookie that may travel over plain HTTP is for a listener only this machine
   * can reach. Anything else, and a server with no listener to judge by, is
   * refused here and not later, so no server exists to serve it. */
  if (chosen.transport == GDEFWEB_COOKIE_TRANSPORT_PLAIN_LOOPBACK &&
      !listen_is_loopback(listen, listen_len)) {
    return GDEFWEB_ERR_INSECURE;
  }
  allocator = allocator == NULL ? gdefweb_allocator_default() : allocator;
  server = (GDEFWEB_Server *)mem_alloc(allocator, sizeof *server);
  if (server == NULL) {
    return GDEFWEB_ERR_OOM;
  }
  memset(server, 0, sizeof *server);
  server->alloc = allocator;
  server->same_site = chosen.same_site;
  server->transport = chosen.transport;
  server->listen = dup_n(allocator, listen, listen_len);
  server->proxies = dup_n(allocator, proxies, proxies_len);
  server->listen_len = listen_len;
  server->proxies_len = proxies_len;
  server->site_hosts = dup_n(allocator, site_hosts, site_hosts_len);
  server->site_hosts_len = site_hosts_len;
  if (server->listen == NULL || server->proxies == NULL ||
      server->site_hosts == NULL ||
      gcu_loop_create(&server->loop, NULL) != GCU_LOOP_OK) {
    gdefweb_server_destroy(server);
    return GDEFWEB_ERR_OOM;
  }
  *out = server;
  return GDEFWEB_OK;
}

void gdefweb_server_destroy(GDEFWEB_Server * server) {
  if (server == NULL) {
    return;
  }
  /* Cancel a parked accept first. The fiber runs to completion on that
   * cancellation, and only then is it safe to free. */
  if (server->loop != NULL) {
    gcu_loop_destroy(server->loop);
    server->loop = NULL;
  }
  if (server->fiber != NULL) {
    gcu_fiber_destroy(server->fiber);
    server->fiber = NULL;
  }
  if (server->listener != NULL) {
    gcu_socket_close(server->listener);
    server->listener = NULL;
  }
  wipe(server->root, sizeof server->root);
  wipe(server->attempts, sizeof server->attempts);
  mem_free(server->alloc, server->listen);
  mem_free(server->alloc, server->proxies);
  mem_free(server->alloc, server->site_hosts);
  mem_free(server->alloc, server);
}

GDEFWEB_Result gdefweb_server_set_inst(GDEFWEB_Server * server,
    GDEFCORE_Inst * inst, const uint8_t * root, size_t root_len) {
  if (server == NULL) {
    return GDEFWEB_ERR_INVALID;
  }
  if (inst == NULL) {
    server->inst = NULL;
    server->has_root = 0;
    wipe(server->root, sizeof server->root);
    return GDEFWEB_OK;
  }
  if (root == NULL || root_len != GDEFCORE_ACCOUNT_ROOT_LEN) {
    return GDEFWEB_ERR_INVALID;
  }
  memcpy(server->root, root, GDEFCORE_ACCOUNT_ROOT_LEN);
  server->has_root = 1;
  server->inst = inst;
  server->maintain_next = 0;
  server->maintain_quiet = 0;
  return GDEFWEB_OK;
}

GDEFWEB_Result gdefweb_server_set_host(GDEFWEB_Server * server,
    GDEFCORE_Host * host) {
  if (server == NULL) {
    return GDEFWEB_ERR_INVALID;
  }
  server->host = host;
  return GDEFWEB_OK;
}

static int parse_listen(const char * text, size_t n, GCU_Socket_Address * out) {
  char buf[128];
  char host[128];
  unsigned port = 0;
  size_t host_len = 0;
  size_t i;
  if (n == 0 || n >= sizeof buf) {
    return 0;
  }
  memcpy(buf, text, n);
  buf[n] = '\0';
  if (buf[0] == '[') {
    char * end = strchr(buf, ']');
    if (end == NULL || end[1] != ':' || end == buf + 1) {
      return 0;
    }
    host_len = (size_t)(end - (buf + 1));
    if (host_len >= sizeof host) {
      return 0;
    }
    memcpy(host, buf + 1, host_len);
    host[host_len] = '\0';
    for (i = (size_t)(end + 2 - buf); buf[i] != '\0'; i++) {
      if (buf[i] < '0' || buf[i] > '9') {
        return 0;
      }
      port = port * 10u + (unsigned)(buf[i] - '0');
      if (port > 65535u) {
        return 0;
      }
    }
  } else {
    char * colon = strrchr(buf, ':');
    if (colon == NULL || colon == buf || colon[1] == '\0') {
      return 0;
    }
    host_len = (size_t)(colon - buf);
    if (host_len >= sizeof host) {
      return 0;
    }
    memcpy(host, buf, host_len);
    host[host_len] = '\0';
    for (i = 1; colon[i] != '\0'; i++) {
      if (colon[i] < '0' || colon[i] > '9') {
        return 0;
      }
      port = port * 10u + (unsigned)(colon[i] - '0');
      if (port > 65535u) {
        return 0;
      }
    }
  }
  return gcu_socket_address_parse(out, host, (uint16_t)port) == GCU_SOCKET_OK;
}

GDEFWEB_Result gdefweb_server_listen(GDEFWEB_Server * server) {
  GCU_Socket_Address addr;
  GCU_Socket * socket = NULL;
  GCU_Socket_Family family;
  if (server == NULL) {
    return GDEFWEB_ERR_INVALID;
  }
  if (server->listener != NULL) {
    if (gcu_socket_close(server->listener) != GCU_SOCKET_OK) {
      return GDEFWEB_ERR_BUSY;
    }
    server->listener = NULL;
  }
  memset(&server->local, 0, sizeof server->local);
  if (server->listen_len == 0) {
    return GDEFWEB_OK;
  }
  if (!parse_listen(server->listen, server->listen_len, &addr)) {
    return GDEFWEB_ERR_INVALID;
  }
  family = addr.family;
  if (gcu_socket_create(&socket, family, GCU_SOCKET_STREAM, NULL) !=
          GCU_SOCKET_OK ||
      gcu_socket_set_option(socket, GCU_SOCKET_OPT_REUSE_ADDRESS, 1) !=
          GCU_SOCKET_OK ||
      gcu_socket_bind(socket, &addr) != GCU_SOCKET_OK ||
      gcu_socket_listen(socket, 16) != GCU_SOCKET_OK ||
      gcu_socket_local_address(socket, &server->local) != GCU_SOCKET_OK) {
    gcu_socket_close(socket);
    return GDEFWEB_ERR_IO;
  }
  server->listener = socket;
  return GDEFWEB_OK;
}

int gdefweb_server_accepting(const GDEFWEB_Server * server) {
  return server != NULL && server->listener != NULL;
}

GDEFWEB_Result gdefweb_server_local(const GDEFWEB_Server * server,
    GCU_Socket_Address * out) {
  if (server == NULL || out == NULL || server->listener == NULL) {
    return GDEFWEB_ERR_INVALID;
  }
  *out = server->local;
  return GDEFWEB_OK;
}

GCU_Loop * gdefweb_server_loop(GDEFWEB_Server * server) {
  return server == NULL ? NULL : server->loop;
}

int gdefweb_server_serving(const GDEFWEB_Server * server) {
  return server != NULL && server->serving;
}

int gdefweb_server_done(const GDEFWEB_Server * server) {
  return server != NULL && server->done;
}

static void host_key(const char * in, size_t n, const char ** out, size_t * out_n) {
  size_t i;
  int colons = 0;
  size_t colon = 0;
  int digits = 1;
  if (n >= 2 && in[0] == '[') {
    for (i = 1; i < n; i++) {
      if (in[i] == ']') {
        *out = in + 1;
        *out_n = i - 1;
        return;
      }
    }
  }
  for (i = 0; i < n; i++) {
    if (in[i] == ':') {
      colons += 1;
      colon = i;
    }
  }
  if (colons == 1 && colon + 1 < n) {
    for (i = colon + 1; i < n; i++) {
      if (in[i] < '0' || in[i] > '9') {
        digits = 0;
      }
    }
    if (digits) {
      *out = in;
      *out_n = colon;
      return;
    }
  }
  *out = in;
  *out_n = n;
}

static void peer_text(const GCU_Socket_Address * addr, char * out, size_t cap) {
  if (addr->family == GCU_SOCKET_IPV4) {
    snprintf(out, cap, "%u.%u.%u.%u", addr->bytes[0], addr->bytes[1],
        addr->bytes[2], addr->bytes[3]);
    return;
  }
  snprintf(out, cap, "%02x%02x:%02x%02x:%02x%02x:%02x%02x:%02x%02x:%02x%02x:"
      "%02x%02x:%02x%02x",
      addr->bytes[0], addr->bytes[1], addr->bytes[2], addr->bytes[3],
      addr->bytes[4], addr->bytes[5], addr->bytes[6], addr->bytes[7],
      addr->bytes[8], addr->bytes[9], addr->bytes[10], addr->bytes[11],
      addr->bytes[12], addr->bytes[13], addr->bytes[14], addr->bytes[15]);
}

static void truncate_addr(const char * in, char * out, size_t cap) {
  unsigned a = 0;
  unsigned b = 0;
  unsigned c = 0;
  unsigned d = 0;
  char tail = 0;
  size_t n;
  size_t keep;
  if (in != NULL && sscanf(in, "%u.%u.%u.%u%c", &a, &b, &c, &d, &tail) == 4 &&
      a < 256u && b < 256u && c < 256u && d < 256u) {
    snprintf(out, cap, "%u.%u.0.0", a, b);
    return;
  }
  n = in == NULL ? 0 : strlen(in);
  keep = n / 2;
  if (keep >= cap) {
    keep = cap - 1;
  }
  if (keep > 0) {
    memcpy(out, in, keep);
  }
  out[keep] = '\0';
}

static int listed(const char * list, size_t list_len, const char * peer) {
  size_t plen;
  size_t i = 0;
  if (list == NULL || peer == NULL) {
    return 0;
  }
  plen = strlen(peer);
  if (plen == 0) {
    return 0;
  }
  while (i < list_len) {
    size_t start;
    size_t end;
    while (i < list_len &&
        (list[i] == ' ' || list[i] == '\t' || list[i] == ',')) {
      i += 1;
    }
    start = i;
    while (i < list_len && list[i] != ',') {
      i += 1;
    }
    end = i;
    while (end > start && (list[end - 1] == ' ' || list[end - 1] == '\t')) {
      end -= 1;
    }
    if (end - start == plen && memcmp(list + start, peer, plen) == 0) {
      return 1;
    }
  }
  return 0;
}

static void first_item(const char * in, char * out, size_t cap) {
  size_t i = 0;
  size_t o = 0;
  if (in == NULL) {
    out[0] = '\0';
    return;
  }
  while (in[i] == ' ' || in[i] == '\t') {
    i += 1;
  }
  while (in[i] != '\0' && in[i] != ',' && o + 1 < cap) {
    out[o++] = in[i++];
  }
  while (o > 0 && (out[o - 1] == ' ' || out[o - 1] == '\t')) {
    o -= 1;
  }
  out[o] = '\0';
}

static int span_eq(const char * a, size_t an, const char * b) {
  size_t bn = strlen(b);
  return an == bn && (an == 0 || memcmp(a, b, an) == 0);
}

static int ascii_eq(const char * a, const char * b, size_t n) {
  size_t i;
  for (i = 0; i < n; i++) {
    unsigned char ca = (unsigned char)a[i];
    unsigned char cb = (unsigned char)b[i];
    if (ca >= 'A' && ca <= 'Z') {
      ca = (unsigned char)(ca - 'A' + 'a');
    }
    if (cb >= 'A' && cb <= 'Z') {
      cb = (unsigned char)(cb - 'A' + 'a');
    }
    if (ca != cb) {
      return 0;
    }
  }
  return 1;
}

/* The next name in a comma-separated list, without its blanks. Returns 0 when
 * the list is done; an empty item is skipped. */
static int next_name(const char * list, size_t len, size_t * at,
    const char ** name, size_t * name_len) {
  while (*at < len) {
    size_t start;
    size_t end;
    while (*at < len &&
        (list[*at] == ' ' || list[*at] == '\t' || list[*at] == ',')) {
      *at += 1;
    }
    start = *at;
    while (*at < len && list[*at] != ',') {
      *at += 1;
    }
    end = *at;
    while (end > start && (list[end - 1] == ' ' || list[end - 1] == '\t')) {
      end -= 1;
    }
    if (end > start) {
      *name = list + start;
      *name_len = end - start;
      return 1;
    }
  }
  return 0;
}

/* A numeric address written as a Host header writes it, without brackets. */
static int parse_address(const char * text, size_t n, GCU_Socket_Address * out) {
  char buf[128];
  if (n == 0 || n >= sizeof buf || memchr(text, '\0', n) != NULL) {
    return 0;
  }
  memcpy(buf, text, n);
  buf[n] = '\0';
  return gcu_socket_address_parse(out, buf, 0) == GCU_SOCKET_OK;
}

/* Every configured name is a host name or a bare IPv6 address. A port, a
 * scheme or a path would never match a request, so it is refused here. */
static int site_hosts_valid(const char * list, size_t list_len) {
  size_t at = 0;
  const char * name = NULL;
  size_t n = 0;
  while (next_name(list, list_len, &at, &name, &n)) {
    size_t i;
    GCU_Socket_Address addr;
    if (n > 253) {
      return 0;
    }
    if (memchr(name, ':', n) != NULL) {
      if (!parse_address(name, n, &addr) || addr.family != GCU_SOCKET_IPV6) {
        return 0;
      }
      continue;
    }
    for (i = 0; i < n; i++) {
      char c = name[i];
      if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_')) {
        return 0;
      }
    }
  }
  return 1;
}

/* Whether a host that names no tenant is one the default tenant answers to: a
 * configured name, the address the listener is bound to in any spelling of it,
 * or `localhost` when that address is a loopback one. None of the three is a
 * name an outside party can point at this server. */
static int default_site_host(const GDEFWEB_Server * server, const char * host,
    size_t n) {
  size_t at = 0;
  const char * name = NULL;
  size_t name_len = 0;
  GCU_Socket_Address addr;
  if (server->listener == NULL || host == NULL) {
    return 0;
  }
  if (n > 0 && host[n - 1] == '.') {
    n -= 1; /* the same name, written out to the root */
  }
  while (next_name(server->site_hosts, server->site_hosts_len, &at, &name,
      &name_len)) {
    if (n == name_len && ascii_eq(host, name, n)) {
      return 1;
    }
  }
  if (parse_address(host, n, &addr)) {
    size_t bytes = addr.family == GCU_SOCKET_IPV4 ? 4 : 16;
    return addr.family == server->local.family &&
        memcmp(addr.bytes, server->local.bytes, bytes) == 0;
  }
  return address_is_loopback(&server->local) && n == strlen("localhost") &&
      ascii_eq(host, "localhost", n);
}

static int origin_ok(const char * origin, const char * host) {
  const char * rest;
  size_t n;
  size_t host_n;
  size_t i;
  if (origin == NULL || host == NULL || host[0] == '\0') {
    return 0;
  }
  if (strncmp(origin, "http://", 7) == 0) {
    rest = origin + 7;
  } else if (strncmp(origin, "https://", 8) == 0) {
    rest = origin + 8;
  } else {
    return 0;
  }
  n = strlen(rest);
  host_n = strlen(host);
  if (strchr(host, ':') != NULL) {
    /* An IPv6 address, which the key holds without the brackets an origin
     * writes it in. */
    if (n < host_n + 2 || rest[0] != '[' || rest[host_n + 1] != ']' ||
        !ascii_eq(rest + 1, host, host_n)) {
      return 0;
    }
    rest += host_n + 2;
    n -= host_n + 2;
  } else {
    if (n < host_n || !ascii_eq(rest, host, host_n)) {
      return 0;
    }
    rest += host_n;
    n -= host_n;
  }
  if (n == 0) {
    return 1;
  }
  if (rest[0] != ':') {
    return 0;
  }
  for (i = 1; i < n; i++) {
    if (rest[i] < '0' || rest[i] > '9') {
      return 0;
    }
  }
  return n > 1;
}

static const char * header_get(const GHTTP_Headers * headers, const char * name) {
  GHTTP_Field field;
  size_t index = ghttp_headers_find(headers, name, 0);
  if (index == GHTTP_HEADERS_NPOS) {
    return NULL;
  }
  if (ghttp_headers_at(headers, index, &field) != GHTTP_OK) {
    return NULL;
  }
  return field.value;
}

static int b64_encode(const unsigned char * in, size_t n, char * out, size_t cap,
    size_t * out_n) {
  static const char kTab[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
  size_t i = 0;
  size_t o = 0;
  while (i < n) {
    unsigned int v = (unsigned int)in[i++] << 16;
    int remain = 1;
    if (i < n) {
      v |= (unsigned int)in[i++] << 8;
      remain = 2;
    }
    if (i < n) {
      v |= (unsigned int)in[i++];
      remain = 3;
    }
    if (o + 4 >= cap) {
      return -1;
    }
    out[o++] = kTab[(v >> 18) & 63u];
    out[o++] = kTab[(v >> 12) & 63u];
    if (remain >= 2) {
      out[o++] = kTab[(v >> 6) & 63u];
    }
    if (remain == 3) {
      out[o++] = kTab[v & 63u];
    }
  }
  out[o] = '\0';
  *out_n = o;
  return 0;
}

static int b64_val(char c) {
  if (c >= 'A' && c <= 'Z') {
    return c - 'A';
  }
  if (c >= 'a' && c <= 'z') {
    return c - 'a' + 26;
  }
  if (c >= '0' && c <= '9') {
    return c - '0' + 52;
  }
  if (c == '-' || c == '+') {
    return 62;
  }
  if (c == '_' || c == '/') {
    return 63;
  }
  return -1;
}

static int b64_decode(const char * in, unsigned char * out, size_t cap,
    size_t * out_n) {
  size_t n = strlen(in);
  size_t i = 0;
  size_t o = 0;
  while (i + 1 < n) {
    int a = b64_val(in[i]);
    int b = b64_val(in[i + 1]);
    int c = i + 2 < n ? b64_val(in[i + 2]) : -2;
    int d = i + 3 < n ? b64_val(in[i + 3]) : -2;
    unsigned int v;
    if (a < 0 || b < 0) {
      return -1;
    }
    v = ((unsigned int)a << 18) | ((unsigned int)b << 12);
    if (o >= cap) {
      return -1;
    }
    if (c == -2) {
      out[o++] = (unsigned char)((v >> 16) & 0xffu);
      break;
    }
    if (c < 0) {
      return -1;
    }
    v |= (unsigned int)c << 6;
    out[o++] = (unsigned char)((v >> 16) & 0xffu);
    if (o >= cap) {
      return -1;
    }
    if (d == -2) {
      out[o++] = (unsigned char)((v >> 8) & 0xffu);
      break;
    }
    if (d < 0) {
      return -1;
    }
    v |= (unsigned int)d;
    out[o++] = (unsigned char)((v >> 8) & 0xffu);
    if (o >= cap) {
      return -1;
    }
    out[o++] = (unsigned char)(v & 0xffu);
    i += 4;
  }
  *out_n = o;
  return 0;
}

/* The value of the cookie called @p name (without the `=`), or -1. A cookie of
 * another name is never read for it: with the `__Host-` name, a plain `session`
 * cookie that another host of the domain managed to set is not a session. */
static int cookie_token(const char * cookie, const char * name, char * out,
    size_t cap) {
  const char * p = cookie;
  size_t nlen = strlen(name);
  if (cookie == NULL) {
    return -1;
  }
  while (*p != '\0') {
    while (*p == ' ' || *p == ';') {
      p += 1;
    }
    if (strncmp(p, name, nlen) == 0 && p[nlen] == '=') {
      size_t i = 0;
      p += nlen + 1;
      while (p[i] != '\0' && p[i] != ';') {
        i += 1;
      }
      if (i >= cap) {
        return -1;
      }
      memcpy(out, p, i);
      out[i] = '\0';
      return 0;
    }
    while (*p != '\0' && *p != ';') {
      p += 1;
    }
  }
  return -1;
}

static int hex_nibble(char c) {
  if (c >= '0' && c <= '9') {
    return c - '0';
  }
  if (c >= 'a' && c <= 'f') {
    return c - 'a' + 10;
  }
  if (c >= 'A' && c <= 'F') {
    return c - 'A' + 10;
  }
  return -1;
}

static int pct_decode(const char * in, size_t n, char * out, size_t cap,
    size_t * out_n) {
  size_t i = 0;
  size_t o = 0;
  while (i < n) {
    unsigned char c = (unsigned char)in[i];
    if (c == '+') {
      c = ' ';
    } else if (c == '%') {
      int hi;
      int lo;
      if (i + 2 >= n) {
        return -1;
      }
      hi = hex_nibble(in[i + 1]);
      lo = hex_nibble(in[i + 2]);
      if (hi < 0 || lo < 0) {
        return -1;
      }
      c = (unsigned char)((hi << 4) | lo);
      i += 2;
    }
    if (o + 1 >= cap) {
      return -1;
    }
    out[o++] = (char)c;
    i += 1;
  }
  out[o] = '\0';
  *out_n = o;
  return 0;
}

static int form_pair(const char * body, size_t n, const char * name, char * out,
    size_t cap, size_t * out_n) {
  size_t nlen = strlen(name);
  size_t i = 0;
  while (i < n) {
    size_t start = i;
    size_t eq;
    size_t end;
    while (i < n && body[i] != '&') {
      i += 1;
    }
    end = i;
    eq = start;
    while (eq < end && body[eq] != '=') {
      eq += 1;
    }
    if (eq < end && eq - start == nlen && memcmp(body + start, name, nlen) == 0) {
      return pct_decode(body + eq + 1, end - (eq + 1), out, cap, out_n);
    }
    if (i < n && body[i] == '&') {
      i += 1;
    }
  }
  return -1;
}

static struct Attempt * find_attempt(GDEFWEB_Server * server, const char * key) {
  size_t n = strlen(key);
  size_t i;
  if (n == 0 || n >= kAttemptKey) {
    return NULL;
  }
  for (i = 0; i < kAttempts; i++) {
    if (server->attempts[i].used && server->attempts[i].key_len == n &&
        memcmp(server->attempts[i].key, key, n) == 0) {
      return &server->attempts[i];
    }
  }
  return NULL;
}

static struct Attempt * attempt_slot(GDEFWEB_Server * server, const char * key) {
  size_t n = strlen(key);
  size_t i;
  struct Attempt * free_slot = NULL;
  struct Attempt * expired = NULL;
  uint64_t now;
  if (n == 0 || n >= kAttemptKey) {
    return NULL;
  }
  now = now_ms();
  for (i = 0; i < kAttempts; i++) {
    struct Attempt * slot = &server->attempts[i];
    if (slot->used && slot->key_len == n && memcmp(slot->key, key, n) == 0) {
      return slot;
    }
    if (!slot->used && free_slot == NULL) {
      free_slot = slot;
    } else if (slot->used && slot->until_ms != 0 && now >= slot->until_ms &&
               expired == NULL) {
      expired = slot;
    }
  }
  if (free_slot == NULL) {
    free_slot = expired;
  }
  if (free_slot == NULL) {
    return NULL;
  }
  memset(free_slot, 0, sizeof *free_slot);
  memcpy(free_slot->key, key, n);
  free_slot->key_len = n;
  free_slot->used = 1;
  return free_slot;
}

static int throttled(GDEFWEB_Server * server, const char * key) {
  struct Attempt * slot = find_attempt(server, key);
  if (slot == NULL) {
    return 0;
  }
  return slot->until_ms != 0 && now_ms() < slot->until_ms;
}

static void note_failure(GDEFWEB_Server * server, const char * key) {
  struct Attempt * slot = attempt_slot(server, key);
  int exp;
  uint64_t sec;
  if (slot == NULL) {
    return;
  }
  slot->fails += 1;
  if (slot->fails < 8) {
    slot->until_ms = 0;
    return;
  }
  exp = slot->fails - 8;
  if (exp > 6) {
    exp = 6;
  }
  sec = 1ull << exp;
  if (sec > 60ull) {
    sec = 60ull;
  }
  slot->until_ms = now_ms() + sec * 1000ull;
}

static void note_success(GDEFWEB_Server * server, const char * key) {
  struct Attempt * slot;
  size_t n = strlen(key);
  size_t i;
  for (i = 0; i < kAttempts; i++) {
    slot = &server->attempts[i];
    if (slot->used && slot->key_len == n && memcmp(slot->key, key, n) == 0) {
      memset(slot, 0, sizeof *slot);
      return;
    }
  }
}

static void log_line(const char * method, const char * path, int status,
    const char * client) {
  char shown[80];
  truncate_addr(client, shown, sizeof shown);
  fprintf(stdout, "defiant-web method=%s path=%s status=%d client=%s\n",
      method == NULL ? "-" : method, path == NULL ? "-" : path, status, shown);
  fflush(stdout);
}

static int write_all(GDEFWEB_Server * server, GCU_Socket * sock, const void * data,
    size_t n) {
  if (n == 0) {
    return 0;
  }
  if (gcu_loop_write(server->loop, &server->op, sock, data, n) != GCU_LOOP_OK) {
    return -1;
  }
  if (gcu_loop_fiber_wait(&server->op) != GCU_LOOP_OK) {
    return -1;
  }
  return server->op.result.status == GCU_LOOP_OK ? 0 : -1;
}

struct Cookies {
  const char * values[2];
};

/* The one session cookie's name under the server's policy. A browser ignores a
 * `__Host-` cookie that is not Secure, so the plain-HTTP mode cannot carry it. */
static const char * cookie_name(const GDEFWEB_Server * server) {
  return server->transport == GDEFWEB_COOKIE_TRANSPORT_SECURE ? "__Host-session"
                                                               : "session";
}

/* The Set-Cookie line that sets the session cookie to @p value, or, with
 * @p clear, the one that removes it. Both come from here, so a cookie is always
 * cleared with exactly the attributes it was set with: Secure (when the policy
 * has it), HttpOnly, SameSite as the policy says, Path=/ and no Domain. */
static int cookie_line(const GDEFWEB_Server * server, const char * value, int clear,
    char * out, size_t cap) {
  int n = snprintf(out, cap, "%s=%s;%s HttpOnly; SameSite=%s; Path=/%s",
      cookie_name(server), value,
      server->transport == GDEFWEB_COOKIE_TRANSPORT_SECURE ? " Secure;" : "",
      server->same_site == GDEFWEB_COOKIE_SAME_SITE_LAX ? "Lax" : "Strict",
      clear ? "; Max-Age=0" : "");
  return n < 0 || (size_t)n >= cap ? -1 : 0;
}

/* What a reply says beyond the common headers. A NULL member is the default:
 * the admin's content policy and `no-store`. */
struct Extra {
  const char * csp;
  const char * cache;
  const char * etag;
  const char * disposition;
  const char * vary;
  const char * content_language;
  int nosniff;
};

static int reply_full(GDEFWEB_Server * server, GCU_Socket * sock, int status,
    const char * reason, const void * body, size_t body_len,
    const struct Cookies * cookies, const char * type, const char * method,
    const char * path, const char * client, const char * location,
    const struct Extra * extra) {
  GHTTP_Response * response = NULL;
  GHTTP_Buffer * buffer = NULL;
  /* The buffer holds the whole body, so what it leaves is overwritten. */
  GDEFWEB_Allocator wiping = gcu_allocator_wiping_over(server->alloc);
  GHTTP_Headers * headers;
  char length[32];
  const void * bytes;
  size_t n;
  int rc = -1;
  if (ghttp_response_create(NULL, &response) != GHTTP_OK ||
      ghttp_response_set_status(response, status, reason) != GHTTP_OK) {
    goto done;
  }
  headers = ghttp_response_headers(response);
  snprintf(length, sizeof length, "%zu", body_len);
  if (ghttp_headers_add(headers, "Content-Length", length) != GHTTP_OK ||
      ghttp_headers_add(headers, "Content-Type",
          type == NULL ? "text/plain; charset=utf-8" : type) != GHTTP_OK ||
      ghttp_headers_add(headers, "Content-Security-Policy",
          extra != NULL && extra->csp != NULL ? extra->csp : gdefweb_admin_csp()) !=
          GHTTP_OK ||
      ghttp_headers_add(headers, "Cache-Control",
          extra != NULL && extra->cache != NULL ? extra->cache : "no-store") !=
          GHTTP_OK ||
      ghttp_headers_add(headers, "Connection", "close") != GHTTP_OK) {
    goto done;
  }
  if (extra != NULL && extra->etag != NULL &&
      ghttp_headers_add(headers, "ETag", extra->etag) != GHTTP_OK) {
    goto done;
  }
  if (extra != NULL && extra->vary != NULL &&
      ghttp_headers_add(headers, "Vary", extra->vary) != GHTTP_OK) {
    goto done;
  }
  if (extra != NULL && extra->content_language != NULL &&
      ghttp_headers_add(headers, "Content-Language",
          extra->content_language) != GHTTP_OK) {
    goto done;
  }
  if (extra != NULL && extra->nosniff &&
      ghttp_headers_add(headers, "X-Content-Type-Options", "nosniff") != GHTTP_OK) {
    goto done;
  }
  if (extra != NULL && extra->disposition != NULL &&
      ghttp_headers_add(headers, "Content-Disposition", extra->disposition) != GHTTP_OK) {
    goto done;
  }
  if (location != NULL &&
      ghttp_headers_add(headers, "Location", location) != GHTTP_OK) {
    goto done;
  }
  if (cookies != NULL) {
    int i;
    for (i = 0; i < 2; i++) {
      if (cookies->values[i] != NULL &&
          ghttp_headers_add(headers, "Set-Cookie", cookies->values[i]) != GHTTP_OK) {
        goto done;
      }
    }
  }
  if (ghttp_buffer_create(&wiping, &buffer) != GHTTP_OK ||
      ghttp_write_response_head(buffer, response) != GHTTP_OK ||
      ghttp_buffer_append(buffer, body, body_len) != GHTTP_OK) {
    goto done;
  }
  bytes = ghttp_buffer_data(buffer);
  n = ghttp_buffer_size(buffer);
  if (write_all(server, sock, bytes, n) != 0) {
    goto done;
  }
  log_line(method, path, status, client);
  rc = 0;
done:
  ghttp_buffer_destroy(buffer);
  ghttp_response_destroy(response);
  return rc;
}

static int reply_ex(GDEFWEB_Server * server, GCU_Socket * sock, int status,
    const char * reason, const void * body, size_t body_len,
    const struct Cookies * cookies, const char * type, const char * method,
    const char * path, const char * client, const char * location) {
  return reply_full(server, sock, status, reason, body, body_len, cookies, type,
      method, path, client, location, NULL);
}

static int reply(GDEFWEB_Server * server, GCU_Socket * sock, int status,
    const char * reason, const void * body, size_t body_len,
    const struct Cookies * cookies, const char * type, const char * method,
    const char * path, const char * client) {
  return reply_ex(server, sock, status, reason, body, body_len, cookies, type,
      method, path, client, NULL);
}

static char * copy_header(const GDEFWEB_Allocator * alloc, const GHTTP_Headers * h,
    const char * name) {
  const char * value = header_get(h, name);
  if (value == NULL) {
    return dup_n(alloc, "", 0);
  }
  return dup_n(alloc, value, strlen(value));
}

static void fields_free(const GDEFWEB_Allocator * alloc, struct InReq * in) {
  size_t i;
  for (i = 0; i < in->nfields; i++) {
    mem_free(alloc, in->fields[i].name);
    mem_free(alloc, in->fields[i].value);
  }
  mem_free(alloc, in->fields);
  in->fields = NULL;
  in->nfields = 0;
}

static int header_is(const char * name, size_t n, const char * want) {
  return n == strlen(want) && ascii_eq(name, want, n);
}

/*
 * Keep the request's headers for a language method to read, the lines of one
 * name joined with ", " in order (RFC 9110, field order). Cookie is served
 * from InReq::cookie, and the credentials are not kept at all.
 */
static int fields_keep(const GDEFWEB_Allocator * alloc, const GHTTP_Headers * h,
    struct InReq * in) {
  size_t count = ghttp_headers_count(h);
  size_t i;
  if (count == 0) {
    return 0;
  }
  in->fields = (struct InField *)mem_alloc(alloc, count * sizeof *in->fields);
  if (in->fields == NULL) {
    return -1;
  }
  for (i = 0; i < count; i++) {
    GHTTP_Field field;
    size_t n;
    size_t at;
    if (ghttp_headers_at(h, i, &field) != GHTTP_OK) {
      return -1;
    }
    n = strlen(field.name);
    if (header_is(field.name, n, "cookie") ||
        header_is(field.name, n, "authorization") ||
        header_is(field.name, n, "proxy-authorization")) {
      continue;
    }
    for (at = 0; at < in->nfields; at++) {
      if (header_is(field.name, n, in->fields[at].name)) {
        break;
      }
    }
    if (at == in->nfields) {
      char * name = dup_n(alloc, field.name, n);
      char * value = dup_n(alloc, field.value, strlen(field.value));
      if (name == NULL || value == NULL) {
        mem_free(alloc, name);
        mem_free(alloc, value);
        return -1;
      }
      in->fields[at].name = name;
      in->fields[at].value = value;
      in->nfields += 1;
    } else {
      size_t old = strlen(in->fields[at].value);
      size_t more = strlen(field.value);
      char * joined = (char *)mem_alloc(alloc, old + 2 + more + 1);
      if (joined == NULL) {
        return -1;
      }
      memcpy(joined, in->fields[at].value, old);
      memcpy(joined + old, ", ", 2);
      memcpy(joined + old + 2, field.value, more + 1);
      mem_free(alloc, in->fields[at].value);
      in->fields[at].value = joined;
    }
  }
  return 0;
}

/* The header lookup a language choice is given. */
static int in_header(void * data, const char * name, size_t name_len,
    const char ** value, size_t * value_len) {
  const struct InReq * in = (const struct InReq *)data;
  size_t i;
  const char * found = NULL;
  if (name_len == strlen("cookie") && ascii_eq(name, "cookie", name_len)) {
    found = in->cookie[0] != '\0' ? in->cookie : NULL;
  }
  for (i = 0; found == NULL && i < in->nfields; i++) {
    if (strlen(in->fields[i].name) == name_len &&
        ascii_eq(name, in->fields[i].name, name_len)) {
      found = in->fields[i].value;
    }
  }
  if (found == NULL) {
    return 0;
  }
  *value = found;
  *value_len = strlen(found);
  return 1;
}

static void in_free(const GDEFWEB_Allocator * alloc, struct InReq * in) {
  if (in->body != NULL && in->body_len > 0) {
    wipe(in->body, in->body_len);
  }
  mem_free(alloc, in->method);
  mem_free(alloc, in->path);
  mem_free(alloc, in->host);
  mem_free(alloc, in->xhost);
  mem_free(alloc, in->xfor);
  if (in->cookie != NULL) {
    wipe(in->cookie, strlen(in->cookie));
  }
  mem_free(alloc, in->cookie);
  mem_free(alloc, in->origin);
  mem_free(alloc, in->ctype);
  mem_free(alloc, in->query);
  mem_free(alloc, in->inm);
  fields_free(alloc, in);
  mem_free(alloc, in->body);
  memset(in, 0, sizeof *in);
}

/* Whether the head of a post carries the session of one who may open the admin
 * page @p path, of the route @p route, on the site it asks for. Only such a post
 * may hold more than a form does: anyone else is held to a form's size before a
 * byte of it is kept. A question that cannot be answered is a no. */
static int may_post_large(GDEFWEB_Server * server, const char * peer_addr,
    const GHTTP_Request * head, const char * path, const char * route) {
  const GHTTP_Headers * headers = ghttp_request_headers_const(head);
  char * host = copy_header(server->alloc, headers, "Host");
  char * forwarded = copy_header(server->alloc, headers, "X-Forwarded-Host");
  char * cookie = copy_header(server->alloc, headers, "Cookie");
  char session[1024];
  char id[GDEFCORE_PUBLIC_ID_LEN + 1];
  int found = 0;
  int may = 0;
  session[0] = '\0';
  id[0] = '\0';
  if (server->inst != NULL && server->has_root && host != NULL && forwarded != NULL &&
      cookie != NULL && cookie[0] != '\0' &&
      cookie_token(cookie, cookie_name(server), session, sizeof session) == 0 &&
      session[0] != '\0') {
    const char * asked =
        listed(server->proxies, server->proxies_len, peer_addr) && forwarded[0] != '\0'
            ? forwarded
            : host;
    const char * key = NULL;
    size_t key_len = 0;
    char * placement = NULL;
    char * edition = NULL;
    char * status = NULL;
    size_t placement_n = 0;
    size_t edition_n = 0;
    size_t status_n = 0;
    GDEFSTOR_Limits limits;
    host_key(asked, strlen(asked), &key, &key_len);
    if (gdefcore_inst_resolve(server->inst, key, key_len, id, &placement, &placement_n,
            &edition, &edition_n, &status, &status_n, &limits) == GDEFCORE_OK) {
      found = status_n == strlen(kActive) && memcmp(status, kActive, status_n) == 0;
      gdefcore_inst_text_free(server->inst, placement);
      gdefcore_inst_text_free(server->inst, edition);
      gdefcore_inst_text_free(server->inst, status);
    } else {
      found = default_site_host(server, key, key_len) &&
              gdefcore_inst_default(server->inst, id) == GDEFCORE_OK;
    }
  }
  if (found) {
    GDEFCORE_Catalog * catalog = NULL;
    GDEFCORE_Request * request = NULL;
    GDEFCORE_Keyring * keyring = NULL;
    uint8_t storage[16];
    size_t tenant_n = 0;
    if (gdefcore_inst_storage_key(server->inst, id, strlen(id), storage) == GDEFCORE_OK &&
        gdefcore_inst_catalog_open(server->inst, id, strlen(id), &catalog) == GDEFCORE_OK) {
      const uint8_t * tenant = gdefcore_catalog_tenant(catalog, &tenant_n);
      gdefcore_catalog_bind_host(catalog, server->host);
      keyring = gdefcore_inst_tenant_keyring(server->inst, id, strlen(id));
      if (gdefcore_schema_status(server->host, gdefcore_catalog_store(catalog), tenant,
              tenant_n, NULL, NULL) == GDEFCORE_OK &&
          keyring != NULL &&
          gdefcore_request_create(storage, sizeof storage, 0, 0, NULL, &request) ==
              GDEFCORE_OK &&
          gdefweb_admin_authenticated(catalog, request, keyring, server->root,
              sizeof server->root, session)) {
        GDEFCORE_Routes * routes = gdefweb_nav_open(catalog);
        may = gdefweb_nav_follows(routes, request, path, route);
        gdefweb_nav_close(routes);
      }
    }
    gdefcore_request_destroy(request);
    gdefcore_catalog_destroy(catalog);
  }
  wipe(session, sizeof session);
  if (cookie != NULL) {
    wipe(cookie, strlen(cookie));
  }
  mem_free(server->alloc, cookie);
  mem_free(server->alloc, forwarded);
  mem_free(server->alloc, host);
  return may;
}

static int read_request(GDEFWEB_Server * server, GCU_Socket * sock, const char * peer_addr,
    struct InReq * in) {
  GHTTP_Parser * parser = NULL;
  GHTTP_Limits limits;
  size_t body_cap = kBodyCap;
  int cap_decided = 0;
  char buf[4096];
  GHTTP_Allocator parser_alloc;
  char * body = NULL;
  size_t body_len = 0;
  size_t body_size = 0;
  int saw_end = 0;
  int rc = -1;
  const GHTTP_Request * request;
  const char * target;
  const char * path = NULL;
  size_t path_len = 0;
  const char * query = NULL;
  size_t query_len = 0;
  const GHTTP_Headers * headers;
  memset(in, 0, sizeof *in);
  ghttp_limits_default(&limits);
  /* The parser may carry the largest file a policy can allow; what a route may
   * hold is held below, before the bytes are. */
  limits.max_body_bytes = (uint64_t)GDEFCORE_UPLOAD_HARD_MAX + (uint64_t)kUploadRoom;
  /* The parser holds the request's head, Cookie and all. */
  parser_alloc = gcu_allocator_wiping_over(server->alloc);
  if (ghttp_parser_create(GHTTP_PARSE_REQUEST, &limits, &parser_alloc, &parser) !=
      GHTTP_OK) {
    return -1;
  }
  while (!saw_end) {
    size_t off = 0;
    size_t n;
    GHTTP_Event ev = GHTTP_EVENT_NEED_MORE;
    int spins = 0;
    if (gcu_loop_read(server->loop, &server->op, sock, buf, sizeof buf) !=
        GCU_LOOP_OK) {
      goto done;
    }
    if (gcu_loop_fiber_wait(&server->op) != GCU_LOOP_OK ||
        server->op.result.status != GCU_LOOP_OK) {
      goto done;
    }
    n = server->op.result.bytes;
    if (n == 0) {
      if (ghttp_parser_finish(parser, &ev) == GHTTP_OK && ev == GHTTP_EVENT_END) {
        saw_end = 1;
      }
      break;
    }
    /* A head with no body reports END on the next feed, including an empty
     * one. Stopping at the first NEED_MORE is what asks the socket for more. */
    do {
      size_t used = 0;
      if (ghttp_parser_feed(parser, buf + off, n - off, &used, &ev) != GHTTP_OK) {
        goto done;
      }
      off += used;
      if (ev == GHTTP_EVENT_BODY) {
        const void * data = NULL;
        size_t len = 0;
        char * next;
        ghttp_parser_body(parser, &data, &len);
        if (!cap_decided) {
          /* Only a file posted to its own page, or a view's form, may hold more
           * than a form does, and only from one who may open that page. */
          const GHTTP_Request * head_req = ghttp_parser_request(parser);
          const char * head_path = NULL;
          size_t head_path_len = 0;
          const char * head_query = NULL;
          size_t head_query_len = 0;
          cap_decided = 1;
          if (head_req != NULL && strcmp(ghttp_request_method(head_req), "POST") == 0 &&
              ghttp_request_target_split(head_req, &head_path, &head_path_len, &head_query,
                  &head_query_len) == GHTTP_OK &&
              head_path_len == sizeof "/admin/files" - 1 &&
              memcmp(head_path, "/admin/files", head_path_len) == 0 &&
              may_post_large(server, peer_addr, head_req, "/admin/files",
                  "core.admin-files") &&
              gdefweb_files_body_cap() > body_cap) {
            body_cap = gdefweb_files_body_cap();
          }
          if (head_req != NULL && strcmp(ghttp_request_method(head_req), "POST") == 0 &&
              head_path != NULL && head_path_len > sizeof "/admin/views/" - 1 &&
              memcmp(head_path, "/admin/views/", sizeof "/admin/views/" - 1) == 0 &&
              may_post_large(server, peer_addr, head_req, "/admin/views",
                  "core.admin-views")) {
            body_cap = kViewsBodyCap;
          }
        }
        if (body_len + len > body_cap) {
          goto done;
        }
        if (body_len + len + 1 > body_size) {
          /* Doubled, so that a long body is not copied for every piece of it.
           * Not realloc: the block it leaves behind would hold the body. */
          size_t size = body_size == 0 ? 1024 : body_size;
          while (size < body_len + len + 1) {
            size *= 2;
          }
          next = (char *)mem_alloc(server->alloc, size);
          if (next == NULL) {
            goto done;
          }
          if (body != NULL) {
            memcpy(next, body, body_len);
            wipe(body, body_len);
            mem_free(server->alloc, body);
          }
          body = next;
          body_size = size;
        }
        memcpy(body + body_len, data, len);
        body_len += len;
        body[body_len] = '\0';
      } else if (ev == GHTTP_EVENT_END) {
        saw_end = 1;
      }
      if (++spins > 64) {
        goto done;
      }
    } while (ev != GHTTP_EVENT_NEED_MORE && !saw_end);
  }
  if (!saw_end) {
    goto done;
  }
  request = ghttp_parser_request(parser);
  if (request == NULL) {
    goto done;
  }
  target = ghttp_request_target(request);
  if (ghttp_request_target_split(request, &path, &path_len, &query, &query_len) !=
      GHTTP_OK) {
    goto done;
  }
  headers = ghttp_request_headers_const(request);
  in->method = dup_n(server->alloc, ghttp_request_method(request),
      strlen(ghttp_request_method(request)));
  in->path = dup_n(server->alloc, path, path_len);
  in->host = copy_header(server->alloc, headers, "Host");
  in->xhost = copy_header(server->alloc, headers, "X-Forwarded-Host");
  in->xfor = copy_header(server->alloc, headers, "X-Forwarded-For");
  in->cookie = copy_header(server->alloc, headers, "Cookie");
  in->origin = copy_header(server->alloc, headers, "Origin");
  in->ctype = copy_header(server->alloc, headers, "Content-Type");
  in->query = dup_n(server->alloc, query == NULL ? "" : query,
      query == NULL ? 0 : query_len);
  in->inm = copy_header(server->alloc, headers, "If-None-Match");
  if (fields_keep(server->alloc, headers, in) != 0) {
    goto done;
  }
  in->body = body;
  in->body_len = body_len;
  body = NULL;
  if (in->method == NULL || in->path == NULL || in->host == NULL ||
      in->xhost == NULL || in->xfor == NULL || in->cookie == NULL ||
      in->origin == NULL || in->ctype == NULL || in->query == NULL ||
      in->inm == NULL) {
    goto done;
  }
  (void)target;
  rc = 0;
done:
  if (body != NULL && body_len > 0) {
    wipe(body, body_len);
  }
  mem_free(server->alloc, body);
  ghttp_parser_destroy(parser);
  /* The octets as they came off the socket. */
  wipe(buf, sizeof buf);
  if (rc != 0) {
    in_free(server->alloc, in);
  }
  return rc;
}

static void render_path(const char * http_path, const char ** out, size_t * out_n) {
  size_t n = strlen(http_path);
  if (n == 1 && http_path[0] == '/') {
    *out = http_path;
    *out_n = 1;
    return;
  }
  if (n > 0 && http_path[0] == '/') {
    *out = http_path + 1;
    *out_n = n - 1;
    return;
  }
  *out = http_path;
  *out_n = n;
}

static int fixed_404(GDEFWEB_Server * server, GCU_Socket * sock, const char * method,
    const char * path, const char * client) {
  return reply(server, sock, 404, "Not Found", kFixed, strlen(kFixed), NULL,
      "text/plain; charset=utf-8", method, path, client);
}

/* Whether @p query carries `v=<hash>` for exactly @p hash. */
static int query_has_hash(const char * query, const char * hash) {
  size_t hn = strlen(hash);
  const char * p = query;
  while (*p != '\0') {
    size_t n = strcspn(p, "&");
    if (n == hn + 2 && p[0] == 'v' && p[1] == '=' && memcmp(p + 2, hash, hn) == 0) {
      return 1;
    }
    p += n;
    if (*p == '&') {
      p++;
    }
  }
  return 0;
}

/* Whether an If-None-Match value names @p etag (a quoted hash): `*`, or any of
 * a comma-separated list, each with an optional weak mark. */
static int etag_matches(const char * header, const char * etag) {
  size_t en = strlen(etag);
  const char * p = header;
  while (*p != '\0') {
    size_t n;
    const char * item;
    while (*p == ' ' || *p == '\t' || *p == ',') {
      p++;
    }
    item = p;
    n = strcspn(p, ",");
    p += n;
    while (n > 0 && (item[n - 1] == ' ' || item[n - 1] == '\t')) {
      n--;
    }
    if (n == 1 && item[0] == '*') {
      return 1;
    }
    if (n > 2 && item[0] == 'W' && item[1] == '/') {
      item += 2;
      n -= 2;
    }
    if (n == en && memcmp(item, etag, en) == 0) {
      return 1;
    }
  }
  return 0;
}

/* Whether @p name, the part of the address after `/assets/`, is the spelling
 * of an asset's public name and nothing else: `owner/name`, one slash, the
 * characters a module's names are made of. An encoded form, a backslash, a dot
 * segment and anything longer than the manifest allows are refused here, before
 * any lookup; the name is then matched against registered names and never made
 * into a path of any kind. */
static int asset_spelling_ok(const char * name) {
  size_t n = strlen(name);
  size_t i;
  int slashes = 0;
  if (n == 0 || n > 2 * GDEFCORE_ASSET_NAME_MAX + 1) {
    return 0;
  }
  for (i = 0; i < n; i++) {
    unsigned char c = (unsigned char)name[i];
    if (c == '/') {
      slashes++;
    } else if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' ||
                   c == '_' || c == '-')) {
      return 0;
    }
  }
  return slashes == 1 && strstr(name, "..") == NULL && name[0] != '/' &&
      name[n - 1] != '/';
}

/* GET /assets/<owner>/<name>. Answers 404 with the fixed sentence for a name
 * that is not an asset of a module enabled for this tenant. */
static void serve_asset(GDEFWEB_Server * server, GCU_Socket * sock,
    GDEFCORE_Catalog * catalog, const struct InReq * in, const char * client) {
  const char * ref = in->path + (sizeof "/assets/" - 1);
  GDEFCORE_Asset found;
  struct Extra extra;
  char etag[GDEFCORE_ASSET_HASH_LEN + 4];
  int hashed;
  memset(&found, 0, sizeof found);
  found.size = sizeof found;
  if (!asset_spelling_ok(ref) ||
      gdefcore_asset_find(catalog, NULL, ref, strlen(ref), &found) !=
          GDEFCORE_OK) {
    fixed_404(server, sock, in->method, in->path, client);
    return;
  }
  snprintf(etag, sizeof etag, "\"%s\"", found.hash);
  hashed = query_has_hash(in->query, found.hash);
  memset(&extra, 0, sizeof extra);
  extra.etag = etag;
  extra.nosniff = 1;
  extra.cache = hashed ? "public, max-age=31536000, immutable" : "no-cache";
  extra.csp = found.kind == GDEFCORE_ASSET_IMAGE &&
          strstr(found.media_type, "svg") != NULL
      ? "default-src 'none'; sandbox"
      : "default-src 'none'; frame-ancestors 'none'";
  if (in->inm[0] != '\0' && etag_matches(in->inm, etag)) {
    reply_full(server, sock, 304, "Not Modified", "", 0, NULL, found.media_type,
        in->method, in->path, client, NULL, &extra);
    gdefcore_asset_release(&found);
    return;
  }
  reply_full(server, sock, 200, "OK", found.bytes, found.bytes_len, NULL,
      found.media_type, in->method, in->path, client, NULL, &extra);
  gdefcore_asset_release(&found);
}

/* What the request says, as the core's language methods read it. Its strings
 * are @p in's and the caller's. */
static void language_input(const GDEFWEB_Server * server,
    const struct InReq * in, const char * host, const char * key,
    size_t key_len, GDEFCORE_Language_Input * input) {
  memset(input, 0, sizeof *input);
  input->size = sizeof *input;
  input->scheme = server->transport == GDEFWEB_COOKIE_TRANSPORT_SECURE
      ? "https" : "http";
  input->scheme_len = strlen(input->scheme);
  input->host = host;
  input->host_len = strlen(host);
  /* The key named a tenant or a configured host, so it is one of ours. */
  input->site_host = key;
  input->site_host_len = key_len;
  input->path = in->path;
  input->path_len = strlen(in->path);
  input->query = in->query;
  input->query_len = strlen(in->query);
  input->header = in_header;
  input->header_data = (void *)in;
  input->session_cookie = cookie_name(server);
  input->session_cookie_len = strlen(input->session_cookie);
}

/* The language cookie of the server's policy, set to @p tag, or with an empty
 * one removed. It is Lax and not the session's SameSite: a visitor who arrives
 * by a link from another site is still shown the language they chose. */
static int language_cookie_line(const GDEFWEB_Server * server,
    const char * tag, char * out, size_t cap) {
  int secure = server->transport == GDEFWEB_COOKIE_TRANSPORT_SECURE;
  int n = snprintf(out, cap, "%s=%s;%s HttpOnly; SameSite=Lax; Path=/; %s",
      secure ? GDEFCORE_LANGUAGE_COOKIE_SECURE : GDEFCORE_LANGUAGE_COOKIE, tag,
      secure ? " Secure;" : "",
      tag[0] != '\0' ? "Max-Age=31536000" : "Max-Age=0");
  return n < 0 || (size_t)n >= cap ? -1 : 0;
}

/* The declared language @p tag names, in the site's spelling, into @p out; empty
 * when the site declares none such. */
static GDEFCORE_Result declared_language(GDEFCORE_Catalog * catalog,
    const char * tag, char out[GDEFCORE_LANGUAGE_TAG_SIZE]) {
  char list[GDEFCORE_LANGUAGE_LIST_SIZE];
  size_t n = 0;
  size_t at = 0;
  size_t want = strlen(tag);
  GDEFCORE_Result rc = gdefcore_language_declared(catalog, list, &n);
  out[0] = '\0';
  while (rc == GDEFCORE_OK && at < n) {
    size_t end = at;
    while (end < n && list[end] != ' ') {
      end += 1;
    }
    if (end - at == want && end - at < GDEFCORE_LANGUAGE_TAG_SIZE &&
        ascii_eq(list + at, tag, want)) {
      memcpy(out, list + at, want);
      out[want] = '\0';
      break;
    }
    at = end + 1;
  }
  return rc;
}

/* What says whether a language host is one the server answers for a tenant. */
struct HostOurs {
  GDEFWEB_Server * server;
  GDEFCORE_Catalog * catalog;
};

static int host_ours(void * user, const char * host, size_t len) {
  const struct HostOurs * h = (const struct HostOurs *)user;
  char id[GDEFCORE_PUBLIC_ID_LEN + 1];
  char * placement = NULL;
  char * edition = NULL;
  char * status = NULL;
  size_t placement_n = 0;
  size_t edition_n = 0;
  size_t status_n = 0;
  size_t tenant_n = 0;
  const uint8_t * tenant = gdefcore_catalog_tenant(h->catalog, &tenant_n);
  GDEFSTOR_Limits limits;
  GDEFCORE_Result rc = gdefcore_inst_resolve(h->server->inst, host, len, id,
      &placement, &placement_n, &edition, &edition_n, &status, &status_n,
      &limits);
  if (rc == GDEFCORE_OK) {
    gdefcore_inst_text_free(h->server->inst, placement);
    gdefcore_inst_text_free(h->server->inst, edition);
    gdefcore_inst_text_free(h->server->inst, status);
  } else if (!default_site_host(h->server, host, len) ||
      gdefcore_inst_default(h->server->inst, id) != GDEFCORE_OK) {
    return 0;
  }
  {
    /* A catalog knows its tenant by its storage key. */
    uint8_t storage[16];
    return tenant_n == sizeof storage &&
        gdefcore_inst_storage_key(h->server->inst, id, GDEFCORE_PUBLIC_ID_LEN,
            storage) == GDEFCORE_OK &&
        memcmp(tenant, storage, sizeof storage) == 0;
  }
}

/* What signs the language switcher's forms while a page is drawn. */
struct SwitchToken {
  const GDEFWEB_Allocator * alloc;
  GDEFCORE_Catalog * catalog;
  GDEFCORE_Request * request;
  GDEFCORE_Keyring * keyring;
  const uint8_t * root;
  size_t root_len;
  const char * session;
};

static int switch_token(void * user, char * out, size_t cap) {
  const struct SwitchToken * t = (const struct SwitchToken *)user;
  char * token = gdefweb_admin_sign(t->alloc, t->catalog, t->request,
      t->keyring, t->root, t->root_len, t->session,
      GDEFWEB_SWITCH_LANGUAGE_FORM);
  int ok = token != NULL && strlen(token) < cap;
  if (ok) {
    memcpy(out, token, strlen(token) + 1);
  }
  gcu_allocator_free(t->alloc, token);
  return ok;
}

/* Add to the `Vary` text @p vary each name the switcher consulted that it does
 * not hold. */
static void vary_merge(const GDEFCORE_Request * request, char * vary,
    size_t cap) {
  char names[GDEFCORE_LANGUAGE_VARY_MAX][GDEFCORE_LANGUAGE_VARY_NAME_MAX + 1];
  size_t count = 0;
  size_t i;
  if (gdefcore_language_switcher_vary(request, names, &count) != GDEFCORE_OK) {
    return;
  }
  for (i = 0; i < count; i++) {
    size_t n = strlen(names[i]);
    size_t have = strlen(vary);
    size_t at = 0;
    int held = 0;
    while (at < have && !held) {
      size_t end = at;
      while (end < have && vary[end] != ',') {
        end += 1;
      }
      held = end - at == n && ascii_eq(vary + at, names[i], n);
      at = end + 2;
    }
    if (!held && have + n + 3 < cap) {
      snprintf(vary + have, cap - have, "%s%s", have > 0 ? ", " : "", names[i]);
    }
  }
}

/*
 * Save a visitor's choice of @p tag (empty: no preference) and send them to
 * @p to written for it: the account's preference for a signed-in person, and
 * the language cookie when the site reads one. A tag the site does not declare
 * answers 400 and saves nothing.
 */
static void switch_language(GDEFWEB_Server * server, GCU_Socket * sock,
    GDEFCORE_Catalog * catalog, GDEFCORE_Request * request,
    const GDEFCORE_Language_Input * input, const char * tag, const char * to,
    const char * method, const char * path, const char * client) {
  struct Cookies cookies = {{NULL, NULL}};
  char line[256];
  char who[GDEFCORE_PUBLIC_ID_LEN + 1];
  size_t who_n = 0;
  const char * principal = gdefcore_request_principal(request, &who_n);
  char * location = NULL;
  size_t location_n = 0;
  int listed_cookie = 0;
  GDEFCORE_Result rc = GDEFCORE_OK;
  if (principal != NULL && who_n == GDEFCORE_PUBLIC_ID_LEN) {
    memcpy(who, principal, who_n);
    who[who_n] = '\0';
  } else {
    who_n = 0;
  }
  char declared[GDEFCORE_LANGUAGE_TAG_SIZE];
  declared[0] = '\0';
  if (tag[0] != '\0') {
    rc = declared_language(catalog, tag, declared);
    if (rc == GDEFCORE_OK && declared[0] == '\0') {
      rc = GDEFCORE_ERR_INVALID;
    }
    tag = declared;
  }
  if (rc == GDEFCORE_OK && tag[0] != '\0') {
    rc = gdefcore_language_link(catalog, request, input, to, strlen(to), tag,
        strlen(tag), &location, &location_n);
  }
  if (rc == GDEFCORE_OK) {
    rc = gdefcore_language_method_listed(catalog,
        GDEFCORE_LANGUAGE_METHOD_COOKIE,
        strlen(GDEFCORE_LANGUAGE_METHOD_COOKIE), &listed_cookie);
  }
  if (rc == GDEFCORE_OK && who_n == 0 && !listed_cookie &&
      (location == NULL || strcmp(location, to) == 0)) {
    fixed_404(server, sock, method, path, client);
    gdefcore_text_free(catalog, location);
    return;
  }
  if (rc == GDEFCORE_OK && who_n > 0) {
    rc = gdefcore_account_language_set(catalog, who, who_n, tag, strlen(tag));
  }
  if (rc == GDEFCORE_OK && listed_cookie) {
    if (language_cookie_line(server, tag, line, sizeof line) != 0) {
      rc = GDEFCORE_ERR_LIMIT;
    } else {
      cookies.values[0] = line;
    }
  }
  if (rc != GDEFCORE_OK) {
    int bad = rc == GDEFCORE_ERR_INVALID;
    reply(server, sock, bad ? 400 : 500,
        bad ? "Bad Request" : "Internal Server Error", "", 0, NULL, NULL,
        method, path, client);
  } else {
    reply_ex(server, sock, 303, "See Other", "", 0, &cookies, NULL, method,
        path, client, location != NULL ? location : to);
  }
  gdefcore_text_free(catalog, location);
}

/* The view widgets a page left out, which nothing on the page says: one line
 * for each kind, naming the views. A name is a layout's data, so what could not
 * be a view's name is not written as it is. */
static void log_view_notes(const char * tenant,
    const GDEFCORE_Request * request) {
  static const char * const kNotes[][2] = {
      {"defiant.view.refused", "refused"},
      {"defiant.view.failed", "failed"}};
  size_t k;
  if (request == NULL) {
    return;
  }
  for (k = 0; k < sizeof kNotes / sizeof kNotes[0]; k++) {
    char shown[512];
    size_t n = 0;
    size_t i;
    const char * views = gdefcore_request_note(request, kNotes[k][0],
        strlen(kNotes[k][0]), &n);
    if (views == NULL || n == 0) {
      continue;
    }
    for (i = 0; i < n && i + 1 < sizeof shown; i++) {
      const char c = views[i];
      shown[i] = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                         (c >= '0' && c <= '9') || c == '-' || c == '_' ||
                         c == ','
                     ? c
                     : '?';
    }
    shown[i] = '\0';
    fprintf(stdout, "defiant-web view tenant=%s %s=%s\n", tenant, kNotes[k][1],
        shown);
    fflush(stdout);
  }
}

static void serve_connection(GDEFWEB_Server * server, GCU_Socket * sock,
    const GCU_Socket_Address * peer) {
  struct InReq in;
  /* For the bodies the pages draw: what a person may read is not left in memory
   * that is given back. */
  GDEFWEB_Allocator wiping = gcu_allocator_wiping_over(server->alloc);
  char peer_addr[80];
  char client[160];
  char forwarded[160];
  const char * key_src;
  const char * key = NULL;
  size_t key_len = 0;
  int health;
  int trusted;
  char id[GDEFCORE_PUBLIC_ID_LEN + 1];
  char * placement = NULL;
  char * edition = NULL;
  char * status = NULL;
  size_t placement_n = 0;
  size_t edition_n = 0;
  size_t status_n = 0;
  GDEFSTOR_Limits limits;
  GDEFCORE_Result rc;
  GDEFCORE_Catalog * catalog = NULL;
  GDEFCORE_Request * request = NULL;
  GDEFCORE_Keyring * keyring = NULL;
  uint8_t storage[16];
  int state_change;
  int origin_good;
  char user_key[kAttemptKey];
  char addr_key[kAttemptKey];
  char session_value[1024];
  char set_line[1200];
  session_value[0] = '\0';
  id[0] = '\0';
  struct Extra lang;
  struct SwitchToken signer;
  GDEFCORE_Language_Input input;
  /* The names the negotiation consulted, and those the switcher did. */
  char vary[2 * GDEFCORE_LANGUAGE_VARY_MAX *
            (GDEFCORE_LANGUAGE_VARY_NAME_MAX + 2)];
  char content_language[GDEFCORE_LANGUAGE_TAG_SIZE];
  const char * route = NULL;
  memset(&lang, 0, sizeof lang);
  peer_text(peer, peer_addr, sizeof peer_addr);
  snprintf(client, sizeof client, "%s", peer_addr);
  memset(&in, 0, sizeof in);
  if (read_request(server, sock, peer_addr, &in) != 0) {
    reply(server, sock, 400, "Bad Request", "", 0, NULL, NULL, "-", "/",
        client);
    gcu_socket_close(sock);
    return;
  }
  health = span_eq(in.path, strlen(in.path), "/alive") ||
      span_eq(in.path, strlen(in.path), "/ready");
  trusted = !health && listed(server->proxies, server->proxies_len, peer_addr);
  if (trusted) {
    first_item(in.xfor, forwarded, sizeof forwarded);
    if (forwarded[0] != '\0') {
      snprintf(client, sizeof client, "%s", forwarded);
    }
  }
  if (span_eq(in.path, strlen(in.path), "/alive")) {
    reply(server, sock, server->listener != NULL ? 200 : 503,
        server->listener != NULL ? "OK" : "Service Unavailable", "", 0, NULL,
        NULL, in.method, in.path, peer_addr);
    goto out;
  }
  if (span_eq(in.path, strlen(in.path), "/ready")) {
    int open = server->inst != NULL;
    reply(server, sock, open ? 200 : 503, open ? "OK" : "Service Unavailable",
        "", 0, NULL, NULL, in.method, in.path, peer_addr);
    goto out;
  }
  if (server->inst == NULL || !server->has_root) {
    reply(server, sock, 503, "Service Unavailable", "", 0, NULL, NULL, in.method,
        in.path, client);
    goto out;
  }
  if (trusted && in.xhost[0] != '\0') {
    key_src = in.xhost;
  } else {
    key_src = in.host;
  }
  host_key(key_src, strlen(key_src), &key, &key_len);
  rc = gdefcore_inst_resolve(server->inst, key, key_len, id, &placement,
      &placement_n, &edition, &edition_n, &status, &status_n, &limits);
  if (rc == GDEFCORE_ERR_OOM) {
    reply(server, sock, 500, "Internal Server Error", "", 0, NULL, NULL,
        in.method, in.path, client);
    goto out;
  }
  if (rc != GDEFCORE_OK) {
    if (default_site_host(server, key, key_len) &&
        gdefcore_inst_default(server->inst, id) == GDEFCORE_OK) {
      status = NULL;
      status_n = strlen(kActive);
    } else {
      fixed_404(server, sock, in.method, in.path, client);
      goto out;
    }
  } else if (!(status_n == strlen(kActive) &&
                 memcmp(status, kActive, status_n) == 0)) {
    gdefcore_inst_text_free(server->inst, placement);
    gdefcore_inst_text_free(server->inst, edition);
    gdefcore_inst_text_free(server->inst, status);
    placement = NULL;
    edition = NULL;
    status = NULL;
    fixed_404(server, sock, in.method, in.path, client);
    goto out;
  } else {
    gdefcore_inst_text_free(server->inst, placement);
    gdefcore_inst_text_free(server->inst, edition);
    gdefcore_inst_text_free(server->inst, status);
    placement = NULL;
    edition = NULL;
    status = NULL;
  }
  if (gdefcore_inst_storage_key(server->inst, id, strlen(id), storage) !=
          GDEFCORE_OK ||
      gdefcore_inst_catalog_open(server->inst, id, strlen(id), &catalog) !=
          GDEFCORE_OK) {
    reply(server, sock, 500, "Internal Server Error", "", 0, NULL, NULL,
        in.method, in.path, client);
    goto out;
  }
  /* The modules the process runs are asked about template writes, and the
   * contracts they extend are the ones templates are validated against. */
  gdefcore_catalog_bind_host(catalog, server->host);
  {
    /* A tenant whose stored data waits for its forward migration, or is
     * newer than a module this process runs, is not served: a maintenance
     * response (AD-15), and nothing of it is read or written. */
    size_t tenant_n = 0;
    const uint8_t * tenant = gdefcore_catalog_tenant(catalog, &tenant_n);
    GDEFCORE_Result st = gdefcore_schema_status(server->host,
        gdefcore_catalog_store(catalog), tenant, tenant_n, NULL, NULL);
    if (st == GDEFCORE_ERR_MAINTENANCE || st == GDEFCORE_ERR_UNSUPPORTED) {
      static const char kBody[] =
          "This site is under maintenance. Please try again shortly.\n";
      reply(server, sock, 503, "Service Unavailable", kBody,
          sizeof kBody - 1, NULL, "text/plain; charset=utf-8", in.method,
          in.path, client);
      goto out;
    }
    if (st != GDEFCORE_OK) {
      reply(server, sock, 500, "Internal Server Error", "", 0, NULL, NULL,
          in.method, in.path, client);
      goto out;
    }
  }
  {
    /* The tenant's subject keys, so a personal value is read by who may read
     * it and a subject can be made. Only after the status check: opening them
     * writes to the tenant's store. */
    GDEFCORE_Subjects * subjects = NULL;
    const GDEFCORE_Result opened = gdefcore_inst_tenant_subjects(server->inst,
        id, strlen(id), &subjects);
    if (opened != GDEFCORE_OK) {
      /* Closed, not served without them: an erasure that has not been replayed
       * could otherwise be undone by a restore. */
      fprintf(stdout, "defiant-web subjects tenant=%s error=%d\n", id,
          (int)opened);
      fflush(stdout);
      reply(server, sock, 500, "Internal Server Error", "", 0, NULL, NULL,
          in.method, in.path, client);
      goto out;
    }
    gdefcore_catalog_bind_subjects(catalog, subjects);
  }
  keyring = gdefcore_inst_tenant_keyring(server->inst, id, strlen(id));
  if (keyring == NULL ||
      gdefcore_request_create(storage, sizeof storage, 0, 0, NULL, &request) !=
          GDEFCORE_OK) {
    reply(server, sock, 500, "Internal Server Error", "", 0, NULL, NULL,
        in.method, in.path, client);
    goto out;
  }
  /* The session is the cookie of the one name the policy gives. A cookie of the
   * other name is not read: with the secure policy a plain `session` cookie,
   * which a sibling host could set, is nothing. */
  if (in.cookie[0] != '\0') {
    unsigned char raw[768];
    size_t raw_n = 0;
    if (cookie_token(in.cookie, cookie_name(server), session_value,
            sizeof session_value) != 0) {
      session_value[0] = '\0';
    }
    if (session_value[0] != '\0' &&
        b64_decode(session_value, raw, sizeof raw, &raw_n) == 0) {
      (void)gdefcore_account_check(catalog, request, keyring, server->root,
          sizeof server->root, (const char *)raw, raw_n);
      wipe(raw, sizeof raw);
    }
  }
  state_change = span_eq(in.method, strlen(in.method), "POST") ||
      span_eq(in.method, strlen(in.method), "PUT") ||
      span_eq(in.method, strlen(in.method), "PATCH") ||
      span_eq(in.method, strlen(in.method), "DELETE");
  {
    char host_z[512];
    if (key_len >= sizeof host_z) {
      origin_good = 0;
    } else {
      memcpy(host_z, key, key_len);
      host_z[key_len] = '\0';
      origin_good = origin_ok(in.origin, host_z);
    }
  }
  if (state_change && !origin_good) {
    reply(server, sock, 403, "Forbidden", "", 0, NULL, NULL, in.method, in.path,
        client);
    goto out;
  }
  /* The path the public pages are routed by: without its language's prefix,
   * once negotiated. */
  route = in.path;
  if (span_eq(in.method, strlen(in.method), "GET") &&
      !gdefcore_language_path_excluded(in.path, strlen(in.path))) {
    GDEFCORE_Language_Choice choice;
    language_input(server, &in, key_src, key, key_len, &input);
    memset(&choice, 0, sizeof choice);
    choice.size = sizeof choice;
    rc = gdefcore_language_negotiate(catalog, request, &input, &choice);
    if (rc == GDEFCORE_ERR_INVALID) {
      fixed_404(server, sock, in.method, in.path, client);
      goto out;
    }
    if (rc != GDEFCORE_OK) {
      reply(server, sock, 500, "Internal Server Error", "", 0, NULL, NULL,
          in.method, in.path, client);
      goto out;
    }
    signer = (struct SwitchToken){server->alloc, catalog, request, keyring,
        server->root, sizeof server->root, session_value};
    (void)gdefcore_language_switcher_bind(request, &input, switch_token,
        &signer);
    /* A prefix is taken off the front, so what is left ends where the path
     * does. */
    route = choice.path;
    vary[0] = '\0';
    if (choice.nvary > 0) {
      size_t at = 0;
      size_t i;
      for (i = 0; i < choice.nvary; i++) {
        size_t n = strlen(choice.vary[i]);
        if (i > 0) {
          memcpy(vary + at, ", ", 2);
          at += 2;
        }
        memcpy(vary + at, choice.vary[i], n);
        at += n;
      }
      vary[at] = '\0';
      lang.vary = vary;
    }
    memcpy(content_language, choice.tag, choice.tag_len + 1);
    lang.content_language = content_language;
  }
  if (span_eq(in.method, strlen(in.method), "POST") &&
      span_eq(in.path, strlen(in.path), "/login")) {
    char username[256];
    char password[GDEFCORE_ACCOUNT_PASSWORD_MAX + 1];
    size_t user_n = 0;
    size_t pass_n = 0;
    char * token = NULL;
    size_t token_n = 0;
    char encoded[1024];
    size_t encoded_n = 0;
    char session_cookie[1200];
    char landing[64];
    struct Cookies cookies;
    int form_ok;
    snprintf(user_key, sizeof user_key, "u:");
    snprintf(addr_key, sizeof addr_key, "a:%s", client);
    if (strncmp(in.ctype, "application/x-www-form-urlencoded", 33) != 0 ||
        form_pair(in.body, in.body_len, "username", username, sizeof username,
            &user_n) != 0 ||
        form_pair(in.body, in.body_len, "password", password, sizeof password,
            &pass_n) != 0) {
      reply(server, sock, 400, "Bad Request", "", 0, NULL, NULL, in.method,
          in.path, client);
      wipe(password, sizeof password);
      wipe(encoded, sizeof encoded);
      wipe(session_cookie, sizeof session_cookie);
      goto out;
    }
    form_ok = 1;
    if (strlen(user_key) + user_n >= sizeof user_key) {
      form_ok = 0;
    } else {
      memcpy(user_key + 2, username, user_n);
      user_key[2 + user_n] = '\0';
    }
    if (!form_ok || throttled(server, user_key) || throttled(server, addr_key)) {
      reply(server, sock, 429, "Too Many Requests", "", 0, NULL, NULL, in.method,
          in.path, client);
      wipe(password, sizeof password);
      wipe(username, sizeof username);
      wipe(encoded, sizeof encoded);
      wipe(session_cookie, sizeof session_cookie);
      goto out;
    }
    rc = gdefcore_account_login(catalog, keyring, server->root, sizeof server->root,
        username, user_n, password, pass_n, kSessionLife, &token, &token_n);
    wipe(password, sizeof password);
    wipe(username, sizeof username);
    if (rc != GDEFCORE_OK || token == NULL ||
        b64_encode((const unsigned char *)token, token_n, encoded, sizeof encoded,
            &encoded_n) != 0) {
      gdefcore_text_free(catalog, token);
      note_failure(server, user_key);
      note_failure(server, addr_key);
      {
        const char * page = gdefweb_admin_login_page(1);
        reply(server, sock, 401, "Unauthorized", page, strlen(page), NULL,
            "text/html; charset=utf-8", in.method, in.path, client);
      }
      wipe(encoded, sizeof encoded);
      wipe(session_cookie, sizeof session_cookie);
      goto out;
    }
    note_success(server, user_key);
    (void)gdefcore_account_check(catalog, request, keyring, server->root,
        sizeof server->root, token, token_n);
    if (cookie_line(server, encoded, 0, session_cookie, sizeof session_cookie) != 0) {
      gdefcore_text_free(catalog, token);
      reply(server, sock, 500, "Internal Server Error", "", 0, NULL, NULL,
          in.method, in.path, client);
      wipe(encoded, sizeof encoded);
      wipe(session_cookie, sizeof session_cookie);
      goto out;
    }
    cookies.values[0] = session_cookie;
    cookies.values[1] = NULL;
    /* The one session cookie is the whole sign-in. A person who has an admin
     * page to go to is sent to the first one, and which that is is the route's
     * own question (nav.c): a role's name is not asked. A grant made later needs
     * no new sign-in, because every page asks its route's check on each request. */
    if (!gdefweb_nav_landing(catalog, request, landing, sizeof landing)) {
      landing[0] = '\0';
    }
    gdefcore_text_free(catalog, token);
    reply_ex(server, sock, 303, "See Other", "", 0, &cookies, NULL, in.method,
        in.path, client, landing[0] != '\0' ? landing : "/");
    wipe(encoded, sizeof encoded);
    wipe(session_cookie, sizeof session_cookie);
    goto out;
  }
  if (span_eq(in.method, strlen(in.method), "POST") &&
      span_eq(in.path, strlen(in.path), "/logout")) {
    struct Cookies cookies;
    /* Signing out is a state change like any other: the Origin was checked
     * above. A live session also needs the signed token its own page carried,
     * and is then ended on the server (this session only), not only forgotten by
     * the browser. A cookie that names no live session has nothing to forge and
     * nothing to end: it is cleared all the same, and the server changes
     * nothing. */
    switch (gdefweb_admin_signout(catalog, request, keyring, server->root,
        sizeof server->root, session_value, in.body, in.body_len, in.ctype)) {
    case GDEFWEB_SIGNOUT_REFUSED:
      reply(server, sock, 403, "Forbidden", "", 0, NULL, NULL, in.method, in.path,
          client);
      goto out;
    case GDEFWEB_SIGNOUT_FAILED: {
      /* Not signed out, and not told they are: no cookie is cleared, and the
       * page says first that the session is still active. It is a fixed page
       * that asks nothing of the store, which is what failed. */
      const char * page = gdefweb_admin_signout_failed_page();
      reply(server, sock, 500, "Internal Server Error", page, strlen(page), NULL,
          "text/html; charset=utf-8", in.method, in.path, client);
      goto out;
    }
    case GDEFWEB_SIGNOUT_ENDED:
    case GDEFWEB_SIGNOUT_NO_SESSION:
    default:
      break;
    }
    /* The clearing cookie is the cookie, with the attributes it was set with. */
    if (cookie_line(server, "", 1, set_line, sizeof set_line) != 0) {
      reply(server, sock, 500, "Internal Server Error", "", 0, NULL, NULL,
          in.method, in.path, client);
      goto out;
    }
    cookies.values[0] = set_line;
    cookies.values[1] = NULL;
    reply_ex(server, sock, 303, "See Other", "", 0, &cookies, NULL, in.method,
        in.path, client, "/login");
    goto out;
  }
  if (span_eq(in.method, strlen(in.method), "GET") &&
      span_eq(in.path, strlen(in.path), "/login")) {
    const char * page = gdefweb_admin_login_page(0);
    reply(server, sock, 200, "OK", page, strlen(page), NULL,
        "text/html; charset=utf-8", in.method, in.path, client);
    goto out;
  }
  if (span_eq(in.method, strlen(in.method), "POST") &&
      span_eq(in.path, strlen(in.path), "/language")) {
    char tag[GDEFCORE_LANGUAGE_TAG_SIZE];
    size_t tag_n = 0;
    char to[GDEFCORE_LANGUAGE_PATH_MAX + 1];
    size_t to_n = 0;
    size_t who_n = 0;
    GDEFCORE_Language_Input input;
    if (gdefcore_request_principal(request, &who_n) != NULL &&
        !gdefweb_admin_form_ok(catalog, request, keyring, server->root,
            sizeof server->root, session_value, in.body, in.body_len, in.ctype,
            GDEFWEB_SWITCH_LANGUAGE_FORM)) {
      reply(server, sock, 403, "Forbidden", "", 0, NULL, NULL, in.method,
          in.path, client);
    } else if (form_pair(in.body, in.body_len, "language", tag, sizeof tag,
                   &tag_n) != 0 ||
        tag_n == 0 || strlen(tag) != tag_n ||
        form_pair(in.body, in.body_len, "to", to, sizeof to, &to_n) != 0 ||
        !gdefcore_language_path_relative(to, to_n)) {
      reply(server, sock, 400, "Bad Request", "", 0, NULL, NULL, in.method,
          in.path, client);
    } else {
      language_input(server, &in, key_src, key, key_len, &input);
      switch_language(server, sock, catalog, request, &input, tag, to,
          in.method, in.path, client);
    }
    goto out;
  }
  if (span_eq(in.path, strlen(in.path), "/account/language") &&
      (state_change || span_eq(in.method, strlen(in.method), "GET"))) {
    size_t who_n = 0;
    if (gdefcore_request_principal(request, &who_n) == NULL) {
      fixed_404(server, sock, in.method, in.path, client);
    } else if (!state_change) {
      struct GDEFWEB_Admin_Reply page;
      memset(&page, 0, sizeof page);
      if (gdefweb_admin_language_page(server->alloc, catalog, request, keyring,
              server->root, sizeof server->root, session_value, &page) != 0) {
        reply(server, sock, 500, "Internal Server Error", "", 0, NULL, NULL,
            in.method, in.path, client);
      } else {
        reply(server, sock, page.status, page.reason, page.body, page.len, NULL,
            page.type, in.method, in.path, client);
      }
      gcu_allocator_free(server->alloc, page.body);
    } else if (!span_eq(in.method, strlen(in.method), "POST")) {
      fixed_404(server, sock, in.method, in.path, client);
    } else if (!gdefweb_admin_form_ok(catalog, request, keyring, server->root,
                   sizeof server->root, session_value, in.body, in.body_len,
                   in.ctype, GDEFWEB_ACCOUNT_LANGUAGE_FORM)) {
      reply(server, sock, 403, "Forbidden", "", 0, NULL, NULL, in.method,
          in.path, client);
    } else {
      char tag[GDEFCORE_LANGUAGE_TAG_SIZE];
      size_t tag_n = 0;
      GDEFCORE_Language_Input input;
      if (form_pair(in.body, in.body_len, "language", tag, sizeof tag,
              &tag_n) != 0 ||
          strlen(tag) != tag_n) {
        reply(server, sock, 400, "Bad Request", "", 0, NULL, NULL, in.method,
            in.path, client);
      } else {
        language_input(server, &in, key_src, key, key_len, &input);
        switch_language(server, sock, catalog, request, &input, tag, "/",
            in.method, in.path, client);
      }
    }
    goto out;
  }
  if (span_eq(in.method, strlen(in.method), "GET") &&
      strncmp(in.path, "/assets/", sizeof "/assets/" - 1) == 0) {
    serve_asset(server, sock, catalog, &in, client);
    goto out;
  }
  if (span_eq(in.method, strlen(in.method), "GET")) {
    const char * asset = NULL;
    size_t asset_n = 0;
    const char * asset_type = NULL;
    if (gdefweb_admin_static(in.path, &asset, &asset_n, &asset_type)) {
      reply(server, sock, 200, "OK", asset, asset_n, NULL, asset_type, in.method,
          in.path, client);
      goto out;
    }
  }
  if (span_eq(in.method, strlen(in.method), "GET") && gdefweb_files_public_path(in.path)) {
    /* A file: the bytes go to whoever the core says may have them, as opaque
     * data that no browser runs or draws as the site. */
    struct GDEFWEB_Admin_Reply page;
    struct Extra pub;
    memset(&page, 0, sizeof page);
    memset(&pub, 0, sizeof pub);
    (void)gdefweb_admin_authenticated(catalog, request, keyring, server->root,
        sizeof server->root, session_value);
    if (gdefweb_files_public(&wiping, catalog, request, in.path, &page) != 0) {
      reply(server, sock, 500, "Internal Server Error", "", 0, NULL, NULL, in.method, in.path,
          client);
    } else {
      pub.csp = page.csp != NULL ? page.csp : gdefweb_public_csp();
      pub.nosniff = 1;
      pub.disposition = page.disposition[0] != '\0' ? page.disposition : NULL;
      reply_full(server, sock, page.status, page.reason, page.body, page.len, NULL, page.type,
          in.method, in.path, client, NULL, &pub);
    }
    gcu_allocator_free(&wiping, page.body);
    goto out;
  }
  if (span_eq(in.method, strlen(in.method), "GET") && gdefweb_views_public_path(route)) {
    /* A view's page: whoever is signed in sees the rows they may, anyone else
     * the rows that are public, through the same access filter. */
    struct GDEFWEB_Admin_Reply page;
    struct Extra pub = lang;
    memset(&page, 0, sizeof page);
    (void)gdefweb_admin_authenticated(catalog, request, keyring, server->root,
        sizeof server->root, session_value);
    if (gdefweb_views_public(&wiping, catalog, request, route, in.query, &page) != 0) {
      reply(server, sock, 500, "Internal Server Error", "", 0, NULL, NULL, in.method, in.path,
          client);
    } else {
      const char * policy = gdefweb_public_csp();
      pub.csp = policy;
      pub.nosniff = 1;
      pub.disposition = page.disposition[0] != '\0' ? page.disposition : NULL;
      reply_full(server, sock, page.status, page.reason, page.body, page.len, NULL, page.type,
          in.method, in.path, client, NULL, &pub);
    }
    gcu_allocator_free(&wiping, page.body);
    goto out;
  }
  if (gdefweb_admin_path(in.path) &&
      gdefweb_admin_authenticated(catalog, request, keyring, server->root,
          sizeof server->root, session_value)) {
    struct GDEFWEB_Admin_Reply page;
    memset(&page, 0, sizeof page);
    if (gdefweb_admin_serve(&wiping, catalog, request, keyring,
            server->root, sizeof server->root, in.method, in.path, session_value,
            in.body, in.body_len, in.ctype, &page, host_ours,
            &(struct HostOurs){server, catalog}) != 0) {
      reply(server, sock, 500, "Internal Server Error", "", 0, NULL, NULL,
          in.method, in.path, client);
    } else if (page.status == 404 && page.body == NULL &&
        span_eq(in.method, strlen(in.method), "GET")) {
      /* Byte for byte what a public path that is no page gets. */
      struct Extra pub = {.csp = gdefweb_public_csp()};
      reply_full(server, sock, 404, "Not Found", kFixed, strlen(kFixed), NULL,
          "text/plain; charset=utf-8", in.method, in.path, client, NULL, &pub);
    } else {
      reply_ex(server, sock, page.status, page.reason, page.body, page.len, NULL,
          page.type, in.method, in.path, client, page.location);
    }
    gcu_allocator_free(&wiping, page.body);
    goto out;
  }
  if (span_eq(in.method, strlen(in.method), "GET")) {
    const char * page_path = NULL;
    size_t page_n = 0;
    char * bytes = NULL;
    size_t bytes_n = 0;
    GDEFCORE_Routes * routes = NULL;
    render_path(route, &page_path, &page_n);
    /* A signed-in session is shown the messages it was left, if the layout
     * places the messages widget. */
    gdefweb_admin_bind_messages(catalog, request, keyring, server->root,
        sizeof server->root, session_value);
    /* The route trie of the modules enabled for this tenant: their routes, and
     * the contributors that choose a page's layout. The kernel's own
     * contributor, which offers the site's rules, is in every table. */
    if (gdefcore_routes_create(NULL, &routes) == GDEFCORE_OK) {
      if (gdefcore_routes_set_check(routes, gdefcore_access_route_check,
              catalog) != GDEFCORE_OK) {
        gdefcore_routes_destroy(routes);
        routes = NULL;
      }
    }
    if (routes != NULL && server->host != NULL) {
      size_t tenant_n = 0;
      const uint8_t * tenant = gdefcore_catalog_tenant(catalog, &tenant_n);
      char * err = NULL;
      size_t err_n = 0;
      (void)gdefcore_module_add_routes(server->host, tenant, tenant_n, NULL,
          routes, &err, &err_n);
      gdefcore_routes_free(routes, err);
      /* A module's route answers a path with its slash; an alias is spelled
       * without. The route is asked first. */
      rc = gdefcore_render_page(catalog, routes, request, route,
          strlen(route), GDEFCORE_RENDER_PAGE_FUEL, &bytes, &bytes_n);
      if (rc != GDEFCORE_OK && rc != GDEFCORE_ERR_OOM) {
        rc = gdefcore_render_page(catalog, routes, request, page_path, page_n,
            GDEFCORE_RENDER_PAGE_FUEL, &bytes, &bytes_n);
      }
    } else {
      rc = gdefcore_render_page(catalog, routes, request, page_path, page_n,
          GDEFCORE_RENDER_PAGE_FUEL, &bytes, &bytes_n);
    }
    gdefcore_routes_destroy(routes);
    if (lang.content_language != NULL) {
      vary_merge(request, vary, sizeof vary);
      lang.vary = vary[0] != '\0' ? vary : NULL;
    }
    {
      struct Extra pub = lang;
      pub.csp = gdefweb_public_csp();
      /* A page that drew nothing is no page. */
      if (rc == GDEFCORE_OK && bytes_n > 0) {
        reply_full(server, sock, 200, "OK", bytes, bytes_n, NULL,
            "text/html; charset=utf-8", in.method, in.path, client, NULL, &pub);
      } else if (rc == GDEFCORE_OK || rc == GDEFCORE_ERR_INVALID) {
        /* No page is at that path, or none the visitor may see. */
        reply_full(server, sock, 404, "Not Found", kFixed, strlen(kFixed),
            NULL, "text/plain; charset=utf-8", in.method, in.path, client,
            NULL, &pub);
      } else {
        reply(server, sock, 500, "Internal Server Error", "", 0, NULL, NULL,
            in.method, in.path, client);
      }
    }
    if (bytes != NULL) {
      wipe(bytes, bytes_n);
    }
    gdefcore_text_free(catalog, bytes);
    goto out;
  }
  reply(server, sock, 404, "Not Found", "", 0, NULL, NULL, in.method, in.path,
      client);
out:
  wipe(session_value, sizeof session_value);
  log_view_notes(id, request);
  gdefcore_request_destroy(request);
  gdefcore_catalog_destroy(catalog);
  gdefcore_inst_text_free(server->inst, placement);
  gdefcore_inst_text_free(server->inst, edition);
  gdefcore_inst_text_free(server->inst, status);
  in_free(server->alloc, &in);
  gcu_socket_close(sock);
}

/* One turn of the maintenance work for tenant @p id: a batch of its language
 * copies. *@p out_served is zero for a tenant the server would not serve,
 * which is left alone. */
static GDEFCORE_Result maintain_tenant(GDEFWEB_Server * server,
    const char * id, int * out_served, int * out_left) {
  GDEFCORE_Catalog * catalog = NULL;
  const uint8_t * tenant;
  size_t tenant_n = 0;
  GDEFCORE_Result rc;
  *out_served = 1;
  *out_left = 0;
  rc = gdefcore_inst_catalog_open(server->inst, id, strlen(id), &catalog);
  if (rc != GDEFCORE_OK) {
    return rc;
  }
  gdefcore_catalog_bind_host(catalog, server->host);
  tenant = gdefcore_catalog_tenant(catalog, &tenant_n);
  rc = gdefcore_schema_status(server->host, gdefcore_catalog_store(catalog),
      tenant, tenant_n, NULL, NULL);
  if (rc == GDEFCORE_ERR_MAINTENANCE || rc == GDEFCORE_ERR_UNSUPPORTED) {
    *out_served = 0;
    rc = GDEFCORE_OK;
  } else if (rc == GDEFCORE_OK) {
    rc = gdefcore_language_copies_run(catalog, 0, out_left);
  }
  gdefcore_catalog_destroy(catalog);
  return rc;
}

GDEFWEB_Result gdefweb_server_maintain(GDEFWEB_Server * server,
    int * out_remaining) {
  char ** ids = NULL;
  size_t count = 0;
  size_t tried;
  GDEFCORE_Result rc = GDEFCORE_OK;
  if (server == NULL || out_remaining == NULL) {
    return GDEFWEB_ERR_INVALID;
  }
  *out_remaining = 0;
  if (server->inst == NULL) {
    return GDEFWEB_OK;
  }
  /* A request waiting on its socket holds its catalog and the tenant's store as
   * it left them. Its turn is not interrupted; the work is done after it. */
  if (server->serving) {
    *out_remaining = 1;
    return GDEFWEB_OK;
  }
  rc = gdefcore_inst_tenants(server->inst, &ids, &count);
  if (rc != GDEFCORE_OK) {
    fprintf(stdout, "defiant-web maintain error=%d\n", (int)rc);
    fflush(stdout);
    return rc == GDEFCORE_ERR_OOM ? GDEFWEB_ERR_OOM : GDEFWEB_ERR_IO;
  }
  for (tried = 0; tried < count; tried++) {
    size_t at = server->maintain_next % count;
    int served = 0;
    int left = 0;
    server->maintain_next = at + 1;
    rc = maintain_tenant(server, ids[at], &served, &left);
    if (rc != GDEFCORE_OK) {
      fprintf(stdout, "defiant-web maintain tenant=%s error=%d\n", ids[at],
          (int)rc);
      fflush(stdout);
    }
    /* A failed batch is tried again on the tenant's next turn, and does not
     * by itself keep the host from resting until then. */
    server->maintain_quiet = left ? 0 : server->maintain_quiet + 1;
    if (served) {
      break;
    }
  }
  gdefcore_inst_tenants_free(server->inst, ids, count);
  *out_remaining = server->maintain_quiet < count;
  if (!*out_remaining) {
    server->maintain_quiet = 0;
  }
  if (rc == GDEFCORE_OK) {
    return GDEFWEB_OK;
  }
  return rc == GDEFCORE_ERR_OOM ? GDEFWEB_ERR_OOM : GDEFWEB_ERR_IO;
}

static void serve_fiber(void * arg) {
  GDEFWEB_Server * server = (GDEFWEB_Server *)arg;
  GCU_Socket * sock;
  GCU_Socket_Address peer;
  gcu_loop_op_init(&server->op, NULL, NULL);
  if (gcu_loop_accept(server->loop, &server->op, server->listener) !=
          GCU_LOOP_OK ||
      gcu_loop_fiber_wait(&server->op) != GCU_LOOP_OK ||
      server->op.result.status != GCU_LOOP_OK ||
      server->op.result.accepted == NULL) {
    server->done = 1;
    return;
  }
  sock = server->op.result.accepted;
  peer = server->op.result.peer;
  server->serving = 1;
  serve_connection(server, sock, &peer);
  server->serving = 0;
  server->done = 1;
}

GDEFWEB_Result gdefweb_server_accept_one(GDEFWEB_Server * server) {
  if (server == NULL || server->listener == NULL || server->loop == NULL) {
    return GDEFWEB_ERR_INVALID;
  }
  if (server->fiber != NULL) {
    if (!gcu_fiber_is_finished(server->fiber)) {
      return GDEFWEB_ERR_BUSY;
    }
    gcu_fiber_destroy(server->fiber);
    server->fiber = NULL;
  }
  server->done = 0;
  server->serving = 0;
  if (gcu_fiber_create(&server->fiber, serve_fiber, server, kStack, NULL) !=
      GCU_FIBER_OK) {
    return GDEFWEB_ERR_OOM;
  }
  if (gcu_fiber_switch_to(server->fiber) != GCU_FIBER_OK) {
    gcu_fiber_destroy(server->fiber);
    server->fiber = NULL;
    return GDEFWEB_ERR_IO;
  }
  return GDEFWEB_OK;
}

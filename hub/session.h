/* The managed service loads only the verifiers. A session cookie is a keyed
 * hash of one, so it survives restarts and ends when the browser drops it or
 * the admin key or viewer password changes. */
static u8 admin_digest[32];
static int admin_enabled;
static u64 next_attempt;

/* Header values remain bounded by the terminating CRLF. */
static const char *field(const char *request, const char *name) {
  for (const char *p = request; *p; p++) {
    if (*p != '\n')
      continue;
    const char *s = p + 1, *n = name;
    while (*n && (*s | 32) == *n)
      ++s, ++n;
    if (!*n && *s == ':') {
      do
        ++s;
      while (*s == ' ' || *s == '\t');
      return s;
    }
  }
  return "";
}

#include "viewer.h"

#define COOKIE "__Host-quectop="
static void session_id(u8 id[32], enum role role) {
  static const char label[] = "quectop session";
  crypto_blake2b_keyed(id, 32, role == ROLE_ADMIN ? admin_digest : viewer + 32,
                       32, (const u8 *)label, sizeof(label) - 1);
}

/* ROLE_GUEST when the request carries no valid session cookie. */
static enum role session_role(const char *request) {
  const char *p = field(request, "cookie");
  while (*p && *p != '\r') {
    const char *start = p;
    while (*p && *p != ';' && *p != '\r')
      p++;
    if (p - start == sizeof(COOKIE) - 1 + 64 && prefix(start, COOKIE)) {
      u8 id[32], expected[32];
      enum role role = ROLE_GUEST;
      if (from_hex(id, start + sizeof(COOKIE) - 1)) {
        session_id(expected, ROLE_ADMIN);
        if (admin_enabled && !crypto_verify32(id, expected))
          role = ROLE_ADMIN;
        session_id(expected, ROLE_VIEWER);
        if (viewer_mode == VIEWER_PASSWORD && !crypto_verify32(id, expected))
          role = ROLE_VIEWER;
      }
      crypto_wipe(expected, sizeof(expected));
      return role;
    }
    if (*p != ';')
      break;
    do
      ++p;
    while (*p == ' ');
  }
  return ROLE_GUEST;
}

static void session_reply(struct client *c, const char *status, const char *id,
                          const char *type, const char *body) {
  char *p = append(c->buffer, "HTTP/1.1 ");
  p = append(p, status);
  p = append(
      p, "\r\nCache-Control: no-store\r\nConnection: close\r\n"
         "Content-Security-Policy: default-src 'self'; frame-ancestors 'none'; "
         "form-action 'none'\r\n"
         "Referrer-Policy: no-referrer\r\nX-Content-Type-Options: nosniff\r\n");
  if (id) {
    p = append(p, "Set-Cookie: " COOKIE);
    p = append(p, id);
    p = append(p, "; Path=/; Secure; HttpOnly; SameSite=Strict; Max-Age=");
    p = append(p, *id ? "34560000\r\n" : "0\r\n"); /* 400 days, the browser cap */
  }
  p = append(p, "Content-Type: ");
  p = append(p, type);
  p = append(p, "\r\nContent-Length: ");
  p = decimal(p, (u32)length(body));
  p = append(p, "\r\n\r\n");
  p = append(p, body);
  c->head_bytes = (u32)(p - c->buffer);
  c->remaining = 0;
}

static void login(struct client *c) {
  const char *key = field(c->buffer, "x-quectop-key");
  u8 digest[32];
  int n = password_length(key);
  int admin = n == 72 && prefix(key, "qtadmin_");
  /* Only passwords can be guessed, so only they wait. */
  if (!admin && clock_ns(1) < next_attempt) {
    respond(c, "429 Too Many Requests", 0, 0, 1);
    return;
  }
  int ok = 0;
  if (admin) {
    crypto_blake2b(digest, 32, (const u8 *)key, 72);
    ok = !crypto_verify32(digest, admin_digest);
  } else if (n > 0 && viewer_mode == VIEWER_PASSWORD &&
             viewer_hash(digest, viewer, key, (u32)n))
    ok = !crypto_verify32(digest, viewer + 32);
  crypto_wipe(digest, sizeof(digest));
  crypto_wipe(c->buffer, c->have);
  if (!ok) {
    if (!admin)
      next_attempt = clock_ns(1) + 1000000000ULL;
    respond(c, "401 Unauthorized", 0, 0, 1);
    return;
  }
  u8 session[32];
  char id[65];
  session_id(session, admin ? ROLE_ADMIN : ROLE_VIEWER);
  as_hex(id, session);
  crypto_wipe(session, sizeof(session));
  session_reply(c, "200 OK", id, "text/plain", "");
  crypto_wipe(id, sizeof(id));
}

static void devices_api(struct client *c);
static int dashboard_access(struct client *c) {
  const char *r = c->buffer;
  if (!admin_enabled) {
    respond(c, "403 Forbidden", 0, 0, 1);
    return 0;
  }
  enum role role = session_role(r);
  if (prefix(r, "POST /login ") || prefix(r, "POST /logout ")) {
    if (!prefix(field(r, "sec-fetch-site"), "same-origin\r\n") ||
        !prefix(field(r, "x-quectop"), "1\r\n"))
      respond(c, "403 Forbidden", 0, 0, 1);
    else if (prefix(r, "POST /login "))
      login(c);
    else
      session_reply(c, "200 OK", "", "text/plain", "");
    return 0;
  }
  if (prefix(r, "GET /style.css "))
    return 1;
  if (prefix(r, "GET /login.js ")) {
    session_reply(
        c, "200 OK", 0, "application/javascript",
        "const d=document.documentElement.dataset;"
        "d.theme=matchMedia('(prefers-color-scheme: dark)').matches?'dark':'light';"
        "try{d.theme=localStorage.getItem('quectop-theme')||d.theme;"
        "d.font=localStorage.getItem('quectop-font')||''}catch{}"
        "const f=document.querySelector('form'),k=f.elements.key,m=document."
        "querySelector('[role=status]');"
        "if(!isSecureContext){k.disabled=true;m.textContent='Use HTTPS or "
        "localhost.'}"
        "f.onsubmit=async e=>{e.preventDefault();if(!isSecureContext)return;"
        "try{const r=await "
        "fetch('/login',{method:'POST',redirect:'error',headers:{"
        "'X-Quectop':'1','X-Quectop-Key':k.value.trim()}});"
        "if(r.ok)location.replace(location.pathname==='/login'?'/"
        "':location.href);"
        "else m.textContent=r.status===429?'Wait a second and retry.':'Sign-in "
        "failed.'}"
        "catch{m.textContent='Cannot reach hub.'}finally{k.value=''}}");
    return 0;
  }
  if (prefix(r, "GET /login ") ||
      (!role && viewer_mode != VIEWER_OPEN &&
       (prefix(r, "GET / ") || prefix(r, "GET /?") ||
        prefix(r, "GET /index.html ")))) {
    session_reply(
        c, "200 OK", 0, "text/html; charset=utf-8",
        "<!doctype html><meta name=viewport "
        "content='width=device-width,initial-scale=1'>"
        "<title>Sign in - quectop</title><link rel=stylesheet href=/style.css>"
        "<body class=signin><main class=panel>"
        "<h1 class=brand>quectop</h1>"
        "<form method=post><label>Password or admin key<input type=password name=key "
        "autofocus autocomplete=current-password required></label>"
        "<button class=primary>Sign in</button></form><p role=status></p>"
        "</main><script "
        "src=/login.js></script>");
    return 0;
  }
  int setting = prefix(r, "POST /admin/viewer ") ||
                prefix(r, "POST /admin/viewer/disable ");
  if (setting || prefix(r, "GET /admin/viewer ") ||
      prefix(r, "GET /admin/address ") || prefix(r, "GET /admin/devices ") || prefix(r, "POST /admin/add ") ||
      prefix(r, "POST /admin/renew ") || prefix(r, "POST /admin/revoke ")) {
    if (role != ROLE_ADMIN || !prefix(field(r, "sec-fetch-site"), "same-origin\r\n") ||
        !prefix(field(r, "x-quectop"), "1\r\n"))
      respond(c, "403 Forbidden", 0, 0, 1);
    else if (setting) {
      const char *status = change_viewer(r);
      crypto_wipe(c->buffer, c->have);
      session_reply(c, status, 0, "text/plain", "");
    } else if (prefix(r, "GET /admin/viewer "))
      session_reply(c, "200 OK", 0, "text/plain",
                    (const char *[]){"off", "on", "open"}[viewer_mode]);
    else
      devices_api(c);
    return 0;
  }
  if (role || viewer_mode == VIEWER_OPEN) {
    c->role = role;
    return 1;
  }
  respond(c, "401 Unauthorized", 0, 0, 1);
  return 0;
}

/*
 * SPDX-FileCopyrightText: 2026 Alexander Ettl
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * pam_pressmatch_dual — Lid-Aware Simultaneous Multi-Reader PAM Module for fprintd
 *
 * Arms ALL connected fprintd fingerprint readers that have enrolled prints for the user
 * in parallel over a single GDBus main loop. Whichever reader produces the first
 * `verify-match` immediately cancels the others and unlocks.
 *
 * Ergonomic lid awareness:
 *   Reads /proc/acpi/button/lid/LID0/state (or any lid subdir state file).
 *   When the laptop lid is CLOSED, internal built-in sensors (e.g. ElanTech power button)
 *   are automatically skipped so external USB hub readers (e.g. FocalTech FT9201) answer
 *   instantly without wasting USB polls on an unreachable sensor.
 *
 * Build PAM module:
 *   gcc -O2 -shared -fPIC -Wall -Wextra pam_pressmatch_dual.c \
 *       $(pkg-config --cflags --libs gio-2.0) /usr/lib/x86_64-linux-gnu/libpam.so.0 \
 *       -o pam_pressmatch_dual.so
 *
 * Build standalone CLI tester:
 *   gcc -O2 -Wall -Wextra -DDUAL_CLI_TEST pam_pressmatch_dual.c \
 *       $(pkg-config --cflags --libs gio-2.0) -o dual_unlock_test
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <gio/gio.h>
#include <glib.h>
#include <glib-unix.h>
#include <pwd.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>

/* Standard Linux-PAM ABI declarations (matches libpam.so.0 on x86_64 Ubuntu/Kubuntu) */
#ifndef DUAL_CLI_TEST
typedef struct pam_handle pam_handle_t;
#define PAM_SUCCESS           0
#define PAM_AUTH_ERR          7
#define PAM_AUTHINFO_UNAVAIL  9
#define PAM_IGNORE            25
#define PAM_SERVICE           1
#define PAM_CONV              5
#define PAM_TEXT_INFO         4
#define PAM_ERROR_MSG         3
#define PAM_PROMPT_ECHO_OFF   1
#define PAM_AUTHTOK           6

struct pam_message {
  int msg_style;
  const char *msg;
};
struct pam_response {
  char *resp;
  int resp_retcode;
};
struct pam_conv {
  int (*conv)(int num_msg, const struct pam_message **msg,
              struct pam_response **resp, void *appdata_ptr);
  void *appdata_ptr;
};

extern int pam_get_user (pam_handle_t *pamh, const char **user, const char *prompt);
extern int pam_get_item (const pam_handle_t *pamh, int item_type, const void **item);
extern int pam_set_item (pam_handle_t *pamh, int item_type, const void *item);

static void
send_pam_msg (pam_handle_t *pamh, int style, const char *text)
{
  const void *item = NULL;
  if (!pamh || !text)
    return;
  if (pam_get_item (pamh, PAM_CONV, &item) != PAM_SUCCESS || !item)
    return;
  const struct pam_conv *conv = (const struct pam_conv *) item;
  if (!conv->conv)
    return;
  struct pam_message msg = { .msg_style = style, .msg = text };
  const struct pam_message *msgs[1] = { &msg };
  struct pam_response *resp = NULL;
  conv->conv (1, msgs, &resp, conv->appdata_ptr);
  if (resp)
    {
      free (resp[0].resp);
      free (resp);
    }
}

/* Ask the application for the password once. Returns a malloc'd string
 * (possibly empty) or NULL when the conversation failed. */
static char *
ask_pam_password (pam_handle_t *pamh)
{
  const void *item = NULL;
  if (pam_get_item (pamh, PAM_CONV, &item) != PAM_SUCCESS || !item)
    return NULL;
  const struct pam_conv *conv = (const struct pam_conv *) item;
  if (!conv->conv)
    return NULL;
  struct pam_message msg = { .msg_style = PAM_PROMPT_ECHO_OFF, .msg = "Password: " };
  const struct pam_message *msgs[1] = { &msg };
  struct pam_response *resp = NULL;
  if (conv->conv (1, msgs, &resp, conv->appdata_ptr) != PAM_SUCCESS || !resp)
    {
      free (resp);
      return NULL;
    }
  char *pw = resp[0].resp ? resp[0].resp : strdup ("");
  free (resp);
  return pw;
}
#endif

static gboolean
is_laptop_lid_closed (void)
{
  DIR *d = opendir ("/proc/acpi/button/lid");
  if (!d)
    return FALSE;
  struct dirent *ent;
  gboolean closed = FALSE;
  while ((ent = readdir (d)) != NULL)
    {
      if (ent->d_name[0] == '.')
        continue;
      g_autofree char *p = g_strdup_printf ("/proc/acpi/button/lid/%s/state", ent->d_name);
      g_autofree char *contents = NULL;
      if (g_file_get_contents (p, &contents, NULL, NULL) && contents)
        {
          if (strstr (contents, "closed") != NULL)
            {
              closed = TRUE;
              break;
            }
        }
    }
  closedir (d);
  return closed;
}

static gboolean
is_internal_builtin_reader (const char *dev_name)
{
  if (!dev_name)
    return FALSE;
  return (strstr (dev_name, "ElanTech") != NULL || strstr (dev_name, "ELAN") != NULL);
}

typedef struct _DualCtx DualCtx;
static void pm_log (const char *fmt, ...) G_GNUC_PRINTF (1, 2);

typedef struct {
  DualCtx    *ctx;
  char       *path;
  char       *name;
  GDBusProxy *proxy;
  gulong      sig_id;
  gulong      prop_sig_id;
  gboolean    claimed;
  gboolean    verifying;
  gboolean    disabled;
} ActiveDev;

struct _DualCtx {
  GMainContext    *mctx;
  GMainLoop       *loop;
  GDBusConnection *bus;
  const char      *username;
  const char      *service;
  uid_t            target_uid;
  gboolean         has_uid;
  gboolean         lid_closed;
  gboolean         skipped_for_lid;
  gboolean         builtin_only;
  gboolean         quiet;
  GPtrArray       *devs;       /* ActiveDev* */
  int              max_tries;
  int              tries_used;
  int              result;     /* 0=match, 1=auth_err, 2=unavail/timeout, 3=rearm, 4=cancel, 5=lid_rearm */
  char            *winner_name;
  char            *winner_path;
  gint64           t_start_us;
  gdouble          unlock_ms;
  GSource         *timeout_src;
  /* login-screen mode (option `greeter`): status goes to the greeter theme as
   * machine-readable "pressmatch:" info messages, and the theme can cancel a
   * pending attempt by creating cancel_file */
  gboolean         greeter;
  const char      *cancel_file;
  gboolean         armed_any;
#ifndef DUAL_CLI_TEST
  pam_handle_t    *pamh;
#endif
};

typedef struct {
  gboolean    enabled;
  const char *cancel_file;
  gboolean    armed_any;       /* out: at least one reader was armed */
  gboolean    skipped_for_lid; /* out: enrolled built-in reader skipped while lid closed */
  gboolean    had_enrolled;    /* out: enrolled reader existed even if Claim failed transiently */
} GreeterOpts;

static gboolean
user_has_fprint_dir (const char *username)
{
  if (!username || !*username || strchr (username, '/'))
    return FALSE;
  g_autofree char *path = g_strdup_printf ("/var/lib/fprint/%s", username);
  DIR *d = opendir (path);
  if (!d)
    return FALSE;
  gboolean found = FALSE;
  struct dirent *ent;
  while ((ent = readdir (d)) != NULL)
    {
      if (ent->d_name[0] != '.')
        {
          found = TRUE;
          break;
        }
    }
  closedir (d);
  return found;
}

static gboolean
wait_retry_delay_ms (int delay_ms, const char *cancel_file, gint64 deadline_us)
{
  gint64 end_us = g_get_monotonic_time () + (gint64) delay_ms * 1000;
  if (deadline_us > 0 && deadline_us < end_us)
    end_us = deadline_us;
  while (g_get_monotonic_time () < end_us)
    {
      struct stat st;
      if (cancel_file && lstat (cancel_file, &st) == 0)
        {
          pm_log ("cancel requested during retry wait via %s", cancel_file);
          return TRUE;
        }
      gint64 rem = end_us - g_get_monotonic_time ();
      if (rem <= 0)
        break;
      g_usleep ((gulong) (rem < 100000 ? rem : 100000));
    }
  return FALSE;
}

/* status for the login-screen theme; ignored by other front ends */
static void G_GNUC_PRINTF (2, 3)
greeter_token (const DualCtx *ctx, const char *fmt, ...)
{
  if (!ctx || !ctx->greeter)
    return;
  va_list ap;
  va_start (ap, fmt);
  g_autofree char *body = g_strdup_vprintf (fmt, ap);
  va_end (ap);
#ifdef DUAL_CLI_TEST
  printf ("  <greeter> pressmatch:%s\n", body);
  fflush (stdout);
#else
  g_autofree char *msg = g_strconcat ("pressmatch:", body, NULL);
  send_pam_msg (ctx->pamh, PAM_TEXT_INFO, msg);
#endif
}

/* Why the last ELAN press failed, as written by the elanpress driver to
 * /run/pressmatch/elan-hint ("hint=<code> ..."). Only trusted if written in
 * the last few seconds, i.e. for the failure being reported right now. */
typedef struct {
  const char *code;
  const char *text;
} PressHint;

static const PressHint press_hints[] = {
  { "too_light",  "Press firmer, cover the sensor" },
  { "too_hard",   "Press more gently" },
  { "off_center", "Center your finger on the sensor" },
  { "moving",     "Hold still until it reacts" },
  { "dry",        "Wipe your finger and the sensor" },
  { "wrong_area", "Place it like during setup" },
};

static const PressHint *
read_press_hint (const char *dev_name)
{
  struct stat st;
  g_autofree char *contents = NULL;

  if (!dev_name || !(strstr (dev_name, "ElanTech") || strstr (dev_name, "ELAN")))
    return NULL;
  if (stat ("/run/pressmatch/elan-hint", &st) != 0 || time (NULL) - st.st_mtime > 3)
    return NULL;
  if (!g_file_get_contents ("/run/pressmatch/elan-hint", &contents, NULL, NULL))
    return NULL;
  for (guint i = 0; i < G_N_ELEMENTS (press_hints); i++)
    {
      g_autofree char *key = g_strdup_printf ("hint=%s ", press_hints[i].code);
      if (g_str_has_prefix (contents, key))
        return &press_hints[i];
    }
  return NULL;
}

/* the greeter asks for a pending attempt to stop (e.g. a password was entered) */
static gboolean
on_cancel_poll (gpointer user_data)
{
  DualCtx *ctx = (DualCtx *) user_data;
  struct stat st;
  if (ctx->cancel_file && lstat (ctx->cancel_file, &st) == 0)
    {
      pm_log ("cancel requested via %s", ctx->cancel_file);
      ctx->result = 4;
      if (g_main_loop_is_running (ctx->loop))
        g_main_loop_quit (ctx->loop);
      return G_SOURCE_REMOVE;
    }
  return G_SOURCE_CONTINUE;
}

static const char *
short_reader_label (const char *dev_name)
{
  if (!dev_name)
    return "Reader";
  if (strstr (dev_name, "ElanTech") || strstr (dev_name, "ELAN"))
    return "ELAN";
  if (strstr (dev_name, "FT9201") || strstr (dev_name, "Focal"))
    return "FT9201";
  return dev_name;
}

static void
emit_hud_json (const DualCtx *ctx, const char *json)
{
  if (!ctx || !ctx->has_uid || ctx->quiet || !json)
    return;

  int fd = socket (AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
  if (fd < 0)
    return;

  struct sockaddr_un addr;
  memset (&addr, 0, sizeof (addr));
  addr.sun_family = AF_UNIX;
  snprintf (addr.sun_path, sizeof (addr.sun_path),
            "/run/user/%u/pressmatch-hud.sock", (unsigned int) ctx->target_uid);
  (void) sendto (fd, json, strlen (json), MSG_DONTWAIT | MSG_NOSIGNAL,
                 (const struct sockaddr *) &addr, sizeof (addr));
  close (fd);
}

static void
json_append_escaped (GString *out, const char *s)
{
  g_string_append_c (out, '"');
  if (s)
    {
      for (const unsigned char *p = (const unsigned char *) s; *p; p++)
        {
          if (*p == '"' || *p == '\\')
            {
              g_string_append_c (out, '\\');
              g_string_append_c (out, (gchar) *p);
            }
          else if (*p < 0x20)
            {
              g_string_append_printf (out, "\\u%04x", *p);
            }
          else
            {
              g_string_append_c (out, (gchar) *p);
            }
        }
    }
  g_string_append_c (out, '"');
}

static void
emit_hud_armed (const DualCtx *ctx)
{
  if (!ctx || !ctx->has_uid || ctx->quiet)
    return;
  GString *payload = g_string_new ("{\"state\":\"armed\",\"readers\":[");
  gboolean first = TRUE;
  for (guint i = 0; i < ctx->devs->len; i++)
    {
      ActiveDev *ad = g_ptr_array_index (ctx->devs, i);
      if (ad->verifying && !ad->disabled)
        {
          if (!first)
            g_string_append_c (payload, ',');
          json_append_escaped (payload, short_reader_label (ad->name));
          first = FALSE;
        }
    }
  g_string_append (payload, "],\"service\":");
  json_append_escaped (payload, ctx->service ? ctx->service : "pam");
  g_string_append_printf (payload, ",\"max_tries\":%d}", ctx->max_tries);
  emit_hud_json (ctx, payload->str);
  g_string_free (payload, TRUE);
}

static void
on_dev_props_changed (GDBusProxy *proxy,
                      GVariant   *changed_properties,
                      GStrv       invalidated_properties,
                      gpointer    user_data)
{
  (void) proxy;
  (void) invalidated_properties;
  ActiveDev *ad = (ActiveDev *) user_data;
  DualCtx *ctx = ad ? ad->ctx : NULL;
  if (!ctx || !changed_properties || ctx->result == 0)
    return;

  gboolean present = FALSE;
  if (g_variant_lookup (changed_properties, "finger-present", "b", &present) && present)
    {
      const char *label = short_reader_label (ad->name);
      GString *payload = g_string_new ("{\"state\":\"scanning\",\"device\":");
      json_append_escaped (payload, label);
      g_string_append (payload, ",\"service\":");
      json_append_escaped (payload, ctx->service ? ctx->service : "pam");
      g_string_append_c (payload, '}');
      emit_hud_json (ctx, payload->str);
      g_string_free (payload, TRUE);
      if (ctx->greeter)
        greeter_token (ctx, "scanning:%s", label);
#ifndef DUAL_CLI_TEST
      else if (!ctx->quiet)
        {
          g_autofree char *msg = g_strdup_printf ("Scanning fingerprint on %s…", label);
          send_pam_msg (ctx->pamh, PAM_TEXT_INFO, msg);
        }
#endif
    }
}

static void
pm_log (const char *fmt, ...)
{
  va_list ap;
  va_start (ap, fmt);
  g_autofree char *msg = g_strdup_vprintf (fmt, ap);
  va_end (ap);
#ifdef DUAL_CLI_TEST
  fprintf (stderr, "[dual] %s\n", msg);
  fflush (stderr);
#else
  syslog (LOG_AUTHPRIV | LOG_INFO, "pam_pressmatch_dual: %s", msg);
#endif
}

static gboolean
restart_device_timer (gpointer data)
{
  ActiveDev *ad = (ActiveDev *) data;
  if (!ad || ad->disabled || !ad->claimed || ad->ctx->result == 0)
    return G_SOURCE_REMOVE;

  g_autoptr(GError) err = NULL;
  g_autoptr(GVariant) r = g_dbus_proxy_call_sync (
    ad->proxy, "VerifyStart", g_variant_new ("(s)", "any"),
    G_DBUS_CALL_FLAGS_NONE, 3000, NULL, &err);
  if (r)
    {
      ad->verifying = TRUE;
      pm_log ("re-armed '%s' (%s)", ad->name, ad->path);
    }
  else
    {
      ad->disabled = TRUE;
      pm_log ("re-arm VerifyStart failed on '%s' (%s): %s",
              ad->name, ad->path, err ? err->message : "unknown");
    }
  return G_SOURCE_REMOVE;
}

static void
on_verify_status (GDBusProxy  *proxy,
                  const gchar *sender_name,
                  const gchar *signal_name,
                  GVariant    *parameters,
                  gpointer     user_data)
{
  (void) proxy;
  (void) sender_name;
  ActiveDev *ad = (ActiveDev *) user_data;
  DualCtx *ctx = ad->ctx;

  if (g_strcmp0 (signal_name, "VerifyStatus") != 0)
    return;

  const gchar *status = NULL;
  gboolean done = FALSE;
  g_variant_get (parameters, "(&sb)", &status, &done);

  pm_log ("signal VerifyStatus dev='%s' path=%s status=%s done=%d tries=%d/%d",
          ad->name, ad->path, status ? status : "?", done ? 1 : 0,
          ctx->tries_used, ctx->max_tries);

  if (done)
    ad->verifying = FALSE;

  if (g_strcmp0 (status, "verify-match") == 0)
    {
      ctx->result = 0;
      ctx->winner_name = g_strdup (ad->name);
      ctx->winner_path = g_strdup (ad->path);
      ctx->unlock_ms = (g_get_monotonic_time () - ctx->t_start_us) / 1000.0;
      greeter_token (ctx, "match:%s", short_reader_label (ad->name));
      {
        GString *payload = g_string_new ("{\"state\":\"match\",\"device\":");
        json_append_escaped (payload, short_reader_label (ad->name));
        g_string_append_printf (payload, ",\"ms\":%.0f,\"service\":", ctx->unlock_ms);
        json_append_escaped (payload, ctx->service ? ctx->service : "pam");
        g_string_append_c (payload, '}');
        emit_hud_json (ctx, payload->str);
        g_string_free (payload, TRUE);
      }
      if (g_main_loop_is_running (ctx->loop))
        g_main_loop_quit (ctx->loop);
      return;
    }

  /* Retry results mean the reader got nothing it could score (too light or
   * partial a touch, too little ridge contrast). They are not a match attempt,
   * so they do not use up a try: the user just gets told what to fix. */
  const PressHint *hint = NULL;
  if (g_strcmp0 (status, "verify-no-match") == 0 || g_str_has_prefix (status, "verify-retry") ||
      g_strcmp0 (status, "verify-swipe-too-short") == 0 ||
      g_strcmp0 (status, "verify-finger-not-centered") == 0 ||
      g_strcmp0 (status, "verify-remove-and-retry") == 0)
    {
      hint = read_press_hint (ad->name);
      if (hint)
        pm_log ("press hint for '%s': %s", ad->name, hint->code);
    }

  gboolean is_retry = g_strcmp0 (status, "verify-retry-scan") == 0 ||
                      g_strcmp0 (status, "verify-swipe-too-short") == 0 ||
                      g_strcmp0 (status, "verify-finger-not-centered") == 0 ||
                      g_strcmp0 (status, "verify-remove-and-retry") == 0;
  if (is_retry)
    {
      const char *label = short_reader_label (ad->name);
      GString *payload = g_string_new ("{\"state\":\"partial\",\"device\":");
      json_append_escaped (payload, label);
      g_string_append (payload, ",\"status\":");
      json_append_escaped (payload, status);
      if (hint)
        {
          g_string_append (payload, ",\"hint\":");
          json_append_escaped (payload, hint->text);
        }
      g_string_append (payload, ",\"service\":");
      json_append_escaped (payload, ctx->service ? ctx->service : "pam");
      g_string_append_c (payload, '}');
      emit_hud_json (ctx, payload->str);
      g_string_free (payload, TRUE);
      greeter_token (ctx, "partial:%s:%s", label, hint ? hint->code : "too_light");
#ifdef DUAL_CLI_TEST
      printf ("  [%s] %s (not counted)\n", ad->name, status);
      fflush (stdout);
#else
      if (!ctx->greeter && !ctx->quiet)
        {
          g_autofree char *msg = hint
            ? g_strdup_printf ("Touch not read — %s", hint->text)
            : g_strdup_printf ("Cover the whole %s sensor with your finger and hold", label);
          send_pam_msg (ctx->pamh, PAM_TEXT_INFO, msg);
        }
#endif
    }

  if (g_strcmp0 (status, "verify-no-match") == 0 || is_retry)
    {
      if (!is_retry)
        ctx->tries_used++;
      if (!is_retry)
      {
        GString *payload = g_string_new ("{\"state\":\"retry\",\"device\":");
        json_append_escaped (payload, short_reader_label (ad->name));
        g_string_append_printf (payload, ",\"tries\":%d,\"max_tries\":%d,\"status\":",
                                ctx->tries_used, ctx->max_tries);
        json_append_escaped (payload, status ? status : "verify-no-match");
        if (hint)
          {
            g_string_append (payload, ",\"hint\":");
            json_append_escaped (payload, hint->text);
          }
        g_string_append (payload, ",\"service\":");
        json_append_escaped (payload, ctx->service ? ctx->service : "pam");
        g_string_append_c (payload, '}');
        emit_hud_json (ctx, payload->str);
        g_string_free (payload, TRUE);
      }
#ifdef DUAL_CLI_TEST
      printf ("  [%s] %s (attempt %d/%d)\n", ad->name, status, ctx->tries_used, ctx->max_tries);
      fflush (stdout);
#else
      if (!is_retry && !ctx->greeter && !ctx->quiet && ctx->tries_used < ctx->max_tries)
        {
          g_autofree char *msg = hint
            ? g_strdup_printf ("Failed to match fingerprint — %s", hint->text)
            : g_strdup ("Failed to match fingerprint — try again on either reader");
          send_pam_msg (ctx->pamh, PAM_TEXT_INFO, msg);
        }
#endif
      if (!is_retry)
        greeter_token (ctx, "retry:%d:%d:%s:%s", ctx->tries_used, ctx->max_tries,
                       short_reader_label (ad->name), hint ? hint->code : "");
      if (ctx->tries_used >= ctx->max_tries)
        {
#ifndef DUAL_CLI_TEST
          if (!ctx->greeter && !ctx->quiet)
            send_pam_msg (ctx->pamh, PAM_TEXT_INFO,
                          "Fingerprint declined after too many attempts — use your password");
#endif
          ctx->result = 1;
          if (g_main_loop_is_running (ctx->loop))
            g_main_loop_quit (ctx->loop);
          return;
        }
      /* Stop & re-arm this reader on our private GMainContext while the other reader stays armed */
      g_autoptr(GError) err = NULL;
      g_autoptr(GVariant) st = g_dbus_proxy_call_sync (
        ad->proxy, "VerifyStop", NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, &err);
      if (!st)
        pm_log ("VerifyStop after %s on '%s' returned: %s",
                status, ad->name, err ? err->message : "err");
      /* Give the sensor 150 ms to finish stop/idle before re-arming */
      GSource *tsrc = g_timeout_source_new (150);
      g_source_set_callback (tsrc, restart_device_timer, ad, NULL);
      g_source_attach (tsrc, ctx->mctx);
      g_source_unref (tsrc);
      return;
    }

  /* Unknown/disconnected error on one reader (e.g. USB suspend/resume or unplug):
   * disable this reader; keep going if another reader is still alive. If all readers
   * dropped, return result=3 so lockscreen mode (timeout <= 0) can re-arm cleanly
   * after USB wakes back up. */
  if (done)
    {
      ad->disabled = TRUE;
      pm_log ("disabled '%s' (%s) after terminal status=%s",
              ad->name, ad->path, status ? status : "?");
      gboolean any_alive = FALSE;
      for (guint i = 0; i < ctx->devs->len; i++)
        {
          ActiveDev *other = g_ptr_array_index (ctx->devs, i);
          if (!other->disabled && other->claimed)
            any_alive = TRUE;
        }
      if (!any_alive && g_main_loop_is_running (ctx->loop))
        {
          ctx->result = 3;
          g_main_loop_quit (ctx->loop);
        }
    }
}

static ActiveDev *
try_claim_device (DualCtx *ctx, const char *obj_path, gboolean *had_enrolled_io)
{
  /* Avoid duplicate arming of the same object path */
  for (guint i = 0; i < ctx->devs->len; i++)
    {
      ActiveDev *existing = g_ptr_array_index (ctx->devs, i);
      if (g_strcmp0 (existing->path, obj_path) == 0 && !existing->disabled)
        return NULL;
    }

  g_autoptr(GError) derr = NULL;
  GDBusProxy *dev = g_dbus_proxy_new_sync (
    ctx->bus, G_DBUS_PROXY_FLAGS_NONE, NULL,
    "net.reactivated.Fprint", obj_path,
    "net.reactivated.Fprint.Device", NULL, &derr);
  if (!dev)
    {
      pm_log ("proxy failed for %s: %s", obj_path, derr ? derr->message : "unknown");
      return NULL;
    }

  g_autoptr(GVariant) name_v = g_dbus_proxy_get_cached_property (dev, "name");
  const char *dname = (name_v && g_variant_is_of_type (name_v, G_VARIANT_TYPE_STRING))
                        ? g_variant_get_string (name_v, NULL)
                        : obj_path;

  if (ctx->builtin_only && !is_internal_builtin_reader (dname))
    {
      pm_log ("skipping external '%s' (%s) in builtin-only mode", dname, obj_path);
      g_object_unref (dev);
      return NULL;
    }

  /* Check if user has any enrolled fingers on this reader */
  g_autoptr(GVariant) f_res = g_dbus_proxy_call_sync (
    dev, "ListEnrolledFingers", g_variant_new ("(s)", ctx->username),
    G_DBUS_CALL_FLAGS_NONE, 3000, NULL, &derr);
  if (!f_res)
    {
      pm_log ("ListEnrolledFingers failed on '%s' (%s): %s",
              dname, obj_path, derr ? derr->message : "unknown");
      g_object_unref (dev);
      return NULL;
    }
  g_autoptr(GVariant) arr = g_variant_get_child_value (f_res, 0);
  gsize n_fingers = g_variant_n_children (arr);
  if (n_fingers == 0)
    {
      pm_log ("skipping '%s' (%s): 0 enrolled fingers for %s", dname, obj_path, ctx->username);
      g_object_unref (dev);
      return NULL;
    }

  if (ctx->lid_closed && is_internal_builtin_reader (dname))
    {
      ctx->skipped_for_lid = TRUE;
      pm_log ("skipping built-in '%s' (%s, %zu enrolled) because lid is closed",
              dname, obj_path, n_fingers);
      g_object_unref (dev);
      return NULL;
    }

  if (had_enrolled_io)
    *had_enrolled_io = TRUE;

  /* Claim device */
  g_autoptr(GVariant) c_res = g_dbus_proxy_call_sync (
    dev, "Claim", g_variant_new ("(s)", ctx->username),
    G_DBUS_CALL_FLAGS_NONE, 4000, NULL, &derr);
  if (!c_res)
    {
      pm_log ("Claim failed on '%s' (%s): %s",
              dname, obj_path, derr ? derr->message : "unknown");
      g_object_unref (dev);
      return NULL;
    }

  ActiveDev *ad = g_new0 (ActiveDev, 1);
  ad->ctx = ctx;
  ad->path = g_strdup (obj_path);
  ad->name = g_strdup (dname);
  ad->proxy = dev;
  ad->claimed = TRUE;
  ad->sig_id = g_signal_connect (dev, "g-signal", G_CALLBACK (on_verify_status), ad);
  ad->prop_sig_id = g_signal_connect (dev, "g-properties-changed", G_CALLBACK (on_dev_props_changed), ad);
  g_ptr_array_add (ctx->devs, ad);
  pm_log ("claimed '%s' (%s, %zu enrolled)", ad->name, ad->path, n_fingers);
  return ad;
}

static void
on_manager_signal (GDBusProxy  *proxy,
                   const gchar *sender_name,
                   const gchar *signal_name,
                   GVariant    *parameters,
                   gpointer     user_data)
{
  (void) proxy;
  (void) sender_name;
  DualCtx *ctx = (DualCtx *) user_data;
  if (!ctx || ctx->result == 0)
    return;

  if (g_strcmp0 (signal_name, "DeviceAdded") == 0)
    {
      const gchar *obj_path = NULL;
      g_variant_get (parameters, "(&o)", &obj_path);
      if (!obj_path)
        return;
      pm_log ("hotplug DeviceAdded: %s", obj_path);
      ActiveDev *ad = try_claim_device (ctx, obj_path, NULL);
      if (ad)
        {
          if (!ctx->armed_any)
            {
              pm_log ("hotplug '%s' (%s) while waiting; re-arming cleanly", ad->name, ad->path);
              ctx->result = 5;
              if (g_main_loop_is_running (ctx->loop))
                g_main_loop_quit (ctx->loop);
              return;
            }
          g_autoptr(GError) serr = NULL;
          g_autoptr(GVariant) s_res = g_dbus_proxy_call_sync (
            ad->proxy, "VerifyStart", g_variant_new ("(s)", "any"),
            G_DBUS_CALL_FLAGS_NONE, 4000, NULL, &serr);
          if (s_res)
            {
              ad->verifying = TRUE;
              pm_log ("hotplug armed '%s' (%s)", ad->name, ad->path);
              emit_hud_armed (ctx);
            }
          else
            {
              ad->disabled = TRUE;
              pm_log ("hotplug VerifyStart failed on '%s' (%s): %s",
                      ad->name, ad->path, serr ? serr->message : "unknown");
            }
        }
    }
}

static void
trigger_lid_rearm (DualCtx *ctx, const char *reason)
{
  if (!ctx || ctx->result == 0 || ctx->result == 5)
    return;
  if (is_laptop_lid_closed ())
    return;
  pm_log ("lid opened (%s); re-arming readers", reason);
  ctx->result = 5;
  if (g_main_loop_is_running (ctx->loop))
    g_main_loop_quit (ctx->loop);
}

static void
on_login1_props_changed (GDBusProxy *proxy,
                         GVariant   *changed_properties,
                         GStrv       invalidated_properties,
                         gpointer    user_data)
{
  (void) proxy;
  (void) invalidated_properties;
  DualCtx *ctx = (DualCtx *) user_data;
  if (!changed_properties)
    return;
  gboolean closed = TRUE;
  if (g_variant_lookup (changed_properties, "LidClosed", "b", &closed) && !closed)
    trigger_lid_rearm (ctx, "logind");
}

static void
on_login1_signal (GDBusProxy  *proxy,
                  const gchar *sender_name,
                  const gchar *signal_name,
                  GVariant    *parameters,
                  gpointer     user_data)
{
  (void) proxy;
  (void) sender_name;
  DualCtx *ctx = (DualCtx *) user_data;
  if (g_strcmp0 (signal_name, "PrepareForSleep") == 0 && parameters)
    {
      gboolean starting = TRUE;
      g_variant_get (parameters, "(b)", &starting);
      if (!starting)
        trigger_lid_rearm (ctx, "resume");
    }
}

static gboolean
on_lid_poll (gpointer user_data)
{
  DualCtx *ctx = (DualCtx *) user_data;
  if (!is_laptop_lid_closed ())
    {
      trigger_lid_rearm (ctx, "acpi");
      return G_SOURCE_REMOVE;
    }
  return G_SOURCE_CONTINUE;
}

static void
on_manager_name_owner (GObject *obj, GParamSpec *pspec, gpointer user_data)
{
  (void) pspec;
  DualCtx *ctx = (DualCtx *) user_data;
  g_autofree char *owner = g_dbus_proxy_get_name_owner (G_DBUS_PROXY (obj));

  if (!owner && g_main_loop_is_running (ctx->loop))
    {
      pm_log ("fprintd vanished from D-Bus; exiting verify loop to re-arm");
      ctx->result = 3;
      g_main_loop_quit (ctx->loop);
    }
}

static gboolean
on_timeout (gpointer user_data)
{
  DualCtx *ctx = (DualCtx *) user_data;
  ctx->timeout_src = NULL;
  ctx->result = 2;
  if (g_main_loop_is_running (ctx->loop))
    g_main_loop_quit (ctx->loop);
  return G_SOURCE_REMOVE;
}

static gboolean
on_unix_cancel (gpointer user_data)
{
  DualCtx *ctx = (DualCtx *) user_data;
  ctx->result = 4; /* cancelled by caller (e.g. SIGTERM) */
  if (g_main_loop_is_running (ctx->loop))
    g_main_loop_quit (ctx->loop);
  return G_SOURCE_CONTINUE;
}

static int
run_dual_verify_once (const char *username, const char *service, int max_tries, int timeout_sec,
                      gboolean respect_lid, gboolean builtin_only, gboolean quiet,
                      gboolean send_initial_prompt, gboolean allow_rearm_on_empty,
                      gboolean allow_wait_for_lid, GreeterOpts *gopt, gboolean *armed_out,
#ifndef DUAL_CLI_TEST
                      pam_handle_t *pamh,
#endif
                      char **winner_out, double *ms_out)
{
  /* CRITICAL for KDE Plasma 6 kscreenlocker_greet (Qt6 + QEventDispatcherGlib):
   * Qt's main GUI thread already permanently owns GLib's global default GMainContext (NULL).
   * We MUST create a private per-thread GMainContext and push it as thread-default so
   * GDBus signals, timers, and g_main_loop_run() never deadlock on the global default context! */
  GMainContext *mctx = g_main_context_new ();
  g_main_context_push_thread_default (mctx);

  g_autoptr(GError) err = NULL;
  g_autoptr(GDBusConnection) bus = g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, &err);
  if (!bus)
    {
      pm_log ("system bus failed: %s", err ? err->message : "unknown");
      g_main_context_pop_thread_default (mctx);
      g_main_context_unref (mctx);
      return 2;
    }

  g_autoptr(GDBusProxy) mgr = g_dbus_proxy_new_sync (
    bus, G_DBUS_PROXY_FLAGS_NONE, NULL,
    "net.reactivated.Fprint", "/net/reactivated/Fprint/Manager",
    "net.reactivated.Fprint.Manager", NULL, &err);
  if (!mgr)
    {
      pm_log ("manager proxy failed: %s", err ? err->message : "unknown");
      g_main_context_pop_thread_default (mctx);
      g_main_context_unref (mctx);
      return allow_rearm_on_empty ? 3 : 2;
    }

  g_autoptr(GVariant) res = g_dbus_proxy_call_sync (
    mgr, "GetDevices", NULL, G_DBUS_CALL_FLAGS_NONE, 4000, NULL, &err);
  if (!res)
    {
      pm_log ("GetDevices failed: %s", err ? err->message : "unknown");
      g_main_context_pop_thread_default (mctx);
      g_main_context_unref (mctx);
      return allow_rearm_on_empty ? 3 : 2;
    }

  gboolean lid_closed = respect_lid && is_laptop_lid_closed ();
  gboolean had_enrolled = FALSE;
  DualCtx ctx = { 0 };
  ctx.mctx = mctx;
  ctx.loop = g_main_loop_new (mctx, FALSE);
  ctx.bus = bus;
  ctx.username = username;
  ctx.service = service ? service : "pam";
  {
    struct passwd *pw = getpwnam (username);
    if (pw)
      {
        ctx.target_uid = pw->pw_uid;
        ctx.has_uid = TRUE;
      }
  }
  ctx.lid_closed = lid_closed;
  ctx.builtin_only = builtin_only;
  ctx.quiet = quiet;
  ctx.devs = g_ptr_array_new ();
  ctx.max_tries = max_tries > 0 ? max_tries : 3;
  ctx.result = 2;
  ctx.t_start_us = g_get_monotonic_time ();
  ctx.greeter = gopt && gopt->enabled;
  ctx.cancel_file = ctx.greeter ? gopt->cancel_file : NULL;
#ifndef DUAL_CLI_TEST
  ctx.pamh = pamh;
#endif

  g_autoptr(GVariantIter) iter = NULL;
  const gchar *obj_path = NULL;
  g_variant_get (res, "(ao)", &iter);
  gsize n_devs = g_variant_iter_n_children (iter);
  pm_log ("GetDevices returned %zu device(s) (lid_closed=%d, respect_lid=%d)",
          n_devs, lid_closed ? 1 : 0, respect_lid ? 1 : 0);

  while (g_variant_iter_loop (iter, "&o", &obj_path))
    try_claim_device (&ctx, obj_path, &had_enrolled);

  if (n_devs == 0 && allow_wait_for_lid && user_has_fprint_dir (username))
    had_enrolled = TRUE;
  if (gopt && had_enrolled)
    gopt->had_enrolled = TRUE;
  if (gopt && ctx.skipped_for_lid)
    gopt->skipped_for_lid = TRUE;

  gboolean wait_for_lid = (ctx.devs->len == 0 && ctx.skipped_for_lid && allow_wait_for_lid);
  if (ctx.devs->len == 0 && !wait_for_lid)
    {
      pm_log ("0 devices claimed (had_enrolled=%d, allow_rearm=%d, skipped_lid=%d)",
              had_enrolled ? 1 : 0, allow_rearm_on_empty ? 1 : 0, ctx.skipped_for_lid ? 1 : 0);
      g_ptr_array_free (ctx.devs, TRUE);
      g_main_loop_unref (ctx.loop);
      g_main_context_pop_thread_default (mctx);
      g_main_context_unref (mctx);
      return (had_enrolled || allow_rearm_on_empty) ? 3 : 2;
    }

  /* Arm ALL claimed readers in parallel! */
  guint armed = 0;
  for (guint i = 0; i < ctx.devs->len; i++)
    {
      ActiveDev *ad = g_ptr_array_index (ctx.devs, i);
      g_autoptr(GError) serr = NULL;
      g_autoptr(GVariant) s_res = g_dbus_proxy_call_sync (
        ad->proxy, "VerifyStart", g_variant_new ("(s)", "any"),
        G_DBUS_CALL_FLAGS_NONE, 4000, NULL, &serr);
      if (s_res)
        {
          ad->verifying = TRUE;
          armed++;
          pm_log ("armed '%s' (%s)", ad->name, ad->path);
        }
      else
        {
          ad->disabled = TRUE;
          pm_log ("VerifyStart failed on '%s' (%s): %s",
                  ad->name, ad->path, serr ? serr->message : "unknown");
        }
    }

  gulong mgr_sig_id = g_signal_connect (mgr, "g-signal", G_CALLBACK (on_manager_signal), &ctx);
  gulong mgr_owner_id = 0;
  if (armed > 0)
    mgr_owner_id = g_signal_connect (mgr, "notify::g-name-owner",
                                     G_CALLBACK (on_manager_name_owner), &ctx);

  if (armed > 0 || wait_for_lid)
    {
      if (armed > 0)
        {
          emit_hud_armed (&ctx);
          ctx.armed_any = TRUE;
          if (armed_out)
            *armed_out = TRUE;
          if (gopt)
            gopt->armed_any = TRUE;
          if (ctx.greeter)
            {
              GString *labels = g_string_new (NULL);
              for (guint i = 0; i < ctx.devs->len; i++)
                {
                  ActiveDev *ad = g_ptr_array_index (ctx.devs, i);
                  if (!ad->verifying)
                    continue;
                  if (labels->len)
                    g_string_append_c (labels, ',');
                  g_string_append (labels, short_reader_label (ad->name));
                }
              greeter_token (&ctx, "armed:%s", labels->str);
              g_string_free (labels, TRUE);
            }
          else if (send_initial_prompt && !quiet)
            {
              g_autofree char *prompt = NULL;
              if (armed > 1)
                prompt = g_strdup ("Place your finger on either reader (ELAN or FT9201)");
              else
                {
                  ActiveDev *only = g_ptr_array_index (ctx.devs, 0);
                  for (guint i = 0; i < ctx.devs->len; i++)
                    {
                      ActiveDev *cand = g_ptr_array_index (ctx.devs, i);
                      if (cand->verifying)
                        {
                          only = cand;
                          break;
                        }
                    }
                  prompt = lid_closed
                             ? g_strdup_printf ("Place your finger on %s (lid closed)", only->name)
                             : g_strdup_printf ("Place your finger on %s", only->name);
                }
#ifdef DUAL_CLI_TEST
              printf ("Armed %u reader(s) simultaneously (lid=%s, timeout=%ds): %s\n",
                      armed, lid_closed ? "CLOSED" : "open", timeout_sec, prompt);
              for (guint i = 0; i < ctx.devs->len; i++)
                {
                  ActiveDev *ad = g_ptr_array_index (ctx.devs, i);
                  if (ad->verifying)
                    printf ("  • %s (%s)\n", ad->name, ad->path);
                }
              fflush (stdout);
#else
              send_pam_msg (pamh, PAM_TEXT_INFO, prompt);
#endif
            }
        }
      else
        {
          pm_log ("lid closed with enrolled built-in reader; waiting for lid open or hotplug");
        }

      /* Watch lid open whenever a built-in reader was skipped due to lid_closed */
      g_autoptr(GDBusProxy) login1 = NULL;
      gulong login1_prop_id = 0;
      gulong login1_sig_id = 0;
      GSource *lid_poll_src = NULL;
      if (ctx.skipped_for_lid)
        {
          login1 = g_dbus_proxy_new_sync (
            bus, G_DBUS_PROXY_FLAGS_DO_NOT_AUTO_START, NULL,
            "org.freedesktop.login1", "/org/freedesktop/login1",
            "org.freedesktop.login1.Manager", NULL, NULL);
          if (login1)
            {
              login1_prop_id = g_signal_connect (login1, "g-properties-changed",
                                                 G_CALLBACK (on_login1_props_changed), &ctx);
              login1_sig_id = g_signal_connect (login1, "g-signal",
                                                G_CALLBACK (on_login1_signal), &ctx);
            }
          lid_poll_src = g_timeout_source_new_seconds (2);
          g_source_set_callback (lid_poll_src, on_lid_poll, &ctx, NULL);
          g_source_attach (lid_poll_src, mctx);
          if (!is_laptop_lid_closed ())
            {
              pm_log ("lid opened before wait started; re-arming readers");
              ctx.result = 5;
            }
        }

      /* Only arm timeout when timeout_sec > 0. Attach ALL sources to our private mctx! */
      GSource *sig_term = NULL;
      GSource *sig_int = NULL;
#ifdef DUAL_CLI_TEST
      const gboolean cancellable_worker = TRUE;
#else
      const gboolean cancellable_worker = g_strcmp0 (service, "sudo-pressmatch-fingerprint") == 0;
#endif
      if (cancellable_worker)
        {
          sig_term = g_unix_signal_source_new (SIGTERM);
          g_source_set_callback (sig_term, on_unix_cancel, &ctx, NULL);
          g_source_attach (sig_term, mctx);
          sig_int = g_unix_signal_source_new (SIGINT);
          g_source_set_callback (sig_int, on_unix_cancel, &ctx, NULL);
          g_source_attach (sig_int, mctx);
        }
      if (timeout_sec > 0)
        {
          ctx.timeout_src = g_timeout_source_new_seconds ((guint) timeout_sec);
          g_source_set_callback (ctx.timeout_src, on_timeout, &ctx, NULL);
          g_source_attach (ctx.timeout_src, mctx);
        }
      GSource *cancel_src = NULL;
      if (ctx.cancel_file)
        {
          cancel_src = g_timeout_source_new (100);
          g_source_set_callback (cancel_src, on_cancel_poll, &ctx, NULL);
          g_source_attach (cancel_src, mctx);
        }
      if (ctx.result != 5)
        g_main_loop_run (ctx.loop);
      if (cancel_src)
        {
          g_source_destroy (cancel_src);
          g_source_unref (cancel_src);
        }
      if (ctx.timeout_src)
        {
          g_source_destroy (ctx.timeout_src);
          g_source_unref (ctx.timeout_src);
          ctx.timeout_src = NULL;
        }
      if (cancellable_worker)
        {
          g_source_destroy (sig_term);
          g_source_unref (sig_term);
          g_source_destroy (sig_int);
          g_source_unref (sig_int);
        }
      if (lid_poll_src)
        {
          g_source_destroy (lid_poll_src);
          g_source_unref (lid_poll_src);
        }
      if (login1 && login1_prop_id)
        g_signal_handler_disconnect (login1, login1_prop_id);
      if (login1 && login1_sig_id)
        g_signal_handler_disconnect (login1, login1_sig_id);
    }
  else
    {
      ctx.result = 3;
    }

  if (ctx.result != 0 && ctx.result != 5 && ctx.armed_any)
    {
      GString *payload = g_string_new ("{\"state\":\"ended\",\"rc\":");
      g_string_append_printf (payload, "%d,\"service\":", ctx.result);
      json_append_escaped (payload, ctx.service ? ctx.service : "pam");
      g_string_append_c (payload, '}');
      emit_hud_json (&ctx, payload->str);
      g_string_free (payload, TRUE);
    }

  if (mgr_sig_id)
    g_signal_handler_disconnect (mgr, mgr_sig_id);
  if (mgr_owner_id)
    g_signal_handler_disconnect (mgr, mgr_owner_id);

  /* Cleanly stop and release ALL devices */
  for (guint i = 0; i < ctx.devs->len; i++)
    {
      ActiveDev *ad = g_ptr_array_index (ctx.devs, i);
      if (ad->sig_id)
        g_signal_handler_disconnect (ad->proxy, ad->sig_id);
      if (ad->prop_sig_id)
        g_signal_handler_disconnect (ad->proxy, ad->prop_sig_id);
      if (ad->verifying)
        {
          g_autoptr(GError) e = NULL;
          g_autoptr(GVariant) r = g_dbus_proxy_call_sync (
            ad->proxy, "VerifyStop", NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, &e);
          if (!r)
            pm_log ("cleanup VerifyStop err on '%s': %s", ad->name, e ? e->message : "err");
        }
      if (ad->claimed)
        {
          g_autoptr(GError) e = NULL;
          g_autoptr(GVariant) r = g_dbus_proxy_call_sync (
            ad->proxy, "Release", NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, &e);
          if (!r)
            pm_log ("cleanup Release err on '%s': %s", ad->name, e ? e->message : "err");
        }
      g_object_unref (ad->proxy);
      g_free (ad->path);
      g_free (ad->name);
      g_free (ad);
    }
  g_ptr_array_free (ctx.devs, TRUE);
  g_main_loop_unref (ctx.loop);
  g_main_context_pop_thread_default (mctx);
  g_main_context_unref (mctx);

  if (winner_out)
    *winner_out = ctx.winner_name;
  else
    g_free (ctx.winner_name);
  g_free (ctx.winner_path);
  if (ms_out)
    *ms_out = ctx.unlock_ms;

  return ctx.result;
}

static int
run_dual_verify (const char *username, const char *service, int max_tries, int timeout_sec,
                 gboolean respect_lid, gboolean builtin_only, gboolean quiet,
                 gboolean persistent_rearm, GreeterOpts *gopt,
#ifndef DUAL_CLI_TEST
                 pam_handle_t *pamh,
#endif
                 char **winner_out, double *ms_out)
{
  const gboolean allow_wait_for_lid = (persistent_rearm && timeout_sec <= 0) || (gopt && gopt->enabled);
  const gint64 deadline_us = (timeout_sec > 0)
                               ? (g_get_monotonic_time () + (gint64) timeout_sec * G_USEC_PER_SEC)
                               : 0;
  gboolean need_prompt = TRUE;
  for (int rearm = 0; ; rearm++)
    {
      int rem_timeout = timeout_sec;
      if (timeout_sec > 0)
        {
          gint64 rem_us = deadline_us - g_get_monotonic_time ();
          if (rem_us <= 0)
            return 2;
          rem_timeout = (int) ((rem_us + G_USEC_PER_SEC - 1) / G_USEC_PER_SEC);
        }
      gboolean armed_this_pass = FALSE;
      int rc = run_dual_verify_once (username, service, max_tries, rem_timeout, respect_lid,
                                     builtin_only, quiet, need_prompt,
                                     allow_wait_for_lid && rearm > 0, allow_wait_for_lid,
                                     gopt, &armed_this_pass,
#ifndef DUAL_CLI_TEST
                                     pamh,
#endif
                                     winner_out, ms_out);
      if (armed_this_pass)
        need_prompt = FALSE;
      if (rc == 4)
        return gopt && gopt->enabled ? 4 : 2; /* cleanly cancelled (SIGTERM/SIGINT or greeter) */
      if (rc == 5)
        {
          need_prompt = TRUE;
          continue;
        }
      /* Retry transient device/USB reset failures (rc == 3) in lockscreen and SDDM greeter
       * modes (cancellable via cancel_file in greeter mode). Sequential services fall through
       * to password immediately. */
      if (rc == 3 && allow_wait_for_lid)
        {
          if (wait_retry_delay_ms (gopt && gopt->enabled ? 1500 : 2000,
                                   gopt ? gopt->cancel_file : NULL,
                                   deadline_us))
            return gopt && gopt->enabled ? 4 : 2;
          continue;
        }
      return (rc == 3) ? 2 : rc;
    }
}

#ifdef DUAL_CLI_TEST
int
main (int argc, char **argv)
{
  const char *user = argc > 1 ? argv[1] : g_get_user_name ();
  int timeout = argc > 2 ? atoi (argv[2]) : 20;
  char *winner = NULL;
  double ms = 0.0;
  /* optional third argument: greeter cancel file, to exercise login-screen mode */
  GreeterOpts gopt = { .enabled = argc > 3, .cancel_file = argc > 3 ? argv[3] : NULL };
  if (gopt.enabled)
    unlink (gopt.cancel_file);
  int rc = run_dual_verify (user, "cli-test", 3, timeout, TRUE, FALSE, FALSE, FALSE,
                            gopt.enabled ? &gopt : NULL, &winner, &ms);
  if (gopt.enabled)
    printf ("greeter: armed_any=%d rc=%d\n", gopt.armed_any ? 1 : 0, rc);
  if (rc == 0)
    printf ("UNLOCKED by [%s] in %.0f ms!\n", winner ? winner : "?", ms);
  else if (rc == 1)
    printf ("DENIED (max tries reached)\n");
  else if (rc == 4)
    printf ("CANCELLED\n");
  else
    printf ("TIMEOUT / UNAVAILABLE\n");
  g_free (winner);
  return rc;
}
#else
int
pam_sm_authenticate (pam_handle_t *pamh, int flags, int argc, const char **argv)
{
  (void) flags;
  const char *user = NULL;
  const void *svc_item = NULL;
  const char *service = NULL;
  int max_tries = 3;
  int timeout_sec = 15;
  gboolean timeout_explicit = FALSE;
  gboolean max_tries_explicit = FALSE;
  gboolean respect_lid = TRUE;
  gboolean builtin_only = FALSE;
  gboolean quiet = FALSE;
  GreeterOpts gopt = { .enabled = FALSE, .cancel_file = "/run/pressmatch-greeter/cancel" };

  if (pam_get_user (pamh, &user, NULL) != PAM_SUCCESS || !user || !*user)
    return PAM_AUTHINFO_UNAVAIL;

  if (pam_get_item (pamh, PAM_SERVICE, &svc_item) == PAM_SUCCESS && svc_item)
    service = (const char *) svc_item;

  /* Dedicated parallel lockscreen workers (kde-fingerprint, gdm-fingerprint) run
   * side-by-side with the password box, so they must NOT time out after 15 seconds
   * while the user is away from the desk, and should re-arm after suspend/USB reset! */
  gboolean persistent_rearm = FALSE;
  if (service && (strstr (service, "fingerprint") != NULL))
    {
      timeout_sec = -1;
      max_tries = 5;
      persistent_rearm = g_strcmp0 (service, "sudo-pressmatch-fingerprint") != 0;
    }

  for (int i = 0; i < argc; i++)
    {
      if (strncmp (argv[i], "max-tries=", 10) == 0)
        {
          max_tries = atoi (argv[i] + 10);
          max_tries_explicit = TRUE;
        }
      else if (strncmp (argv[i], "timeout=", 8) == 0)
        {
          timeout_sec = atoi (argv[i] + 8);
          timeout_explicit = TRUE;
        }
      else if (strcmp (argv[i], "ignore-lid") == 0)
        respect_lid = FALSE;
      else if (strcmp (argv[i], "builtin-only") == 0)
        builtin_only = TRUE;
      else if (strcmp (argv[i], "quiet") == 0)
        quiet = TRUE;
      else if (strcmp (argv[i], "greeter") == 0)
        gopt.enabled = TRUE;
      else if (strncmp (argv[i], "cancel-file=", 12) == 0)
        gopt.cancel_file = argv[i] + 12;
    }

  /* Login-screen mode. SDDM starts PAM only when the form is submitted and
   * answers every password prompt with what was typed, so the submission
   * itself picks the method: a typed password goes on to pam_unix untouched,
   * an empty one means "use the fingerprint". The theme submits an empty
   * login as soon as the greeter is shown and cancels it via cancel_file
   * when a password is entered, because SDDM runs one attempt at a time. */
  if (gopt.enabled)
    {
      char *pw = ask_pam_password (pamh);
      if (!pw)
        return PAM_IGNORE;
      if (*pw)
        {
          /* tells the theme this submission arrived (SDDM drops logins
           * silently while its previous helper is still exiting) */
          send_pam_msg (pamh, PAM_TEXT_INFO, "pressmatch:password");
          int set_rc = pam_set_item (pamh, PAM_AUTHTOK, pw);
          memset (pw, 0, strlen (pw));
          free (pw);
          return set_rc == PAM_SUCCESS ? PAM_IGNORE : PAM_AUTHINFO_UNAVAIL;
        }
      free (pw);
      unlink (gopt.cancel_file);
    }
  (void) timeout_explicit;
  (void) max_tries_explicit;

  syslog (LOG_AUTHPRIV | LOG_INFO, "pam_pressmatch_dual: starting user=%s service=%s max_tries=%d timeout=%d builtin_only=%d",
          user, service ? service : "?", max_tries, timeout_sec, builtin_only ? 1 : 0);

  char *winner = NULL;
  double ms = 0.0;
  int rc = run_dual_verify (user, service, max_tries, timeout_sec, respect_lid, builtin_only, quiet,
                            persistent_rearm, gopt.enabled ? &gopt : NULL, pamh, &winner, &ms);
  if (rc == 0)
    {
      syslog (LOG_AUTHPRIV | LOG_INFO, "pam_pressmatch_dual: matched user=%s service=%s on '%s' (%.0f ms)",
              user, service ? service : "?", winner ? winner : "?", ms);
      g_free (winner);
      return PAM_SUCCESS;
    }
  syslog (LOG_AUTHPRIV | LOG_INFO, "pam_pressmatch_dual: ended user=%s service=%s rc=%d",
          user, service ? service : "?", rc);
  g_free (winner);
  if (gopt.enabled)
    {
      unlink (gopt.cancel_file);
      /* never PAM_ERROR_MSG here: SDDM turns it into an immediate loginFailed */
      DualCtx tok = { .greeter = TRUE, .pamh = pamh };
      if (rc != 4 && !gopt.armed_any && !gopt.skipped_for_lid && !gopt.had_enrolled)
        {
          /* no reader or no enrolled finger: behave as if this module were absent */
          greeter_token (&tok, "unavailable");
          return PAM_IGNORE;
        }
      greeter_token (&tok, "%s", rc == 1 ? "exhausted" : rc == 4 ? "cancelled" : "timeout");
      return PAM_AUTH_ERR;
    }
  return (rc == 1) ? PAM_AUTH_ERR : PAM_AUTHINFO_UNAVAIL;
}

int
pam_sm_setcred (pam_handle_t *pamh, int flags, int argc, const char **argv)
{
  (void) pamh; (void) flags; (void) argc; (void) argv;
  return PAM_SUCCESS;
}

int
pam_sm_chauthtok (pam_handle_t *pamh, int flags, int argc, const char **argv)
{
  (void) pamh; (void) flags; (void) argc; (void) argv;
  return PAM_IGNORE;
}
#endif

#define _GNU_SOURCE
#include "agent.h"
#include "child.h"
#include "notify.h"
#include "service.h"
#include "workspace_store.h"
#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <json-c/json.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/timerfd.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static sqlite3 *db;
static int listener, alarm_fd, shutdown_fd, shutting_down, client = -1, reader = -1, writer = -1;
static pid_t provider_pid = -1;
static GString *incoming, *requests, *outgoing, *snapshot, *next_snapshot;
static char *workdir;

static void disconnect_ui(void) {
  if (client >= 0)
    close(client);
  client = -1;
  g_string_truncate(requests, 0);
  g_string_truncate(snapshot, 0);
  g_string_truncate(next_snapshot, 0);
}

static void send_line(GString *buffer, const char *p, size_t n) {
  g_string_append_len(buffer, p, n);
  g_string_append_c(buffer, '\n');
}

int32_t host_save(const char *p, size_t n) {
  return workspace_save(db, p, n);
}

int32_t host_load(char *p, size_t n) {
  return workspace_load(db, p, n);
}

void host_publish(const char *p, size_t n) {
  if (client < 0)
    return;
  g_string_truncate(next_snapshot, 0);
  send_line(next_snapshot, p, n);
}

void host_notify(uint64_t root, uint64_t thread, bool focused, const char *title, size_t tn,
                 const char *text, size_t n) {
  if (client < 0 || !focused)
    notify_show(root, thread, g_strndup(title, tn), g_strndup(text, n));
}

/* BLOODY_CLOCK_OFFSET lets the tests move time without touching the system clock. */
static int64_t clock_offset(void) {
  const char *set = getenv("BLOODY_CLOCK_OFFSET");
  char text[32] = "";
  int from = set ? open(set, O_RDONLY | O_CLOEXEC) : -1;
  if (from < 0)
    return 0;
  if (read(from, text, sizeof text - 1) < 0)
    text[0] = 0;
  close(from);
  return strtoll(text, NULL, 10);
}

int32_t host_executable(const char *path, size_t n) {
  if (!n || path[0] != '/' || memchr(path, 0, n))
    return 0;
  char *name = g_strndup(path, n);
  int ok = g_file_test(name, G_FILE_TEST_IS_REGULAR) && access(name, X_OK) == 0;
  g_free(name);
  return ok;
}

// Providers can filter desktop variables when spawning stdio tools. Forward
// just the browser launch context to the OAuth bridge, never to the registry.
int32_t host_browser_env(char *out, size_t capacity) {
  const char *names[] = {"DISPLAY", "WAYLAND_DISPLAY", "XDG_RUNTIME_DIR", "XAUTHORITY",
                         "DBUS_SESSION_BUS_ADDRESS", "BROWSER"};
  struct json_object *env = json_object_new_object();
  for (size_t i = 0; i < G_N_ELEMENTS(names); i++) {
    const char *value = g_getenv(names[i]);
    if (value && *value && g_utf8_validate(value, -1, NULL))
      json_object_object_add(env, names[i], json_object_new_string(value));
  }
  const char *json = json_object_to_json_string_ext(env, JSON_C_TO_STRING_PLAIN);
  size_t len = strlen(json);
  if (len > capacity) len = 0;
  memcpy(out, json, len);
  json_object_put(env);
  return (int32_t)len;
}

static const char *server_text(struct json_object *value) {
  if (!json_object_is_type(value, json_type_string)) return NULL;
  const char *text = json_object_get_string(value);
  return strlen(text) == (size_t)json_object_get_string_len(value) ? text : NULL;
}

static gboolean server_url(const char *url) {
  if (!url || strpbrk(url, " \t\r\n\\?#")) return FALSE;
  g_autoptr(GUri) uri = g_uri_parse(url, G_URI_FLAGS_NONE, NULL);
  if (!uri || g_uri_get_userinfo(uri)) return FALSE;
  const char *host = g_uri_get_host(uri);
  if (!host || !*host) return FALSE;
  if (g_str_has_prefix(url, "https://")) return TRUE;
  return g_str_has_prefix(url, "http://") &&
         (!strcmp(host, "localhost") || !strcmp(host, "127.0.0.1") || !strcmp(host, "::1"));
}

static int server_program(struct json_object *result, const char *program) {
  if (!program || !*program) return -3;
  g_autofree char *path = g_find_program_in_path(program);
  if (!path || !g_file_test(path, G_FILE_TEST_IS_REGULAR) || access(path, X_OK)) return -3;
  g_autofree char *absolute = g_canonicalize_filename(path, NULL);
  json_object_object_add(result, "command", json_object_new_string(absolute));
  return 0;
}

static int remote_server(struct json_object *result, const char *url, int oauth) {
  if (!server_url(url)) return -6;
  json_object_object_add(result, "url", json_object_new_string(url));
  if (!oauth) return 0;
  if (server_program(result, "mcp-remote")) return -7;
  g_autofree char *cache = g_build_filename(g_get_user_data_dir(), "bloody", "mcp-auth", NULL);
  json_object_object_add(result, "auth_root", json_object_new_string(cache));
  return 0;
}

static int import_server(struct json_object *result, struct json_object *server, int oauth) {
  if (!json_object_is_type(server, json_type_object)) return -5;
  struct json_object *servers;
  if (json_object_object_get_ex(server, "mcpServers", &servers) ||
      json_object_object_get_ex(server, "servers", &servers)) {
    if (json_object_object_length(server) != 1 || !json_object_is_type(servers, json_type_object) ||
        json_object_object_length(servers) != 1) return -5;
    json_object_object_foreach(servers, name, item) {
      json_object_object_add(result, "name", json_object_new_string(name));
      server = item;
    }
    if (!json_object_is_type(server, json_type_object)) return -5;
  }
  struct json_object *url;
  gboolean remote = json_object_object_get_ex(server, "url", &url);
  json_object_object_foreach(server, key, value) {
    if (!strcmp(key, "type")) {
      const char *type = server_text(value);
      if (!type || strcmp(type, remote ? "http" : "stdio")) return -5;
    } else if (remote ? strcmp(key, "url") : (strcmp(key, "command") && strcmp(key, "args"))) {
      return -5;
    }
  }
  if (remote) return remote_server(result, server_text(url), oauth);
  if (oauth) return -6;
  const char *command = server_text(json_object_object_get(server, "command"));
  if (!command) return -5;
  struct json_object *args;
  if (json_object_object_get_ex(server, "args", &args)) {
    if (!json_object_is_type(args, json_type_array)) return -5;
    for (size_t i = 0; i < json_object_array_length(args); i++) {
      if (!server_text(json_object_array_get_idx(args, i))) return -5;
    }
    json_object_object_add(result, "args", json_object_get(args));
  }
  return server_program(result, command);
}

static int parse_server(struct json_object *result, char *input, int oauth) {
  if (*input == '{') {
    struct json_tokener *parser = json_tokener_new();
    json_tokener_set_flags(parser, JSON_TOKENER_STRICT | JSON_TOKENER_VALIDATE_UTF8);
    struct json_object *server = json_tokener_parse_ex(parser, input, strlen(input) + 1);
    int status = import_server(result, server, oauth);
    json_object_put(server);
    json_tokener_free(parser);
    return status;
  }
  if (oauth || g_str_has_prefix(input, "https://") || g_str_has_prefix(input, "http://"))
    return remote_server(result, input, oauth);
  g_auto(GStrv) argv = NULL;
  int argc = 0;
  if (!g_shell_parse_argv(input, &argc, &argv, NULL)) return -2;
  struct json_object *args = json_object_new_array();
  for (int i = 1; i < argc; ++i)
    json_object_array_add(args, json_object_new_string(argv[i]));
  json_object_object_add(result, "args", args);
  return server_program(result, argv[0]);
}

int32_t host_server_command(const char *line, size_t n, int32_t oauth, char *out, size_t capacity) {
  if (!n || memchr(line, 0, n)) return -1;
  if (n > capacity) return -4;
  g_autofree char *input = g_strndup(line, n);
  struct json_object *root = json_object_new_object();
  int32_t result = parse_server(root, g_strstrip(input), oauth);
  if (!result) {
    const char *json = json_object_to_json_string_ext(root, JSON_C_TO_STRING_PLAIN);
    size_t len = strlen(json);
    result = len < capacity ? (int32_t)len : -4;
    if (result > 0) memcpy(out, json, len);
  }
  json_object_put(root);
  return result;
}

void host_server_key(char *data, size_t n) {
  char *uuid = g_uuid_string_random();
  size_t j = 0;
  for (size_t i = 0; uuid[i] && j < n; i++)
    if (uuid[i] != '-')
      data[j++] = uuid[i];
  g_free(uuid);
}

uint64_t host_now(void) { return time(NULL) + clock_offset(); }

uint64_t host_due(uint64_t after, uint64_t minute, uint64_t days) {
  time_t from = after;
  struct tm start;
  tzset();
  if (!localtime_r(&from, &start))
    return 0;
  for (int day = 0; day <= 8; day++) {
    /* mktime moves a time that daylight saving skips to a real one. */
    struct tm local = {.tm_year = start.tm_year, .tm_mon = start.tm_mon, .tm_mday = start.tm_mday + day,
                       .tm_hour = minute / 60, .tm_min = minute % 60, .tm_isdst = -1};
    time_t at = mktime(&local), earlier = at - 3600;
    /* When a clock hour repeats, mktime can pick either. Always take the first. */
    struct tm twin;
    if (localtime_r(&earlier, &twin) && twin.tm_hour == local.tm_hour && twin.tm_min == local.tm_min)
      at = earlier;
    if (at != (time_t)-1 && at > from && days >> (local.tm_wday + 6) % 7 & 1)
      return at;
  }
  return 0;
}

int32_t host_stamp(uint64_t at, char *text, size_t n) {
  time_t when = at;
  struct tm local;
  return localtime_r(&when, &local) ? (int32_t)strftime(text, n, "%a %-d %b, %H:%M", &local) : 0;
}

/* A clock change also raises the alarm, so due times are worked out again. */
void host_alarm(uint64_t at) {
  static uint64_t set;
  at = at ? at - clock_offset() : 0;
  if (at == set)
    return;
  struct itimerspec when = {.it_value.tv_sec = (time_t)at};
  int flags = at ? TFD_TIMER_ABSTIME | TFD_TIMER_CANCEL_ON_SET : 0;
  set = timerfd_settime(alarm_fd, flags, &when, NULL) ? 0 : at;
}

void host_withdraw(uint64_t thread) { notify_withdraw(thread); }

/* Shows the conversation in the open window, or in a new one. */
static void open_conversation(uint64_t root, uint64_t thread, const char *token) {
  g_autofree char *first = g_strdup_printf("%" G_GUINT64_FORMAT, root);
  g_autofree char *second = g_strdup_printf("%" G_GUINT64_FORMAT, thread == root ? 0 : thread);
  if (client >= 0) {
    g_autofree char *quoted = g_uri_escape_string(token, NULL, FALSE);
    g_autofree char *line =
        g_strdup_printf("{\"open\":%s,\"side\":%s,\"token\":\"%s\"}", first, second, quoted);
    send_line(snapshot, line, strlen(line));
    return;
  }
  g_autofree char *self = g_file_read_link("/proc/self/exe", NULL);
  if (!self)
    return;
  g_autofree char *base = g_path_get_dirname(self);
  g_autofree char *window = g_build_filename(base, "bloody", NULL);
  g_auto(GStrv) env = g_get_environ();
  if (*token) {
    env = g_environ_setenv(env, "XDG_ACTIVATION_TOKEN", token, TRUE);
    env = g_environ_setenv(env, "DESKTOP_STARTUP_ID", token, TRUE);
  }
  char *args[] = {window, "--open", first, second, NULL};
  g_spawn_async(NULL, args, env, G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL,
                NULL, NULL, NULL);
}

void host_rpc(const char *p, size_t n) { send_line(outgoing, p, n); }

static int launch(void) {
  static char *const args[] = {"codex", "app-server", "--listen", "stdio://",
                               "--forced-login-method", "chatgpt", NULL};
  Child child;
  if (!child_start(args, workdir, environ, &child))
    return 0;
  provider_pid = child.pid;
  reader = child.reader;
  writer = child.writer;
  return 1;
}

static void stop_provider(void) {
  if (reader >= 0)
    close(reader);
  if (writer >= 0)
    close(writer);
  reader = writer = -1;
  if (provider_pid > 0) {
    if (kill(-provider_pid, SIGTERM) == 0) {
      poll(NULL, 0, 100);
      kill(-provider_pid, SIGKILL);
    }
    while (waitpid(provider_pid, NULL, 0) < 0 && errno == EINTR) {}
    provider_pid = -1;
  }
  g_string_truncate(outgoing, 0);
  g_string_truncate(incoming, 0);
}

/* 1 if it started, 2 if Codex isn't installed. */
int32_t host_restart(void) {
  g_autofree char *program = g_find_program_in_path("codex");
  stop_provider();
  return program ? launch() : 2;
}

uint64_t host_epoch(const char *text, size_t n) {
  g_autofree char *stamp = g_strndup(text, n);
  g_autoptr(GDateTime) at = g_date_time_new_from_iso8601(stamp, NULL);
  return at ? MAX(0, g_date_time_to_unix(at)) : 0;
}

static int flush(int fd, GString *s) {
  ssize_t n = write(fd, s->str, s->len);
  if (n > 0)
    g_string_erase(s, 0, n);
  return n >= 0 || errno == EAGAIN || errno == EINTR;
}

static int take_line(GString *s, char *p, size_t n, char tag) {
  char *end = memchr(s->str, '\n', s->len);
  if (!end)
    return 0;
  size_t len = end - s->str;
  if (len + 1 > n)
    return -1;
  p[0] = tag;
  memcpy(p + 1, s->str, len);
  g_string_erase(s, 0, len + 1);
  return len + 1;
}

static int receive(int fd, GString *s, size_t limit) {
  char buf[65536];
  ssize_t n = read(fd, buf, sizeof buf);
  if (n > 0)
    g_string_append_len(s, buf, n);
  return (n > 0 || (n < 0 && (errno == EINTR || errno == EAGAIN))) &&
         s->len <= limit;
}

int32_t host_next(char *p, size_t n) {
  for (;;) {
    struct pollfd shutdown = {shutdown_fd, POLLIN, 0};
    if (poll(&shutdown, 1, 0) > 0) {
      shutting_down = 1;
      return 0;
    }
    int len = take_line(requests, p, n, 'U');
    if (len)
      return len;
    len = take_line(incoming, p, n, 'P');
    if (len)
      return len;
    if (!snapshot->len && next_snapshot->len) {
      GString *tmp = snapshot;
      snapshot = next_snapshot;
      next_snapshot = tmp;
    }
    /* GLib runs the notifications and Claude Code. Its descriptors join the poll below. */
    GMainContext *context = g_main_context_default();
    GPollFD extra[512];
    int priority, wait;
    while (g_main_context_iteration(context, FALSE)) {}
    len = agents_next(p, n);
    if (len)
      return len;
    if (snapshot->len == 0 && next_snapshot->len)
      continue;
    g_main_context_prepare(context, &priority);
    int more = MIN(g_main_context_query(context, priority, &wait, extra, G_N_ELEMENTS(extra)),
                   (int)G_N_ELEMENTS(extra));
    struct pollfd fds[6 + G_N_ELEMENTS(extra)] = {{listener, POLLIN, 0},
                           {client, POLLIN | (snapshot->len ? POLLOUT : 0), 0},
                           {reader, POLLIN, 0},
                           {writer, outgoing->len ? POLLOUT : 0, 0},
                           {shutdown_fd, POLLIN, 0},
                           {alarm_fd, POLLIN, 0}};
    for (int i = 0; i < more; i++)
      fds[6 + i] = (struct pollfd){extra[i].fd, extra[i].events, 0};
    int found = poll(fds, 6 + more, wait);
    for (int i = 0; i < more; i++)
      extra[i].revents = fds[6 + i].revents;
    if (g_main_context_check(context, priority, extra, more))
      g_main_context_dispatch(context);
    if (found < 0) {
      if (errno == EINTR)
        continue;
      return -1;
    }
    if (fds[4].revents) {
      shutting_down = 1;
      return 0;
    }
    if (fds[1].revents & POLLOUT && !flush(client, snapshot))
      disconnect_ui();
    if (client >= 0 && (fds[1].revents & (POLLIN | POLLERR | POLLHUP)) &&
        !receive(client, requests, n))
      disconnect_ui();
    if (fds[0].revents & POLLIN) {
      int c = accept4(listener, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
      if (c >= 0) {
        disconnect_ui();
        client = c;
        p[0] = 'C';
        return 1;
      }
    }
    if (fds[5].revents) {
      uint64_t times;
      /* Reading fails with ECANCELED after a clock change. Both mean look again. */
      ssize_t ignored = read(alarm_fd, &times, sizeof times);
      (void)ignored;
      host_alarm(0);
      p[0] = 'T';
      return 1;
    }
    int provider_closed = fds[2].revents && !receive(reader, incoming, n);
    if (fds[2].revents && !provider_closed &&
        memchr(incoming->str, '\n', incoming->len))
      continue;
    if (provider_closed ||
        (fds[3].revents & (POLLERR | POLLHUP | POLLNVAL)) ||
        (fds[3].revents & POLLOUT && !flush(writer, outgoing))) {
      stop_provider();
      p[0] = 'X';
      return 1;
    }
  }
}

int main(void) {
  umask(0077);
  signal(SIGPIPE, SIG_IGN);
  signal(SIGCHLD, SIG_DFL);
  sigset_t signals;
  sigemptyset(&signals);
  sigaddset(&signals, SIGINT);
  sigaddset(&signals, SIGTERM);
  if (sigprocmask(SIG_BLOCK, &signals, NULL) ||
      (shutdown_fd = signalfd(-1, &signals, SFD_CLOEXEC)) < 0)
    return 1;
  if ((alarm_fd = timerfd_create(CLOCK_REALTIME, TFD_CLOEXEC | TFD_NONBLOCK)) < 0)
    return 1;
  char *dir = g_build_filename(g_get_user_data_dir(), "bloody", NULL);
  workdir = g_build_filename(dir, "work", NULL);
  if (g_mkdir_with_parents(workdir, 0700) || chdir(dir))
    return 1;
  int lock = open("lock", O_CREAT | O_RDWR | O_CLOEXEC, 0600);
  if (lock < 0)
    return 1;
  if (flock(lock, LOCK_EX | LOCK_NB))
    return 0;
  db = workspace_open("workspace.sqlite");
  if (!db)
    return 1;
  struct sockaddr_un addr = {.sun_family = AF_UNIX, .sun_path = "service.sock"};
  listener = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  unlink(addr.sun_path);
  if (bind(listener, (void *)&addr, sizeof addr) || listen(listener, 4))
    return 1;
  incoming = g_string_new(NULL);
  requests = g_string_new(NULL);
  outgoing = g_string_new(NULL);
  snapshot = g_string_new(NULL);
  next_snapshot = g_string_new(NULL);
  /* Other threads only wake a context that has an owner. */
  if (!g_main_context_acquire(g_main_context_default()))
    return 1;
  notify_start(open_conversation);
  agents_start(workdir);
  int result = bloody_service();
  agents_stop();
  stop_provider();
  sqlite3_close(db);
  unlink(addr.sun_path);
  if (blood_last_trap_code()) {
    fprintf(stderr, "%s\n", blood_last_trap_msg());
    return 1;
  }
  return shutting_down ? 0 : result;
}

#define _GNU_SOURCE
#include "servers.h"
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <glib.h>
#include <json-c/json.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define SECRETS "mcp-secrets.json"
#define ACCOUNTS "mcp-auth"
#define SETTINGS_LIMIT (32 << 20)

static int32_t put_json(struct json_object *value, char *out, size_t capacity) {
  const char *json = json_object_to_json_string_ext(value, JSON_C_TO_STRING_PLAIN);
  size_t len = strlen(json);
  if (len > capacity) return -4;
  memcpy(out, json, len);
  return (int32_t)len;
}

int32_t host_browser_env(char *out, size_t capacity) {
  const char *names[] = {"DISPLAY", "WAYLAND_DISPLAY", "XDG_RUNTIME_DIR", "XAUTHORITY",
                         "DBUS_SESSION_BUS_ADDRESS", "BROWSER"};
  struct json_object *env = json_object_new_object();
  for (size_t i = 0; i < G_N_ELEMENTS(names); i++) {
    const char *value = g_getenv(names[i]);
    if (value && *value && g_utf8_validate(value, -1, NULL))
      json_object_object_add(env, names[i], json_object_new_string(value));
  }
  int32_t size = put_json(env, out, capacity);
  json_object_put(env);
  return size < 0 ? 0 : size;
}

int32_t host_environment(char *out, size_t capacity) {
  struct json_object *all = json_object_new_object();
  g_auto(GStrv) names = g_listenv();
  for (size_t i = 0; names[i]; i++) {
    const char *value = g_getenv(names[i]);
    if (value && g_utf8_validate(names[i], -1, NULL) && g_utf8_validate(value, -1, NULL))
      json_object_object_add(all, names[i], json_object_new_string(value));
  }
  int32_t size = put_json(all, out, capacity);
  json_object_put(all);
  return size < 0 ? 0 : size;
}

int32_t host_server_url(const char *text, size_t n) {
  if (!n || memchr(text, 0, n)) return 0;
  g_autofree char *url = g_strndup(text, n);
  if (strpbrk(url, " \t\r\n\\#")) return 0;
  g_autoptr(GUri) uri = g_uri_parse(url, G_URI_FLAGS_NONE, NULL);
  if (!uri || g_uri_get_userinfo(uri)) return 0;
  const char *host = g_uri_get_host(uri);
  if (!host || !*host) return 0;
  if (g_str_has_prefix(url, "https://")) return 1;
  return g_str_has_prefix(url, "http://") &&
         (!strcmp(host, "localhost") || !strcmp(host, "127.0.0.1") || !strcmp(host, "::1"));
}

int32_t host_server_command(const char *line, size_t n, char *out, size_t capacity) {
  if (!n || memchr(line, 0, n)) return -1;
  g_autofree char *input = g_strndup(line, n);
  g_auto(GStrv) argv = NULL;
  int argc = 0;
  if (!g_shell_parse_argv(input, &argc, &argv, NULL)) return -2;
  g_autofree char *path = g_find_program_in_path(argv[0]);
  if (!path || !g_file_test(path, G_FILE_TEST_IS_REGULAR) || access(path, X_OK)) return -3;
  g_autofree char *absolute = g_canonicalize_filename(path, NULL);
  struct json_object *result = json_object_new_object();
  struct json_object *args = json_object_new_array();
  for (int i = 1; i < argc; i++)
    json_object_array_add(args, json_object_new_string(argv[i]));
  json_object_object_add(result, "command", json_object_new_string(absolute));
  json_object_object_add(result, "args", args);
  int32_t size = put_json(result, out, capacity);
  json_object_put(result);
  return size;
}

void host_server_key(char *data, size_t n) {
  g_autofree char *uuid = g_uuid_string_random();
  size_t j = 0;
  for (size_t i = 0; uuid[i] && j < n; i++)
    if (uuid[i] != '-')
      data[j++] = uuid[i];
}

int32_t host_load_secrets(char *out, size_t capacity) {
  int from = open(SECRETS, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
  if (from < 0) return errno == ENOENT ? 0 : -1;
  size_t size = 0;
  ssize_t got = 0;
  while (size < capacity && (got = read(from, out + size, capacity - size)) > 0)
    size += got;
  close(from);
  return got < 0 || size == capacity ? -1 : (int32_t)size;
}

int32_t host_save_secrets(const char *data, size_t n) {
  int to = open(SECRETS ".new", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
  if (to < 0) return 0;
  int ok = fchmod(to, 0600) == 0;
  for (size_t done = 0; ok && done < n;) {
    ssize_t put = write(to, data + done, n - done);
    if (put < 0 && errno == EINTR) continue;
    ok = put > 0;
    done += ok ? put : 0;
  }
  ok = ok && fsync(to) == 0;
  ok = close(to) == 0 && ok;
  return ok && rename(SECRETS ".new", SECRETS) == 0;
}

int32_t host_account_root(char *out, size_t capacity) {
  g_autofree char *root = g_canonicalize_filename(ACCOUNTS, NULL);
  size_t len = strlen(root);
  if (len > capacity) return 0;
  memcpy(out, root, len);
  return (int32_t)len;
}

static int remove_entry(const char *path, const struct stat *info, int kind, struct FTW *at) {
  (void)info, (void)kind, (void)at;
  return remove(path);
}

int32_t host_forget_account(const char *name, size_t n) {
  if (n != 36 || strncmp(name, "ext_", 4)) return 0;
  for (size_t i = 4; i < n; i++)
    if (!g_ascii_isxdigit(name[i])) return 0;
  g_autofree char *path = g_strdup_printf(ACCOUNTS "/%.*s", (int)n, name);
  return nftw(path, remove_entry, 8, FTW_DEPTH | FTW_PHYS) == 0 || errno == ENOENT;
}

static void add_scope(struct json_object *all, struct json_object *settings) {
  struct json_object *servers;
  if (json_object_is_type(settings, json_type_object) &&
      json_object_object_get_ex(settings, "mcpServers", &servers) &&
      json_object_is_type(servers, json_type_object) && json_object_object_length(servers) > 0)
    json_object_array_add(all, json_object_get(servers));
}

int32_t host_claude_servers(char *out, size_t capacity) {
  const char *folder = g_getenv("CLAUDE_CONFIG_DIR");
  g_autofree char *path =
      g_build_filename(folder && *folder ? folder : g_get_home_dir(), ".claude.json", NULL);
  struct stat info;
  if (stat(path, &info) || !S_ISREG(info.st_mode) || info.st_size > SETTINGS_LIMIT) return 0;
  struct json_object *settings = json_object_from_file(path);
  if (!settings) return 0;
  struct json_object *all = json_object_new_array(), *projects;
  add_scope(all, settings);
  if (json_object_object_get_ex(settings, "projects", &projects) &&
      json_object_is_type(projects, json_type_object)) {
    json_object_object_foreach(projects, name, project) {
      (void)name;
      add_scope(all, project);
    }
  }
  int32_t size = put_json(all, out, capacity);
  json_object_put(all);
  json_object_put(settings);
  return size < 0 ? 0 : size;
}

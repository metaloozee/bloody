#define _GNU_SOURCE
#include "agent.h"
#include "child.h"
#include "service.h"
#include <errno.h>
#include <glib-unix.h>
#include <glib.h>
#include <signal.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct {
  uint64_t channel;
  Child child;
  GString *in, *out;
  guint reading, writing, deadline, reaping, waited;
  gboolean closing;
} Agent;

static GHashTable *agents;
static GQueue events = G_QUEUE_INIT;
static const char *home;
static const size_t LINE = 16 * 1024 * 1024 - 32;

static void push(char kind, uint64_t channel, const char *text, size_t n) {
  GString *event = g_string_sized_new(n + 24);
  g_string_append_printf(event, "%c%" G_GUINT64_FORMAT " ", kind, channel);
  g_string_append_len(event, text, n);
  g_queue_push_tail(&events, event);
}
static void drop(guint *source) {
  if (*source)
    g_source_remove(*source);
  *source = 0;
}
static void close_input(Agent *a) {
  drop(&a->writing);
  if (a->child.writer >= 0)
    close(a->child.writer);
  a->child.writer = -1;
}
static void free_agent(void *data) {
  Agent *a = data;
  close_input(a);
  drop(&a->reading);
  drop(&a->deadline);
  drop(&a->reaping);
  close(a->child.reader);
  if (a->child.pid > 0)
    child_kill(a->child.pid);
  g_string_free(a->in, TRUE);
  g_string_free(a->out, TRUE);
  g_free(a);
}
static void ended(Agent *a, int code) {
  g_autofree char *text = g_strdup_printf("%d", code);
  push('E', a->channel, text, strlen(text));
  g_hash_table_remove(agents, &a->channel);
}
/* It saves its session after the last line, so let it exit by itself. */
static gboolean reap(void *data) {
  Agent *a = data;
  int status;
  pid_t done = waitpid(a->child.pid, &status, WNOHANG);
  if (!done && ++a->waited < 150)
    return G_SOURCE_CONTINUE;
  a->reaping = 0;
  if (done == a->child.pid) {
    kill(-a->child.pid, SIGKILL);
    a->child.pid = -1;
  }
  ended(a, done == -1 || !done ? 1 : WIFEXITED(status) ? WEXITSTATUS(status) : 1);
  return G_SOURCE_REMOVE;
}
static gboolean read_lines(int fd, GIOCondition condition, void *data) {
  Agent *a = data;
  char buf[65536];
  ssize_t n = read(fd, buf, sizeof buf);
  if (n < 0 && (errno == EINTR || errno == EAGAIN))
    return G_SOURCE_CONTINUE;
  if (n > 0) {
    size_t from = a->in->len;
    g_string_append_len(a->in, buf, n);
    char *start = a->in->str, *end;
    size_t taken = 0;
    while ((end = memchr(start + MAX(taken, from), '\n', a->in->len - MAX(taken, from)))) {
      push('A', a->channel, start + taken, end - start - taken);
      taken = end - start + 1;
    }
    g_string_erase(a->in, 0, taken);
    if (a->in->len <= LINE)
      return G_SOURCE_CONTINUE;
    child_kill(a->child.pid);
    a->child.pid = -1;
  }
  a->reading = 0;
  close_input(a);
  if (a->child.pid > 0)
    a->reaping = g_timeout_add(20, reap, a);
  else
    ended(a, 1);
  return G_SOURCE_REMOVE;
}
static gboolean write_lines(int fd, GIOCondition condition, void *data) {
  Agent *a = data;
  ssize_t n = write(fd, a->out->str, a->out->len);
  if (n > 0)
    g_string_erase(a->out, 0, n);
  gboolean failed = n < 0 && errno != EAGAIN && errno != EINTR;
  if (a->out->len && !failed)
    return G_SOURCE_CONTINUE;
  a->writing = 0;
  if (a->closing || failed)
    close_input(a);
  return G_SOURCE_REMOVE;
}
static gboolean expired(void *data) {
  Agent *a = data;
  a->deadline = 0;
  child_kill(a->child.pid);
  a->child.pid = -1;
  ended(a, 1);
  return G_SOURCE_REMOVE;
}

void host_agent(uint64_t channel, const char *arguments, size_t n) {
  g_hash_table_remove(agents, &channel);
  g_autofree char *program = g_find_program_in_path("claude");
  if (!program) {
    push('E', channel, "127", 3);
    return;
  }
  g_autofree char *text = g_strndup(arguments, n);
  g_auto(GStrv) flags = g_strsplit(text, "\n", -1);
  g_autoptr(GPtrArray) args = g_ptr_array_new();
  g_ptr_array_add(args, program);
  for (guint i = 0; flags[i]; i++)
    g_ptr_array_add(args, flags[i]);
  g_ptr_array_add(args, NULL);
  g_auto(GStrv) env = g_get_environ();
  /* Its own memory is shared by everything in this folder. A bot's memory stays private, and Bloody keeps it. */
  env = g_environ_setenv(env, "CLAUDE_CODE_DISABLE_AUTO_MEMORY", "1", TRUE);
  /* Work belongs to a turn. Nothing may go on after the turn has ended. */
  env = g_environ_setenv(env, "CLAUDE_CODE_DISABLE_BACKGROUND_TASKS", "1", TRUE);
  env = g_environ_setenv(env, "CLAUDE_AGENT_SDK_CLIENT_APP", "bloody/0.1.0", TRUE);
  Child child;
  if (!child_start((char *const *)args->pdata, home, env, &child)) {
    push('E', channel, "1", 1);
    return;
  }
  Agent *a = g_new0(Agent, 1);
  a->channel = channel;
  a->child = child;
  a->in = g_string_new(NULL);
  a->out = g_string_new(NULL);
  a->reading = g_unix_fd_add(child.reader, G_IO_IN | G_IO_HUP | G_IO_ERR, read_lines, a);
  g_hash_table_insert(agents, &a->channel, a);
}
void host_agent_send(uint64_t channel, const char *line, size_t n) {
  Agent *a = g_hash_table_lookup(agents, &channel);
  if (!a || a->child.writer < 0 || a->closing)
    return;
  g_string_append_len(a->out, line, n);
  g_string_append_c(a->out, '\n');
  if (!a->writing)
    a->writing = g_unix_fd_add(a->child.writer, G_IO_OUT | G_IO_HUP | G_IO_ERR, write_lines, a);
}
void host_agent_close(uint64_t channel) {
  Agent *a = g_hash_table_lookup(agents, &channel);
  if (!a)
    return;
  a->closing = TRUE;
  if (!a->writing)
    close_input(a);
}
void host_agent_expire(uint64_t channel, uint64_t seconds) {
  Agent *a = g_hash_table_lookup(agents, &channel);
  if (!a)
    return;
  drop(&a->deadline);
  a->deadline = g_timeout_add_seconds(MIN(seconds, 3600), expired, a);
}
/* Nothing more is heard from it, not even its end. */
void host_agent_kill(uint64_t channel) {
  for (GList *l = events.head, *next; l; l = next) {
    GString *event = l->data;
    next = l->next;
    if (g_ascii_strtoull(event->str + 1, NULL, 10) == channel) {
      g_string_free(event, TRUE);
      g_queue_delete_link(&events, l);
    }
  }
  g_hash_table_remove(agents, &channel);
}

void agents_start(const char *workdir) {
  home = workdir;
  agents = g_hash_table_new_full(g_int64_hash, g_int64_equal, NULL, free_agent);
}
void agents_stop(void) { g_hash_table_remove_all(agents); }
int agents_next(char *p, size_t n) {
  GString *event = g_queue_pop_head(&events);
  if (!event)
    return 0;
  int length = MIN(event->len, n);
  memcpy(p, event->str, length);
  g_string_free(event, TRUE);
  return length;
}

#define _GNU_SOURCE
#include "service.h"
#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <poll.h>
#include <signal.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

static sqlite3 *db;
static int listener, client = -1, reader = -1, writer = -1;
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
  sqlite3_stmt *q = NULL;
  int ok =
      sqlite3_prepare_v2(db, "INSERT OR REPLACE INTO workspace VALUES (1,?)",
                         -1, &q, 0) == SQLITE_OK &&
      sqlite3_bind_text(q, 1, p, n, SQLITE_STATIC) == SQLITE_OK &&
      sqlite3_step(q) == SQLITE_DONE;
  sqlite3_finalize(q);
  if (!ok)
    fprintf(stderr, "Save failed: %s\n", sqlite3_errmsg(db));
  return ok;
}

int32_t host_load(char *p, size_t n) {
  sqlite3_stmt *q = NULL;
  if (sqlite3_prepare_v2(db, "SELECT data FROM workspace WHERE id=1", -1, &q,
                         0) != SQLITE_OK)
    return -1;
  int rc = sqlite3_step(q), len = 0;
  if (rc == SQLITE_ROW) {
    len = sqlite3_column_bytes(q, 0);
    if (len <= 0 || (size_t)len > n)
      len = -1;
    else
      memcpy(p, sqlite3_column_text(q, 0), len);
  } else if (rc != SQLITE_DONE)
    len = -1;
  sqlite3_finalize(q);
  return len;
}

void host_publish(const char *p, size_t n) {
  if (client < 0)
    return;
  g_string_truncate(next_snapshot, 0);
  send_line(next_snapshot, p, n);
}

void host_rpc(const char *p, size_t n) { send_line(outgoing, p, n); }

static int launch(void) {
  int in[2], out[2];
  if (pipe2(in, O_CLOEXEC) || pipe2(out, O_CLOEXEC))
    return 0;
  pid_t pid = fork();
  if (!pid) {
    signal(SIGPIPE, SIG_DFL);
    if (chdir(workdir) || dup2(in[0], 0) < 0 || dup2(out[1], 1) < 0)
      _exit(126);
    execlp("codex", "codex", "app-server", "--listen", "stdio://", NULL);
    _exit(127);
  }
  close(in[0]);
  close(out[1]);
  reader = out[0];
  writer = in[1];
  fcntl(reader, F_SETFL, O_NONBLOCK);
  fcntl(writer, F_SETFL, O_NONBLOCK);
  return pid > 0;
}

int32_t host_restart(void) {
  if (reader >= 0)
    close(reader);
  if (writer >= 0)
    close(writer);
  reader = writer = -1;
  g_string_truncate(outgoing, 0);
  g_string_truncate(incoming, 0);
  return launch();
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
    struct pollfd fds[] = {{listener, POLLIN, 0},
                           {client, POLLIN | (snapshot->len ? POLLOUT : 0), 0},
                           {reader, POLLIN, 0},
                           {writer, outgoing->len ? POLLOUT : 0, 0}};
    if (poll(fds, 4, -1) < 0) {
      if (errno == EINTR)
        continue;
      return -1;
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
    if ((fds[2].revents && !receive(reader, incoming, n)) ||
        (fds[3].revents & POLLOUT && !flush(writer, outgoing))) {
      close(reader);
      close(writer);
      reader = writer = -1;
      g_string_truncate(outgoing, 0);
      g_string_truncate(incoming, 0);
      p[0] = 'X';
      return 1;
    }
  }
}

int main(void) {
  umask(0077);
  signal(SIGPIPE, SIG_IGN);
  signal(SIGCHLD, SIG_IGN);
  char *dir = g_build_filename(g_get_user_data_dir(), "bloody", NULL);
  workdir = g_build_filename(dir, "work", NULL);
  if (g_mkdir_with_parents(workdir, 0700) || chdir(dir))
    return 1;
  int lock = open("lock", O_CREAT | O_RDWR | O_CLOEXEC, 0600);
  if (lock < 0)
    return 1;
  if (flock(lock, LOCK_EX | LOCK_NB))
    return 0;
  struct sockaddr_un addr = {.sun_family = AF_UNIX, .sun_path = "service.sock"};
  listener = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  unlink(addr.sun_path);
  if (bind(listener, (void *)&addr, sizeof addr) || listen(listener, 4))
    return 1;
  if (sqlite3_open("workspace.sqlite", &db) ||
      sqlite3_exec(db,
                   "CREATE TABLE IF NOT EXISTS workspace(id INTEGER PRIMARY "
                   "KEY,data TEXT NOT NULL)",
                   0, 0, 0))
    return 1;
  incoming = g_string_new(NULL);
  requests = g_string_new(NULL);
  outgoing = g_string_new(NULL);
  snapshot = g_string_new(NULL);
  next_snapshot = g_string_new(NULL);
  if (!launch())
    return 1;
  int result = bloody_service();
  if (blood_last_trap_code()) {
    fprintf(stderr, "%s\n", blood_last_trap_msg());
    return 1;
  }
  return result;
}

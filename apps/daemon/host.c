#define _GNU_SOURCE
#include "service.h"
#include "workspace_store.h"
#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/prctl.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

static sqlite3 *db;
static int listener, shutdown_fd, shutting_down, client = -1, reader = -1, writer = -1;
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

void host_rpc(const char *p, size_t n) { send_line(outgoing, p, n); }

static int launch(void) {
  int in[2], out[2];
  if (pipe2(in, O_CLOEXEC))
    return 0;
  if (pipe2(out, O_CLOEXEC)) {
    close(in[0]);
    close(in[1]);
    return 0;
  }
  pid_t parent = getpid();
  pid_t pid = fork();
  if (!pid) {
    sigset_t signals;
    sigemptyset(&signals);
    signal(SIGPIPE, SIG_DFL);
    if (setpgid(0, 0) || prctl(PR_SET_PDEATHSIG, SIGTERM) ||
        getppid() != parent || sigprocmask(SIG_SETMASK, &signals, NULL) ||
        chdir(workdir) || dup2(in[0], 0) < 0 || dup2(out[1], 1) < 0)
      _exit(126);
    execlp("codex", "codex", "app-server", "--listen", "stdio://",
           "--forced-login-method", "chatgpt", NULL);
    _exit(127);
  }
  close(in[0]);
  close(out[1]);
  if (pid < 0) {
    close(in[1]);
    close(out[0]);
    return 0;
  }
  if (setpgid(pid, pid) < 0 && errno != EACCES && errno != ESRCH) {
    kill(pid, SIGKILL);
    while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
    close(in[1]);
    close(out[0]);
    return 0;
  }
  provider_pid = pid;
  reader = out[0];
  writer = in[1];
  fcntl(reader, F_SETFL, O_NONBLOCK);
  fcntl(writer, F_SETFL, O_NONBLOCK);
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

int32_t host_restart(void) {
  stop_provider();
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
    struct pollfd fds[] = {{listener, POLLIN, 0},
                           {client, POLLIN | (snapshot->len ? POLLOUT : 0), 0},
                           {reader, POLLIN, 0},
                           {writer, outgoing->len ? POLLOUT : 0, 0},
                           {shutdown_fd, POLLIN, 0}};
    if (poll(fds, 5, -1) < 0) {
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
  if (!launch())
    return 1;
  int result = bloody_service();
  stop_provider();
  sqlite3_close(db);
  unlink(addr.sun_path);
  if (blood_last_trap_code()) {
    fprintf(stderr, "%s\n", blood_last_trap_msg());
    return 1;
  }
  return shutting_down ? 0 : result;
}

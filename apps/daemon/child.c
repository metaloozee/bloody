#define _GNU_SOURCE
#include "child.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

int child_start(char *const args[], const char *workdir, char *const env[], Child *child) {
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
    execvpe(args[0], args, env);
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
  *child = (Child){pid, out[0], in[1]};
  fcntl(child->reader, F_SETFL, O_NONBLOCK);
  fcntl(child->writer, F_SETFL, O_NONBLOCK);
  return 1;
}

void child_kill(pid_t pid) {
  kill(-pid, SIGKILL);
  kill(pid, SIGKILL);
  while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
}

#pragma once
#include <stdint.h>
#include <sys/types.h>

typedef struct {
  pid_t pid;
  int reader, writer;
} Child;

/* Starts a program in its own process group with pipes on stdin and stdout. */
int child_start(char *const args[], const char *workdir, char *const env[], Child *child);
/* Ends the whole group, so nothing it started stays behind. */
void child_kill(pid_t pid);

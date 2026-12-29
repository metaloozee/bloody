#pragma once
#include <stddef.h>
#include <stdint.h>

/* Claude Code runs one process for each turn. Each has a channel: its thread's index, or the service's own. */
void agents_start(const char *workdir);
void agents_stop(void);
/* Moves the next event into p: 'A', the channel, a space and a line, or 'E', the channel, a space and an exit code. */
int agents_next(char *p, size_t n);

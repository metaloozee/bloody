#pragma once
#include <stdint.h>

/* Called when the user opens a notification, with the token that lets a window take focus. */
typedef void (*NotifyOpen)(uint64_t root, uint64_t thread, const char *token);

void notify_start(NotifyOpen open);
void notify_show(uint64_t root, uint64_t thread, char *title, char *body);
void notify_withdraw(uint64_t thread);

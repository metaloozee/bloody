#pragma once
#include <stddef.h>
#include <stdint.h>

int32_t host_browser_env(char *out, size_t capacity);
int32_t host_environment(char *out, size_t capacity);
int32_t host_server_url(const char *text, size_t n);
int32_t host_server_command(const char *line, size_t n, char *out, size_t capacity);
void host_server_key(char *data, size_t n);
int32_t host_load_secrets(char *out, size_t capacity);
int32_t host_save_secrets(const char *data, size_t n);
int32_t host_account_root(char *out, size_t capacity);
int32_t host_forget_account(const char *name, size_t n);
int32_t host_claude_servers(char *out, size_t capacity);

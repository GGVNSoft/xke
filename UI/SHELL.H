#pragma once

void shell_run(void);
/* run a single command line without the interactive line editor */
void shell_exec(char *cmd);
int shell_register_command(const char *name, void (*fn)(int argc, char **argv));
void shell_unregister_command(const char *name);
void shell_puts(const char *s);

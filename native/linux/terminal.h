#pragma once
#include "window.h"

typedef struct Terminal Terminal;
Terminal *pulse_terminal_open(int transcript);
const char *pulse_terminal_slave(Terminal *t);
void pulse_terminal_watch(Terminal *t, uint64_t run);
void pulse_terminal_close(Terminal *t, bool finish);
bool pulse_terminal_press(Window *w, const Press *p);

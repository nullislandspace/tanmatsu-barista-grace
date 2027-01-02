#pragma once
// Debug-console verbs for emulator/device testing (BARISTA_TESTKIT only).
// debugcon (main/testkit/debugcon.c) queues app-owned lines; console_pump()
// turns them into real input events via bsp_input_inject_event, so the
// picker and both model modules receive exactly the same events as a
// physical/USB keyboard. Exported from app.so (VER_CONSOLE in
// app_version.script) so modules can call it; modules never start
// debugcon themselves.
#include <stdbool.h>

bool console_handles(char const* line);
void console_pump(void);

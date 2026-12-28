#pragma once

#include <rex/types.h>
#include <rex/hal.h>

#define DE_MAX_WINDOWS 8

typedef enum de_app_id {
    DE_APP_TERMINAL = 0,
    DE_APP_MONITOR  = 1,
    DE_APP_FILES    = 2,
    DE_APP_BENCH    = 3,
} de_app_id_t;

typedef struct de_window {
    int32_t     id;
    de_app_id_t app;
    const char *title;
    int32_t     x;
    int32_t     y;
    int32_t     w;
    int32_t     h;
    bool        visible;
    bool        minimized;
} de_window_t;

void   de_init(void);
void   de_render(void);
void   de_handle_event(const hal_input_event_t *ev);
void   de_focus_window(int32_t id);
size_t de_window_count(void);
void   de_run_loop(void);

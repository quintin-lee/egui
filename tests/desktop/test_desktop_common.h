/* tests/desktop/test_desktop_common.h - shared desktop capture surface & harness. */
#ifndef EGUI_TEST_DESKTOP_COMMON_H
#define EGUI_TEST_DESKTOP_COMMON_H

#if !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "egui/egui.h"
#include "egui/async.h"
#include "egui/ft.h"

#include <stdio.h>
#include <string.h>

extern int g_fail;
extern int g_checks;

#define CHECK(cond) do { \
    g_checks++; \
    if (!(cond)) { g_fail++; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

#define MAX_CAP_W 1024
#define MAX_CAP_H 768

extern GuiColor g_cap[MAX_CAP_W * MAX_CAP_H];
extern GuiColor *g_tile_ptrs[2];
extern int16_t g_cap_w;
extern int16_t g_cap_h;

void cap_flush(const GuiRect *area, const GuiColor *px);
void cap_clear(GuiColor c);
GuiColor px_at(int x, int y);
GuiHal make_hal(int16_t w, int16_t h);

void run_desktop_core_tests(void);
void run_desktop_widgets_tests(void);
void run_desktop_hmi_tests(void);
void run_desktop_ai_tests(void);
void run_desktop_coverage_tests(void);

void desk_list_cell(GuiIdx node, uint32_t row, uint8_t col,
                    char *buf, uint16_t cap, void *user);
extern int g_desk_rt_links;
extern uint16_t g_desk_rt_link_id;
void on_desk_rt_link(GuiIdx node, uint16_t link_id, void *user);

#endif /* EGUI_TEST_DESKTOP_COMMON_H */

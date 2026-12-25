/* tests/mcu/test_mcu_common.h - shared capture surface & check harness. */
#ifndef EGUI_TEST_MCU_COMMON_H
#define EGUI_TEST_MCU_COMMON_H

#include "egui/egui.h"
#include "egui/async.h"

#include <stdio.h>
#include <string.h>

extern int g_fail;
extern int g_checks;

#define CHECK(cond)                                                \
    do {                                                           \
        g_checks++;                                                \
        if (!(cond)) {                                             \
            g_fail++;                                              \
            printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
        }                                                          \
    } while (0)

#define CAP_W 320
#define CAP_H 240

extern GuiColor g_cap[CAP_W * CAP_H];
extern int g_tiles_flushed;
extern GuiColor *g_tile_ptrs[2];

void cap_flush(const GuiRect *area, const GuiColor *px);
void cap_clear(GuiColor c);
GuiColor px(int x, int y);
GuiHal cap_hal(void);
GuiRect R(int16_t x1, int16_t y1, int16_t x2, int16_t y2);

static inline bool mcu_str_eq(const char *a, const char *b)
{
    if (!a || !b) return a == b;
    while (*a && *b) {
        if (*a != *b) return false;
        a++;
        b++;
    }
    return *a == *b;
}

void run_mcu_core_tests(void);
void run_mcu_widgets_tests(void);
void run_mcu_hmi_tests(void);
void run_mcu_ai_tests(void);
void run_mcu_coverage_tests(void);

extern int g_mcu_rt_links;
extern uint16_t g_mcu_rt_link_id;
void on_mcu_rt_link(GuiIdx node, uint16_t link_id, void *user);

#endif /* EGUI_TEST_MCU_COMMON_H */

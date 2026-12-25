/*
 * phone_demo.c - eGUI MCU profile: phone-style home screen + 6 apps + slides.
 *
 * Runs on the SDL2 simulator (port/sim) with a 320x240 RGB565 panel -
 * the exact memory budget of an MCU build (static pools, no malloc,
 * integer-only math, <=16 CSS classes, <=128 nodes).  The same node-tree
 * code compiles for a real MCU by swapping sim_hal() for a port/mcu HAL.
 *
 * Sliding & swipe gestures:
 *   - Home carousel (TAG_PAGEVIEW): swipe left/right between the 4x2 app
 *     icon grid (Page 0) and live interactive widgets (Page 1), or tap the
 *     bottom page indicator dots.
 *   - App slide transition & swipe-back (outer TAG_PAGEVIEW): tapping an app
 *     slides it in from the right (180ms EASE_OUT_QUAD); tapping "< Home",
 *     pressing Backspace, or swiping right inside any app slides back Home.
 *   - Control Center pull-down (TAG_DRAWER): tapping the status bar slides
 *     down quick Wi-Fi / Bluetooth / DND toggles and brightness slider.
 *
 * Apps:
 *   - Weather:  city selector, live metrics card, animated humidity gauge, 7-day chart
 *   - Music:    animated vinyl/EQ canvas, 3-track playlist, progress bar, volume slider
 *   - Settings: Wi-Fi / Bluetooth / DND switches, brightness slider, About dialog
 *   - Calc:     expression + result display, 4x4 color-coded keypad, integer arithmetic
 *   - People:   scrollable custom-painted contacts list, Call confirm & Message actions
 *   - Clock:    analog watch canvas (integer LUT) + digital clock + interactive stopwatch
 *
 * Build & run:
 *   cmake -B build && cmake --build build --target egui_phone
 *   ./build/egui_phone
 *   ./build/egui_phone --headless --swipe 260,110,40,110 --tick 200 --dump phone.ppm
 */
#include "egui/egui.h"
#include "font_ui.h"
#include "sim_port.h"
#include "phone_style.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PHONE_W 320
#define PHONE_H 240

enum {
    APP_WEATHER = 0,
    APP_MUSIC,
    APP_SETTINGS,
    APP_CALC,
    APP_CONTACTS,
    APP_CLOCK,
    APP_COUNT,
    APP_NONE = -1,
};

enum {
    ICON_ACTION_APP = 0,
    ICON_ACTION_INBOX,
};

typedef struct {
    const char *name;
    int app;
    uint8_t action;
    uint8_t glyph_id;
    GuiColor bg;
} AppIcon;

/* Double-buffered persistent text slot: egui_set_text() stores raw pointers
 * without copying, so alternating buffers keeps both old and new strings valid
 * during width comparison while avoiding redundant relayouts. */
typedef struct {
    char buf[2][48];
    uint8_t cur;
} TextSlot;

typedef struct {
    const char *city;
    const char *cond;
    const char *feels;
    const char *hilo;
    int16_t temp_c;
    int16_t humidity;
    int16_t series[7];
} WeatherCity;

typedef struct {
    const char *title;
    const char *artist;
    uint16_t dur_sec;
    GuiColor accent;
} TrackInfo;

typedef struct {
    const char *name;
    const char *phone;
    const char *initials;
    GuiColor avatar_bg;
} ContactInfo;

/* ---------------------------------------------------------------- datasets */
static const char *const g_app_titles[APP_COUNT] = {
    "Weather", "Music", "Settings", "Calc", "People", "Clock",
};

static const AppIcon g_icons[8] = {
    {"Wthr", APP_WEATHER, ICON_ACTION_APP, 0, EGUI_COL_RGB(0x3A, 0x82, 0xF6)},
    {"Music", APP_MUSIC, ICON_ACTION_APP, 1, EGUI_COL_RGB(0xE0, 0x52, 0x90)},
    {"Set", APP_SETTINGS, ICON_ACTION_APP, 2, EGUI_COL_RGB(0x64, 0x74, 0x8B)},
    {"Calc", APP_CALC, ICON_ACTION_APP, 3, EGUI_COL_RGB(0x10, 0xB9, 0x81)},
    {"Peo", APP_CONTACTS, ICON_ACTION_APP, 4, EGUI_COL_RGB(0xF5, 0x9E, 0x0B)},
    {"Clk", APP_CLOCK, ICON_ACTION_APP, 5, EGUI_COL_RGB(0x63, 0x66, 0xF1)},
    {"Pho", APP_CONTACTS, ICON_ACTION_APP, 6, EGUI_COL_RGB(0x22, 0xC5, 0x5E)},
    {"Mail", APP_NONE, ICON_ACTION_INBOX, 7, EGUI_COL_RGB(0x0E, 0xA5, 0xE9)},
};

static const WeatherCity g_cities[3] = {
    {"Shanghai", "Sunny", "Feels 26C  E 2", "H:27C  L:18C", 24, 48, {18, 22, 25, 24, 27, 23, 21}},
    {"Beijing", "Clear", "Feels 17C  N 4", "H:21C  L:11C", 19, 32, {14, 16, 19, 21, 18, 17, 20}},
    {"Shenzhen", "Cloudy", "Feels 30C  S 3", "H:31C  L:24C", 28, 76, {25, 26, 28, 29, 31, 28, 27}},
};
static const char *const g_city_names[3] = {"Shanghai", "Beijing", "Shenzhen"};
static const char *const g_wx_days[7] = {"M", "T", "W", "T", "F", "S", "S"};

static const TrackInfo g_tracks[3] = {
    {"eGUI in Motion", "eGUI Ensemble", 185, EGUI_COL_RGB(0xE0, 0x52, 0x90)},
    {"Static Pool", "C11 Quintet", 142, EGUI_COL_RGB(0x3B, 0x82, 0xF6)},
    {"Tile Pipeline", "RGB565 Quartet", 210, EGUI_COL_RGB(0x10, 0xB9, 0x81)},
};

static const char *const g_calc_keys[16] = {
    "7", "8", "9", "/", "4", "5", "6", "*", "1", "2", "3", "-", "C", "0", "=", "+",
};

static const ContactInfo g_contacts[8] = {
    {"Alice Chen", "138-0192-4410", "AC", EGUI_COL_RGB(0x3B, 0x82, 0xF6)},
    {"Bob Li", "139-2210-8832", "BL", EGUI_COL_RGB(0x10, 0xB9, 0x81)},
    {"Carol Wang", "136-5541-0921", "CW", EGUI_COL_RGB(0xE0, 0x52, 0x90)},
    {"Dave Wu", "135-8801-7723", "DW", EGUI_COL_RGB(0xF5, 0x9E, 0x0B)},
    {"Erin Zhao", "137-4490-1164", "EZ", EGUI_COL_RGB(0x8B, 0x5C, 0xF6)},
    {"Frank Sun", "150-6632-5509", "FS", EGUI_COL_RGB(0x06, 0xB6, 0xD4)},
    {"Grace Zhou", "158-3319-2045", "GZ", EGUI_COL_RGB(0xEF, 0x44, 0x44)},
    {"Henry Ma", "186-7712-9380", "HM", EGUI_COL_RGB(0x63, 0x66, 0xF1)},
};

/* 60-entry integer sine/cosine table scaled by 127 (0 = 12 o'clock). */
static const int8_t g_clock_dx[60] = {
    0,    13,   26,   39,   52,   64,   75,   85,  94,  103,  110,  116,  121,  124,  126,
    127,  126,  124,  121,  116,  110,  103,  94,  85,  75,   64,   52,   39,   26,   13,
    0,    -13,  -26,  -39,  -52,  -64,  -75,  -85, -94, -103, -110, -116, -121, -124, -126,
    -127, -126, -124, -121, -116, -110, -103, -94, -85, -75,  -64,  -52,  -39,  -26,  -13,
};
static const int8_t g_clock_dy[60] = {
    -127, -126, -124, -121, -116, -110, -103, -94, -85, -75,  -64,  -52,  -39,  -26,  -13,
    0,    13,   26,   39,   52,   64,   75,   85,  94,  103,  110,  116,  121,  124,  126,
    127,  126,  124,  121,  116,  110,  103,  94,  85,  75,   64,   52,   39,   26,   13,
    0,    -13,  -26,  -39,  -52,  -64,  -75,  -85, -94, -103, -110, -116, -121, -124, -126,
};

/* ---------------------------------------------------------------- state */
static GuiCtx g_ctx;
static GuiColor g_tiles[2][PHONE_W * EGUI_TILE_H];
static GuiColor *g_tile_bufs[2];
static bool g_node_overflow = false;

/* Root / navigation / drawer nodes. */
static GuiIdx g_nav_pv, g_home, g_home_pv, g_grid, g_dock;
static GuiIdx g_app_host, g_nav_title;
static GuiIdx g_lbl_clock, g_lbl_flags, g_lbl_battery;
static GuiIdx g_app_panel[APP_COUNT];
static GuiIdx g_drawer, g_cc_wifi, g_cc_blu, g_cc_dnd, g_cc_bright, g_cc_bright_lbl;

/* Home Page 1 widgets. */
static GuiIdx g_w_wx_city, g_w_wx_val, g_w_clk_val;
static GuiIdx g_w_mus_title, g_w_mus_artist, g_w_mus_play;

/* App widgets. */
static GuiIdx g_wx_seg, g_wx_temp, g_wx_feels, g_wx_hilo, g_wx_gauge, g_wx_chart;
static GuiIdx g_music_art, g_music_title, g_music_artist, g_music_prog;
static GuiIdx g_music_elapsed, g_music_dur, g_music_play_btn, g_music_vol, g_music_vol_lbl;
static GuiIdx g_sw_wifi, g_sw_blu, g_sw_dnd, g_set_bright, g_set_bright_lbl;
static GuiIdx g_calc_expr, g_calc_disp, g_calc_grid;
static GuiIdx g_list_contacts, g_contact_sel_lbl;
static GuiIdx g_clk_canvas, g_clk_digital, g_sw_lbl, g_sw_start_btn;

/* Text slots & msgbox buffers (all static lifetime). */
static TextSlot g_ts_clock, g_ts_flags, g_ts_batt;
static TextSlot g_ts_wx_temp, g_ts_wx_feels, g_ts_wx_hilo, g_ts_w_wx_val;
static TextSlot g_ts_music_el, g_ts_music_dur, g_ts_music_vol;
static TextSlot g_ts_bright, g_ts_cc_bright, g_ts_calc_expr, g_ts_calc_disp;
static TextSlot g_ts_contact_sel, g_ts_clk_dig, g_ts_w_clk, g_ts_sw;
static char g_msgbox_title[32];
static char g_msgbox_body[160];

/* Live state. */
static int g_active_app = APP_NONE;
static int g_track_idx = 0;
static int g_playing = 0;
static uint32_t g_track_pos_ms = 52000u;
static uint16_t g_music_phase = 0;
static int g_volume = 65;
static int g_brightness = 80;
static int g_battery = 86;
static int g_wifi_on = 1, g_blu_on = 1, g_dnd_on = 0;
static uint32_t g_clock_sec = 12u * 3600u + 34u * 60u + 56u;
static uint32_t g_clock_ms_accum = 0;
static int g_sw_running = 0;
static uint32_t g_sw_ms = 0;

/* Calculator integer state machine. */
typedef struct {
    int64_t acc;
    int64_t cur;
    char op;
    bool has_op;
    bool entering;
    bool err;
} CalcState;
static CalcState g_calc = {0, 0, 0, false, false, false};

/* ------------------------------------------------------------- helpers */
static GuiIdx safe_add_node(GuiIdx parent, uint8_t tag, GuiClassMask cls)
{
    GuiIdx idx = egui_add_node(&g_ctx, parent, tag, cls);
    if (idx == EGUI_NULL_IDX && !g_node_overflow) {
        g_node_overflow = true;
        fprintf(stderr, "mcu_phone: node pool exhausted (EGUI_MAX_NODES=%d)\n", EGUI_MAX_NODES);
    }
    return idx;
}

static void set_slot_text(GuiIdx node, TextSlot *slot, const char *text)
{
    if (node == EGUI_NULL_IDX || !slot || !text) return;
    if (strcmp(slot->buf[slot->cur], text) == 0) return;
    slot->cur ^= 1u;
    snprintf(slot->buf[slot->cur], sizeof(slot->buf[0]), "%s", text);
    egui_set_text(&g_ctx, node, slot->buf[slot->cur]);
}

static GuiIdx add_label(GuiIdx parent, GuiClassMask cls, const char *text)
{
    GuiIdx l = safe_add_node(parent, TAG_LABEL, cls);
    if (l != EGUI_NULL_IDX && text) egui_set_text(&g_ctx, l, text);
    return l;
}

static void open_msgbox_fmt(const char *title, const char *body)
{
    snprintf(g_msgbox_title, sizeof(g_msgbox_title), "%s", title ? title : "");
    snprintf(g_msgbox_body, sizeof(g_msgbox_body), "%s", body ? body : "");
    egui_msgbox_open(&g_ctx, g_msgbox_title, g_msgbox_body, EGUI_MSGBOX_OK, NULL);
}

static uint16_t count_active_nodes(void)
{
    uint16_t cnt = 0;
    for (uint16_t i = 0; i < EGUI_MAX_NODES; i++) {
        if ((g_ctx.nodes[i].reserved & EGUI_NODE_FREE) == 0u) cnt++;
    }
    return cnt;
}

static void sync_toggles_ui(void)
{
    egui_set_state(&g_ctx, g_sw_wifi, ST_CHECKED, g_wifi_on != 0);
    egui_set_state(&g_ctx, g_sw_blu, ST_CHECKED, g_blu_on != 0);
    egui_set_state(&g_ctx, g_sw_dnd, ST_CHECKED, g_dnd_on != 0);

    if (g_wifi_on)
        egui_add_class(&g_ctx, g_cc_wifi, CLS_ACCENTBTN);
    else
        egui_remove_class(&g_ctx, g_cc_wifi, CLS_ACCENTBTN);
    if (g_blu_on)
        egui_add_class(&g_ctx, g_cc_blu, CLS_ACCENTBTN);
    else
        egui_remove_class(&g_ctx, g_cc_blu, CLS_ACCENTBTN);
    if (g_dnd_on)
        egui_add_class(&g_ctx, g_cc_dnd, CLS_ACCENTBTN);
    else
        egui_remove_class(&g_ctx, g_cc_dnd, CLS_ACCENTBTN);
}

static void update_status_bar(void)
{
    char buf[24];
    snprintf(buf, sizeof(buf), "%02u:%02u", (unsigned)((g_clock_sec / 3600u) % 24u),
             (unsigned)((g_clock_sec % 3600u) / 60u));
    set_slot_text(g_lbl_clock, &g_ts_clock, buf);

    if (g_dnd_on) {
        snprintf(buf, sizeof(buf), "DND");
    } else {
        snprintf(buf, sizeof(buf), "%s%s%s", g_wifi_on ? "WiFi" : "",
                 (g_wifi_on && g_blu_on) ? " " : "", g_blu_on ? "BT" : "");
        if (!buf[0]) snprintf(buf, sizeof(buf), "Offline");
    }
    set_slot_text(g_lbl_flags, &g_ts_flags, buf);

    snprintf(buf, sizeof(buf), "%d%%", g_battery);
    set_slot_text(g_lbl_battery, &g_ts_batt, buf);
}

/* ------------------------------------------------------ navigation */
static void show_app(int app, bool animated)
{
    if (app < 0 || app >= APP_COUNT) return;
    if (egui_drawer_is_open(&g_ctx)) egui_drawer_close(&g_ctx);
    egui_set_text(&g_ctx, g_nav_title, g_app_titles[app]);
    for (int i = 0; i < APP_COUNT; i++)
        egui_set_visible(&g_ctx, g_app_panel[i], i == app);
    g_active_app = app;
    egui_gridview_set_selected(&g_ctx, g_grid, -1);
    egui_pageview_set_flags(&g_ctx, g_nav_pv, 0u);
    egui_layout_subtree(&g_ctx, g_app_host);
    if (animated && egui_pageview_get_page(&g_ctx, g_nav_pv) == 0u) {
        egui_pageview_scroll_to(&g_ctx, g_nav_pv, 1u, 180u);
    } else {
        egui_pageview_set_page(&g_ctx, g_nav_pv, 1u);
        egui_invalidate(&g_ctx, (GuiRect){0, 0, PHONE_W - 1, PHONE_H - 1});
    }
}

static void go_home(bool animated)
{
    egui_gridview_set_selected(&g_ctx, g_grid, -1);
    if (animated && egui_pageview_get_page(&g_ctx, g_nav_pv) != 0u) {
        egui_pageview_scroll_to(&g_ctx, g_nav_pv, 0u, 180u);
    } else {
        g_active_app = APP_NONE;
        egui_pageview_set_flags(&g_ctx, g_nav_pv, EGUI_PAGEVIEW_NO_SWIPE);
        egui_pageview_set_page(&g_ctx, g_nav_pv, 0u);
        egui_invalidate(&g_ctx, (GuiRect){0, 0, PHONE_W - 1, PHONE_H - 1});
    }
}

static void on_nav_page_change(GuiIdx node, uint16_t page, void *user)
{
    (void)node;
    (void)user;
    if (page == 0u) {
        g_active_app = APP_NONE;
        egui_pageview_set_flags(&g_ctx, g_nav_pv, EGUI_PAGEVIEW_NO_SWIPE);
        egui_gridview_set_selected(&g_ctx, g_grid, -1);
    }
}

static void on_back_home(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    go_home(true);
}

static void on_statusbar_click(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    if (egui_drawer_is_open(&g_ctx)) {
        egui_drawer_close_animated(&g_ctx, 160u);
    } else {
        egui_drawer_open_animated(&g_ctx, g_drawer, EGUI_DRAWER_TOP, 108, true, 180u, NULL);
    }
}

static void on_drawer_close(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    egui_drawer_close_animated(&g_ctx, 160u);
}

static bool on_shortcut(GuiKey key, uint8_t mods, void *user)
{
    (void)mods;
    (void)user;
    if (key == EGUI_KEY_BACKSPACE && !egui_msgbox_is_open(&g_ctx)) {
        if (egui_drawer_is_open(&g_ctx)) {
            egui_drawer_close_animated(&g_ctx, 160u);
            return true;
        }
        if (g_active_app != APP_NONE) {
            go_home(true);
            return true;
        }
    }
    return false;
}

static void open_inbox_dialog(void)
{
    open_msgbox_fmt("Inbox (3)", "Alice: Build passed!\n"
                                 "Bob: Meeting at 15:00\n"
                                 "Sys: MCU RAM 0 malloc");
}

/* ------------------------------------------------------ home icon grid */
static void draw_app_glyph(GuiColor *buf, int16_t stride, const GuiRect *tile, const GuiRect *clip,
                           GuiRect tr, uint8_t glyph_id)
{
    int16_t cx = (int16_t)((tr.x1 + tr.x2) / 2);
    int16_t cy = (int16_t)((tr.y1 + tr.y2) / 2);
    GuiColor fg = EGUI_COLOR_WHITE;

    switch (glyph_id) {
    case 0: /* Weather: sun + cloud */
        egui_draw_circle(buf, stride, tile, clip, (int16_t)(cx - 4), (int16_t)(cy - 4), 6,
                         EGUI_COL_RGB(0xFD, 0xE0, 0x47), true);
        egui_draw_circle(buf, stride, tile, clip, (int16_t)(cx + 2), (int16_t)(cy + 3), 6, fg,
                         true);
        egui_draw_circle(buf, stride, tile, clip, (int16_t)(cx - 5), (int16_t)(cy + 4), 5, fg,
                         true);
        egui_draw_rrect(
            buf, stride, tile, clip,
            (GuiRect){(int16_t)(cx - 8), (int16_t)(cy + 2), (int16_t)(cx + 9), (int16_t)(cy + 9)},
            3, fg);
        break;
    case 1: /* Music: beamed eighth notes */
        egui_draw_circle(buf, stride, tile, clip, (int16_t)(cx - 6), (int16_t)(cy + 6), 4, fg,
                         true);
        egui_draw_circle(buf, stride, tile, clip, (int16_t)(cx + 5), (int16_t)(cy + 4), 4, fg,
                         true);
        egui_draw_line(buf, stride, tile, clip, (int16_t)(cx - 3), (int16_t)(cy - 8),
                       (int16_t)(cx - 3), (int16_t)(cy + 6), 2, fg);
        egui_draw_line(buf, stride, tile, clip, (int16_t)(cx + 8), (int16_t)(cy - 10),
                       (int16_t)(cx + 8), (int16_t)(cy + 4), 2, fg);
        egui_draw_line(buf, stride, tile, clip, (int16_t)(cx - 3), (int16_t)(cy - 8),
                       (int16_t)(cx + 8), (int16_t)(cy - 10), 3, fg);
        break;
    case 2: /* Settings: gear ring + 4 cardinal teeth */
        egui_draw_circle(buf, stride, tile, clip, cx, cy, 9, fg, false);
        egui_draw_circle(buf, stride, tile, clip, cx, cy, 8, fg, false);
        egui_draw_circle(buf, stride, tile, clip, cx, cy, 4, fg, false);
        egui_draw_line(buf, stride, tile, clip, cx, (int16_t)(cy - 12), cx, (int16_t)(cy - 8), 3,
                       fg);
        egui_draw_line(buf, stride, tile, clip, cx, (int16_t)(cy + 8), cx, (int16_t)(cy + 12), 3,
                       fg);
        egui_draw_line(buf, stride, tile, clip, (int16_t)(cx - 12), cy, (int16_t)(cx - 8), cy, 3,
                       fg);
        egui_draw_line(buf, stride, tile, clip, (int16_t)(cx + 8), cy, (int16_t)(cx + 12), cy, 3,
                       fg);
        break;
    case 3: /* Calc: 2x2 operator quadrants (+, -, x, =) */
        egui_draw_line(buf, stride, tile, clip, (int16_t)(cx - 9), (int16_t)(cy - 5),
                       (int16_t)(cx - 3), (int16_t)(cy - 5), 2, fg);
        egui_draw_line(buf, stride, tile, clip, (int16_t)(cx - 6), (int16_t)(cy - 8),
                       (int16_t)(cx - 6), (int16_t)(cy - 2), 2, fg);
        egui_draw_line(buf, stride, tile, clip, (int16_t)(cx + 3), (int16_t)(cy - 5),
                       (int16_t)(cx + 9), (int16_t)(cy - 5), 2, fg);
        egui_draw_line(buf, stride, tile, clip, (int16_t)(cx - 8), (int16_t)(cy + 3),
                       (int16_t)(cx - 3), (int16_t)(cy + 8), 2, fg);
        egui_draw_line(buf, stride, tile, clip, (int16_t)(cx - 3), (int16_t)(cy + 3),
                       (int16_t)(cx - 8), (int16_t)(cy + 8), 2, fg);
        egui_draw_line(buf, stride, tile, clip, (int16_t)(cx + 3), (int16_t)(cy + 4),
                       (int16_t)(cx + 9), (int16_t)(cy + 4), 2, fg);
        egui_draw_line(buf, stride, tile, clip, (int16_t)(cx + 3), (int16_t)(cy + 8),
                       (int16_t)(cx + 9), (int16_t)(cy + 8), 2, fg);
        break;
    case 4: /* People: head + shoulders */
        egui_draw_circle(buf, stride, tile, clip, cx, (int16_t)(cy - 5), 5, fg, true);
        egui_draw_rrect(
            buf, stride, tile, clip,
            (GuiRect){(int16_t)(cx - 9), (int16_t)(cy + 2), (int16_t)(cx + 9), (int16_t)(cy + 10)},
            5, fg);
        break;
    case 5: /* Clock: dial + hands */
        egui_draw_circle(buf, stride, tile, clip, cx, cy, 11, fg, false);
        egui_draw_line(buf, stride, tile, clip, cx, cy, cx, (int16_t)(cy - 7), 2, fg);
        egui_draw_line(buf, stride, tile, clip, cx, cy, (int16_t)(cx + 6), (int16_t)(cy + 2), 2,
                       fg);
        break;
    case 6: /* Phone: handset arc */
        egui_draw_arc(buf, stride, tile, clip, cx, (int16_t)(cy + 2), 10, 4, 210, 120, fg);
        egui_draw_circle(buf, stride, tile, clip, (int16_t)(cx - 8), (int16_t)(cy + 6), 3, fg,
                         true);
        egui_draw_circle(buf, stride, tile, clip, (int16_t)(cx + 8), (int16_t)(cy + 6), 3, fg,
                         true);
        break;
    default: /* Mail: envelope */
        egui_draw_rrect_border(
            buf, stride, tile, clip,
            (GuiRect){(int16_t)(cx - 11), (int16_t)(cy - 8), (int16_t)(cx + 11), (int16_t)(cy + 8)},
            2, 2, fg);
        egui_draw_line(buf, stride, tile, clip, (int16_t)(cx - 10), (int16_t)(cy - 6), cx,
                       (int16_t)(cy + 1), 2, fg);
        egui_draw_line(buf, stride, tile, clip, (int16_t)(cx + 10), (int16_t)(cy - 6), cx,
                       (int16_t)(cy + 1), 2, fg);
        break;
    }
}

static bool draw_app_icon(const GuiCtx *ctx, GuiIdx node, uint32_t item_idx, GuiRect cell_rect,
                          const GuiRect *tile, const GuiRect *clip, GuiColor *buf, int16_t stride,
                          bool selected, bool hovered, void *user)
{
    (void)node;
    (void)user;
    if (item_idx >= 8u) return true;
    int16_t cw = (int16_t)(cell_rect.x2 - cell_rect.x1 + 1);
    int16_t ts = 46;
    int16_t tx = (int16_t)(cell_rect.x1 + (cw - ts) / 2);
    int16_t ty = (int16_t)(cell_rect.y1 + 4);
    GuiRect tr = {tx, ty, (int16_t)(tx + ts - 1), (int16_t)(ty + ts - 1)};

    if (selected || hovered) {
        GuiRect hr = {(int16_t)(tr.x1 - 2), (int16_t)(tr.y1 - 2), (int16_t)(tr.x2 + 2),
                      (int16_t)(tr.y2 + 2)};
        egui_draw_rrect_border(buf, stride, tile, clip, hr, 14, 2, EGUI_COL_RGB(0x6E, 0xA8, 0xFF));
    }
    egui_draw_rrect(buf, stride, tile, clip, tr, 12, g_icons[item_idx].bg);
    draw_app_glyph(buf, stride, tile, clip, tr, g_icons[item_idx].glyph_id);

    GuiRect lr = {cell_rect.x1, (int16_t)(ty + ts + 2), (int16_t)(cell_rect.x1 + cw - 1),
                  cell_rect.y2};
    egui_paint_str_in_rect(ctx, buf, stride, tile, clip, lr, g_icons[item_idx].name, 10,
                           EGUI_COL_RGB(0xDC, 0xE6, 0xF8), TEXT_ALIGN_CENTER);
    return true;
}

static void icon_label(uint32_t item_idx, char *buf, uint16_t cap, void *user)
{
    (void)user;
    if (item_idx < 8u)
        snprintf(buf, cap, "%s", g_icons[item_idx].name);
    else
        snprintf(buf, cap, "?");
}

static void on_icon_launch(GuiIdx node, uint32_t item_idx, void *user)
{
    (void)node;
    (void)user;
    if (item_idx >= 8u) return;
    egui_gridview_set_selected(&g_ctx, g_grid, -1);
    if (g_icons[item_idx].action == ICON_ACTION_INBOX) {
        open_inbox_dialog();
        return;
    }
    if (g_icons[item_idx].app != APP_NONE) {
        show_app(g_icons[item_idx].app, true);
    }
}

static void on_widget_weather_click(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    show_app(APP_WEATHER, true);
}
static void on_widget_clock_click(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    show_app(APP_CLOCK, true);
}

/* ------------------------------------------------------ dock */
static void on_dock_phone(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    show_app(APP_CONTACTS, true);
}
static void on_dock_calc(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    show_app(APP_CALC, true);
}
static void on_dock_messages(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    open_inbox_dialog();
}

/* ------------------------------------------------------ app: weather */
static void apply_weather_city(int idx, bool animate_gauge)
{
    if (idx < 0 || idx >= 3) return;
    const WeatherCity *c = &g_cities[idx];
    char buf[40];
    snprintf(buf, sizeof(buf), "%d C  %s", (int)c->temp_c, c->cond);
    set_slot_text(g_wx_temp, &g_ts_wx_temp, buf);
    set_slot_text(g_wx_feels, &g_ts_wx_feels, c->feels);
    set_slot_text(g_wx_hilo, &g_ts_wx_hilo, c->hilo);

    egui_set_text(&g_ctx, g_w_wx_city, c->city);
    set_slot_text(g_w_wx_val, &g_ts_w_wx_val, buf);

    if (animate_gauge) {
        egui_gauge_animate_to(&g_ctx, g_wx_gauge, c->humidity, 350, EGUI_EASE_OUT_QUAD);
    } else {
        egui_gauge_set_value(&g_ctx, g_wx_gauge, c->humidity);
    }
    egui_chart_set_series(&g_ctx, g_wx_chart, 0, c->series, 7, EGUI_COL_RGB(0x4E, 0xA8, 0xFF));
}

static void on_city_change(GuiIdx n, uint16_t index, void *u)
{
    (void)n;
    (void)u;
    apply_weather_city((int)index, true);
}

/* ------------------------------------------------------ app: music */
static void draw_music_art(const GuiCtx *ctx, GuiIdx node, GuiColor *buf, int16_t stride,
                           const GuiRect *tile, const GuiRect *clip, GuiRect bounds, void *user)
{
    (void)ctx;
    (void)node;
    (void)user;
    GuiColor accent = g_tracks[g_track_idx].accent;
    egui_draw_rrect(buf, stride, tile, clip, bounds, 8, EGUI_COL_RGB(0x0E, 0x17, 0x2A));
    egui_draw_rrect_border(buf, stride, tile, clip, bounds, 8, 1, accent);

    int16_t cx = (int16_t)((bounds.x1 + bounds.x2) / 2);
    int16_t cy = (int16_t)((bounds.y1 + bounds.y2) / 2);
    egui_draw_circle(buf, stride, tile, clip, cx, cy, 20, EGUI_COL_RGB(0x1E, 0x29, 0x3B), true);
    egui_draw_circle(buf, stride, tile, clip, cx, cy, 16, EGUI_COL_RGB(0x33, 0x41, 0x55), false);
    egui_draw_circle(buf, stride, tile, clip, cx, cy, 7, accent, true);
    egui_draw_circle(buf, stride, tile, clip, cx, cy, 2, EGUI_COL_RGB(0x0E, 0x17, 0x2A), true);

    /* Rotating tonearm / highlight arc while playing */
    int16_t ang = (int16_t)((g_music_phase * 15u) % 360u);
    egui_draw_arc(buf, stride, tile, clip, cx, cy, 13, 2, ang, 70, EGUI_COLOR_WHITE);

    /* 4 small equalizer bars at the bottom */
    for (int i = 0; i < 4; i++) {
        int16_t bh =
            g_playing ? (int16_t)(4 + (((g_music_phase + (uint16_t)(i * 3)) % 5u) * 2u)) : 4;
        int16_t bx = (int16_t)(bounds.x1 + 6 + i * 5);
        int16_t by2 = (int16_t)(bounds.y2 - 4);
        GuiRect bar = {bx, (int16_t)(by2 - bh), (int16_t)(bx + 2), by2};
        egui_draw_rect(buf, stride, tile, clip, bar, accent);
    }
}

static void refresh_music_ui(void)
{
    const TrackInfo *tr = &g_tracks[g_track_idx];
    egui_set_text(&g_ctx, g_music_title, tr->title);
    egui_set_text(&g_ctx, g_music_artist, tr->artist);
    egui_set_text(&g_ctx, g_w_mus_title, tr->title);
    egui_set_text(&g_ctx, g_w_mus_artist, tr->artist);

    uint32_t el_s = g_track_pos_ms / 1000u;
    if (el_s > tr->dur_sec) el_s = tr->dur_sec;
    int16_t pct = (int16_t)(tr->dur_sec ? ((el_s * 100u) / tr->dur_sec) : 0u);
    egui_set_value(&g_ctx, g_music_prog, pct);

    char buf[16];
    snprintf(buf, sizeof(buf), "%02u:%02u", (unsigned)(el_s / 60u), (unsigned)(el_s % 60u));
    set_slot_text(g_music_elapsed, &g_ts_music_el, buf);
    snprintf(buf, sizeof(buf), "%02u:%02u", (unsigned)(tr->dur_sec / 60u),
             (unsigned)(tr->dur_sec % 60u));
    set_slot_text(g_music_dur, &g_ts_music_dur, buf);
    const char *p_lbl = g_playing ? "Pause" : "Play";
    egui_set_text(&g_ctx, g_music_play_btn, p_lbl);
    egui_set_text(&g_ctx, g_w_mus_play, p_lbl);
    egui_invalidate_node(&g_ctx, g_music_art);
}

static void on_music_play(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    g_playing = !g_playing;
    refresh_music_ui();
}

static void on_music_prev(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    g_track_idx = (g_track_idx + 2) % 3;
    g_track_pos_ms = 0;
    refresh_music_ui();
}

static void on_music_next(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    g_track_idx = (g_track_idx + 1) % 3;
    g_track_pos_ms = 0;
    refresh_music_ui();
}

static void on_volume_change(GuiIdx n, int16_t value, void *u)
{
    (void)n;
    (void)u;
    g_volume = (int)value;
    char buf[8];
    snprintf(buf, sizeof(buf), "%d%%", g_volume);
    set_slot_text(g_music_vol_lbl, &g_ts_music_vol, buf);
}

/* ------------------------------------------------------ app: settings & control center */
static void apply_wifi(int on, bool show_toast)
{
    g_wifi_on = on ? 1 : 0;
    sync_toggles_ui();
    update_status_bar();
    if (show_toast)
        egui_toast_show(&g_ctx, g_wifi_on ? "Wi-Fi ON" : "Wi-Fi OFF", EGUI_TOAST_INFO, 900);
}

static void apply_blu(int on, bool show_toast)
{
    g_blu_on = on ? 1 : 0;
    sync_toggles_ui();
    update_status_bar();
    if (show_toast)
        egui_toast_show(&g_ctx, g_blu_on ? "Bluetooth ON" : "Bluetooth OFF", EGUI_TOAST_INFO, 900);
}

static void apply_dnd(int on, bool show_toast)
{
    g_dnd_on = on ? 1 : 0;
    sync_toggles_ui();
    update_status_bar();
    if (show_toast)
        egui_toast_show(&g_ctx, g_dnd_on ? "DND enabled" : "DND disabled", EGUI_TOAST_INFO, 900);
}

static void apply_brightness(int val)
{
    if (val < 0) val = 0;
    if (val > 100) val = 100;
    g_brightness = val;
    egui_set_value(&g_ctx, g_set_bright, (int16_t)g_brightness);
    egui_set_value(&g_ctx, g_cc_bright, (int16_t)g_brightness);
    char buf[8];
    snprintf(buf, sizeof(buf), "%d%%", g_brightness);
    set_slot_text(g_set_bright_lbl, &g_ts_bright, buf);
    set_slot_text(g_cc_bright_lbl, &g_ts_cc_bright, buf);
}

static void on_switch_wifi(GuiIdx n, void *u)
{
    (void)u;
    apply_wifi((g_ctx.nodes[n].state & ST_CHECKED) != 0, true);
}
static void on_switch_blu(GuiIdx n, void *u)
{
    (void)u;
    apply_blu((g_ctx.nodes[n].state & ST_CHECKED) != 0, true);
}
static void on_switch_dnd(GuiIdx n, void *u)
{
    (void)u;
    apply_dnd((g_ctx.nodes[n].state & ST_CHECKED) != 0, true);
}

static void on_cc_wifi(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    apply_wifi(!g_wifi_on, false);
}
static void on_cc_blu(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    apply_blu(!g_blu_on, false);
}
static void on_cc_dnd(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    apply_dnd(!g_dnd_on, false);
}

static void on_bright_change(GuiIdx n, int16_t value, void *u)
{
    (void)n;
    (void)u;
    apply_brightness((int)value);
}

static void on_about_click(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    char body[160];
    snprintf(body, sizeof(body),
             "eGUI MCU Phone\n"
             "Panel: 320x240 RGB565\n"
             "Nodes: %u / %d\n"
             "Heap: 0 bytes (static)",
             (unsigned)count_active_nodes(), EGUI_MAX_NODES);
    open_msgbox_fmt("About Device", body);
}

/* ------------------------------------------------------ app: calculator */
static bool is_calc_op(char c)
{
    return c == '+' || c == '-' || c == '*' || c == '/';
}

static int64_t eval_calc_op(int64_t a, int64_t b, char op, bool *err)
{
    int64_t res = 0;
    switch (op) {
    case '+':
        res = a + b;
        break;
    case '-':
        res = a - b;
        break;
    case '*':
        res = a * b;
        break;
    case '/':
        if (b == 0) {
            *err = true;
            return 0;
        }
        res = a / b;
        break;
    default:
        res = b;
        break;
    }
    if (res > 999999999LL) res = 999999999LL;
    if (res < -999999999LL) res = -999999999LL;
    return res;
}

static void update_calc_display(void)
{
    char expr[32];
    char val[24];
    if (g_calc.err) {
        snprintf(expr, sizeof(expr), "Error");
        snprintf(val, sizeof(val), "Div by 0");
    } else {
        if (g_calc.has_op) {
            snprintf(expr, sizeof(expr), "%lld %c", (long long)g_calc.acc, g_calc.op);
        } else {
            snprintf(expr, sizeof(expr), " ");
        }
        snprintf(val, sizeof(val), "%lld", (long long)g_calc.cur);
    }
    set_slot_text(g_calc_expr, &g_ts_calc_expr, expr);
    set_slot_text(g_calc_disp, &g_ts_calc_disp, val);
}

static void calc_press(const char *key)
{
    char k = key[0];
    if (k == 'C') {
        memset(&g_calc, 0, sizeof(g_calc));
        update_calc_display();
        return;
    }
    if (g_calc.err) {
        if (k >= '0' && k <= '9') {
            memset(&g_calc, 0, sizeof(g_calc));
        } else {
            return;
        }
    }
    if (k >= '0' && k <= '9') {
        int digit = k - '0';
        if (!g_calc.entering) {
            g_calc.cur = digit;
            g_calc.entering = true;
        } else if (g_calc.cur < 99999999LL && g_calc.cur > -99999999LL) {
            g_calc.cur = g_calc.cur * 10 + (g_calc.cur < 0 ? -digit : digit);
        }
    } else if (is_calc_op(k)) {
        if (g_calc.has_op && g_calc.entering) {
            g_calc.acc = eval_calc_op(g_calc.acc, g_calc.cur, g_calc.op, &g_calc.err);
            g_calc.cur = g_calc.acc;
        } else {
            g_calc.acc = g_calc.cur;
        }
        g_calc.op = k;
        g_calc.has_op = true;
        g_calc.entering = false;
    } else if (k == '=') {
        if (g_calc.has_op) {
            g_calc.cur = eval_calc_op(g_calc.acc, g_calc.cur, g_calc.op, &g_calc.err);
            g_calc.acc = g_calc.cur;
            g_calc.has_op = false;
            g_calc.entering = false;
        }
    }
    update_calc_display();
}

static bool draw_calc_key(const GuiCtx *ctx, GuiIdx node, uint32_t item_idx, GuiRect cell_rect,
                          const GuiRect *tile, const GuiRect *clip, GuiColor *buf, int16_t stride,
                          bool selected, bool hovered, void *user)
{
    (void)node;
    (void)user;
    if (item_idx >= 16u) return true;
    const char *lbl = g_calc_keys[item_idx];
    char ch = lbl[0];
    GuiColor fill = EGUI_COL_RGB(0x1E, 0x2C, 0x4A);
    GuiColor edge = EGUI_COL_RGB(0x2E, 0x40, 0x66);
    if (ch == 'C') {
        fill = EGUI_COL_RGB(0xB9, 0x1C, 0x1C);
        edge = EGUI_COL_RGB(0xEF, 0x44, 0x44);
    } else if (ch == '=') {
        fill = EGUI_COL_RGB(0x25, 0x63, 0xEB);
        edge = EGUI_COL_RGB(0x60, 0xA5, 0xFA);
    } else if (is_calc_op(ch)) {
        fill = EGUI_COL_RGB(0xB4, 0x53, 0x09);
        edge = EGUI_COL_RGB(0xF5, 0x9E, 0x0B);
    }
    if (selected || hovered) edge = EGUI_COLOR_WHITE;
    egui_draw_rrect(buf, stride, tile, clip, cell_rect, 6, fill);
    egui_draw_rrect_border(buf, stride, tile, clip, cell_rect, 6, 1, edge);
    egui_paint_str_in_rect(ctx, buf, stride, tile, clip, cell_rect, lbl, 12, EGUI_COLOR_WHITE,
                           TEXT_ALIGN_CENTER);
    return true;
}

static void calc_key_label(uint32_t item_idx, char *buf, uint16_t cap, void *user)
{
    (void)user;
    if (item_idx < 16u) snprintf(buf, cap, "%s", g_calc_keys[item_idx]);
}

static void on_calc_key(GuiIdx n, uint32_t item_idx, void *u)
{
    (void)n;
    (void)u;
    if (item_idx >= 16u) return;
    egui_gridview_set_selected(&g_ctx, g_calc_grid, -1);
    calc_press(g_calc_keys[item_idx]);
}

/* ------------------------------------------------------ app: contacts */
static void contact_cell(GuiIdx node, uint32_t row, uint8_t col, char *buf, uint16_t cap,
                         void *user)
{
    (void)node;
    (void)col;
    (void)user;
    if (row < 8u) snprintf(buf, cap, "%s", g_contacts[row].name);
}

static bool draw_contact_cell(const GuiCtx *ctx, GuiIdx node, uint32_t row, uint8_t col,
                              GuiColor *buf, int16_t stride, const GuiRect *tile,
                              const GuiRect *clip, GuiRect cell_rect, bool selected, void *user)
{
    (void)node;
    (void)col;
    (void)user;
    if (row >= 8u) return true;
    const ContactInfo *c = &g_contacts[row];
    GuiColor row_bg =
        selected ? EGUI_COL_RGB(0x1D, 0x35, 0x62)
                 : ((row & 1u) ? EGUI_COL_RGB(0x11, 0x1B, 0x33) : EGUI_COL_RGB(0x14, 0x20, 0x3C));
    egui_draw_rect(buf, stride, tile, clip, cell_rect, row_bg);

    int16_t cy = (int16_t)((cell_rect.y1 + cell_rect.y2) / 2);
    GuiRect av = {(int16_t)(cell_rect.x1 + 4), (int16_t)(cy - 10), (int16_t)(cell_rect.x1 + 29),
                  (int16_t)(cy + 9)};
    egui_draw_rrect(buf, stride, tile, clip, av, 8, c->avatar_bg);
    egui_paint_str_in_rect(ctx, buf, stride, tile, clip, av, c->initials, 9, EGUI_COLOR_WHITE,
                           TEXT_ALIGN_CENTER);

    int16_t mid_x = (int16_t)(cell_rect.x1 + 148);
    GuiRect nr = {(int16_t)(cell_rect.x1 + 34), cell_rect.y1, mid_x, cell_rect.y2};
    GuiColor name_fg = selected ? EGUI_COLOR_WHITE : EGUI_COL_RGB(0xDC, 0xE6, 0xF8);
    egui_paint_str_in_rect(ctx, buf, stride, tile, clip, nr, c->name, 11, name_fg, TEXT_ALIGN_LEFT);

    GuiRect pr = {(int16_t)(mid_x + 4), cell_rect.y1, (int16_t)(cell_rect.x2 - 6), cell_rect.y2};
    GuiColor phone_fg = selected ? EGUI_COL_RGB(0x93, 0xC5, 0xFD) : EGUI_COL_RGB(0x8F, 0xA8, 0xD0);
    egui_paint_str_in_rect(ctx, buf, stride, tile, clip, pr, c->phone, 10, phone_fg,
                           TEXT_ALIGN_RIGHT);
    return true;
}

static void refresh_contact_footer(void)
{
    int32_t sel = egui_list_get_selected(&g_ctx, g_list_contacts);
    if (sel < 0 || sel >= 8) sel = 0;
    char buf[44];
    snprintf(buf, sizeof(buf), "%s", g_contacts[sel].name);
    set_slot_text(g_contact_sel_lbl, &g_ts_contact_sel, buf);
}

static void on_contact_select(GuiIdx n, uint32_t row, void *u)
{
    (void)u;
    egui_list_set_selected(&g_ctx, n, (int32_t)row);
    refresh_contact_footer();
}

static void on_contact_call(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    int32_t sel = egui_list_get_selected(&g_ctx, g_list_contacts);
    if (sel < 0 || sel >= 8) sel = 0;
    char body[96];
    snprintf(body, sizeof(body), "Dial %s\n%s?", g_contacts[sel].name, g_contacts[sel].phone);
    open_msgbox_fmt("Calling", body);
}

static void on_contact_msg(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    int32_t sel = egui_list_get_selected(&g_ctx, g_list_contacts);
    if (sel < 0 || sel >= 8) sel = 0;
    char msg[48];
    snprintf(msg, sizeof(msg), "SMS to %s", g_contacts[sel].name);
    egui_toast_show(&g_ctx, msg, EGUI_TOAST_INFO, 1100);
}

/* ------------------------------------------------------ app: clock */
static void draw_analog_clock(const GuiCtx *ctx, GuiIdx node, GuiColor *buf, int16_t stride,
                              const GuiRect *tile, const GuiRect *clip, GuiRect bounds, void *user)
{
    (void)ctx;
    (void)node;
    (void)user;
    int16_t cx = (int16_t)((bounds.x1 + bounds.x2) / 2);
    int16_t cy = (int16_t)((bounds.y1 + bounds.y2) / 2);
    int16_t w = (int16_t)(bounds.x2 - bounds.x1 + 1);
    int16_t h = (int16_t)(bounds.y2 - bounds.y1 + 1);
    int16_t r = (int16_t)(((w < h ? w : h) / 2) - 4);
    if (r < 20) return;

    egui_draw_circle(buf, stride, tile, clip, cx, cy, r, EGUI_COL_RGB(0x14, 0x20, 0x3C), true);
    egui_draw_circle(buf, stride, tile, clip, cx, cy, r, EGUI_COL_RGB(0x3B, 0x82, 0xF6), false);
    egui_draw_circle(buf, stride, tile, clip, cx, cy, (int16_t)(r - 1),
                     EGUI_COL_RGB(0x2E, 0x40, 0x66), false);

    /* 12 hour markers */
    for (int h_idx = 0; h_idx < 12; h_idx++) {
        int ti = h_idx * 5;
        int16_t r_out = (int16_t)(r - 4);
        int16_t r_in = (int16_t)(r - ((h_idx % 3 == 0) ? 10 : 7));
        int16_t x0 = (int16_t)(cx + (r_in * (int16_t)g_clock_dx[ti]) / 127);
        int16_t y0 = (int16_t)(cy + (r_in * (int16_t)g_clock_dy[ti]) / 127);
        int16_t x1 = (int16_t)(cx + (r_out * (int16_t)g_clock_dx[ti]) / 127);
        int16_t y1 = (int16_t)(cy + (r_out * (int16_t)g_clock_dy[ti]) / 127);
        egui_draw_line(buf, stride, tile, clip, x0, y0, x1, y1, (h_idx % 3 == 0) ? 2 : 1,
                       EGUI_COL_RGB(0x8F, 0xA8, 0xD0));
    }

    uint32_t sec = g_clock_sec % 60u;
    uint32_t min = (g_clock_sec / 60u) % 60u;
    uint32_t hr = ((g_clock_sec / 3600u) % 12u) * 5u + (min / 12u);
    hr %= 60u;

    int16_t hr_r = (int16_t)((r * 52) / 100);
    int16_t mn_r = (int16_t)((r * 74) / 100);
    int16_t sc_r = (int16_t)((r * 82) / 100);

    egui_draw_line(buf, stride, tile, clip, cx, cy,
                   (int16_t)(cx + (hr_r * (int16_t)g_clock_dx[hr]) / 127),
                   (int16_t)(cy + (hr_r * (int16_t)g_clock_dy[hr]) / 127), 3, EGUI_COLOR_WHITE);
    egui_draw_line(
        buf, stride, tile, clip, cx, cy, (int16_t)(cx + (mn_r * (int16_t)g_clock_dx[min]) / 127),
        (int16_t)(cy + (mn_r * (int16_t)g_clock_dy[min]) / 127), 2, EGUI_COL_RGB(0x93, 0xC5, 0xFD));
    egui_draw_line(
        buf, stride, tile, clip, cx, cy, (int16_t)(cx + (sc_r * (int16_t)g_clock_dx[sec]) / 127),
        (int16_t)(cy + (sc_r * (int16_t)g_clock_dy[sec]) / 127), 1, EGUI_COL_RGB(0xEF, 0x44, 0x44));
    egui_draw_circle(buf, stride, tile, clip, cx, cy, 3, EGUI_COL_RGB(0xEF, 0x44, 0x44), true);
}

static void refresh_clock_ui(void)
{
    char buf[24];
    snprintf(buf, sizeof(buf), "%02u:%02u:%02u", (unsigned)((g_clock_sec / 3600u) % 24u),
             (unsigned)((g_clock_sec % 3600u) / 60u), (unsigned)(g_clock_sec % 60u));
    set_slot_text(g_clk_digital, &g_ts_clk_dig, buf);
    set_slot_text(g_w_clk_val, &g_ts_w_clk, buf);

    uint32_t tenths = (g_sw_ms / 100u) % 10u;
    uint32_t sw_s = g_sw_ms / 1000u;
    snprintf(buf, sizeof(buf), "%02u:%02u.%u", (unsigned)((sw_s / 60u) % 100u),
             (unsigned)(sw_s % 60u), (unsigned)tenths);
    set_slot_text(g_sw_lbl, &g_ts_sw, buf);
    egui_set_text(&g_ctx, g_sw_start_btn, g_sw_running ? "Stop" : "Start");
    if (g_active_app == APP_CLOCK) egui_invalidate_node(&g_ctx, g_clk_canvas);
}

static void on_sw_toggle(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    g_sw_running = !g_sw_running;
    refresh_clock_ui();
}

static void on_sw_reset(GuiIdx n, void *u)
{
    (void)n;
    (void)u;
    g_sw_running = 0;
    g_sw_ms = 0;
    refresh_clock_ui();
}

/* ------------------------------------------------------ unified tick */
static void app_tick(uint32_t dt_ms)
{
    egui_tick(&g_ctx, dt_ms);

    g_clock_ms_accum += dt_ms;
    bool sec_ticked = false;
    while (g_clock_ms_accum >= 1000u) {
        g_clock_ms_accum -= 1000u;
        g_clock_sec = (g_clock_sec + 1u) % 86400u;
        sec_ticked = true;
    }
    if (sec_ticked) {
        update_status_bar();
        refresh_clock_ui();
    }

    if (g_sw_running) {
        uint32_t prev_tenth = g_sw_ms / 100u;
        g_sw_ms += dt_ms;
        if ((g_sw_ms / 100u) != prev_tenth && g_active_app == APP_CLOCK) {
            refresh_clock_ui();
        }
    }

    if (g_playing) {
        uint32_t prev_sec = g_track_pos_ms / 1000u;
        g_track_pos_ms += dt_ms;
        uint32_t dur_ms = (uint32_t)g_tracks[g_track_idx].dur_sec * 1000u;
        if (g_track_pos_ms >= dur_ms) {
            g_track_idx = (g_track_idx + 1) % 3;
            g_track_pos_ms = 0;
        }
        if (g_active_app == APP_MUSIC) {
            uint16_t prev_phase = g_music_phase;
            g_music_phase = (uint16_t)(g_track_pos_ms / 120u);
            if ((g_track_pos_ms / 1000u) != prev_sec || g_track_pos_ms == 0u) {
                refresh_music_ui();
            } else if (g_music_phase != prev_phase) {
                egui_invalidate_node(&g_ctx, g_music_art);
            }
        }
    }
}

/* ================================================================ build */
static void build_ui(void)
{
    egui_init(&g_ctx, sim_hal(), &g_phone_sheet);
    egui_set_font(&g_ctx, &g_font_ui);
    egui_set_on_shortcut(&g_ctx, on_shortcut);

    /* ---- root screen ---------------------------------------------------- */
    GuiIdx root = safe_add_node(EGUI_NULL_IDX, TAG_BOX, CLS_SCREEN);

    /* ---- status bar (20px, tap to pull down Control Center) ------------- */
    GuiIdx sb = safe_add_node(root, TAG_BOX, CLS_STATUSBAR);
    egui_set_on_click(&g_ctx, sb, on_statusbar_click);
    g_lbl_clock = add_label(sb, CLS_DIMTXT, "12:34");
    g_lbl_flags = add_label(sb, CLS_DIMTXT, "WiFi BT");
    g_lbl_battery = add_label(sb, CLS_DIMTXT, "86%");

    /* ---- outer navigation carousel (Home <-> Active App) ---------------- */
    g_nav_pv = safe_add_node(root, TAG_PAGEVIEW, 0);
    egui_pageview_configure(&g_ctx, g_nav_pv, EGUI_PAGEVIEW_NO_SWIPE);
    egui_pageview_set_on_change(&g_ctx, g_nav_pv, on_nav_page_change);

    /* ---- Page 0: Home screen (2-page swipeable carousel + dock) --------- */
    g_home = safe_add_node(g_nav_pv, TAG_BOX, CLS_PAGE);

    g_home_pv = safe_add_node(g_home, TAG_PAGEVIEW, 0);
    egui_pageview_configure(&g_ctx, g_home_pv, EGUI_PAGEVIEW_INDICATORS);

    /* Home Page 0: 4x2 app icon grid */
    g_grid = safe_add_node(g_home_pv, TAG_GRIDVIEW, 0);
    egui_gridview_set_model(&g_ctx, g_grid, 8, icon_label);
    egui_gridview_set_cell_size(&g_ctx, g_grid, 70, 74, 6);
    egui_gridview_set_cols(&g_ctx, g_grid, 4);
    egui_gridview_set_draw_cell(&g_ctx, g_grid, draw_app_icon);
    egui_gridview_set_on_select(&g_ctx, g_grid, on_icon_launch);
    egui_gridview_set_on_activate(&g_ctx, g_grid, on_icon_launch);

    /* Home Page 1: Interactive Widgets dashboard */
    {
        GuiIdx wp = safe_add_node(g_home_pv, TAG_BOX, CLS_APPBODY);

        GuiIdx trow = safe_add_node(wp, TAG_BOX, CLS_ROW);
        egui_set_size(&g_ctx, trow, 308, 74);

        GuiIdx wcard = safe_add_node(trow, TAG_BOX, CLS_CARD);
        egui_set_size(&g_ctx, wcard, 151, 74);
        egui_set_on_click(&g_ctx, wcard, on_widget_weather_click);
        g_w_wx_city = add_label(wcard, CLS_DIMTXT, "Shanghai");
        g_w_wx_val = add_label(wcard, 0, "24 C  Sunny");

        GuiIdx ccard = safe_add_node(trow, TAG_BOX, CLS_CARD);
        egui_set_size(&g_ctx, ccard, 151, 74);
        egui_set_on_click(&g_ctx, ccard, on_widget_clock_click);
        add_label(ccard, CLS_DIMTXT, "Clock");
        g_w_clk_val = add_label(ccard, 0, "12:34:56");

        GuiIdx mcard = safe_add_node(wp, TAG_BOX, CLS_CARD | CLS_ROW);
        egui_set_size(&g_ctx, mcard, 308, 74);
        GuiIdx mcol = safe_add_node(mcard, TAG_BOX, CLS_GROW);
        g_w_mus_title = add_label(mcol, 0, g_tracks[0].title);
        g_w_mus_artist = add_label(mcol, CLS_DIMTXT, g_tracks[0].artist);

        g_w_mus_play = safe_add_node(mcard, TAG_BTN, CLS_ACCENTBTN);
        egui_set_size(&g_ctx, g_w_mus_play, 58, 28);
        egui_set_text(&g_ctx, g_w_mus_play, "Play");
        egui_set_on_click(&g_ctx, g_w_mus_play, on_music_play);

        GuiIdx mnext = safe_add_node(mcard, TAG_BTN, 0);
        egui_set_size(&g_ctx, mnext, 36, 28);
        egui_set_text(&g_ctx, mnext, ">|");
        egui_set_on_click(&g_ctx, mnext, on_music_next);
    }

    g_dock = safe_add_node(g_home, TAG_BOX, CLS_DOCK);
    GuiIdx d_phone = safe_add_node(g_dock, TAG_BTN, CLS_DOCKBTN);
    egui_set_text(&g_ctx, d_phone, "Phone");
    egui_set_on_click(&g_ctx, d_phone, on_dock_phone);
    GuiIdx d_calc = safe_add_node(g_dock, TAG_BTN, CLS_DOCKBTN);
    egui_set_text(&g_ctx, d_calc, "Calc");
    egui_set_on_click(&g_ctx, d_calc, on_dock_calc);
    GuiIdx d_msg = safe_add_node(g_dock, TAG_BTN, CLS_DOCKBTN);
    egui_set_text(&g_ctx, d_msg, "Msg");
    egui_set_on_click(&g_ctx, d_msg, on_dock_messages);

    /* ---- Page 1: Shared App Host (navbar + active app body) ------------ */
    g_app_host = safe_add_node(g_nav_pv, TAG_BOX, CLS_PAGE);
    {
        GuiIdx nav = safe_add_node(g_app_host, TAG_BOX, CLS_NAVBAR);
        GuiIdx back = safe_add_node(nav, TAG_BTN, CLS_NAVBACK);
        egui_set_text(&g_ctx, back, "< Home");
        egui_set_on_click(&g_ctx, back, on_back_home);
        g_nav_title = add_label(nav, CLS_NAVTITLE, "App");
        GuiIdx sp = safe_add_node(nav, TAG_BOX, 0);
        egui_set_size(&g_ctx, sp, 58, 1);
    }

    /* --- 1. Weather ------------------------------------------------------ */
    {
        GuiIdx body = safe_add_node(g_app_host, TAG_BOX, CLS_APPBODY);
        g_app_panel[APP_WEATHER] = body;

        g_wx_seg = safe_add_node(body, TAG_SEGMENTED, 0);
        egui_segmented_set_options(&g_ctx, g_wx_seg, g_city_names, 3, 0);
        egui_segmented_set_on_change(&g_ctx, g_wx_seg, on_city_change);

        GuiIdx hero = safe_add_node(body, TAG_BOX, CLS_ROW);
        egui_set_size(&g_ctx, hero, 308, 68);

        GuiIdx card = safe_add_node(hero, TAG_BOX, CLS_CARD | CLS_GROW);
        egui_set_size(&g_ctx, card, 232, 68);
        g_wx_temp = add_label(card, 0, "24 C  Sunny");
        g_wx_feels = add_label(card, CLS_DIMTXT, "Feels 26C  E 2");
        g_wx_hilo = add_label(card, CLS_DIMTXT, "H:27C  L:18C");

        g_wx_gauge = safe_add_node(hero, TAG_GAUGE, 0);
        egui_set_size(&g_ctx, g_wx_gauge, 68, 68);
        egui_gauge_configure(&g_ctx, g_wx_gauge, 0, 100, 48);
        egui_gauge_set_unit(&g_ctx, g_wx_gauge, "%");
        egui_gauge_set_zone(&g_ctx, g_wx_gauge, 0, 0, 40, EGUI_COL_RGB(0xF5, 0x9E, 0x0B));
        egui_gauge_set_zone(&g_ctx, g_wx_gauge, 1, 40, 75, EGUI_COL_RGB(0x3B, 0x82, 0xF6));
        egui_gauge_set_zone(&g_ctx, g_wx_gauge, 2, 75, 100, EGUI_COL_RGB(0x10, 0xB9, 0x81));

        g_wx_chart = safe_add_node(body, TAG_CHART, 0);
        egui_set_size(&g_ctx, g_wx_chart, 308, 78);
        egui_chart_configure(&g_ctx, g_wx_chart, EGUI_CHART_LINE, 10, 35,
                             EGUI_CHART_SHOW_GRID | EGUI_CHART_SHOW_AXES | EGUI_CHART_SHOW_POINTS);
        egui_chart_set_x_labels(&g_ctx, g_wx_chart, g_wx_days, 7);
        apply_weather_city(0, false);
    }

    /* --- 2. Music -------------------------------------------------------- */
    {
        GuiIdx body = safe_add_node(g_app_host, TAG_BOX, CLS_APPBODY);
        g_app_panel[APP_MUSIC] = body;

        GuiIdx card = safe_add_node(body, TAG_BOX, CLS_CARD | CLS_ROW);
        egui_set_size(&g_ctx, card, 308, 66);
        g_music_art = safe_add_node(card, TAG_CANVAS, 0);
        egui_set_size(&g_ctx, g_music_art, 54, 54);
        egui_canvas_set_draw(&g_ctx, g_music_art, draw_music_art);

        GuiIdx meta = safe_add_node(card, TAG_BOX, CLS_GROW);
        g_music_title = add_label(meta, 0, g_tracks[0].title);
        g_music_artist = add_label(meta, CLS_DIMTXT, g_tracks[0].artist);

        g_music_prog = safe_add_node(body, TAG_PROGRESS, 0);
        egui_set_size(&g_ctx, g_music_prog, 308, 8);
        egui_set_range(&g_ctx, g_music_prog, 0, 100, 28, 1);

        GuiIdx trow = safe_add_node(body, TAG_BOX, CLS_ROW);
        egui_set_size(&g_ctx, trow, 308, 18);
        g_music_elapsed = add_label(trow, CLS_DIMTXT | CLS_GROW, "00:52");
        g_music_dur = add_label(trow, CLS_DIMTXT | CLS_RIGHT, "03:05");

        GuiIdx crow = safe_add_node(body, TAG_BOX, CLS_ROW);
        egui_set_size(&g_ctx, crow, 308, 28);
        safe_add_node(crow, TAG_BOX, CLS_GROW);
        GuiIdx prev_b = safe_add_node(crow, TAG_BTN, 0);
        egui_set_size(&g_ctx, prev_b, 48, 26);
        egui_set_text(&g_ctx, prev_b, "|<");
        egui_set_on_click(&g_ctx, prev_b, on_music_prev);

        g_music_play_btn = safe_add_node(crow, TAG_BTN, CLS_ACCENTBTN);
        egui_set_size(&g_ctx, g_music_play_btn, 76, 26);
        egui_set_text(&g_ctx, g_music_play_btn, "Play");
        egui_set_on_click(&g_ctx, g_music_play_btn, on_music_play);

        GuiIdx next_b = safe_add_node(crow, TAG_BTN, 0);
        egui_set_size(&g_ctx, next_b, 48, 26);
        egui_set_text(&g_ctx, next_b, ">|");
        egui_set_on_click(&g_ctx, next_b, on_music_next);
        safe_add_node(crow, TAG_BOX, CLS_GROW);

        GuiIdx vrow = safe_add_node(body, TAG_BOX, CLS_ROW);
        egui_set_size(&g_ctx, vrow, 308, 26);
        add_label(vrow, CLS_DIMTXT, "Vol");
        g_music_vol = safe_add_node(vrow, TAG_SLIDER, CLS_GROW);
        egui_set_size(&g_ctx, g_music_vol, 210, 22);
        egui_set_range(&g_ctx, g_music_vol, 0, 100, g_volume, 5);
        egui_set_on_value_change(&g_ctx, g_music_vol, on_volume_change);
        g_music_vol_lbl = add_label(vrow, CLS_DIMTXT | CLS_RIGHT, "65%");
        refresh_music_ui();
    }

    /* --- 3. Settings ----------------------------------------------------- */
    {
        GuiIdx body = safe_add_node(g_app_host, TAG_BOX, CLS_APPBODY);
        g_app_panel[APP_SETTINGS] = body;

        struct {
            const char *label;
            void (*cb)(GuiIdx, void *);
            GuiIdx *slot;
        } rows[3] = {
            {"Wi-Fi", on_switch_wifi, &g_sw_wifi},
            {"Bluetooth", on_switch_blu, &g_sw_blu},
            {"Do Not Disturb", on_switch_dnd, &g_sw_dnd},
        };
        for (int r = 0; r < 3; r++) {
            GuiIdx row = safe_add_node(body, TAG_BOX, CLS_SETROW);
            add_label(row, 0, rows[r].label);
            GuiIdx sw = safe_add_node(row, TAG_SWITCH, 0);
            *rows[r].slot = sw;
            egui_set_on_click(&g_ctx, sw, rows[r].cb);
        }

        GuiIdx bcard = safe_add_node(body, TAG_BOX, CLS_CARD);
        egui_set_size(&g_ctx, bcard, 308, 50);
        GuiIdx bhdr = safe_add_node(bcard, TAG_BOX, CLS_ROW);
        add_label(bhdr, CLS_GROW, "Brightness");
        g_set_bright_lbl = add_label(bhdr, CLS_DIMTXT | CLS_RIGHT, "80%");

        g_set_bright = safe_add_node(bcard, TAG_SLIDER, 0);
        egui_set_size(&g_ctx, g_set_bright, 296, 22);
        egui_set_range(&g_ctx, g_set_bright, 0, 100, g_brightness, 5);
        egui_set_on_value_change(&g_ctx, g_set_bright, on_bright_change);

        GuiIdx frow = safe_add_node(body, TAG_BOX, CLS_ROW);
        egui_set_size(&g_ctx, frow, 308, 24);
        add_label(frow, CLS_DIMTXT | CLS_GROW, "320x240  0 malloc");
        GuiIdx about_b = safe_add_node(frow, TAG_BTN, 0);
        egui_set_size(&g_ctx, about_b, 64, 22);
        egui_set_text(&g_ctx, about_b, "About");
        egui_set_on_click(&g_ctx, about_b, on_about_click);
    }

    /* --- 4. Calculator --------------------------------------------------- */
    {
        GuiIdx body = safe_add_node(g_app_host, TAG_BOX, CLS_APPBODY);
        g_app_panel[APP_CALC] = body;

        GuiIdx dcard = safe_add_node(body, TAG_BOX, CLS_CARD | CLS_RIGHT);
        egui_set_size(&g_ctx, dcard, 308, 44);
        g_calc_expr = add_label(dcard, CLS_DIMTXT | CLS_RIGHT, " ");
        g_calc_disp = add_label(dcard, CLS_RIGHT, "0");

        g_calc_grid = safe_add_node(body, TAG_GRIDVIEW, 0);
        egui_gridview_set_model(&g_ctx, g_calc_grid, 16, calc_key_label);
        egui_gridview_set_cell_size(&g_ctx, g_calc_grid, 71, 26, 4);
        egui_gridview_set_cols(&g_ctx, g_calc_grid, 4);
        egui_gridview_set_draw_cell(&g_ctx, g_calc_grid, draw_calc_key);
        egui_gridview_set_on_select(&g_ctx, g_calc_grid, on_calc_key);
        egui_gridview_set_on_activate(&g_ctx, g_calc_grid, on_calc_key);
        update_calc_display();
    }

    /* --- 5. Contacts ----------------------------------------------------- */
    {
        GuiIdx body = safe_add_node(g_app_host, TAG_BOX, CLS_APPBODY);
        g_app_panel[APP_CONTACTS] = body;

        g_list_contacts = safe_add_node(body, TAG_LIST, 0);
        egui_list_configure(&g_ctx, g_list_contacts, 8, 28, contact_cell);
        egui_list_set_draw_cell(&g_ctx, g_list_contacts, draw_contact_cell);
        egui_list_set_callbacks(&g_ctx, g_list_contacts, on_contact_select, NULL);
        egui_list_set_selected(&g_ctx, g_list_contacts, 0);

        GuiIdx arow = safe_add_node(body, TAG_BOX, CLS_ROW);
        egui_set_size(&g_ctx, arow, 308, 28);
        g_contact_sel_lbl = add_label(arow, CLS_DIMTXT | CLS_GROW, "Alice Chen");
        GuiIdx call_b = safe_add_node(arow, TAG_BTN, CLS_ACCENTBTN);
        egui_set_size(&g_ctx, call_b, 56, 26);
        egui_set_text(&g_ctx, call_b, "Call");
        egui_set_on_click(&g_ctx, call_b, on_contact_call);
        GuiIdx msg_b = safe_add_node(arow, TAG_BTN, 0);
        egui_set_size(&g_ctx, msg_b, 56, 26);
        egui_set_text(&g_ctx, msg_b, "Msg");
        egui_set_on_click(&g_ctx, msg_b, on_contact_msg);
        refresh_contact_footer();
    }

    /* --- 6. Clock & Stopwatch -------------------------------------------- */
    {
        GuiIdx body = safe_add_node(g_app_host, TAG_BOX, CLS_APPBODY);
        g_app_panel[APP_CLOCK] = body;

        GuiIdx mrow = safe_add_node(body, TAG_BOX, CLS_ROW | CLS_GROW);
        g_clk_canvas = safe_add_node(mrow, TAG_CANVAS, 0);
        egui_set_size(&g_ctx, g_clk_canvas, 126, 170);
        egui_canvas_set_draw(&g_ctx, g_clk_canvas, draw_analog_clock);

        GuiIdx rcol = safe_add_node(mrow, TAG_BOX, CLS_PAGE);
        GuiIdx dcard = safe_add_node(rcol, TAG_BOX, CLS_CARD);
        egui_set_size(&g_ctx, dcard, 176, 66);
        g_clk_digital = add_label(dcard, 0, "12:34:56");
        add_label(dcard, CLS_DIMTXT, "Wed  Dec 16");

        GuiIdx clk_sp = safe_add_node(rcol, TAG_BOX, 0);
        egui_set_size(&g_ctx, clk_sp, 1, 4);

        GuiIdx scard = safe_add_node(rcol, TAG_BOX, CLS_CARD);
        egui_set_size(&g_ctx, scard, 176, 100);
        add_label(scard, CLS_DIMTXT, "Stopwatch");
        g_sw_lbl = add_label(scard, 0, "00:00.0");

        GuiIdx brow = safe_add_node(scard, TAG_BOX, CLS_ROW);
        egui_set_size(&g_ctx, brow, 162, 26);
        g_sw_start_btn = safe_add_node(brow, TAG_BTN, CLS_ACCENTBTN);
        egui_set_size(&g_ctx, g_sw_start_btn, 74, 24);
        egui_set_text(&g_ctx, g_sw_start_btn, "Start");
        egui_set_on_click(&g_ctx, g_sw_start_btn, on_sw_toggle);
        GuiIdx rst_b = safe_add_node(brow, TAG_BTN, 0);
        egui_set_size(&g_ctx, rst_b, 74, 24);
        egui_set_text(&g_ctx, rst_b, "Reset");
        egui_set_on_click(&g_ctx, rst_b, on_sw_reset);
        refresh_clock_ui();
    }

    /* ---- Top Slide-Down Control Center Drawer --------------------------- */
    {
        g_drawer = safe_add_node(root, TAG_DRAWER, 0);

        GuiIdx hrow = safe_add_node(g_drawer, TAG_BOX, CLS_ROW);
        egui_set_size(&g_ctx, hrow, 306, 24);
        add_label(hrow, CLS_GROW, "Control Center");
        GuiIdx close_b = safe_add_node(hrow, TAG_BTN, 0);
        egui_set_size(&g_ctx, close_b, 54, 22);
        egui_set_text(&g_ctx, close_b, "Close");
        egui_set_on_click(&g_ctx, close_b, on_drawer_close);

        GuiIdx trow = safe_add_node(g_drawer, TAG_BOX, CLS_ROW);
        egui_set_size(&g_ctx, trow, 306, 28);
        g_cc_wifi = safe_add_node(trow, TAG_BTN, 0);
        egui_set_size(&g_ctx, g_cc_wifi, 98, 26);
        egui_set_text(&g_ctx, g_cc_wifi, "Wi-Fi");
        egui_set_on_click(&g_ctx, g_cc_wifi, on_cc_wifi);

        g_cc_blu = safe_add_node(trow, TAG_BTN, 0);
        egui_set_size(&g_ctx, g_cc_blu, 98, 26);
        egui_set_text(&g_ctx, g_cc_blu, "Bluetooth");
        egui_set_on_click(&g_ctx, g_cc_blu, on_cc_blu);

        g_cc_dnd = safe_add_node(trow, TAG_BTN, 0);
        egui_set_size(&g_ctx, g_cc_dnd, 98, 26);
        egui_set_text(&g_ctx, g_cc_dnd, "DND");
        egui_set_on_click(&g_ctx, g_cc_dnd, on_cc_dnd);

        GuiIdx brow = safe_add_node(g_drawer, TAG_BOX, CLS_ROW);
        egui_set_size(&g_ctx, brow, 306, 26);
        add_label(brow, CLS_DIMTXT, "Brt");
        g_cc_bright = safe_add_node(brow, TAG_SLIDER, CLS_GROW);
        egui_set_size(&g_ctx, g_cc_bright, 224, 22);
        egui_set_range(&g_ctx, g_cc_bright, 0, 100, g_brightness, 5);
        egui_set_on_value_change(&g_ctx, g_cc_bright, on_bright_change);
        g_cc_bright_lbl = add_label(brow, CLS_DIMTXT | CLS_RIGHT, "80%");
    }

    /* Hide all app panels except index 0 (revealed by show_app). */
    for (int i = 0; i < APP_COUNT; i++)
        egui_set_visible(&g_ctx, g_app_panel[i], i == 0);

    sync_toggles_ui();
    apply_brightness(g_brightness);

    g_tile_bufs[0] = g_tiles[0];
    g_tile_bufs[1] = g_tiles[1];

    egui_layout(&g_ctx);
    update_status_bar();
    egui_invalidate(&g_ctx, (GuiRect){0, 0, PHONE_W - 1, PHONE_H - 1});
}

/* ============================================================= main */
static void egui_demo_toggle_theme(void)
{
    int next = (g_active_app == APP_NONE) ? 0 : (g_active_app + 1);
    if (next >= APP_COUNT)
        go_home(false);
    else
        show_app(next, false);
}

static void demo_toggle_theme_cb(void *user)
{
    (void)user;
    egui_demo_toggle_theme();
}

static int parse_app_name(const char *s)
{
    if (!strcmp(s, "home")) return APP_NONE;
    if (!strcmp(s, "weather")) return APP_WEATHER;
    if (!strcmp(s, "music")) return APP_MUSIC;
    if (!strcmp(s, "settings")) return APP_SETTINGS;
    if (!strcmp(s, "calc")) return APP_CALC;
    if (!strcmp(s, "contacts") || !strcmp(s, "people")) return APP_CONTACTS;
    if (!strcmp(s, "clock")) return APP_CLOCK;
    return -2;
}

static void run_headless_swipe(int x1, int y1, int x2, int y2)
{
    egui_input_touch(&g_ctx, (int16_t)x1, (int16_t)y1, true);
    egui_render_frame(&g_ctx, g_tile_bufs);
    const int steps = 8;
    for (int s = 1; s <= steps; s++) {
        int x = x1 + ((x2 - x1) * s) / steps;
        int y = y1 + ((y2 - y1) * s) / steps;
        egui_input_touch(&g_ctx, (int16_t)x, (int16_t)y, true);
        egui_render_frame(&g_ctx, g_tile_bufs);
    }
    egui_input_touch(&g_ctx, (int16_t)x2, (int16_t)y2, false);
}

static void run_headless_script(int argc, char **argv, int frames)
{
    egui_render_frame(&g_ctx, g_tile_bufs);
    for (int i = 0; i < frames; i++) {
        int redraw = 0;
        if (!sim_poll(&g_ctx, &redraw)) break;
        app_tick(16);
        if (redraw || g_ctx.has_dirty) egui_render_frame(&g_ctx, g_tile_bufs);
    }

    for (int i = 1; i < argc; i++) {
        int x, y, x2, y2, ms;
        if (!strcmp(argv[i], "--app") && i + 1 < argc) {
            int app = parse_app_name(argv[++i]);
            if (app == APP_NONE)
                go_home(false);
            else if (app >= 0)
                show_app(app, false);
        } else if (!strcmp(argv[i], "--drawer")) {
            egui_drawer_open_animated(&g_ctx, g_drawer, EGUI_DRAWER_TOP, 108, true, 180u, NULL);
        } else if (!strcmp(argv[i], "--swipe") && i + 1 < argc &&
                   sscanf(argv[++i], "%d,%d,%d,%d", &x, &y, &x2, &y2) == 4) {
            run_headless_swipe(x, y, x2, y2);
        } else if (!strcmp(argv[i], "--click") && i + 1 < argc &&
                   sscanf(argv[++i], "%d,%d", &x, &y) == 2) {
            egui_input_touch(&g_ctx, (int16_t)x, (int16_t)y, true);
            egui_render_frame(&g_ctx, g_tile_bufs);
            egui_input_touch(&g_ctx, (int16_t)x, (int16_t)y, false);
        } else if (!strcmp(argv[i], "--tick") && i + 1 < argc) {
            ms = atoi(argv[++i]);
            while (ms > 0) {
                uint32_t step = (ms > 16) ? 16u : (uint32_t)ms;
                app_tick(step);
                if (g_ctx.has_dirty) egui_render_frame(&g_ctx, g_tile_bufs);
                ms -= (int)step;
            }
        } else if (!strcmp(argv[i], "--key") && i + 1 < argc) {
            const char *k = argv[++i];
            if (!strcmp(k, "tab"))
                egui_input_focus_next(&g_ctx);
            else if (!strcmp(k, "shift-tab"))
                egui_input_focus_prev(&g_ctx);
            else if (!strcmp(k, "d"))
                egui_demo_toggle_theme();
            else if (!strcmp(k, "backspace")) {
                egui_input_key(&g_ctx, EGUI_KEY_BACKSPACE, true);
                egui_input_key(&g_ctx, EGUI_KEY_BACKSPACE, false);
            } else if (!strcmp(k, "enter")) {
                egui_input_key(&g_ctx, EGUI_KEY_ENTER, true);
                egui_render_frame(&g_ctx, g_tile_bufs);
                egui_input_key(&g_ctx, EGUI_KEY_ENTER, false);
            } else if (!strcmp(k, "space")) {
                egui_input_key(&g_ctx, EGUI_KEY_SPACE, true);
                egui_render_frame(&g_ctx, g_tile_bufs);
                egui_input_key(&g_ctx, EGUI_KEY_SPACE, false);
            } else if (!strcmp(k, "left"))
                egui_input_key(&g_ctx, EGUI_KEY_LEFT, true);
            else if (!strcmp(k, "right"))
                egui_input_key(&g_ctx, EGUI_KEY_RIGHT, true);
            else if (!strcmp(k, "up"))
                egui_input_key(&g_ctx, EGUI_KEY_UP, true);
            else if (!strcmp(k, "down"))
                egui_input_key(&g_ctx, EGUI_KEY_DOWN, true);
        }
        egui_render_frame(&g_ctx, g_tile_bufs);
    }
}

int main(int argc, char **argv)
{
    int headless = 0, frames = 0;
    const char *dump = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--headless"))
            headless = 1;
        else if (!strcmp(argv[i], "--frames") && i + 1 < argc)
            frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--dump") && i + 1 < argc)
            dump = argv[++i];
    }
    if (headless && !dump) dump = "phone_frame.ppm";

    if (sim_init(headless, frames) != 0) return 1;
    sim_set_theme_toggle_cb(demo_toggle_theme_cb, NULL);
    build_ui();

    if (headless) {
        run_headless_script(argc, argv, frames);
        sim_dump(dump);
        sim_shutdown();
        return g_node_overflow ? 1 : 0;
    }

    int redraw = 1;
    while (sim_poll(&g_ctx, &redraw)) {
        app_tick(16);
        if (redraw || g_ctx.has_dirty) {
            egui_render_frame(&g_ctx, g_tile_bufs);
            sim_present();
        }
        redraw = 0;
        sim_delay(16);
    }
    sim_shutdown();
    return 0;
}

/*
 * test_egui_cpp.cpp - Zero-malloc, -fno-exceptions -fno-rtti C++20 RAII tests.
 * Compiled twice: once for EGUI_DESKTOP=0 (egui_core) and once for EGUI_DESKTOP=1 (egui_desktop).
 */
#include "egui/egui.hpp"

#include <cstdio>
#include <cstring>

namespace {

int g_fail = 0;
int g_checks = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        g_checks++;                                                          \
        if (!(cond)) {                                                       \
            g_fail++;                                                        \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__,     \
                         #cond);                                             \
        }                                                                    \
    } while (0)

#if EGUI_DESKTOP
constexpr int16_t kW = 640;
constexpr int16_t kH = 480;
#else
constexpr int16_t kW = 320;
constexpr int16_t kH = 240;
#endif

GuiColor g_tile0[kW * EGUI_TILE_H];
GuiColor g_tile1[kW * EGUI_TILE_H];
GuiColor *g_tiles[2] = {g_tile0, g_tile1};

void noop_flush(const GuiRect *, const GuiColor *) noexcept {}

GuiHal make_hal() noexcept
{
    GuiHal h{};
    h.screen_w = kW;
    h.screen_h = kH;
    h.flush_cb = noop_flush;
    return h;
}

#if EGUI_USE_CUSTOM_WIDGETS
void custom_paint(const GuiCtx *, GuiIdx, GuiColor *, int16_t,
                  const GuiRect *, const GuiRect *, GuiRect,
                  const CssComputed *, void *) noexcept
{
}
#endif

} // namespace

int main()
{
    static const CssProp kProps[] = {
        {PROP_WIDTH, UNIT_PCT, {100}},
        {PROP_HEIGHT, UNIT_PCT, {100}},
    };
    static const CssRule kRules[] = {
        {0x0000u, TAG_BOX, 0u, 0u, 0u, 2u},
    };
    static const GuiStylesheet kSheet = {kRules, 1u, kProps};

    CHECK(std::strcmp(egui::kVersionStr, "1.0.0") == 0);

    egui::Context ctx(make_hal(), &kSheet);
    CHECK(ctx.abi_ok());

    GuiIdx clicked = egui::kNullIdx;
    ctx.set_user_data(&clicked);

    auto root = ctx.root(egui::Tag::Box, 0u);
    CHECK(root.valid());

    auto btn = root.btn()
                   .text("OK")
                   .size(100, 32)
                   .state(egui::State::Checked, true)
                   .on_click([](GuiIdx node, void *user) {
                       *static_cast<GuiIdx *>(user) = node;
                   });
    CHECK(btn.valid());

    auto sl = root.slider().size(160, 24).range(10, 50, 25, 5);
    CHECK(sl.get_value() == 25);

    {
        auto scoped = ctx.scoped(root.index(), egui::Tag::Label);
        CHECK(scoped.valid());
        scoped->text("Scoped").visible(true);
        egui::ScopedNode moved = static_cast<egui::ScopedNode &&>(scoped);
        CHECK(!scoped.valid() && moved.valid());
        CHECK((moved.get().raw()->reserved & EGUI_NODE_FREE) == 0u);
        GuiIdx kept_idx = moved.get().index();
        /* Self-reset must not destroy the owned node */
        moved.reset(moved.get());
        CHECK(moved.valid() && moved.get().raw() != nullptr);
        ctx.layout();
        ctx.render_frame(g_tiles);
        CHECK(!ctx.has_dirty());
        egui::Node raw_view = moved.get();
        moved.reset();
        CHECK((ctx.raw()->nodes[kept_idx].reserved & EGUI_NODE_FREE) != 0u);
        CHECK(raw_view.raw() == nullptr);
    }

    auto released = ctx.scoped(root.index(), egui::Tag::Label);
    egui::Node orphan = released.release();
    CHECK(!released.valid() && orphan.valid());
    CHECK(orphan.is_visible());

    ctx.layout();
    const GuiNode *btn_raw = btn.raw();
    int16_t bx = static_cast<int16_t>(btn_raw->x + btn_raw->w / 2);
    int16_t by = static_cast<int16_t>(btn_raw->y + btn_raw->h / 2);
    ctx.touch(bx, by, true);
    ctx.touch(bx, by, false);
    CHECK(clicked == btn.index());

#if EGUI_USE_CUSTOM_WIDGETS
    static const GuiCustomWidgetOps kOps = {
        .name = "cpp_custom",
        .default_w = 40,
        .default_h = 20,
        .interactive = false,
        .focusable = false,
        .measure = nullptr,
        .paint = custom_paint,
        .on_touch = nullptr,
        .on_hover = nullptr,
        .on_clear_hover = nullptr,
        .on_key = nullptr,
        .cursor = nullptr,
        .on_destroy = nullptr,
    };
    uint8_t tid = ctx.register_custom(&kOps);
    CHECK(tid != EGUI_CUSTOM_TYPE_INVALID);
    auto cw = ctx.add_custom(root.index(), tid, 0u, "Custom", nullptr);
    CHECK(cw.valid());
#endif

    ctx.tick(16u);
    if (g_fail) {
        std::printf("test_egui_cpp: FAILED %d/%d checks\n", g_fail, g_checks);
        return 1;
    }
    std::printf("test_egui_cpp: ALL %d CHECKS PASSED\n", g_checks);
    return 0;
}

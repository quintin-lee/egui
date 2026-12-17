/*
 * egui.hpp - Zero-malloc, header-only C++20 RAII wrapper over eGUI v1.0.0 C ABI.
 * Safe for -fno-exceptions -fno-rtti on both MCU (EGUI_DESKTOP=0) and Desktop (EGUI_DESKTOP=1).
 */
#ifndef EGUI_HPP
#define EGUI_HPP

#include "egui/egui.h"

#include <cstddef>
#include <cstdint>

namespace egui {

inline constexpr GuiIdx kNullIdx = EGUI_NULL_IDX;
inline constexpr uint32_t kVersionMajor = EGUI_VERSION_MAJOR;
inline constexpr uint32_t kVersionMinor = EGUI_VERSION_MINOR;
inline constexpr uint32_t kVersionPatch = EGUI_VERSION_PATCH;
inline constexpr uint32_t kVersionHex = EGUI_VERSION_HEX;
inline constexpr const char *kVersionStr = EGUI_VERSION_STR;

enum class Tag : uint8_t {
    Box = TAG_BOX,
    Btn = TAG_BTN,
    Label = TAG_LABEL,
    Input = TAG_INPUT,
    Checkbox = TAG_CHECKBOX,
    Switch = TAG_SWITCH,
    Radio = TAG_RADIO,
    Progress = TAG_PROGRESS,
    Slider = TAG_SLIDER,
    Select = TAG_SELECT,
    Divider = TAG_DIVIDER,
    Image = TAG_IMAGE,
    Modal = TAG_MODAL,
    Tabs = TAG_TABS,
    Spinbox = TAG_SPINBOX,
    Canvas = TAG_CANVAS,
    Spinner = TAG_SPINNER,
    List = TAG_LIST,
    Menubar = TAG_MENUBAR,
    Splitter = TAG_SPLITTER,
    Accordion = TAG_ACCORDION,
    Tree = TAG_TREE,
    Textarea = TAG_TEXTAREA,
    Keyboard = TAG_KEYBOARD,
    Roller = TAG_ROLLER,
    Pageview = TAG_PAGEVIEW,
    Arc = TAG_ARC,
    Led = TAG_LED,
    Chart = TAG_CHART,
    Gauge = TAG_GAUGE,
    Combobox = TAG_COMBOBOX,
    Datepicker = TAG_DATEPICKER,
    Colorpicker = TAG_COLORPICKER,
    Popover = TAG_POPOVER,
    Drawer = TAG_DRAWER,
    Segmented = TAG_SEGMENTED,
    Chip = TAG_CHIP,
    Breadcrumb = TAG_BREADCRUMB,
    Pagination = TAG_PAGINATION,
    Gridview = TAG_GRIDVIEW,
    Richtext = TAG_RICHTEXT,
    Docview = TAG_DOCVIEW,
    Custom = TAG_CUSTOM,
};

enum class State : uint8_t {
    Pressed = ST_PRESSED,
    Focused = ST_FOCUSED,
    Checked = ST_CHECKED,
    Disabled = ST_DISABLED,
    Hovered = ST_HOVERED,
};

class Node {
public:
    constexpr Node() noexcept = default;
    constexpr Node(GuiCtx *ctx_ptr, GuiIdx idx) noexcept : ctx_(ctx_ptr), idx_(idx) {}

    [[nodiscard]] constexpr bool valid() const noexcept
    {
        return ctx_ != nullptr && idx_ != kNullIdx;
    }

    [[nodiscard]] constexpr explicit operator bool() const noexcept { return valid(); }
    [[nodiscard]] constexpr GuiIdx index() const noexcept { return idx_; }
    [[nodiscard]] constexpr GuiCtx *ctx() const noexcept { return ctx_; }

    [[nodiscard]] const GuiNode *raw() const noexcept
    {
        if (!valid() || idx_ >= ctx_->node_count) return nullptr;
        return &ctx_->nodes[idx_];
    }

    Node &text(const char *str) noexcept
    {
        if (valid()) egui_set_text(ctx_, idx_, str);
        return *this;
    }

    Node &size(int16_t w, int16_t h) noexcept
    {
        if (valid()) egui_set_size(ctx_, idx_, w, h);
        return *this;
    }

    Node &clear_size() noexcept
    {
        if (valid()) egui_clear_size(ctx_, idx_);
        return *this;
    }

    Node &add_class(GuiClassMask cls) noexcept
    {
        if (valid()) egui_add_class(ctx_, idx_, cls);
        return *this;
    }

    Node &remove_class(GuiClassMask cls) noexcept
    {
        if (valid()) egui_remove_class(ctx_, idx_, cls);
        return *this;
    }

    Node &toggle_class(GuiClassMask cls) noexcept
    {
        if (valid()) egui_toggle_class(ctx_, idx_, cls);
        return *this;
    }

    Node &state(State st, bool on) noexcept
    {
        if (valid()) egui_set_state(ctx_, idx_, static_cast<uint8_t>(st), on);
        return *this;
    }

    Node &visible(bool vis) noexcept
    {
        if (valid()) egui_set_visible(ctx_, idx_, vis);
        return *this;
    }

    Node &range(int16_t min_v, int16_t max_v, int16_t val, int16_t step = 1) noexcept
    {
        if (valid()) (void)egui_set_range(ctx_, idx_, min_v, max_v, val, step);
        return *this;
    }

    Node &value(int16_t val) noexcept
    {
        if (valid()) egui_set_value(ctx_, idx_, val);
        return *this;
    }

    Node &tooltip(const char *str) noexcept
    {
        if (valid()) (void)egui_set_tooltip(ctx_, idx_, str);
        return *this;
    }

    Node &on_click(void (*cb)(GuiIdx node, void *user)) noexcept
    {
        if (valid()) egui_set_on_click(ctx_, idx_, cb);
        return *this;
    }

    Node &on_value_change(void (*cb)(GuiIdx node, int16_t val, void *user)) noexcept
    {
        if (valid()) egui_set_on_value_change(ctx_, idx_, cb);
        return *this;
    }

    Node &invalidate() noexcept
    {
        if (valid()) egui_invalidate_node(ctx_, idx_);
        return *this;
    }

    [[nodiscard]] bool is_visible() const noexcept
    {
        return valid() ? egui_is_visible(ctx_, idx_) : false;
    }

    [[nodiscard]] int16_t get_value() const noexcept
    {
        return valid() ? egui_get_value(ctx_, idx_) : 0;
    }

    [[nodiscard]] Node add(Tag tag, GuiClassMask cls = 0u) const noexcept
    {
        if (!valid()) return {};
        return Node(ctx_, egui_add_node(ctx_, idx_, static_cast<uint8_t>(tag), cls));
    }

    [[nodiscard]] Node box(GuiClassMask cls = 0u) const noexcept { return add(Tag::Box, cls); }
    [[nodiscard]] Node btn(GuiClassMask cls = 0u) const noexcept { return add(Tag::Btn, cls); }
    [[nodiscard]] Node label(GuiClassMask cls = 0u) const noexcept { return add(Tag::Label, cls); }
    [[nodiscard]] Node checkbox(GuiClassMask cls = 0u) const noexcept { return add(Tag::Checkbox, cls); }
    [[nodiscard]] Node slider(GuiClassMask cls = 0u) const noexcept { return add(Tag::Slider, cls); }

private:
    GuiCtx *ctx_{nullptr};
    GuiIdx idx_{kNullIdx};
};

class ScopedNode {
public:
    constexpr ScopedNode() noexcept = default;
    constexpr explicit ScopedNode(Node node) noexcept : node_(node) {}

    ScopedNode(const ScopedNode &) = delete;
    ScopedNode &operator=(const ScopedNode &) = delete;

    ScopedNode(ScopedNode &&other) noexcept : node_(other.release()) {}

    ScopedNode &operator=(ScopedNode &&other) noexcept
    {
        if (this != &other) {
            reset();
            node_ = other.release();
        }
        return *this;
    }

    ~ScopedNode() noexcept { reset(); }

    [[nodiscard]] constexpr bool valid() const noexcept { return node_.valid(); }
    [[nodiscard]] constexpr explicit operator bool() const noexcept { return valid(); }
    [[nodiscard]] constexpr Node get() const noexcept { return node_; }
    [[nodiscard]] Node *operator->() noexcept { return &node_; }
    [[nodiscard]] const Node *operator->() const noexcept { return &node_; }

    Node release() noexcept
    {
        Node tmp = node_;
        node_ = Node{};
        return tmp;
    }

    void reset(Node replacement = Node{}) noexcept
    {
        if (node_.valid()) {
            egui_remove_node(node_.ctx(), node_.index());
        }
        node_ = replacement;
    }

private:
    Node node_{};
};

class Context {
public:
    Context(GuiHal hal, const GuiStylesheet *sheet) noexcept
    {
        abi_ok_ = EGUI_INIT_CHECKED(&ctx_, hal, sheet);
    }

    Context(const Context &) = delete;
    Context &operator=(const Context &) = delete;
    Context(Context &&) = delete;
    Context &operator=(Context &&) = delete;

    ~Context() noexcept
    {
        if (abi_ok_) egui_clear(&ctx_);
    }

    [[nodiscard]] constexpr bool abi_ok() const noexcept { return abi_ok_; }
    [[nodiscard]] GuiCtx *raw() noexcept { return &ctx_; }
    [[nodiscard]] const GuiCtx *raw() const noexcept { return &ctx_; }

    void clear() noexcept { egui_clear(&ctx_); }
    void resize(int16_t w, int16_t h) noexcept { egui_resize(&ctx_, w, h); }
    void set_theme(const GuiStylesheet *sheet) noexcept { egui_set_theme(&ctx_, sheet); }
    void set_font(const GuiFont *font) noexcept { egui_set_font(&ctx_, font); }
    void set_user_data(void *user) noexcept { egui_set_user_data(&ctx_, user); }

    [[nodiscard]] Node add(GuiIdx parent, Tag tag, GuiClassMask cls = 0u) noexcept
    {
        return Node(&ctx_, egui_add_node(&ctx_, parent, static_cast<uint8_t>(tag), cls));
    }

    [[nodiscard]] Node root(Tag tag, GuiClassMask cls = 0u) noexcept
    {
        return add(kNullIdx, tag, cls);
    }

    [[nodiscard]] ScopedNode scoped(GuiIdx parent, Tag tag, GuiClassMask cls = 0u) noexcept
    {
        return ScopedNode(add(parent, tag, cls));
    }

    void remove(GuiIdx idx) noexcept { egui_remove_node(&ctx_, idx); }
    void layout() noexcept { egui_layout(&ctx_); }
    void render_frame(GuiColor *tile_bufs[2]) noexcept { egui_render_frame(&ctx_, tile_bufs); }
    bool tick(uint32_t dt_ms) noexcept { return egui_tick(&ctx_, dt_ms); }

    void touch(int16_t x, int16_t y, bool down) noexcept
    {
        egui_input_touch(&ctx_, x, y, down);
    }

    void key(GuiKey k, bool down, uint8_t mods = 0u) noexcept
    {
        egui_input_key_mod(&ctx_, k, mods, down);
    }

    [[nodiscard]] uint8_t dirty_rect_count() const noexcept
    {
        return egui_dirty_rect_count(&ctx_);
    }

    [[nodiscard]] bool has_dirty() const noexcept { return ctx_.has_dirty; }

#if EGUI_USE_CUSTOM_WIDGETS
    [[nodiscard]] uint8_t register_custom(const GuiCustomWidgetOps *ops) noexcept
    {
        return egui_custom_register(&ctx_, ops);
    }

    [[nodiscard]] Node add_custom(GuiIdx parent, uint8_t type_id, GuiClassMask cls = 0u,
                                  const char *txt = nullptr, void *widget_user = nullptr) noexcept
    {
        return Node(&ctx_, egui_add_custom_node(&ctx_, parent, type_id, cls, txt, widget_user));
    }
#endif

private:
    GuiCtx ctx_{};
    bool abi_ok_{false};
};

} // namespace egui

#endif /* EGUI_HPP */

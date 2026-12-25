/**
 * @file egui.hpp
 * @brief Zero-malloc, header-only C++20 RAII wrapper over the eGUI v1.0.0 C ABI.
 *
 * Designed for `-fno-exceptions -fno-rtti` on both MCU (`EGUI_DESKTOP=0`) and
 * Desktop (`EGUI_DESKTOP=1`) targets. Every handle stores only `(GuiCtx *, GuiIdx)`
 * and performs zero heap allocations.
 */
#ifndef EGUI_HPP
#define EGUI_HPP

#include "egui/egui.h"

#include <cstddef>
#include <cstdint>

namespace egui {

/** Sentinel node index representing "no node" / invalid parent or handle. */
inline constexpr GuiIdx kNullIdx = EGUI_NULL_IDX;
/** Major semantic version of the wrapped C ABI. */
inline constexpr uint32_t kVersionMajor = EGUI_VERSION_MAJOR;
/** Minor semantic version of the wrapped C ABI. */
inline constexpr uint32_t kVersionMinor = EGUI_VERSION_MINOR;
/** Patch semantic version of the wrapped C ABI. */
inline constexpr uint32_t kVersionPatch = EGUI_VERSION_PATCH;
/** Packed 24-bit hex version (`(major << 16) | (minor << 8) | patch`). */
inline constexpr uint32_t kVersionHex = EGUI_VERSION_HEX;
/** Null-terminated version string matching `egui_version_string()`. */
inline constexpr const char *kVersionStr = EGUI_VERSION_STR;

/** Strongly typed C++20 wrapper over C `TAG_*` widget kind identifiers. */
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

/** Strongly typed C++20 wrapper over C `ST_*` widget interactive state flags. */
enum class State : uint8_t {
    Pressed = ST_PRESSED,
    Focused = ST_FOCUSED,
    Checked = ST_CHECKED,
    Disabled = ST_DISABLED,
    Hovered = ST_HOVERED,
};

extern "C" {
/** C-linkage click/activation callback signature for `Node::on_click`. */
using ClickFn = void (*)(GuiIdx node, void *user);
/** C-linkage value-change callback signature for `Node::on_value_change`. */
using ValueChangeFn = void (*)(GuiIdx node, int16_t val, void *user);
}

/**
 * Non-owning handle to a single node in a `GuiCtx` pool.
 *
 * Copying is cheap (one pointer + `GuiIdx`) and does not destroy the underlying
 * node when dropped; use `ScopedNode` when RAII teardown is desired. Mutator
 * methods return `*this` for fluent builder-style configuration and safely
 * no-op when `!valid()`.
 */
class Node {
  public:
    /** Constructs an invalid/empty handle (`kNullIdx`). */
    constexpr Node() noexcept = default;
    /** Binds a handle to an existing pool entry `(ctx_ptr, idx)`. */
    constexpr Node(GuiCtx *ctx_ptr, GuiIdx idx) noexcept : ctx_(ctx_ptr), idx_(idx) {}

    /** Returns true if bound to a non-null context and non-null index. */
    [[nodiscard]] constexpr bool valid() const noexcept
    {
        return ctx_ != nullptr && idx_ != kNullIdx;
    }

    /** Contextual bool conversion equivalent to `valid()`. */
    [[nodiscard]] constexpr explicit operator bool() const noexcept { return valid(); }
    /** Returns the underlying pool index (or `kNullIdx`). */
    [[nodiscard]] constexpr GuiIdx index() const noexcept { return idx_; }
    /** Returns the owning `GuiCtx` pointer (may be `nullptr`). */
    [[nodiscard]] constexpr GuiCtx *ctx() const noexcept { return ctx_; }

    /** Returns read-only access to the backing `GuiNode`, or `nullptr` if out of bounds or freed.
     */
    [[nodiscard]] const GuiNode *raw() const noexcept
    {
        if (!valid() || idx_ >= ctx_->node_count) return nullptr;
        const GuiNode *n = &ctx_->nodes[idx_];
        if ((n->reserved & EGUI_NODE_FREE) != 0u) return nullptr;
        return n;
    }

    /**
     * Sets the node display text (`egui_set_text`).
     * @note Non-owning: `str` must remain alive until replaced or until the context is cleared.
     */
    Node &text(const char *str) noexcept
    {
        if (valid()) egui_set_text(ctx_, idx_, str);
        return *this;
    }

    /** Pins explicit width/height and sets `EGUI_SIZE_PINNED` (`egui_set_size`). */
    Node &size(int16_t w, int16_t h) noexcept
    {
        if (valid()) egui_set_size(ctx_, idx_, w, h);
        return *this;
    }

    /** Clears `EGUI_SIZE_PINNED` so layout re-computes dimensions from CSS. */
    Node &clear_size() noexcept
    {
        if (valid()) egui_clear_size(ctx_, idx_);
        return *this;
    }

    /** Adds CSS class bit(s) to the node mask and marks layout dirty. */
    Node &add_class(GuiClassMask cls) noexcept
    {
        if (valid()) egui_add_class(ctx_, idx_, cls);
        return *this;
    }

    /** Removes CSS class bit(s) from the node mask and marks layout dirty. */
    Node &remove_class(GuiClassMask cls) noexcept
    {
        if (valid()) egui_remove_class(ctx_, idx_, cls);
        return *this;
    }

    /** Toggles CSS class bit(s) on the node mask. */
    Node &toggle_class(GuiClassMask cls) noexcept
    {
        if (valid()) egui_toggle_class(ctx_, idx_, cls);
        return *this;
    }

    /** Sets or clears a single `State` bit (`ST_*`). */
    Node &state(State st, bool on) noexcept
    {
        if (valid()) egui_set_state(ctx_, idx_, static_cast<uint8_t>(st), on);
        return *this;
    }

    /** Shows or hides the node subtree (`egui_set_visible`). */
    Node &visible(bool vis) noexcept
    {
        if (valid()) egui_set_visible(ctx_, idx_, vis);
        return *this;
    }

    /** Configures slider/progress/spinbox bounds, current value, and step. */
    Node &range(int16_t min_v, int16_t max_v, int16_t val, int16_t step = 1) noexcept
    {
        if (valid()) (void)egui_set_range(ctx_, idx_, min_v, max_v, val, step);
        return *this;
    }

    /** Updates the numeric value of a range widget and invalidates it. */
    Node &value(int16_t val) noexcept
    {
        if (valid()) egui_set_value(ctx_, idx_, val);
        return *this;
    }

    /**
     * Attaches a tooltip string shown on pointer hover.
     * @note Non-owning: `str` must remain alive until replaced or until the context is cleared.
     */
    Node &tooltip(const char *str) noexcept
    {
        if (valid()) (void)egui_set_tooltip(ctx_, idx_, str);
        return *this;
    }

    /** Registers a click/activation callback (`user` comes from `Context::set_user_data`). */
    Node &on_click(ClickFn cb) noexcept
    {
        if (valid()) egui_set_on_click(ctx_, idx_, cb);
        return *this;
    }

    /** Registers a value-change callback for range/toggle widgets. */
    Node &on_value_change(ValueChangeFn cb) noexcept
    {
        if (valid()) egui_set_on_value_change(ctx_, idx_, cb);
        return *this;
    }

    /** Unions the node bounding rect into the context dirty region. */
    Node &invalidate() noexcept
    {
        if (valid()) egui_invalidate_node(ctx_, idx_);
        return *this;
    }

    /** Returns true if the node is valid and currently visible. */
    [[nodiscard]] bool is_visible() const noexcept
    {
        return valid() ? egui_is_visible(ctx_, idx_) : false;
    }

    /** Reads the current range value (or `0` if invalid / non-range). */
    [[nodiscard]] int16_t get_value() const noexcept
    {
        return valid() ? egui_get_value(ctx_, idx_) : 0;
    }

    /** Allocates and appends a child node of the specified widget `tag`. */
    [[nodiscard]] Node add(Tag tag, GuiClassMask cls = 0u) const noexcept
    {
        if (!valid()) return {};
        return Node(ctx_, egui_add_node(ctx_, idx_, static_cast<uint8_t>(tag), cls));
    }

    /** Convenience helper: appends a `Tag::Box` child container. */
    [[nodiscard]] Node box(GuiClassMask cls = 0u) const noexcept { return add(Tag::Box, cls); }
    /** Convenience helper: appends a `Tag::Btn` child button. */
    [[nodiscard]] Node btn(GuiClassMask cls = 0u) const noexcept { return add(Tag::Btn, cls); }
    /** Convenience helper: appends a `Tag::Label` child text label. */
    [[nodiscard]] Node label(GuiClassMask cls = 0u) const noexcept { return add(Tag::Label, cls); }
    /** Convenience helper: appends a `Tag::Checkbox` child. */
    [[nodiscard]] Node checkbox(GuiClassMask cls = 0u) const noexcept
    {
        return add(Tag::Checkbox, cls);
    }
    /** Convenience helper: appends a `Tag::Slider` child. */
    [[nodiscard]] Node slider(GuiClassMask cls = 0u) const noexcept
    {
        return add(Tag::Slider, cls);
    }

  private:
    GuiCtx *ctx_{nullptr};
    GuiIdx idx_{kNullIdx};
};

/**
 * Move-only RAII ownership wrapper around a `Node`.
 *
 * Automatically calls `egui_remove_node` on destruction or reassignment so
 * temporary dialogs/overlays cannot leak pool slots. Must not outlive its `Context`.
 */
class ScopedNode {
  public:
    /** Constructs an empty scoped handle owning no node. */
    constexpr ScopedNode() noexcept = default;
    /** Takes ownership of `node` and removes it on scope exit. */
    constexpr explicit ScopedNode(Node node) noexcept : node_(node) {}

    ScopedNode(const ScopedNode &) = delete;
    ScopedNode &operator=(const ScopedNode &) = delete;

    /** Transfers ownership from `other`, leaving `other` empty. */
    ScopedNode(ScopedNode &&other) noexcept : node_(other.release()) {}

    /** Destroys any currently owned node, then takes ownership from `other`. */
    ScopedNode &operator=(ScopedNode &&other) noexcept
    {
        if (this != &other) {
            reset();
            node_ = other.release();
        }
        return *this;
    }

    /** Removes the owned node from its `GuiCtx` if still valid. */
    ~ScopedNode() noexcept { reset(); }

    /** Returns true if owning a valid node handle. */
    [[nodiscard]] constexpr bool valid() const noexcept { return node_.valid(); }
    /** Contextual bool conversion equivalent to `valid()`. */
    [[nodiscard]] constexpr explicit operator bool() const noexcept { return valid(); }
    /** Returns a non-owning view of the managed `Node`. */
    [[nodiscard]] constexpr Node get() const noexcept { return node_; }
    /** Provides fluent mutator access to the underlying `Node`. */
    [[nodiscard]] Node *operator->() noexcept { return &node_; }
    /** Provides const access to the underlying `Node`. */
    [[nodiscard]] const Node *operator->() const noexcept { return &node_; }

    /** Relinquishes RAII ownership without removing the node and returns the handle. */
    Node release() noexcept
    {
        Node tmp = node_;
        node_ = Node{};
        return tmp;
    }

    /** Removes the currently owned node (if valid and distinct) and optionally adopts
     * `replacement`. */
    void reset(Node replacement = Node{}) noexcept
    {
        if (node_.valid() &&
            (node_.ctx() != replacement.ctx() || node_.index() != replacement.index())) {
            egui_remove_node(node_.ctx(), node_.index());
        }
        node_ = replacement;
    }

  private:
    Node node_{};
};

/**
 * Non-copyable, non-movable owner of an inline `GuiCtx` instance.
 *
 * Initializes the C context via `EGUI_INIT_CHECKED` to verify compile-time ABI
 * parity between the C++ caller and the linked C library (`abi_ok()`).
 */
class Context {
  public:
    /** Constructs and ABI-checks the underlying `GuiCtx` with `hal` and `sheet`. */
    Context(GuiHal hal, const GuiStylesheet *sheet) noexcept
    {
        abi_ok_ = EGUI_INIT_CHECKED(&ctx_, hal, sheet);
    }

    Context(const Context &) = delete;
    Context &operator=(const Context &) = delete;
    Context(Context &&) = delete;
    Context &operator=(Context &&) = delete;

    /** Clears all nodes and tears down widget pools if ABI initialization succeeded. */
    ~Context() noexcept
    {
        if (abi_ok_) egui_clear(&ctx_);
    }

    /** Returns true if caller headers matched the linked C library ABI fingerprint. */
    [[nodiscard]] constexpr bool abi_ok() const noexcept { return abi_ok_; }
    /** Returns mutable access to the wrapped `GuiCtx` for C interop. */
    [[nodiscard]] GuiCtx *raw() noexcept { return &ctx_; }
    /** Returns const access to the wrapped `GuiCtx`. */
    [[nodiscard]] const GuiCtx *raw() const noexcept { return &ctx_; }

    /** Removes all nodes while preserving HAL, stylesheet, and font bindings. */
    void clear() noexcept
    {
        if (abi_ok_) egui_clear(&ctx_);
    }
    /** Updates the viewport pixel dimensions and requests full relayout/repaint. */
    void resize(int16_t w, int16_t h) noexcept
    {
        if (abi_ok_) egui_resize(&ctx_, w, h);
    }
    /** Swaps the active stylesheet and triggers style/layout refresh. */
    void set_theme(const GuiStylesheet *sheet) noexcept
    {
        if (abi_ok_) egui_set_theme(&ctx_, sheet);
    }
    /** Selects the active static bitmap font atlas. */
    void set_font(const GuiFont *font) noexcept
    {
        if (abi_ok_) egui_set_font(&ctx_, font);
    }
    /** Sets the opaque user pointer passed to widget callbacks. */
    void set_user_data(void *user) noexcept
    {
        if (abi_ok_) egui_set_user_data(&ctx_, user);
    }

    /** Allocates a node under `parent` (pass `kNullIdx` for root) with `tag` and `cls`. */
    [[nodiscard]] Node add(GuiIdx parent, Tag tag, GuiClassMask cls = 0u) noexcept
    {
        if (!abi_ok_) return {};
        return Node(&ctx_, egui_add_node(&ctx_, parent, static_cast<uint8_t>(tag), cls));
    }

    /** Allocates a top-level root node. */
    [[nodiscard]] Node root(Tag tag, GuiClassMask cls = 0u) noexcept
    {
        return add(kNullIdx, tag, cls);
    }

    /** Allocates a node wrapped in an RAII `ScopedNode` guard. */
    [[nodiscard]] ScopedNode scoped(GuiIdx parent, Tag tag, GuiClassMask cls = 0u) noexcept
    {
        return ScopedNode(add(parent, tag, cls));
    }

    /** Removes a node and its subtree by pool index. */
    void remove(GuiIdx idx) noexcept
    {
        if (abi_ok_) egui_remove_node(&ctx_, idx);
    }
    /** Runs stylesheet resolution and box-model layout if needed. */
    void layout() noexcept
    {
        if (abi_ok_) egui_layout(&ctx_);
    }
    /** Renders pending dirty rectangles into caller ping-pong `tile_bufs`. */
    void render_frame(GuiColor *tile_bufs[2]) noexcept
    {
        if (abi_ok_) egui_render_frame(&ctx_, tile_bufs);
    }
    /** Advances animations/timers by `dt_ms`; returns true if a repaint is needed. */
    bool tick(uint32_t dt_ms) noexcept { return abi_ok_ ? egui_tick(&ctx_, dt_ms) : false; }

    /** Dispatches a pointer/touch press or release at `(x, y)`. */
    void touch(int16_t x, int16_t y, bool down) noexcept
    {
        if (abi_ok_) egui_input_touch(&ctx_, x, y, down);
    }

    /** Dispatches a key press or release event with modifier mask `mods`. */
    void key(GuiKey k, bool down, uint8_t mods = 0u) noexcept
    {
        if (abi_ok_) egui_input_key_mod(&ctx_, k, mods, down);
    }

    /** Returns the number of queued dirty rectangles for the upcoming frame. */
    [[nodiscard]] uint8_t dirty_rect_count() const noexcept
    {
        return abi_ok_ ? egui_dirty_rect_count(&ctx_) : 0u;
    }

    /** Returns true if any screen region is marked dirty. */
    [[nodiscard]] bool has_dirty() const noexcept { return abi_ok_ ? ctx_.has_dirty : false; }

#if EGUI_USE_CUSTOM_WIDGETS
    /** Registers a `TAG_CUSTOM` vtable and returns its runtime type ID. */
    [[nodiscard]] uint8_t register_custom(const GuiCustomWidgetOps *ops) noexcept
    {
        if (!abi_ok_) return EGUI_CUSTOM_TYPE_INVALID;
        return egui_custom_register(&ctx_, ops);
    }

    /** Allocates and binds a `TAG_CUSTOM` node with optional initial text and user context. */
    [[nodiscard]] Node add_custom(GuiIdx parent, uint8_t type_id, GuiClassMask cls = 0u,
                                  const char *txt = nullptr, void *widget_user = nullptr) noexcept
    {
        if (!abi_ok_) return {};
        return Node(&ctx_, egui_add_custom_node(&ctx_, parent, type_id, cls, txt, widget_user));
    }
#endif

  private:
    GuiCtx ctx_{};
    bool abi_ok_{false};
};

} // namespace egui

#endif /* EGUI_HPP */

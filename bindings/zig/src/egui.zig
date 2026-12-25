//! Zero-allocation Zig bindings wrapping eGUI's C ABI via `@cImport`.
//!
//! Provides typed `Tag` / `State` enums, a stack-backed `Context` with ABI
//! handshake verification (`initChecked`), and lightweight `Node` handles.

const std = @import("std");

/// Imported raw C declarations from `<egui/egui.h>`.
pub const c = @cImport({
    @cInclude("egui/egui.h");
});

/// Sentinel index indicating a missing or unattached widget node.
pub const null_idx: c.GuiIdx = c.EGUI_NULL_IDX;

/// Widget element tags accepted by `Context.addNode` and `Node.addChild`.
pub const Tag = enum(u8) {
    box = c.TAG_BOX,
    btn = c.TAG_BTN,
    label = c.TAG_LABEL,
    input = c.TAG_INPUT,
    checkbox = c.TAG_CHECKBOX,
    @"switch" = c.TAG_SWITCH,
    radio = c.TAG_RADIO,
    progress = c.TAG_PROGRESS,
    slider = c.TAG_SLIDER,
    select = c.TAG_SELECT,
    custom = c.TAG_CUSTOM,
};

/// Bitflags for interactive node visual and CSS pseudo-class states.
pub const State = enum(u8) {
    pressed = c.ST_PRESSED,
    focused = c.ST_FOCUSED,
    checked = c.ST_CHECKED,
    disabled = c.ST_DISABLED,
    hovered = c.ST_HOVERED,
};

/// Returns the eGUI library semantic version string (e.g. `"1.0.0"`).
pub fn version() []const u8 {
    return std.mem.span(c.egui_version_string());
}

/// Returns the C library ABI fingerprint for runtime compatibility checks.
pub fn abiFingerprint() u32 {
    return c.egui_abi_fingerprint();
}

/// Lightweight handle bound to a `GuiCtx` and a node slot index.
pub const Node = struct {
    ctx: *c.GuiCtx,
    idx: c.GuiIdx,

    /// Sets the null-terminated label/content string displayed by this node.
    pub fn setText(self: Node, text: [:0]const u8) void {
        c.egui_set_text(self.ctx, self.idx, text.ptr);
    }

    /// Pins explicit layout dimensions `(w, h)` in pixels (`clearSize` restores CSS sizing).
    pub fn setSize(self: Node, w: i16, h: i16) void {
        c.egui_set_size(self.ctx, self.idx, w, h);
    }

    /// Enables or clears a `State` bitflag on this node and marks it dirty.
    pub fn setState(self: Node, st: State, on: bool) void {
        c.egui_set_state(self.ctx, self.idx, @intFromEnum(st), on);
    }

    /// Appends a child widget under `self`; returns `null` if the node pool is full.
    pub fn addChild(self: Node, tag: Tag, class_mask: c.GuiClassMask) ?Node {
        const idx = c.egui_add_node(self.ctx, self.idx, @intFromEnum(tag), class_mask);
        if (idx == null_idx) return null;
        return .{ .ctx = self.ctx, .idx = idx };
    }
};

/// Stack-allocated eGUI engine context with deterministic `deinit` cleanup.
pub const Context = struct {
    _raw: c.GuiCtx = undefined,
    screen_w: i16 = 0,
    screen_h: i16 = 0,
    initialized: bool = false,

    /// Initializes the engine context with caller ABI verification.
    pub fn initChecked(self: *Context, hal: c.GuiHal, sheet: ?*const c.GuiStylesheet) bool {
        const expected = c.egui_caller_abi_fingerprint();
        self.initialized = c.egui_init_checked(&self._raw, hal, sheet orelse null, expected);
        if (self.initialized) {
            self.screen_w = hal.screen_w;
            self.screen_h = hal.screen_h;
        }
        return self.initialized;
    }

    /// Clears all nodes and releases engine state if previously initialized.
    pub fn deinit(self: *Context) void {
        if (self.initialized) {
            c.egui_clear(&self._raw);
            self.initialized = false;
            self.screen_w = 0;
            self.screen_h = 0;
        }
    }

    /// Adds a widget node under `parent` (`null_idx` creates the root container).
    pub fn addNode(self: *Context, parent: c.GuiIdx, tag: Tag, class_mask: c.GuiClassMask) ?Node {
        if (!self.initialized) return null;
        const idx = c.egui_add_node(&self._raw, parent, @intFromEnum(tag), class_mask);
        if (idx == null_idx) return null;
        return .{ .ctx = &self._raw, .idx = idx };
    }

    /// Runs flexbox layout computation across the node tree.
    pub fn layout(self: *Context) void {
        if (!self.initialized) return;
        c.egui_layout(&self._raw);
    }

    /// Rasterizes dirty regions into the caller's two ping-pong tile buffers (`width * EGUI_TILE_H`).
    pub fn renderFrame(self: *Context, tile0: []c.GuiColor, tile1: []c.GuiColor) void {
        if (!self.initialized or self.screen_w <= 0 or self.screen_h <= 0) return;
        const needed: usize = @as(usize, @intCast(self.screen_w)) * @as(usize, c.EGUI_TILE_H);
        if (tile0.len < needed or tile1.len < needed) {
            @panic("egui: tile buffer smaller than screen_w * EGUI_TILE_H");
        }
        var bufs = [2][*]c.GuiColor{ tile0.ptr, tile1.ptr };
        c.egui_render_frame(&self._raw, @ptrCast(&bufs));
    }

    /// Forwards a pointer/touch press or release event at `(x, y)` into the engine.
    pub fn touch(self: *Context, x: i16, y: i16, down: bool) void {
        if (!self.initialized) return;
        c.egui_input_touch(&self._raw, x, y, down);
    }
};

test "egui smoke" {
    try std.testing.expectEqualStrings("1.0.0", version());
    try std.testing.expectEqual(abiFingerprint(), c.egui_caller_abi_fingerprint());
}

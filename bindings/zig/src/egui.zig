const std = @import("std");

pub const c = @cImport({
    @cInclude("egui/egui.h");
});

pub const null_idx: c.GuiIdx = c.EGUI_NULL_IDX;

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

pub const State = enum(u8) {
    pressed = c.ST_PRESSED,
    focused = c.ST_FOCUSED,
    checked = c.ST_CHECKED,
    disabled = c.ST_DISABLED,
    hovered = c.ST_HOVERED,
};

pub fn version() []const u8 {
    return std.mem.span(c.egui_version_string());
}

pub fn abiFingerprint() u32 {
    return c.egui_abi_fingerprint();
}

pub const Node = struct {
    ctx: *c.GuiCtx,
    idx: c.GuiIdx,

    pub fn setText(self: Node, text: [:0]const u8) void {
        c.egui_set_text(self.ctx, self.idx, text.ptr);
    }

    pub fn setSize(self: Node, w: i16, h: i16) void {
        c.egui_set_size(self.ctx, self.idx, w, h);
    }

    pub fn setState(self: Node, st: State, on: bool) void {
        c.egui_set_state(self.ctx, self.idx, @intFromEnum(st), on);
    }

    pub fn addChild(self: Node, tag: Tag, class_mask: c.GuiClassMask) ?Node {
        const idx = c.egui_add_node(self.ctx, self.idx, @intFromEnum(tag), class_mask);
        if (idx == null_idx) return null;
        return .{ .ctx = self.ctx, .idx = idx };
    }
};

pub const Context = struct {
    raw: c.GuiCtx = undefined,
    initialized: bool = false,

    pub fn initChecked(self: *Context, hal: c.GuiHal, sheet: ?*const c.GuiStylesheet) bool {
        const expected = c.egui_caller_abi_fingerprint();
        self.initialized = c.egui_init_checked(&self.raw, hal, sheet orelse null, expected);
        return self.initialized;
    }

    pub fn deinit(self: *Context) void {
        if (self.initialized) {
            c.egui_clear(&self.raw);
            self.initialized = false;
        }
    }

    pub fn addNode(self: *Context, parent: c.GuiIdx, tag: Tag, class_mask: c.GuiClassMask) ?Node {
        const idx = c.egui_add_node(&self.raw, parent, @intFromEnum(tag), class_mask);
        if (idx == null_idx) return null;
        return .{ .ctx = &self.raw, .idx = idx };
    }

    pub fn layout(self: *Context) void {
        c.egui_layout(&self.raw);
    }

    pub fn renderFrame(self: *Context, tile0: [*]c.GuiColor, tile1: [*]c.GuiColor) void {
        var bufs = [2][*]c.GuiColor{ tile0, tile1 };
        c.egui_render_frame(&self.raw, @ptrCast(&bufs));
    }

    pub fn touch(self: *Context, x: i16, y: i16, down: bool) void {
        c.egui_input_touch(&self.raw, x, y, down);
    }
};

test "egui smoke" {
    try std.testing.expectEqualStrings("1.0.0", version());
    try std.testing.expectEqual(abiFingerprint(), c.egui_caller_abi_fingerprint());
}

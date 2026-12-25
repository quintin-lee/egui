const std = @import("std");

const egui_mcu_srcs = [_][]const u8{
    "../../src/core/egui_core.c",
    "../../src/core/egui_utf8.c",
    "../../src/core/egui_range_api.c",
    "../../src/core/egui_input_hit.c",
    "../../src/core/egui_input_pointer.c",
    "../../src/core/egui_input_touch.c",
    "../../src/core/egui_input_focus.c",
    "../../src/core/egui_input_key.c",
    "../../src/core/egui_input_edit.c",
    "../../src/core/egui_input_scroll.c",
    "../../src/core/egui_anim.c",
    "../../src/core/egui_style.c",
    "../../src/core/egui_layout.c",
    "../../src/core/egui_primitives.c",
    "../../src/core/egui_vector.c",
    "../../src/core/egui_draw.c",
    "../../src/font/egui_font.c",
    "../../src/async/egui_async.c",
    "../../src/overlay/egui_menu.c",
    "../../src/overlay/egui_overlays.c",
    "../../src/overlay/egui_overlay_paint.c",
    "../../src/overlay/egui_palette.c",
    "../../src/widgets/egui_accordion.c",
    "../../src/widgets/egui_arc_led.c",
    "../../src/widgets/egui_basic_paint.c",
    "../../src/widgets/egui_chart.c",
    "../../src/widgets/egui_combobox.c",
    "../../src/widgets/egui_colorpicker.c",
    "../../src/widgets/egui_custom.c",
    "../../src/widgets/egui_datepicker.c",
    "../../src/widgets/egui_docview.c",
    "../../src/widgets/egui_docview_blocks.c",
    "../../src/widgets/egui_docview_input.c",
    "../../src/widgets/egui_docview_md.c",
    "../../src/widgets/egui_form_paint.c",
    "../../src/widgets/egui_gauge.c",
    "../../src/widgets/egui_gridview.c",
    "../../src/widgets/egui_keyboard.c",
    "../../src/widgets/egui_list.c",
    "../../src/widgets/egui_nav_widgets.c",
    "../../src/widgets/egui_pageview.c",
    "../../src/widgets/egui_richtext.c",
    "../../src/widgets/egui_roller.c",
    "../../src/widgets/egui_splitter.c",
    "../../src/widgets/egui_tabs.c",
    "../../src/widgets/egui_textarea.c",
    "../../src/widgets/egui_tree.c",
};

pub fn build(b: *std.Build) void {
    const target = b.standardTargetOptions(.{});
    const optimize = b.standardOptimizeOption(.{});
    const desktop = b.option(bool, "desktop", "Build desktop profile (EGUI_DESKTOP=1)") orelse false;

    const c_lib = b.addStaticLibrary(.{
        .name = "egui_core",
        .target = target,
        .optimize = optimize,
    });
    c_lib.linkLibC();
    c_lib.addIncludePath(b.path("../../include"));
    c_lib.addIncludePath(b.path("../../src"));

    const flags: []const []const u8 = if (desktop)
        &.{ "-std=c11", "-DEGUI_DESKTOP=1", "-DEGUI_USE_FREETYPE=0" }
    else
        &.{ "-std=c11", "-DEGUI_DESKTOP=0" };

    c_lib.addCSourceFiles(.{
        .files = &egui_mcu_srcs,
        .flags = flags,
    });
    b.installArtifact(c_lib);

    const mod = b.addModule("egui", .{
        .root_source_file = b.path("src/egui.zig"),
        .target = target,
        .optimize = optimize,
    });
    mod.addIncludePath(b.path("../../include"));
    mod.addCMacro("EGUI_DESKTOP", if (desktop) "1" else "0");
    if (desktop) {
        mod.addCMacro("EGUI_USE_FREETYPE", "0");
    }
    mod.linkLibrary(c_lib);

    const unit_tests = b.addTest(.{
        .root_source_file = b.path("src/egui.zig"),
        .target = target,
        .optimize = optimize,
    });
    unit_tests.addIncludePath(b.path("../../include"));
    unit_tests.addCMacro("EGUI_DESKTOP", if (desktop) "1" else "0");
    if (desktop) {
        unit_tests.addCMacro("EGUI_USE_FREETYPE", "0");
    }
    unit_tests.linkLibrary(c_lib);

    const run_unit_tests = b.addRunArtifact(unit_tests);
    const test_step = b.step("test", "Run eGUI Zig FFI tests");
    test_step.dependOn(&run_unit_tests.step);
}

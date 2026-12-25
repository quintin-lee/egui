"""Unit tests for tools/css2c.py and tools/font2c.py."""

from __future__ import annotations

import pathlib
import re
import subprocess
import sys
import tempfile
import unittest

TOOLS_DIR = pathlib.Path(__file__).resolve().parent.parent.parent / "tools"
SCRIPTS_DIR = pathlib.Path(__file__).resolve().parent.parent.parent / "scripts"
for _d in (TOOLS_DIR, SCRIPTS_DIR):
    if str(_d) not in sys.path:
        sys.path.insert(0, str(_d))

import check_abi  # noqa: E402
import check_footprint  # noqa: E402
import css2c  # noqa: E402
import font2c  # noqa: E402
import img2c  # noqa: E402
import ui2c  # noqa: E402


class Css2cTests(unittest.TestCase):
    def test_variable_chaining_and_missing_trailing_semicolon(self) -> None:
        css = """
        :root {
            --base: #1d4ed8;
            --accent: var(--base)
        }
        btn.primary {
            background-color: var(--accent);
            padding: 6px;
            flex-grow: 2;
            text-align: right
        }
        """
        out = css2c.compile_css(css, prefix="g_t")
        self.assertIn("#define CLS_PRIMARY (1u << 0)", out)
        self.assertIn("PROP_BG_COLOR", out)
        self.assertIn("PROP_FLEX_GROW, 0, {.i16 = 2}", out)
        self.assertIn("PROP_TEXT_ALIGN, 3, {.u16 = 0x0003}", out)
        self.assertIn("static const GuiStylesheet g_t_sheet", out)

    def test_cyclic_variables_raise(self) -> None:
        css = """
        :root {
            --a: var(--b);
            --b: var(--a);
        }
        box.card { background-color: var(--a); }
        """
        with self.assertRaises(css2c.CssError):
            css2c.compile_css(css)

    def test_invalid_values_raise(self) -> None:
        bad_cases = [
            "box.a { background-color: #zzzzzz; }",
            "box.a { width: abc%; }",
            "box.a { padding: 300px; }",
            "box.a { padding: -1px; }",
            "box.a { padding: 50%; }",
            "box.a { flex-direction: center; }",
            "box.a { left: 10%; }",
            "box.a { unknown-prop: 1px; }",
            "box.a { color }",
        ]
        for css in bad_cases:
            with self.subTest(css=css):
                with self.assertRaises(css2c.CssError):
                    css2c.compile_css(css)

    def test_shared_class_table_across_themes(self) -> None:
        base = """
        box.screen { padding: 4px; }
        btn.primary { color: #ffffff; }
        box.modal { display: none; }
        """
        dark = """
        box.modal { background-color: #000000; }
        btn.primary { color: #111111; }
        box.screen { padding: 4px; }
        """
        seed = css2c.extract_classes(base)
        out_base = css2c.compile_css(base, prefix="g_light")
        out_dark = css2c.compile_css(
            dark, prefix="g_dark", seed_classes=seed, emit_class_macros=False
        )
        self.assertIn("#define CLS_MODAL (1u << 2)", out_base)
        self.assertNotIn("#define CLS_", out_dark)
        # In dark theme, modal must still carry class_mask 0x0004 (bit 2).
        self.assertRegex(out_dark, r"\{\s*\d+u,\s*1u,\s*0u,\s*0x0004,")

    def test_text_align_enum_distinct_from_justify(self) -> None:
        css = """
        box.row { justify-content: center; text-align: center; }
        """
        out = css2c.compile_css(css)
        self.assertIn("PROP_JUSTIFY, 3, {.u16 = 0x0001}", out)
        self.assertIn("PROP_TEXT_ALIGN, 3, {.u16 = 0x0002}", out)

    def test_desktop_argb8888_and_32_classes(self) -> None:
        rules = "\n".join(f"box.c{i} {{ padding: 1px; }}" for i in range(20))
        css = (
            rules
            + """
        input.search {
            background-color: #11223344;
            color: rgba(15, 23, 42, 0.5);
            border-color: transparent;
            overflow: auto;
            font-size: 16px;
            cursor: text;
        }
        input.search:hover { border-color: #abcdef; }
        """
        )
        out = css2c.compile_css(css, prefix="g_pc", color_format="argb8888", class_bits=32)
        self.assertIn("#define CLS_C19 (1u << 19)", out)
        self.assertIn("#define CLS_SEARCH (1u << 20)", out)
        self.assertIn("PROP_BG_COLOR, 3, {.u32 = 0x44112233u}", out)
        self.assertIn("PROP_TEXT_COLOR, 3, {.u32 = 0x800F172Au}", out)
        self.assertIn("PROP_BORDER_COLOR, 3, {.u32 = 0x00000000u}", out)
        self.assertIn("PROP_BORDER_COLOR, 3, {.u32 = 0xFFABCDEFu}", out)
        self.assertIn("PROP_OVERFLOW, 3, {.u16 = 0x0003}", out)
        self.assertIn("PROP_FONT_SIZE, 0, {.i16 = 16}", out)
        self.assertIn("PROP_CURSOR, 3, {.u16 = 0x0002}", out)
        self.assertIn("0x00100000u", out)

    def test_new_widget_tags(self) -> None:
        css = """
        checkbox { height: 24px; }
        switch { height: 24px; }
        radio { height: 24px; }
        progress { height: 10px; }
        slider { height: 24px; }
        select { height: 32px; }
        divider { height: 1px; }
        """
        out = css2c.compile_css(css, prefix="g_w")
        for tag_id in range(5, 12):
            self.assertRegex(out, rf"\{{\s*\d+u,\s*{tag_id}u,\s*0u,")
        img_out = css2c.compile_css("image { padding: 4px; }", prefix="g_img")
        self.assertRegex(img_out, r"\{\s*\d+u,\s*12u,\s*0u,")
        modal_out = css2c.compile_css("modal { padding: 12px; }", prefix="g_m")
        self.assertRegex(modal_out, r"\{\s*\d+u,\s*13u,\s*0u,")
        tabs_out = css2c.compile_css("tabs { height: 36px; }", prefix="g_tb")
        self.assertRegex(tabs_out, r"\{\s*\d+u,\s*14u,\s*0u,")
        spin_out = css2c.compile_css("spinbox { width: 120px; }", prefix="g_sp")
        self.assertRegex(spin_out, r"\{\s*\d+u,\s*15u,\s*0u,")
        canvas_out = css2c.compile_css("canvas { width: 200px; }", prefix="g_cv")
        self.assertRegex(canvas_out, r"\{\s*\d+u,\s*16u,\s*0u,")
        spinner_out = css2c.compile_css("spinner { color: #2563eb; }", prefix="g_sr")
        self.assertRegex(spinner_out, r"\{\s*\d+u,\s*17u,\s*0u,")
        list_out = css2c.compile_css("list { border-radius: 8px; }", prefix="g_ls")
        self.assertRegex(list_out, r"\{\s*\d+u,\s*18u,\s*0u,")

    def test_white_space_normal(self) -> None:
        css = "label.wrap { white-space: normal; }"
        out = css2c.compile_css(css, prefix="g_ws")
        self.assertIn("PROP_WHITE_SPACE, 3, {.u16 = 0x0001}", out)

    def test_extended_cursors(self) -> None:
        css = """
        box.rh { cursor: ew-resize; }
        box.rh2 { cursor: col-resize; }
        box.rv { cursor: ns-resize; }
        box.rv2 { cursor: row-resize; }
        box.gr { cursor: grab; }
        box.na { cursor: not-allowed; }
        """
        out = css2c.compile_css(css, prefix="g_cur")
        self.assertIn("PROP_CURSOR, 3, {.u16 = 0x0003}", out)
        self.assertIn("PROP_CURSOR, 3, {.u16 = 0x0004}", out)
        self.assertIn("PROP_CURSOR, 3, {.u16 = 0x0005}", out)
        self.assertIn("PROP_CURSOR, 3, {.u16 = 0x0006}", out)

    def test_flex_wrap(self) -> None:
        css = """
        box.wrap { flex-direction: row; flex-wrap: wrap; }
        box.nowrap { flex-wrap: nowrap; }
        """
        out = css2c.compile_css(css, prefix="g_fw")
        self.assertIn("PROP_FLEX_WRAP, 3, {.u16 = 0x0001}", out)
        self.assertIn("PROP_FLEX_WRAP, 3, {.u16 = 0x0000}", out)

    def test_max_width_and_elevation(self) -> None:
        css = """
        box.conv { width: 100%; max-width: 820px; min-width: 320px; elevation: 2; }
        """
        out = css2c.compile_css(css, prefix="g_mw")
        self.assertIn("PROP_MAX_WIDTH, 0, {.i16 = 820}", out)
        self.assertIn("PROP_MIN_WIDTH, 0, {.i16 = 320}", out)
        self.assertIn("PROP_ELEVATION, 0, {.i16 = 2}", out)

    def test_opacity_property(self) -> None:
        css = """
        box.half { opacity: 0.5; }
        box.pct { opacity: 50%; }
        box.zero { opacity: 0; }
        """
        out = css2c.compile_css(css, prefix="g_op")
        self.assertIn("PROP_OPACITY, 0, {.i16 = 128}", out)
        self.assertIn("PROP_OPACITY, 0, {.i16 = 0}", out)
        with self.assertRaises(css2c.CssError):
            css2c.compile_css("box { opacity: 1.5; }", prefix="g_bad_op")

    def test_font_weight_property(self) -> None:
        css = """
        label.b1 { font-weight: bold; }
        label.b2 { font-weight: 600; }
        label.n1 { font-weight: normal; }
        """
        out = css2c.compile_css(css, prefix="g_fw_w")
        self.assertIn("PROP_FONT_WEIGHT, 3, {.u16 = 0x0001}", out)
        self.assertIn("PROP_FONT_WEIGHT, 3, {.u16 = 0x0000}", out)
        with self.assertRaises(css2c.CssError):
            css2c.compile_css("label { font-weight: 300; }", prefix="g_bad_fw")

    def test_menubar_tag(self) -> None:
        out = css2c.compile_css("menubar { height: 28px; }", prefix="g_mb")
        self.assertRegex(out, r"\{\s*\d+u,\s*19u,\s*0u,")

    def test_splitter_tag(self) -> None:
        out = css2c.compile_css("splitter { padding: 2px; }", prefix="g_sp")
        self.assertRegex(out, r"\{\s*\d+u,\s*20u,\s*0u,")

    def test_accordion_tag(self) -> None:
        out = css2c.compile_css("accordion { gap: 2px; }", prefix="g_ac")
        self.assertRegex(out, r"\{\s*\d+u,\s*21u,\s*0u,")

    def test_tree_tag(self) -> None:
        out = css2c.compile_css("tree { padding: 4px; }", prefix="g_tr")
        self.assertRegex(out, r"\{\s*\d+u,\s*22u,\s*0u,")

    def test_textarea_tag(self) -> None:
        out = css2c.compile_css("textarea { padding: 6px; }", prefix="g_ta")
        self.assertRegex(out, r"\{\s*\d+u,\s*23u,\s*0u,")

    def test_keyboard_tag(self) -> None:
        out = css2c.compile_css("keyboard { padding: 4px; }", prefix="g_kb")
        self.assertRegex(out, r"\{\s*\d+u,\s*24u,\s*0u,")

    def test_roller_tag(self) -> None:
        out = css2c.compile_css("roller { padding: 4px; }", prefix="g_rl")
        self.assertRegex(out, r"\{\s*\d+u,\s*25u,\s*0u,")

    def test_pageview_tag(self) -> None:
        out = css2c.compile_css("pageview { padding: 4px; }", prefix="g_pv")
        self.assertRegex(out, r"\{\s*\d+u,\s*26u,\s*0u,")

    def test_arc_led_tags(self) -> None:
        out = css2c.compile_css("arc { padding: 4px; }\nled { padding: 2px; }", prefix="g_al")
        self.assertRegex(out, r"\{\s*\d+u,\s*27u,\s*0u,")
        self.assertRegex(out, r"\{\s*\d+u,\s*28u,\s*0u,")

    def test_chart_tag(self) -> None:
        out = css2c.compile_css("chart { padding: 4px; }", prefix="g_ch")
        self.assertRegex(out, r"\{\s*\d+u,\s*29u,\s*0u,")

    def test_gauge_tag(self) -> None:
        out = css2c.compile_css("gauge { padding: 4px; }", prefix="g_gg")
        self.assertRegex(out, r"\{\s*\d+u,\s*30u,\s*0u,")

    def test_combobox_tag(self) -> None:
        out = css2c.compile_css("combobox { padding: 4px; }", prefix="g_cb")
        self.assertRegex(out, r"\{\s*\d+u,\s*31u,\s*0u,")

    def test_picker_tags(self) -> None:
        out = css2c.compile_css(
            "datepicker { padding: 4px; }\ncolorpicker { padding: 4px; }", prefix="g_pk"
        )
        self.assertRegex(out, r"\{\s*\d+u,\s*32u,\s*0u,")
        self.assertRegex(out, r"\{\s*\d+u,\s*33u,\s*0u,")

    def test_overlay_tags(self) -> None:
        out = css2c.compile_css(
            "popover { padding: 6px; }\ndrawer { padding: 8px; }", prefix="g_ov"
        )
        self.assertRegex(out, r"\{\s*\d+u,\s*34u,\s*0u,")
        self.assertRegex(out, r"\{\s*\d+u,\s*35u,\s*0u,")

    def test_nav_widget_tags(self) -> None:
        out = css2c.compile_css(
            "segmented { padding: 2px; }\n"
            "chip { padding: 4px; }\n"
            "breadcrumb { padding: 4px; }\n"
            "pagination { padding: 4px; }",
            prefix="g_nv",
        )
        self.assertRegex(out, r"\{\s*\d+u,\s*36u,\s*0u,")
        self.assertRegex(out, r"\{\s*\d+u,\s*37u,\s*0u,")
        self.assertRegex(out, r"\{\s*\d+u,\s*38u,\s*0u,")
        self.assertRegex(out, r"\{\s*\d+u,\s*39u,\s*0u,")

    def test_gridview_tag(self) -> None:
        out = css2c.compile_css("gridview { padding: 4px; }", prefix="g_gv")
        self.assertRegex(out, r"\{\s*\d+u,\s*40u,\s*0u,")

    def test_richtext_tag(self) -> None:
        out = css2c.compile_css("richtext { padding: 4px; }", prefix="g_rt")
        self.assertRegex(out, r"\{\s*\d+u,\s*41u,\s*0u,")

    def test_docview_tag(self) -> None:
        out = css2c.compile_css("docview { padding: 8px; }", prefix="g_dv")
        self.assertRegex(out, r"\{\s*\d+u,\s*42u,\s*0u,")

    def test_custom_tag(self) -> None:
        out = css2c.compile_css("custom { padding: 4px; }", prefix="g_cu")
        self.assertRegex(out, r"\{\s*\d+u,\s*43u,\s*0u,")

    def test_box_model_shorthand_and_transitions(self) -> None:
        css = """
        box.pad {
            padding: 6px 14px;
            margin: 4px 12px;
        }
        btn.tr {
            padding-inline: 10px;
            margin-block: 5px;
            transition: background 150ms ease-out;
        }
        label.fade {
            transition: opacity 0.2s, color 100ms ease-in;
        }
        btn.none {
            transition: none;
        }
        """
        out = css2c.compile_css(css, prefix="g_bm")
        self.assertIn("{ PROP_PAD, 0, {.i16 = 6} }", out)
        self.assertIn("{ PROP_PAD_X, 0, {.i16 = 14} }", out)
        self.assertIn("{ PROP_MARGIN, 0, {.i16 = 4} }", out)
        self.assertIn("{ PROP_MARGIN_X, 0, {.i16 = 12} }", out)
        self.assertIn("{ PROP_PAD_X, 0, {.i16 = 10} }", out)
        self.assertIn("{ PROP_MARGIN_Y, 0, {.i16 = 5} }", out)
        # background=0x01 << 8 | 15 = 0x010F
        self.assertIn("{ PROP_TRANSITION, 3, {.u16 = 0x010F} }", out)
        # (opacity=0x04 | color=0x02) << 8 | 20 = 0x0614
        self.assertIn("{ PROP_TRANSITION, 3, {.u16 = 0x0614} }", out)
        self.assertIn("{ PROP_TRANSITION, 3, {.u16 = 0x0000} }", out)

        for bad_tr in (
            "btn { transition: width 100ms; }",
            "btn { transition: opacity 100; }",
            "btn { transition: background 100ms cubic-bezier; }",
            "btn { transition: ; }",
        ):
            with self.subTest(bad_tr=bad_tr):
                with self.assertRaises(css2c.CssError):
                    css2c.compile_css(bad_tr)

    def test_pseudo_states_comments_and_multi_selectors(self) -> None:
        css = """
        /* leading comment */
        btn.a:pressed, btn.b:focused:checked:disabled:hover {
            color: #fff;
            border-color: #1234;
            background-color: rgb(10, 20, 30);
        }
        """
        out = css2c.compile_css(css, prefix="g_st", color_format="argb8888")
        self.assertRegex(out, r"\{\s*\d+u,\s*2u,\s*1u,\s*0x0001,")  # :pressed
        self.assertRegex(out, r"\{\s*\d+u,\s*2u,\s*30u,\s*0x0002,")  # focused|checked|disabled|hover
        self.assertIn("0xFFFFFFFFu", out)  # #fff
        self.assertIn("0x44112233u", out)  # #1234
        self.assertIn("0xFF0A141Eu", out)  # rgb(10,20,30)

    def test_class_bits_overflow_and_invalid_colors(self) -> None:
        too_many_16 = "\n".join(f"box.c{i} {{ padding: 1px; }}" for i in range(17))
        with self.assertRaises(css2c.CssError):
            css2c.compile_css(too_many_16, class_bits=16)

        too_many_32 = "\n".join(f"box.d{i} {{ padding: 1px; }}" for i in range(33))
        with self.assertRaises(css2c.CssError):
            css2c.compile_css(too_many_32, class_bits=32)

        with self.assertRaises(css2c.CssError):
            css2c.compile_css("box { padding: 1px; }", class_bits=24)

        for bad_css in (
            "box { color: rgb(256, 0, 0); }",
            "box { color: rgba(0, 0, 0, 1.5); }",
            "btn:active { color: #000000; }",
        ):
            with self.subTest(bad_css=bad_css):
                with self.assertRaises(css2c.CssError):
                    css2c.compile_css(bad_css, color_format="argb8888")

    def test_css2c_cli_with_classes_from(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            tdp = pathlib.Path(td)
            base = tdp / "base.css"
            dark = tdp / "dark.css"
            out = tdp / "dark.h"
            base.write_text("box.one { padding: 2px; }\nbtn.two { color: #112233; }\n", encoding="utf-8")
            dark.write_text("btn.two { color: #445566; }\n", encoding="utf-8")
            subprocess.check_call(
                [
                    sys.executable,
                    str(TOOLS_DIR / "css2c.py"),
                    str(dark),
                    str(out),
                    "--classes-from",
                    str(base),
                    "--no-class-macros",
                    "--prefix",
                    "g_dk",
                ]
            )
            txt = out.read_text(encoding="utf-8")
            self.assertIn("g_dk_sheet", txt)
            self.assertNotIn("#define CLS_", txt)

    def test_css2c_validation_and_empty_sentinels(self) -> None:
        # Empty stylesheet emits valid C sentinel initializers with rule_count == 0
        empty = css2c.compile_css("/* empty */", prefix="g_empty")
        self.assertIn("{ 0, 0, { .i16 = 0 } }, /* sentinel */", empty)
        self.assertIn("{ 0u, 0u, 0u, 0u, 0u, 0u }, /* sentinel */", empty)
        self.assertIn("{ g_empty_rules, 0, g_empty_props };", empty)

        # Duplicate class/pseudo tokens must not inflate specificity
        dup = css2c.compile_css("btn.a.a:hover:hover { padding: 2px; }", prefix="g_dup")
        # 1 class + 1 pseudo = 2 => (2 << 4) | 1 = 33
        self.assertIn("spec=33 ", dup)

        # Bad selectors, prefixes, non-finite durations, and macro collisions raise CssError
        for bad_css in (
            "btn foo { padding: 1px; }",
            "btn > label { padding: 1px; }",
            "box.a-b { padding: 1px; }\nbox.a_b { padding: 2px; }",
            "box { transition: opacity nans; }",
            "box { transition: opacity infms; }",
            "box { opacity: nan; }",
            "box { color: rgba(0, 0, 0, nan); }",
        ):
            with self.subTest(bad_css=bad_css):
                with self.assertRaises(css2c.CssError):
                    css2c.compile_css(bad_css)

        with self.assertRaises(css2c.CssError):
            css2c.compile_css("box { padding: 1px; }", prefix="1bad")


class Img2cTests(unittest.TestCase):
    def test_builtin_icons_all_formats(self) -> None:
        for icon in ("logo", "info", "warn", "check"):
            rgba = img2c.builtin_icon_rgba(icon, 16, 16)
            self.assertEqual(len(rgba), 256)
            for fmt, ctype, enum_name in (
                ("argb8888", "uint32_t", "EGUI_IMG_ARGB8888"),
                ("rgb565", "uint16_t", "EGUI_IMG_RGB565"),
                ("a8", "uint8_t", "EGUI_IMG_A8"),
            ):
                hdr = img2c.generate_header("g_icon", fmt, 16, 16, rgba)
                self.assertIn(f"static const {ctype} g_icon_pixels[256]", hdr)
                self.assertIn(f"16u, 16u, {enum_name}, 0u, g_icon_pixels", hdr)

    def test_ppm_parse_without_pillow(self) -> None:
        ppm = b"P6\n# test comment\n2 1\n255\n\xff\x00\x00\x00\xff\x00"
        w, h, rgba = img2c.parse_ppm(ppm)
        self.assertEqual((w, h), (2, 1))
        self.assertEqual(rgba, [(255, 0, 0, 255), (0, 255, 0, 255)])
        hdr = img2c.generate_header("g_ppm", "rgb565", w, h, rgba)
        self.assertIn("0xF800u, 0x07E0u", hdr)

    def test_img2c_errors_resize_and_cli(self) -> None:
        for bad_ppm in (
            b"P5\n1 1\n255\n\x00",
            b"P6\n1 1\n128\n\x00\x00\x00",
            b"P6\n2 2\n255\n\x00\x00\x00",
            b"P6\n0 2\n255\n",
        ):
            with self.subTest(bad_ppm=bad_ppm[:16]):
                with self.assertRaises(ValueError):
                    img2c.parse_ppm(bad_ppm)

        with self.assertRaises(ValueError):
            img2c.builtin_icon_rgba("unknown_icon", 16, 16)

        with tempfile.TemporaryDirectory() as td:
            tdp = pathlib.Path(td)
            ppm_path = tdp / "tiny.ppm"
            hdr_path = tdp / "tiny.h"
            ppm_path.write_bytes(b"P6\n2 2\n255\n" + b"\xff\x00\x00" * 4)
            w, h, rgba = img2c.load_image_rgba(ppm_path, (4, 4))
            self.assertEqual((w, h), (4, 4))
            self.assertEqual(len(rgba), 16)
            rc = img2c.main(
                ["--in", str(ppm_path), "--size", "4x4", "--format", "a8", "--name", "g_tiny", "--out", str(hdr_path)]
            )
            self.assertEqual(rc, 0)
            self.assertIn("static const uint8_t g_tiny_pixels[16]", hdr_path.read_text(encoding="utf-8"))

        for bw, bh in ((0, 1), (1, 0), (65536, 1), (1, 65536)):
            with self.assertRaises(ValueError):
                img2c.generate_header("g_bad", "a8", bw, bh, [])


class Font2cTests(unittest.TestCase):
    def test_builtin_5x7_stdlib_only(self) -> None:
        old_pil = sys.modules.get("PIL")
        sys.modules["PIL"] = None  # type: ignore[assignment]
        try:
            out = font2c.bake_builtin_5x7(0x20, 0x7E, "g_fb")
        finally:
            if old_pil is None:
                sys.modules.pop("PIL", None)
            else:
                sys.modules["PIL"] = old_pil

        self.assertIn("#define G_FB_FIRST 0x20", out)
        self.assertIn("#define G_FB_LAST  0x7E", out)
        self.assertIn("static const GuiFont g_fb", out)
        # Verify 'H' (0x48, slot 40, 8 bytes per glyph) starts with 0x88,0x88,0x88,0xF8
        m = re.search(r"g_fb_glyphs\[\]\s*=\s*\{([^}]+)\}", out)
        self.assertIsNotNone(m)
        vals = [int(x, 16) for x in re.findall(r"0x[0-9A-Fa-f]{2}", m.group(1))]  # type: ignore[union-attr]
        h_off = (ord("H") - 0x20) * 8
        self.assertEqual(vals[h_off : h_off + 7], [0x88, 0x88, 0x88, 0xF8, 0x88, 0x88, 0x88])

    def test_custom_range_and_cli_fallback(self) -> None:
        out = font2c.bake_builtin_5x7(0x41, 0x43, "g_abc")
        self.assertIn("#define G_ABC_FIRST 0x41", out)
        self.assertIn("#define G_ABC_LAST  0x43", out)
        m = re.search(r"g_abc_rows\[\]\s*=\s*\{([^}]+)\}", out)
        self.assertIsNotNone(m)
        rows = [int(x) for x in re.findall(r"\b\d+\b", m.group(1))]  # type: ignore[union-attr]
        self.assertEqual(len(rows), 4)  # 3 glyphs + sentinel

        with tempfile.TemporaryDirectory() as td:
            out_h = pathlib.Path(td) / "fb.h"
            subprocess.check_call(
                [
                    sys.executable,
                    str(TOOLS_DIR / "font2c.py"),
                    "--fallback-mono",
                    "--name",
                    "g_cli_fb",
                    "--out",
                    str(out_h),
                ]
            )
            self.assertIn("static const GuiFont g_cli_fb", out_h.read_text(encoding="utf-8"))

        # Contiguous ASCII --range with --fallback-mono must honor range (not default 0x20..0x7E)
        with tempfile.TemporaryDirectory() as td:
            out_r = pathlib.Path(td) / "range_fb.h"
            subprocess.check_call(
                [
                    sys.executable,
                    str(TOOLS_DIR / "font2c.py"),
                    "--fallback-mono",
                    "--range",
                    "0x41-0x45",
                    "--name",
                    "g_rng_fb",
                    "--out",
                    str(out_r),
                ]
            )
            txt = out_r.read_text(encoding="utf-8")
            self.assertIn("#define G_RNG_FB_FIRST 0x41", txt)
            self.assertIn("#define G_RNG_FB_LAST  0x45", txt)
            self.assertIn("#define G_RNG_FB_COUNT 5", txt)

        # Invalid identifier and comment-closing sequence sanitization
        with self.assertRaises(ValueError):
            font2c.bake_builtin_5x7(0x41, 0x42, "123bad")
        san = font2c._emit_font_header("evil*/comment", 8, [0x41], 8, 6, "g_s", [0], [0, 1], [6])
        self.assertNotIn("evil*/comment", san)
        self.assertIn("evil* /comment", san)

    def test_4bpp_and_unicode_subset_cli(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            out_h = pathlib.Path(td) / "cjk_a4.h"
            charset_txt = pathlib.Path(td) / "chars.txt"
            charset_txt.write_text("世界", encoding="utf-8")
            subprocess.check_call(
                [
                    sys.executable,
                    str(TOOLS_DIR / "font2c.py"),
                    "--fallback-mono",
                    "--bpp",
                    "4",
                    "--range",
                    "0x41-0x42",
                    "--charset",
                    "你好",
                    "--charset-file",
                    str(charset_txt),
                    "--name",
                    "g_cjk_a4",
                    "--out",
                    str(out_h),
                ]
            )
            txt = out_h.read_text(encoding="utf-8")
            self.assertIn("#define G_CJK_A4_BPP   4", txt)
            self.assertIn("#define G_CJK_A4_COUNT 7", txt)  # '?', 'A', 'B', '世', '界', '你', '好'
            self.assertIn("g_cjk_a4_codepoints[]", txt)
            self.assertIn("0x3Fu,0x41u,0x42u,0x4E16u,0x4F60u,0x597Du,0x754Cu,", txt)
            self.assertIn("4u, 0u, 7u, g_cjk_a4_codepoints, (const uint32_t *)0", txt)

            # Verify PIL 4bpp nibbles when Pillow is available
            if font2c._have_pil():
                from PIL import Image, ImageDraw, ImageFont  # type: ignore

                class FakeFont:
                    def getmetrics(self):
                        return (4, 2)

                    def getlength(self, ch: str) -> float:
                        return 4.0

                    def getbbox(self, ch: str):
                        return (0, 0, 4, 6)

                # Smoke test 4bpp packing via real ImageFont if a system TTF exists
                ttf = pathlib.Path("/usr/share/fonts/liberation/LiberationSans-Regular.ttf")
                if ttf.exists():
                    pil_out = font2c.build(
                        str(ttf),
                        12,
                        0x41,
                        0x42,
                        "g_pil_a4",
                        128,
                        bpp=4,
                        codepoints=[ord("?"), ord("A"), 0x4E2D],
                        sparse=True,
                    )
                    self.assertIn("#define G_PIL_A4_BPP   4", pil_out)
                    self.assertIn("0x3Fu,0x41u,0x4E2Du,", pil_out)


class FootprintTests(unittest.TestCase):
    def test_parse_size_output_and_budgets(self) -> None:
        sample = (
            "   text\t   data\t    bss\t    dec\t    hex\tfilename\n"
            "   1200\t     16\t      4\t   1220\t    4c4\tegui_core.c.o (ex libegui_core.a)\n"
            "    800\t      4\t      0\t    804\t    324\tegui_draw.c.o (ex libegui_core.a)\n"
        )
        parsed = check_footprint.parse_size_output("libegui_core.a", sample)
        self.assertEqual(parsed.text, 2000)
        self.assertEqual(parsed.data, 20)
        self.assertEqual(parsed.bss, 4)
        self.assertEqual(parsed.total, 2024)
        self.assertEqual(parsed.members, 2)
        self.assertEqual(
            check_footprint.check_budgets([parsed], max_text=2000, max_bss=4), []
        )
        violations = check_footprint.check_budgets([parsed], max_text=1999, max_bss=2)
        self.assertEqual(len(violations), 2)

    def test_parse_empty_raises(self) -> None:
        with self.assertRaises(ValueError):
            check_footprint.parse_size_output("empty.a", "   text data bss dec hex filename\n")


class ManifestTests(unittest.TestCase):
    def test_versions_and_sources_in_sync(self) -> None:
        import json

        root = TOOLS_DIR.parent
        ver_h = (root / "include" / "egui" / "egui_version.h").read_text(encoding="utf-8")
        m_ver = re.search(r'#define\s+EGUI_VERSION_STR\s+"([^"]+)"', ver_h)
        self.assertIsNotNone(m_ver)
        version = m_ver.group(1)  # type: ignore[union-attr]

        cmake_txt = (root / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn(f"project(egui VERSION {version} ", cmake_txt)

        lib_json = json.loads((root / "library.json").read_text(encoding="utf-8"))
        self.assertEqual(lib_json["version"], version)
        src_filter = lib_json["build"]["srcFilter"]
        self.assertIn("-<font/egui_font_ft.c>", src_filter)

        sources_cmake = (root / "cmake" / "egui_sources.cmake").read_text(encoding="utf-8")
        common_srcs = set(re.findall(r"src/[^\s\)]+\.c", sources_cmake))
        self.assertIn("src/font/egui_font_ft.c", common_srcs)
        mcu_srcs = sorted(p for p in common_srcs if p != "src/font/egui_font_ft.c")
        self.assertGreater(len(mcu_srcs), 30)
        for p in mcu_srcs:
            rel = p[len("src/") :]
            matched = any(
                f == f"+<{rel}>" or (f.startswith("+<") and f.endswith("/*.c>") and rel.startswith(f[2:-4]))
                for f in src_filter
            )
            self.assertTrue(matched, f"library.json srcFilter missing {p}")

        idf_yml = (root / "idf_component.yml").read_text(encoding="utf-8")
        self.assertIn(f'version: "{version}"', idf_yml)

        zephyr_mod = (root / "zephyr" / "module.yml").read_text(encoding="utf-8")
        self.assertIn("name: egui", zephyr_mod)
        zephyr_cmake = (root / "zephyr" / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn("egui_sources.cmake", zephyr_cmake)


class Ui2cTests(unittest.TestCase):
    def test_compile_ui_with_css_and_escaping(self) -> None:
        css = """
        box.card { padding: 8px; }
        btn.primary { background-color: #1d4ed8; }
        """
        classes = css2c.extract_classes(css)
        xml = """
        <ui>
          <box id="panel" class="card">
            <label id="lbl-one" text="Line1&#10;&quot;Quoted&quot;" />
            <btn id="ok-btn" class="primary" on-click="handle-ok" tooltip="Confirm">OK</btn>
            <btn id="ok-2" class="primary" on-click="handle_ok" />
            <slider id="vol" min="-10" max="10" value="0" step="2" on-change="on_vol" />
          </box>
        </ui>
        """
        out = ui2c.compile_ui(xml, prefix="demo_ui", classes=classes)
        self.assertIn('#include "egui/egui.h"', out)
        self.assertNotIn("NULL)", out)
        self.assertIn("typedef struct demo_ui_ids {", out)
        self.assertIn("GuiIdx lbl_one;", out)
        self.assertIn("GuiIdx ok_btn;", out)
        self.assertEqual(out.count("void (*handle_ok)(GuiIdx node, void *user);"), 1)
        self.assertIn("void (*on_vol)(GuiIdx node, int16_t value, void *user);", out)
        self.assertIn('(GuiClassMask)0x0001u', out)
        self.assertIn('(GuiClassMask)0x0002u', out)
        self.assertIn('Line1\\n\\"Quoted\\"', out)
        self.assertIn("egui_set_range(ctx, n4, (int16_t)-10, (int16_t)10, (int16_t)0, (int16_t)2)", out)

    def test_desktop_32bit_class_mask_and_cli(self) -> None:
        css = "\n".join(f".c{i} {{ gap: 1px; }}" for i in range(20))
        with tempfile.TemporaryDirectory() as td:
            td_p = pathlib.Path(td)
            css_p = td_p / "d.css"
            ui_p = td_p / "d.ui"
            out_h = td_p / "d_ui.h"
            css_p.write_text(css, encoding="utf-8")
            ui_p.write_text('<box id="root" class="c19"><custom id="ext" /></box>', encoding="utf-8")
            subprocess.check_call(
                [
                    sys.executable,
                    str(TOOLS_DIR / "ui2c.py"),
                    "--desktop",
                    "--css",
                    str(css_p),
                    "--prefix",
                    "desk_ui",
                    "--out",
                    str(out_h),
                    str(ui_p),
                ]
            )
            txt = out_h.read_text(encoding="utf-8")
            self.assertEqual(txt.count("GuiIdx root;"), 1)
            self.assertIn("GuiIdx ext;", txt)
            self.assertIn("TAG_CUSTOM", txt)
            self.assertIn("0x00080000u", txt)
            self.assertIn("uint8_t _unused;", txt)

    def test_error_rejections(self) -> None:
        classes = css2c.extract_classes(".known { gap: 2px; }")
        bad_cases = [
            "<box><unknown /></box>",
            '<box bogus="1" />',
            '<box class="missing" />',
            '<box><btn id="a" /><btn id="a" /></box>',
            '<box><btn on-click="cb" /><slider on-change="cb" /></box>',
            '<box><btn id="root" /></box>',
            '<box width="100" />',
            '<box height="50" />',
            '<box id="return" />',
            "<box>",
        ]
        for xml in bad_cases:
            with self.assertRaises(ui2c.UiError):
                ui2c.compile_ui(xml, classes=classes)

        # Verify octal escape for control bytes and rollback goto fail
        esc = ui2c._c_escape("\x01A")
        self.assertEqual(esc, '"\\001A"')
        built = ui2c.compile_ui('<box id="p"><btn id="b" text="OK" /></box>', prefix="rb")
        self.assertIn("goto fail;", built)
        self.assertIn("egui_remove_node(ctx, n0);", built)


class AbiAuditTests(unittest.TestCase):
    def test_public_headers_pass_audit(self) -> None:
        self.assertEqual(check_abi.audit_headers(TOOLS_DIR.parent), [])

    def test_nm_symbol_parser_and_audit(self) -> None:
        sample = "\n".join(
            [
                "0000000000001000 T egui_init",
                "0000000000001020 T egui_render_frame",
                "0000000000000100 T _fini",
            ]
        )
        syms = check_abi.parse_nm_symbols(sample)
        self.assertEqual(syms, ["egui_init", "egui_render_frame"])
        self.assertEqual(check_abi.audit_nm_symbols(syms), [])

        bad_syms = check_abi.parse_nm_symbols(
            "0001 T egui__leak\n0002 T raw_helper\n"
        )
        errs = check_abi.audit_nm_symbols(bad_syms)
        self.assertEqual(len(errs), 2)


class BindingsTests(unittest.TestCase):
    def test_ui2c_escapes_c11_trigraphs(self) -> None:
        self.assertEqual(ui2c._c_escape("a??/b??(c"), r'"a?\?/b?\?(c"')

    def test_rust_and_zig_versions_and_sources_in_sync(self) -> None:
        root = TOOLS_DIR.parent
        ver_h = (root / "include" / "egui" / "egui_version.h").read_text(encoding="utf-8")
        m_ver = re.search(r'#define\s+EGUI_VERSION_STR\s+"([^"]+)"', ver_h)
        self.assertIsNotNone(m_ver)
        version = m_ver.group(1)  # type: ignore[union-attr]

        sources_cmake = (root / "cmake" / "egui_sources.cmake").read_text(encoding="utf-8")
        expected_mcu = sorted(
            p for p in re.findall(r"src/[^\s\)]+\.c", sources_cmake)
            if p != "src/font/egui_font_ft.c"
        )

        cargo_toml = (root / "bindings" / "rust" / "Cargo.toml").read_text(encoding="utf-8")
        self.assertIn(f'version = "{version}"', cargo_toml)
        rust_build = (root / "bindings" / "rust" / "build.rs").read_text(encoding="utf-8")
        rust_srcs = sorted(re.findall(r'"(src/[^"]+\.c)"', rust_build))
        self.assertEqual(rust_srcs, expected_mcu)

        zig_zon = (root / "bindings" / "zig" / "build.zig.zon").read_text(encoding="utf-8")
        self.assertIn(f'.version = "{version}"', zig_zon)
        zig_build = (root / "bindings" / "zig" / "build.zig").read_text(encoding="utf-8")
        zig_srcs = sorted(re.findall(r'"\.\./\.\./(src/[^"]+\.c)"', zig_build))
        self.assertEqual(zig_srcs, expected_mcu)

        zig_src = (root / "bindings" / "zig" / "src" / "egui.zig").read_text(encoding="utf-8")
        self.assertIn('@cInclude("egui/egui.h")', zig_src)
        self.assertIn("egui_abi_fingerprint", zig_src)


if __name__ == "__main__":
    unittest.main()

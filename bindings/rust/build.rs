use std::env;
use std::path::PathBuf;
use std::process::Command;

const EGUI_MCU_SRCS: &[&str] = &[
    "src/core/egui_core.c",
    "src/core/egui_utf8.c",
    "src/core/egui_range_api.c",
    "src/core/egui_input_hit.c",
    "src/core/egui_input_pointer.c",
    "src/core/egui_input_touch.c",
    "src/core/egui_input_focus.c",
    "src/core/egui_input_key.c",
    "src/core/egui_input_edit.c",
    "src/core/egui_input_scroll.c",
    "src/core/egui_anim.c",
    "src/core/egui_style.c",
    "src/core/egui_layout.c",
    "src/core/egui_primitives.c",
    "src/core/egui_vector.c",
    "src/core/egui_draw.c",
    "src/font/egui_font.c",
    "src/async/egui_async.c",
    "src/overlay/egui_menu.c",
    "src/overlay/egui_overlays.c",
    "src/overlay/egui_overlay_paint.c",
    "src/overlay/egui_palette.c",
    "src/widgets/egui_accordion.c",
    "src/widgets/egui_arc_led.c",
    "src/widgets/egui_basic_paint.c",
    "src/widgets/egui_chart.c",
    "src/widgets/egui_combobox.c",
    "src/widgets/egui_colorpicker.c",
    "src/widgets/egui_custom.c",
    "src/widgets/egui_datepicker.c",
    "src/widgets/egui_docview.c",
    "src/widgets/egui_docview_blocks.c",
    "src/widgets/egui_docview_input.c",
    "src/widgets/egui_docview_md.c",
    "src/widgets/egui_form_paint.c",
    "src/widgets/egui_gauge.c",
    "src/widgets/egui_gridview.c",
    "src/widgets/egui_keyboard.c",
    "src/widgets/egui_list.c",
    "src/widgets/egui_nav_widgets.c",
    "src/widgets/egui_pageview.c",
    "src/widgets/egui_richtext.c",
    "src/widgets/egui_roller.c",
    "src/widgets/egui_splitter.c",
    "src/widgets/egui_tabs.c",
    "src/widgets/egui_textarea.c",
    "src/widgets/egui_tree.c",
];

fn emit_header_rerun_hints(dir: &std::path::Path) {
    if let Ok(entries) = std::fs::read_dir(dir) {
        for entry in entries.flatten() {
            let path = entry.path();
            if path.is_dir() {
                emit_header_rerun_hints(&path);
            } else if path.extension().and_then(|e| e.to_str()) == Some("h") {
                println!("cargo:rerun-if-changed={}", path.display());
            }
        }
    }
}

fn main() {
    let manifest_dir = PathBuf::from(env::var("CARGO_MANIFEST_DIR").unwrap());
    let repo_root = manifest_dir.join("../..");
    let out_dir = PathBuf::from(env::var("OUT_DIR").unwrap());
    let target_env = env::var("CARGO_CFG_TARGET_ENV").unwrap_or_default();
    let is_msvc = target_env == "msvc";
    let cc = env::var("CC").unwrap_or_else(|_| {
        if is_msvc {
            "cl.exe".to_string()
        } else {
            "cc".to_string()
        }
    });
    let ar = env::var("AR").unwrap_or_else(|_| {
        if is_msvc {
            "lib.exe".to_string()
        } else {
            "ar".to_string()
        }
    });
    let desktop = env::var_os("CARGO_FEATURE_DESKTOP").is_some();

    let inc_dir = repo_root.join("include");
    let src_dir = repo_root.join("src");
    let shim_src = manifest_dir.join("csrc/ffi_shim.c");

    emit_header_rerun_hints(&inc_dir);
    emit_header_rerun_hints(&src_dir);
    println!("cargo:rerun-if-changed={}", shim_src.display());

    let mut objs = Vec::with_capacity(EGUI_MCU_SRCS.len() + 1);
    let mut sources: Vec<PathBuf> = EGUI_MCU_SRCS.iter().map(|s| repo_root.join(s)).collect();
    sources.push(shim_src);

    for (idx, src) in sources.iter().enumerate() {
        println!("cargo:rerun-if-changed={}", src.display());
        let obj = out_dir.join(format!("egui_obj_{idx}.{}", if is_msvc { "obj" } else { "o" }));
        let mut cmd = Command::new(&cc);
        if is_msvc {
            cmd.arg("/nologo")
                .arg("/std:c11")
                .arg("/experimental:c11atomics")
                .arg("/O2")
                .arg("/c")
                .arg(src)
                .arg(format!("/Fo{}", obj.display()))
                .arg(format!("/I{}", inc_dir.display()))
                .arg(format!("/I{}", src_dir.display()))
                .arg(if desktop { "/DEGUI_DESKTOP=1" } else { "/DEGUI_DESKTOP=0" });
            if desktop {
                cmd.arg("/DEGUI_USE_FREETYPE=0");
            }
        } else {
            cmd.arg("-std=c11")
                .arg("-O2")
                .arg("-c")
                .arg(src)
                .arg("-o")
                .arg(&obj)
                .arg("-I")
                .arg(&inc_dir)
                .arg("-I")
                .arg(&src_dir)
                .arg(if desktop { "-DEGUI_DESKTOP=1" } else { "-DEGUI_DESKTOP=0" });
            if desktop {
                cmd.arg("-DEGUI_USE_FREETYPE=0");
            }
        }
        let status = cmd.status().expect("failed to invoke C compiler");
        assert!(status.success(), "C compilation failed for {}", src.display());
        objs.push(obj);
    }

    let archive = out_dir.join(if is_msvc { "egui_core.lib" } else { "libegui_core.a" });
    if archive.exists() {
        let _ = std::fs::remove_file(&archive);
    }
    let mut ar_cmd = Command::new(&ar);
    if is_msvc {
        ar_cmd
            .arg("/nologo")
            .arg(format!("/OUT:{}", archive.display()))
            .args(&objs);
    } else {
        ar_cmd.arg("rcs").arg(&archive).args(&objs);
    }
    let status = ar_cmd.status().expect("failed to invoke archiver");
    assert!(status.success(), "archiver failed to create {}", archive.display());

    println!("cargo:rustc-link-search=native={}", out_dir.display());
    println!("cargo:rustc-link-lib=static=egui_core");
}

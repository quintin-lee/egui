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

fn main() {
    let manifest_dir = PathBuf::from(env::var("CARGO_MANIFEST_DIR").unwrap());
    let repo_root = manifest_dir.join("../..");
    let out_dir = PathBuf::from(env::var("OUT_DIR").unwrap());
    let cc = env::var("CC").unwrap_or_else(|_| "cc".to_string());
    let ar = env::var("AR").unwrap_or_else(|_| "ar".to_string());
    let desktop = env::var_os("CARGO_FEATURE_DESKTOP").is_some();

    let inc_dir = repo_root.join("include");
    let src_dir = repo_root.join("src");
    let shim_src = manifest_dir.join("csrc/ffi_shim.c");

    println!("cargo:rerun-if-changed={}", inc_dir.display());
    println!("cargo:rerun-if-changed={}", shim_src.display());

    let mut objs = Vec::with_capacity(EGUI_MCU_SRCS.len() + 1);
    let mut sources: Vec<PathBuf> = EGUI_MCU_SRCS.iter().map(|s| repo_root.join(s)).collect();
    sources.push(shim_src);

    for (idx, src) in sources.iter().enumerate() {
        println!("cargo:rerun-if-changed={}", src.display());
        let obj = out_dir.join(format!("egui_obj_{idx}.o"));
        let mut cmd = Command::new(&cc);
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
        let status = cmd.status().expect("failed to invoke C compiler");
        assert!(status.success(), "C compilation failed for {}", src.display());
        objs.push(obj);
    }

    let archive = out_dir.join("libegui_core.a");
    if archive.exists() {
        let _ = std::fs::remove_file(&archive);
    }
    let mut ar_cmd = Command::new(&ar);
    ar_cmd.arg("rcs").arg(&archive).args(&objs);
    let status = ar_cmd.status().expect("failed to invoke archiver");
    assert!(status.success(), "ar failed to create libegui_core.a");

    println!("cargo:rustc-link-search=native={}", out_dir.display());
    println!("cargo:rustc-link-lib=static=egui_core");
}

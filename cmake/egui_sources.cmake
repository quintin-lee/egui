# eGUI translation units grouped by subsystem.

set(EGUI_CORE_SRCS
  src/core/egui_core.c
  src/core/egui_utf8.c
  src/core/egui_range_api.c
  src/core/egui_input_hit.c
  src/core/egui_input_pointer.c
  src/core/egui_input_touch.c
  src/core/egui_input_focus.c
  src/core/egui_input_key.c
  src/core/egui_input_edit.c
  src/core/egui_input_scroll.c
  src/core/egui_anim.c
  src/core/egui_style.c
  src/core/egui_layout.c
  src/core/egui_primitives.c
  src/core/egui_vector.c
  src/core/egui_draw.c)

set(EGUI_FONT_SRCS
  src/font/egui_font.c)

set(EGUI_ASYNC_SRCS
  src/async/egui_async.c)

set(EGUI_OVERLAY_SRCS
  src/overlay/egui_menu.c
  src/overlay/egui_overlays.c
  src/overlay/egui_overlay_paint.c
  src/overlay/egui_palette.c)

set(EGUI_WIDGET_SRCS
  src/widgets/egui_accordion.c
  src/widgets/egui_arc_led.c
  src/widgets/egui_basic_paint.c
  src/widgets/egui_chart.c
  src/widgets/egui_combobox.c
  src/widgets/egui_colorpicker.c
  src/widgets/egui_custom.c
  src/widgets/egui_datepicker.c
  src/widgets/egui_docview.c
  src/widgets/egui_docview_blocks.c
  src/widgets/egui_docview_input.c
  src/widgets/egui_docview_md.c
  src/widgets/egui_form_paint.c
  src/widgets/egui_gauge.c
  src/widgets/egui_gridview.c
  src/widgets/egui_keyboard.c
  src/widgets/egui_list.c
  src/widgets/egui_nav_widgets.c
  src/widgets/egui_pageview.c
  src/widgets/egui_richtext.c
  src/widgets/egui_roller.c
  src/widgets/egui_splitter.c
  src/widgets/egui_tabs.c
  src/widgets/egui_textarea.c
  src/widgets/egui_tree.c)

set(EGUI_COMMON_SRCS
  ${EGUI_CORE_SRCS}
  ${EGUI_FONT_SRCS}
  ${EGUI_ASYNC_SRCS}
  ${EGUI_OVERLAY_SRCS}
  ${EGUI_WIDGET_SRCS})

set(EGUI_FREETYPE_SRCS
  src/font/egui_font_ft.c)

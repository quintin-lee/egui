/*
 * egui_input_key.c - WidgetKeyHandler-based keyboard dispatch.
 */
#include "core/egui_internal.h"

/* ------------------------- keyboard input ------------------------- */

typedef void (*WidgetKeyFn)(GuiCtx *ctx, GuiIdx idx, GuiKey key, bool pressed);

#if EGUI_DESKTOP
/**
 * Scroll the nearest scrollable ancestor of `focused_node` (or the root's first scrollable
 * container) by 3/4 of its viewport height in response to `PageUp`/`PageDown`.
 */
static void desktop_page_scroll(GuiCtx *ctx, GuiKey key)
{
    GuiIdx sc = EGUI_NULL_IDX;
    for (GuiIdx cur = ctx->focused_node; cur != EGUI_NULL_IDX && egui__node_alive(ctx, cur);
         cur = ctx->nodes[cur].parent) {
        CssComputed cst;
        egui_resolve_style(ctx, &ctx->nodes[cur], &cst);
        if (cst.overflow == OVERFLOW_SCROLL || cst.overflow == OVERFLOW_AUTO) {
            sc = cur;
            break;
        }
        uint8_t t = ctx->nodes[cur].tag;
        if (t == TAG_MODAL || t == TAG_POPOVER || t == TAG_DRAWER) break;
    }
    if (sc == EGUI_NULL_IDX) {
        GuiIdx ov_root = ctx->root;
#if EGUI_USE_POPOVER_DRAWER
        if (egui_popover_is_open(ctx))
            ov_root = ctx->popover.node;
        else
#endif
            if (egui_modal_top(ctx) != EGUI_NULL_IDX)
            ov_root = egui_modal_top(ctx);
#if EGUI_USE_POPOVER_DRAWER
        else if (egui_drawer_is_open(ctx))
            ov_root = ctx->drawer.node;
#endif
        sc = egui__find_first_scrollable(ctx, ov_root);
    }
    if (sc != EGUI_NULL_IDX) {
        int16_t step = (int16_t)(ctx->nodes[sc].h * 3 / 4);
        if (step < 40) step = 40;
        egui__scroll_node_by(ctx, sc, 0, (key == EGUI_KEY_PAGE_DOWN) ? step : (int16_t)(-step));
    }
}
#endif

/**
 * Default Space/Enter activation handler for generic interactive nodes (buttons, checkboxes,
 * switches, radios): sets `ST_PRESSED` on key-down and fires toggle/on_click on key-up.
 */
static void key_default_activate(GuiCtx *ctx, GuiIdx f, GuiKey key, bool pressed)
{
    if (key != EGUI_KEY_ENTER && key != EGUI_KEY_SPACE) return;
    if (pressed) {
        if (!(ctx->nodes[f].state & ST_PRESSED)) {
            egui__set_node_state_bit(ctx, f, ST_PRESSED, true);
        }
    } else if ((ctx->nodes[f].state & ST_PRESSED) && ctx->pressed_node != f) {
        egui__set_node_state_bit(ctx, f, ST_PRESSED, false);
        egui__activate_toggle_or_radio(ctx, f);
        if (egui__node_alive(ctx, f) && ctx->nodes[f].on_click) {
            ctx->nodes[f].on_click(f, ctx->user_data);
        }
    }
}

/**
 * Keyboard handler for sliders and spinboxes: arrows step by 1x `step`, PageUp/Down step by 5x,
 * Home/End jump to bounds, and Enter/Space toggles the active thumb on dual-thumb sliders.
 */
static void key_range(GuiCtx *ctx, GuiIdx f, GuiKey key, bool pressed)
{
    if (!pressed) return;
    GuiRangeSlot *rs = egui__ensure_range_slot(ctx, f);
    if (!rs) return;
    if (rs->dual && ctx->nodes[f].tag == TAG_SLIDER &&
        (key == EGUI_KEY_ENTER || key == EGUI_KEY_SPACE)) {
        rs->active_thumb ^= 1u;
        egui_invalidate_node(ctx, f);
        return;
    }
    int32_t base = (rs->dual && ctx->nodes[f].tag == TAG_SLIDER && rs->active_thumb == 1u)
                       ? rs->high_value
                       : rs->value;
    int32_t d = 0;
    if (key == EGUI_KEY_LEFT || key == EGUI_KEY_DOWN)
        d = -(int32_t)rs->step;
    else if (key == EGUI_KEY_RIGHT || key == EGUI_KEY_UP)
        d = (int32_t)rs->step;
    else if (key == EGUI_KEY_PAGE_DOWN)
        d = -(int32_t)rs->step * 5;
    else if (key == EGUI_KEY_PAGE_UP)
        d = (int32_t)rs->step * 5;
    else if (key == EGUI_KEY_HOME) {
        egui__slider_apply_value(ctx, f, rs, rs->min_val);
        return;
    } else if (key == EGUI_KEY_END) {
        egui__slider_apply_value(ctx, f, rs, rs->max_val);
        return;
    }
    if (d != 0) egui__slider_apply_value(ctx, f, rs, base + d);
}

#if EGUI_USE_TABS
/** Keyboard navigation across tabs using Left/Right/Up/Down/Home/End. */
static void key_tabs(GuiCtx *ctx, GuiIdx f, GuiKey key, bool pressed)
{
    if (!pressed) return;
    GuiTabsSlot *ts = egui__tabs_find_slot(ctx, f);
    if (!ts || ts->count == 0) return;
    if (key == EGUI_KEY_LEFT || key == EGUI_KEY_UP) {
        uint16_t prev = (ts->active > 0) ? (uint16_t)(ts->active - 1) : 0;
        egui__tabs_commit_active(ctx, f, prev);
    } else if (key == EGUI_KEY_RIGHT || key == EGUI_KEY_DOWN) {
        uint16_t next = (uint16_t)(ts->active + 1);
        if (next >= ts->count) next = (uint16_t)(ts->count - 1);
        egui__tabs_commit_active(ctx, f, next);
    } else if (key == EGUI_KEY_HOME) {
        egui__tabs_commit_active(ctx, f, 0);
    } else if (key == EGUI_KEY_END) {
        egui__tabs_commit_active(ctx, f, (uint16_t)(ts->count - 1));
    }
}
#endif

#if EGUI_USE_LIST
/**
 * Keyboard navigation and row activation (`Up`/`Down`/`PageUp`/`PageDown`/`Home`/`End`/`Enter`/
 * `Space`) for virtualized `TAG_LIST` widgets.
 */
static void key_list(GuiCtx *ctx, GuiIdx f, GuiKey key, bool pressed)
{
    if (!pressed) return;
    GuiListSlot *ls = egui__list_find_slot(ctx, f);
    if (!ls || ls->row_count == 0u) return;
    if (key == EGUI_KEY_SPACE && ls->multi_select) {
        if (ls->selected_row >= 0 && (uint32_t)ls->selected_row < ls->row_count) {
            egui__list_toggle_multi(ls, (uint32_t)ls->selected_row);
            egui_invalidate_node(ctx, f);
        }
        return;
    }
    if (key == EGUI_KEY_ENTER || key == EGUI_KEY_SPACE) {
        if (ls->selected_row >= 0 && (uint32_t)ls->selected_row < ls->row_count &&
            ls->on_activate) {
            ls->on_activate(f, (uint32_t)ls->selected_row, ctx->user_data);
        }
        return;
    }
    GuiRect body;
    int32_t max_s = 0;
    int32_t page = 5;
    if (egui_list_viewport(ctx, f, &body, &max_s) && ls->row_height > 0) {
        page = (int32_t)(body.y2 - body.y1 + 1) / ls->row_height;
        if (page < 1) page = 1;
    }
    int32_t cur = ls->selected_row;
    int32_t last = (ls->row_count - 1u > 0x7FFFFFFFu) ? 0x7FFFFFFF : (int32_t)(ls->row_count - 1u);
    int32_t next;
    if (key == EGUI_KEY_UP)
        next = (cur < 0) ? 0 : (cur > 0 ? cur - 1 : 0);
    else if (key == EGUI_KEY_DOWN)
        next = (cur < 0) ? 0 : (cur < last ? cur + 1 : last);
    else if (key == EGUI_KEY_PAGE_UP)
        next = (cur < 0) ? 0 : (cur > page ? cur - page : 0);
    else if (key == EGUI_KEY_PAGE_DOWN)
        next = (cur < 0) ? 0 : ((last - cur >= page) ? (cur + page) : last);
    else if (key == EGUI_KEY_HOME)
        next = 0;
    else if (key == EGUI_KEY_END)
        next = last;
    else
        return;
    egui__list_commit_select(ctx, f, ls, next);
    if (next >= 0) egui_list_scroll_to_row(ctx, f, (uint32_t)next);
}
#endif

/**
 * Keyboard handler for `TAG_SELECT`: opens/commits popup on Enter/Space and moves highlight
 * within the popup (or cycles selection when closed on Up/Down).
 */
static void key_select(GuiCtx *ctx, GuiIdx f, GuiKey key, bool pressed)
{
    if (!pressed) return;
    GuiSelectSlot *ss = egui__find_select_slot(ctx, f);
    if (!ss || ss->count == 0) return;
    if (key == EGUI_KEY_ENTER || key == EGUI_KEY_SPACE) {
        if (ctx->open_select == f) {
            uint16_t pick =
                (ctx->select_hover_item >= 0 && (uint16_t)ctx->select_hover_item < ss->count)
                    ? (uint16_t)ctx->select_hover_item
                    : ss->selected;
            egui__commit_select_index(ctx, f, pick);
        } else {
            egui__open_select_popup(ctx, f);
        }
        return;
    }
    if (key == EGUI_KEY_UP || key == EGUI_KEY_DOWN || key == EGUI_KEY_PAGE_UP ||
        key == EGUI_KEY_PAGE_DOWN || key == EGUI_KEY_HOME || key == EGUI_KEY_END) {
        if (ctx->open_select == f) {
            int32_t cur =
                ctx->select_hover_item >= 0 ? ctx->select_hover_item : (int32_t)ss->selected;
            if (key == EGUI_KEY_HOME)
                cur = 0;
            else if (key == EGUI_KEY_END)
                cur = (int32_t)ss->count - 1;
            else if (key == EGUI_KEY_PAGE_UP)
                cur -= (int32_t)EGUI_SELECT_MAX_VISIBLE;
            else if (key == EGUI_KEY_PAGE_DOWN)
                cur += (int32_t)EGUI_SELECT_MAX_VISIBLE;
            else
                cur += (key == EGUI_KEY_DOWN) ? 1 : -1;
            if (cur < 0) cur = 0;
            if (cur >= (int32_t)ss->count) cur = (int32_t)ss->count - 1;
            uint16_t old_sc = ctx->select_scroll;
            egui__select_ensure_visible(ctx, f, (uint16_t)cur);
            if (cur != ctx->select_hover_item || ctx->select_scroll != old_sc) {
                ctx->select_hover_item = (int16_t)cur;
                GuiRect pr;
                if (egui_select_popup_rect(ctx, f, &pr, (int16_t *)0)) egui_invalidate(ctx, pr);
            }
        } else if (key == EGUI_KEY_UP || key == EGUI_KEY_DOWN) {
            int32_t step = (key == EGUI_KEY_DOWN) ? 1 : -1;
            int32_t next = (int32_t)ss->selected + step;
            if (next < 0) next = 0;
            if (next >= (int32_t)ss->count) next = (int32_t)ss->count - 1;
            egui__commit_select_index(ctx, f, (uint16_t)next);
        }
    }
}

/**
 * Keyboard handler for single-line `TAG_INPUT`: editing keys, UTF-8 caret movement, selection,
 * clipboard (Desktop), undo/redo (Ctrl+Z/Y), and `on_submit` on Enter.
 */
static void key_input(GuiCtx *ctx, GuiIdx f, GuiKey key, bool pressed)
{
    if (!pressed) return;
#if EGUI_DESKTOP
    if (key == EGUI_KEY_PAGE_UP || key == EGUI_KEY_PAGE_DOWN) {
        desktop_page_scroll(ctx, key);
        return;
    }
#endif
    GuiInputSlot *slot = egui__get_input_slot(ctx, f);
    if (!slot) return;
    bool ro = (slot->flags & EGUI_INPUT_READONLY) != 0u;
    bool shift = (ctx->key_mods & EGUI_MOD_SHIFT) != 0u;
    bool ctrl = (ctx->key_mods & EGUI_MOD_CTRL) != 0u;
    bool changed = false;
    switch (key) {
    case EGUI_KEY_BACKSPACE: {
#if EGUI_DESKTOP
        egui__ime_clear(ctx);
#endif
        if (ro) return;
        uint16_t orig_c = slot->caret;
        uint16_t orig_a = slot->sel_anchor;
        uint16_t del_a = 0u, del_b = 0u;
        if (orig_c != orig_a) {
            del_a = (orig_c < orig_a) ? orig_c : orig_a;
            del_b = (orig_c > orig_a) ? orig_c : orig_a;
        } else if (orig_c > 0u) {
            del_a = ctrl ? egui__utf8_word_prev(slot->buf, slot->len, orig_c)
                         : egui__utf8_prev(slot->buf, orig_c);
            del_b = orig_c;
        }
        if (del_a < del_b) {
            egui__input_history_begin(ctx, f, slot, del_a, (uint16_t)(del_b - del_a), 0u, orig_c,
                                      orig_a, del_a);
            egui__slot_delete_range(slot, del_a, del_b);
            changed = true;
        }
        break;
    }
    case EGUI_KEY_DELETE: {
#if EGUI_DESKTOP
        egui__ime_clear(ctx);
#endif
        if (ro) return;
        uint16_t orig_c = slot->caret;
        uint16_t orig_a = slot->sel_anchor;
        uint16_t del_a = 0u, del_b = 0u;
        if (orig_c != orig_a) {
            del_a = (orig_c < orig_a) ? orig_c : orig_a;
            del_b = (orig_c > orig_a) ? orig_c : orig_a;
        } else if (orig_c < slot->len) {
            del_a = orig_c;
            del_b = ctrl ? egui__utf8_word_next(slot->buf, slot->len, orig_c)
                         : egui__utf8_next(slot->buf, slot->len, orig_c);
        }
        if (del_a < del_b) {
            egui__input_history_begin(ctx, f, slot, del_a, (uint16_t)(del_b - del_a), 0u, orig_c,
                                      orig_a, del_a);
            egui__slot_delete_range(slot, del_a, del_b);
            changed = true;
        }
        break;
    }
    case EGUI_KEY_LEFT:
#if EGUI_DESKTOP
        egui__ime_clear(ctx);
#endif
        if (ctrl) {
            slot->caret = egui__utf8_word_prev(slot->buf, slot->len, slot->caret);
            if (!shift) slot->sel_anchor = slot->caret;
        } else if (shift) {
            if (slot->caret > 0) slot->caret = egui__utf8_prev(slot->buf, slot->caret);
        } else {
            if (slot->caret != slot->sel_anchor) {
                slot->caret = (slot->caret < slot->sel_anchor) ? slot->caret : slot->sel_anchor;
            } else if (slot->caret > 0) {
                slot->caret = egui__utf8_prev(slot->buf, slot->caret);
            }
            slot->sel_anchor = slot->caret;
        }
        break;
    case EGUI_KEY_RIGHT:
#if EGUI_DESKTOP
        egui__ime_clear(ctx);
#endif
        if (ctrl) {
            slot->caret = egui__utf8_word_next(slot->buf, slot->len, slot->caret);
            if (!shift) slot->sel_anchor = slot->caret;
        } else if (shift) {
            if (slot->caret < slot->len)
                slot->caret = egui__utf8_next(slot->buf, slot->len, slot->caret);
        } else {
            if (slot->caret != slot->sel_anchor) {
                slot->caret = (slot->caret > slot->sel_anchor) ? slot->caret : slot->sel_anchor;
            } else if (slot->caret < slot->len) {
                slot->caret = egui__utf8_next(slot->buf, slot->len, slot->caret);
            }
            slot->sel_anchor = slot->caret;
        }
        break;
    case EGUI_KEY_HOME:
#if EGUI_DESKTOP
        egui__ime_clear(ctx);
#endif
        slot->caret = 0;
        if (!shift) slot->sel_anchor = 0;
        break;
    case EGUI_KEY_END:
#if EGUI_DESKTOP
        egui__ime_clear(ctx);
#endif
        slot->caret = slot->len;
        if (!shift) slot->sel_anchor = slot->len;
        break;
    case EGUI_KEY_SELECT_ALL:
#if EGUI_DESKTOP
        egui__ime_clear(ctx);
#endif
        slot->sel_anchor = 0;
        slot->caret = slot->len;
        break;
    case EGUI_KEY_UNDO:
        (void)egui_input_undo(ctx, f);
        return;
    case EGUI_KEY_REDO:
        (void)egui_input_redo(ctx, f);
        return;
    case EGUI_KEY_ENTER:
#if EGUI_DESKTOP
        egui__ime_clear(ctx);
#endif
        if (slot->on_submit) slot->on_submit(f, slot->buf, ctx->user_data);
        return;
    default:
        return;
    }
    egui__input_sync_scroll(ctx, &ctx->nodes[f], slot);
    egui_invalidate_node(ctx, f);
    if (changed && slot->on_change) slot->on_change(f, slot->buf, ctx->user_data);
}

#if EGUI_USE_TEXTAREA
/** Keyboard handler for multi-line `TAG_TEXTAREA`. */
static void key_textarea(GuiCtx *ctx, GuiIdx f, GuiKey key, bool pressed)
{
    if (!pressed) return;
    egui__textarea_key(ctx, f, key);
}
#endif

#if EGUI_USE_RICHTEXT
/** Keyboard handler for `TAG_RICHTEXT`; falls back to generic activation if unhandled. */
static void key_richtext(GuiCtx *ctx, GuiIdx f, GuiKey key, bool pressed)
{
#if EGUI_DESKTOP
    if (pressed && (key == EGUI_KEY_PAGE_UP || key == EGUI_KEY_PAGE_DOWN)) {
        desktop_page_scroll(ctx, key);
        return;
    }
#endif
    if (pressed && egui__richtext_key(ctx, f, key)) return;
    key_default_activate(ctx, f, key, pressed);
}
#endif

#if EGUI_USE_DOCVIEW
/** Keyboard handler for `TAG_DOCVIEW`; falls back to generic activation if unhandled. */
static void key_docview(GuiCtx *ctx, GuiIdx f, GuiKey key, bool pressed)
{
    if (pressed && egui__docview_key(ctx, f, key)) return;
#if EGUI_DESKTOP
    if (pressed && (key == EGUI_KEY_PAGE_UP || key == EGUI_KEY_PAGE_DOWN)) {
        desktop_page_scroll(ctx, key);
        return;
    }
#endif
    key_default_activate(ctx, f, key, pressed);
}
#endif

#if EGUI_USE_CUSTOM_WIDGETS
/** Keyboard handler forwarding key press/release to `TAG_CUSTOM` ops->on_key callback. */
static void key_custom(GuiCtx *ctx, GuiIdx f, GuiKey key, bool pressed)
{
    if (egui__custom_key(ctx, f, key, pressed)) return;
    key_default_activate(ctx, f, key, pressed);
}
#endif

#define EGUI_WRAP_KEY(name, fn)                                             \
    static void key_##name(GuiCtx *ctx, GuiIdx f, GuiKey key, bool pressed) \
    {                                                                       \
        if (pressed) fn(ctx, f, key);                                       \
    }

#if EGUI_USE_ACCORDION
EGUI_WRAP_KEY(accordion, egui__accordion_key)
#endif
#if EGUI_USE_TREE
EGUI_WRAP_KEY(tree, egui__tree_key)
#endif
#if EGUI_USE_ROLLER
EGUI_WRAP_KEY(roller, egui__roller_key)
#endif
#if EGUI_USE_PAGEVIEW
EGUI_WRAP_KEY(pageview, egui__pageview_key)
#endif
#if EGUI_USE_ARC_LED
EGUI_WRAP_KEY(arc, egui__arc_key)
#endif
#if EGUI_USE_CHART
EGUI_WRAP_KEY(chart, egui__chart_key)
#endif
#if EGUI_USE_COMBOBOX
EGUI_WRAP_KEY(combobox, egui__combobox_key)
#endif
#if EGUI_USE_PICKERS
EGUI_WRAP_KEY(datepicker, egui__datepicker_key)
EGUI_WRAP_KEY(colorpicker, egui__colorpicker_key)
#endif
#if EGUI_USE_NAV
EGUI_WRAP_KEY(segmented, egui__segmented_key)
EGUI_WRAP_KEY(chip, egui__chip_key)
EGUI_WRAP_KEY(breadcrumb, egui__breadcrumb_key)
EGUI_WRAP_KEY(pagination, egui__pagination_key)
#endif
#if EGUI_USE_GRIDVIEW
EGUI_WRAP_KEY(gridview, egui__gridview_key)
#endif

static const WidgetKeyFn k_widget_key_handlers[TAG_CUSTOM + 1u] = {
    [TAG_SLIDER] = key_range,
    [TAG_SPINBOX] = key_range,
#if EGUI_USE_TABS
    [TAG_TABS] = key_tabs,
#endif
#if EGUI_USE_ACCORDION
    [TAG_ACCORDION] = key_accordion,
#endif
#if EGUI_USE_TREE
    [TAG_TREE] = key_tree,
#endif
#if EGUI_USE_ROLLER
    [TAG_ROLLER] = key_roller,
#endif
#if EGUI_USE_PAGEVIEW
    [TAG_PAGEVIEW] = key_pageview,
#endif
#if EGUI_USE_ARC_LED
    [TAG_ARC] = key_arc,
#endif
#if EGUI_USE_CHART
    [TAG_CHART] = key_chart,
#endif
#if EGUI_USE_COMBOBOX
    [TAG_COMBOBOX] = key_combobox,
#endif
#if EGUI_USE_PICKERS
    [TAG_DATEPICKER] = key_datepicker,
    [TAG_COLORPICKER] = key_colorpicker,
#endif
#if EGUI_USE_NAV
    [TAG_SEGMENTED] = key_segmented,
    [TAG_CHIP] = key_chip,
    [TAG_BREADCRUMB] = key_breadcrumb,
    [TAG_PAGINATION] = key_pagination,
#endif
#if EGUI_USE_GRIDVIEW
    [TAG_GRIDVIEW] = key_gridview,
#endif
#if EGUI_USE_LIST
    [TAG_LIST] = key_list,
#endif
    [TAG_SELECT] = key_select,
    [TAG_INPUT] = key_input,
#if EGUI_USE_TEXTAREA
    [TAG_TEXTAREA] = key_textarea,
#endif
#if EGUI_USE_RICHTEXT
    [TAG_RICHTEXT] = key_richtext,
#endif
#if EGUI_USE_DOCVIEW
    [TAG_DOCVIEW] = key_docview,
#endif
#if EGUI_USE_CUSTOM_WIDGETS
    [TAG_CUSTOM] = key_custom,
#endif
};

EGUI_STATIC_ASSERT(TAG_CUSTOM + 1u == TAG_COUNT, "TAG_CUSTOM must remain the last tag or update "
                                                 "k_widget_key_handlers");
EGUI_STATIC_ASSERT(sizeof(k_widget_key_handlers) / sizeof(k_widget_key_handlers[0]) == TAG_COUNT,
                   "k_widget_key_handlers size must match TAG_COUNT");

/** Look up the O(1) keyboard dispatch handler for `tag`, or NULL for default activation. */
static WidgetKeyFn find_widget_key_handler(uint8_t tag)
{
    return (tag <= TAG_CUSTOM) ? k_widget_key_handlers[tag] : (WidgetKeyFn)0;
}

#if EGUI_USE_MENU
/**
 * Navigate the open cascading menu tree with Up/Down/Home/End/Left/Right/Enter/Escape/Tab.
 */
static void dispatch_menu_key(GuiCtx *ctx, GuiKey key)
{
    uint8_t top = (uint8_t)(egui_menu_depth(ctx) - 1u);
    const GuiMenuItem *items = egui__menu_level_items(ctx, top);
    uint16_t cnt = egui__menu_level_count(ctx, top);
    int16_t *hp = egui__menu_level_hover_ptr(ctx, top);
    if (key == EGUI_KEY_DOWN) {
        egui__menu_step_hover_level(ctx, top, 1);
    } else if (key == EGUI_KEY_UP) {
        egui__menu_step_hover_level(ctx, top, -1);
    } else if (key == EGUI_KEY_HOME) {
        if (hp) *hp = -1;
        egui__menu_step_hover_level(ctx, top, 1);
    } else if (key == EGUI_KEY_END) {
        if (hp) *hp = (int16_t)cnt;
        egui__menu_step_hover_level(ctx, top, -1);
    } else if (key == EGUI_KEY_RIGHT) {
        int16_t hi = hp ? *hp : -1;
        if (items && hi >= 0 && (uint16_t)hi < cnt && items[hi].submenu &&
            items[hi].submenu_count > 0u && (uint8_t)(top + 1u) < EGUI_MENU_MAX_DEPTH) {
            egui__menu_open_sub(ctx, top, (uint16_t)hi);
            egui__menu_step_hover_level(ctx, (uint8_t)(top + 1u), 1);
        } else if (ctx->menu.owner_menubar != EGUI_NULL_IDX) {
            const GuiMenubarSlot *mb = egui__menubar_find_slot_c(ctx, ctx->menu.owner_menubar);
            if (mb && mb->count > 1u && ctx->menu.owner_bar_idx >= 0) {
                uint16_t nxt = (uint16_t)((ctx->menu.owner_bar_idx + 1) % (int16_t)mb->count);
                egui__menu_open_bar_item(ctx, ctx->menu.owner_menubar, nxt);
            }
        }
    } else if (key == EGUI_KEY_LEFT) {
        if (top > 0u) {
            egui__menu_close_from(ctx, top);
        } else if (ctx->menu.owner_menubar != EGUI_NULL_IDX) {
            const GuiMenubarSlot *mb = egui__menubar_find_slot_c(ctx, ctx->menu.owner_menubar);
            if (mb && mb->count > 1u && ctx->menu.owner_bar_idx >= 0) {
                uint16_t prv = (uint16_t)((ctx->menu.owner_bar_idx + (int16_t)mb->count - 1) %
                                          (int16_t)mb->count);
                egui__menu_open_bar_item(ctx, ctx->menu.owner_menubar, prv);
            }
        }
    } else if (key == EGUI_KEY_ENTER || key == EGUI_KEY_SPACE) {
        int16_t hi = hp ? *hp : -1;
        if (items && hi >= 0 && (uint16_t)hi < cnt && egui__menu_item_interactive(&items[hi])) {
            if (items[hi].submenu && items[hi].submenu_count > 0u &&
                (uint8_t)(top + 1u) < EGUI_MENU_MAX_DEPTH) {
                egui__menu_open_sub(ctx, top, (uint16_t)hi);
                egui__menu_step_hover_level(ctx, (uint8_t)(top + 1u), 1);
            } else {
                egui__menu_dispatch_pick(ctx, top, (uint16_t)hi);
            }
        }
    } else if (key == EGUI_KEY_TAB || key == EGUI_KEY_ESCAPE) {
        egui_menu_close(ctx);
    }
}
#endif

/**
 * Handle a key press/release event via the overlay stack and the
 * WidgetKeyHandler vtable.
 */
static void dispatch_key_event(GuiCtx *ctx, GuiKey key, bool pressed)
{
    if (ctx->root == EGUI_NULL_IDX) return;
    if (egui__msgbox_key(ctx, key, pressed)) return;
#if EGUI_USE_OVERLAYS
    if (egui__cmdpalette_key(ctx, key, pressed)) return;
#endif
    if (pressed && ctx->on_shortcut && ctx->on_shortcut(key, ctx->key_mods, ctx->user_data)) {
        return;
    }
#if EGUI_USE_OVERLAYS
    if (egui__autocomplete_key(ctx, key, pressed)) return;
#endif
    if (key == EGUI_KEY_ESCAPE) {
        if (pressed) {
            if (egui_dnd_is_active(ctx)) egui_dnd_cancel(ctx);
#if EGUI_USE_MENU
            else if (egui_menu_is_open(ctx))
                egui_menu_close(ctx);
#endif
            else if (egui_has_open_popup(ctx))
                egui__close_all_popups(ctx);
#if EGUI_USE_POPOVER_DRAWER
            else if (egui_popover_is_open(ctx))
                egui_popover_close(ctx);
#endif
            else if (egui_modal_is_open(ctx))
                egui_modal_close(ctx);
#if EGUI_USE_POPOVER_DRAWER
            else if (egui_drawer_is_open(ctx))
                egui_drawer_close(ctx);
#endif
            else if (ctx->focused_node != EGUI_NULL_IDX &&
                     egui__is_focusable(ctx, ctx->focused_node) &&
                     (ctx->nodes[ctx->focused_node].tag == TAG_RICHTEXT ||
                      ctx->nodes[ctx->focused_node].tag == TAG_DOCVIEW)) {
                WidgetKeyFn esc_h = find_widget_key_handler(ctx->nodes[ctx->focused_node].tag);
                if (esc_h) esc_h(ctx, ctx->focused_node, key, pressed);
            }
        }
        return;
    }
#if EGUI_USE_MENU
    if (egui_menu_is_open(ctx)) {
        if (pressed) dispatch_menu_key(ctx, key);
        return;
    }
#endif
    if (key == EGUI_KEY_TAB) {
        if (pressed) {
            if (egui_has_open_popup(ctx)) egui__close_all_popups(ctx);
            egui_input_focus_next(ctx);
        }
        return;
    }
    if (key == EGUI_KEY_SHIFT_TAB) {
        if (pressed) {
            if (egui_has_open_popup(ctx)) egui__close_all_popups(ctx);
            egui_input_focus_prev(ctx);
        }
        return;
    }
    GuiIdx f = ctx->focused_node;
    if (f != EGUI_NULL_IDX && egui__is_focusable(ctx, f)) {
        WidgetKeyFn h = find_widget_key_handler(ctx->nodes[f].tag);
        if (h) {
            h(ctx, f, key, pressed);
            return;
        }
    }
#if EGUI_DESKTOP
    if (pressed && (key == EGUI_KEY_PAGE_UP || key == EGUI_KEY_PAGE_DOWN)) {
        desktop_page_scroll(ctx, key);
        return;
    }
#endif
    if (f != EGUI_NULL_IDX && egui__is_focusable(ctx, f)) {
        key_default_activate(ctx, f, key, pressed);
    }
}

/**
 * Dispatch a key press/release event with explicit modifier flags (`EGUI_MOD_*`), saving and
 * restoring `ctx->key_mods` around nested shortcut/callback dispatch.
 * @param ctx      Context.
 * @param key      Virtual key code (`GuiKey`).
 * @param mods     Modifier bitmask (`EGUI_MOD_SHIFT`, `EGUI_MOD_CTRL`, `EGUI_MOD_ALT`, etc.).
 * @param pressed  true for key-down, false for key-up.
 */
void egui_input_key_mod(GuiCtx *ctx, GuiKey key, uint8_t mods, bool pressed)
{
    if (!ctx || ctx->root == EGUI_NULL_IDX) return;
    uint8_t prev_mods = ctx->key_mods;
    ctx->key_mods = mods;
    dispatch_key_event(ctx, key, pressed);
    ctx->key_mods = prev_mods;
}

/**
 * Convenience key input entry point with `EGUI_MOD_NONE`.
 * @param ctx      Context.
 * @param key      Virtual key code.
 * @param pressed  true for key-down, false for key-up.
 */
void egui_input_key(GuiCtx *ctx, GuiKey key, bool pressed)
{
    egui_input_key_mod(ctx, key, EGUI_MOD_NONE, pressed);
}

/**
 * Return the active modifier mask observed during the current key dispatch.
 * @param ctx  Context.
 * @return     Active `EGUI_MOD_*` bitmask (`EGUI_MOD_NONE` if `ctx` is NULL).
 */
uint8_t egui_input_get_mods(const GuiCtx *ctx)
{
    return ctx ? ctx->key_mods : EGUI_MOD_NONE;
}

/**
 * Register a global pre-dispatch keyboard shortcut callback (runs before widget key routing).
 * @param ctx  Context.
 * @param cb   Shortcut callback returning true when it consumes the key, or NULL to clear.
 */
void egui_set_on_shortcut(GuiCtx *ctx, GuiShortcutFn cb)
{
    if (ctx) ctx->on_shortcut = cb;
}

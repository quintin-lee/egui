/*
 * egui_style.c - stack-only, allocation-free resolution of the AOT rule table.
 *
 * The compiler sorts rules by (specificity, source order) and packs that into
 * `escape`, so this routine only has to walk the table once, low to high, and
 * let later hits win. `escape` additionally lets the walk stop early: once the
 * specificity exceeds the best possible hit (no tag + fewer classes than the
 * node), no later rule can override.
 */
#include "core/egui_internal.h"

/**
 * Upper bound on the specificity that can ever match node `n`.
 *
 * `escape` packs (specificity << 8) | source_order. Specificity counts the
 * matched class bits plus pseudo-class state bits, shifted left by 4, plus 1
 * when a tag selector is present. A node whose class_mask/state fields carry
 * `classes + states` set bits can match at most that many selectors, so the
 * maximum possible specificity is ((classes + states) << 4) | 1. The caller
 * uses this to early-exit the sorted rule walk.
 *
 * @param n  The node being bounded; any valid GuiNode.
 * @return   Max `escape >> 8` value for this node; fits in uint16_t by
 *           construction (at most 32 classes + 32 states << 4 + 1).
 *
 * No side effects.
 */
static uint16_t upper_bound(const GuiNode *n)
{
    uint16_t count = 0;
    GuiClassMask m = n->class_mask;
    while (m) { /* count class bits */
        count += (uint16_t)(m & 1u);
        m >>= 1;
    }
    for (uint8_t s = n->state; s; s >>= 1)
        count += (uint16_t)(s & 1u); /* pseudo-classes */
    /* a match is worth at most (classes + states) << 4, plus 1 for the tag */
    return (uint16_t)(((uint32_t)count << 4) | 1u);
}

/**
 * Resolve all computed CSS properties for node `n` into `out`.
 *
 * Walks the AOT-sorted rule table once, low to high, letting later (higher
 * specificity, or equal specificity but later source order) rules override
 * earlier ones. The table is sorted so a single pass is sufficient; the
 * `escape` field enables an early exit when the remaining rules can no
 * longer beat the current match count.
 *
 * @param ctx   GUI context; provides the active sheet and node table.
 * @param n     The node to style.
 * @param out   Output computed style; fully overwritten on entry.
 *
 * Side effects: none (pure read of ctx->sheet and n, writes only *out).
 */
void egui__resolve_style_raw(const GuiCtx *ctx, const GuiNode *n, CssComputed *out)
{
    *out = (CssComputed){
        .bg_color = EGUI_COLOR_BLACK,
        .text_color = EGUI_COLOR_WHITE,
        .border_color = EGUI_COLOR_BLACK,
        .w = 0,
        .h = 0,
        .max_w = 0,
        .min_w = 0,
        .left = 0,
        .top = 0,
        .pad = 0,
        .pad_x = 0,
        .margin = 0,
        .margin_x = 0,
        .gap = 0,
        .radius = 0,
        .font_size = 0,
        .opacity_inv = 0u,
        .transition_cs = 0u,
        .justify = ALIGN_START,
        .align = ALIGN_START,
        .elevation = 0u,
        .flex_grow = 0u,
        .border_w = 0u,
        .w_unit = UNIT_AUTO,
        .h_unit = UNIT_AUTO,
        .max_w_unit = UNIT_AUTO,
        .min_w_unit = UNIT_AUTO,
        .flex_dir = FLEX_COL,
        .display = 0u,
        .position = POS_STATIC,
        .has_bg = 0u,
        .text_align = TEXT_ALIGN_AUTO,
        .overflow = OVERFLOW_VISIBLE,
        .cursor = EGUI_CURSOR_DEFAULT,
        .white_space = WHITE_SPACE_NOWRAP,
        .flex_wrap = FLEX_NOWRAP,
        .transition_mask = 0u,
    };

    const GuiStylesheet *s = ctx->sheet;
    if (!s || (s->rule_count > 0u && !s->rules)) {
        if (n->reserved & EGUI_NODE_HIDDEN) out->display = 1u;
        return;
    }
    const uint16_t limit = upper_bound(n);

    for (uint16_t i = 0; i < s->rule_count; i++) {
        const CssRule *r = &s->rules[i];

        /* early exit: sorted ascending, so every remaining rule can only
         * match with a specificity that cannot beat what we already have. */
        if ((uint16_t)(r->escape >> 8) > limit) break;

        /* deny obvious mismatches on the packed fields before the full test */
        if (r->tag && r->tag != n->tag) continue;
        if ((n->class_mask & r->class_mask) != r->class_mask) continue;
        if ((n->state & r->state_mask) != r->state_mask) continue;
        if (r->prop_count > 0u && !s->props) continue;

        for (uint8_t j = 0; j < r->prop_count; j++) {
            const CssProp *p = &s->props[r->prop_offset + j];
            switch ((CssPropId)p->id) {
#if EGUI_COLOR_DEPTH == 32
            case PROP_BG_COLOR:
                out->bg_color = p->v.u32;
                out->has_bg = 1u;
                break;
            case PROP_TEXT_COLOR:
                out->text_color = p->v.u32;
                break;
            case PROP_BORDER_COLOR:
                out->border_color = p->v.u32;
                break;
#else
            case PROP_BG_COLOR:
                out->bg_color = p->v.u16;
                out->has_bg = 1u;
                break;
            case PROP_TEXT_COLOR:
                out->text_color = p->v.u16;
                break;
            case PROP_BORDER_COLOR:
                out->border_color = p->v.u16;
                break;
#endif
            case PROP_WIDTH:
                out->w = p->v.i16;
                out->w_unit = (uint8_t)(p->unit & 3u);
                break;
            case PROP_HEIGHT:
                out->h = p->v.i16;
                out->h_unit = (uint8_t)(p->unit & 3u);
                break;
            case PROP_PAD: {
                uint8_t v = (uint8_t)(p->v.i16 < 0 ? 0 : (p->v.i16 > 255 ? 255 : p->v.i16));
                out->pad = v;
                out->pad_x = v;
                break;
            }
            case PROP_PAD_X:
                out->pad_x = (uint8_t)(p->v.i16 < 0 ? 0 : (p->v.i16 > 255 ? 255 : p->v.i16));
                break;
            case PROP_PAD_Y:
                out->pad = (uint8_t)(p->v.i16 < 0 ? 0 : (p->v.i16 > 255 ? 255 : p->v.i16));
                break;
            case PROP_MARGIN: {
                uint8_t v = (uint8_t)(p->v.i16 < 0 ? 0 : (p->v.i16 > 255 ? 255 : p->v.i16));
                out->margin = v;
                out->margin_x = v;
                break;
            }
            case PROP_MARGIN_X:
                out->margin_x = (uint8_t)(p->v.i16 < 0 ? 0 : (p->v.i16 > 255 ? 255 : p->v.i16));
                break;
            case PROP_MARGIN_Y:
                out->margin = (uint8_t)(p->v.i16 < 0 ? 0 : (p->v.i16 > 255 ? 255 : p->v.i16));
                break;
            case PROP_GAP:
                out->gap = (uint8_t)(p->v.i16 < 0 ? 0 : (p->v.i16 > 255 ? 255 : p->v.i16));
                break;
            case PROP_RADIUS:
                out->radius = (uint8_t)(p->v.i16 < 0 ? 0 : (p->v.i16 > 255 ? 255 : p->v.i16));
                break;
            case PROP_BORDER_W:
                out->border_w =
                    (uint8_t)(p->v.i16 > 15 ? 15 : (p->v.i16 < 0 ? 0 : p->v.i16)) & 0x0Fu;
                break;
            case PROP_FLEX_DIR:
                out->flex_dir = (uint8_t)(p->v.u16 & 1u);
                break;
            case PROP_JUSTIFY:
                out->justify = (uint8_t)(p->v.u16 & 7u);
                break;
            case PROP_ALIGN:
                out->align = (uint8_t)(p->v.u16 & 7u);
                break;
            case PROP_DISPLAY:
                out->display = (uint8_t)(p->v.u16 & 1u);
                break;
            case PROP_POSITION:
                out->position = (uint8_t)(p->v.u16 & 1u);
                break;
            case PROP_LEFT:
                out->left = p->v.i16;
                break;
            case PROP_TOP:
                out->top = p->v.i16;
                break;
            case PROP_TEXT_ALIGN:
                out->text_align = (uint8_t)(p->v.u16 & 3u);
                break;
            case PROP_FLEX_GROW:
                out->flex_grow =
                    (uint8_t)(p->v.i16 > 15 ? 15 : (p->v.i16 < 0 ? 0 : p->v.i16)) & 0x0Fu;
                break;
            case PROP_OVERFLOW:
                out->overflow = (uint8_t)(p->v.u16 & 3u);
                break;
            case PROP_FONT_SIZE: {
                uint8_t flags = (uint8_t)(out->font_size & (uint8_t)~EGUI_FONT_SIZE_MASK);
                uint8_t sz = (p->v.i16 < 0) ? 0u
                                            : (p->v.i16 > (int16_t)EGUI_FONT_SIZE_MASK
                                                   ? (uint8_t)EGUI_FONT_SIZE_MASK
                                                   : (uint8_t)p->v.i16);
                out->font_size = (uint8_t)(sz | flags);
                break;
            }
            case PROP_FONT_WEIGHT:
                if (p->v.u16)
                    out->font_size |= EGUI_FONT_BOLD;
                else
                    out->font_size &= (uint8_t)~EGUI_FONT_BOLD;
                break;
            case PROP_CURSOR:
                out->cursor = (uint8_t)(p->v.u16 & 7u);
                break;
            case PROP_WHITE_SPACE:
                out->white_space = (uint8_t)(p->v.u16 & 1u);
                break;
            case PROP_FLEX_WRAP:
                out->flex_wrap = (uint8_t)(p->v.u16 & 1u);
                break;
            case PROP_MAX_WIDTH:
                out->max_w = p->v.i16;
                out->max_w_unit = (uint8_t)(p->unit & 3u);
                break;
            case PROP_MIN_WIDTH:
                out->min_w = p->v.i16;
                out->min_w_unit = (uint8_t)(p->unit & 3u);
                break;
            case PROP_ELEVATION:
                out->elevation = (uint8_t)(p->v.i16 > 3 ? 3 : (p->v.i16 < 0 ? 0 : p->v.i16)) & 3u;
                break;
            case PROP_OPACITY: {
                int16_t ov = p->v.i16;
                if (ov < 0) ov = 0;
                if (ov > 255) ov = 255;
                out->opacity_inv = (uint8_t)(255 - ov);
                break;
            }
            case PROP_TRANSITION:
                out->transition_cs = (uint8_t)(p->v.u16 & 0xFFu);
                out->transition_mask = (uint8_t)((p->v.u16 >> 8) & 0x07u);
                break;
            default:
                break; /* unknown ids are ignored, never crash */
            }
        }
    }
    if (n->reserved & EGUI_NODE_HIDDEN) out->display = 1u;
}

/**
 * Resolve final computed CSS properties for `n`, overlaying any active time-based
 * transition values on top of `egui__resolve_style_raw()`.
 * @param ctx  Context holding stylesheet and active transitions (must not be NULL).
 * @param n    Node whose style is resolved (must not be NULL).
 * @param out  Output `CssComputed` struct, completely overwritten.
 */
void egui_resolve_style(const GuiCtx *ctx, const GuiNode *n, CssComputed *out)
{
    egui__resolve_style_raw(ctx, n, out);
#if EGUI_USE_TRANSITIONS
    if (ctx->trans_active_count > 0u) {
        egui__transition_apply(ctx, n, out);
    }
#endif
}

/**
 * Replace the active stylesheet and mark the full screen dirty.
 *
 * @param ctx    Context to update.
 * @param sheet  New stylesheet (may be NULL to clear styling).
 *
 * Side effects: sets ctx->sheet, sets ctx->relayout = true, and invalidates
 * the entire screen rect so the next paint re-runs layout and style.
 */
void egui_set_theme(GuiCtx *ctx, const GuiStylesheet *sheet)
{
    ctx->sheet = sheet;
    ctx->relayout = true;
    egui_invalidate(
        ctx, (GuiRect){0, 0, (int16_t)(ctx->hal.screen_w - 1), (int16_t)(ctx->hal.screen_h - 1)});
}

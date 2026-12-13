/*
 * egui_style.c - stack-only, allocation-free resolution of the AOT rule table.
 *
 * The compiler sorts rules by (specificity, source order) and packs that into
 * `escape`, so this routine only has to walk the table once, low to high, and
 * let later hits win. `escape` additionally lets the walk stop early: once the
 * specificity exceeds the best possible hit (no tag + fewer classes than the
 * node), no later rule can override.
 */
#include "egui.h"

static uint16_t upper_bound(const GuiNode *n)
{
    uint16_t count = 0;
    GuiClassMask m = n->class_mask;
    while (m) { /* count class bits */
        count += (uint16_t)(m & 1u);
        m >>= 1;
    }
    for (uint8_t s = n->state; s; s >>= 1) count += (uint16_t)(s & 1u); /* pseudo-classes */
    /* a match is worth at most (classes + states) << 4, plus 1 for the tag */
    return (uint16_t)(((uint32_t)count << 4) | 1u);
}

void egui_resolve_style(const GuiCtx *ctx, const GuiNode *n, CssComputed *out)
{
    *out = (CssComputed) {
        .bg_color = EGUI_COLOR_BLACK, .text_color = EGUI_COLOR_WHITE,
        .border_color = EGUI_COLOR_BLACK,
        .w = 0, .h = 0, .left = 0, .top = 0, .w_unit = UNIT_AUTO, .h_unit = UNIT_AUTO,
        .pad = 0, .margin = 0, .gap = 0, .radius = 0, .border_w = 0,
        .flex_dir = FLEX_COL, .justify = ALIGN_START, .align = ALIGN_START,
        .display = 0, .position = POS_STATIC,
        .text_align = TEXT_ALIGN_AUTO, .flex_grow = 0,
        .overflow = OVERFLOW_VISIBLE, .font_size = 0, .cursor = EGUI_CURSOR_DEFAULT,
        .white_space = WHITE_SPACE_NOWRAP,
        .flex_wrap = FLEX_NOWRAP,
        .has_bg = 0u,
    };

    const GuiStylesheet *s = ctx->sheet;
    if (!s) return;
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

        for (uint8_t j = 0; j < r->prop_count; j++) {
            const CssProp *p = &s->props[r->prop_offset + j];
            switch ((CssPropId)p->id) {
#if EGUI_COLOR_DEPTH == 32
            case PROP_BG_COLOR:     out->bg_color = p->v.u32;   out->has_bg = 1u;  break;
            case PROP_TEXT_COLOR:   out->text_color = p->v.u32; break;
            case PROP_BORDER_COLOR: out->border_color = p->v.u32; break;
#else
            case PROP_BG_COLOR:     out->bg_color = p->v.u16;   out->has_bg = 1u;  break;
            case PROP_TEXT_COLOR:   out->text_color = p->v.u16; break;
            case PROP_BORDER_COLOR: out->border_color = p->v.u16; break;
#endif
            case PROP_WIDTH:        out->w = p->v.i16; out->w_unit = (uint8_t)(p->unit & 3u); break;
            case PROP_HEIGHT:       out->h = p->v.i16; out->h_unit = (uint8_t)(p->unit & 3u); break;
            case PROP_PAD:          out->pad = (uint8_t)p->v.i16; break;
            case PROP_MARGIN:       out->margin = (uint8_t)p->v.i16; break;
            case PROP_GAP:          out->gap = (uint8_t)p->v.i16; break;
            case PROP_RADIUS:       out->radius = (uint8_t)p->v.i16; break;
            case PROP_BORDER_W:     out->border_w = (uint8_t)p->v.i16; break;
            case PROP_FLEX_DIR:     out->flex_dir = (uint8_t)(p->v.u16 & 1u); break;
            case PROP_JUSTIFY:      out->justify = (uint8_t)p->v.u16; break;
            case PROP_ALIGN:        out->align = (uint8_t)p->v.u16; break;
            case PROP_DISPLAY:      out->display = (uint8_t)(p->v.u16 & 1u); break;
            case PROP_POSITION:     out->position = (uint8_t)(p->v.u16 & 1u); break;
            case PROP_LEFT:         out->left = p->v.i16; break;
            case PROP_TOP:          out->top = p->v.i16; break;
            case PROP_TEXT_ALIGN:   out->text_align = (uint8_t)(p->v.u16 & 3u); break;
            case PROP_FLEX_GROW:    out->flex_grow = (uint8_t)p->v.i16; break;
            case PROP_OVERFLOW:     out->overflow = (uint8_t)(p->v.u16 & 3u); break;
            case PROP_FONT_SIZE:    out->font_size = (uint8_t)p->v.i16; break;
            case PROP_CURSOR:       out->cursor = (uint8_t)(p->v.u16 & 7u); break;
            case PROP_WHITE_SPACE:  out->white_space = (uint8_t)(p->v.u16 & 1u); break;
            case PROP_FLEX_WRAP:    out->flex_wrap = (uint8_t)(p->v.u16 & 1u); break;
            default: break; /* unknown ids are ignored, never crash */
            }
        }
    }
    if (n->reserved & EGUI_NODE_HIDDEN) out->display = 1u;
}

void egui_set_theme(GuiCtx *ctx, const GuiStylesheet *sheet)
{
    ctx->sheet = sheet;
    ctx->relayout = true;
    egui_invalidate(ctx, (GuiRect) { 0, 0, (int16_t)(ctx->hal.screen_w - 1),
                                     (int16_t)(ctx->hal.screen_h - 1) });
}
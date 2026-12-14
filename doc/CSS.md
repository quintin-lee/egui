# eGUI — CSS Subset Reference

eGUI styles are a **deliberately small, deterministic CSS subset** that the AOT
compiler (`tools/css2c.py`) turns into `const` C tables at build time. The
runtime never parses CSS — it walks a pre-sorted rule array in a single
stack-only pass. This page is the authoritative list of what the compiler
accepts.

> The same tables drive both profiles. The only difference is the color
> format (`--color-format rgb565` for MCU, `argb8888` for desktop) and the class
> width (`--class-bits 16` vs `32`).

---

## 1. Selectors

```css
tag              /* a node tag, e.g. btn, label, input, …  or * */
.class           /* a class bit, e.g. .primary */
tag.class        /* tag AND class */
tag.pseudo       /* pseudo-state, e.g. btn:pressed */
tag.class:state  /* fully qualified, e.g. .primary:pressed */
```

- **Pseudo-classes:** `:pressed`, `:focused`, `:checked`, `:disabled`, `:hover`
  (only `:hover` takes effect on the desktop profile, where the OS cursor is
  tracked).
- **Specificity** is computed at AOT time:
  `specificity = (#classes + #pseudo) << 4 | (tag != '*')`. Rules are then
  **sorted ascending by `(specificity, source_order)`**, so a later, more
  specific rule always wins. The 16-bit packed key written into each emitted
  rule is `(specificity << 8) | source_order_within_that_specificity`.

There are no descendant/combinator selectors, no `@media`, no `!important`.

---

## 2. Variables

`:root`-scoped custom properties expand into `var(--name)` references. The
expansion is **static** (a fixed-point iteration with cycle detection), so
variables can reference other variables but not infinitely.

```css
:root {
    --accent: #3A86FF;
    --accent-dim: var(--accent);
}
btn { background-color: var(--accent); }
```

`--color-format argb8888` is required for alpha (`rgba`, `#AARRGGBB`,
`transparent`); on `rgb565` an alpha value is dropped.

---

## 3. Supported properties

### Colors (`background-color`, `color`, `border-color`)

- `#RGB`, `#RRGGBB` — always valid.
- `#RGBA`, `#RRGGBBAA`, `rgb(r,g,b)`, `rgba(r,g,b,a)`, `transparent` — valid
  under `--color-format argb8888`; under `rgb565` the alpha is dropped.
- Named colors: at minimum `transparent`; `EGUI_COL(r,g,b[,a])` in source maps
  to the same packing.

### Dimensions & spacing

| Property | Units / range | Notes |
| :--- | :--- | :--- |
| `width`, `height` | `px`, `%`, `auto` | `%` resolves against the parent's inner size |
| `max-width`, `min-width` | `px`, `%`, `auto` | clamps the measured width |
| `padding`, `margin`, `gap`, `border-radius`, `border-width`, `flex-grow` | `0..255` `px` / `0..255` | `u8`-packed |
| `font-size` | `px` | clamped to the font backend's range |
| `left`, `top` | `px` | only meaningful with `position: absolute` |

### Layout & box model

| Property | Values |
| :--- | :--- |
| `flex-direction` | `row` \| `column` |
| `flex-wrap` | `nowrap` \| `wrap` |
| `justify-content` | `start` \| `center` \| `end` \| `space-between` |
| `align-items` | `start` \| `center` \| `end` \| `stretch` |
| `display` | `flex` \| `none` |
| `position` | `static` \| `absolute` |
| `overflow` | `visible` \| `hidden` \| `scroll` \| `auto` |

`overflow: scroll` / `auto` produces draggable scrollbars (and, on desktop,
native `:hover` scroll). `overflow: hidden` clips children to the content
viewport.

### Typography & interaction

| Property | Values |
| :--- | :--- |
| `text-align` | `auto` \| `left` \| `center` \| `right` |
| `white-space` | `nowrap` \| `normal` (wrapping) |
| `cursor` | `default` `pointer` `text` `ew-resize`/`col-resize` `ns-resize`/`row-resize` `grab` `not-allowed` |
| `elevation` | `0..3` (shadow depth, clamped to 3) |

`cursor` has no visible effect on the MCU profile (no OS cursor); it is a
metadata hint the desktop port maps to an SDL cursor.

---

## 4. Class macros

By default `css2c.py` also emits a `#define` per class so stylesheets in C can
reference them by name:

```c
#define EG_STYLE_CLASS_PRIMARY  (1u << 0)
#define EG_STYLE_CLASS_DANGER   (1u << 1)
```

Pass `--no-class-macros` to suppress the macros (used when seeding a dark
theme from a light base, where the class bit-masks must stay identical across
both builds).

---

## 5. Compiling

```bash
# MCU (RGB565, 16 classes)
python3 tools/css2c.py assets/app.css \
    --color-format rgb565 --class-bits 16 \
    --prefix g_app > app_style.h

# Desktop (ARGB8888, 32 classes)
python3 tools/css2c.py assets/app.css \
    --color-format argb8888 --class-bits 32 \
    --prefix g_app > app_style.h
```

The emitted header defines one `const GuiStylesheet` (`prefix_styles`): a
rule array + property array + class-macro block. Pass it to `egui_init`:

```c
#include "app_style.h"
egui_init(&ctx, hal, &g_app_styles);
```

---

## 6. Multi-theme builds (shared class masks)

A dark theme must use the **same class bit-masks** as its light base, so a
runtime theme switch (`egui_set_theme`) keeps every `egui_add_class` call
meaningful. Seed the secondary stylesheet's class table from the base:

```bash
python3 tools/css2c.py assets/app_dark.css \
    --classes-from assets/app_light.css \
    --no-class-macros \
    --color-format argb8888 --class-bits 32 \
    --prefix g_app_dark > app_style_dark.h
```

`--classes-from` reads the base's class→bit mapping instead of reassigning,
and `--no-class-macros` avoids emitting a second (conflicting) set of macros.

---

## 7. Fonts

The font backend is separate from the CSS. Bake glyphs with `tools/font2c.py`:

```bash
python3 tools/font2c.py --fallback-mono > app_font.h   # built-in 5x7 ASCII
python3 tools/font2c.py assets/Roboto.ttf --size 14    # Pillow TTF bake
```

On the desktop profile you can instead install the FreeType/Fontconfig backend
at runtime (`egui_ft_create_ex`), which enables UTF-8 / CJK / monospace text
and ignores the baked 1bpp table. See `include/egui/ft.h` and
[ARCHITECTURE.md](ARCHITECTURE.md) § AOT toolchain.

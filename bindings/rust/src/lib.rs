#![no_std]
#![allow(non_camel_case_types)]

#[cfg(test)]
extern crate std;

use core::ffi::{c_char, c_void, CStr};
use core::mem::{align_of, size_of};
use core::ptr;

pub mod sys {
    use core::ffi::{c_char, c_void};

    pub type GuiIdx = u16;

    #[cfg(feature = "desktop")]
    pub type GuiColor = u32;
    #[cfg(not(feature = "desktop"))]
    pub type GuiColor = u16;

    #[cfg(feature = "desktop")]
    pub type GuiClassMask = u32;
    #[cfg(not(feature = "desktop"))]
    pub type GuiClassMask = u16;

    pub const EGUI_NULL_IDX: GuiIdx = 0xFFFF;
    #[cfg(feature = "desktop")]
    pub const EGUI_TILE_H: usize = 64;
    #[cfg(not(feature = "desktop"))]
    pub const EGUI_TILE_H: usize = 24;

    pub const TAG_ANY: u8 = 0;
    pub const TAG_BOX: u8 = 1;
    pub const TAG_BTN: u8 = 2;
    pub const TAG_LABEL: u8 = 3;
    pub const TAG_INPUT: u8 = 4;
    pub const TAG_CHECKBOX: u8 = 5;
    pub const TAG_SWITCH: u8 = 6;
    pub const TAG_RADIO: u8 = 7;
    pub const TAG_PROGRESS: u8 = 8;
    pub const TAG_SLIDER: u8 = 9;
    pub const TAG_CUSTOM: u8 = 43;

    pub const ST_PRESSED: u8 = 1 << 0;
    pub const ST_FOCUSED: u8 = 1 << 1;
    pub const ST_CHECKED: u8 = 1 << 2;
    pub const ST_DISABLED: u8 = 1 << 3;
    pub const ST_HOVERED: u8 = 1 << 4;

    pub const UNIT_PX: u8 = 0;
    pub const UNIT_PCT: u8 = 1;
    pub const UNIT_AUTO: u8 = 2;
    pub const UNIT_RAW: u8 = 3;

    pub const PROP_WIDTH: u8 = 3;
    pub const PROP_HEIGHT: u8 = 4;

    #[repr(C)]
    #[derive(Copy, Clone, Debug, Default, Eq, PartialEq)]
    pub struct GuiRect {
        pub x1: i16,
        pub y1: i16,
        pub x2: i16,
        pub y2: i16,
    }

    #[repr(C)]
    #[derive(Copy, Clone)]
    pub struct GuiHal {
        pub screen_w: i16,
        pub screen_h: i16,
        pub flush_cb: Option<unsafe extern "C" fn(area: *const GuiRect, pixels: *const GuiColor)>,
        pub fill_rect_cb:
            Option<unsafe extern "C" fn(buf: *mut GuiColor, stride: i16, r: *const GuiRect, c: GuiColor)>,
    }

    #[repr(C)]
    #[derive(Copy, Clone)]
    pub union CssPropVal {
        pub i16_val: i16,
        pub u16_val: u16,
        #[cfg(feature = "desktop")]
        pub u32_val: u32,
    }

    #[repr(C)]
    #[derive(Copy, Clone)]
    pub struct CssProp {
        pub id: u8,
        pub unit: u8,
        pub v: CssPropVal,
    }

    #[repr(C)]
    #[derive(Copy, Clone)]
    pub struct CssRule {
        pub escape: u16,
        pub tag: u8,
        pub state_mask: u8,
        pub class_mask: GuiClassMask,
        pub prop_offset: u16,
        pub prop_count: u8,
    }

    #[repr(C)]
    #[derive(Copy, Clone)]
    pub struct GuiStylesheet {
        pub rules: *const CssRule,
        pub rule_count: u16,
        pub props: *const CssProp,
    }

    #[repr(C)]
    pub struct GuiCtx {
        _opaque: [u8; 0],
    }

    pub type OnClickFn = unsafe extern "C" fn(node: GuiIdx, user: *mut c_void);

    extern "C" {
        pub fn egui_version_string() -> *const c_char;
        pub fn egui_version_number() -> u32;
        pub fn egui_abi_fingerprint() -> u32;
        pub fn egui_ffi_ctx_size() -> usize;
        pub fn egui_ffi_ctx_align() -> usize;
        pub fn egui_ffi_caller_abi() -> u32;
        pub fn egui_ffi_tile_h() -> u16;
        pub fn egui_ffi_init_checked(
            ctx: *mut GuiCtx,
            hal: GuiHal,
            sheet: *const GuiStylesheet,
        ) -> bool;

        pub fn egui_clear(ctx: *mut GuiCtx);
        pub fn egui_set_user_data(ctx: *mut GuiCtx, user: *mut c_void);
        pub fn egui_add_node(
            ctx: *mut GuiCtx,
            parent: GuiIdx,
            tag: u8,
            class_mask: GuiClassMask,
        ) -> GuiIdx;
        pub fn egui_remove_node(ctx: *mut GuiCtx, idx: GuiIdx);
        pub fn egui_set_text(ctx: *mut GuiCtx, idx: GuiIdx, text: *const c_char);
        pub fn egui_set_size(ctx: *mut GuiCtx, idx: GuiIdx, w: i16, h: i16);
        pub fn egui_set_state(ctx: *mut GuiCtx, idx: GuiIdx, state_bit: u8, on: bool);
        pub fn egui_set_range(
            ctx: *mut GuiCtx,
            idx: GuiIdx,
            min_val: i16,
            max_val: i16,
            value: i16,
            step: i16,
        ) -> bool;
        pub fn egui_get_value(ctx: *const GuiCtx, idx: GuiIdx) -> i16;
        pub fn egui_set_on_click(ctx: *mut GuiCtx, idx: GuiIdx, on_click: Option<OnClickFn>);
        pub fn egui_layout(ctx: *mut GuiCtx);
        pub fn egui_render_frame(ctx: *mut GuiCtx, tile_bufs: *mut *mut GuiColor);
        pub fn egui_input_touch(ctx: *mut GuiCtx, x: i16, y: i16, pressed: bool);
        pub fn egui_tick(ctx: *mut GuiCtx, dt_ms: u32) -> bool;
        pub fn egui_dirty_rect_count(ctx: *const GuiCtx) -> u8;
    }
}

#[cfg(feature = "desktop")]
const CTX_U64_WORDS: usize = 20480; /* 163840 bytes (>= sizeof(GuiCtx) desktop) */
#[cfg(not(feature = "desktop"))]
const CTX_U64_WORDS: usize = 2048; /* 16384 bytes (>= sizeof(GuiCtx) MCU) */

#[repr(align(16))]
pub struct Context {
    storage: [u64; CTX_U64_WORDS],
    initialized: bool,
}

impl Context {
    pub fn uninit() -> Self {
        Self {
            storage: [0u64; CTX_U64_WORDS],
            initialized: false,
        }
    }

    /// Initializes `ctx` with compile-time ABI verification. Returns `false` if storage
    /// or ABI fingerprint disagrees with the compiled C library.
    pub fn init_checked(&mut self, hal: sys::GuiHal, sheet: Option<&sys::GuiStylesheet>) -> bool {
        unsafe {
            if sys::egui_ffi_ctx_size() > size_of::<[u64; CTX_U64_WORDS]>()
                || sys::egui_ffi_ctx_align() > align_of::<Self>()
            {
                return false;
            }
            let sh_ptr = sheet.map_or(ptr::null(), |s| s as *const sys::GuiStylesheet);
            self.initialized = sys::egui_ffi_init_checked(self.raw_mut(), hal, sh_ptr);
            self.initialized
        }
    }

    #[inline]
    pub fn raw(&self) -> *const sys::GuiCtx {
        self.storage.as_ptr().cast()
    }

    #[inline]
    pub fn raw_mut(&mut self) -> *mut sys::GuiCtx {
        self.storage.as_mut_ptr().cast()
    }

    pub fn set_user_data(&mut self, user: *mut c_void) {
        unsafe { sys::egui_set_user_data(self.raw_mut(), user) }
    }

    pub fn add_node(
        &mut self,
        parent: sys::GuiIdx,
        tag: u8,
        class_mask: sys::GuiClassMask,
    ) -> Option<sys::GuiIdx> {
        let idx = unsafe { sys::egui_add_node(self.raw_mut(), parent, tag, class_mask) };
        if idx == sys::EGUI_NULL_IDX {
            None
        } else {
            Some(idx)
        }
    }

    pub fn set_text(&mut self, idx: sys::GuiIdx, text: &CStr) {
        unsafe { sys::egui_set_text(self.raw_mut(), idx, text.as_ptr()) }
    }

    pub fn set_size(&mut self, idx: sys::GuiIdx, w: i16, h: i16) {
        unsafe { sys::egui_set_size(self.raw_mut(), idx, w, h) }
    }

    pub fn set_state(&mut self, idx: sys::GuiIdx, state_bit: u8, on: bool) {
        unsafe { sys::egui_set_state(self.raw_mut(), idx, state_bit, on) }
    }

    pub fn set_range(
        &mut self,
        idx: sys::GuiIdx,
        min_val: i16,
        max_val: i16,
        value: i16,
        step: i16,
    ) -> bool {
        unsafe { sys::egui_set_range(self.raw_mut(), idx, min_val, max_val, value, step) }
    }

    pub fn get_value(&self, idx: sys::GuiIdx) -> i16 {
        unsafe { sys::egui_get_value(self.raw(), idx) }
    }

    pub fn set_on_click(&mut self, idx: sys::GuiIdx, cb: sys::OnClickFn) {
        unsafe { sys::egui_set_on_click(self.raw_mut(), idx, Some(cb)) }
    }

    pub fn layout(&mut self) {
        unsafe { sys::egui_layout(self.raw_mut()) }
    }

    pub fn render_frame(&mut self, tile0: &mut [sys::GuiColor], tile1: &mut [sys::GuiColor]) {
        let mut ptrs = [tile0.as_mut_ptr(), tile1.as_mut_ptr()];
        unsafe { sys::egui_render_frame(self.raw_mut(), ptrs.as_mut_ptr()) }
    }

    pub fn input_touch(&mut self, x: i16, y: i16, pressed: bool) {
        unsafe { sys::egui_input_touch(self.raw_mut(), x, y, pressed) }
    }

    pub fn tick(&mut self, dt_ms: u32) -> bool {
        unsafe { sys::egui_tick(self.raw_mut(), dt_ms) }
    }

    pub fn dirty_rect_count(&self) -> u8 {
        unsafe { sys::egui_dirty_rect_count(self.raw()) }
    }
}

impl Drop for Context {
    fn drop(&mut self) {
        if self.initialized {
            unsafe { sys::egui_clear(self.raw_mut()) };
            self.initialized = false;
        }
    }
}

pub fn version_str() -> &'static str {
    unsafe {
        let ptr: *const c_char = sys::egui_version_string();
        CStr::from_ptr(ptr).to_str().unwrap_or("")
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    unsafe extern "C" fn noop_flush(_area: *const sys::GuiRect, _pixels: *const sys::GuiColor) {}

    unsafe extern "C" fn on_btn_click(node: sys::GuiIdx, user: *mut c_void) {
        if !user.is_null() {
            *(user as *mut sys::GuiIdx) = node;
        }
    }

    #[test]
    fn ffi_version_abi_layout_touch_and_render() {
        assert_eq!(version_str(), "1.0.0");
        unsafe {
            assert_eq!(sys::egui_abi_fingerprint(), sys::egui_ffi_caller_abi());
            assert_eq!(sys::egui_ffi_tile_h() as usize, sys::EGUI_TILE_H);
        }

        let props = [
            sys::CssProp {
                id: sys::PROP_WIDTH,
                unit: sys::UNIT_PCT,
                v: sys::CssPropVal { i16_val: 100 },
            },
            sys::CssProp {
                id: sys::PROP_HEIGHT,
                unit: sys::UNIT_PCT,
                v: sys::CssPropVal { i16_val: 100 },
            },
        ];
        let rules = [sys::CssRule {
            escape: 0,
            tag: sys::TAG_BOX,
            state_mask: 0,
            class_mask: 0,
            prop_offset: 0,
            prop_count: 2,
        }];
        let sheet = sys::GuiStylesheet {
            rules: rules.as_ptr(),
            rule_count: 1,
            props: props.as_ptr(),
        };
        let hal = sys::GuiHal {
            screen_w: 320,
            screen_h: 240,
            flush_cb: Some(noop_flush),
            fill_rect_cb: None,
        };

        let mut ctx = Context::uninit();
        assert!(ctx.init_checked(hal, Some(&sheet)));

        let mut clicked = sys::EGUI_NULL_IDX;
        ctx.set_user_data((&mut clicked as *mut sys::GuiIdx).cast());

        let root = ctx.add_node(sys::EGUI_NULL_IDX, sys::TAG_BOX, 0).unwrap();
        let btn = ctx.add_node(root, sys::TAG_BTN, 0).unwrap();
        ctx.set_text(btn, c"Go");
        ctx.set_size(btn, 80, 32);
        ctx.set_on_click(btn, on_btn_click);

        let slider = ctx.add_node(root, sys::TAG_SLIDER, 0).unwrap();
        assert!(ctx.set_range(slider, 0, 100, 55, 5));
        assert_eq!(ctx.get_value(slider), 55);

        ctx.layout();
        let mut t0 = [0 as sys::GuiColor; 320 * sys::EGUI_TILE_H];
        let mut t1 = [0 as sys::GuiColor; 320 * sys::EGUI_TILE_H];
        ctx.render_frame(&mut t0, &mut t1);
        assert_eq!(ctx.dirty_rect_count(), 0);

        ctx.input_touch(40, 16, true);
        ctx.input_touch(40, 16, false);
        assert_eq!(clicked, btn);
        let _ = ctx.tick(16);
    }
}

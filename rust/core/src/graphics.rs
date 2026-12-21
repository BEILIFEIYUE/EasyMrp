//! Rust MRP graphics driver: RGB565 framebuffer, frame pacing and SDL present.
//! The C side only computes the target viewport rectangle and calls in here.

use std::ffi::c_void;
use std::sync::{Mutex, OnceLock};
use std::time::{Duration, Instant};

const WIDTH: usize = 240;
const HEIGHT: usize = 320;
const FB_LEN: usize = WIDTH * HEIGHT;

#[repr(C)]
struct SdlRect { x: i32, y: i32, w: i32, h: i32 }
#[repr(C)]
struct SdlPoint { x: i32, y: i32 }

extern "C" {
    fn SDL_UpdateTexture(texture: *mut c_void, rect: *const c_void, pixels: *const c_void, pitch: i32) -> i32;
    fn SDL_RenderCopyEx(renderer: *mut c_void, texture: *mut c_void, srcrect: *const c_void,
                        dstrect: *const SdlRect, angle: f64, center: *const SdlPoint, flip: i32) -> i32;
}

struct Graphics {
    active: bool,
    fps: u32,
    next_frame: Option<Instant>,
    dispatch_depth: u32,
    dirty: bool,
    width: usize,
    height: usize,
    fb: Vec<u16>,
}

impl Graphics {
    fn new() -> Self {
        Self { active: false, fps: 30, next_frame: None, dispatch_depth: 0,
               dirty: true, width: WIDTH, height: HEIGHT, fb: vec![0u16; FB_LEN] }
    }
    fn interval_ms(&self) -> u64 {
        match self.fps { 20 => 50, 30 => 34, 60 => 17, _ => 34 }
    }
    fn reset(&mut self, active: bool, fps: u32) {
        self.active = active;
        self.fps = fps;
        self.next_frame = None;
        self.dispatch_depth = 0;
    }
}

#[no_mangle]
pub unsafe extern "C" fn easy_graphics_set_resolution(width: u32, height: u32) {
    let Ok(mut g) = graphics().lock() else { return; };
    let width = width as usize;
    let height = height as usize;
    if width < 64 || height < 64 || width > 1020 || height > 1020 { return; }
    let len = match width.checked_mul(height) { Some(v) => v, None => return };
    if g.width == width && g.height == height && g.fb.len() == len { return; }
    g.width = width;
    g.height = height;
    g.fb.resize(len, 0);
    g.fb.fill(0);
    g.next_frame = None;
    g.dirty = true;
}

fn graphics() -> &'static Mutex<Graphics> {
    static STATE: OnceLock<Mutex<Graphics>> = OnceLock::new();
    STATE.get_or_init(|| Mutex::new(Graphics::new()))
}

#[no_mangle]
pub unsafe extern "C" fn easy_graphics_configure(active: i32, fps: u32) {
    let Ok(mut g) = graphics().lock() else { return; };
    let active = active != 0;
    if g.active != active || (active && g.fps != fps) {
        g.reset(active, fps);
    }
}

#[no_mangle]
pub unsafe extern "C" fn easy_graphics_clear() {
    let Ok(mut g) = graphics().lock() else { return; };
    g.fb.fill(0);
    g.dirty = true;
}

#[no_mangle]
pub unsafe extern "C" fn easy_graphics_open_dispatch_window() {
    let Ok(mut g) = graphics().lock() else { return; };
    if g.active && g.fps != 0 { g.dispatch_depth = g.dispatch_depth.saturating_add(1); }
}

#[no_mangle]
pub unsafe extern "C" fn easy_graphics_close_dispatch_window() {
    let Ok(mut g) = graphics().lock() else { return; };
    g.dispatch_depth = g.dispatch_depth.saturating_sub(1);
}

#[no_mangle]
pub unsafe extern "C" fn easy_graphics_draw_bitmap(bmp: *const u16) {
    if bmp.is_null() { return; }
    let Ok(mut g) = graphics().lock() else { return; };
    if g.active && g.fps != 0 {
        let interval = Duration::from_millis(g.interval_ms());
        let mut now = Instant::now();
        if g.dispatch_depth == 0 {
            if let Some(next) = g.next_frame {
                if next > now { std::thread::sleep(next - now); now = Instant::now(); }
            }
        }
        g.next_frame = Some(now + interval);
    }
    let source = std::slice::from_raw_parts(bmp, g.fb.len());
    g.fb.copy_from_slice(source);
    g.dirty = true;
}

#[no_mangle]
pub unsafe extern "C" fn easy_graphics_present_mrp(
    renderer: *mut c_void, texture: *mut c_void,
    dx: i32, dy: i32, dw: i32, dh: i32,
    angle: f64, cx: i32, cy: i32,
) -> i32 {
    if renderer.is_null() || texture.is_null() { return -1; }
    let Ok(mut g) = graphics().lock() else { return -1; };
    let src = SdlRect { x: 0, y: 0, w: g.width as i32, h: g.height as i32 };
    if g.dirty {
        SDL_UpdateTexture(texture, (&src as *const SdlRect).cast::<c_void>(),
                          g.fb.as_ptr().cast::<c_void>(), (g.width * 2) as i32);
        g.dirty = false;
    }
    let dst = SdlRect { x: dx, y: dy, w: dw, h: dh };
    let center = SdlPoint { x: cx, y: cy };
    SDL_RenderCopyEx(renderer, texture, (&src as *const SdlRect).cast::<c_void>(),
                     &dst, angle, &center, 0)
}

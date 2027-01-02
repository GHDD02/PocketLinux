use crate::protocol::*;
use sdl2::{
    event::{Event, WindowEvent},
    keyboard::{Mod, Scancode as S},
    mouse::{MouseButton, MouseWheelDirection},
    rect::Rect,
    video::{FullscreenType, Window},
};
use std::io::Write;

pub type Size = (u32, u32);

pub fn request((w, h): Size) -> Size {
    let scale = 1f64.min(1920. / w as f64).min(1200. / h as f64);
    (
        ((w as f64 * scale).round() as u32).max(640),
        ((h as f64 * scale).round() as u32).max(400),
    )
}

pub fn fit((width, height): Size, (w, h): Size) -> Rect {
    let scale = (width as f64 / w as f64).min(height as f64 / h as f64);
    let dx = (w as f64 * scale).round() as u32;
    let dy = (h as f64 * scale).round() as u32;
    Rect::new(
        ((width - dx) / 2) as i32,
        ((height - dy) / 2) as i32,
        dx,
        dy,
    )
}

fn point(area: Rect, (w, h): Size, x: i32, y: i32) -> (i32, i32) {
    let axis = |v: i32, offset: i32, n: u32, k: u32| {
        (v - offset).clamp(0, n as i32 - 1) * k as i32 / n as i32
    };
    (
        axis(x, area.x(), area.width(), w),
        axis(y, area.y(), area.height(), h),
    )
}

// SDL scancodes follow the physical USB HID layout. Guest uses Link.key's virtual keys.
fn vk(key: S) -> Option<i32> {
    let n = key as i32;
    Some(match n {
        4..=29 => n - 4 + 65,
        30..=38 => n - 30 + 49,
        39 => 48,
        40 | 88 => 13,
        41 => 27,
        42 => 8,
        43 => 9,
        44 => 32,
        45..=56 => [
            0xbd, 0xbb, 0xdb, 0xdd, 0xdc, 0xdc, 0xba, 0xde, 0xc0, 0xbc, 0xbe, 0xbf,
        ][(n - 45) as usize],
        57 => 0x14,
        58..=69 => n - 58 + 0x70,
        70..=82 => [
            0x2c, 0x91, 0x13, 0x2d, 0x24, 0x21, 0x2e, 0x23, 0x22, 0x27, 0x25, 0x28, 0x26,
        ][(n - 70) as usize],
        84..=87 => [0x6f, 0x6a, 0x6d, 0x6b][(n - 84) as usize],
        89..=97 => n - 89 + 0x61,
        98 => 0x60,
        99 => 0x6e,
        101 => 0x5d,
        224 | 228 => 0x11,
        225 | 229 => 0x10,
        226 | 230 => 0x12,
        227 => 0x5b,
        231 => 0x5c,
        _ => return None,
    })
}

fn mask(b: MouseButton) -> i32 {
    match b {
        MouseButton::Left => 1,
        MouseButton::Right => 2,
        MouseButton::Middle => 4,
        _ => 0,
    }
}

#[derive(Default)]
pub struct Input {
    captured: bool,
    buttons: i32,
    shortcut: bool,
}
impl Input {
    pub fn grab(&mut self, window: &mut Window, enable: bool) {
        self.captured = enable;
        self.buttons = 0;
        self.shortcut = false;
        window.set_keyboard_grab(enable);
        window.set_mouse_grab(enable);
        let _ = window.set_title(if enable {
            "PocketLinux Desktop · Ctrl+Alt+G"
        } else {
            "PocketLinux Desktop · Click to capture · Ctrl+Alt+Enter"
        });
    }
    fn release(&mut self, window: &mut Window, out: &mut dyn Write) -> Result<(), String> {
        self.grab(window, false);
        send(out, [RELEASE, 0, 0, 0]).map_err(|e| e.to_string())
    }
    pub fn handle(
        &mut self,
        ev: Event,
        win: &mut Window,
        size: Size,
        out: &mut dyn Write,
    ) -> Result<bool, String> {
        let emit = |out: &mut dyn Write, msg: Command| send(out, msg).map_err(|e| e.to_string());
        match ev {
            Event::Quit { .. }
            | Event::Window {
                win_event: WindowEvent::Close,
                ..
            } => return Ok(false),
            Event::Window {
                win_event: WindowEvent::FocusLost | WindowEvent::Minimized | WindowEvent::Hidden,
                ..
            } if self.captured => {
                self.release(win, out)?;
            }
            Event::KeyDown {
                scancode: Some(k),
                keymod,
                ..
            }
            | Event::KeyUp {
                scancode: Some(k),
                keymod,
                ..
            } => {
                let ctrl = keymod.intersects(Mod::LCTRLMOD | Mod::RCTRLMOD);
                let alt = keymod.intersects(Mod::LALTMOD | Mod::RALTMOD);
                let down = matches!(ev, Event::KeyDown { .. });
                if ctrl && alt && matches!(k, S::G | S::Return | S::M | S::D) {
                    if matches!(ev, Event::KeyDown { repeat: false, .. }) {
                        self.release(win, out)?;
                        match k {
                            S::D => return Ok(false),
                            S::M => win.minimize(),
                            S::Return if win.fullscreen_state() == FullscreenType::Off => {
                                win.set_fullscreen(FullscreenType::Desktop)?;
                                self.grab(win, true);
                            }
                            _ => win.set_fullscreen(FullscreenType::Off)?,
                        }
                    }
                    return Ok(true);
                }
                if !self.captured {
                    return Ok(true);
                }
                self.shortcut = ctrl || alt || keymod.intersects(Mod::LGUIMOD | Mod::RGUIMOD);
                // Printable input follows the host layout, including Russian. Send physical
                // keys for shortcuts. Always send key-up in case Ctrl was released first.
                let printable = matches!(k as i32,4..=39|44..=56|84..=87|89..=100);
                if down && printable && !self.shortcut {
                    return Ok(true);
                }
                if let Some(code) = vk(k) {
                    emit(out, [KEY, code, down as i32, 0])?;
                }
            }
            Event::TextInput { text, .. } if self.captured && !self.shortcut => {
                for c in text.chars().filter(|c| !c.is_control()) {
                    emit(out, [TEXT, c as i32, 0, 0])?;
                }
            }
            Event::MouseWheel {
                x, y, direction, ..
            } if self.captured => {
                let d = if direction == MouseWheelDirection::Flipped {
                    -120
                } else {
                    120
                };
                emit(out, [WHEEL, y.clamp(-10, 10) * d, x.clamp(-10, 10) * d, 0])?;
            }
            Event::MouseMotion { x, y, .. }
            | Event::MouseButtonDown { x, y, .. }
            | Event::MouseButtonUp { x, y, .. }
                if size != (0, 0) =>
            {
                let area = fit(win.size(), size);
                if !area.contains_point((x, y)) && self.buttons == 0 {
                    return Ok(true);
                }
                if !self.captured {
                    if matches!(ev, Event::MouseButtonDown { .. }) {
                        self.grab(win, true);
                    }
                    return Ok(true);
                }
                match ev {
                    Event::MouseButtonDown { mouse_btn, .. } => self.buttons |= mask(mouse_btn),
                    Event::MouseButtonUp { mouse_btn, .. } => self.buttons &= !mask(mouse_btn),
                    _ => {}
                }
                let (x, y) = point(area, size, x, y);
                emit(out, [MOUSE, x, y, self.buttons])?;
            }
            _ => {}
        }
        Ok(true)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn aspect_and_mouse() {
        assert_eq!(request((3840, 2160)), (1920, 1080));
        assert_eq!(request((1920, 1200)), (1920, 1200));
        let size = (1280, 720);
        let area = fit((1280, 1024), size);
        assert_eq!(area, Rect::new(0, 152, 1280, 720));
        assert_eq!(point(area, size, 640, 512), (640, 360));
        assert_eq!(point(area, size, 1300, -1), (1279, 0));
    }
    #[test]
    fn guest_keys() {
        for (k, v) in [
            (S::A, 65),
            (S::Z, 90),
            (S::Num9, 57),
            (S::LAlt, 18),
            (S::F12, 123),
            (S::Up, 38),
            (S::Return, 13),
            (S::RGui, 92),
            (S::Slash, 191),
        ] {
            assert_eq!(vk(k), Some(v))
        }
    }
}

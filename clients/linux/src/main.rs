mod input;
mod protocol;
mod transport;

use input::{fit, request, Input};
use protocol::{send, Update, EXIT, MAGIC, PING};
use sdl2::{
    event::Event,
    pixels::{Color, PixelFormatEnum},
    rect::Rect,
    video::FullscreenType,
};
use std::{
    io::Read,
    process::ExitCode,
    sync::mpsc::{sync_channel, TryRecvError},
    thread,
    time::{Duration, Instant},
};

const USAGE: &str = "PocketLinux Desktop 0.1.0
  pocketlinux-desktop --list
  pocketlinux-desktop [--usb VID:PID | --adb [--serial SERIAL]] [--display N] [--windowed]

USB: select your phone with --usb, then choose Linux laptop → USB on the phone.
Without a selector only an already connected Android accessory is accepted.
ADB: first choose Linux laptop → ADB on the phone. Use only a trusted computer.
Displays start at 0. Default: fullscreen on the primary display.
Ctrl+Alt+G  release mouse and keyboard and return to windowed mode
Ctrl+Alt+Enter  toggle fullscreen   Ctrl+Alt+M  minimize   Ctrl+Alt+D  disconnect
Click the image to recapture. Your Debian session stays on the phone.";

fn decode(mut reader: Box<dyn Read + Send>) -> std::sync::mpsc::Receiver<Result<Update, String>> {
    let (tx, rx) = sync_channel(2);
    thread::spawn(move || {
        let mut size = (0, 0);
        loop {
            match protocol::next(&mut reader, size) {
                Ok(None) => continue,
                Ok(Some(p)) => {
                    size = p.size;
                    if tx.send(Ok(p)).is_err() {
                        break;
                    }
                }
                Err(e) => {
                    let _ = tx.send(Err(format!("Phone disconnected: {e}")));
                    break;
                }
            }
        }
    });
    rx
}

fn start() -> Result<(), String> {
    let (mut display, mut windowed, mut adb, mut usb, mut serial) = (0, false, false, None, None);
    let mut args = std::env::args().skip(1);
    while let Some(arg) = args.next() {
        match arg.as_str() {
            "-h" | "--help" => {
                println!("{USAGE}");
                return Ok(());
            }
            "--list" => return transport::list(),
            "--display" => {
                display = args
                    .next()
                    .ok_or("Missing display number")?
                    .parse::<i32>()
                    .map_err(|_| "Invalid display")?
            }
            "--windowed" => windowed = true,
            "--usb" => usb = Some(args.next().ok_or("Missing USB VID:PID")?),
            "--adb" => adb = true,
            "--serial" => serial = Some(args.next().ok_or("Missing serial")?),
            _ => return Err(format!("Unknown option {arg}\n{USAGE}")),
        }
    }
    if (adb && usb.is_some()) || (!adb && serial.is_some()) {
        return Err(USAGE.into());
    }
    let sdl = sdl2::init()?;
    let video = sdl.video()?;
    let bounds = video.display_bounds(display)?;
    let mut conn = if adb {
        transport::adb(serial.as_deref())?
    } else {
        transport::usb(usb.as_deref())?
    };
    protocol::handshake(&mut conn.reader)
        .map_err(|e| format!("Open Linux laptop in PocketLinux and reconnect. {e}"))?;
    let (w, h) = (
        (bounds.width() * 3 / 4).min(1280),
        (bounds.height() * 3 / 4).min(800),
    );
    let mut window = video
        .window("PocketLinux Desktop", w, h)
        .position(
            bounds.center().x - w as i32 / 2,
            bounds.center().y - h as i32 / 2,
        )
        .allow_highdpi()
        .resizable()
        .build()
        .map_err(|e| e.to_string())?;
    if !windowed {
        window.set_fullscreen(FullscreenType::Desktop)?;
    }
    let mut canvas = window.into_canvas().build().map_err(|e| e.to_string())?;
    canvas.set_draw_color(Color::BLACK);
    canvas.clear();
    canvas.present();
    let mut events = sdl.event_pump()?;
    let mut input = Input::default();
    // SDL can queue Hidden/FocusLost while switching from its initial window
    // to fullscreen. Drain those events before grabbing input on the first frame.
    let mut initial_capture = true;
    video.text_input().start();
    let (w, h) = request(canvas.output_size()?);
    println!("Desktop {w}x{h} on display {display}. Ctrl+Alt+G releases input.");
    let out = &mut *conn.writer;
    send(out, [MAGIC, w as i32, h as i32, 0]).map_err(|e| e.to_string())?;
    let rx = decode(conn.reader);
    let creator = canvas.texture_creator();
    let mut texture = None;
    let mut size = (0, 0);
    let mut last_ping = Instant::now();
    let result = (|| -> Result<(), String> {
        loop {
            let mut dirty = false;
            for ev in events.poll_iter() {
                dirty |= matches!(ev, Event::Window { .. });
                if matches!(ev, Event::KeyDown { .. }) {
                    initial_capture = false;
                }
                if !input.handle(ev, canvas.window_mut(), size, out)? {
                    return Ok(());
                }
            }
            if last_ping.elapsed() >= Duration::from_secs(1) {
                send(out, [PING, 0, 0, 0]).map_err(|e| e.to_string())?;
                last_ping = Instant::now();
            }
            for _ in 0..2 {
                let p = match rx.try_recv() {
                    Ok(p) => p?,
                    Err(TryRecvError::Empty) => break,
                    Err(TryRecvError::Disconnected) => return Err("Lost video stream".into()),
                };
                if size != p.size {
                    size = p.size;
                    texture = Some(
                        creator
                            .create_texture_streaming(PixelFormatEnum::RGB888, size.0, size.1)
                            .map_err(|e| e.to_string())?,
                    );
                    println!("Debian {}x{}", size.0, size.1);
                }
                if let Some(t) = texture.as_mut() {
                    t.update(
                        Rect::new(p.x as i32, p.y as i32, p.w, p.h),
                        &p.pixels,
                        p.w as usize * 4,
                    )
                    .map_err(|e| e.to_string())?;
                    dirty = true;
                }
            }
            if dirty {
                if let Some(t) = texture.as_ref() {
                    if initial_capture {
                        initial_capture = false;
                        if canvas.window().has_input_focus() {
                            input.grab(canvas.window_mut(), true);
                        }
                    }
                    canvas.clear();
                    canvas.copy(t, None, fit(canvas.output_size()?, size))?;
                    canvas.present();
                }
            } else {
                thread::sleep(Duration::from_millis(4))
            }
        }
    })();
    input.grab(canvas.window_mut(), false);
    let _ = send(out, [EXIT, 0, 0, 0]);
    result
}
fn main() -> ExitCode {
    match start() {
        Ok(()) => ExitCode::SUCCESS,
        Err(e) => {
            eprintln!("PocketLinux: {e}");
            ExitCode::FAILURE
        }
    }
}

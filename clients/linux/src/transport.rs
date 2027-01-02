//! Only USB accessory mode or an explicit local ADB forward. No network server.
use rusb::{Device, DeviceHandle, Direction, GlobalContext, TransferType};
use std::{
    io::{self, Read, Write},
    net::{Ipv4Addr, TcpStream},
    process::Command,
    sync::Arc,
    thread,
    time::{Duration, Instant},
};

type Handle = DeviceHandle<GlobalContext>;
type Phone = Device<GlobalContext>;
const TIME: Duration = Duration::from_secs(2);

pub struct Connection {
    pub reader: Box<dyn Read + Send>,
    pub writer: Box<dyn Write>,
    pub _forward: Option<Forward>,
}

pub struct Forward {
    port: u16,
    adb: Command,
}
impl Drop for Forward {
    fn drop(&mut self) {
        let _ = self
            .adb
            .args(["forward", "--remove", &format!("tcp:{}", self.port)])
            .output();
    }
}

pub fn adb(serial: Option<&str>) -> Result<Connection, String> {
    let command = || {
        let mut c = Command::new("adb");
        if let Some(s) = serial {
            c.args(["-s", s]);
        }
        c
    };
    let answer = command()
        .args(["forward", "tcp:0", "localabstract:pocketlinux.desktop.v1"])
        .output()
        .map_err(|e| format!("adb: {e}. Install the Android platform tools."))?;
    if !answer.status.success() {
        return Err(String::from_utf8_lossy(&answer.stderr).to_string());
    }
    let port = String::from_utf8_lossy(&answer.stdout)
        .trim()
        .parse::<u16>()
        .map_err(|_| "Invalid ADB port")?;
    let forward = Forward {
        port,
        adb: command(),
    };
    let socket = TcpStream::connect((Ipv4Addr::LOCALHOST, port)).map_err(|e| e.to_string())?;
    socket.set_nodelay(true).map_err(|e| e.to_string())?;
    socket
        .set_read_timeout(Some(Duration::from_secs(12)))
        .map_err(|e| e.to_string())?;
    socket
        .set_write_timeout(Some(TIME))
        .map_err(|e| e.to_string())?;
    Ok(Connection {
        reader: Box::new(socket.try_clone().map_err(|e| e.to_string())?),
        writer: Box::new(socket),
        _forward: Some(forward),
    })
}

fn id(device: &Phone) -> Option<(u16, u16)> {
    let desc = device.device_descriptor().ok()?;
    Some((desc.vendor_id(), desc.product_id()))
}
fn accessory(d: &Phone) -> bool {
    matches!(id(d), Some((0x18d1, 0x2d00 | 0x2d01)))
}

pub fn list() -> Result<(), String> {
    for device in rusb::devices().map_err(|e| e.to_string())?.iter() {
        if let Some((v, p)) = id(&device) {
            let name = device
                .open()
                .ok()
                .and_then(|h| {
                    h.read_product_string_ascii(&device.device_descriptor().ok()?)
                        .ok()
                })
                .unwrap_or_default();
            println!(
                "{v:04x}:{p:04x}  {}",
                name.replace(|c: char| c.is_control(), "")
            );
        }
    }
    Ok(())
}

fn open(d: &Phone) -> Result<Handle, String> {
    d.open().map_err(|e|format!("USB: {e}. Check USB permissions for this phone, including accessory mode 18d1:2d00/2d01."))
}

// Android Open Accessory 1.0, request 51..53. Only switch the selected USB device.
fn switch(d: &Phone) -> Result<(), String> {
    let h = open(d)?;
    let mut version = [0u8; 2];
    let n = h
        .read_control(0xc0, 51, 0, 0, &mut version, TIME)
        .map_err(|e| format!("AOA: {e}"))?;
    if n != 2 || u16::from_le_bytes(version) == 0 {
        return Err("No Android accessory support".into());
    }
    for (index, value) in [
        "PocketLinux",
        "Desktop",
        "PocketLinux Desktop for Linux",
        "1.0",
        "https://github.com/GHDD02/PocketLinux",
        "PLX1",
    ]
    .iter()
    .enumerate()
    {
        let bytes = format!("{value}\0");
        if h.write_control(0x40, 52, 0, index as u16, bytes.as_bytes(), TIME)
            .map_err(|e| e.to_string())?
            != bytes.len()
        {
            return Err("Incomplete USB accessory identifier".into());
        }
    }
    h.write_control(0x40, 53, 0, 0, &[], TIME)
        .map_err(|e| e.to_string())?;
    Ok(())
}

fn find(selector: Option<&str>) -> Result<Phone, String> {
    let devices = rusb::devices().map_err(|e| e.to_string())?;
    let matches: Vec<_> = devices
        .iter()
        .filter(|d| match selector {
            Some(s) => {
                id(d).is_some_and(|(v, p)| format!("{v:04x}:{p:04x}").eq_ignore_ascii_case(s))
            }
            None => accessory(d),
        })
        .collect();
    if matches.len() != 1 {
        return Err(
            "Select one phone using --list and --usb VID:PID. Unplug duplicate devices.".into(),
        );
    }
    let d = &matches[0];
    if accessory(d) {
        return Ok(d.clone());
    }
    let path = d.port_numbers().map_err(|e| e.to_string())?;
    if path.is_empty() {
        return Err("Choose a phone attached to a USB port.".into());
    }
    switch(d)?;
    let until = Instant::now() + Duration::from_secs(12);
    while Instant::now() < until {
        thread::sleep(Duration::from_millis(250));
        for candidate in rusb::devices().map_err(|e| e.to_string())?.iter() {
            if accessory(&candidate)
                && candidate.bus_number() == d.bus_number()
                && candidate.port_numbers().ok().as_ref() == Some(&path)
            {
                return Ok(candidate);
            }
        }
    }
    Err("Phone did not return in USB accessory mode.".into())
}

const USB_CHUNK: usize = 16384;
struct Receiver {
    handle: Arc<Handle>,
    endpoint: u8,
    first: bool,
}
impl Read for Receiver {
    fn read(&mut self, buf: &mut [u8]) -> io::Result<usize> {
        // BufReader bypasses its own buffer for large reads. Keep bulk transfers
        // aligned even when the remaining compressed payload has an odd length.
        let len = buf.len().min(USB_CHUNK);
        let buf = &mut buf[..len];
        let until = Instant::now() + Duration::from_secs(if self.first { 90 } else { 12 });
        loop {
            if Instant::now() >= until {
                return Err(io::ErrorKind::TimedOut.into());
            }
            match self
                .handle
                .read_bulk(self.endpoint, buf, Duration::from_secs(1))
            {
                Ok(0) | Err(rusb::Error::Timeout) => continue,
                Ok(n) => {
                    self.first = false;
                    return Ok(n);
                }
                Err(e) => return Err(io::Error::other(e)),
            }
        }
    }
}
struct Sender {
    handle: Arc<Handle>,
    endpoint: u8,
}
impl Write for Sender {
    fn write(&mut self, buf: &[u8]) -> io::Result<usize> {
        self.handle
            .write_bulk(self.endpoint, buf, TIME)
            .map_err(io::Error::other)
    }
    fn flush(&mut self) -> io::Result<()> {
        Ok(())
    }
}

pub fn usb(selector: Option<&str>) -> Result<Connection, String> {
    let d = find(selector)?;
    let handle = Arc::new(open(&d)?);
    let config = d.active_config_descriptor().map_err(|e| e.to_string())?;
    // AOA uses the first interface. Do not claim the optional second (ADB) interface.
    let iface = config
        .interfaces()
        .next()
        .and_then(|i| i.descriptors().next())
        .ok_or("Missing AOA interface")?;
    let endpoint = |direction| {
        iface
            .endpoint_descriptors()
            .find(|ep| ep.transfer_type() == TransferType::Bulk && ep.direction() == direction)
            .map(|ep| ep.address())
            .ok_or("Missing USB endpoint")
    };
    let (rx, tx) = (endpoint(Direction::In)?, endpoint(Direction::Out)?);
    handle
        .claim_interface(iface.interface_number())
        .map_err(|e| e.to_string())?;
    eprintln!("On the phone, open PocketLinux → Linux laptop → USB.");
    let receiver = Receiver {
        handle: handle.clone(),
        endpoint: rx,
        first: true,
    };
    Ok(Connection {
        reader: Box::new(io::BufReader::with_capacity(USB_CHUNK, receiver)),
        writer: Box::new(Sender {
            handle,
            endpoint: tx,
        }),
        _forward: None,
    })
}

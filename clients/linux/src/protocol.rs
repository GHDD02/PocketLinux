//! PLX1. Network byte order for headers, little-endian BGRX for pixel data.
use flate2::{Decompress, FlushDecompress, Status};
use std::io::{self, Read, Write};

pub const MAGIC: i32 = 0x504c5831;
pub const PING: i32 = 0;
pub const MOUSE: i32 = 1;
pub const WHEEL: i32 = 2;
pub const KEY: i32 = 3;
pub const TEXT: i32 = 4;
pub const RELEASE: i32 = 5;
pub const EXIT: i32 = 6;
pub type Command = [i32; 4];

pub fn send(out: &mut dyn Write, command: Command) -> io::Result<()> {
    let mut packet = [0; 16];
    for (field, n) in packet.chunks_exact_mut(4).zip(command) {
        field.copy_from_slice(&n.to_be_bytes());
    }
    out.write_all(&packet)
}

fn number(input: &mut dyn Read) -> io::Result<u32> {
    let mut bytes = [0; 4];
    input.read_exact(&mut bytes)?;
    Ok(u32::from_be_bytes(bytes))
}

fn bad() -> io::Error {
    io::Error::new(
        io::ErrorKind::InvalidData,
        "invalid PocketLinux Desktop packet",
    )
}

pub fn handshake(input: &mut dyn Read) -> io::Result<()> {
    if number(input)? != MAGIC as u32 {
        return Err(bad());
    }
    Ok(())
}

pub struct Update {
    pub size: (u32, u32),
    pub x: u32,
    pub y: u32,
    pub w: u32,
    pub h: u32,
    pub pixels: Vec<u8>,
}

pub fn next(input: &mut dyn Read, current: (u32, u32)) -> io::Result<Option<Update>> {
    handshake(input)?;
    let mut fields = [0u32; 7];
    for n in &mut fields {
        *n = number(input)?;
    }
    let [width, height, x, y, w, h, n] = fields;
    if fields == [0; 7] {
        return Ok(None);
    }
    if width > 4096
        || height > 4096
        || width * height > 4096 * 2160
        || w == 0
        || h == 0
        || w > width
        || h > height
        || x > width - w
        || y > height - h
        || (current != (width, height) && (width != w || height != h))
    {
        return Err(bad());
    }
    let len = w * h * 4;
    if n == 0 || n > len + len / 100 + 128 {
        return Err(bad());
    }
    let mut data = vec![0; n as usize];
    input.read_exact(&mut data)?;
    let mut pixels = vec![0; len as usize];
    let mut decoder = Decompress::new(true);
    let status = decoder.decompress(&data, &mut pixels, FlushDecompress::Finish)?;
    if status != Status::StreamEnd
        || decoder.total_out() != len as u64
        || decoder.total_in() != n as u64
    {
        return Err(bad());
    }
    Ok(Some(Update {
        size: (width, height),
        x,
        y,
        w,
        h,
        pixels,
    }))
}

#[cfg(test)]
mod tests {
    use super::*;
    use flate2::{write::ZlibEncoder, Compression};
    fn message(header: [i32; 6], data: &[u8]) -> Vec<u8> {
        let mut zip = ZlibEncoder::new(vec![], Compression::fast());
        zip.write_all(data).unwrap();
        let compressed = zip.finish().unwrap();
        let mut buf = MAGIC.to_be_bytes().to_vec();
        for n in header {
            buf.extend(n.to_be_bytes());
        }
        buf.extend((compressed.len() as u32).to_be_bytes());
        buf.extend(compressed);
        buf
    }
    #[test]
    fn delta_requires_base_and_strict_bounds() {
        let image = message([1, 1, 0, 0, 1, 1], &[3, 2, 1, 0]);
        assert_eq!(
            next(&mut &image[..], (0, 0)).unwrap().unwrap().pixels,
            [3, 2, 1, 0]
        );
        let delta = message([4, 3, 3, 1, 1, 1], &[3, 2, 1, 0]);
        assert!(next(&mut &delta[..], (4, 3)).is_ok());
        assert!(next(&mut &delta[..], (3, 3)).is_err());
        for v in [
            [4, 3, -1, 1, 1, 1],
            [4, 3, 4, 0, 1, 1],
            [4096, 4096, 0, 0, 4096, 4096],
            [4, 3, 1, 1, 0, 0],
        ] {
            assert!(next(&mut &message(v, &[0; 4])[..], (4, 3)).is_err());
        }
        for len in [0, 3, 5, 8192] {
            assert!(next(&mut &message([1, 1, 0, 0, 1, 1], &vec![0; len])[..], (0, 0)).is_err());
        }
    }
    #[test]
    fn rejects_missing_or_extra_zlib_bytes() {
        let good = message([1, 1, 0, 0, 1, 1], &[0; 4]);
        for len in [good.len() - 1, good.len() + 1] {
            let mut bad = good.clone();
            bad.resize(len, 0);
            bad[28..32].copy_from_slice(&((len - 32) as u32).to_be_bytes());
            assert!(next(&mut &bad[..], (0, 0)).is_err());
        }
    }
    #[test]
    fn packet_is_one_accessory_transfer() {
        let mut out = vec![];
        send(&mut out, [WHEEL, -120, 0, 0]).unwrap();
        assert_eq!(out.len(), 16);
        assert_eq!(&out[4..8], &[255, 255, 255, 136]);
    }
}

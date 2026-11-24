//! Stateless text decoding matching existing Worklets byte-level behavior.
use std::{ptr, slice};
pub struct WorkletsRustDecodedText {
    bytes: Vec<u8>,
}
const WINDOWS: [u16; 32] = [
    0x20ac, 0x0081, 0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021, 0x02c6, 0x2030, 0x0160, 0x2039,
    0x0152, 0x008d, 0x017d, 0x008f, 0x0090, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014,
    0x02dc, 0x2122, 0x0161, 0x203a, 0x0153, 0x009d, 0x017e, 0x0178,
];
unsafe fn input<'a>(data: *const u8, len: usize) -> Option<&'a [u8]> {
    if len > isize::MAX as usize || (data.is_null() && len != 0) {
        return None;
    }
    Some(if len == 0 {
        &[]
    } else {
        unsafe { slice::from_raw_parts(data, len) }
    })
}
fn output(bytes: Vec<u8>) -> *mut WorkletsRustDecodedText {
    Box::into_raw(Box::new(WorkletsRustDecodedText { bytes }))
}
fn decode_utf16(bytes: &[u8], little: bool) -> Vec<u8> {
    let mut result = String::with_capacity(bytes.len());
    let mut lead: Option<u16> = None;
    for pair in bytes.chunks_exact(2) {
        let unit = if little {
            u16::from_le_bytes([pair[0], pair[1]])
        } else {
            u16::from_be_bytes([pair[0], pair[1]])
        };
        if let Some(high) = lead.take() {
            if (0xdc00..=0xdfff).contains(&unit) {
                let cp = 0x10000 + ((u32::from(high) - 0xd800) << 10) + (u32::from(unit) - 0xdc00);
                result.push(char::from_u32(cp).unwrap_or(char::REPLACEMENT_CHARACTER));
                continue;
            }
            result.push(char::REPLACEMENT_CHARACTER);
        }
        match unit {
            0xd800..=0xdbff => lead = Some(unit),
            0xdc00..=0xdfff => result.push(char::REPLACEMENT_CHARACTER),
            _ => {
                result.push(char::from_u32(u32::from(unit)).unwrap_or(char::REPLACEMENT_CHARACTER))
            }
        }
    }
    // Deliberately coalesce a pending high surrogate AND trailing odd byte,
    // matching the existing decoder (not two independent replacement errors).
    if lead.is_some() || bytes.len() % 2 != 0 {
        result.push(char::REPLACEMENT_CHARACTER);
    }
    result.into_bytes()
}
/// # Safety
/// Non-null data must reference len readable bytes during the call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_text_decode(
    data: *const u8,
    len: usize,
    encoding: u32,
) -> *mut WorkletsRustDecodedText {
    let Some(bytes) = (unsafe { input(data, len) }) else {
        return ptr::null_mut();
    };
    let decoded = match encoding {
        1 => String::from_utf8_lossy(bytes).into_owned().into_bytes(),
        2 => decode_utf16(bytes, true),
        3 => decode_utf16(bytes, false),
        4 => {
            let mut result = String::with_capacity(bytes.len());
            for &byte in bytes {
                let cp = if (0x80..0xa0).contains(&byte) {
                    u32::from(WINDOWS[usize::from(byte - 0x80)])
                } else {
                    u32::from(byte)
                };
                result.push(char::from_u32(cp).unwrap_or(char::REPLACEMENT_CHARACTER));
            }
            result.into_bytes()
        }
        _ => return ptr::null_mut(),
    };
    output(decoded)
}
/// # Safety
/// Non-null data must reference len readable bytes. Callback must not unwind.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_text_normalize(
    data: *const u8,
    len: usize,
    lower: Option<unsafe extern "C" fn(u8) -> u8>,
) -> *mut WorkletsRustDecodedText {
    let Some(bytes) = (unsafe { input(data, len) }) else {
        return ptr::null_mut();
    };
    let white = |b: &u8| matches!(b, 9 | 10 | 12 | 13 | 32);
    let start = bytes.iter().position(|b| !white(b)).unwrap_or(bytes.len());
    let end = bytes
        .iter()
        .rposition(|b| !white(b))
        .map_or(start, |i| i + 1);
    output(
        bytes[start..end]
            .iter()
            .map(|&byte| {
                if let Some(lower) = lower {
                    unsafe { lower(byte) }
                } else {
                    byte.to_ascii_lowercase()
                }
            })
            .collect(),
    )
}
const UTF8: &[&[u8]] = &[
    b"",
    b"utf-8",
    b"utf8",
    b"unicode-1-1-utf-8",
    b"unicode11utf8",
    b"unicode20utf8",
    b"x-unicode20utf8",
];
const WINDOWS_LABELS: &[&[u8]] = &[
    b"ansi_x3.4-1968",
    b"ascii",
    b"cp1252",
    b"cp819",
    b"csisolatin1",
    b"ibm819",
    b"iso-8859-1",
    b"iso-ir-100",
    b"iso8859-1",
    b"iso88591",
    b"iso_8859-1",
    b"iso_8859-1:1987",
    b"l1",
    b"latin1",
    b"us-ascii",
    b"windows-1252",
    b"x-cp1252",
];
/// # Safety
/// Non-null data must reference len readable bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_text_is_utf8_label(data: *const u8, len: usize) -> i32 {
    unsafe { input(data, len) }.is_some_and(|label| UTF8.contains(&label)) as i32
}
/// # Safety
/// Non-null data must reference len readable bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_text_is_windows1252_label(
    data: *const u8,
    len: usize,
) -> i32 {
    unsafe { input(data, len) }.is_some_and(|label| WINDOWS_LABELS.contains(&label)) as i32
}
/// # Safety
/// Non-null text must remain live throughout use of the borrowed bytes.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_text_data(
    text: *const WorkletsRustDecodedText,
) -> *const u8 {
    unsafe { text.as_ref() }.map_or(ptr::null(), |t| t.bytes.as_ptr())
}
/// # Safety
/// Non-null text must be live during call.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_text_len(text: *const WorkletsRustDecodedText) -> usize {
    unsafe { text.as_ref() }.map_or(0, |t| t.bytes.len())
}
/// # Safety
/// Non-null text must be an owned live handle released exactly once.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn worklets_rust_text_release(text: *mut WorkletsRustDecodedText) {
    if !text.is_null() {
        drop(unsafe { Box::from_raw(text) });
    }
}

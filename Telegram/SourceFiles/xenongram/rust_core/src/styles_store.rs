/// Pure Rust Quote & Fake Message Styles Engine (`XGY1` binary index + builtin styles).
/// Replaces `xenongram_styles.cpp`'s C++ builtin table, ID/PNG safety checks, and JSON store.
use std::ffi::CStr;
use std::fs;
use std::os::raw::{c_char, c_void};
use std::path::Path;
use std::slice;

const MAGIC_XGY1: &[u8; 4] = b"XGY1";

#[repr(C)]
pub struct XgQuoteStyleFFI {
    pub id_ptr: *const u8,
    pub id_len: usize,
    pub name_ptr: *const u8,
    pub name_len: usize,
    pub png_ptr: *const u8,
    pub png_len: usize,
    pub is_builtin: bool,
    pub animated_theme: bool,
    pub bg_color: u32,
    pub bg_color_end: u32,
    pub border_color: u32,
    pub text_color: u32,
    pub name_color: u32,
    pub glow_color: u32,
    pub reply_accent: u32,
    pub reply_bg: u32,
}

struct BuiltinSpec {
    id: &'static [u8],
    name: &'static [u8],
    bg: u32,
    bg_end: u32,
    border: u32,
    text: u32,
    name_col: u32,
    glow: u32,
    reply_acc: u32,
    reply_bg: u32,
    animated: bool,
}

const BUILTINS: [BuiltinSpec; 7] = [
    BuiltinSpec {
        id: b"default",
        name: "Стандарт".as_bytes(),
        bg: 0xFF18_2533, bg_end: 0xFF18_2533, border: 0xFF27_394D,
        text: 0xFFF5_F5F5, name_col: 0xFF64_B5F6, glow: 0,
        reply_acc: 0xFF64_B5F6, reply_bg: 0xFF1F_3042, animated: false,
    },
    BuiltinSpec {
        id: b"xenon",
        name: b"Xenon",
        bg: 0xFF12_0D11, bg_end: 0xFF17_0D13, border: 0xFFC8_1E3A,
        text: 0xFFF5_F5F5, name_col: 0xFFFF_3B5C, glow: 0xFFC8_1E3A,
        reply_acc: 0xFFFF_3B5C, reply_bg: 0xFF2A_121B, animated: false,
    },
    BuiltinSpec {
        id: b"gay",
        name: "Гейский".as_bytes(),
        bg: 0xFFE4_0303, bg_end: 0xFF73_2982, border: 0xC8FF_FFFF,
        text: 0xFFFF_FFFF, name_col: 0xFFFF_FFFF, glow: 0xFFFF_60B0,
        reply_acc: 0xFFFF_D54F, reply_bg: 0x820C_0A12, animated: true,
    },
    BuiltinSpec {
        id: b"neon",
        name: "Неон".as_bytes(),
        bg: 0xFF0A_1A28, bg_end: 0xFF06_111B, border: 0xFF00_EBFF,
        text: 0xFFEB_FBFF, name_col: 0xFF00_EBFF, glow: 0xFF00_EBFF,
        reply_acc: 0xFF00_EBFF, reply_bg: 0xFF0D_293D, animated: true,
    },
    BuiltinSpec {
        id: b"fire",
        name: "Огонь".as_bytes(),
        bg: 0xFF30_100A, bg_end: 0xFF18_0908, border: 0xFFFF_6E1E,
        text: 0xFFFF_F3EC, name_col: 0xFFFF_8533, glow: 0xFFFF_6E1E,
        reply_acc: 0xFFFF_8533, reply_bg: 0xFF3D_170F, animated: true,
    },
    BuiltinSpec {
        id: b"gold",
        name: "Золото".as_bytes(),
        bg: 0xFF2C_220C, bg_end: 0xFF16_1107, border: 0xFFEB_B937,
        text: 0xFFFF_F9E6, name_col: 0xFFF5_CA4E, glow: 0xFFEB_B937,
        reply_acc: 0xFFF5_CA4E, reply_bg: 0xFF38_2B10, animated: true,
    },
    BuiltinSpec {
        id: b"light",
        name: "Светлый".as_bytes(),
        bg: 0xFFFF_FFFF, bg_end: 0xFFFF_FFFF, border: 0xFFD7_DCE3,
        text: 0xFF14_181F, name_col: 0xFF1E_6FEB, glow: 0,
        reply_acc: 0xFF1E_6FEB, reply_bg: 0xFFEE_F2F7, animated: false,
    },
];

fn is_ascii_id_bytes(b: &[u8]) -> bool {
    !b.is_empty()
        && b.len() <= 128
        && b.iter().all(|&c| c.is_ascii_alphanumeric() || c == b'_' || c == b'-')
}

fn is_builtin_bytes(b: &[u8]) -> bool {
    BUILTINS.iter().any(|s| s.id == b)
}

#[no_mangle]
pub extern "C" fn xg_style_is_safe_custom_id(ptr: *const u8, len: usize) -> bool {
    if ptr.is_null() || len == 0 || len > 128 {
        return false;
    }
    let b = unsafe { slice::from_raw_parts(ptr, len) };
    is_ascii_id_bytes(b) && !is_builtin_bytes(b)
}

#[no_mangle]
pub extern "C" fn xg_style_is_safe_png_name(ptr: *const u8, len: usize) -> bool {
    if ptr.is_null() || len < 5 || len > 140 {
        return false;
    }
    let b = unsafe { slice::from_raw_parts(ptr, len) };
    if b.contains(&b'/') || b.contains(&b'\\') || b.contains(&0) {
        return false;
    }
    if b.windows(2).any(|w| w == b"..") {
        return false;
    }
    let suffix = &b[len - 4..];
    if !suffix.eq_ignore_ascii_case(b".png") {
        return false;
    }
    is_ascii_id_bytes(&b[..len - 4])
}

#[no_mangle]
pub extern "C" fn xg_styles_for_each_builtin(
    cb: Option<extern "C" fn(*const XgQuoteStyleFFI, *mut c_void)>,
    user_data: *mut c_void,
) -> usize {
    let cb = match cb {
        Some(f) => f,
        None => return 0,
    };
    for s in &BUILTINS {
        let ffi = XgQuoteStyleFFI {
            id_ptr: s.id.as_ptr(),
            id_len: s.id.len(),
            name_ptr: s.name.as_ptr(),
            name_len: s.name.len(),
            png_ptr: std::ptr::null(),
            png_len: 0,
            is_builtin: true,
            animated_theme: s.animated,
            bg_color: s.bg,
            bg_color_end: s.bg_end,
            border_color: s.border,
            text_color: s.text,
            name_color: s.name_col,
            glow_color: s.glow,
            reply_accent: s.reply_acc,
            reply_bg: s.reply_bg,
        };
        cb(&ffi, user_data);
    }
    BUILTINS.len()
}

struct CustomStyleRec {
    id: Vec<u8>,
    name: Vec<u8>,
    png: Vec<u8>,
    bg: u32,
    bg_end: u32,
    border: u32,
    text: u32,
    name_col: u32,
    glow: u32,
    reply_acc: u32,
    reply_bg: u32,
}

fn read_bin_styles(path: &str) -> Vec<CustomStyleRec> {
    let data = match fs::read(path) {
        Ok(d) => d,
        Err(_) => return Vec::new(),
    };
    if data.len() < 8 || &data[0..4] != MAGIC_XGY1 {
        return Vec::new();
    }
    let count = u32::from_le_bytes([data[4], data[5], data[6], data[7]]) as usize;
    let mut out = Vec::with_capacity(count.min(256));
    let mut off = 8usize;
    let read_vec = |data: &[u8], off: &mut usize| -> Option<Vec<u8>> {
        if *off + 2 > data.len() { return None; }
        let n = u16::from_le_bytes([data[*off], data[*off + 1]]) as usize;
        *off += 2;
        if *off + n > data.len() { return None; }
        let v = data[*off..*off + n].to_vec();
        *off += n;
        Some(v)
    };
    let read_u32 = |data: &[u8], off: &mut usize| -> Option<u32> {
        if *off + 4 > data.len() { return None; }
        let v = u32::from_le_bytes([data[*off], data[*off + 1], data[*off + 2], data[*off + 3]]);
        *off += 4;
        Some(v)
    };
    for _ in 0..count.min(256) {
        let id = match read_vec(&data, &mut off) { Some(v) => v, None => break };
        let name = match read_vec(&data, &mut off) { Some(v) => v, None => break };
        let png = match read_vec(&data, &mut off) { Some(v) => v, None => break };
        let bg = match read_u32(&data, &mut off) { Some(v) => v, None => break };
        let bg_end = match read_u32(&data, &mut off) { Some(v) => v, None => break };
        let border = match read_u32(&data, &mut off) { Some(v) => v, None => break };
        let text = match read_u32(&data, &mut off) { Some(v) => v, None => break };
        let name_col = match read_u32(&data, &mut off) { Some(v) => v, None => break };
        let glow = match read_u32(&data, &mut off) { Some(v) => v, None => break };
        let reply_acc = match read_u32(&data, &mut off) { Some(v) => v, None => break };
        let reply_bg = match read_u32(&data, &mut off) { Some(v) => v, None => break };
        if is_ascii_id_bytes(&id) && !is_builtin_bytes(&id) {
            out.push(CustomStyleRec { id, name, png, bg, bg_end, border, text, name_col, glow, reply_acc, reply_bg });
        }
    }
    out
}

fn write_bin_styles(path: &str, items: &[CustomStyleRec]) -> bool {
    if let Some(parent) = Path::new(path).parent() {
        let _ = fs::create_dir_all(parent);
    }
    let mut buf = Vec::with_capacity(16 + items.len() * 96);
    buf.extend_from_slice(MAGIC_XGY1);
    buf.extend_from_slice(&(items.len() as u32).to_le_bytes());
    let push_vec = |buf: &mut Vec<u8>, v: &[u8]| {
        let n = v.len().min(512) as u16;
        buf.extend_from_slice(&n.to_le_bytes());
        buf.extend_from_slice(&v[..n as usize]);
    };
    for s in items {
        push_vec(&mut buf, &s.id);
        push_vec(&mut buf, &s.name);
        push_vec(&mut buf, &s.png);
        buf.extend_from_slice(&s.bg.to_le_bytes());
        buf.extend_from_slice(&s.bg_end.to_le_bytes());
        buf.extend_from_slice(&s.border.to_le_bytes());
        buf.extend_from_slice(&s.text.to_le_bytes());
        buf.extend_from_slice(&s.name_col.to_le_bytes());
        buf.extend_from_slice(&s.glow.to_le_bytes());
        buf.extend_from_slice(&s.reply_acc.to_le_bytes());
        buf.extend_from_slice(&s.reply_bg.to_le_bytes());
    }
    let tmp = format!("{path}.tmp");
    if fs::write(&tmp, &buf).is_err() {
        return false;
    }
    if fs::rename(&tmp, path).is_err() {
        let _ = fs::remove_file(&tmp);
        return false;
    }
    true
}

#[no_mangle]
pub extern "C" fn xg_styles_read_custom_bin(
    path_utf8: *const c_char,
    cb: Option<extern "C" fn(*const XgQuoteStyleFFI, *mut c_void)>,
    user_data: *mut c_void,
) -> usize {
    if path_utf8.is_null() {
        return 0;
    }
    let cb = match cb { Some(f) => f, None => return 0 };
    let path = match unsafe { CStr::from_ptr(path_utf8) }.to_str() {
        Ok(s) if !s.is_empty() => s,
        _ => return 0,
    };
    let items = read_bin_styles(path);
    for s in &items {
        let ffi = XgQuoteStyleFFI {
            id_ptr: s.id.as_ptr(),
            id_len: s.id.len(),
            name_ptr: s.name.as_ptr(),
            name_len: s.name.len(),
            png_ptr: s.png.as_ptr(),
            png_len: s.png.len(),
            is_builtin: false,
            animated_theme: false,
            bg_color: s.bg,
            bg_color_end: s.bg_end,
            border_color: s.border,
            text_color: s.text,
            name_color: s.name_col,
            glow_color: s.glow,
            reply_accent: s.reply_acc,
            reply_bg: s.reply_bg,
        };
        cb(&ffi, user_data);
    }
    items.len()
}

#[no_mangle]
pub extern "C" fn xg_styles_write_custom_bin(
    path_utf8: *const c_char,
    items_ptr: *const XgQuoteStyleFFI,
    count: usize,
) -> bool {
    if path_utf8.is_null() {
        return false;
    }
    let path = match unsafe { CStr::from_ptr(path_utf8) }.to_str() {
        Ok(s) if !s.is_empty() => s,
        _ => return false,
    };
    let slice_in = if items_ptr.is_null() || count == 0 {
        &[]
    } else {
        unsafe { slice::from_raw_parts(items_ptr, count.min(256)) }
    };
    let mut recs = Vec::with_capacity(slice_in.len());
    for s in slice_in {
        let id = if !s.id_ptr.is_null() && s.id_len > 0 {
            unsafe { slice::from_raw_parts(s.id_ptr, s.id_len) }.to_vec()
        } else { continue };
        if !is_ascii_id_bytes(&id) || is_builtin_bytes(&id) {
            continue;
        }
        let name = if !s.name_ptr.is_null() && s.name_len > 0 {
            unsafe { slice::from_raw_parts(s.name_ptr, s.name_len) }.to_vec()
        } else { b"Custom".to_vec() };
        let png = if !s.png_ptr.is_null() && s.png_len > 0 {
            unsafe { slice::from_raw_parts(s.png_ptr, s.png_len) }.to_vec()
        } else { Vec::new() };
        recs.push(CustomStyleRec {
            id, name, png,
            bg: s.bg_color, bg_end: s.bg_color_end, border: s.border_color,
            text: s.text_color, name_col: s.name_color, glow: s.glow_color,
            reply_acc: s.reply_accent, reply_bg: s.reply_bg,
        });
    }
    write_bin_styles(path, &recs)
}

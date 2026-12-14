/// Pure Rust Atomic Settings & Liquid Glass 2.0 Optics Store (`XGS1` binary format).
/// Replaces C++ JSON parsing & scattered atomics across `xenongram_settings.cpp`,
/// `xenongram_theme.cpp`, and `xenongram_deleted_store.cpp`.
use std::ffi::CStr;
use std::fs;
use std::os::raw::c_char;
use std::path::Path;
use std::sync::atomic::{AtomicBool, AtomicI32, AtomicU32, Ordering};

const MAGIC_XGS1: &[u8; 4] = b"XGS1";
const VERSION_XGS1: u16 = 3;

const DEFAULT_ACCENT: u32 = 0xFF0A_84FF;
const DEFAULT_TRANSPARENCY_PCT: i32 = 64;
const DEFAULT_BLUR_PCT: i32 = 100;
const DEFAULT_VIBRANCY_PCT: i32 = 118;
const DEFAULT_REFRACT_PX: i32 = 1;
const DEFAULT_GLOW_PCT: i32 = 75;

static GHOST_DONT_READ: AtomicBool = AtomicBool::new(false);
static GHOST_ALWAYS_OFFLINE: AtomicBool = AtomicBool::new(false);
static GHOST_HIDE_TYPING: AtomicBool = AtomicBool::new(false);
static SAVE_SELF_DESTRUCT: AtomicBool = AtomicBool::new(true);
static BYPASS_NO_FORWARDS: AtomicBool = AtomicBool::new(true);
static TIME_DISPLAY_MODE: AtomicI32 = AtomicI32::new(1);

static ANTIDELETE_ENABLED: AtomicBool = AtomicBool::new(true);
static ANTIDELETE_SELF: AtomicBool = AtomicBool::new(false);
static ANTIDELETE_TRANSPARENCY: AtomicI32 = AtomicI32::new(75);

static ACCENT_ARGB: AtomicU32 = AtomicU32::new(DEFAULT_ACCENT);
static HAS_EXPLICIT_ACCENT: AtomicBool = AtomicBool::new(false);
static GLASS_TRANSPARENCY_PCT: AtomicI32 = AtomicI32::new(DEFAULT_TRANSPARENCY_PCT);
static GLASS_BLUR_PCT: AtomicI32 = AtomicI32::new(DEFAULT_BLUR_PCT);
static GLASS_VIBRANCY_PCT: AtomicI32 = AtomicI32::new(DEFAULT_VIBRANCY_PCT);
static GLASS_REFRACT_PX: AtomicI32 = AtomicI32::new(DEFAULT_REFRACT_PX);
static GLASS_GLOW_PCT: AtomicI32 = AtomicI32::new(DEFAULT_GLOW_PCT);
static ADAPTIVE_CHAT_TINT: AtomicBool = AtomicBool::new(false);

#[repr(C)]
#[derive(Clone, Copy)]
pub struct XgSettingsSnapshot {
    pub ghost_dont_read: bool,
    pub ghost_always_offline: bool,
    pub ghost_hide_typing: bool,
    pub save_self_destruct: bool,
    pub bypass_no_forwards: bool,
    pub time_display_mode: i32,
    pub antidelete_enabled: bool,
    pub antidelete_self: bool,
    pub antidelete_transparency: i32,
    pub accent_argb: u32,
    pub has_explicit_accent: bool,
    pub glass_transparency_pct: i32,
    pub glass_blur_pct: i32,
    pub glass_vibrancy_pct: i32,
    pub glass_refract_px: i32,
    pub glass_glow_pct: i32,
    pub adaptive_chat_tint: bool,
}

#[no_mangle]
pub extern "C" fn xg_settings_get_snapshot(out: *mut XgSettingsSnapshot) -> bool {
    if out.is_null() {
        return false;
    }
    let snap = XgSettingsSnapshot {
        ghost_dont_read: GHOST_DONT_READ.load(Ordering::Relaxed),
        ghost_always_offline: GHOST_ALWAYS_OFFLINE.load(Ordering::Relaxed),
        ghost_hide_typing: GHOST_HIDE_TYPING.load(Ordering::Relaxed),
        save_self_destruct: SAVE_SELF_DESTRUCT.load(Ordering::Relaxed),
        bypass_no_forwards: BYPASS_NO_FORWARDS.load(Ordering::Relaxed),
        time_display_mode: TIME_DISPLAY_MODE.load(Ordering::Relaxed),
        antidelete_enabled: ANTIDELETE_ENABLED.load(Ordering::Relaxed),
        antidelete_self: ANTIDELETE_SELF.load(Ordering::Relaxed),
        antidelete_transparency: ANTIDELETE_TRANSPARENCY.load(Ordering::Relaxed),
        accent_argb: ACCENT_ARGB.load(Ordering::Relaxed),
        has_explicit_accent: HAS_EXPLICIT_ACCENT.load(Ordering::Relaxed),
        glass_transparency_pct: GLASS_TRANSPARENCY_PCT.load(Ordering::Relaxed),
        glass_blur_pct: GLASS_BLUR_PCT.load(Ordering::Relaxed),
        glass_vibrancy_pct: GLASS_VIBRANCY_PCT.load(Ordering::Relaxed),
        glass_refract_px: GLASS_REFRACT_PX.load(Ordering::Relaxed),
        glass_glow_pct: GLASS_GLOW_PCT.load(Ordering::Relaxed),
        adaptive_chat_tint: ADAPTIVE_CHAT_TINT.load(Ordering::Relaxed),
    };
    unsafe { *out = snap };
    true
}

// --- Ghost & Privacy fast lock-free accessors ---
#[no_mangle]
pub extern "C" fn xg_cfg_ghost_dont_read() -> bool { GHOST_DONT_READ.load(Ordering::Relaxed) }
#[no_mangle]
pub extern "C" fn xg_cfg_set_ghost_dont_read(v: bool) -> bool { GHOST_DONT_READ.swap(v, Ordering::AcqRel) != v }

#[no_mangle]
pub extern "C" fn xg_cfg_ghost_always_offline() -> bool { GHOST_ALWAYS_OFFLINE.load(Ordering::Relaxed) }
#[no_mangle]
pub extern "C" fn xg_cfg_set_ghost_always_offline(v: bool) -> bool { GHOST_ALWAYS_OFFLINE.swap(v, Ordering::AcqRel) != v }

#[no_mangle]
pub extern "C" fn xg_cfg_ghost_hide_typing() -> bool { GHOST_HIDE_TYPING.load(Ordering::Relaxed) }
#[no_mangle]
pub extern "C" fn xg_cfg_set_ghost_hide_typing(v: bool) -> bool { GHOST_HIDE_TYPING.swap(v, Ordering::AcqRel) != v }

#[no_mangle]
pub extern "C" fn xg_cfg_save_self_destruct() -> bool { SAVE_SELF_DESTRUCT.load(Ordering::Relaxed) }
#[no_mangle]
pub extern "C" fn xg_cfg_set_save_self_destruct(v: bool) -> bool { SAVE_SELF_DESTRUCT.swap(v, Ordering::AcqRel) != v }

#[no_mangle]
pub extern "C" fn xg_cfg_bypass_no_forwards() -> bool { BYPASS_NO_FORWARDS.load(Ordering::Relaxed) }
#[no_mangle]
pub extern "C" fn xg_cfg_set_bypass_no_forwards(v: bool) -> bool { BYPASS_NO_FORWARDS.swap(v, Ordering::AcqRel) != v }

#[no_mangle]
pub extern "C" fn xg_cfg_time_mode() -> i32 { TIME_DISPLAY_MODE.load(Ordering::Relaxed).clamp(0, 2) }
#[no_mangle]
pub extern "C" fn xg_cfg_set_time_mode(v: i32) -> bool {
    let c = v.clamp(0, 2);
    TIME_DISPLAY_MODE.swap(c, Ordering::AcqRel) != c
}

// --- Anti-Delete fast lock-free accessors ---
#[no_mangle]
pub extern "C" fn xg_cfg_antidelete_enabled() -> bool { ANTIDELETE_ENABLED.load(Ordering::Relaxed) }
#[no_mangle]
pub extern "C" fn xg_cfg_set_antidelete_enabled(v: bool) -> bool { ANTIDELETE_ENABLED.swap(v, Ordering::AcqRel) != v }

#[no_mangle]
pub extern "C" fn xg_cfg_antidelete_self() -> bool { ANTIDELETE_SELF.load(Ordering::Relaxed) }
#[no_mangle]
pub extern "C" fn xg_cfg_set_antidelete_self(v: bool) -> bool { ANTIDELETE_SELF.swap(v, Ordering::AcqRel) != v }

#[no_mangle]
pub extern "C" fn xg_cfg_antidelete_transparency() -> i32 { ANTIDELETE_TRANSPARENCY.load(Ordering::Relaxed).clamp(15, 90) }
#[no_mangle]
pub extern "C" fn xg_cfg_set_antidelete_transparency(v: i32) -> bool {
    let c = v.clamp(15, 90);
    ANTIDELETE_TRANSPARENCY.swap(c, Ordering::AcqRel) != c
}

// --- Liquid Glass 2.0 Optics lock-free accessors ---
#[no_mangle]
pub extern "C" fn xg_cfg_accent_argb() -> u32 { ACCENT_ARGB.load(Ordering::Relaxed) }
#[no_mangle]
pub extern "C" fn xg_cfg_has_explicit_accent() -> bool { HAS_EXPLICIT_ACCENT.load(Ordering::Relaxed) }
#[no_mangle]
pub extern "C" fn xg_cfg_set_accent_argb(argb: u32, explicit: bool) {
    ACCENT_ARGB.store(0xFF00_0000 | (argb & 0x00FF_FFFF), Ordering::Release);
    HAS_EXPLICIT_ACCENT.store(explicit, Ordering::Release);
}

#[no_mangle]
pub extern "C" fn xg_cfg_glass_transparency() -> i32 { GLASS_TRANSPARENCY_PCT.load(Ordering::Relaxed).clamp(15, 85) }
#[no_mangle]
pub extern "C" fn xg_cfg_set_glass_transparency(v: i32) -> bool {
    let c = v.clamp(15, 85);
    GLASS_TRANSPARENCY_PCT.swap(c, Ordering::AcqRel) != c
}

#[no_mangle]
pub extern "C" fn xg_cfg_glass_blur() -> i32 { GLASS_BLUR_PCT.load(Ordering::Relaxed).clamp(25, 150) }
#[no_mangle]
pub extern "C" fn xg_cfg_set_glass_blur(v: i32) -> bool {
    let c = v.clamp(25, 150);
    GLASS_BLUR_PCT.swap(c, Ordering::AcqRel) != c
}

#[no_mangle]
pub extern "C" fn xg_cfg_glass_vibrancy() -> i32 { GLASS_VIBRANCY_PCT.load(Ordering::Relaxed).clamp(80, 165) }
#[no_mangle]
pub extern "C" fn xg_cfg_set_glass_vibrancy(v: i32) -> bool {
    let c = v.clamp(80, 165);
    GLASS_VIBRANCY_PCT.swap(c, Ordering::AcqRel) != c
}

#[no_mangle]
pub extern "C" fn xg_cfg_glass_refract() -> i32 { GLASS_REFRACT_PX.load(Ordering::Relaxed).clamp(0, 4) }
#[no_mangle]
pub extern "C" fn xg_cfg_set_glass_refract(v: i32) -> bool {
    let c = v.clamp(0, 4);
    GLASS_REFRACT_PX.swap(c, Ordering::AcqRel) != c
}

#[no_mangle]
pub extern "C" fn xg_cfg_glass_glow() -> i32 { GLASS_GLOW_PCT.load(Ordering::Relaxed).clamp(35, 160) }
#[no_mangle]
pub extern "C" fn xg_cfg_set_glass_glow(v: i32) -> bool {
    let c = v.clamp(35, 160);
    GLASS_GLOW_PCT.swap(c, Ordering::AcqRel) != c
}

#[no_mangle]
pub extern "C" fn xg_cfg_adaptive_chat_tint() -> bool { ADAPTIVE_CHAT_TINT.load(Ordering::Relaxed) }
#[no_mangle]
pub extern "C" fn xg_cfg_set_adaptive_chat_tint(v: bool) -> bool {
    ADAPTIVE_CHAT_TINT.swap(v, Ordering::AcqRel) != v
}

#[no_mangle]
pub extern "C" fn xg_cfg_reset_design_defaults() {
    ACCENT_ARGB.store(DEFAULT_ACCENT, Ordering::Release);
    HAS_EXPLICIT_ACCENT.store(true, Ordering::Release);
    GLASS_TRANSPARENCY_PCT.store(DEFAULT_TRANSPARENCY_PCT, Ordering::Release);
    GLASS_BLUR_PCT.store(DEFAULT_BLUR_PCT, Ordering::Release);
    GLASS_VIBRANCY_PCT.store(DEFAULT_VIBRANCY_PCT, Ordering::Release);
    GLASS_REFRACT_PX.store(DEFAULT_REFRACT_PX, Ordering::Release);
    GLASS_GLOW_PCT.store(DEFAULT_GLOW_PCT, Ordering::Release);
    ADAPTIVE_CHAT_TINT.store(false, Ordering::Release);
}

#[no_mangle]
pub extern "C" fn xg_settings_save(path_utf8: *const c_char) -> bool {
    if path_utf8.is_null() {
        return false;
    }
    let path_str = match unsafe { CStr::from_ptr(path_utf8) }.to_str() {
        Ok(s) if !s.is_empty() => s,
        _ => return false,
    };
    let path = Path::new(path_str);
    if let Some(parent) = path.parent() {
        let _ = fs::create_dir_all(parent);
    }

    let mut flags: u32 = 0;
    if GHOST_DONT_READ.load(Ordering::Relaxed) { flags |= 1 << 0; }
    if GHOST_ALWAYS_OFFLINE.load(Ordering::Relaxed) { flags |= 1 << 1; }
    if GHOST_HIDE_TYPING.load(Ordering::Relaxed) { flags |= 1 << 2; }
    if SAVE_SELF_DESTRUCT.load(Ordering::Relaxed) { flags |= 1 << 3; }
    if BYPASS_NO_FORWARDS.load(Ordering::Relaxed) { flags |= 1 << 4; }
    if ANTIDELETE_ENABLED.load(Ordering::Relaxed) { flags |= 1 << 5; }
    if ANTIDELETE_SELF.load(Ordering::Relaxed) { flags |= 1 << 6; }
    if HAS_EXPLICIT_ACCENT.load(Ordering::Relaxed) { flags |= 1 << 7; }
    if ADAPTIVE_CHAT_TINT.load(Ordering::Relaxed) { flags |= 1 << 8; }

    let mut buf = Vec::with_capacity(48);
    buf.extend_from_slice(MAGIC_XGS1);
    buf.extend_from_slice(&VERSION_XGS1.to_le_bytes());
    buf.extend_from_slice(&flags.to_le_bytes());
    buf.extend_from_slice(&TIME_DISPLAY_MODE.load(Ordering::Relaxed).to_le_bytes());
    buf.extend_from_slice(&ANTIDELETE_TRANSPARENCY.load(Ordering::Relaxed).to_le_bytes());
    buf.extend_from_slice(&ACCENT_ARGB.load(Ordering::Relaxed).to_le_bytes());
    buf.extend_from_slice(&GLASS_TRANSPARENCY_PCT.load(Ordering::Relaxed).to_le_bytes());
    buf.extend_from_slice(&GLASS_BLUR_PCT.load(Ordering::Relaxed).to_le_bytes());
    buf.extend_from_slice(&GLASS_VIBRANCY_PCT.load(Ordering::Relaxed).to_le_bytes());
    buf.extend_from_slice(&GLASS_REFRACT_PX.load(Ordering::Relaxed).to_le_bytes());
    buf.extend_from_slice(&GLASS_GLOW_PCT.load(Ordering::Relaxed).to_le_bytes());

    let tmp_path = format!("{path_str}.tmp");
    if fs::write(&tmp_path, &buf).is_err() {
        return false;
    }
    if fs::rename(&tmp_path, path).is_err() {
        let _ = fs::remove_file(&tmp_path);
        return false;
    }
    true
}

#[no_mangle]
pub extern "C" fn xg_settings_load(path_utf8: *const c_char) -> bool {
    if path_utf8.is_null() {
        return false;
    }
    let path_str = match unsafe { CStr::from_ptr(path_utf8) }.to_str() {
        Ok(s) if !s.is_empty() => s,
        _ => return false,
    };
    let data = match fs::read(path_str) {
        Ok(b) => b,
        Err(_) => return false,
    };
    if data.len() < 42 || &data[0..4] != MAGIC_XGS1 {
        return false;
    }
    let ver = u16::from_le_bytes([data[4], data[5]]);
    if ver == 0 || ver > VERSION_XGS1 {
        return false;
    }
    let read_u32 = |off: usize| -> u32 {
        u32::from_le_bytes([data[off], data[off + 1], data[off + 2], data[off + 3]])
    };
    let read_i32 = |off: usize| -> i32 {
        i32::from_le_bytes([data[off], data[off + 1], data[off + 2], data[off + 3]])
    };

    let flags = read_u32(6);
    GHOST_DONT_READ.store((flags & (1 << 0)) != 0, Ordering::Release);
    GHOST_ALWAYS_OFFLINE.store((flags & (1 << 1)) != 0, Ordering::Release);
    GHOST_HIDE_TYPING.store((flags & (1 << 2)) != 0, Ordering::Release);
    SAVE_SELF_DESTRUCT.store((flags & (1 << 3)) != 0, Ordering::Release);
    BYPASS_NO_FORWARDS.store((flags & (1 << 4)) != 0, Ordering::Release);
    ANTIDELETE_ENABLED.store((flags & (1 << 5)) != 0, Ordering::Release);
    ANTIDELETE_SELF.store((flags & (1 << 6)) != 0, Ordering::Release);
    TIME_DISPLAY_MODE.store(read_i32(10).clamp(0, 2), Ordering::Release);
    ANTIDELETE_TRANSPARENCY.store(read_i32(14).clamp(15, 90), Ordering::Release);

    if ver >= 3 {
        HAS_EXPLICIT_ACCENT.store((flags & (1 << 7)) != 0, Ordering::Release);
        ADAPTIVE_CHAT_TINT.store((flags & (1 << 8)) != 0, Ordering::Release);
        ACCENT_ARGB.store(0xFF00_0000 | (read_u32(18) & 0x00FF_FFFF), Ordering::Release);
        GLASS_TRANSPARENCY_PCT.store(read_i32(22).clamp(15, 85), Ordering::Release);
        GLASS_BLUR_PCT.store(read_i32(26).clamp(25, 150), Ordering::Release);
        GLASS_VIBRANCY_PCT.store(read_i32(30).clamp(80, 165), Ordering::Release);
        GLASS_REFRACT_PX.store(read_i32(34).clamp(0, 4), Ordering::Release);
        GLASS_GLOW_PCT.store(read_i32(38).clamp(35, 160), Ordering::Release);
    } else {
        // v2 -> v3 upgrade: preserve all Ghost/Privacy/Anti-Delete/Time prefs while
        // switching cleanly to authentic iPhone iOS 26 System Blue Liquid Glass defaults.
        xg_cfg_reset_design_defaults();
        let _ = xg_settings_save(path_utf8);
    }
    true
}

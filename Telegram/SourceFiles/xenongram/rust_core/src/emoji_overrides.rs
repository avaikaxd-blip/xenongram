/// Pure Rust O(1) Emoji Override Store + Lock-Free 64-bit Bloom Filter (`XGE1` binary index).
/// Replaces `xenongram_emoji_overrides.cpp`'s C++ map + QJsonDocument storage.
use crate::XgByteBuffer;
use std::collections::HashMap;
use std::ffi::CStr;
use std::fs;
use std::os::raw::{c_char, c_void};
use std::path::Path;
use std::slice;
use std::sync::atomic::{AtomicBool, AtomicU64, Ordering};
use std::sync::{Mutex, OnceLock};

const MAGIC_XGE1: &[u8; 4] = b"XGE1";

struct EmojiOvEntry {
    label: Vec<u8>,
    updated_at: i64,
    tgs_bytes: Vec<u8>,
}

struct EmojiOvState {
    dir: String,
    entries: HashMap<u64, EmojiOvEntry>,
}

static BLOOM: AtomicU64 = AtomicU64::new(0);
static LOADED: AtomicBool = AtomicBool::new(false);

fn store() -> &'static Mutex<EmojiOvState> {
    static STORE: OnceLock<Mutex<EmojiOvState>> = OnceLock::new();
    STORE.get_or_init(|| {
        Mutex::new(EmojiOvState {
            dir: String::new(),
            entries: HashMap::new(),
        })
    })
}

#[inline(always)]
fn bloom_mask(id: u64) -> u64 {
    let h1 = id.wrapping_mul(11400714819323198485u64) >> 58;
    let h2 = (id ^ (id >> 17)).wrapping_mul(14029467366897019727u64) >> 58;
    (1u64 << h1) | (1u64 << h2)
}

fn rebuild_bloom(map: &HashMap<u64, EmojiOvEntry>) {
    let mut b = 0u64;
    for &id in map.keys() {
        b |= bloom_mask(id);
    }
    BLOOM.store(b, Ordering::Release);
}

fn save_index_locked(state: &EmojiOvState) -> bool {
    if state.dir.is_empty() {
        return false;
    }
    let _ = fs::create_dir_all(&state.dir);
    let mut out = Vec::with_capacity(16 + state.entries.len() * 32);
    out.extend_from_slice(MAGIC_XGE1);
    out.extend_from_slice(&(state.entries.len() as u32).to_le_bytes());
    for (&id, entry) in &state.entries {
        out.extend_from_slice(&id.to_le_bytes());
        out.extend_from_slice(&entry.updated_at.to_le_bytes());
        let l = entry.label.len().min(512) as u16;
        out.extend_from_slice(&l.to_le_bytes());
        out.extend_from_slice(&entry.label[..l as usize]);
    }
    let idx_path = format!("{}/index.bin", state.dir);
    let tmp_path = format!("{idx_path}.tmp");
    if fs::write(&tmp_path, &out).is_err() {
        return false;
    }
    if fs::rename(&tmp_path, &idx_path).is_err() {
        let _ = fs::remove_file(&tmp_path);
        return false;
    }
    true
}

#[no_mangle]
pub extern "C" fn xg_emoji_ov_init_dir(dir_utf8: *const c_char) -> bool {
    if dir_utf8.is_null() {
        return false;
    }
    let dir_str = match unsafe { CStr::from_ptr(dir_utf8) }.to_str() {
        Ok(s) if !s.is_empty() => s.trim_end_matches('/').to_string(),
        _ => return false,
    };
    let mut guard = match store().lock() {
        Ok(g) => g,
        Err(_) => return false,
    };
    if guard.dir == dir_str && LOADED.load(Ordering::Acquire) {
        return true;
    }
    guard.dir = dir_str.clone();
    guard.entries.clear();

    let idx_path = format!("{dir_str}/index.bin");
    if let Ok(data) = fs::read(&idx_path) {
        if data.len() >= 8 && &data[0..4] == MAGIC_XGE1 {
            let count = u32::from_le_bytes([data[4], data[5], data[6], data[7]]) as usize;
            let mut off = 8usize;
            for _ in 0..count.min(4096) {
                if off + 18 > data.len() {
                    break;
                }
                let id = u64::from_le_bytes(data[off..off + 8].try_into().unwrap());
                off += 8;
                let updated_at = i64::from_le_bytes(data[off..off + 8].try_into().unwrap());
                off += 8;
                let label_len = u16::from_le_bytes([data[off], data[off + 1]]) as usize;
                off += 2;
                if off + label_len > data.len() {
                    break;
                }
                let label = data[off..off + label_len].to_vec();
                off += label_len;

                let tgs_path = format!("{dir_str}/{id}.tgs");
                if let Ok(tgs_bytes) = fs::read(&tgs_path) {
                    if !tgs_bytes.is_empty() {
                        guard.entries.insert(id, EmojiOvEntry { label, updated_at, tgs_bytes });
                    }
                }
            }
        }
    }

    rebuild_bloom(&guard.entries);
    LOADED.store(true, Ordering::Release);
    true
}

#[no_mangle]
pub extern "C" fn xg_emoji_ov_has(doc_id: u64) -> bool {
    if doc_id == 0 {
        return false;
    }
    let bloom = BLOOM.load(Ordering::Acquire);
    if bloom == 0 {
        return false;
    }
    let mask = bloom_mask(doc_id);
    if (bloom & mask) != mask {
        return false;
    }
    match store().lock() {
        Ok(g) => g.entries.contains_key(&doc_id),
        Err(_) => false,
    }
}

#[no_mangle]
pub extern "C" fn xg_emoji_ov_get(doc_id: u64) -> XgByteBuffer {
    if !xg_emoji_ov_has(doc_id) {
        return XgByteBuffer::empty();
    }
    let guard = match store().lock() {
        Ok(g) => g,
        Err(_) => return XgByteBuffer::empty(),
    };
    match guard.entries.get(&doc_id) {
        Some(e) if !e.tgs_bytes.is_empty() => XgByteBuffer::from_vec(e.tgs_bytes.clone()),
        _ => XgByteBuffer::empty(),
    }
}

#[no_mangle]
pub extern "C" fn xg_emoji_ov_set(
    doc_id: u64,
    tgs_ptr: *const u8,
    tgs_len: usize,
    label_ptr: *const u8,
    label_len: usize,
    updated_at: i64,
    persist_to_disk: bool,
) -> bool {
    if doc_id == 0 || tgs_ptr.is_null() || tgs_len == 0 || tgs_len > 8 * 1024 * 1024 {
        return false;
    }
    let tgs = unsafe { slice::from_raw_parts(tgs_ptr, tgs_len) }.to_vec();
    let label = if !label_ptr.is_null() && label_len > 0 {
        unsafe { slice::from_raw_parts(label_ptr, label_len.min(512)) }.to_vec()
    } else {
        Vec::new()
    };
    let mut guard = match store().lock() {
        Ok(g) => g,
        Err(_) => return false,
    };
    if persist_to_disk && !guard.dir.is_empty() {
        let _ = fs::create_dir_all(&guard.dir);
        let tgs_path = format!("{}/{doc_id}.tgs", guard.dir);
        let tmp_path = format!("{tgs_path}.tmp");
        if fs::write(&tmp_path, &tgs).is_err() || fs::rename(&tmp_path, Path::new(&tgs_path)).is_err() {
            let _ = fs::remove_file(&tmp_path);
            return false;
        }
    }
    guard.entries.insert(doc_id, EmojiOvEntry { label, updated_at, tgs_bytes: tgs });
    if persist_to_disk {
        save_index_locked(&guard);
    }
    rebuild_bloom(&guard.entries);
    LOADED.store(true, Ordering::Release);
    true
}

#[no_mangle]
pub extern "C" fn xg_emoji_ov_remove(doc_id: u64) -> bool {
    if doc_id == 0 {
        return false;
    }
    let mut guard = match store().lock() {
        Ok(g) => g,
        Err(_) => return false,
    };
    if guard.entries.remove(&doc_id).is_none() {
        return false;
    }
    if !guard.dir.is_empty() {
        let _ = fs::remove_file(format!("{}/{doc_id}.tgs", guard.dir));
        save_index_locked(&guard);
    }
    rebuild_bloom(&guard.entries);
    true
}

#[no_mangle]
pub extern "C" fn xg_emoji_ov_count() -> i32 {
    match store().lock() {
        Ok(g) => g.entries.len() as i32,
        Err(_) => 0,
    }
}

#[no_mangle]
pub extern "C" fn xg_emoji_ov_for_each(
    cb: Option<extern "C" fn(u64, *const u8, usize, i64, i32, *mut c_void)>,
    user_data: *mut c_void,
) -> usize {
    let cb = match cb {
        Some(f) => f,
        None => return 0,
    };
    let guard = match store().lock() {
        Ok(g) => g,
        Err(_) => return 0,
    };
    let mut keys: Vec<u64> = guard.entries.keys().copied().collect();
    keys.sort_unstable();
    for id in &keys {
        if let Some(e) = guard.entries.get(id) {
            cb(
                *id,
                e.label.as_ptr(),
                e.label.len(),
                e.updated_at,
                e.tgs_bytes.len() as i32,
                user_data,
            );
        }
    }
    keys.len()
}

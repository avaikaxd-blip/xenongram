use std::collections::HashMap;
use std::ffi::CStr;
use std::fs;
use std::os::raw::c_char;
use std::path::Path;
use std::sync::{Mutex, OnceLock};

const MAX_ENTRIES: usize = 65536;
const MAGIC: &[u8; 4] = b"XGM1";

struct MsRingStore {
    map: HashMap<(u64, i64), u16>,
    order: Vec<(u64, i64)>,
    head: usize,
    dirty: bool,
}

impl MsRingStore {
    fn new() -> Self {
        Self {
            map: HashMap::with_capacity(4096),
            order: Vec::with_capacity(4096),
            head: 0,
            dirty: false,
        }
    }

    fn put(&mut self, peer_id: u64, msg_id: i64, ms: u16) {
        let ms = ms.min(999);
        let key = (peer_id, msg_id);
        if let Some(existing) = self.map.get_mut(&key) {
            if *existing != ms {
                *existing = ms;
                self.dirty = true;
            }
            return;
        }
        if self.order.len() < MAX_ENTRIES {
            self.order.push(key);
        } else {
            let old_key = self.order[self.head];
            self.map.remove(&old_key);
            self.order[self.head] = key;
            self.head = (self.head + 1) % MAX_ENTRIES;
        }
        self.map.insert(key, ms);
        self.dirty = true;
    }

    fn get(&self, peer_id: u64, msg_id: i64) -> i32 {
        match self.map.get(&(peer_id, msg_id)) {
            Some(&ms) => ms as i32,
            None => -1,
        }
    }

    fn rekey(&mut self, peer_id: u64, old_msg_id: i64, new_msg_id: i64) {
        if let Some(ms) = self.map.remove(&(peer_id, old_msg_id)) {
            self.put(peer_id, new_msg_id, ms);
        }
    }
}

fn store() -> &'static Mutex<MsRingStore> {
    static STORE: OnceLock<Mutex<MsRingStore>> = OnceLock::new();
    STORE.get_or_init(|| Mutex::new(MsRingStore::new()))
}

#[no_mangle]
pub extern "C" fn xg_ms_store_put(peer_id: u64, msg_id: i64, ms: u16) {
    if peer_id == 0 || msg_id == 0 {
        return;
    }
    if let Ok(mut s) = store().lock() {
        s.put(peer_id, msg_id, ms);
    }
}

#[no_mangle]
pub extern "C" fn xg_ms_store_get(peer_id: u64, msg_id: i64) -> i32 {
    if peer_id == 0 || msg_id == 0 {
        return -1;
    }
    if let Ok(s) = store().lock() {
        s.get(peer_id, msg_id)
    } else {
        -1
    }
}

#[no_mangle]
pub extern "C" fn xg_ms_store_rekey(peer_id: u64, old_msg_id: i64, new_msg_id: i64) {
    if peer_id == 0 || old_msg_id == 0 || new_msg_id == 0 || old_msg_id == new_msg_id {
        return;
    }
    if let Ok(mut s) = store().lock() {
        s.rekey(peer_id, old_msg_id, new_msg_id);
    }
}

#[no_mangle]
pub extern "C" fn xg_ms_store_load(path_utf8: *const c_char) -> bool {
    if path_utf8.is_null() {
        return false;
    }
    let path_str = match unsafe { CStr::from_ptr(path_utf8) }.to_str() {
        Ok(s) if !s.is_empty() => s,
        _ => return false,
    };
    let bytes = match fs::read(Path::new(path_str)) {
        Ok(b) => b,
        Err(_) => return false,
    };
    if bytes.len() < 8 || &bytes[0..4] != MAGIC {
        return false;
    }
    let count = u32::from_le_bytes([bytes[4], bytes[5], bytes[6], bytes[7]]) as usize;
    let rec_size = 18usize; // u64 + i64 + u16
    if 8 + count.saturating_mul(rec_size) > bytes.len() {
        return false;
    }
    if let Ok(mut s) = store().lock() {
        let limit = count.min(MAX_ENTRIES);
        for i in 0..limit {
            let off = 8 + i * rec_size;
            let peer = u64::from_le_bytes(bytes[off..off + 8].try_into().unwrap());
            let msg = i64::from_le_bytes(bytes[off + 8..off + 16].try_into().unwrap());
            let ms = u16::from_le_bytes(bytes[off + 16..off + 18].try_into().unwrap());
            s.put(peer, msg, ms);
        }
        s.dirty = false;
        return true;
    }
    false
}

#[no_mangle]
pub extern "C" fn xg_ms_store_save(path_utf8: *const c_char) -> bool {
    if path_utf8.is_null() {
        return false;
    }
    let path_str = match unsafe { CStr::from_ptr(path_utf8) }.to_str() {
        Ok(s) if !s.is_empty() => s,
        _ => return false,
    };
    let snapshot: Vec<(u64, i64, u16)> = {
        let mut s = match store().lock() {
            Ok(g) => g,
            Err(_) => return false,
        };
        if !s.dirty {
            return true;
        }
        s.dirty = false;
        s.map.iter().map(|(&(p, m), &ms)| (p, m, ms)).collect()
    };

    let mut out = Vec::with_capacity(8 + snapshot.len() * 18);
    out.extend_from_slice(MAGIC);
    out.extend_from_slice(&(snapshot.len() as u32).to_le_bytes());
    for (p, m, ms) in snapshot {
        out.extend_from_slice(&p.to_le_bytes());
        out.extend_from_slice(&m.to_le_bytes());
        out.extend_from_slice(&ms.to_le_bytes());
    }
    let tmp = format!("{path_str}.tmp");
    if fs::write(&tmp, &out).is_ok() {
        let _ = fs::rename(&tmp, path_str);
        return true;
    }
    false
}

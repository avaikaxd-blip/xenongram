/// Pure Rust O(1)-indexed binary archive store for Xenongram Anti-Delete (`XGD1` format).
/// Replaces linear vector scanning & full QJsonDocument serialization in `xenongram_deleted_store.cpp`.
use std::collections::HashMap;
use std::ffi::CStr;
use std::fs;
use std::os::raw::c_char;
use std::path::Path;
use std::sync::{Mutex, OnceLock};

const MAX_SNAPSHOTS: usize = 512;
const MAGIC: &[u8; 4] = b"XGD1";

#[derive(Clone)]
struct Snapshot {
    owner_user_id: u64,
    peer_id: u64,
    source_msg_id: i64,
    from_id: u64,
    outgoing: bool,
    date: i64,
    edited_date: i64,
    reply_to_msg_id: i64,
    author_name: String,
    text: String,
    reply_author: String,
    reply_text: String,
}

#[repr(C)]
pub struct XgDeletedSnapshotFFI {
    pub owner_user_id: u64,
    pub peer_id: u64,
    pub source_msg_id: i64,
    pub from_id: u64,
    pub outgoing: bool,
    pub date: i64,
    pub edited_date: i64,
    pub reply_to_msg_id: i64,
    pub author_ptr: *const u8,
    pub author_len: usize,
    pub text_ptr: *const u8,
    pub text_len: usize,
    pub reply_author_ptr: *const u8,
    pub reply_author_len: usize,
    pub reply_text_ptr: *const u8,
    pub reply_text_len: usize,
}

struct DeletedArchive {
    // Key: (owner_user_id, peer_id, source_msg_id) -> index in `items`
    items: Vec<Snapshot>,
    by_key: HashMap<(u64, u64, i64), usize>,
    dirty: bool,
}

impl DeletedArchive {
    fn new() -> Self {
        Self {
            items: Vec::with_capacity(128),
            by_key: HashMap::with_capacity(128),
            dirty: false,
        }
    }

    fn rebuild_index(&mut self) {
        self.by_key.clear();
        for (i, s) in self.items.iter().enumerate() {
            self.by_key.insert((s.owner_user_id, s.peer_id, s.source_msg_id), i);
        }
    }

    fn upsert(&mut self, snap: Snapshot) {
        let key = (snap.owner_user_id, snap.peer_id, snap.source_msg_id);
        if let Some(&idx) = self.by_key.get(&key) {
            self.items[idx] = snap;
            self.dirty = true;
            return;
        }
        let idx = self.items.len();
        self.items.push(snap);
        self.by_key.insert(key, idx);
        if self.items.len() > MAX_SNAPSHOTS {
            let excess = self.items.len() - MAX_SNAPSHOTS;
            self.items.drain(0..excess);
            self.rebuild_index();
        }
        self.dirty = true;
    }

    fn remove_one(&mut self, owner: u64, peer: u64, msg_id: i64) -> bool {
        let key = (owner, peer, msg_id);
        if let Some(idx) = self.by_key.remove(&key) {
            self.items.remove(idx);
            self.rebuild_index();
            self.dirty = true;
            return true;
        }
        false
    }

    fn remove_peer(&mut self, owner: u64, peer: u64) -> bool {
        let old_len = self.items.len();
        self.items.retain(|s| !(s.owner_user_id == owner && s.peer_id == peer));
        if self.items.len() != old_len {
            self.rebuild_index();
            self.dirty = true;
            return true;
        }
        false
    }

    fn clear(&mut self) {
        if !self.items.is_empty() {
            self.items.clear();
            self.by_key.clear();
            self.dirty = true;
        }
    }
}

fn archive() -> &'static Mutex<DeletedArchive> {
    static ARCH: OnceLock<Mutex<DeletedArchive>> = OnceLock::new();
    ARCH.get_or_init(|| Mutex::new(DeletedArchive::new()))
}

unsafe fn bytes_to_string(ptr: *const u8, len: usize) -> String {
    if ptr.is_null() || len == 0 {
        return String::new();
    }
    String::from_utf8_lossy(std::slice::from_raw_parts(ptr, len)).into_owned()
}

fn write_str(out: &mut Vec<u8>, s: &str) {
    let b = s.as_bytes();
    out.extend_from_slice(&(b.len() as u32).to_le_bytes());
    out.extend_from_slice(b);
}

fn read_u64(src: &[u8], pos: &mut usize) -> Option<u64> {
    if *pos + 8 > src.len() { return None; }
    let v = u64::from_le_bytes(src[*pos..*pos + 8].try_into().ok()?);
    *pos += 8;
    Some(v)
}
fn read_i64(src: &[u8], pos: &mut usize) -> Option<i64> {
    if *pos + 8 > src.len() { return None; }
    let v = i64::from_le_bytes(src[*pos..*pos + 8].try_into().ok()?);
    *pos += 8;
    Some(v)
}
fn read_u32(src: &[u8], pos: &mut usize) -> Option<u32> {
    if *pos + 4 > src.len() { return None; }
    let v = u32::from_le_bytes(src[*pos..*pos + 4].try_into().ok()?);
    *pos += 4;
    Some(v)
}
fn read_str(src: &[u8], pos: &mut usize) -> Option<String> {
    let len = read_u32(src, pos)? as usize;
    if *pos + len > src.len() || len > 4 * 1024 * 1024 { return None; }
    let s = String::from_utf8_lossy(&src[*pos..*pos + len]).into_owned();
    *pos += len;
    Some(s)
}

#[no_mangle]
pub extern "C" fn xg_deleted_archive_load(path_utf8: *const c_char) -> bool {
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
    let mut pos = 4usize;
    let count = match read_u32(&bytes, &mut pos) {
        Some(c) => (c as usize).min(MAX_SNAPSHOTS),
        None => return false,
    };
    let mut loaded = Vec::with_capacity(count);
    for _ in 0..count {
        let owner = match read_u64(&bytes, &mut pos) { Some(v) => v, None => break };
        let peer = match read_u64(&bytes, &mut pos) { Some(v) => v, None => break };
        let msg = match read_i64(&bytes, &mut pos) { Some(v) => v, None => break };
        let from = match read_u64(&bytes, &mut pos) { Some(v) => v, None => break };
        if pos >= bytes.len() { break; }
        let out = bytes[pos] != 0;
        pos += 1;
        let date = match read_i64(&bytes, &mut pos) { Some(v) => v, None => break };
        let edited = match read_i64(&bytes, &mut pos) { Some(v) => v, None => break };
        let reply_id = match read_i64(&bytes, &mut pos) { Some(v) => v, None => break };
        let author = match read_str(&bytes, &mut pos) { Some(v) => v, None => break };
        let text = match read_str(&bytes, &mut pos) { Some(v) => v, None => break };
        let r_author = match read_str(&bytes, &mut pos) { Some(v) => v, None => break };
        let r_text = match read_str(&bytes, &mut pos) { Some(v) => v, None => break };
        if peer != 0 && msg != 0 {
            loaded.push(Snapshot {
                owner_user_id: owner,
                peer_id: peer,
                source_msg_id: msg,
                from_id: from,
                outgoing: out,
                date,
                edited_date: edited,
                reply_to_msg_id: reply_id,
                author_name: author,
                text,
                reply_author: r_author,
                reply_text: r_text,
            });
        }
    }
    if let Ok(mut a) = archive().lock() {
        a.items = loaded;
        a.rebuild_index();
        a.dirty = false;
        return true;
    }
    false
}

#[no_mangle]
pub extern "C" fn xg_deleted_archive_save(path_utf8: *const c_char, force: bool) -> bool {
    if path_utf8.is_null() {
        return false;
    }
    let path_str = match unsafe { CStr::from_ptr(path_utf8) }.to_str() {
        Ok(s) if !s.is_empty() => s,
        _ => return false,
    };
    let items: Vec<Snapshot> = {
        let mut a = match archive().lock() {
            Ok(g) => g,
            Err(_) => return false,
        };
        if !force && !a.dirty {
            return true;
        }
        a.dirty = false;
        a.items.clone()
    };
    let mut out = Vec::with_capacity(8 + items.len() * 128);
    out.extend_from_slice(MAGIC);
    out.extend_from_slice(&(items.len() as u32).to_le_bytes());
    for s in &items {
        out.extend_from_slice(&s.owner_user_id.to_le_bytes());
        out.extend_from_slice(&s.peer_id.to_le_bytes());
        out.extend_from_slice(&s.source_msg_id.to_le_bytes());
        out.extend_from_slice(&s.from_id.to_le_bytes());
        out.push(if s.outgoing { 1 } else { 0 });
        out.extend_from_slice(&s.date.to_le_bytes());
        out.extend_from_slice(&s.edited_date.to_le_bytes());
        out.extend_from_slice(&s.reply_to_msg_id.to_le_bytes());
        write_str(&mut out, &s.author_name);
        write_str(&mut out, &s.text);
        write_str(&mut out, &s.reply_author);
        write_str(&mut out, &s.reply_text);
    }
    if let Some(parent) = Path::new(path_str).parent() {
        let _ = fs::create_dir_all(parent);
    }
    let tmp = format!("{path_str}.tmp");
    if fs::write(&tmp, &out).is_ok() {
        let _ = fs::rename(&tmp, path_str);
        return true;
    }
    false
}

#[no_mangle]
pub extern "C" fn xg_deleted_archive_upsert(snap: *const XgDeletedSnapshotFFI) -> bool {
    if snap.is_null() {
        return false;
    }
    let s = unsafe { &*snap };
    if s.peer_id == 0 || s.source_msg_id == 0 {
        return false;
    }
    let item = Snapshot {
        owner_user_id: s.owner_user_id,
        peer_id: s.peer_id,
        source_msg_id: s.source_msg_id,
        from_id: s.from_id,
        outgoing: s.outgoing,
        date: s.date,
        edited_date: s.edited_date,
        reply_to_msg_id: s.reply_to_msg_id,
        author_name: unsafe { bytes_to_string(s.author_ptr, s.author_len) },
        text: unsafe { bytes_to_string(s.text_ptr, s.text_len) },
        reply_author: unsafe { bytes_to_string(s.reply_author_ptr, s.reply_author_len) },
        reply_text: unsafe { bytes_to_string(s.reply_text_ptr, s.reply_text_len) },
    };
    if let Ok(mut a) = archive().lock() {
        a.upsert(item);
        return true;
    }
    false
}

#[no_mangle]
pub extern "C" fn xg_deleted_archive_remove(owner_user_id: u64, peer_id: u64, source_msg_id: i64) -> bool {
    if let Ok(mut a) = archive().lock() {
        return a.remove_one(owner_user_id, peer_id, source_msg_id);
    }
    false
}

#[no_mangle]
pub extern "C" fn xg_deleted_archive_remove_peer(owner_user_id: u64, peer_id: u64) -> bool {
    if let Ok(mut a) = archive().lock() {
        return a.remove_peer(owner_user_id, peer_id);
    }
    false
}

#[no_mangle]
pub extern "C" fn xg_deleted_archive_clear() {
    if let Ok(mut a) = archive().lock() {
        a.clear();
    }
}

#[no_mangle]
pub extern "C" fn xg_deleted_archive_count() -> i32 {
    if let Ok(a) = archive().lock() {
        return a.items.len() as i32;
    }
    0
}

/// Visits all snapshots matching `(owner_user_id, peer_id)` (or all if `peer_id == 0`) via zero-copy callback.
#[no_mangle]
pub extern "C" fn xg_deleted_archive_for_each(
    owner_user_id: u64,
    peer_id: u64,
    cb: Option<extern "C" fn(*const XgDeletedSnapshotFFI, *mut std::ffi::c_void)>,
    user_data: *mut std::ffi::c_void,
) -> usize {
    let cb = match cb {
        Some(f) => f,
        None => return 0,
    };
    let matches: Vec<Snapshot> = {
        let a = match archive().lock() {
            Ok(g) => g,
            Err(_) => return 0,
        };
        a.items
            .iter()
            .filter(|s| (owner_user_id == 0 || s.owner_user_id == owner_user_id)
                && (peer_id == 0 || s.peer_id == peer_id))
            .cloned()
            .collect()
    };
    for s in &matches {
        let ffi = XgDeletedSnapshotFFI {
            owner_user_id: s.owner_user_id,
            peer_id: s.peer_id,
            source_msg_id: s.source_msg_id,
            from_id: s.from_id,
            outgoing: s.outgoing,
            date: s.date,
            edited_date: s.edited_date,
            reply_to_msg_id: s.reply_to_msg_id,
            author_ptr: s.author_name.as_ptr(),
            author_len: s.author_name.len(),
            text_ptr: s.text.as_ptr(),
            text_len: s.text.len(),
            reply_author_ptr: s.reply_author.as_ptr(),
            reply_author_len: s.reply_author.len(),
            reply_text_ptr: s.reply_text.as_ptr(),
            reply_text_len: s.reply_text.len(),
        };
        cb(&ffi, user_data);
    }
    matches.len()
}

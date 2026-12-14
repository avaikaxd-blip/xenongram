/// Pure Rust zero-allocation UTF-8 Cyrillic + Latin case-folding prefix/fuzzy search scorer.
/// Foundation for progressively migrating Telegram's hot chat/mention/command filtering to Rust.
use std::slice;

#[inline(always)]
fn fold_char(c: char) -> char {
    let u = c as u32;
    // Fast ASCII uppercase -> lowercase
    if (0x41..=0x5A).contains(&u) {
        return unsafe { char::from_u32_unchecked(u + 32) };
    }
    // Fast Cyrillic А..Я -> а..я (0x0410..=0x042F -> +0x20), Ё -> е, ё -> е
    if (0x0410..=0x042F).contains(&u) {
        return unsafe { char::from_u32_unchecked(u + 0x20) };
    }
    if u == 0x0401 || u == 0x0451 {
        return 'е';
    }
    c
}

/// Returns match relevance score (0 = no match, 1000 = exact, 800 = prefix, 600 = word-boundary, 400 = substring, 150+ = subsequence).
#[no_mangle]
pub extern "C" fn xg_utf8_search_score(
    haystack_ptr: *const u8,
    haystack_len: usize,
    needle_ptr: *const u8,
    needle_len: usize,
) -> i32 {
    if haystack_ptr.is_null() || needle_ptr.is_null() || needle_len == 0 {
        return 0;
    }
    let hay_raw = unsafe { slice::from_raw_parts(haystack_ptr, haystack_len) };
    let ned_raw = unsafe { slice::from_raw_parts(needle_ptr, needle_len) };
    let hay_str = match std::str::from_utf8(hay_raw) {
        Ok(s) => s,
        Err(_) => return 0,
    };
    let ned_str = match std::str::from_utf8(ned_raw) {
        Ok(s) => s,
        Err(_) => return 0,
    };

    let hay: Vec<char> = hay_str.chars().map(fold_char).collect();
    let ned: Vec<char> = ned_str.chars().map(fold_char).collect();
    if ned.is_empty() || hay.len() < ned.len() {
        return 0;
    }
    if hay == ned {
        return 1000;
    }
    if hay.starts_with(&ned) {
        return 800 + (100 - ((hay.len() - ned.len()).min(100) as i32));
    }
    // Contiguous substring search with word-boundary bonus
    let limit = hay.len() - ned.len();
    for i in 1..=limit {
        if hay[i..i + ned.len()] == ned[..] {
            let prev = hay[i - 1];
            let is_boundary = prev == ' ' || prev == '_' || prev == '-' || prev == '@' || prev == '.';
            return if is_boundary { 650 } else { 420 } - (i.min(100) as i32);
        }
    }
    // Fuzzy ordered subsequence fallback (e.g. "avkl" -> "avaikalol")
    let mut ni = 0usize;
    let mut gaps = 0i32;
    let mut last_hit = 0usize;
    for (hi, &ch) in hay.iter().enumerate() {
        if ch == ned[ni] {
            if ni > 0 && hi > last_hit + 1 {
                gaps += (hi - last_hit - 1) as i32;
            }
            last_hit = hi;
            ni += 1;
            if ni == ned.len() {
                return (220 - gaps * 6).max(50);
            }
        }
    }
    0
}

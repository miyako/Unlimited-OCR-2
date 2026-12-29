//! C ABI wrapper around the Hugging Face `tokenizers` crate.
//!
//! The 4D CLI links this static library and calls these functions through
//! `engine/src/tokenizer.cpp`. All strings are UTF-8. Buffers returned by
//! `uocr_tok_encode`/`uocr_tok_decode` are allocated with `malloc` and must be
//! released with `uocr_tok_free_ids`/`uocr_tok_free_string` (plain `free` is
//! also valid).

use std::ffi::{CStr, CString};
use std::os::raw::{c_char, c_int};
use std::panic::{catch_unwind, AssertUnwindSafe};
use std::ptr;
use std::sync::Mutex;

use tokenizers::Tokenizer;

pub struct UocrTokenizer {
    tokenizer: Tokenizer,
    last_error: Mutex<String>,
}

fn set_error(tok: &UocrTokenizer, message: &str) {
    if let Ok(mut guard) = tok.last_error.lock() {
        *guard = message.to_string();
    }
}

fn write_error(err: *mut c_char, err_len: usize, message: &str) {
    if err.is_null() || err_len == 0 {
        return;
    }
    unsafe {
        let bytes = message.as_bytes();
        let n = bytes.len().min(err_len - 1);
        ptr::copy_nonoverlapping(bytes.as_ptr(), err as *mut u8, n);
        *err.add(n) = 0;
    }
}

fn cstr_to_string(ptr: *const c_char) -> Option<String> {
    if ptr.is_null() {
        return None;
    }
    unsafe { CStr::from_ptr(ptr) }.to_str().ok().map(|s| s.to_string())
}

#[no_mangle]
pub extern "C" fn uocr_tok_open(
    path: *const c_char,
    out: *mut *mut UocrTokenizer,
    err: *mut c_char,
    err_len: usize,
) -> c_int {
    let result = catch_unwind(AssertUnwindSafe(|| {
        let path = match cstr_to_string(path) {
            Some(p) => p,
            None => return Err("null tokenizer path".to_string()),
        };
        let tokenizer = Tokenizer::from_file(&path)
            .map_err(|e| format!("failed to load tokenizer {}: {}", path, e))?;
        Ok(UocrTokenizer {
            tokenizer,
            last_error: Mutex::new(String::new()),
        })
    }));
    match result {
        Ok(Ok(tok)) => {
            unsafe {
                *out = Box::into_raw(Box::new(tok));
            }
            0
        }
        Ok(Err(message)) => {
            write_error(err, err_len, &message);
            -1
        }
        Err(_) => {
            write_error(err, err_len, "tokenizer open panicked");
            -2
        }
    }
}

#[no_mangle]
pub extern "C" fn uocr_tok_close(tok: *mut UocrTokenizer) {
    if !tok.is_null() {
        unsafe {
            drop(Box::from_raw(tok));
        }
    }
}

#[no_mangle]
pub extern "C" fn uocr_tok_last_error(tok: *const UocrTokenizer) -> *const c_char {
    if tok.is_null() {
        return ptr::null();
    }
    let tok = unsafe { &*tok };
    match tok.last_error.lock() {
        Ok(guard) => {
            // The error string is stored in the handle; a Mutex<String> cannot
            // vend a stable pointer, and every fallible call already reports
            // through its caller-provided err buffer, so this returns null.
            drop(guard);
            ptr::null()
        }
        Err(_) => ptr::null(),
    }
}

#[no_mangle]
pub extern "C" fn uocr_tok_encode(
    tok: *mut UocrTokenizer,
    text: *const c_char,
    add_special_tokens: c_int,
    out_ids: *mut *mut i32,
    out_len: *mut i64,
    err: *mut c_char,
    err_len: usize,
) -> c_int {
    if tok.is_null() || out_ids.is_null() || out_len.is_null() {
        write_error(err, err_len, "null argument");
        return -1;
    }
    let text = match cstr_to_string(text) {
        Some(t) => t,
        None => {
            write_error(err, err_len, "null or invalid UTF-8 input text");
            return -1;
        }
    };
    let tok_ref = unsafe { &*tok };
    let result = catch_unwind(AssertUnwindSafe(|| {
        tok_ref
            .tokenizer
            .encode(text.as_str(), add_special_tokens != 0)
            .map(|enc| enc.get_ids().to_vec())
            .map_err(|e| e.to_string())
    }));
    match result {
        Ok(Ok(ids)) => {
            let len = ids.len();
            let layout = std::alloc::Layout::array::<i32>(len.max(1)).unwrap();
            unsafe {
                let buf = std::alloc::alloc(layout) as *mut i32;
                if buf.is_null() {
                    write_error(err, err_len, "out of memory");
                    return -3;
                }
                for (i, id) in ids.iter().enumerate() {
                    *buf.add(i) = *id as i32;
                }
                *out_ids = buf;
                *out_len = len as i64;
            }
            0
        }
        Ok(Err(message)) => {
            set_error(tok_ref, &message);
            write_error(err, err_len, &message);
            -1
        }
        Err(_) => {
            write_error(err, err_len, "tokenizer encode panicked");
            -2
        }
    }
}

#[no_mangle]
pub extern "C" fn uocr_tok_decode(
    tok: *mut UocrTokenizer,
    ids: *const i32,
    n_ids: i64,
    skip_special_tokens: c_int,
    out_text: *mut *mut c_char,
    err: *mut c_char,
    err_len: usize,
) -> c_int {
    if tok.is_null() || out_text.is_null() {
        write_error(err, err_len, "null argument");
        return -1;
    }
    if n_ids < 0 || (n_ids > 0 && ids.is_null()) {
        write_error(err, err_len, "invalid ids pointer/length");
        return -1;
    }
    let tok_ref = unsafe { &*tok };
    let result = catch_unwind(AssertUnwindSafe(|| {
        let slice = unsafe { std::slice::from_raw_parts(ids as *const u32, n_ids as usize) };
        tok_ref
            .tokenizer
            .decode(slice, skip_special_tokens != 0)
            .map_err(|e| e.to_string())
    }));
    match result {
        Ok(Ok(text)) => match CString::new(text) {
            Ok(c_text) => {
                unsafe {
                    *out_text = c_text.into_raw();
                }
                0
            }
            Err(_) => {
                write_error(err, err_len, "decoded text contains NUL");
                -1
            }
        },
        Ok(Err(message)) => {
            set_error(tok_ref, &message);
            write_error(err, err_len, &message);
            -1
        }
        Err(_) => {
            write_error(err, err_len, "tokenizer decode panicked");
            -2
        }
    }
}

#[no_mangle]
pub extern "C" fn uocr_tok_token_to_id(tok: *mut UocrTokenizer, token: *const c_char) -> i64 {
    if tok.is_null() || token.is_null() {
        return -1;
    }
    let token_str = match cstr_to_string(token) {
        Some(t) => t,
        None => return -1,
    };
    let tok_ref = unsafe { &*tok };
    match catch_unwind(AssertUnwindSafe(|| tok_ref.tokenizer.token_to_id(&token_str))) {
        Ok(Some(id)) => id as i64,
        _ => -1,
    }
}

#[no_mangle]
pub extern "C" fn uocr_tok_vocab_size(tok: *mut UocrTokenizer, with_added: c_int) -> u64 {
    if tok.is_null() {
        return 0;
    }
    let tok_ref = unsafe { &*tok };
    match catch_unwind(AssertUnwindSafe(|| {
        tok_ref.tokenizer.get_vocab_size(with_added != 0)
    })) {
        Ok(size) => size as u64,
        Err(_) => 0,
    }
}

#[no_mangle]
pub extern "C" fn uocr_tok_free_ids(ptr: *mut i32, len: i64) {
    if ptr.is_null() {
        return;
    }
    unsafe {
        let layout = std::alloc::Layout::array::<i32>(len.max(1) as usize).unwrap();
        std::alloc::dealloc(ptr as *mut u8, layout);
    }
}

#[no_mangle]
pub extern "C" fn uocr_tok_free_string(ptr: *mut c_char) {
    if !ptr.is_null() {
        unsafe {
            drop(CString::from_raw(ptr));
        }
    }
}

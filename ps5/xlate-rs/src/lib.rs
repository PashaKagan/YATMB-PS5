//! The shader translator in the PS5 title (runtime/platform_ps5/xlate_inproc.c): st-sm86-spirv, the same request and
//! reply lines as `ns2_xlate --serve`, as one call per line on the caller's thread.
use serde_json::Value;
use std::ffi::{c_char, c_int, CStr};
use std::path::Path;

fn handle(line: &str) -> (String, Option<String>) {
    let req: Value = match serde_json::from_str(line) {
        Ok(v) => v,
        Err(e) => return ("?".into(), Some(format!("JsonException: {e}"))),
    };
    let Some(job) = req.get("job").and_then(|v| v.as_object()) else {
        return ("?".into(), Some("InvalidDataException: missing job object".into()));
    };
    let key = job.get("key").and_then(|v| v.as_str()).unwrap_or("?").to_string();
    let Some(out) = req.get("out").and_then(|v| v.as_str()) else {
        return (key, Some("InvalidDataException: missing out path".into()));
    };
    let _ = std::fs::create_dir_all(out);
    match st_sm86_spirv::translate_job_to_dir(job, Path::new(out)) {
        Ok(()) => (key, None),
        Err(e) => (key, Some(format!("TranslateException: {e}"))),
    }
}

/// One request line (NUL-terminated); the reply ("ok <key>" / "fail <key> <message>") in reply[0..cap). 0 when ok.
#[no_mangle]
pub unsafe extern "C" fn st_xlate_line(line: *const c_char, reply: *mut c_char, cap: c_int) -> c_int {
    let line = CStr::from_ptr(line).to_string_lossy();
    let (key, err) = handle(&line);
    let text = match &err {
        None => format!("ok {key}"),
        Some(e) => format!("fail {key} {}", e.lines().next().unwrap_or("")),
    };
    let n = text.len().min(cap.max(1) as usize - 1);
    std::ptr::copy_nonoverlapping(text.as_ptr(), reply as *mut u8, n);
    *reply.add(n) = 0;
    err.is_some() as c_int
}

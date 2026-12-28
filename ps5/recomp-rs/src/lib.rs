//! C entry points of st-recomp for the PS5 builder title (FreeBSD libc ABI, the console's).
use std::ffi::{c_char, c_int, CStr};

/// st_recomp_run(argc, argv): `st-recomp <command> ...` in process; the exit code (0 success).
#[no_mangle]
pub unsafe extern "C" fn st_recomp_run(argc: c_int, argv: *const *const c_char) -> c_int {
    let args: Vec<String> = (0..argc as isize)
        .map(|i| CStr::from_ptr(*argv.offset(i)).to_string_lossy().into_owned())
        .collect();
    match st_cli::run_args(args) {
        Ok(code) => if code == std::process::ExitCode::SUCCESS { 0 } else { 1 },
        Err(e) => {
            let msg = format!("{e:#}");
            eprintln!("st-recomp: {msg}");
            *LAST_ERROR.lock().unwrap_or_else(|p| p.into_inner()) = msg;
            2
        }
    }
}

static LAST_ERROR: std::sync::Mutex<String> = std::sync::Mutex::new(String::new());

/// The message of the last st_recomp_run that failed (2), NUL-terminated into buf; its length.
#[no_mangle]
pub unsafe extern "C" fn st_recomp_last_error(buf: *mut c_char, cap: usize) -> usize {
    let m = LAST_ERROR.lock().unwrap_or_else(|p| p.into_inner());
    if buf.is_null() || cap == 0 { return m.len(); }
    let n = m.len().min(cap - 1);
    std::ptr::copy_nonoverlapping(m.as_ptr(), buf as *mut u8, n);
    *buf.add(n) = 0;
    n
}

/// The generated-file sink: cb(path, text, len, ctx) returns 1 when it took the file (it is then not written).
/// Set once, before the first lift; the callback is called from the lifter's worker threads.
#[no_mangle]
pub extern "C" fn st_recomp_set_sink(
    cb: extern "C" fn(*const c_char, *const c_char, usize, *mut std::ffi::c_void) -> c_int,
    ctx: *mut std::ffi::c_void,
) -> c_int {
    struct Ctx(*mut std::ffi::c_void);
    unsafe impl Send for Ctx {}
    unsafe impl Sync for Ctx {}
    let ctx = Ctx(ctx);
    let f = move |path: &std::path::Path, text: &str| -> bool {
        let p = std::ffi::CString::new(path.to_string_lossy().as_bytes()).unwrap_or_default();
        let c = &ctx;
        cb(p.as_ptr(), text.as_ptr() as *const c_char, text.len(), c.0) != 0
    };
    if st_lifter::emit::OUTPUT_SINK.set(Box::new(f)).is_ok() { 0 } else { 1 }
}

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
        Err(e) => { eprintln!("st-recomp: {e:#}"); 2 }
    }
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

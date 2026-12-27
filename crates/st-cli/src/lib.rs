//! st-recomp as a library: the same commands as the binary, for callers that cannot start a process (the PS5 builder).
#[path = "main.rs"]
mod app;
pub use app::run_args;
#[allow(unused_imports)]
pub(crate) use app::{build, mkw};

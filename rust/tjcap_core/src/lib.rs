#![deny(unsafe_op_in_unsafe_fn)]

pub mod android_protocol;
pub mod coremedia;
pub mod ffi;
pub mod ffi_ios;
pub mod qt_session;

/// ABI version bumped whenever C FFI struct layouts or signatures change incompatibly.
pub const TJCAP_RS_CORE_ABI_VERSION: u32 = 2;

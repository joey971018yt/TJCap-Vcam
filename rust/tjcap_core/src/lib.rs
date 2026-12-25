#![deny(unsafe_op_in_unsafe_fn)]

pub mod android_protocol;
pub mod coremedia;
pub mod diagnostics;
pub mod ffi;
pub mod ffi_image;
pub mod ffi_ios;
pub mod ffi_ipc;
pub mod ffi_phase3;
pub mod image_convert;
pub mod lockdown_plist;
pub mod qt_session;
pub mod shared_ipc_algo;
pub mod updater;

/// ABI version bumped whenever C FFI struct layouts or signatures change incompatibly.
pub const TJCAP_RS_CORE_ABI_VERSION: u32 = 5;

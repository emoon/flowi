//! Pure-Rust ABI types, safe consumer façades, and host adapters for Flowi's
//! versioned plugin services (`flowi.widgets.v1`).

pub mod abi;
pub mod service_api;
pub mod service_host;

/// Plugin-service vtable ABI types and value-return structs for `flowi.widgets.v1`.
pub mod service {
    pub use crate::abi::service::widgets_v1::*;
}

pub use abi::{Color, RawStr, Signal, Vec2};

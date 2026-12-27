//! flowi's api_gen configuration, shared by the regenerate binary and the drift test.
//!
//! flowi has six independent codegen targets: the foundation (`api/core`), the VFS (`api/vfs`),
//! the toolkit API, the two pure-Rust value-type slices (`math_data`, `signal`) shared with
//! `flowi-service-api`, and the versioned plugin service API (`api/plugin`). All are listed here
//! so `cargo regen` produces all of flowi's committed codegen and `cargo regen-check` guards all
//! of it.
//!
//! The foundation and the VFS emit their headers and bindings but no export list: one libflowi
//! exports all three layers, so the toolkit target writes the single list that covers them.
//! `reference_dirs` lets a def resolve the layout of a type it embeds by value from a layer below
//! while emitting nothing for it.

use std::path::{Path, PathBuf};

use api_gen::naming::Naming;
use api_gen::Config;

/// One codegen target: what it is called, which directories it owns, and how to configure it.
pub struct Target {
    /// Human name, used in drift reports.
    pub name: &'static str,
    /// Repo-relative directories this target writes into.
    pub outputs: &'static [&'static str],
    /// The config, with outputs rooted at `out_root`.
    pub config: Config,
}

const SERVICE_MATH_DATA: &str = "math_data";
const SERVICE_SIGNAL: &str = "signal";

fn core_target(repo: &Path, out_root: &Path) -> Target {
    Target {
        name: "core API",
        outputs: &[
            "include/flowi/arena",
            "include/flowi/core",
            "include/flowi/heap",
            "include/flowi/path",
            "include/flowi/string",
            "rust/flowi/src/sys/foundation",
        ],
        config: Config {
            naming: Naming::new("Fl", "fl"),
            api_dir: repo.join("api/core"),
            c_include_root: Some(out_root.join("include/flowi")),
            c_include_prefix: Some("flowi".to_owned()),
            c_extern_c: true,
            rust_dir: Some(out_root.join("rust/flowi/src/sys/foundation")),
            rust_root: Some("crate::sys".to_owned()),
            rust_allow_dead_code: true,
            rust_exclude: vec![SERVICE_MATH_DATA.to_owned()],
            gen_script: Some("cargo regen".to_owned()),
            ..Default::default()
        },
    }
}

fn vfs_target(repo: &Path, out_root: &Path) -> Target {
    Target {
        name: "VFS API",
        outputs: &["include/flowi/vfs", "rust/flowi/src/sys/vfs_abi"],
        config: Config {
            naming: Naming::new("Fl", "fl"),
            api_dir: repo.join("api/vfs"),
            reference_dirs: vec![repo.join("api/core")],
            c_include_root: Some(out_root.join("include/flowi")),
            c_include_prefix: Some("flowi".to_owned()),
            c_extern_c: true,
            rust_dir: Some(out_root.join("rust/flowi/src/sys/vfs_abi")),
            rust_root: Some("crate::sys".to_owned()),
            rust_allow_dead_code: true,
            gen_script: Some("cargo regen".to_owned()),
            ..Default::default()
        },
    }
}

fn toolkit_target(repo: &Path, out_root: &Path) -> Target {
    Target {
        name: "toolkit API",
        outputs: &[
            "include/flowi/app",
            "include/flowi/platform",
            "include/flowi/ui",
            "rust/flowi/src/sys/toolkit",
            "rust/flowi/src/generated",
            "src/exports",
        ],
        config: Config {
            naming: Naming::new("Fl", "fl"),
            api_dir: repo.join("api"),
            reference_dirs: vec![repo.join("api/core"), repo.join("api/vfs")],
            c_include_root: Some(out_root.join("include/flowi")),
            c_include_prefix: Some("flowi".to_owned()),
            c_extern_c: true,
            rust_dir: Some(out_root.join("rust/flowi/src/sys/toolkit")),
            facade_dir: Some(out_root.join("rust/flowi/src/generated")),
            facade_raw_path: Some("crate::sys".to_owned()),
            facade_frame_guard: Some("crate::frame_thread::frame_thread_guard".to_owned()),
            facade_open_frame_guard: Some("crate::frame_thread::open_frame_guard".to_owned()),
            facade_live_context_guard: Some(
                "crate::frame_thread::ui_context_or_open_frame_guard".to_owned(),
            ),
            facade_allow_dead_code: Some(false),
            export_dir: Some(out_root.join("src/exports")),
            // One libflowi exports the foundation and the VFS beside the toolkit, so
            // their defs' symbols and the hand-written headers' share one list.
            export_include_references: true,
            export_extra_symbol_files: vec![
                repo.join("tools/codegen/exports/handwritten.txt"),
                repo.join("tools/codegen/exports/rust_facade.txt"),
            ],
            rust_root: Some("crate::sys".to_owned()),
            rust_allow_dead_code: true,
            rust_exclude: vec![SERVICE_SIGNAL.to_owned()],
            gen_script: Some("cargo regen".to_owned()),
            ..Default::default()
        },
    }
}

struct ServiceSliceSpec {
    name: &'static str,
    outputs: &'static [&'static str],
    api_dir: PathBuf,
    reference_dirs: Vec<PathBuf>,
    module: &'static str,
}

fn service_slice_target(spec: ServiceSliceSpec, out_root: &Path) -> Target {
    Target {
        name: spec.name,
        outputs: spec.outputs,
        config: Config {
            naming: Naming::new("Fl", "fl"),
            api_dir: spec.api_dir,
            reference_dirs: spec.reference_dirs,
            rust_dir: Some(out_root.join(spec.outputs[0])),
            rust_root: Some("crate::abi".to_owned()),
            rust_allow_dead_code: true,
            rust_only: vec![spec.module.to_owned()],
            gen_script: Some("cargo regen".to_owned()),
            ..Default::default()
        },
    }
}

fn plugin_service_target(repo: &Path, out_root: &Path) -> Target {
    Target {
        name: "plugin service API",
        outputs: &[
            "include/flowi/service",
            "rust/flowi-service-api/src/abi/service",
            "rust/flowi-service-api/src/service_api",
            "rust/flowi-service-api/src/service_host",
        ],
        config: Config {
            naming: Naming::new("Fl", "fl"),
            api_dir: repo.join("api/plugin"),
            reference_dirs: vec![
                repo.join("api/core"),
                repo.join("api/vfs"),
                repo.join("api"),
            ],
            c_include_root: Some(out_root.join("include/flowi")),
            c_include_prefix: Some("flowi".to_owned()),
            c_extern_c: true,
            c_layout_asserts: true,
            rust_dir: Some(out_root.join("rust/flowi-service-api/src/abi/service")),
            rust_root: Some("crate::abi".to_owned()),
            facade_dir: Some(out_root.join("rust/flowi-service-api/src/service_api")),
            facade_raw_path: Some("crate::abi".to_owned()),
            vtable_host_dir: Some(out_root.join("rust/flowi-service-api/src/service_host")),
            vtable_host_raw_path: Some("crate::abi".to_owned()),
            vtable_host_shared_path: Some("crate::service_api".to_owned()),
            rust_allow_dead_code: true,
            gen_script: Some("cargo regen".to_owned()),
            ..Default::default()
        },
    }
}

/// Every codegen target, with outputs rooted at `out_root`. The IDL always comes from
/// `repo`; the two roots are the same tree for a real regeneration, and differ only for the
/// drift test, which writes to a temp dir and compares.
pub fn targets(repo: &Path, out_root: &Path) -> Vec<Target> {
    vec![
        core_target(repo, out_root),
        vfs_target(repo, out_root),
        toolkit_target(repo, out_root),
        service_slice_target(
            ServiceSliceSpec {
                name: "service math_data types",
                outputs: &["rust/flowi-service-api/src/abi/foundation"],
                api_dir: repo.join("api/core"),
                reference_dirs: Vec::new(),
                module: SERVICE_MATH_DATA,
            },
            out_root,
        ),
        service_slice_target(
            ServiceSliceSpec {
                name: "service signal type",
                outputs: &["rust/flowi-service-api/src/abi/toolkit"],
                api_dir: repo.join("api"),
                reference_dirs: vec![repo.join("api/core"), repo.join("api/vfs")],
                module: SERVICE_SIGNAL,
            },
            out_root,
        ),
        plugin_service_target(repo, out_root),
    ]
}

/// The repository root, one level above this crate.
pub fn repo_root() -> PathBuf {
    Path::new(env!("CARGO_MANIFEST_DIR"))
        .ancestors()
        .nth(2)
        .expect("tools/codegen/ sits two levels below the repo root")
        .to_path_buf()
}

//! Integration tests for `flowi.widgets.v1` consuming the generated vtable,
//! safe borrowed configs, host adapter, and policy hooks with C and Rust plugins.

use std::process::Command;
use std::sync::Mutex;

static APP_LOCK: Mutex<()> = Mutex::new(());

use flowi::service::{CheckboxResult, SliderFloatResult, SliderIntResult, WIDGETS_V1_SERVICE_NAME};
use flowi::service_api::widgets_v1::{
    PluginCheckboxConfig as ApiCheckboxConfig, PluginSliderConfig as ApiSliderConfig,
    PluginWidgetConfig as ApiWidgetConfig, WidgetsV1,
};
use flowi::service_host::widgets_v1::{
    PluginCheckboxConfig as HostCheckboxConfig, PluginSliderConfig as HostSliderConfig,
    PluginWidgetConfig as HostWidgetConfig, WidgetsV1Adapter, WidgetsV1Host, WidgetsV1Policy,
};
use flowi::{
    Application, Checkbox, CheckboxConfig, Color, EmbeddedSettings, Focusable, Slider,
    SliderConfig, WidgetConfig, WidgetSize, WidgetVariant,
};

struct PanelHost {
    panel_id: u32,
    panic_next: bool,
    emitted_ids: Vec<String>,
}

impl PanelHost {
    fn scoped_id(&mut self, label: &str, id_override: &str) -> String {
        let key = if id_override.is_empty() {
            label
        } else {
            id_override
        };
        let scoped = format!("pd_p{}_{key}", self.panel_id);
        self.emitted_ids.push(scoped.clone());
        scoped
    }

    fn decode_variant(raw: u32) -> WidgetVariant {
        match raw {
            1 => WidgetVariant::Outline,
            2 => WidgetVariant::Ghost,
            3 => WidgetVariant::Soft,
            _ => WidgetVariant::Solid,
        }
    }

    fn decode_size(raw: u32) -> WidgetSize {
        match raw {
            1 => WidgetSize::SM,
            2 => WidgetSize::MD,
            3 => WidgetSize::LG,
            _ => WidgetSize::Default,
        }
    }

    fn decode_focusable(raw: u32) -> Focusable {
        match raw {
            1 => Focusable::Yes,
            2 => Focusable::No,
            _ => Focusable::Default,
        }
    }

    fn lower_widget<'a>(cfg: HostWidgetConfig<'_>, scoped_id: &'a str) -> WidgetConfig<'a> {
        WidgetConfig {
            id_override: scoped_id,
            color: cfg.color,
            text_color: cfg.text_color,
            variant: Self::decode_variant(cfg.variant),
            size: Self::decode_size(cfg.size),
            child_padding: cfg.child_padding,
            focusable: Self::decode_focusable(cfg.focusable),
            auto_focus: cfg.auto_focus,
            tab_index: cfg.tab_index,
            theme_override: None,
        }
    }
    fn lower_slider<'a>(cfg: HostSliderConfig<'a>, scoped_id: &'a str) -> SliderConfig<'a> {
        SliderConfig {
            format: cfg.format,
            step: cfg.step,
            logarithmic: cfg.logarithmic,
            vertical: cfg.vertical,
            track_height: cfg.track_height,
            thumb_size: cfg.thumb_size,
            widget: Self::lower_widget(cfg.widget, scoped_id),
        }
    }
}

impl WidgetsV1Host for PanelHost {
    fn checkbox(
        &mut self,
        label: &str,
        mut checked: bool,
        config: HostCheckboxConfig<'_>,
    ) -> CheckboxResult {
        if self.panic_next {
            panic!("plugin host boom");
        }
        let scoped_id = self.scoped_id(label, config.widget.id_override);
        let signal = Checkbox::new(
            label,
            &mut checked,
            CheckboxConfig {
                label_on_left: config.label_on_left,
                widget: Self::lower_widget(config.widget, &scoped_id),
            },
        );
        CheckboxResult { signal, checked }
    }

    fn slider_float(
        &mut self,
        label: &str,
        mut value: f32,
        min: f32,
        max: f32,
        config: HostSliderConfig<'_>,
    ) -> SliderFloatResult {
        let scoped_id = self.scoped_id(label, config.widget.id_override);
        let signal = Slider::float(
            label,
            &mut value,
            min,
            max,
            Self::lower_slider(config, &scoped_id),
        );
        SliderFloatResult { signal, value }
    }

    fn slider_int(
        &mut self,
        label: &str,
        mut value: i32,
        min: i32,
        max: i32,
        config: HostSliderConfig<'_>,
    ) -> SliderIntResult {
        let scoped_id = self.scoped_id(label, config.widget.id_override);
        let signal = Slider::int(
            label,
            &mut value,
            min,
            max,
            Self::lower_slider(config, &scoped_id),
        );
        SliderIntResult { signal, value }
    }
}

struct PanelPolicy {
    in_frame: bool,
    remaining_budget: usize,
    denied_calls: usize,
    panics: usize,
}

impl WidgetsV1Policy for PanelPolicy {
    fn allow_call(&mut self, _slot: &'static str) -> bool {
        if !self.in_frame || self.remaining_budget == 0 {
            self.denied_calls += 1;
            return false;
        }
        self.remaining_budget -= 1;
        true
    }

    fn on_panic(&mut self, _slot: &'static str) {
        self.panics += 1;
    }
}

fn empty_widget_cfg(id_override: &str) -> ApiWidgetConfig<'_> {
    ApiWidgetConfig {
        id_override,
        color: Color {
            r: 0,
            g: 0,
            b: 0,
            a: 0,
        },
        text_color: Color {
            r: 0,
            g: 0,
            b: 0,
            a: 0,
        },
        variant: WidgetVariant::Solid as u32,
        size: WidgetSize::Default as u32,
        child_padding: 0,
        focusable: Focusable::Default as u32,
        auto_focus: false,
        tab_index: 0,
    }
}

fn new_adapter(
    panel_id: u32,
    in_frame: bool,
    budget: usize,
) -> WidgetsV1Adapter<PanelHost, PanelPolicy> {
    WidgetsV1Adapter::new(
        PanelHost {
            panel_id,
            panic_next: false,
            emitted_ids: Vec::new(),
        },
        PanelPolicy {
            in_frame,
            remaining_budget: budget,
            denied_calls: 0,
            panics: 0,
        },
    )
}

fn default_slider_cfg<'a>(format: &'a str, id_override: &'a str) -> ApiSliderConfig<'a> {
    ApiSliderConfig {
        format,
        step: 0.0,
        logarithmic: false,
        vertical: false,
        track_height: 0.0,
        thumb_size: 0.0,
        widget: empty_widget_cfg(id_override),
    }
}

#[test]
fn widgets_v1_rust_plugin_and_host_policy_work_in_real_frame() {
    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    assert_eq!(WidgetsV1::SERVICE_NAME, "flowi.widgets.v1");
    assert_eq!(WIDGETS_V1_SERVICE_NAME, "flowi.widgets.v1");

    let mut app = Application::embedded(EmbeddedSettings::new(320, 240)).expect("embedded app");
    let mut adapter = new_adapter(7, false, 3);
    let cb_cfg = ApiCheckboxConfig {
        label_on_left: false,
        widget: empty_widget_cfg(""),
    };
    let sl_cfg = default_slider_cfg("%s%n", "gain");

    // SAFETY: vtable does not outlive the closure and is called serialized on the owning thread.
    unsafe {
        adapter.with_vtable(|raw| {
            let res = WidgetsV1::from_raw(raw).checkbox("Denied", true, cb_cfg);
            assert!(res.checked && !res.signal.clicked);
        });
    }
    assert_eq!(adapter.policy.denied_calls, 1);
    assert!(adapter.host.emitted_ids.is_empty());

    app.begin_frame(1.0 / 60.0);
    adapter.policy.in_frame = true;
    // SAFETY: vtable does not outlive the closure and is called serialized on the owning thread.
    unsafe {
        adapter.with_vtable(|raw| {
            let plugin = WidgetsV1::from_raw(raw);
            assert!(plugin.checkbox("Mute", true, cb_cfg).checked);
            assert!((plugin.slider_float("Gain", 0.5, 0.0, 1.0, sl_cfg).value - 0.5).abs() < 1e-6);
            let int_cfg = default_slider_cfg("%s%n", "voices");
            assert_eq!(plugin.slider_int("Voices", 4, 1, 16, int_cfg).value, 4);
            let over = plugin.checkbox("OverBudget", true, cb_cfg);
            assert!(over.checked && !over.signal.clicked);
        });
    }
    app.end_frame();
    assert_eq!(
        adapter.host.emitted_ids,
        vec!["pd_p7_Mute", "pd_p7_gain", "pd_p7_voices"]
    );
    assert_eq!(adapter.policy.denied_calls, 2);

    adapter.policy.remaining_budget = 1;
    adapter.host.panic_next = true;
    // SAFETY: vtable does not outlive the closure and is called serialized on the owning thread.
    unsafe {
        adapter.with_vtable(|raw| {
            let res = WidgetsV1::from_raw(raw).checkbox("Panic", true, cb_cfg);
            assert!(res.checked && !res.signal.clicked);
        });
    }
    assert_eq!(adapter.policy.panics, 1);
}

#[cfg(unix)]
mod dl {
    use core::ffi::{c_char, c_int, c_void};

    pub const RTLD_NOW: c_int = 2;

    extern "C" {
        pub fn dlopen(filename: *const c_char, flags: c_int) -> *mut c_void;
        pub fn dlsym(handle: *mut c_void, symbol: *const c_char) -> *mut c_void;
        pub fn dlclose(handle: *mut c_void) -> c_int;
    }
}

fn find_c_compiler() -> Option<&'static str> {
    ["cc", "clang", "gcc"].into_iter().find(|c| {
        Command::new(c)
            .arg("--version")
            .output()
            .is_ok_and(|o| o.status.success())
    })
}

fn write_c_plugin_probe(path: &std::path::Path) {
    std::fs::write(
        path,
        r#"
#include <flowi/service/widgets_v1.h>

int plugin_draw(const FlWidgetsV1* ui) {
    FlPluginCheckboxConfig cb_cfg = { 0 };
    cb_cfg.widget.variant = 99;
    cb_cfg.widget.size = 77;
    cb_cfg.widget.focusable = 55;
    FlPluginSliderConfig sl_f_cfg = { 0 };
    FlPluginSliderConfig sl_i_cfg = { 0 };
    FlString cb_label = { "CEnable", 7, 1, 1 };
    FlString f_label = { "CGain", 5, 1, 1 };
    FlString i_label = { "CVoices", 7, 1, 1 };
    FlCheckboxResult cb = fl_w1_checkbox(ui, cb_label, true, cb_cfg);
    FlSliderFloatResult fsl = fl_w1_slider_float(ui, f_label, 0.25f, 0.0f, 1.0f, sl_f_cfg);
    FlSliderIntResult isl = fl_w1_slider_int(ui, i_label, 2, 0, 10, sl_i_cfg);
    return (cb.checked ? 1 : 0) + (fsl.value > 0.2f ? 2 : 0) + (isl.value == 2 ? 4 : 0);
}
"#,
    )
    .expect("write probe");
}

fn compile_c_plugin(cc: &str, args: &[&str], label: &str) {
    let output = Command::new(cc).args(args).output().expect("invoke cc");
    assert!(
        output.status.success(),
        "{cc} {label} failed:\n{}",
        String::from_utf8_lossy(&output.stderr)
    );
}

#[cfg(unix)]
fn run_c_plugin_in_frame(
    cc: &str,
    include_dir: &std::path::Path,
    probe: &std::path::Path,
    so_path: &std::path::Path,
) {
    compile_c_plugin(
        cc,
        &[
            "-std=c11",
            "-Wall",
            "-Wextra",
            "-Wpedantic",
            "-Werror",
            "-shared",
            "-fPIC",
            "-I",
            include_dir.to_str().unwrap(),
            probe.to_str().unwrap(),
            "-o",
            so_path.to_str().unwrap(),
        ],
        "shared object",
    );
    let so_cstr = std::ffi::CString::new(so_path.to_str().unwrap()).unwrap();
    // SAFETY: so_path was just compiled from the probe above and defines `plugin_draw`.
    let (handle, func) = unsafe {
        let h = dl::dlopen(so_cstr.as_ptr(), dl::RTLD_NOW);
        assert!(!h.is_null(), "dlopen failed");
        let sym = dl::dlsym(h, c"plugin_draw".as_ptr());
        assert!(!sym.is_null(), "dlsym failed");
        let f: unsafe extern "C" fn(*const flowi::service::WidgetsV1) -> core::ffi::c_int =
            core::mem::transmute(sym);
        (h, f)
    };

    let _guard = APP_LOCK.lock().unwrap_or_else(|e| e.into_inner());
    let mut app = Application::embedded(EmbeddedSettings::new(320, 240)).expect("embedded app");
    let mut adapter = new_adapter(9, true, 10);
    app.begin_frame(1.0 / 60.0);
    // SAFETY: vtable lives for the call, is called serialized on this thread, and probe matches ABI.
    let rc = unsafe { adapter.with_vtable(|raw| func(raw)) };
    app.end_frame();
    assert_eq!(rc, 7);
    assert_eq!(
        adapter.host.emitted_ids,
        vec!["pd_p9_CEnable", "pd_p9_CGain", "pd_p9_CVoices"]
    );
    // SAFETY: handle was opened with dlopen above and no pointers into it remain live.
    unsafe {
        dl::dlclose(handle);
    }
}

#[test]
fn widgets_v1_c_plugin_compiles_strictly_c11_c23_and_executes() {
    let Some(cc) = find_c_compiler() else {
        return;
    };
    let repo = std::path::Path::new(env!("CARGO_MANIFEST_DIR"))
        .ancestors()
        .nth(2)
        .expect("repo root");
    let include_dir = repo.join("include");
    let temp = std::env::temp_dir().join(format!("flowi_widgets_v1_c_{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&temp);
    std::fs::create_dir_all(&temp).expect("temp dir");
    let probe = temp.join("c_plugin.c");
    write_c_plugin_probe(&probe);
    let obj = temp.join("c_plugin.o");
    for std_flag in ["-std=c11", "-std=c23"] {
        compile_c_plugin(
            cc,
            &[
                std_flag,
                "-Wall",
                "-Wextra",
                "-Wpedantic",
                "-Werror",
                "-I",
                include_dir.to_str().unwrap(),
                "-c",
                probe.to_str().unwrap(),
                "-o",
                obj.to_str().unwrap(),
            ],
            std_flag,
        );
    }
    #[cfg(unix)]
    run_c_plugin_in_frame(cc, &include_dir, &probe, &temp.join("libc_plugin.so"));
    let _ = std::fs::remove_dir_all(&temp);
}

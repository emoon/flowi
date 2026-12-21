//! Pure-Rust (Miri-safe) round-trip tests for `flowi.widgets.v1` without linking `libflowi`.

use flowi_service_api::service::{
    CheckboxResult, PluginSliderConfig as RawSliderConfig, SliderFloatResult, SliderIntResult,
    WIDGETS_V1_SERVICE_NAME,
};
use flowi_service_api::service_api::widgets_v1::{
    PluginCheckboxConfig, PluginSliderConfig, PluginWidgetConfig, WidgetsV1,
};
use flowi_service_api::service_host::widgets_v1::{
    PluginCheckboxConfig as HostCheckboxConfig, PluginSliderConfig as HostSliderConfig,
    PluginWidgetConfig as HostWidgetConfig, WidgetsV1Adapter, WidgetsV1Host, WidgetsV1Policy,
};
use flowi_service_api::{RawStr, Signal};

const _: fn(PluginWidgetConfig<'_>) -> HostWidgetConfig<'_> = |c| c;
const _: fn(PluginCheckboxConfig<'_>) -> HostCheckboxConfig<'_> = |c| c;
const _: fn(PluginSliderConfig<'_>) -> HostSliderConfig<'_> = |c| c;

fn empty_signal() -> Signal {
    // SAFETY: `Signal` is `#[repr(C)]` plain bools/u32/Vec2; all-zero is valid.
    unsafe { core::mem::zeroed() }
}

struct PanickingPayload;

impl Drop for PanickingPayload {
    fn drop(&mut self) {
        panic!("drop panic");
    }
}

struct MockHost {
    calls: Vec<String>,
    panic_next: bool,
    panic_payload: bool,
    last_format: String,
    last_id: String,
}

impl MockHost {
    fn new() -> Self {
        Self {
            calls: Vec::new(),
            panic_next: false,
            panic_payload: false,
            last_format: String::new(),
            last_id: String::new(),
        }
    }

    fn record_slider(&mut self, call: String, config: HostSliderConfig<'_>) -> Signal {
        self.calls.push(call);
        self.last_format = config.format.to_owned();
        self.last_id = config.widget.id_override.to_owned();
        empty_signal()
    }
}

impl WidgetsV1Host for MockHost {
    fn checkbox(
        &mut self,
        label: &str,
        checked: bool,
        config: HostCheckboxConfig<'_>,
    ) -> CheckboxResult {
        self.calls.push(format!("checkbox:{label}"));
        self.last_id = config.widget.id_override.to_owned();
        if self.panic_payload {
            std::panic::panic_any(PanickingPayload);
        }
        if self.panic_next {
            panic!("host boom");
        }
        let mut signal = empty_signal();
        signal.clicked = true;
        CheckboxResult {
            signal,
            checked: !checked,
        }
    }

    fn slider_float(
        &mut self,
        label: &str,
        value: f32,
        min: f32,
        max: f32,
        config: HostSliderConfig<'_>,
    ) -> SliderFloatResult {
        let mut signal = self.record_slider(format!("slider_float:{label}"), config);
        signal.hovered = true;
        SliderFloatResult {
            signal,
            value: (value + config.step).clamp(min, max),
        }
    }

    fn slider_int(
        &mut self,
        label: &str,
        value: i32,
        min: i32,
        max: i32,
        config: HostSliderConfig<'_>,
    ) -> SliderIntResult {
        let mut signal = self.record_slider(format!("slider_int:{label}"), config);
        signal.focused = true;
        SliderIntResult {
            signal,
            value: (value + 1).clamp(min, max),
        }
    }
}

struct MockPolicy {
    allow: bool,
    panic_on_hook: bool,
    denied: usize,
    panics: usize,
}

impl WidgetsV1Policy for MockPolicy {
    fn allow_call(&mut self, _slot: &'static str) -> bool {
        if !self.allow {
            self.denied += 1;
            return false;
        }
        true
    }

    fn on_panic(&mut self, _slot: &'static str) {
        self.panics += 1;
        if self.panic_on_hook {
            std::panic::panic_any(PanickingPayload);
        }
    }
}

fn new_adapter() -> WidgetsV1Adapter<MockHost, MockPolicy> {
    WidgetsV1Adapter::new(
        MockHost::new(),
        MockPolicy {
            allow: true,
            panic_on_hook: false,
            denied: 0,
            panics: 0,
        },
    )
}

#[test]
fn round_trips_shared_default_configs() {
    assert_eq!(WidgetsV1::SERVICE_NAME, WIDGETS_V1_SERVICE_NAME);

    let mut adapter = new_adapter();
    let cb_cfg = PluginCheckboxConfig {
        widget: PluginWidgetConfig {
            id_override: "mute",
            ..Default::default()
        },
        ..Default::default()
    };
    let sl_cfg = PluginSliderConfig {
        format: "%.1f dB",
        step: 1.0,
        widget: PluginWidgetConfig {
            id_override: "gain",
            ..Default::default()
        },
        ..Default::default()
    };
    let int_cfg = PluginSliderConfig {
        format: "%d",
        ..Default::default()
    };

    // SAFETY: vtable does not outlive the closure and is called serialized on this thread.
    unsafe {
        adapter.with_vtable(|raw| {
            let api = WidgetsV1::from_raw(raw);

            let cb = api.checkbox("Mute", false, cb_cfg);
            assert!(cb.signal.clicked && cb.checked);

            let fl = api.slider_float("Gain", 0.5, 0.0, 2.0, sl_cfg);
            assert!(fl.signal.hovered && (fl.value - 1.5).abs() < 1e-6);

            let iv = api.slider_int("Voices", 4, 1, 16, int_cfg);
            assert!(iv.signal.focused && iv.value == 5);
        });
    }
    assert_eq!(
        adapter.host.calls,
        vec!["checkbox:Mute", "slider_float:Gain", "slider_int:Voices"]
    );
    assert_eq!(adapter.host.last_format, "%d");
    assert_eq!(adapter.host.last_id, "");
}

#[test]
fn policy_denial_host_panic_and_null_ctx_preserve_out_value() {
    let mut adapter = new_adapter();
    let cb_cfg = PluginCheckboxConfig::default();

    adapter.policy.allow = false;
    // SAFETY: same single-threaded scoped vtable contract.
    unsafe {
        adapter.with_vtable(|raw| {
            let res = WidgetsV1::from_raw(raw).checkbox("Denied", true, cb_cfg);
            assert!(res.checked && !res.signal.clicked);
        });
    }
    assert_eq!(adapter.policy.denied, 1);
    assert!(adapter.host.calls.is_empty());

    adapter.policy.allow = true;
    adapter.host.panic_next = true;
    // SAFETY: same single-threaded scoped vtable contract.
    unsafe {
        adapter.with_vtable(|raw| {
            let res = WidgetsV1::from_raw(raw).checkbox("Boom", true, cb_cfg);
            assert!(res.checked && !res.signal.clicked);
        });
    }
    assert_eq!(adapter.policy.panics, 1);

    // SAFETY: passing null ctx exercises the explicit null guard in the generated trampoline.
    unsafe {
        adapter.with_vtable(|raw| {
            let raw_sl: RawSliderConfig = core::mem::zeroed();
            let res =
                (raw.slider_float)(core::ptr::null_mut(), RawStr::EMPTY, 0.75, 0.0, 1.0, raw_sl);
            assert!(!res.signal.hovered && (res.value - 0.75).abs() < 1e-6);
        });
    }
}

#[test]
#[cfg_attr(
    miri,
    ignore = "drop_swallowing_panic intentionally forgets a panicking Drop payload to avoid aborting"
)]
fn panicking_drop_payload_and_hook_do_not_abort() {
    let mut adapter = new_adapter();
    adapter.host.panic_payload = true;
    adapter.policy.panic_on_hook = true;
    let cb_cfg = PluginCheckboxConfig::default();
    // SAFETY: same single-threaded scoped vtable contract.
    unsafe {
        adapter.with_vtable(|raw| {
            let res = WidgetsV1::from_raw(raw).checkbox("DoubleBoom", true, cb_cfg);
            assert!(res.checked && !res.signal.clicked);
        });
    }
    assert_eq!(adapter.policy.panics, 1);
}

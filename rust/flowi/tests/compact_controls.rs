use flowi::{
    col, element_state, grow, row, Application, Checkbox, CheckboxConfig, ElementState, TextInput,
    TextInputConfig, WidgetConfig,
};

mod common;

struct Probe {
    cb_a: bool,
    cb_b: bool,
    cb_wide: bool,
    cb_default: bool,
    input_compact: TextInput,
    input_default: TextInput,
    input_inf: TextInput,
    cb_one: ElementState,
    cb_two: ElementState,
    cb_wide_gap: ElementState,
    cb_default_state: ElementState,
    ti_compact: ElementState,
    ti_default: ElementState,
    ti_inf: ElementState,
}

fn compact_checkbox(label: &str, checked: &mut bool, gap: f32, id: &str) {
    Checkbox::new(
        label,
        checked,
        CheckboxConfig {
            box_size: 14.0,
            gap,
            corner_radius: 2.0,
            border_width: 1.0,
            widget: WidgetConfig {
                id_override: id,
                ..Default::default()
            },
            ..Default::default()
        },
    );
}

fn draw_checkbox_row(p: &mut Probe) {
    row! { width: grow!(), gap: 6 {
        compact_checkbox("One", &mut p.cb_a, 4.0, "cb_one");
        compact_checkbox("Two", &mut p.cb_b, 4.0, "cb_two");
        compact_checkbox("One", &mut p.cb_wide, 18.0, "cb_wide_gap");
    }}
    Checkbox::new(
        "Def",
        &mut p.cb_default,
        CheckboxConfig {
            widget: WidgetConfig {
                id_override: "cb_default",
                ..Default::default()
            },
            ..Default::default()
        },
    );
}

fn draw_text_inputs(p: &mut Probe) {
    p.input_compact.show(
        "Compact",
        TextInputConfig {
            min_width: 180.0,
            height: 21.0,
            padding_h: 6.0,
            corner_radius: 2.0,
            border_width: 1.0,
            widget: WidgetConfig {
                id_override: "ti_compact",
                ..Default::default()
            },
            ..Default::default()
        },
    );
    p.input_default.show(
        "Default",
        TextInputConfig {
            min_width: 180.0,
            widget: WidgetConfig {
                id_override: "ti_default",
                ..Default::default()
            },
            ..Default::default()
        },
    );
    p.input_inf.show(
        "Inf",
        TextInputConfig {
            min_width: 180.0,
            height: f32::INFINITY,
            padding_h: f32::INFINITY,
            border_width: f32::INFINITY,
            corner_radius: f32::INFINITY,
            widget: WidgetConfig {
                id_override: "ti_inf",
                ..Default::default()
            },
            ..Default::default()
        },
    );
}

fn frame(p: &mut Probe) {
    col! { width: grow!(), height: grow!() {
        draw_checkbox_row(p);
        draw_text_inputs(p);
    }}
    p.cb_one = element_state("cb_one");
    p.cb_two = element_state("cb_two");
    p.cb_wide_gap = element_state("cb_wide_gap");
    p.cb_default_state = element_state("cb_default");
    p.ti_compact = element_state("ti_compact");
    p.ti_default = element_state("ti_default");
    p.ti_inf = element_state("ti_inf");
}

#[test]
fn checkbox_fits_content_and_text_input_honors_height() {
    let mut app = Application::new(640, 260, true);
    let mut probe = Probe {
        cb_a: false,
        cb_b: false,
        cb_wide: false,
        cb_default: false,
        input_compact: TextInput::new(),
        input_default: TextInput::new(),
        input_inf: TextInput::new(),
        cb_one: ElementState::default(),
        cb_two: ElementState::default(),
        cb_wide_gap: ElementState::default(),
        cb_default_state: ElementState::default(),
        ti_compact: ElementState::default(),
        ti_default: ElementState::default(),
        ti_inf: ElementState::default(),
    };
    common::tick_n(&mut app, &mut probe, frame, 3, "layout");

    assert!(probe.cb_one.found && probe.cb_two.found && probe.cb_wide_gap.found);
    assert!(
        probe.cb_one.size.x < 120.0,
        "checkbox should fit content, got width {}",
        probe.cb_one.size.x
    );
    let row_gap = probe.cb_two.pos.x - (probe.cb_one.pos.x + probe.cb_one.size.x);
    assert!(
        (row_gap - 6.0).abs() <= 1.5,
        "adjacent checkboxes should respect row gap, got {row_gap}"
    );
    let width_delta = probe.cb_wide_gap.size.x - probe.cb_one.size.x;
    assert!(
        (width_delta - 14.0).abs() <= 1.5,
        "CheckboxConfig::gap should grow internal box-to-label gap by 14px, got {width_delta}"
    );
    assert!(
        probe.cb_one.size.y < 24.0,
        "compact checkbox height should be under 24px, got {}",
        probe.cb_one.size.y
    );
    assert!(
        probe.cb_default_state.found && (probe.cb_default_state.size.y - 32.0).abs() <= 1.0,
        "default checkbox height should remain 32px, got {}",
        probe.cb_default_state.size.y
    );

    assert!(probe.ti_compact.found && probe.ti_default.found && probe.ti_inf.found);
    assert!(
        (probe.ti_compact.size.y - 19.0).abs() <= 1.0,
        "compact inner height should be 21 - 2*1 = 19px, got {}",
        probe.ti_compact.size.y
    );
    assert!(
        (probe.ti_default.size.y - 40.0).abs() <= 1.0,
        "default inner height should remain 44 - 2*2 = 40px, got {}",
        probe.ti_default.size.y
    );
    assert!(
        (probe.ti_inf.size.y - 40.0).abs() <= 1.0,
        "non-finite dimensions must fall back to defaults, got {}",
        probe.ti_inf.size.y
    );
}

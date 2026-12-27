//! Regression tests for per-method generated frame guards (`open_frame` vs `live_context`),
//! safe `DropdownConfig::search_state`, and re-exported painter types (`Effect`, `EffectKind`, `Bar`).

#![forbid(unsafe_code)]

mod common;

use flowi::{
    Application, Background, Bar, Button, Color, Cursor, Dock, Dropdown, DropdownConfig, Effect,
    EffectKind, Focused, Font, FontId, Frame, Icon, Layout, List, Localization, Localize, Menu,
    MenuBar, Mesh, MeshHandle, Painter, Popup, Text, TextInput, TextStyle, Theme, UiInput, Vec2,
    WidgetConfig,
};

const OPEN_FRAME_MSG: &str = "requires an active UI frame";
const LIVE_CONTEXT_MSG: &str =
    "requires a live Application with a UI context or an active UI frame";

const DEFAULT_TEXT_STYLE: TextStyle = TextStyle {
    font_id: 0,
    font_size: 0.0,
    letter_spacing: 0.0,
    tab_width: 0.0,
};

fn assert_open_frame_layout_id_calls_panic() {
    // LayoutId-taking methods lower their id through `fl_frame_str` and must also require an open frame.
    assert!(
        common::panics(OPEN_FRAME_MSG, || UiInput::scroll_target("scroll-area")),
        "UiInput::scroll_target must panic outside an open frame"
    );
    assert!(
        common::panics(OPEN_FRAME_MSG, || UiInput::mouse_wheel_delta("scroll-area")),
        "UiInput::mouse_wheel_delta must panic outside an open frame"
    );
    assert!(
        common::panics(OPEN_FRAME_MSG, || UiInput::mouse_position("elem")),
        "UiInput::mouse_position must panic outside an open frame"
    );
    assert!(
        common::panics(OPEN_FRAME_MSG, || UiInput::get_element_state("elem")),
        "UiInput::get_element_state must panic outside an open frame"
    );
    assert!(
        common::panics(OPEN_FRAME_MSG, || List::request_focus("list", 0)),
        "List::request_focus must panic outside an open frame"
    );
    assert!(
        common::panics(OPEN_FRAME_MSG, || Menu::open(
            "ctx",
            Vec2 { x: 0.0, y: 0.0 }
        )),
        "Menu::open must panic outside an open frame"
    );
    assert!(
        common::panics(OPEN_FRAME_MSG, || Menu::close("ctx")),
        "Menu::close must panic outside an open frame"
    );
    assert!(
        common::panics(OPEN_FRAME_MSG, || Menu::is_open("ctx")),
        "Menu::is_open must panic outside an open frame"
    );
    assert!(
        common::panics(OPEN_FRAME_MSG, || MenuBar::is_open("bar")),
        "MenuBar::is_open must panic outside an open frame"
    );
}

fn assert_open_frame_calls_panic() {
    assert!(
        common::panics(OPEN_FRAME_MSG, || {
            Button::new("ok", WidgetConfig::default())
        }),
        "Button::new must panic outside an open frame"
    );
    assert!(
        common::panics(OPEN_FRAME_MSG, || Text::emit("hello")),
        "Text::emit must panic outside an open frame"
    );
    assert!(
        common::panics(OPEN_FRAME_MSG, || {
            Painter::rect(0.0, 0.0, 10.0, 10.0, Color::rgba(255, 0, 0, 255))
        }),
        "Painter::rect must panic outside an open frame"
    );
    assert!(
        common::panics(OPEN_FRAME_MSG, Layout::start_auto),
        "Layout::start_auto must panic outside an open frame"
    );
    assert!(
        common::panics(OPEN_FRAME_MSG, Dock::workspace_begin),
        "Dock::workspace_begin must panic outside an open frame"
    );
    assert!(
        common::panics(OPEN_FRAME_MSG, Theme::pop),
        "Theme::pop must panic outside an open frame"
    );
    assert!(
        common::panics(OPEN_FRAME_MSG, || Localize::fmt("SID_missing", &[])),
        "Localize::fmt must panic outside an open frame"
    );
    assert!(
        common::panics(OPEN_FRAME_MSG, || {
            let mut open = false;
            let mut selected = 0;
            Dropdown::new(
                "pick",
                &mut open,
                &["a", "b"],
                &mut selected,
                DropdownConfig::default(),
            );
        }),
        "Dropdown::new must panic outside an open frame"
    );
    assert_open_frame_layout_id_calls_panic();
}

fn assert_live_context_calls_panic() {
    assert!(
        common::panics(LIVE_CONTEXT_MSG, || Background::set_alpha(128)),
        "Background::set_alpha must panic without a live UI context"
    );
    assert!(
        common::panics(LIVE_CONTEXT_MSG, Cursor::get_visible),
        "Cursor::get_visible must panic without a live UI context"
    );
    assert!(
        common::panics(LIVE_CONTEXT_MSG, Focused::id),
        "Focused::id must panic without a live UI context"
    );
    assert!(
        common::panics(LIVE_CONTEXT_MSG, || Font::metrics(FontId(0), 16.0)),
        "Font::metrics must panic without a live UI context"
    );
    assert!(
        common::panics(LIVE_CONTEXT_MSG, Frame::screen_size),
        "Frame::screen_size must panic without a live UI context"
    );
    assert!(
        common::panics(LIVE_CONTEXT_MSG, || Icon::get(
            flowi::abi::Icon::ChevronDown
        )),
        "Icon::get must panic without a live UI context"
    );
    assert!(
        common::panics(LIVE_CONTEXT_MSG, || Localization::set_language("en")),
        "Localization::set_language must panic without a live UI context"
    );
    assert!(
        common::panics(LIVE_CONTEXT_MSG, Popup::was_closed),
        "Popup::was_closed must panic without a live UI context"
    );
    assert!(
        common::panics(LIVE_CONTEXT_MSG, || {
            Text::measure("hi", DEFAULT_TEXT_STYLE)
        }),
        "Text::measure must panic without a live UI context"
    );
    assert!(
        common::panics(LIVE_CONTEXT_MSG, UiInput::viewport_size),
        "UiInput::viewport_size must panic without a live UI context"
    );
    assert!(
        common::panics(LIVE_CONTEXT_MSG, Dock::active_panel),
        "Dock::active_panel must panic without a live UI context"
    );
    assert!(
        common::panics(LIVE_CONTEXT_MSG, || Mesh::destroy(MeshHandle(0))),
        "Mesh::destroy must panic without a live UI context"
    );
}

fn assert_live_context_calls_succeed_between_frames() {
    Background::set_alpha(255);
    let _ = Cursor::get_visible();
    let _ = Focused::id();
    let _ = Font::metrics(FontId(0), 16.0);
    let _ = Frame::screen_size();
    let _ = Icon::get(flowi::abi::Icon::ChevronDown);
    let _ = Popup::was_closed();
    let _ = Text::measure("hi", DEFAULT_TEXT_STYLE);
    let _ = UiInput::viewport_size();
    let _ = Dock::active_panel();
    Mesh::destroy(MeshHandle(0));
}

#[test]
fn generated_guards_and_safe_dropdown_search_state() {
    // Without a live Application, both open_frame and live_context APIs panic cleanly.
    assert_open_frame_calls_panic();
    assert_live_context_calls_panic();
    assert!((UiInput::get_scale() - 1.0).abs() < 1e-4);
    assert!((UiInput::get_text_scale() - 1.0).abs() < 1e-4);

    let mut app = Application::new(320, 200, true);

    // With a live Application outside an open frame, open_frame calls still panic
    // while live_context calls succeed.
    assert_open_frame_calls_panic();
    assert_live_context_calls_succeed_between_frames();

    // DropdownConfig::search_state is a safe Option<&mut TextInput> (default None)
    // and Effect / EffectKind / Bar are re-exported at the crate root.
    assert!(DropdownConfig::default().search_state.is_none());
    let mut search = TextInput::new();
    let mut open = true;
    let mut selected = 0;

    let mut state = (&mut search, &mut open, &mut selected);
    assert!(app.tick(&mut state, |(search, open, selected)| {
        Dropdown::new(
            "Filter",
            open,
            &["Alpha", "Beta", "Gamma"],
            selected,
            DropdownConfig {
                searchable: true,
                search_state: Some(search),
                ..Default::default()
            },
        );
        Painter::set_effect(Effect {
            kind: EffectKind::None,
            color: Color::rgba(0, 0, 0, 0),
            off_x: 0.0,
            off_y: 0.0,
            blur: 0.0,
        });
        Painter::bars(
            100.0,
            &[Bar {
                x: 10.0,
                w: 8.0,
                h: 20.0,
            }],
            Color::rgba(255, 255, 255, 255),
        );
    }));

    // Dropping the borrowed TextInput after the frame ends and ticking again succeeds cleanly.
    drop(search);
    let mut noop = ();
    assert!(app.tick(&mut noop, |_| {}));
}

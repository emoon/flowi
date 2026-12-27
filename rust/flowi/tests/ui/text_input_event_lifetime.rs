use flowi::{InputEvent, SafeTextInputEvent};

fn dangling_text_input<'a>() -> InputEvent<'a> {
    let local = String::from("hello");
    InputEvent::TextInput(SafeTextInputEvent {
        text: &local,
        timestamp: 0,
    })
}

fn main() {
    let _ = dangling_text_input();
}

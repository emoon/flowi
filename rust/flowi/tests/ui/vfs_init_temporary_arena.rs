use flowi::{Arena, Vfs};

fn main() {
    let arena = Arena::new(1 << 16);
    let _ = Vfs::init(&arena);
}

use flowi::{List, ListConfig, SelectionSet};

fn check_explicit_end() {
    let mut set = SelectionSet::new();
    let scope = List::begin("list", &[1, 2, 3], Some(&mut set), ListConfig::default());
    drop(set);
    let _ = List::end(scope);
}

fn check_implicit_drop() {
    let mut set = SelectionSet::new();
    let _scope = List::begin("list", &[1, 2, 3], Some(&mut set), ListConfig::default());
    drop(set);
}

fn main() {
    check_explicit_end();
    check_implicit_drop();
}

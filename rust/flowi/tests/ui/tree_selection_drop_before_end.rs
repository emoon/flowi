use flowi::{SelectionSet, Tree, TreeConfig, TreeExpanded, TreeRow};

fn check_flat() {
    let mut set = SelectionSet::new();
    let rows = [TreeRow {
        id: 1,
        depth: 0,
        has_children: false,
        expanded: false,
    }];
    let scope = Tree::begin("tree", &rows, Some(&mut set), TreeConfig::default());
    drop(set);
    let _ = Tree::end(scope);
}

fn check_flat_implicit_drop() {
    let mut set = SelectionSet::new();
    let rows = [TreeRow {
        id: 1,
        depth: 0,
        has_children: false,
        expanded: false,
    }];
    let _scope = Tree::begin("tree", &rows, Some(&mut set), TreeConfig::default());
    drop(set);
}

fn check_virtual() {
    let mut set = SelectionSet::new();
    let expanded: [TreeExpanded; 0] = [];
    let scope = Tree::begin_virtual("vtree", 1, &expanded, Some(&mut set), TreeConfig::default());
    drop(set);
    let _ = Tree::end(scope);
}

fn check_virtual_implicit_drop() {
    let mut set = SelectionSet::new();
    let expanded: [TreeExpanded; 0] = [];
    let _scope = Tree::begin_virtual("vtree", 1, &expanded, Some(&mut set), TreeConfig::default());
    drop(set);
}

fn main() {
    check_flat();
    check_flat_implicit_drop();
    check_virtual();
    check_virtual_implicit_drop();
}

use flowi::{
    DockPanelEndGuard, LayoutEndGuard, ListScope, MenuBarEndGuard, MenuEndGuard,
    MenuRegionEndGuard, MenubarMenuEndGuard, ModalScope, PopupScope, ScrollEndGuard,
    SubmenuEndGuard, TreeScope,
};

fn assert_send<T: Send>() {}

fn main() {
    assert_send::<LayoutEndGuard>();
    assert_send::<ScrollEndGuard>();
    assert_send::<MenuEndGuard>();
    assert_send::<MenuRegionEndGuard>();
    assert_send::<MenuBarEndGuard>();
    assert_send::<SubmenuEndGuard>();
    assert_send::<MenubarMenuEndGuard>();
    assert_send::<DockPanelEndGuard>();
    assert_send::<PopupScope>();
    assert_send::<ModalScope>();
    assert_send::<ListScope<'static>>();
    assert_send::<TreeScope<'static>>();
}

use flowi::Application;

fn aliased_pixels(app: &mut Application) {
    let first = app.pixels();
    let second = app.pixels();
    drop((first, second));
}

fn main() {}

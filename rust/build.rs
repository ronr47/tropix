fn main() {
    println!("cargo:rustc-link-search=native=../build");
    println!("cargo:rustc-link-lib=static=tropical_engine");
    println!("cargo:rerun-if-changed=../src/tropical_engine.c");
}

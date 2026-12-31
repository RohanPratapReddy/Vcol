fn main() {
    // only these may be called from the page; capabilities/main.json allows them
    let own = tauri_build::AppManifest::new().commands(&["begin", "unlock", "ask", "choose_files", "choose_folder", "piece", "notify", "heard", "quit"]);
    tauri_build::try_build(tauri_build::Attributes::new().app_manifest(own)).expect("tauri-build");
    // what the C code needs besides the libraries that vcol-sys names
    if std::env::var("CARGO_CFG_TARGET_OS").as_deref() == Ok("windows") {
        for l in ["ws2_32", "userenv", "ntdll", "dbghelp", "synchronization", "bcrypt", "crypt32", "gdi32", "shell32"] {
            println!("cargo:rustc-link-lib={l}");
        }
        // the linker of GNU looks at each library once, in this order: what a static libcrypto needs has to stand behind it
        if std::env::var("CARGO_CFG_TARGET_ENV").as_deref() == Ok("gnu") {
            for l in ["crypt32", "ws2_32", "gdi32", "user32", "advapi32", "bcrypt"] {
                println!("cargo:rustc-link-arg=-l{l}");
            }
        }
    }
}

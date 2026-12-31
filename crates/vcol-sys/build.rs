use std::env;
use std::path::{Path, PathBuf};
use std::process::Command;

fn main() {
    let manifest_dir = PathBuf::from(env::var("CARGO_MANIFEST_DIR").unwrap());
    let out_dir = PathBuf::from(env::var("OUT_DIR").unwrap());
    let target_os = env::var("CARGO_CFG_TARGET_OS").unwrap_or_default();
    let target_env = env::var("CARGO_CFG_TARGET_ENV").unwrap_or_default();

    // Prefer vendored csrc/ (used when published to crates.io), else workspace tree.
    let vendored_c = manifest_dir.join("csrc").join("vcol.c");
    let (src_c, inc_dir) = if vendored_c.exists() {
        (vendored_c, manifest_dir.join("csrc"))
    } else {
        let dir = manifest_dir.join("..").join("..").join("vcol").join("src").join("backend");
        (dir.join("vcol.c"), dir)
    };

    println!("cargo:rerun-if-changed={}", src_c.display());
    // vcol.c includes all the others; of a folder cargo looks at everything inside
    for f in ["vcol.h", "internal.h", "core", "codec", "parse", "write", "read", "table", "kernels", "safe", "utils", "workers", "logging", "db", "fs", "porting"] {
        println!("cargo:rerun-if-changed={}", inc_dir.join(f).display());
    }
    for var in [
        "CC",
        "VCOL_ZSTD_PREFIX",
        "VCOL_STATIC_ZSTD",
        "VCOL_OPENSSL_PREFIX",
        "VCOL_ZLIB_PREFIX",
    ] {
        println!("cargo:rerun-if-env-changed={}", var);
    }

    let zstd_prefix = env::var("VCOL_ZSTD_PREFIX").ok().filter(|s| !s.trim().is_empty());
    let ossl_prefix = env::var("VCOL_OPENSSL_PREFIX").ok().filter(|s| !s.trim().is_empty());
    let zlib_prefix = env::var("VCOL_ZLIB_PREFIX").ok().filter(|s| !s.trim().is_empty());
    let static_zstd = env::var("VCOL_STATIC_ZSTD").ok().as_deref() == Some("1");

    let mut include_dirs = vec![inc_dir.clone()];
    if let Some(ref p) = zstd_prefix {
        include_dirs.push(Path::new(p).join("include"));
    }
    if let Some(ref p) = ossl_prefix {
        include_dirs.push(Path::new(p).join("include"));
        println!("cargo:rustc-link-search=native={}", Path::new(p).join("lib").display());
    }
    if let Some(ref p) = zlib_prefix {
        include_dirs.push(Path::new(p).join("include"));
        println!("cargo:rustc-link-search=native={}", Path::new(p).join("lib").display());
    }
    if target_os == "macos" {
        for cand in ["/opt/homebrew/opt/openssl@3", "/usr/local/opt/openssl@3"] {
            if Path::new(cand).is_dir() && ossl_prefix.is_none() {
                include_dirs.push(Path::new(cand).join("include"));
                println!("cargo:rustc-link-search=native={}", Path::new(cand).join("lib").display());
            }
        }
        for cand in ["/opt/homebrew/opt/zstd", "/usr/local/opt/zstd"] {
            if Path::new(cand).is_dir() && zstd_prefix.is_none() {
                include_dirs.push(Path::new(cand).join("include"));
                println!("cargo:rustc-link-search=native={}", Path::new(cand).join("lib").display());
            }
        }
    } else if matches!(target_os.as_str(), "freebsd" | "openbsd" | "netbsd" | "dragonfly") {
        if Path::new("/usr/local/include").is_dir() {
            include_dirs.push(PathBuf::from("/usr/local/include"));
        }
        if Path::new("/usr/local/lib").is_dir() {
            println!("cargo:rustc-link-search=native=/usr/local/lib");
        }
    }

    let is_msvc = target_env == "msvc";
    let cc = env::var("CC").unwrap_or_else(|_| if is_msvc { "cl".into() } else { "cc".into() });
    let obj = out_dir.join(if is_msvc { "vcol.obj" } else { "vcol.o" });

    let mut cmd = Command::new(&cc);
    if is_msvc {
        cmd.arg("/nologo").arg("/c").arg("/O2").arg("/std:c11").arg("/fp:precise").arg("/DVCOL_SAFE_RUST");
        for d in &include_dirs {
            cmd.arg(format!("/I{}", d.display()));
        }
        cmd.arg(&src_c).arg(format!("/Fo{}", obj.display()));
    } else {
        cmd.arg("-O2").arg("-std=gnu11").arg("-fPIC").arg("-ffp-contract=off").arg("-DVCOL_SAFE_RUST");
        cmd.arg("-Wno-missing-field-initializers");
        // against overwritten stacks and changed return addresses; _FORTIFY_SOURCE is set in vcol.c
        if target_os != "windows" {
            cmd.arg("-fstack-protector-strong");
        }
        if target_os == "linux" {
            match env::var("CARGO_CFG_TARGET_ARCH").as_deref() {
                Ok("x86_64") => {
                    cmd.arg("-fstack-clash-protection").arg("-fcf-protection=full");
                }
                Ok("aarch64") => {
                    cmd.arg("-fstack-clash-protection").arg("-mbranch-protection=standard");
                }
                _ => {}
            }
        }
        for d in &include_dirs {
            cmd.arg(format!("-I{}", d.display()));
        }
        cmd.arg("-c").arg(&src_c).arg("-o").arg(&obj);
    }

    let status = cmd.status().unwrap_or_else(|e| panic!("failed to run compiler `{}`: {}", cc, e));
    assert!(status.success(), "failed to compile vcol.c");

    if is_msvc {
        let lib_out = out_dir.join("vcol.lib");
        let status = Command::new("lib")
            .arg("/nologo")
            .arg(format!("/OUT:{}", lib_out.display()))
            .arg(&obj)
            .status()
            .expect("failed to run MSVC lib.exe");
        assert!(status.success(), "failed to archive vcol.lib");
        println!("cargo:rustc-link-search=native={}", out_dir.display());
        println!("cargo:rustc-link-lib=static=vcol");
    } else {
        let lib_out = out_dir.join("libvcol.a");
        let status = Command::new("ar")
            .arg("rcs")
            .arg(&lib_out)
            .arg(&obj)
            .status()
            .expect("failed to run ar");
        assert!(status.success(), "failed to archive libvcol.a");
        println!("cargo:rustc-link-search=native={}", out_dir.display());
        println!("cargo:rustc-link-lib=static=vcol");
    }

    if let Some(ref p) = zstd_prefix {
        println!("cargo:rustc-link-search=native={}", Path::new(p).join("lib").display());
    }
    if static_zstd {
        println!("cargo:rustc-link-lib=static=zstd");
    } else {
        println!("cargo:rustc-link-lib=zstd");
    }

    if is_msvc {
        let zlib_name = zlib_prefix
            .as_ref()
            .filter(|p| Path::new(p).join("lib").join("zlibstatic.lib").is_file())
            .map(|_| "zlibstatic")
            .unwrap_or("zlib");
        println!("cargo:rustc-link-lib={}", zlib_name);
        println!("cargo:rustc-link-lib=libcrypto");
        for l in ["advapi32", "crypt32", "ws2_32", "bcrypt", "user32", "shell32", "ole32", "uuid"] {
            println!("cargo:rustc-link-lib={}", l);
        }
    } else {
        println!("cargo:rustc-link-lib=crypto");
        println!("cargo:rustc-link-lib=z");
        println!("cargo:rustc-link-lib=m");
        match target_os.as_str() {
            "linux" => {
                println!("cargo:rustc-link-lib=dl");
                println!("cargo:rustc-link-lib=pthread");
            }
            "windows" => {
                for l in ["advapi32", "shell32", "ole32", "uuid"] {
                    println!("cargo:rustc-link-lib={}", l);
                }
            }
            "macos" => {
                println!("cargo:rustc-link-lib=framework=CoreServices");
            }
            "freebsd" | "openbsd" | "netbsd" | "dragonfly" => {
                println!("cargo:rustc-link-lib=pthread");
            }
            _ => {}
        }
    }
}

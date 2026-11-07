fn main() {
    #[cfg(windows)]
    {
        let manifest_dir = std::path::PathBuf::from(std::env::var("CARGO_MANIFEST_DIR").unwrap_or_default());
        let candidates = [
            manifest_dir.join("../launcher-gui/src/assets/app_icon.ico"),
            manifest_dir.join("../src/assets/app_icon.ico"),
            manifest_dir.join("../assets/app_icon.ico"),
            std::path::PathBuf::from("D:\\TruckRoadMP\\launcher-gui\\src\\assets\\app_icon.ico"),
        ];

        let ico_opt = candidates.iter().find(|p| p.exists());
        if let Some(ico_path_buf) = ico_opt {
            let ico_path = ico_path_buf.to_string_lossy().to_string();
            let out_dir = match std::env::var("OUT_DIR") {
                Ok(d) => d,
                Err(_) => return,
            };
            let rc_file = format!("{}/app.rc", out_dir);
            let res_file = format!("{}/app.res", out_dir);
            let _ = std::fs::write(&rc_file, format!("1 ICON \"{}\"\n", ico_path.replace('\\', "/")));

            let mut windres_candidates = vec![
                "windres".to_string(),
                "x86_64-w64-mingw32-windres".to_string(),
                "llvm-windres".to_string(),
            ];
            if let Ok(local_appdata) = std::env::var("LOCALAPPDATA") {
                let winget_windres = std::path::PathBuf::from(local_appdata)
                    .join("Microsoft")
                    .join("WinGet")
                    .join("Packages")
                    .join("BrechtSanders.WinLibs.POSIX.MSVCRT.LLVM_Microsoft.Winget.Source_8wekyb3d8bbwe")
                    .join("mingw64")
                    .join("bin")
                    .join("windres.exe");
                if winget_windres.exists() {
                    windres_candidates.push(winget_windres.to_string_lossy().to_string());
                }
            }

            for cmd in &windres_candidates {
                if let Ok(status) = std::process::Command::new(cmd)
                    .args(["-i", &rc_file, "-O", "coff", "-o", &res_file])
                    .status()
                {
                    if status.success() {
                        println!("cargo:rustc-link-arg={}", res_file);
                        break;
                    }
                }
            }
        }
    }
}

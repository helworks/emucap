use super::{
    bridge_spec, emu_spec, resolve_binary, resolve_bridge, resolve_gui_binary, resolve_ws_port,
    Launch,
};

#[cfg(unix)]
#[test]
fn wait_survives_passes_a_living_process_and_flags_an_exited_one() {
    use std::time::Duration;
    let mut alive = std::process::Command::new("sleep")
        .arg("5")
        .spawn()
        .unwrap();
    assert!(super::wait_survives(alive.id(), Duration::from_millis(400), "died").is_ok());
    let _ = alive.kill();
    let _ = alive.wait();

    let mut dead = std::process::Command::new("sh")
        .args(["-c", "exit 0"])
        .spawn()
        .unwrap();
    let dead_pid = dead.id();
    let _ = dead.wait(); // reap so the pid is gone
    assert!(super::wait_survives(dead_pid, Duration::from_secs(1), "died").is_err());
}

#[cfg(any(target_os = "linux", target_os = "macos"))]
#[test]
fn wait_ws_ready_requires_the_expected_process_to_own_the_listener() {
    use std::net::TcpListener;
    use std::time::Duration;

    // The current process owns this listener, so readiness succeeds without connecting to it.
    let listener = TcpListener::bind("127.0.0.1:0").unwrap();
    let port = listener.local_addr().unwrap().port();
    assert!(super::wait_ws_ready(std::process::id(), port, Duration::from_secs(2)).is_ok());

    // A different live process does not own the listener. This is the pre-bind attack shape: the
    // launcher must not mistake the attacker's socket for PPSSPP and release the bearer token.
    let mut unrelated = std::process::Command::new("sleep")
        .arg("5")
        .spawn()
        .unwrap();
    let error = super::wait_ws_ready(unrelated.id(), port, Duration::from_millis(250)).unwrap_err();
    assert!(error.to_string().contains("refusing to release"));
    let _ = unrelated.kill();
    let _ = unrelated.wait();
    drop(listener);

    // Even a listener owned by the expected PID is insufficient when it is reachable through a
    // wildcard address rather than the native patch's exact IPv4 loopback bind.
    let wildcard = TcpListener::bind("0.0.0.0:0").unwrap();
    let wildcard_port = wildcard.local_addr().unwrap().port();
    let error = super::wait_ws_ready(
        std::process::id(),
        wildcard_port,
        Duration::from_millis(250),
    )
    .unwrap_err();
    assert!(error.to_string().contains("refusing to release"));
    drop(wildcard);

    // A process that has already exited, and nothing listening → fails fast (dead, not a timeout).
    let mut dead = std::process::Command::new("sh")
        .args(["-c", "exit 0"])
        .spawn()
        .unwrap();
    let dead_pid = dead.id();
    let _ = dead.wait();
    let free_port = {
        let l = TcpListener::bind("127.0.0.1:0").unwrap();
        l.local_addr().unwrap().port()
    };
    let err = super::wait_ws_ready(dead_pid, free_port, Duration::from_secs(1)).unwrap_err();
    assert!(err.to_string().contains("exited"));
}

use crate::test_env::{lock_env, EnvGuard};
use std::path::Path;

#[cfg(unix)]
fn make_executable(path: &Path) {
    use std::os::unix::fs::PermissionsExt;
    let mut perms = std::fs::metadata(path).unwrap().permissions();
    perms.set_mode(perms.mode() | 0o755);
    std::fs::set_permissions(path, perms).unwrap();
}

fn launch_for<'a>(binary: &'a Path, bridge: &'a Path, log: &'a Path) -> Launch<'a> {
    Launch {
        binary,
        bridge,
        content: "/roms/game.iso",
        log_path: log,
        port: 47800,
        name: Some("psp_session"),
        session_token: Some("token"),
        runtime: None,
        display: false,
        start_frozen: false,
    }
}

#[test]
fn bridge_spec_requests_the_controlled_start_only_when_asked() {
    let dir = tempfile::tempdir().unwrap();
    let binary = dir.path().join("PPSSPPHeadless");
    let bridge = dir.path().join("bridge");
    let log = dir.path().join("ppsspp.log");
    let mut l = launch_for(&binary, &bridge, &log);
    let ordinary = bridge_spec(&l, 48900, "native-debug-token");
    assert!(!ordinary.env.iter().any(|(key, _)| key == "EMUCAP_PPSSPP_START_FROZEN"));
    l.start_frozen = true;
    let controlled = bridge_spec(&l, 48900, "native-debug-token");
    assert!(controlled
        .env
        .contains(&("EMUCAP_PPSSPP_START_FROZEN".to_string(), "1".to_string())));
}

#[test]
fn ws_port_dynamic_allocates_a_free_port() {
    let _lock = lock_env();
    let _env = EnvGuard::new(&["PSP_DEBUGGER_PORT"]);
    std::env::remove_var("PSP_DEBUGGER_PORT");
    let a = resolve_ws_port().unwrap();
    assert_ne!(a.port, 0);
}

#[test]
fn ws_port_env_override_wins() {
    let _lock = lock_env();
    let _env = EnvGuard::new(&["PSP_DEBUGGER_PORT"]);
    std::env::set_var("PSP_DEBUGGER_PORT", "51500");
    assert_eq!(resolve_ws_port().unwrap().port, 51500);
}

#[test]
fn ws_port_env_override_rejects_non_numeric() {
    let _lock = lock_env();
    let _env = EnvGuard::new(&["PSP_DEBUGGER_PORT"]);
    std::env::set_var("PSP_DEBUGGER_PORT", "not-a-port");
    let err = resolve_ws_port().unwrap_err();
    assert_eq!(err.kind(), std::io::ErrorKind::InvalidInput);
}

#[test]
fn emu_spec_passes_content_positionally_not_as_mount_flag() {
    let dir = tempfile::tempdir().unwrap();
    let binary = dir.path().join("PPSSPPHeadless");
    let bridge = dir.path().join("bridge");
    let log = dir.path().join("ppsspp.log");
    let l = launch_for(&binary, &bridge, &log);
    let profile = dir.path().join("profile");
    let spec = emu_spec(&l, &profile, l.content, 48900, "native-debug-token").unwrap();
    assert_eq!(
        spec.args,
        vec!["--debugger=48900", "--graphics=software", "/roms/game.iso"]
    );
    // The content must never be attached to `-m`/`--mount` (that only mounts a *second* image
    // on umd1: for ELF+CSO test harnesses — passed alone it leaves the boot list empty).
    assert!(!spec.args.iter().any(|a| a == "-m" || a == "--mount"));
    // --timeout is never passed: it aborts the run on a wall-clock deadline regardless of
    // debugger/WebSocket activity, which would kill an interactive debugging session.
    assert!(!spec.args.iter().any(|a| a.starts_with("--timeout")));
    assert!(spec.env.contains(&(
        "EMUCAP_NATIVE_DEBUG_TOKEN".to_string(),
        "native-debug-token".to_string()
    )));
    assert!(!spec
        .env
        .iter()
        .any(|(key, _)| key == "EMUCAP_SESSION_TOKEN"));
}

#[test]
fn launch_rejects_missing_or_empty_session_token_before_spawn() {
    let dir = tempfile::tempdir().unwrap();
    let binary = dir.path().join("missing-PPSSPPHeadless");
    let bridge = dir.path().join("missing-bridge");
    let log = dir.path().join("ppsspp.log");
    let mut l = launch_for(&binary, &bridge, &log);

    for token in [None, Some("")] {
        l.session_token = token;
        let err = super::launch(&l).unwrap_err();
        assert_eq!(err.kind(), std::io::ErrorKind::InvalidInput);
        assert!(err.to_string().contains("EMUCAP_SESSION_TOKEN"));
    }
}

#[test]
fn emu_spec_display_drops_software_graphics_for_a_real_window() {
    let dir = tempfile::tempdir().unwrap();
    let binary = dir.path().join("PPSSPPSDL");
    let bridge = dir.path().join("bridge");
    let log = dir.path().join("ppsspp.log");
    let mut l = launch_for(&binary, &bridge, &log);
    l.display = true;
    let profile = dir.path().join("profile");
    let spec = emu_spec(&l, &profile, l.content, 48900, "native-debug-token").unwrap();
    // Display (HITL) mode keeps the same --debugger=<port> and positional content, but omits
    // --graphics=software so the GUI window renders with the real GPU backend.
    assert_eq!(spec.args, vec!["--debugger=48900", "/roms/game.iso"]);
    assert!(!spec.args.iter().any(|a| a == "--graphics=software"));
    // Both frontends receive the reserved debugger port through the same upstream flag.
    assert!(spec.args.iter().any(|a| a == "--debugger=48900"));
}

#[test]
fn emu_spec_display_isolates_the_profile_from_the_real_home() {
    // A HITL window must never read or write the operator's real PPSSPP config/saves: the spec
    // redirects HOME (and the fork's memstick pin) to an emucap-owned generation dir, not the real
    // profile. Regression guard for the display:true isolation fix.
    let _lock = lock_env();
    let _env = EnvGuard::new(&["EMUCAP_EMU_HOME", "HOME"]);
    let emu_home = tempfile::tempdir().unwrap();
    std::env::set_var("EMUCAP_EMU_HOME", emu_home.path());
    // A distinct "real" HOME that must not leak into the launched GUI.
    let real_home = tempfile::tempdir().unwrap();
    std::env::set_var("HOME", real_home.path());

    let dir = tempfile::tempdir().unwrap();
    let binary = dir.path().join("PPSSPPSDL");
    let bridge = dir.path().join("bridge");
    let log = dir.path().join("ppsspp.log");
    let mut l = launch_for(&binary, &bridge, &log);
    l.port = 47850;
    l.display = true;
    let expected_home = emu_home
        .path()
        .join("sessions/47850/generations/test/emulators/ppsspp");
    let spec = emu_spec(&l, &expected_home, l.content, 48900, "native-debug-token").unwrap();

    // HOME points at the emucap-owned generation dir, not the real HOME.
    let home = &spec
        .env
        .iter()
        .find(|(k, _)| k == "HOME")
        .expect("display spec must set an isolated HOME")
        .1;
    assert_eq!(Path::new(home), expected_home);
    assert_ne!(Path::new(home), real_home.path());
    assert!(!home.contains(real_home.path().to_str().unwrap()));

    // The memory stick (config + saves) is pinned into that isolated dir — the deterministic
    // macOS fix, where HOME/XDG alone cannot redirect the NSUserDefaults-derived memstick.
    let memstick = &spec
        .env
        .iter()
        .find(|(k, _)| k == "EMUCAP_PPSSPP_MEMSTICK")
        .expect("display spec must pin an isolated memstick")
        .1;
    assert!(Path::new(memstick).starts_with(&expected_home));
}

#[test]
fn memstick_game_dir_follows_the_ppsspp_pbp_loader_mapping() {
    use std::path::PathBuf;
    let dir = super::memstick_game_dir;
    // A PBP or ELF under PSP/GAME/ boots as ms0:/PSP/GAME/<rest of its directory>/.
    assert_eq!(
        dir(Path::new("/builds/output/PSP/GAME/HELENGINE/EBOOT.PBP")),
        Some(PathBuf::from("PSP/GAME/HELENGINE"))
    );
    assert_eq!(
        dir(Path::new("/stick/PSP/GAME/CAT/DEMO/demo.elf")),
        Some(PathBuf::from("PSP/GAME/CAT/DEMO"))
    );
    #[cfg(windows)]
    assert_eq!(
        dir(Path::new(r"C:\builds\output\PSP\GAME\HELENGINE\EBOOT.PBP")),
        Some(PathBuf::from("PSP/GAME/HELENGINE"))
    );
    // Everything else boots from host0: at its own directory.
    assert_eq!(dir(Path::new("/builds/HELENGINE/EBOOT.PBP")), None);
    assert_eq!(dir(Path::new("/builds/PSP/GAME/EBOOT.PBP")), None);
    // The loader's marker search is case-sensitive.
    assert_eq!(dir(Path::new("/builds/psp/game/HELENGINE/EBOOT.PBP")), None);
    // UMD images take the ISO loader, which has no memory-stick mapping.
    assert_eq!(dir(Path::new("/stick/PSP/GAME/X/game.iso")), None);
    assert_eq!(dir(Path::new("/stick/PSP/GAME/X/game.cso")), None);
}

#[test]
fn memstick_content_is_installed_into_the_generation_stick() {
    let root = tempfile::tempdir().unwrap();
    let game = root.path().join("output/PSP/GAME/HELENGINE");
    std::fs::create_dir_all(game.join("data")).unwrap();
    std::fs::write(game.join("EBOOT.PBP"), b"\0PBPeboot").unwrap();
    std::fs::write(game.join("data/scene.bin"), b"cooked").unwrap();
    let memstick = root.path().join("generation/memstick");
    std::fs::create_dir_all(&memstick).unwrap();
    let content = game.join("EBOOT.PBP").to_str().unwrap().to_string();

    let boot = super::stage_memstick_content(&content, &memstick).unwrap();

    let installed = memstick.join("PSP/GAME/HELENGINE");
    assert_eq!(Path::new(&boot), installed.join("EBOOT.PBP"));
    assert_eq!(
        std::fs::read(installed.join("EBOOT.PBP")).unwrap(),
        b"\0PBPeboot"
    );
    assert_eq!(
        std::fs::read(installed.join("data/scene.bin")).unwrap(),
        b"cooked"
    );
    // The installed copy is what the loader will map; the source tree is left untouched.
    assert_eq!(
        super::memstick_game_dir(Path::new(&boot)),
        Some(std::path::PathBuf::from("PSP/GAME/HELENGINE"))
    );
    assert_eq!(std::fs::read_dir(&game).unwrap().count(), 2);

    // A generation stick is fresh; an existing installation is never merged into.
    let error = super::stage_memstick_content(&content, &memstick).unwrap_err();
    assert_eq!(error.kind(), std::io::ErrorKind::AlreadyExists);
}

#[test]
fn host_content_boots_from_its_original_path() {
    let root = tempfile::tempdir().unwrap();
    let memstick = root.path().join("memstick");
    std::fs::create_dir_all(&memstick).unwrap();
    let eboot = root.path().join("HELENGINE/EBOOT.PBP");
    std::fs::create_dir_all(eboot.parent().unwrap()).unwrap();
    std::fs::write(&eboot, b"\0PBP").unwrap();
    for content in [eboot.to_str().unwrap(), "/roms/game.iso"] {
        assert_eq!(
            super::stage_memstick_content(content, &memstick).unwrap(),
            content
        );
    }
    assert_eq!(std::fs::read_dir(&memstick).unwrap().count(), 0);
}

#[test]
fn staged_boot_content_reaches_ppsspp_while_the_bridge_keeps_the_original() {
    let dir = tempfile::tempdir().unwrap();
    let binary = dir.path().join("PPSSPPHeadless");
    let bridge = dir.path().join("bridge");
    let log = dir.path().join("ppsspp.log");
    let mut l = launch_for(&binary, &bridge, &log);
    l.content = "/builds/output/PSP/GAME/HELENGINE/EBOOT.PBP";
    let profile = dir.path().join("profile");
    let staged = "/profile/memstick/PSP/GAME/HELENGINE/EBOOT.PBP";
    let spec = emu_spec(&l, &profile, staged, 48900, "native-debug-token").unwrap();
    assert_eq!(spec.args.last().map(String::as_str), Some(staged));
    assert!(!spec.args.iter().any(|a| a == l.content));
    let relay = bridge_spec(&l, 48900, "native-debug-token");
    assert!(relay
        .env
        .contains(&("EMUCAP_CONTENT".to_string(), l.content.to_string())));
}

#[test]
fn managed_profiles_do_not_inherit_memory_stick_state_across_launch_ids() {
    let _lock = lock_env();
    let _env = EnvGuard::new(&["EMUCAP_EMU_HOME"]);
    let temporary = tempfile::tempdir().unwrap();
    let emulator_home = temporary.path().join("emulators");
    std::env::set_var("EMUCAP_EMU_HOME", &emulator_home);
    let store = crate::live::runtime::RuntimeStore::new(emulator_home.join("sessions"));
    let binary = temporary.path().join("PPSSPPHeadless");
    let bridge = temporary.path().join("bridge");
    let log = temporary.path().join("ppsspp.log");
    let mut launch = launch_for(&binary, &bridge, &log);

    let first = store.prepare(47800).unwrap();
    let first_failure = first.adapter_failure_path();
    launch.runtime = Some(crate::launch::RuntimeEnv {
        launch_id: first.launch_id(),
        adapter_failure_path: &first_failure,
    });
    let first_profile = super::prepare_profile(&launch).unwrap();
    std::fs::write(first_profile.join("memstick/sentinel"), b"first generation").unwrap();

    let second = store.prepare(47800).unwrap();
    let second_failure = second.adapter_failure_path();
    launch.runtime = Some(crate::launch::RuntimeEnv {
        launch_id: second.launch_id(),
        adapter_failure_path: &second_failure,
    });
    let second_profile = super::prepare_profile(&launch).unwrap();

    assert_ne!(first_profile, second_profile);
    assert!(!second_profile.join("memstick/sentinel").exists());
}

#[test]
fn resolve_gui_binary_uses_repo_local_sdl_app() {
    let _lock = lock_env();
    let _env = EnvGuard::new(&["EMUCAP_PPSSPP_GUI_BIN"]);
    std::env::remove_var("EMUCAP_PPSSPP_GUI_BIN");
    let dir = tempfile::tempdir().unwrap();
    let bin = dir
        .path()
        .join("adapters/ppsspp/work/ppsspp/build-headless/PPSSPPSDL.app/Contents/MacOS/PPSSPPSDL");
    std::fs::create_dir_all(bin.parent().unwrap()).unwrap();
    std::fs::write(&bin, b"fake PPSSPPSDL").unwrap();
    #[cfg(unix)]
    make_executable(&bin);
    assert_eq!(resolve_gui_binary(dir.path()), Some(bin));
}

#[test]
fn resolve_gui_binary_honors_explicit_env() {
    let _lock = lock_env();
    let _env = EnvGuard::new(&["EMUCAP_PPSSPP_GUI_BIN"]);
    let dir = tempfile::tempdir().unwrap();
    let explicit = dir.path().join("my-ppsspp-sdl");
    std::fs::write(&explicit, b"fake").unwrap();
    #[cfg(unix)]
    make_executable(&explicit);
    std::env::set_var("EMUCAP_PPSSPP_GUI_BIN", &explicit);
    assert_eq!(resolve_gui_binary(dir.path()), Some(explicit));
}

#[test]
fn resolve_gui_binary_missing_returns_none() {
    let _lock = lock_env();
    let _env = EnvGuard::new(&["EMUCAP_PPSSPP_GUI_BIN"]);
    std::env::remove_var("EMUCAP_PPSSPP_GUI_BIN");
    let dir = tempfile::tempdir().unwrap();
    assert_eq!(resolve_gui_binary(dir.path()), None);
}

#[test]
fn bridge_spec_mirrors_launch_sh_argv_and_env() {
    let dir = tempfile::tempdir().unwrap();
    let binary = dir.path().join("PPSSPPHeadless");
    let bridge = dir.path().join("bridge");
    let log = dir.path().join("ppsspp.log");
    let l = launch_for(&binary, &bridge, &log);
    let spec = bridge_spec(&l, 48900, "native-debug-token");
    assert_eq!(spec.program, bridge);
    assert_eq!(spec.args, vec!["47800", "48900"]);
    assert!(spec
        .env
        .contains(&("EMUCAP_CONTENT".to_string(), "/roms/game.iso".to_string())));
    assert!(spec
        .env
        .contains(&("EMUCAP_NAME".to_string(), "psp_session".to_string())));
    assert!(spec
        .env
        .contains(&("EMUCAP_SESSION_TOKEN".to_string(), "token".to_string())));
    assert!(spec.env.contains(&(
        "EMUCAP_NATIVE_DEBUG_TOKEN".to_string(),
        "native-debug-token".to_string()
    )));
}

#[test]
fn native_debug_tokens_are_fresh_and_distinct_from_the_front_session_token() {
    let first = super::new_native_debug_token();
    let second = super::new_native_debug_token();
    assert!(first.starts_with("native-"));
    assert_ne!(first, second);
    assert_ne!(first, "token");
}

#[test]
fn resolve_binary_uses_repo_local_build_headless() {
    let _lock = lock_env();
    let _env = EnvGuard::new(&["EMUCAP_PPSSPP_BIN"]);
    std::env::remove_var("EMUCAP_PPSSPP_BIN");
    let dir = tempfile::tempdir().unwrap();
    let bin = dir
        .path()
        .join("adapters/ppsspp/work/ppsspp/build-headless")
        .join(if cfg!(windows) {
            "Release/PPSSPPHeadless.exe"
        } else {
            "PPSSPPHeadless"
        });
    std::fs::create_dir_all(bin.parent().unwrap()).unwrap();
    std::fs::write(&bin, b"fake PPSSPPHeadless").unwrap();
    #[cfg(unix)]
    make_executable(&bin);
    assert_eq!(resolve_binary(dir.path()), Some(bin));
}

#[test]
fn resolve_binary_honors_explicit_env() {
    let _lock = lock_env();
    let _env = EnvGuard::new(&["EMUCAP_PPSSPP_BIN"]);
    let dir = tempfile::tempdir().unwrap();
    let explicit = dir.path().join("my-ppsspp-headless");
    std::fs::write(&explicit, b"fake").unwrap();
    #[cfg(unix)]
    make_executable(&explicit);
    std::env::set_var("EMUCAP_PPSSPP_BIN", &explicit);
    assert_eq!(resolve_binary(dir.path()), Some(explicit));
}

#[test]
fn resolve_binary_missing_returns_none() {
    let _lock = lock_env();
    let _env = EnvGuard::new(&["EMUCAP_PPSSPP_BIN"]);
    std::env::remove_var("EMUCAP_PPSSPP_BIN");
    let dir = tempfile::tempdir().unwrap();
    assert_eq!(resolve_binary(dir.path()), None);
}

#[test]
fn resolve_bridge_prefers_release_then_debug() {
    let _lock = lock_env();
    let _env = EnvGuard::new(&["EMUCAP_PSP_BRIDGE_BIN"]);
    std::env::remove_var("EMUCAP_PSP_BRIDGE_BIN");
    let dir = tempfile::tempdir().unwrap();
    let name = super::bridge_binary_name();
    let debug = dir.path().join("target/debug").join(name);
    std::fs::create_dir_all(debug.parent().unwrap()).unwrap();
    std::fs::write(&debug, b"fake bridge").unwrap();
    #[cfg(unix)]
    make_executable(&debug);
    assert_eq!(resolve_bridge(dir.path()), Some(debug.clone()));

    let release = dir.path().join("target/release").join(name);
    std::fs::create_dir_all(release.parent().unwrap()).unwrap();
    std::fs::write(&release, b"fake bridge").unwrap();
    #[cfg(unix)]
    make_executable(&release);
    assert_eq!(resolve_bridge(dir.path()), Some(release));
}

#[test]
fn resolve_bridge_honors_explicit_env() {
    let _lock = lock_env();
    let _env = EnvGuard::new(&["EMUCAP_PSP_BRIDGE_BIN"]);
    let dir = tempfile::tempdir().unwrap();
    let explicit = dir.path().join("my-bridge");
    std::fs::write(&explicit, b"fake").unwrap();
    #[cfg(unix)]
    make_executable(&explicit);
    std::env::set_var("EMUCAP_PSP_BRIDGE_BIN", &explicit);
    assert_eq!(resolve_bridge(dir.path()), Some(explicit));
}

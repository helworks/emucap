use super::*;

fn identity_methods() -> Vec<String> {
    vec!["status".to_string(), "step".to_string()]
}

#[test]
fn embedded_contract_sources_validate() {
    assert!(validate_sources(catalog(), registry()).is_empty());
}

#[test]
fn multi_operation_public_feature_can_expose_each_method_directly() {
    let mut catalog = catalog().clone();
    let feature = catalog
        .features
        .iter_mut()
        .find(|feature| feature.id == "debug.breakpoint")
        .unwrap();
    feature.route = None;

    let errors = validate_sources(&catalog, registry());
    assert!(errors.is_empty(), "{errors:#?}");
}

#[test]
fn internal_wire_features_cannot_leak_into_an_mcp_route() {
    let mut catalog = catalog().clone();
    let feature = catalog
        .features
        .iter_mut()
        .find(|feature| feature.id == "transport.hello")
        .unwrap();
    feature.route = Some("debug".into());

    let errors = validate_sources(&catalog, registry());
    assert!(errors
        .iter()
        .any(|error| error == "non-public feature transport.hello cannot declare an MCP route"));
}

#[test]
fn public_features_can_use_only_declared_role_drawers() {
    let mut catalog = catalog().clone();
    let feature = catalog
        .features
        .iter_mut()
        .find(|feature| feature.id == "memory.write")
        .unwrap();
    feature.route = Some("platform_extras".into());

    let errors = validate_sources(&catalog, registry());
    assert!(errors
        .iter()
        .any(|error| error == "unknown public route platform_extras for memory.write"));
}

#[test]
fn every_method_has_exactly_one_feature_owner() {
    let mut owners = BTreeMap::new();
    for feature in &catalog().features {
        for method in &feature.methods {
            assert!(
                owners.insert(method, &feature.id).is_none(),
                "duplicate method owner: {method}"
            );
        }
    }
}

#[test]
fn debug_selector_expectations_are_owned_by_the_public_features_that_accept_them() {
    for (feature_id, expected) in [
        ("state.read", &["STATE.FILTER.1", "DEBUG.CPU.SELECT.1"][..]),
        ("execution.pause", &["DEBUG.CPU.SELECT.1"][..]),
        ("execution.resume", &["DEBUG.CPU.SELECT.1"][..]),
        ("execution.step", &["DEBUG.CPU.SELECT.1"][..]),
        (
            "debug.disassemble",
            &["DEBUG.CPU.SELECT.1", "DEBUG.MODE.SELECT.1"][..],
        ),
        ("debug.call-stack", &["DEBUG.CPU.SELECT.1"][..]),
    ] {
        let feature = catalog()
            .features
            .iter()
            .find(|feature| feature.id == feature_id)
            .unwrap_or_else(|| panic!("missing feature {feature_id}"));
        for expectation in expected {
            assert!(
                feature
                    .expectations
                    .iter()
                    .any(|value| value == expectation),
                "{feature_id} must own {expectation}"
            );
        }
    }
}

#[test]
fn unreported_adapter_is_not_promoted() {
    let status = validate_advertisement(
        &ContractAdvertisement::Unreported,
        Some("a"),
        Some("s"),
        &[],
    );
    assert_eq!(status.state, "unreported");
    assert!(status.active_exceptions.is_empty());
}

#[test]
fn known_scoped_advertisement_validates() {
    let value = advertisement_value(&["nds.execution.frame-step-vblank"]);
    let ad = ContractAdvertisement::Reported(serde_json::from_value(value).unwrap());
    let status = validate_advertisement(
        &ad,
        Some("desmume-nds-rust-gdb"),
        Some("nds"),
        &identity_methods(),
    );
    assert_eq!(status.state, "validated", "{:?}", status.errors);
    assert_eq!(
        status.constraints["execution.step.units"],
        json!(["frames", "instructions"])
    );
    assert_eq!(
        status.constraints["execution.step.frames.clock"],
        json!("nds_vblank_start_complete")
    );
    assert_eq!(
        status.constraints["execution.step.frames.cpu"],
        json!("shared_scheduler")
    );
    assert_eq!(
        status.constraints["execution.step.frames.terminal_state"],
        json!("frozen")
    );
}

#[test]
fn ppsspp_frame_step_advertises_vblank_clock_and_frozen_terminal() {
    let value = advertisement_value(&["ppsspp.execution.frame-step-vblank"]);
    let ad = ContractAdvertisement::Reported(serde_json::from_value(value).unwrap());
    let methods = ["status", "step", "step_instructions"]
        .into_iter()
        .map(str::to_string)
        .collect::<Vec<_>>();
    let status = validate_advertisement(&ad, Some("ppsspp-rust-ws"), Some("psp"), &methods);

    assert_eq!(status.state, "validated", "{:?}", status.errors);
    assert_eq!(
        status.constraints["execution.step.units"],
        json!(["frames", "instructions"])
    );
    assert_eq!(
        status.constraints["execution.step.frames.clock"],
        json!("psp_vblank_start")
    );
    assert_eq!(
        status.constraints["execution.step.frames.terminal_state"],
        json!("frozen")
    );
    assert_eq!(
        status.constraints["execution.step.frames.presented_output"],
        json!("not_claimed")
    );
}

#[test]
fn ppsspp_call_stack_advertises_frozen_best_effort_boundary() {
    let value = advertisement_value(&["ppsspp.call-stack.frozen-best-effort"]);
    let ad = ContractAdvertisement::Reported(serde_json::from_value(value).unwrap());
    let methods = ["status", "call_stack"]
        .into_iter()
        .map(str::to_string)
        .collect::<Vec<_>>();
    let status = validate_advertisement(&ad, Some("ppsspp-rust-ws"), Some("psp"), &methods);

    assert_eq!(status.state, "validated", "{:?}", status.errors);
    assert_eq!(
        status.constraints["debug.call-stack.execution_states.allowed"],
        json!(["frozen"])
    );
    assert_eq!(status.constraints["debug.call-stack.max_depth"], json!(256));
    assert_eq!(status.authority["debug.call-stack"], json!("best_effort"));
}

#[test]
fn neogeo_call_stack_advertises_frozen_best_effort_boundary() {
    let value = advertisement_value(&["neogeo.call-stack.frozen-best-effort"]);
    let ad = ContractAdvertisement::Reported(serde_json::from_value(value).unwrap());
    let methods = ["status", "call_stack"]
        .into_iter()
        .map(str::to_string)
        .collect::<Vec<_>>();
    for system in ["neogeo_mvs", "neogeo_aes", "neogeo_cd"] {
        let status =
            validate_advertisement(&ad, Some("mame-neogeo-rust-gdb"), Some(system), &methods);
        assert_eq!(status.state, "validated", "{:?}", status.errors);
        assert_eq!(
            status.constraints["debug.call-stack.execution_states.allowed"],
            json!(["frozen"])
        );
        assert_eq!(status.constraints["debug.call-stack.max_depth"], json!(64));
        assert_eq!(status.authority["debug.call-stack"], json!("best_effort"));
    }
}

#[test]
fn mesen_instruction_step_advertises_main_cpu_scope_without_the_absent_exception() {
    for system in ["snes", "gamegear", "gb", "gba", "nes"] {
        let value = advertisement_value(&["mesen.execution.instruction-step-main-cpu"]);
        let ad = ContractAdvertisement::Reported(serde_json::from_value(value).unwrap());
        let methods = ["status", "step", "step_instructions"]
            .into_iter()
            .map(str::to_string)
            .collect::<Vec<_>>();

        let status = validate_advertisement(&ad, Some("mesen2-live"), Some(system), &methods);

        assert_eq!(status.state, "validated", "{system}: {:?}", status.errors);
        assert_eq!(
            status.constraints["execution.step.instructions.cpu"],
            json!("main")
        );
        assert_eq!(
            status.constraints["execution.step.instructions.auxiliary_clocks"],
            json!("unspecified")
        );
        assert!(!status
            .active_exceptions
            .iter()
            .any(|id| id == "mesen.execution.instruction-step-absent"));
    }
}

#[test]
fn dolphin_reset_advertises_native_button_release_and_frozen_terminal() {
    for system in ["gamecube", "gc", "ngc", "wii"] {
        let value = advertisement_value(&["dolphin.reset.native-button-tap"]);
        let ad = ContractAdvertisement::Reported(serde_json::from_value(value).unwrap());
        let methods = ["status", "reset"]
            .into_iter()
            .map(str::to_string)
            .collect::<Vec<_>>();

        let status = validate_advertisement(&ad, Some("dolphin-native"), Some(system), &methods);

        assert_eq!(status.state, "validated", "{system}: {:?}", status.errors);
        assert_eq!(
            status.constraints["execution.reset.kind"],
            json!("native_reset_button_tap")
        );
        assert_eq!(
            status.constraints["execution.reset.completion_boundary"],
            json!("button_release")
        );
        assert_eq!(
            status.constraints["execution.reset.terminal_state"],
            json!("frozen")
        );
    }
}

#[test]
fn public_step_and_compatibility_execution_methods_have_contract_owners() {
    let value = advertisement_value(&[]);
    let ad = ContractAdvertisement::Reported(serde_json::from_value(value).unwrap());
    let methods = ["step", "run_frames", "step_instructions"]
        .into_iter()
        .map(str::to_string)
        .collect::<Vec<_>>();

    let status = validate_advertisement(&ad, Some("adapter"), Some("system"), &methods);
    assert_eq!(status.state, "validated", "{:?}", status.errors);
}

#[test]
fn bounded_advance_features_require_pausing_stops_to_preempt_progress() {
    for feature_id in [
        "execution.step",
        "execution.step-instructions-wire",
        "execution.run-frames-wire",
    ] {
        let feature = catalog()
            .features
            .iter()
            .find(|feature| feature.id == feature_id)
            .unwrap_or_else(|| panic!("missing bounded advance feature {feature_id}"));
        assert!(
            feature
                .expectations
                .iter()
                .any(|expectation| expectation == "TIME.STOP.1"),
            "{feature_id} must preserve configured debugger stops"
        );
    }
}

#[test]
fn dolphin_native_advertisement_exposes_its_composition_limits() {
    let value = advertisement_value(&[
        "dolphin.breakpoint.pausing-subset",
        "dolphin.input-hold.port-zero-only",
        "dolphin.state-save.frozen-only",
        "dolphin.state-load.frozen-only",
        "dolphin.screenshot.running-only",
        "dolphin.call-stack.best-effort",
    ]);
    let ad = ContractAdvertisement::Reported(serde_json::from_value(value).unwrap());
    let methods = [
        "status",
        "step",
        "set_breakpoint",
        "set_input",
        "save_state",
        "load_state",
        "screenshot",
        "call_stack",
    ]
    .into_iter()
    .map(str::to_string)
    .collect::<Vec<_>>();
    let status = validate_advertisement(&ad, Some("dolphin-native"), Some("gamecube"), &methods);

    assert_eq!(status.state, "validated", "{:?}", status.errors);
    assert!(!status.constraints.contains_key("execution.step.units"));
    assert_eq!(
        status.constraints["state.save.execution_states.allowed"],
        json!(["frozen"])
    );
    assert_eq!(
        status.constraints["state.load.execution_states.allowed"],
        json!(["frozen"])
    );
    assert_eq!(status.authority["debug.call-stack"], json!("best_effort"));
    assert_eq!(
        status.constraints["breakpoint.kinds.allowed"],
        json!(["exec", "read", "write"])
    );
    assert_eq!(
        status.constraints["breakpoint.native_ownership"],
        json!("remove_only_matching_emucap_id")
    );
    assert_eq!(
        status.constraints["video.capture.execution_states.allowed"],
        json!(["running"])
    );
}

#[test]
fn dolphin_wii_input_uses_the_scoped_port_zero_contract() {
    let value = advertisement_value(&[
        "dolphin.breakpoint.pausing-subset",
        "dolphin.input-hold.port-zero-only",
        "dolphin.state-save.frozen-only",
        "dolphin.state-load.frozen-only",
        "dolphin.screenshot.running-only",
        "dolphin.call-stack.best-effort",
    ]);
    let ad = ContractAdvertisement::Reported(serde_json::from_value(value).unwrap());
    let methods = ["status", "pause", "step", "set_input"]
        .into_iter()
        .map(str::to_string)
        .collect::<Vec<_>>();

    let status = validate_advertisement(&ad, Some("dolphin-native"), Some("wii"), &methods);

    assert_eq!(status.state, "validated", "{:?}", status.errors);
    assert_eq!(status.constraints["input.ports.allowed"], json!([0]));
}

#[test]
fn xemu_state_advertisement_exposes_frozen_same_generation_loading() {
    let value = advertisement_value(&[
        "xemu.state-save.frozen-only",
        "xemu.state-load.frozen-only",
        "xemu.state-load.same-generation-only",
    ]);
    let ad = ContractAdvertisement::Reported(serde_json::from_value(value).unwrap());
    let methods = ["status", "save_state", "load_state"]
        .into_iter()
        .map(str::to_string)
        .collect::<Vec<_>>();
    let status = validate_advertisement(&ad, Some("xemu-rust-qmp-gdb"), Some("xbox"), &methods);

    assert_eq!(status.state, "validated", "{:?}", status.errors);
    assert_eq!(
        status.constraints["state.save.execution_states.allowed"],
        json!(["frozen"])
    );
    assert_eq!(
        status.constraints["state.load.execution_states.allowed"],
        json!(["frozen"])
    );
    assert_eq!(
        status.constraints["state.load.portability"],
        json!("same_generation_only")
    );
    assert_eq!(
        status.constraints["state.load.media_boundary"],
        json!("exact_current_disc")
    );
}

#[test]
fn unknown_exception_is_unvalidated() {
    let ad = ContractAdvertisement::Reported(AdvertisedContracts {
        catalog: CATALOG_ID.to_string(),
        active_exceptions: vec!["unknown.exception".to_string()],
        constraints: None,
        authority: None,
    });
    let status = validate_advertisement(&ad, Some("a"), Some("s"), &[]);
    assert_eq!(status.state, "unvalidated");
    assert!(status.errors[0].contains("unknown active exception"));
}

#[test]
fn scope_mismatch_is_unvalidated() {
    let value = advertisement_value(&["nds.execution.frame-step-vblank"]);
    let ad = ContractAdvertisement::Reported(serde_json::from_value(value).unwrap());
    let status = validate_advertisement(&ad, Some("wrong"), Some("nds"), &identity_methods());
    assert_eq!(status.state, "unvalidated");
    assert!(status
        .errors
        .iter()
        .any(|error| error.contains("scope adapter")));
}

#[test]
fn unowned_constraint_is_unvalidated() {
    let ad = ContractAdvertisement::Reported(AdvertisedContracts {
        catalog: CATALOG_ID.to_string(),
        active_exceptions: Vec::new(),
        constraints: Some(BTreeMap::from([(
            "input.port.allowed".to_string(),
            json!([0]),
        )])),
        authority: None,
    });
    let status = validate_advertisement(&ad, Some("a"), Some("s"), &[]);
    assert_eq!(status.state, "unvalidated");
    assert!(status
        .errors
        .iter()
        .any(|error| error.contains("constraints do not match")));
}

#[test]
fn method_without_feature_contract_is_unvalidated() {
    let ad = ContractAdvertisement::Reported(AdvertisedContracts {
        catalog: CATALOG_ID.to_string(),
        active_exceptions: Vec::new(),
        constraints: None,
        authority: None,
    });
    let status = validate_advertisement(&ad, Some("a"), Some("s"), &["mystery".to_string()]);
    assert_eq!(status.state, "unvalidated");
    assert!(status
        .errors
        .iter()
        .any(|error| error.contains("no feature contract")));
}

#[test]
fn psoxide_host_advertisement_validates_with_its_exceptions() {
    let exceptions = [
        "psoxide.memory-write.read-only-spaces",
        "psoxide.memory-read.cpu-io-absent",
        "psoxide.breakpoint.exec-pausing-only",
        "psoxide.state-load.external-media",
        "psoxide.screenshot.display-required",
    ];
    let value = advertisement_value(&exceptions);
    let ad = ContractAdvertisement::Reported(serde_json::from_value(value).unwrap());
    // The method set psoxide-emucap-host advertises in hello.
    let methods = [
        "hello",
        "status",
        "get_rom_info",
        "get_state",
        "read_memory",
        "write_memory",
        "read_memory_batch",
        "pause",
        "resume",
        "step",
        "step_instructions",
        "step_input_polls",
        "set_input",
        "press_buttons",
        "screenshot",
        "save_state",
        "load_state",
        "reset",
        "poll_events",
        "set_breakpoint",
        "clear_breakpoint",
        "list_breakpoints",
        "clear_all_breakpoints",
    ]
    .into_iter()
    .map(str::to_string)
    .collect::<Vec<_>>();
    let status = validate_advertisement(&ad, Some("psoxide"), Some("psx"), &methods);

    assert_eq!(status.state, "validated", "{:?}", status.errors);
    assert_eq!(
        status.constraints["memory.write.excluded_types"],
        json!(["bios", "vram"])
    );
    assert_eq!(
        status.constraints["breakpoint.kinds.allowed"],
        json!(["exec"])
    );
    assert_eq!(
        status.constraints["state.load.media_boundary"],
        json!("current_disc_and_bios_preserved")
    );
    // Scope is exact: the Mednafen PS1 backend cannot claim PSoXide's narrowings.
    let foreign = validate_advertisement(&ad, Some("mednafen"), Some("psx"), &methods);
    assert_eq!(foreign.state, "unvalidated");
}

#[test]
fn melonds_producer_advertisement() {
    let exceptions = [
        "melonds.execution.instruction-step-absent",
        "melonds.input-hold.port-zero-only",
        "melonds.state-load.external-media",
    ];
    let value = advertisement_value(&exceptions);
    let ad = ContractAdvertisement::Reported(serde_json::from_value(value).unwrap());
    // The method set adapters/_common/emucap_producer advertises with savestates enabled.
    let methods = [
        "hello",
        "status",
        "get_rom_info",
        "get_state",
        "read_memory",
        "write_memory",
        "read_memory_batch",
        "pause",
        "resume",
        "step",
        "set_input",
        "screenshot",
        "save_state",
        "load_state",
        "poll_events",
        "list_breakpoints",
        "clear_all_breakpoints",
        "reset",
    ]
    .into_iter()
    .map(str::to_string)
    .collect::<Vec<_>>();
    let status = validate_advertisement(&ad, Some("melonds"), Some("nds"), &methods);
    assert_eq!(status.state, "validated", "{:?}", status.errors);
    assert_eq!(
        status.constraints["execution.step.units"],
        json!(["frames"])
    );
    assert_eq!(status.constraints["input.ports.allowed"], json!([0]));
    let foreign = validate_advertisement(&ad, Some("desmume_nds"), Some("nds"), &methods);
    assert_eq!(foreign.state, "unvalidated");
}

#[test]
fn azahar_producer_advertisement() {
    let exceptions = [
        "azahar.execution.instruction-step-absent",
        "azahar.input-hold.port-zero-only",
        "azahar.state-load.external-media",
    ];
    let value = advertisement_value(&exceptions);
    let ad = ContractAdvertisement::Reported(serde_json::from_value(value).unwrap());
    // The method set adapters/_common/emucap_producer advertises with savestates enabled.
    let methods = [
        "hello",
        "status",
        "get_rom_info",
        "get_state",
        "read_memory",
        "write_memory",
        "read_memory_batch",
        "pause",
        "resume",
        "step",
        "set_input",
        "screenshot",
        "save_state",
        "load_state",
        "poll_events",
        "list_breakpoints",
        "clear_all_breakpoints",
        "reset",
    ]
    .into_iter()
    .map(str::to_string)
    .collect::<Vec<_>>();
    let status = validate_advertisement(&ad, Some("azahar"), Some("3ds"), &methods);
    assert_eq!(status.state, "validated", "{:?}", status.errors);
    assert_eq!(status.constraints["execution.step.units"], json!(["frames"]));
    assert_eq!(status.constraints["input.ports.allowed"], json!([0]));
    let foreign = validate_advertisement(&ad, Some("desmume_nds"), Some("3ds"), &methods);
    assert_eq!(foreign.state, "unvalidated");
}

#[test]
fn vita3k_producer_advertisement() {
    let exceptions = [
        "vita3k.execution.instruction-step-absent",
        "vita3k.input-hold.port-zero-only",
    ];
    let value = advertisement_value(&exceptions);
    let ad = ContractAdvertisement::Reported(serde_json::from_value(value).unwrap());
    // The method set adapters/_common/emucap_producer advertises with savestates enabled.
    let methods = [
        "hello",
        "status",
        "get_rom_info",
        "get_state",
        "read_memory",
        "write_memory",
        "read_memory_batch",
        "pause",
        "resume",
        "step",
        "set_input",
        "screenshot",
        "poll_events",
        "list_breakpoints",
        "clear_all_breakpoints",
        "reset",
    ]
    .into_iter()
    .map(str::to_string)
    .collect::<Vec<_>>();
    let status = validate_advertisement(&ad, Some("vita3k"), Some("psvita"), &methods);
    assert_eq!(status.state, "validated", "{:?}", status.errors);
    assert_eq!(
        status.constraints["execution.step.units"],
        json!(["frames"])
    );
    assert_eq!(status.constraints["input.ports.allowed"], json!([0]));
    let foreign = validate_advertisement(&ad, Some("desmume_nds"), Some("psvita"), &methods);
    assert_eq!(foreign.state, "unvalidated");
}

#[test]
fn rpcs3_producer_advertisement() {
    let exceptions = [
        "rpcs3.execution.instruction-step-absent",
        "rpcs3.input-hold.port-zero-only",
    ];
    let value = advertisement_value(&exceptions);
    let ad = ContractAdvertisement::Reported(serde_json::from_value(value).unwrap());
    // The method set adapters/_common/emucap_producer advertises with savestates enabled.
    let methods = [
        "hello",
        "status",
        "get_rom_info",
        "get_state",
        "read_memory",
        "write_memory",
        "read_memory_batch",
        "pause",
        "resume",
        "step",
        "set_input",
        "screenshot",
        "poll_events",
        "list_breakpoints",
        "clear_all_breakpoints",
        "reset",
    ]
    .into_iter()
    .map(str::to_string)
    .collect::<Vec<_>>();
    let status = validate_advertisement(&ad, Some("rpcs3"), Some("ps3"), &methods);
    assert_eq!(status.state, "validated", "{:?}", status.errors);
    assert_eq!(
        status.constraints["execution.step.units"],
        json!(["frames"])
    );
    assert_eq!(status.constraints["input.ports.allowed"], json!([0]));
    let foreign = validate_advertisement(&ad, Some("desmume_nds"), Some("ps3"), &methods);
    assert_eq!(foreign.state, "unvalidated");
}

#[test]
fn cemu_producer_advertisement() {
    let exceptions = [
        "cemu.execution.instruction-step-absent",
        "cemu.input-hold.port-zero-only",
        "cemu.state-load.external-media",
    ];
    let value = advertisement_value(&exceptions);
    let ad = ContractAdvertisement::Reported(serde_json::from_value(value).unwrap());
    // The method set adapters/_common/emucap_producer advertises with savestates enabled.
    let methods = [
        "hello",
        "status",
        "get_rom_info",
        "get_state",
        "read_memory",
        "write_memory",
        "read_memory_batch",
        "pause",
        "resume",
        "step",
        "set_input",
        "screenshot",
        "save_state",
        "load_state",
        "poll_events",
        "list_breakpoints",
        "clear_all_breakpoints",
        "reset",
    ]
    .into_iter()
    .map(str::to_string)
    .collect::<Vec<_>>();
    let status = validate_advertisement(&ad, Some("cemu"), Some("wiiu"), &methods);
    assert_eq!(status.state, "validated", "{:?}", status.errors);
    assert_eq!(
        status.constraints["execution.step.units"],
        json!(["frames"])
    );
    assert_eq!(status.constraints["input.ports.allowed"], json!([0]));
    let foreign = validate_advertisement(&ad, Some("desmume_nds"), Some("wiiu"), &methods);
    assert_eq!(foreign.state, "unvalidated");
}

#[test]
fn xenia_producer_advertisement() {
    let exceptions = [
        "xenia.execution.instruction-step-absent",
        "xenia.input-hold.port-zero-only",
        "xenia.state-load.external-media",
    ];
    let value = advertisement_value(&exceptions);
    let ad = ContractAdvertisement::Reported(serde_json::from_value(value).unwrap());
    // The method set adapters/_common/emucap_producer advertises with savestates enabled.
    let methods = [
        "hello",
        "status",
        "get_rom_info",
        "get_state",
        "read_memory",
        "write_memory",
        "read_memory_batch",
        "pause",
        "resume",
        "step",
        "set_input",
        "screenshot",
        "save_state",
        "load_state",
        "poll_events",
        "list_breakpoints",
        "clear_all_breakpoints",
        "reset",
    ]
    .into_iter()
    .map(str::to_string)
    .collect::<Vec<_>>();
    let status = validate_advertisement(&ad, Some("xenia"), Some("x360"), &methods);
    assert_eq!(status.state, "validated", "{:?}", status.errors);
    assert_eq!(
        status.constraints["execution.step.units"],
        json!(["frames"])
    );
    assert_eq!(status.constraints["input.ports.allowed"], json!([0]));
    let foreign = validate_advertisement(&ad, Some("desmume_nds"), Some("x360"), &methods);
    assert_eq!(foreign.state, "unvalidated");
}

#[test]
fn timeline_blocked_adapters() {
    for (adapter, system, id) in [
        ("mednafen", "psx", "mednafen.timeline.replay-blocked"),
        ("xemu-rust-qmp-gdb", "xbox", "xemu.timeline.replay-blocked"),
        ("ppsspp-rust-ws", "psp", "ppsspp.timeline.save-load-blocked"),
        ("rpcs3", "ps3", "rpcs3.timeline.blocked"),
    ] {
        let active =
            server_composite_exceptions("execution.timeline-seek", Some(adapter), Some(system));
        assert_eq!(
            active.iter().map(|e| e.id.as_str()).collect::<Vec<_>>(),
            vec![id],
            "{adapter}/{system}"
        );
        let exception = active[0];
        assert_eq!(exception.kind, "capability_absent");
        assert!(
            exception.constraints["execution.timeline-seek.unavailable_reason"]
                .as_str()
                .is_some_and(|reason| !reason.is_empty())
        );
    }
    for (adapter, system) in [
        ("melonds", "nds"),
        ("dolphin-native", "gamecube"),
        ("mednafen", "ss"),
        ("vita3k", "psvita"),
    ] {
        assert!(
            server_composite_exceptions("execution.timeline-seek", Some(adapter), Some(system))
                .is_empty(),
            "{adapter}/{system}"
        );
    }
}

#[test]
fn server_composite_exceptions_are_never_adapter_advertised_features() {
    for exception in &registry().exceptions {
        if exception.activation.contains_key("server_composite") {
            assert_eq!(exception.feature, "execution.timeline-seek");
        }
    }
}

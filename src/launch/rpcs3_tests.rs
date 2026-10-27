use super::*;

#[test]
fn rpcs3_host_admits_its_content() {
    assert_eq!(ADAPTER.adapter, "rpcs3");
    assert_eq!(ADAPTER.binary_env, "EMUCAP_RPCS3_BIN");
    let temp = tempfile::tempdir().unwrap();
    for name in ["helengine_ps3.self", "EBOOT.BIN"] {
        let content = temp.path().join(name);
        std::fs::write(&content, b"x").unwrap();
        ADAPTER.validate_content(&content).unwrap();
    }
    let other = temp.path().join("game.iso");
    std::fs::write(&other, b"x").unwrap();
    assert!(ADAPTER.validate_content(&other).is_err());
}

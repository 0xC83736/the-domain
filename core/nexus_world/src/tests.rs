use crate::manifest::*;
use crate::registry::*;

const REGOLITH: &str = include_str!("../../../realms/regolith.json");

fn fake(id: &str, version: u32) -> ZoneProfile {
    let mut p = ZoneProfile::from_json(REGOLITH).unwrap();
    p.id = id.to_string();
    p.version = version;
    p
}

#[test]
fn sample_manifest_parses_and_round_trips() {
    let p = ZoneProfile::from_json(REGOLITH).unwrap();
    assert_eq!(p.id, "regolith");
    assert_eq!(p.owner, Owner::FirstParty);
    let again = ZoneProfile::from_json(&p.to_json()).unwrap();
    assert_eq!(p, again);
}

#[test]
fn malformed_json_is_rejected() {
    assert!(matches!(
        ZoneProfile::from_json("{ not json"),
        Err(ManifestError::Parse(_))
    ));
}

#[test]
fn unknown_fields_are_rejected() {
    let text = REGOLITH.replace("\"cluster\"", "\"surprise\": 1, \"cluster\"");
    assert!(matches!(
        ZoneProfile::from_json(&text),
        Err(ManifestError::Parse(_))
    ));
}

#[test]
fn invalid_values_are_rejected() {
    let mut p = fake("ok", 1);
    p.id = "Bad Id".into();
    assert!(matches!(p.validate(), Err(ManifestError::BadId(_))));

    let mut p = fake("ok", 1);
    p.version = 0;
    assert_eq!(p.validate(), Err(ManifestError::BadVersion));

    let mut p = fake("ok", 1);
    p.mode.svo_share = 0.5;
    assert_eq!(p.validate(), Err(ManifestError::BadShares));

    let mut p = fake("ok", 1);
    p.physics.gravity = 0.0;
    assert_eq!(p.validate(), Err(ManifestError::BadGravity));

    let mut p = fake("ok", 1);
    p.physics.air_control = 1.5;
    assert_eq!(p.validate(), Err(ManifestError::BadAirControl));

    let mut p = fake("ok", 1);
    p.caps.npcs = 0;
    assert_eq!(p.validate(), Err(ManifestError::BadCaps));

    let mut p = fake("ok", 1);
    p.budget.vram_mb = MAX_VRAM_MB + 1;
    assert_eq!(
        p.validate(),
        Err(ManifestError::VramOverCeiling(MAX_VRAM_MB + 1))
    );
}

#[test]
fn creator_realms_have_a_tighter_cap() {
    let mut p = fake("creator-realm", 1);
    p.owner = Owner::Creator;
    p.caps.avatars_per_shard = CREATOR_MAX_AVATARS_PER_SHARD + 1;
    assert_eq!(p.validate(), Err(ManifestError::CreatorCapExceeded));
    p.caps.avatars_per_shard = CREATOR_MAX_AVATARS_PER_SHARD;
    assert!(p.validate().is_ok());
}

#[test]
fn published_versions_are_immutable() {
    let mut reg = WorldZoneRegistry::new();
    reg.register(fake("a", 1)).unwrap();
    // Identical re-registration is a no-op.
    reg.register(fake("a", 1)).unwrap();
    let mut changed = fake("a", 1);
    changed.name = "Changed".into();
    assert_eq!(
        reg.register(changed),
        Err(RegistryError::ImmutableVersion {
            id: "a".into(),
            version: 1
        })
    );
    assert_eq!(reg.get("a", 1).unwrap().name, "Regolith");
}

#[test]
fn higher_version_activates_and_rollback_is_a_pointer_move() {
    let mut reg = WorldZoneRegistry::new();
    reg.register(fake("a", 1)).unwrap();
    let mut v2 = fake("a", 2);
    v2.name = "Regolith 2".into();
    reg.register(v2).unwrap();
    assert_eq!(reg.active("a").unwrap().version, 2);

    reg.set_active("a", 1).unwrap();
    assert_eq!(reg.active("a").unwrap().version, 1);
    // Version 2 is untouched by the rollback.
    assert_eq!(reg.get("a", 2).unwrap().name, "Regolith 2");

    assert_eq!(
        reg.set_active("a", 9),
        Err(RegistryError::UnknownVersion {
            id: "a".into(),
            version: 9
        })
    );
    assert_eq!(
        reg.set_active("zzz", 1),
        Err(RegistryError::UnknownRealm("zzz".into()))
    );
}

#[test]
fn invalid_manifest_never_enters_the_registry() {
    let mut reg = WorldZoneRegistry::new();
    let mut bad = fake("bad", 1);
    bad.mode.nanite_share = 2.0;
    assert!(reg.register(bad).is_err());
    assert!(reg.is_empty());
}

#[test]
fn three_hundred_realms_load_and_need_25_halls() {
    let mut reg = WorldZoneRegistry::new();
    for i in 0..300 {
        let mut p = fake(&format!("realm-{i:03}"), 1);
        p.cluster = if i % 2 == 0 { "frontier".into() } else { "arcade".into() };
        reg.register(p).unwrap();
    }
    assert_eq!(reg.len(), 300);
    assert_eq!(reg.gate_halls_needed(), 25);
    assert_eq!(reg.by_cluster("frontier").len(), 150);
    // Stable ordering for the Atlas.
    let ids: Vec<_> = reg.by_cluster("arcade").iter().map(|p| p.id.clone()).collect();
    let mut sorted = ids.clone();
    sorted.sort();
    assert_eq!(ids, sorted);
}

#[test]
fn hall_count_matches_the_spec_at_each_scale() {
    for (realms, halls) in [(6usize, 1usize), (36, 3), (100, 9), (300, 25)] {
        let mut reg = WorldZoneRegistry::new();
        for i in 0..realms {
            reg.register(fake(&format!("r{i}"), 1)).unwrap();
        }
        assert_eq!(reg.gate_halls_needed(), halls, "{realms} realms");
    }
}

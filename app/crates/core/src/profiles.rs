// SPDX-License-Identifier: MIT
//! Parsers for `gamingprofile.xml` (scenario profiles) and `supports.xml`
//! (game executable list) from Gaming Center.

use quick_xml::events::Event;
use quick_xml::reader::Reader;
use serde::{Deserialize, Serialize};
use std::collections::HashMap;
use thiserror::Error;

/// Error during `gamingprofile.xml` or `supports.xml` parsing.
#[derive(Debug, Error, PartialEq, Eq)]
pub enum ProfileError {
    #[error("xml error: {0}")]
    Xml(String),
}

impl From<quick_xml::Error> for ProfileError {
    fn from(err: quick_xml::Error) -> Self {
        ProfileError::Xml(err.to_string())
    }
}

/// One `<Profile>` entry of the mode list.
#[derive(Debug, PartialEq, Eq, Clone, Default, Serialize, Deserialize)]
pub struct ProfileMode {
    pub name: String,
    pub scene: String,
    pub mute: String,
    pub volume: String,
    pub oc: String,
    pub led: String,
}

/// Whole `gamingprofile.xml`: global settings plus the mode list.
#[derive(Debug, PartialEq, Eq, Clone, Default, Serialize, Deserialize)]
pub struct GamingProfileDb {
    pub settings: HashMap<String, String>,
    pub modes: Vec<ProfileMode>,
}

/// One `<Game>` entry of `supports.xml`.
#[derive(Debug, PartialEq, Eq, Clone, Serialize, Deserialize)]
pub struct GameEntry {
    pub name: String,
    pub exe: String,
}

fn attr_value(e: &quick_xml::events::BytesStart<'_>, reader: &Reader<&[u8]>, key: &[u8]) -> String {
    for attr in e.attributes().flatten() {
        if attr.key.as_ref() == key {
            return attr
                .decode_and_unescape_value(reader.decoder())
                .unwrap_or_default()
                .into_owned();
        }
    }
    String::new()
}

/// Parse `gamingprofile.xml` from a string.
pub fn parse_profiles(xml: &str) -> Result<GamingProfileDb, ProfileError> {
    let mut reader = Reader::from_str(xml);
    reader.config_mut().trim_text(true);
    let mut buf = Vec::new();
    let mut db = GamingProfileDb::default();
    loop {
        match reader.read_event_into(&mut buf) {
            Err(e) => return Err(ProfileError::Xml(e.to_string())),
            Ok(Event::Eof) => break,
            Ok(Event::Start(ref e)) | Ok(Event::Empty(ref e)) => match e.name().as_ref() {
                b"Setting" => {
                    let name = attr_value(e, &reader, b"Name");
                    let value = attr_value(e, &reader, b"Value");
                    if !name.is_empty() {
                        db.settings.insert(name, value);
                    }
                }
                b"Profile" => {
                    db.modes.push(ProfileMode {
                        name: attr_value(e, &reader, b"Name"),
                        scene: attr_value(e, &reader, b"Scene"),
                        mute: attr_value(e, &reader, b"Mute"),
                        volume: attr_value(e, &reader, b"Volume"),
                        oc: attr_value(e, &reader, b"OC"),
                        led: attr_value(e, &reader, b"LED"),
                    });
                }
                _ => {}
            },
            _ => {}
        }
        buf.clear();
    }
    Ok(db)
}

/// Parse `supports.xml` from a string.
pub fn parse_supported_games(xml: &str) -> Result<Vec<GameEntry>, ProfileError> {
    let mut reader = Reader::from_str(xml);
    reader.config_mut().trim_text(true);
    let mut buf = Vec::new();
    let mut games = Vec::new();
    loop {
        match reader.read_event_into(&mut buf) {
            Err(e) => return Err(ProfileError::Xml(e.to_string())),
            Ok(Event::Eof) => break,
            Ok(Event::Start(ref e)) | Ok(Event::Empty(ref e)) if e.name().as_ref() == b"Game" => {
                games.push(GameEntry {
                    name: attr_value(e, &reader, b"Name"),
                    exe: attr_value(e, &reader, b"ExecuteFileName"),
                });
            }
            _ => {}
        }
        buf.clear();
    }
    Ok(games)
}

#[cfg(test)]
mod tests {
    use super::*;

    const PROFILES_FIXTURE: &str = concat!(
        env!("CARGO_MANIFEST_DIR"),
        "/../../fixtures/gamingprofile.xml"
    );
    const SUPPORTS_FIXTURE: &str =
        concat!(env!("CARGO_MANIFEST_DIR"), "/../../fixtures/supports.xml");

    #[test]
    fn parses_vendor_profiles() {
        let xml = std::fs::read_to_string(PROFILES_FIXTURE).unwrap();
        let db = parse_profiles(&xml).unwrap();
        assert_eq!(
            db.settings.get("SelectedMode").map(String::as_str),
            Some("Working")
        );
        let names: Vec<_> = db.modes.iter().map(|m| m.name.as_str()).collect();
        assert!(names.contains(&"WorkingMode"), "modes: {names:?}");
        assert!(names.contains(&"DefaultGamingMode"), "modes: {names:?}");
        assert!(names.contains(&"VRMode"), "modes: {names:?}");
        let vr = db.modes.iter().find(|m| m.name == "VRMode").unwrap();
        assert_eq!(vr.oc, "True");
        assert_eq!(vr.led, "Static");
    }

    #[test]
    fn parses_vendor_game_list() {
        let xml = std::fs::read_to_string(SUPPORTS_FIXTURE).unwrap();
        let games = parse_supported_games(&xml).unwrap();
        assert!(games.len() >= 10, "got {} games", games.len());
        assert!(games.iter().any(|g| g.exe == "csgo"), "games: {games:?}");
    }

    #[test]
    fn rejects_malformed_xml() {
        assert!(parse_profiles("<GamingProfile Setting=\"").is_err());
        assert!(parse_supported_games("<GameList Name=\"").is_err());
    }
}

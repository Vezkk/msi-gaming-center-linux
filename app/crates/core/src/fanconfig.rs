// SPDX-License-Identifier: MIT
//! Parser for the vendor `fanconfig.xml` (fan-curve database from Gaming Center).
//!
//! Schema (observed): `root > FanConfigList > FanConfig(modelName, ioController, …)`
//! with `FanInfo`, `FanCurve(knobMode, nameType) > FanCurvePoint(temperature, duty)`
//! and `FanCriticalPoint(temperature, duty, tolerance)`. Unknown elements are
//! skipped so newer file revisions keep parsing.

use quick_xml::events::Event;
use quick_xml::reader::Reader;
use serde::{Deserialize, Serialize};
use thiserror::Error;

/// Error during `fanconfig.xml` parsing.
#[derive(Debug, Error, PartialEq, Eq)]
pub enum FanConfigError {
    #[error("xml error: {0}")]
    Xml(String),
}

impl From<quick_xml::Error> for FanConfigError {
    fn from(err: quick_xml::Error) -> Self {
        FanConfigError::Xml(err.to_string())
    }
}

/// One temperature→duty point of a fan curve.
#[derive(Debug, PartialEq, Eq, Clone, Serialize, Deserialize)]
pub struct FanCurvePoint {
    pub temperature: i32,
    pub duty: i32,
}

/// A named curve, e.g. knobMode "Gaming" for "Cpu".
#[derive(Debug, PartialEq, Eq, Clone, Serialize, Deserialize)]
pub struct FanCurve {
    pub knob_mode: String,
    pub name_type: String,
    pub points: Vec<FanCurvePoint>,
    pub critical: Option<FanCurvePoint>,
}

impl FanCurve {
    /// Serialize this curve to formatted JSON.
    pub fn to_json(&self) -> Result<String, serde_json::Error> {
        serde_json::to_string_pretty(self)
    }

    /// Deserialize a curve from JSON.
    pub fn from_json(json: &str) -> Result<Self, serde_json::Error> {
        serde_json::from_str(json)
    }
}

/// One per-model configuration block.
#[derive(Debug, PartialEq, Eq, Clone, Serialize, Deserialize)]
pub struct FanConfig {
    pub model_name: String,
    pub io_controller: String,
    pub curves: Vec<FanCurve>,
    pub infos: Vec<FanInfo>,
}

/// Maps a curve class to hardware fan channels, e.g. `Cpu → Fan1`.
#[derive(Debug, PartialEq, Eq, Clone, Serialize, Deserialize)]
pub struct FanInfo {
    pub name_type: String,
    pub index_list: String,
}

impl FanInfo {
    /// First channel number from `index_list` (`"Fan1"` → 1).
    pub fn first_channel(&self) -> Option<u8> {
        self.index_list
            .split([',', ' ', ';'])
            .find_map(|tok| tok.trim().strip_prefix("Fan")?.parse::<u8>().ok())
    }
}

/// Whole database.
#[derive(Debug, PartialEq, Eq, Clone, Serialize, Deserialize)]
pub struct FanConfigDb {
    pub version: String,
    pub configs: Vec<FanConfig>,
}

impl FanConfigDb {
    /// All configs matching a model name (exact, case-sensitive like the vendor file).
    pub fn for_model(&self, model: &str) -> Vec<&FanConfig> {
        self.configs
            .iter()
            .filter(|c| c.model_name == model)
            .collect()
    }

    /// Distinct model names in file order.
    pub fn models(&self) -> Vec<&str> {
        let mut out = Vec::new();
        for c in &self.configs {
            if !out.contains(&c.model_name.as_str()) {
                out.push(c.model_name.as_str());
            }
        }
        out
    }
}

/// Parse `fanconfig.xml` from a string. Returns an error on malformed XML;
/// unknown elements/attributes are ignored.
pub fn parse(xml: &str) -> Result<FanConfigDb, FanConfigError> {
    let mut reader = Reader::from_str(xml);
    reader.config_mut().trim_text(true);
    let mut buf = Vec::new();
    let mut db = FanConfigDb {
        version: String::new(),
        configs: Vec::new(),
    };
    let mut current: Option<FanConfig> = None;
    let mut curve: Option<FanCurve> = None;

    loop {
        match reader.read_event_into(&mut buf) {
            Err(e) => return Err(FanConfigError::Xml(e.to_string())),
            Ok(Event::Eof) => break,
            Ok(Event::Start(ref e)) | Ok(Event::Empty(ref e)) => match e.name().as_ref() {
                b"FanConfigList" => {
                    for attr in e.attributes().flatten() {
                        if attr.key.as_ref() == b"version" {
                            db.version = attr
                                .decode_and_unescape_value(reader.decoder())
                                .unwrap_or_default()
                                .into_owned();
                        }
                    }
                }
                b"FanConfig" => {
                    let mut model = String::new();
                    let mut io = String::new();
                    for attr in e.attributes().flatten() {
                        match attr.key.as_ref() {
                            b"modelName" => {
                                model = attr
                                    .decode_and_unescape_value(reader.decoder())
                                    .unwrap_or_default()
                                    .into_owned();
                            }
                            b"ioController" => {
                                io = attr
                                    .decode_and_unescape_value(reader.decoder())
                                    .unwrap_or_default()
                                    .into_owned();
                            }
                            _ => {}
                        }
                    }
                    current = Some(FanConfig {
                        model_name: model,
                        io_controller: io,
                        curves: Vec::new(),
                        infos: Vec::new(),
                    });
                }
                b"FanInfo" => {
                    let mut ntype = String::new();
                    let mut ilist = String::new();
                    for attr in e.attributes().flatten() {
                        match attr.key.as_ref() {
                            b"nameType" => {
                                ntype = attr
                                    .decode_and_unescape_value(reader.decoder())
                                    .unwrap_or_default()
                                    .into_owned();
                            }
                            b"indexList" => {
                                ilist = attr
                                    .decode_and_unescape_value(reader.decoder())
                                    .unwrap_or_default()
                                    .into_owned();
                            }
                            _ => {}
                        }
                    }
                    if let Some(cfg) = current.as_mut() {
                        cfg.infos.push(FanInfo {
                            name_type: ntype,
                            index_list: ilist,
                        });
                    }
                }
                b"FanCurve" => {
                    let mut knob = String::new();
                    let mut ntype = String::new();
                    for attr in e.attributes().flatten() {
                        match attr.key.as_ref() {
                            b"knobMode" => {
                                knob = attr
                                    .decode_and_unescape_value(reader.decoder())
                                    .unwrap_or_default()
                                    .into_owned();
                            }
                            b"nameType" => {
                                ntype = attr
                                    .decode_and_unescape_value(reader.decoder())
                                    .unwrap_or_default()
                                    .into_owned();
                            }
                            _ => {}
                        }
                    }
                    curve = Some(FanCurve {
                        knob_mode: knob,
                        name_type: ntype,
                        points: Vec::new(),
                        critical: None,
                    });
                }
                b"FanCurvePoint" => {
                    let mut t = 0i32;
                    let mut d = 0i32;
                    for attr in e.attributes().flatten() {
                        match attr.key.as_ref() {
                            b"temperature" => {
                                t = attr
                                    .decode_and_unescape_value(reader.decoder())
                                    .unwrap_or_default()
                                    .parse()
                                    .unwrap_or(0);
                            }
                            b"duty" => {
                                d = attr
                                    .decode_and_unescape_value(reader.decoder())
                                    .unwrap_or_default()
                                    .parse()
                                    .unwrap_or(0);
                            }
                            _ => {}
                        }
                    }
                    if let Some(c) = curve.as_mut() {
                        c.points.push(FanCurvePoint {
                            temperature: t,
                            duty: d,
                        });
                    }
                }
                b"FanCriticalPoint" => {
                    let mut t = 0i32;
                    let mut d = 0i32;
                    for attr in e.attributes().flatten() {
                        match attr.key.as_ref() {
                            b"temperature" => {
                                t = attr
                                    .decode_and_unescape_value(reader.decoder())
                                    .unwrap_or_default()
                                    .parse()
                                    .unwrap_or(0);
                            }
                            b"duty" => {
                                d = attr
                                    .decode_and_unescape_value(reader.decoder())
                                    .unwrap_or_default()
                                    .parse()
                                    .unwrap_or(0);
                            }
                            _ => {}
                        }
                    }
                    if let Some(c) = curve.as_mut() {
                        c.critical = Some(FanCurvePoint {
                            temperature: t,
                            duty: d,
                        });
                    }
                }
                _ => {}
            },
            Ok(Event::End(ref e)) => match e.name().as_ref() {
                b"FanCurve" => {
                    if let (Some(cfg), Some(c)) = (current.as_mut(), curve.take()) {
                        cfg.curves.push(c);
                    }
                }
                b"FanConfig" => {
                    if let Some(cfg) = current.take() {
                        db.configs.push(cfg);
                    }
                }
                _ => {}
            },
            _ => {}
        }
        buf.clear();
    }
    Ok(db)
}

#[cfg(test)]
mod tests {
    use super::*;

    const FIXTURE: &str = concat!(env!("CARGO_MANIFEST_DIR"), "/../../fixtures/fanconfig.xml");

    #[test]
    fn parses_vendor_fixture() {
        let xml = std::fs::read_to_string(FIXTURE).unwrap();
        let db = parse(&xml).unwrap();
        assert_eq!(db.version, "0.0.1.7");
        assert!(!db.configs.is_empty());
        // Spot-check the well-known B919 block from RE.
        let b919: Vec<_> = db.for_model("B919");
        assert!(
            !b919.is_empty(),
            "expected B919 configs, models: {:?}",
            db.models()
        );
        let gaming_cpu = b919
            .iter()
            .flat_map(|c| &c.curves)
            .find(|c| c.knob_mode == "Gaming" && c.name_type == "Cpu")
            .expect("Gaming/Cpu curve");
        assert!(gaming_cpu.points.len() >= 5);
        assert_eq!(
            gaming_cpu.points[0],
            FanCurvePoint {
                temperature: 50,
                duty: 20
            }
        );
        assert!(b919.iter().any(|c| c.io_controller == "NCT6685D"));
    }

    #[test]
    fn parses_fan_info_channels() {
        let xml = std::fs::read_to_string(FIXTURE).unwrap();
        let db = parse(&xml).unwrap();
        let b908 = db.for_model("B908");
        assert!(!b908.is_empty());
        let cpu_info = b908
            .iter()
            .flat_map(|c| &c.infos)
            .find(|i| i.name_type == "Cpu")
            .expect("Cpu FanInfo");
        assert_eq!(cpu_info.index_list, "Fan1");
        assert_eq!(cpu_info.first_channel(), Some(1));
    }

    #[test]
    fn rejects_malformed_xml() {
        // Truncated tag: quick-xml reports an error instead of silently ending.
        assert!(parse("<FanConfigList version=\"").is_err());
    }

    #[test]
    fn empty_db_parses() {
        let db =
            parse(r#"<?xml version="1.0"?><root><FanConfigList version="9"/></root>"#).unwrap();
        assert_eq!(db.version, "9");
        assert!(db.configs.is_empty());
    }
}

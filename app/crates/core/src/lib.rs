// SPDX-License-Identifier: MIT
//! msi-gc-core: read-only building blocks for the MSI Gaming Center Linux port.
//!
//! All hardware *writes* (fan PWM, LED, OC) are gated behind [`safety::WriteGate`]
//! and stay disabled unless explicitly enabled by the caller. v1 only reads.

pub mod fanconfig;
pub mod model;
pub mod profiles;
pub mod safety;
pub mod sensors;

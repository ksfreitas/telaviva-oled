# ADR-0017: Windows Rust core and inference as two cdylibs with a C ABI

**Status:** Accepted
**Date:** 2026-10-17
**Feature:** windows-version
**Spec:** [Archived spec](../specs/archived/windows-version/spec.md)

## Context

Linking two Rust staticlibs into one MSVC binary commonly collides on duplicated standard library symbols. A Rust CRT inside the hybrid-CRT shell is also a risk.

## Decision

- Build `telaviva_core.dll` and `telaviva_inference.dll` with `cargo rustc --lib --crate-type cdylib`, through `tools/windows/build-rust-dlls.ps1`.
- The shell links their import libraries.
- The core crate manifest is unchanged.
- Both DLLs keep ABI version 1.

## Alternatives Considered

- **One combined crate re-exporting both ABIs.** Exports from dependency rlibs are unreliable on MSVC.
- **Two staticlibs.** Duplicate symbols.

## Consequences

- The build ships two copies of the standard library and two DLLs.
- Every export change must pass `tools/windows/check-dll-exports.ps1` against the headers.
- The DLL boundary keeps the Rust and shell CRTs separate.

## Non-Obvious Constraints

- Related: [ADR 0001](0001-native-shell-and-rust-core.md) defines the core and inference split that this record implements on Windows.

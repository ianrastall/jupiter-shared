# Third-party dependencies

| Dependency | Use | License and upstream |
| --- | --- | --- |
| Scintilla 5.6.7 | Source editor and its Qt layer (`ScintillaEditBase`), built from `scintilla567.zip` (SHA-512 pinned in `cmake/Scintilla.cmake`) | Historical Permission Notice and Disclaimer. [scintilla.org](https://www.scintilla.org/) |
| Lexilla 5.4.6 | Syntax lexers, built from `lexilla546.zip` | Historical Permission Notice and Disclaimer. [scintilla.org/Lexilla.html](https://www.scintilla.org/Lexilla.html) |
| ropey 1.6 | The session's text rope | MIT. [crates.io/crates/ropey](https://crates.io/crates/ropey) |
| encoding_rs 0.8 | Decoding and encoding UTF-16 and Windows-1252 | (Apache-2.0 OR MIT) AND BSD-3-Clause. [crates.io/crates/encoding_rs](https://crates.io/crates/encoding_rs) |
| regex 1 | Find and replace | MIT OR Apache-2.0. [crates.io/crates/regex](https://crates.io/crates/regex) |
| Rust standard library | Linked into the core | MIT OR Apache-2.0 |
| Qt 6.12.x | Core, Gui, Widgets; Test for the tests | LGPL-3.0 |
| titania-ui v0.7.0 | Build conventions, theme for the proof app | The Unlicense |
| Catch2 v3 | Tests, through the vcpkg manifest | BSL-1.0 |

`third_party/scintilla-qt/QTextCodec` is part of this repository (MIT): a stand-in for Qt 5's `QTextCodec` so Scintilla's Qt layer builds without Qt Core5Compat. Cargo.lock pins every crate, including the dependencies of those above. Apps that ship the editor include this table's entries in their own `THIRD_PARTY.md`.

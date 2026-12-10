# jupiter-shared

- Read `docs/plan.md` first: it is the plan for the whole suite (JupiterEdit, JupiterMD, JupiterHTML and this library). Update it when a decision changes or a phase finishes.
- Follow `D:\titania\AGENTS.md`, `D:\titania\design-specs\stack.md` and `D:\titania\design-specs\style.md`.
- This is a library, not an app: no installer. Apps consume it with `FetchContent` at a pinned tag; a change that an app needs is released as a new tag.
- Keep Markdown, HTML and chess code out of this repository. Domain crates live in the app that uses them.
- The Rust session owns text, revisions and undo. The editor widget never keeps a second undo history (plan §4.1).
- Build and test inside `D:\titania\toolchain\Enter-Toolchain.ps1` with the shipped presets; Cargo runs as part of the CMake build. The proof app (`proof/`) and the tests build only when this repository is the top-level project.
- The editor reports user edits when the event that made them returns (`SourceEditor::event`, `viewportEvent`). Keep any new command that edits through Scintilla flushing the same way, and keep the randomized synchronization test passing.
- Measure the editor's heavy paths in Release with `editor_tests "[measure]"` and record them in `HANDOFF.md`.

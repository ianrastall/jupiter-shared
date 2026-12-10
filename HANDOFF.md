# Handoff

## 10 December 2026 · 0.1.0

Phase 1 of [the plan](docs/plan.md): the document core moved from Jupiter Edit into a Cargo workspace (`jupiter_document`, `jupiter_bridge`), the internal C header and C++ wrapper, Scintilla and Lexilla built from pinned archives, `DocumentViewModel`, `SourceEditor`, the proof app and tests. JupiterEdit 0.2.0 is the first consumer.

What the editor does now: typing, deleting, selections, multiple carets, clipboard and input-method composition are reported to the Rust session as one action per event; undo and redo come back from the session as edits. Enter inserts the document's dominant line break. Opening and saving run on the thread pool; typing during a save leaves the document dirty, at the right undo point.

Not done in this phase: find and replace in the editor (the Rust `find` and `folder` modules moved across but have no bridge functions yet), external-change watching, reload, tabs, syntax colours (they belong in `titania-ui`), large-file mode.

### Editor proof (plan §4.2)

| Check | Result |
| --- | --- |
| Randomized synchronization | Passes: 1,500 random operations (typing including é, €, emoji and tabs, Enter, Backspace, Delete, caret and selection moves, Ctrl+Z, Ctrl+Y, compositions), editor text compared with the session's after each; then undo to empty. `editor.source_editor`. |
| Input methods | Simulated compositions pass (preedit, update, commit; one undo step). Not yet tried with a real Japanese or Chinese IME: run `JupiterEditorProof.exe`. |
| Screen readers | **Fails.** `ScintillaEditBase` exposes no accessibility interface: UI Automation sees no text element in the window. Needs a `QAccessibleInterface` (text and editable-text) for the editor before JupiterEdit is used with Narrator or NVDA. |
| 5 MB single line | Opens and edits (numbers below). Needed `SCI_STYLESETCHECKMONOSPACED`; without it each keystroke re-measured the whole line through Qt (2.5 s). |
| 150% and mixed DPI | Not yet checked by hand. Scintilla 5.6.7's Qt layer handles `DevicePixelRatioChange`. |

## Performance

Release, `editor_tests "[measure]"`, offscreen platform, one thread on the GUI side, 10 December 2026. "Open and load" is reading and decoding on the pool plus loading Scintilla; "keystroke" is the mean of 200 keystrokes at the end of the file, each reported to the session.

| Corpus | Open and load | Keystroke | Save |
| --- | --- | --- | --- |
| 5 MB single line of ASCII | 69 ms (was 2,609 ms) | 47.6 ms (was 2,497 ms) | 85 ms |
| 100 MB, 1.3 million CRLF lines | 404 ms | 0.29 ms | 286 ms |

A long line of non-ASCII text still goes through Qt's measuring and stays slow; large-file mode (phase 3) is the answer for such files. The keystroke cost on the long line is Scintilla laying out the whole line; it is not in the session.

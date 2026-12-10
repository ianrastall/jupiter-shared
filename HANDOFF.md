# Handoff

## 10 December 2026 · 0.2.0

The everyday-editing half of phase 2, shared so JupiterMD and JupiterHTML get it too. JupiterEdit 0.3.0 uses all of it.

- **Core and bridge.** `commands.rs`: search (every match, up to 100,000, as byte ranges), Replace all and reload run as jobs on a copy of the text and are refused as stale if the text changed meanwhile (the view model then retries). Replace one checks that the selection is still a whole match; with a regular expression `$1` and `${name}` expand. Reload applies the file as one edit between the common prefix and suffix, so Undo brings back the text before it and the caret stays put; it can decode as a chosen encoding (Reopen with encoding). Line-ending conversion is one undo step. More than 10,000 edits are merged into one covering edit so Scintilla applies them in one replacement. `disk_state` compares the file's size and time with the last read or write.
- **View models.** `DocumentViewModel` gains search that follows edits (150 ms after typing pauses), Replace one and all, reload, Keep my version, line-ending conversion and a file watcher: a change on disk reloads a document without unsaved edits at once and reports the others. `WorkspaceViewModel` holds the documents of a window (always at least one; opening into an untouched Untitled replaces it; an open file is switched to). `RecentFiles` keeps ten in the app's settings.
- **Widgets.** `DocumentTabs` (one `SourceEditor` under a `MessageStrip` per document, closable and movable tabs, middle-click closes, dropped files open), `FindBar` (match case, whole word, regular expression; "3 of 12"; selects as you type; F3 and Shift+F3 wrap; Replace, Replace all; Esc), `MessageStrip` (style §7). `SourceEditor` marks matches with an indicator, steps through them, goes to a line, wraps words and zooms.
- `editsReady` now says whether the caret follows the edit: Undo, Redo and Replace move it; reload, Replace all and conversion leave it where it was.
- `jupiter::editor` links `titania::ui` for icons and status colours.

Not done: find in files (the `folder` module still has no bridge), session restore, a single instance that opens files from Explorer in the running window, the Transform pane, syntax colours, large-file mode, and the screen-reader interface.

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

Search, replace, conversion and reload on the 100 MB file (`editor_tests "Measure search, replace, conversion and reload"`, Release, 10 December 2026). Searches and Replace all run on the pool; the GUI thread only applies the result.

| Operation | Time |
| --- | --- |
| Search, plain, 1 match | 67 ms |
| Search, whole word, stopped at the 100,000-match limit | 146 ms |
| Search, regular expression, 15,582 matches | 120 ms |
| Replace all, 1,558,364 replacements, merged into one edit | 1,073 ms |
| Convert CRLF to LF, 1.3 million line breaks (GUI thread) | 1,004 ms |
| Undo both (GUI thread) | 1,085 ms |
| Reload after another program appended a line | 317 ms |

The conversion and the two undos are dominated by Scintilla replacing about 100 MB in one edit on the GUI thread; the Rust side is a fraction of it. For files this size that is a one-second pause per command. Large-file mode (phase 3) will handle such files differently.

A long line of non-ASCII text still goes through Qt's measuring and stays slow; large-file mode (phase 3) is the answer for such files. The keystroke cost on the long line is Scintilla laying out the whole line; it is not in the session.

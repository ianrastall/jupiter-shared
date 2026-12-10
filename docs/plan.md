# Jupiter editors plan

10 December 2026 · draft 2 (phase 1 done)

The Jupiter editors are a suite of three Titania apps over one shared library: **JupiterEdit** (general text), **JupiterMD** (Markdown) and **JupiterHTML** (hand-coded HTML and CSS sites). Each is its own repository and installs on its own; all three use **jupiter-shared** (this repository) for documents, editing and the source editor. PGN editing belongs to Homebase. This document records what came before, the decisions taken, the design, the order of work and what is still open. Each app's `AGENTS.md` points here.

## 1. Lineage

| Source | Location | What it is |
| --- | --- | --- |
| Jupiter Edit family 0.1.0 (Oct 2026) | `D:\jupiter\edit` | EditText, EditMarkdown, EditPGN and EditHTML: WinUI 3 apps over a shared Rust core (`core/document`, `text-tools`, `markdown`, `pgn`, `html`, `ffi` over protobuf) with WinUIEdit (Scintilla) as a provisional editor. The direct predecessor. All four were installed on Ian's machine. `docs/decisions.md` there records the editor, DLL and preview decisions. |
| Edit family planning | `D:\jupiter\_planning\editors-family_architecture.md`, `edit-family_first-workflows.md`, `edit-family_control-evaluation.md`, `text-editor_product-vision.md` | Product boundaries, the first workflow of each app, the shared foundation, the large-file model and the editor-control evaluation. Still the reference for scope; this plan restates only what changes. |
| Lucy | `D:\GitHub\lucy` | The WPF text editor (AvalonEdit). Behaviour reference only. |
| MDEdit | `D:\GitHub\MDEdit` | Markdown heading and outline behaviour; its tests are the reference for structure commands. |
| MD Viewer 3.0 | `D:\jupiter\md-viewer` | Jupiter Markdown reader and converter (Pandoc, PDF/OCR, crawling). JupiterMD replaces it; see question 1. |
| Text Utilities | `D:\jupiter\text-utils`, text-utils.net | The website's 33 tools; 29 were chosen for the general editor. |
| PGN tools | `D:\jupiter\edit\core\pgn`, PgnTools, PGN Simple Edit, pgn-extract GUI, ChessNerd | Now Homebase's concern (§2). |

## 2. Decisions

| Date | Decision | Reason |
| --- | --- | --- |
| 9 Dec 2026 | **A shared library and separate app repositories.** `jupiter-shared` is fetched by each app at a pinned tag, as `titania-ui` is. | Titania keeps one app per repository. A real shared library makes the suite one design without merging the apps. |
| 9 Dec 2026 | **Names: JupiterEdit, JupiterMD, JupiterHTML.** Repositories `jupiter-edit`, `jupiter-md`, `jupiter-html`; executables `JupiterEdit.exe` and so on; AppUserModelIDs `Titania.JupiterEdit`, `Titania.JupiterMD`, `Titania.JupiterHTML`. | Ian's choice. Titania replaced the Jupiter framework, so the name is free for the suite. The prefix sorts the three together in Start and the suffix says what each one edits. |
| 9 Dec 2026 | **PGN editing folds into Homebase.** There is no JupiterPGN. | Homebase already plans Stockfish, fastchess, pgn-extract and Ordo, a board and PGN import. A separate PGN editor would duplicate its chess layer and tools. Homebase may gain a PGN source workspace using jupiter-shared's editor (§4.3). |
| 9 Dec 2026 | **Licence MIT**, as Jupiter Edit. | Nothing in the planned dependencies requires otherwise (Scintilla and Lexilla are permissive; KaTeX and Mermaid are MIT). |
| 9 Dec 2026 | **Dark only**, as every Titania app. | The Jupiter plan asked for light and dark; the Titania style standard is dark only. See question 6. |
| 10 Dec 2026 | **Scintilla keeps collecting its own undo history, unused.** Its undo keys are unbound, nothing undoes through it, and it is emptied after every reported action. | Scintilla removes input-method composition text through that history (`TentativeUndo`); with collection off, as Jupiter Edit had it, composing text would be left behind. The session remains the only undo. |
| 10 Dec 2026 | **One input-method composition is one edit.** The editor holds composition edits back and reports their net result on commit. | Otherwise each composing state would become an undo step in the session. |
| 10 Dec 2026 | **No Qt Core5Compat.** A small `QTextCodec` over Qt 6's converters (`third_party/scintilla-qt`) lets Scintilla's Qt layer build. | Scintilla uses it only for documents that are not UTF-8; the editors always set UTF-8. Adding a Qt module for an unused path is not worth it. |
| 10 Dec 2026 | **The bridge passes one document per handle**, not Jupiter's id-keyed `Documents` map; saving is split into begin (GUI thread), run (pool) and finish (GUI thread). | No serialized boundary needs ids, and persistence stays off the GUI thread while editing continues. |

## 3. The apps

Scope is the Jupiter first-workflows plan, unchanged unless stated.

**JupiterEdit.** A complete everyday text editor carrying the Text Utilities operations: tabs, recent files, encodings and line endings kept exactly, undo as coherent transactions, find and replace with regular expressions, find in files, compare, safe saving. The Transform pane chooses an operation, shows its scope and a preview ("5 lines → 4 lines") and applies it as one undo step. Multi-gigabyte files open in large-file mode (§4.4).

**JupiterMD.** Write and restructure Markdown, mostly LLM output and documentation: heading outline that follows the caret; promote, demote and move sections with their subtrees, each one undo step that touches only heading lines and moved text; heading numbering; rendered preview with tables, highlighted code, KaTeX maths (`$…$`, `$$…$$`, `\(…\)`, `\[…\]`, ` ```math `) and Mermaid diagrams; front-matter metadata and definition lists. CommonMark with GitHub extensions; no Pandoc dialects.

**JupiterHTML.** Hand-coding HTML and CSS sites, with JavaScript: a site-folder pane, highlighting and tag matching, colour swatches and value helpers that change only the value under the caret, a live multi-page preview served from the folder (unsaved edits included, network off unless allowed per folder), find in files with a files-with-no-match list, compare a block across every file ("38 identical, 2 differ"), and diagnostics. It never generates markup, adds templates or project files, or reformats on its own.

## 4. Architecture

Layers follow `D:\titania\design-specs\stack.md`.

### 4.1 jupiter-shared

| Part | Language | Contents |
| --- | --- | --- |
| `core/document` | Rust | Moved from `D:\jupiter\edit\core\document`: sessions, revisions, undo transactions, encodings, line endings, saving through a temporary file, find, find in files. |
| `core/large-file` | Rust | New: memory-mapped index, sparse line checkpoints, range overlays, rewrite on save (§4.4). |
| `core/text-tools` | Rust | Moved from `core/text-tools`: the Transform operations, each declaring scope, effect and preview. |
| `core/bridge` | Rust | The `staticlib` the C++ side links through one internal C header (`jupiter/core.h`, `core.hpp`). Replaces Jupiter's protobuf ABI, as stack §1.1 prescribes. |
| `editor` | C++, Qt Widgets | The source editor widget (§4.2) bound to a Rust session, the find bar, document tabs, status-bar fields, recent files, external-change watching, the large-file view. |
| `viewmodels` | C++, Qt Core | Document and workspace view models the apps extend. |
| `preview` | C++ | The preview host for JupiterMD and JupiterHTML (§4.5). |

The ownership contract carries over from Jupiter Edit unchanged: the Rust session owns the text, revision, undo history and saved state; the editor's own undo is off and every user action becomes one edit sent to the session; Undo, Redo and every command are applied in Rust first and returned as edits; derived views (outline, preview, diagnostics) carry the revision they came from, and commands based on a stale view are refused; replacements come in descending position order.

Each app repository holds only its own domain crate and interface: `markdown` in jupiter-md, `html` in jupiter-html, both moved from `D:\jupiter\edit\core`. JupiterEdit carries no Markdown or HTML code.

### 4.2 Source editor

**Recommended: Scintilla's own Qt platform layer (`ScintillaEdit`) with Lexilla**, built from source as a pinned dependency.

- It is the engine inside WinUIEdit, so the Jupiter contract and the control evaluation's findings carry over: UTF-8 byte positions (the Rust session's unit), exact text including CR, CRLF and U+FFFD, undo collection that can be switched off.
- Lexilla has lexers for HTML, CSS, JavaScript and Markdown; WinUIEdit's package lacked CSS and Markdown.
- Scintilla and Lexilla use a permissive licence. QScintilla, Riverbank's wrapper, is GPL or commercial and is not used.
- Alternatives: `QPlainTextEdit` with KSyntaxHighlighting (weak on very long lines, UTF-16 positions); a custom editor (not the default, per the Jupiter plan).

Phase 1 proves it before any app depends on it: IME, screen-reader access (Scintilla's Qt accessibility is limited and is the main risk), a 5 MB single line, 150% and mixed DPI, and the randomized synchronization run from the Jupiter evaluation. Results (10 Dec 2026, `HANDOFF.md`): the randomized run, simulated compositions and the 5 MB line pass; screen readers see nothing (ScintillaEditBase has no accessibility interface), so accessibility is open work before JupiterEdit is used by anyone who relies on one; real IME and mixed DPI still need a person at the proof app. The syntax colours are a content palette shared by three apps, so they are defined once in `titania-ui` (style §2).

### 4.3 Homebase

Homebase's PGN source workspace can use jupiter-shared's document session and editor, and take Jupiter Edit's `core/pgn` (memory-mapped game index for files over 10 GB, tokens, replay, lossless saving) into its own core. That is Homebase's decision and is planned in Homebase, not here. Homebase's chess core is C++ (`chess.hpp`); Jupiter Edit vendored the Rust `titania-chess` crate. Homebase should choose one.

### 4.4 Large files

As the Jupiter plan describes: the file is memory-mapped; a background scan records sparse line checkpoints; a virtualized read-only view draws only visible lines; a range opens in the ordinary editor and its edits are kept as an overlay; Save rewrites the whole file to a temporary sibling with progress and cancel. A file above a measured threshold opens this way automatically and the status bar says "Large file".

### 4.5 Previews

JupiterMD's maths and diagrams need KaTeX and Mermaid, which are JavaScript, and JupiterHTML must run the site's own scripts. Both previews need a browser engine.

- The stack standard forbids "a web view for application UI". A preview of the user's document is content, not application UI, but the standard should say so explicitly. Ian prefers amending the standard to recording exceptions, so phase 4 proposes this addition to stack §1: *"A web engine may display the user's own web content (a page being written, or HTML generated from a document) when no native renderer can show it faithfully. It never draws the app's own interface."*
- **Recommended engine: WebView2** in a native child window. It uses the Evergreen runtime already on Windows 10 and 11, adds a few megabytes, and keeps Jupiter Edit's tested design: every request answered by the app (the folder as site root, unsaved text standing in for its file), network refused unless allowed per folder, nothing written. Qt WebEngine is the alternative: it bundles Chromium (well over 100 MB per app) but stays inside Qt.

## 5. Order of work

| Phase | Work | Done when |
| --- | --- | --- |
| 0 | Skeletons: the three apps from the template, this repository with the plan | Each app passes Debug and Release. *(9 Dec 2026)* |
| 1 | jupiter-shared: Cargo workspace with `document` moved across, the bridge and C header, Scintilla and Lexilla built, the editor widget bound to a session, CMake package for `FetchContent`, tests, tag `v0.1.0`. The editor proof of §4.2. | A test app types, undoes and saves through the Rust session; the proof's measurements are recorded. *(10 Dec 2026, v0.1.0; accessibility and hands-on IME and DPI checks outstanding)* |
| 2 | JupiterEdit: tabs, open and save, encodings, undo, find and replace, find in files, the Transform pane with the Text Utilities operations | Installed and launched from Start; used for everyday text. *(In progress. 10 Dec 2026, v0.2.0 and JupiterEdit 0.3.0: tabs, recent files, find and replace with regular expressions, encoding and line-ending choice, change on disk and reload, Go to line, word wrap, zoom, drag-and-drop. Still to do: find in files, the Transform pane.)* |
| 3 | Large-file model in jupiter-shared; JupiterEdit's large-file mode | A 10 GB file opens, scrolls, edits a range and saves; timings in `HANDOFF.md`. |
| 4 | Preview host and the stack amendment; JupiterMD: outline, structure commands, preview with KaTeX and Mermaid | Installed; MD Viewer no longer needed for writing. |
| 5 | JupiterHTML: site pane, preview, find in files, compare across files, diagnostics | Installed; a real site edited across all pages. |
| 6 | Homebase PGN workspace | Planned in Homebase. |

## 6. Open questions

1. **MD Viewer.** MD Viewer 3.0 also converts with Pandoc, reads PDF with OCR and crawls. Which of those does JupiterMD keep, and which go elsewhere (Folio already reads PDF with OCR)?
2. **Jupiter installs.** EditText, EditMarkdown, EditPGN, EditHTML 0.1.0 and MD Viewer are installed. Should each Jupiter app's Setup remove its predecessor, as Folio's did?
3. **Icons.** The template gave all three the same "J" monogram. They need distinct icons.
4. **Transform in every app.** The Jupiter plan shared one menu vocabulary (File, Edit, Search, Transform, View, Tools, Help). Do JupiterMD and JupiterHTML expose the Transform operations too, or JupiterEdit only?
5. **Library name.** `jupiter-shared` is a working name.
6. **Light theme.** Titania is dark only. Is that right for a writing app, or should the standard gain a light theme?
7. **Preview engine.** WebView2 or Qt WebEngine, and the wording of the stack amendment (§4.5).

# Jupiter editor plan

December 2026 · revision 5

**Jupiter** is one Titania application with four planned workspaces. Text is available today. Markdown, HTML/CSS and PGN are planned. The application lives in `D:\titania\jupiter-edit` and uses `jupiter-shared` for the document model and editor. Jupiter is the product name. Titania is the desktop framework. The previous framework at `D:\jupiter` remains a source of earlier implementations.

## 1. Lineage

| Source | Location | What it is |
| --- | --- | --- |
| Jupiter Edit family 0.1.0 (Oct 2026) | `D:\jupiter\edit` | EditText, EditMarkdown, EditPGN and EditHTML: WinUI 3 apps over a shared Rust core (`core/document`, `text-tools`, `markdown`, `pgn`, `html`, `ffi` over protobuf) with WinUIEdit (Scintilla) as a provisional editor. The direct predecessor. All four were installed on Ian's machine. `docs/decisions.md` there records the editor, DLL and preview decisions. |
| Edit family planning | `D:\jupiter\_planning\editors-family_architecture.md`, `edit-family_first-workflows.md`, `edit-family_control-evaluation.md`, `text-editor_product-vision.md` | Product boundaries, the first workflow of each app, the shared foundation, the large-file model and the editor-control evaluation. Still the reference for scope; this plan restates only what changes. |
| Lucy | `D:\GitHub\lucy` | The WPF text editor (AvalonEdit). Behaviour reference only. |
| MDEdit | `D:\GitHub\MDEdit` | Markdown heading and outline behaviour; its tests are the reference for structure commands. |
| MD Viewer 3.0 | `D:\jupiter\md-viewer` | Reference for rendered reading, source editing, outline navigation, import, export, OCR and crawling. Keep it available as the Markdown workspace develops. |
| Text Utilities | `D:\jupiter\text-utils` (`D:\GitHub\text-utils` is a junction to it), text-utils.net | The website's 34 tools and its editor workspace (operations, previews, recipes). All 34 tools are bundled in 0.4.0 (§4.6). The tool pages and `src/lib` tests are the behaviour reference. |
| PGN Tools | `D:\GitHub\PgnTools`, `D:\jupiter\edit\core\pgn`, `D:\titania\homebase` | File operations, lossless game indexing and direct editing. See §4.3. |

## 2. Decisions

| Date | Decision | Reason |
| --- | --- | --- |
| Dec 2026 | **One application called Jupiter.** Keep the current repository, installer GUID and `Titania.JupiterEdit` taskbar ID. | Supersedes the 9 December plan for three installations. Users can switch documents without opening a different application. |
| Dec 2026 | **One view model per specialist workspace.** Keep the existing `jupiter-md` and `jupiter-html` prototypes as references. | Commands, previews and pane layouts follow the current tab. |
| Dec 2026 | **PGN working direction.** Give Jupiter file operations modeled on PGN Tools and a direct editing workflow informed by Homebase. | The precise overlap remains open. Retain existing Homebase features. |
| 9 Dec 2026 | **Licence MIT**, as Jupiter Edit. | Nothing in the planned dependencies requires otherwise (Scintilla and Lexilla are permissive; KaTeX and Mermaid are MIT). |
| 9 Dec 2026 | **Dark only**, as every Titania app. | The Jupiter plan asked for light and dark; the Titania style standard is dark only. See question 6. |
| 10 Dec 2026 | **Scintilla keeps collecting its own undo history, unused.** Its undo keys are unbound, nothing undoes through it, and it is emptied after every reported action. | Scintilla removes input-method composition text through that history (`TentativeUndo`); with collection off, as Jupiter Edit had it, composing text would be left behind. The session remains the only undo. |
| 10 Dec 2026 | **One input-method composition is one edit.** The editor holds composition edits back and reports their net result on commit. | Otherwise each composing state would become an undo step in the session. |
| 10 Dec 2026 | **No Qt Core5Compat.** A small `QTextCodec` over Qt 6's converters (`third_party/scintilla-qt`) lets Scintilla's Qt layer build. | Scintilla uses it only for documents that are not UTF-8; the editors always set UTF-8. Adding a Qt module for an unused path is not worth it. |
| 10 Dec 2026 | **The bridge passes one document per handle**, not Jupiter's id-keyed `Documents` map; saving is split into begin (GUI thread), run (pool) and finish (GUI thread). | No serialized boundary needs ids, and persistence stays off the GUI thread while editing continues. |

## Shipped text workspace through Jupiter 1.0.0

Jupiter 0.4 bundled the Text Utilities catalogue and native transformations. Releases 0.5 and 0.6 added recovery, named sessions, pins and draft names. Version 0.7 added previewed replacement and batch undo across open tabs. Version 0.8 displays two different documents in a shared tab workspace, with one original editor and undo stack per document. Folder browsing, a searchable outline and navigation history are in the application. Version 0.9 adds recording and replay of keyboard edits, saved macros with shortcuts, customizable command bindings and column editing. A repeated macro or column operation enters the original document as one undoable transaction. Saved macros belong to the Windows user and remain separate from tab recovery. Version 1.0 unifies document and open-tab search and adds sequential replacement, multiple-selection commands and recorded search steps. The application continues to use jupiter-shared v0.2.0.

The specialist workspaces, large-file model and full command-line transformation set remain planned. The app’s [quick guide](https://github.com/ianrastall/jupiter-edit/blob/main/docs/quick-guide.md) describes the available commands.

## 3. Workspaces

The general editor takes its cues from Notepad++, Markdown from MD Viewer, HTML/CSS from Arachnophilia and PGN from PGN Tools. The following describes the target experience.

**Text.** A complete everyday text editor carrying the Text Utilities operations: tabs, recent files, encodings and line endings kept exactly, undo as coherent transactions, find and replace with regular expressions, find in files, compare, safe saving. The Transform pane chooses an operation, shows its scope and a preview ("5 lines → 4 lines") and applies it as one undo step. The 34 Text Utilities pages are available in 0.4.0 (§4.6), and `jupiter-cli` runs the same operations on files and folders (§4.7). Multi-gigabyte files open in large-file mode (§4.4).

**Markdown.** Write and restructure Markdown, mostly LLM output and documentation: heading outline that follows the caret; promote, demote and move sections with their subtrees, each one undo step that touches only heading lines and moved text; heading numbering; rendered preview with tables, highlighted code, KaTeX maths (`$…$`, `$$…$$`, `\(…\)`, `\[…\]`, ` ```math `) and Mermaid diagrams; front-matter metadata and definition lists. CommonMark with GitHub extensions; no Pandoc dialects.

**HTML/CSS.** Hand-coding HTML and CSS sites, with JavaScript: a site-folder pane, highlighting and tag matching, colour swatches and value helpers that change only the value under the caret, a live multi-page preview served from the folder (unsaved edits included, network off unless allowed per folder), find in files with a files-with-no-match list, compare a block across every file ("38 identical, 2 differ"), and diagnostics. It never generates markup, adds templates or project files, or reformats on its own.

**PGN.** Edit a game directly or prepare collections using filters, sorting, splitting, merging, deduplication and tag cleanup. See §4.3 for the proposed first workflow.

## 4. Architecture

Layers follow `D:\titania\design-specs\stack.md`.

### 4.1 jupiter-shared

| Part | Language | Contents |
| --- | --- | --- |
| `core/document` | Rust | Moved from `D:\jupiter\edit\core\document`: sessions, revisions, undo transactions, encodings, line endings, saving through a temporary file, find, find in files. |
| `core/large-file` | Rust | New: memory-mapped index, sparse line checkpoints, range overlays, rewrite on save (§4.4). |
| `core/text-tools` | Rust | Starts from Jupiter Edit's `core/text-tools` (line and case operations, about 400 lines) and grows into every Text Utilities operation and generator of §4.6, each declaring its options, scope, effect and large-file support. No Qt: the Transform pane and `jupiter-cli` call the same code. |
| `core/bridge` | Rust | The `staticlib` the C++ side links through one internal C header (`jupiter/core.h`, `core.hpp`). Replaces Jupiter's protobuf ABI, as stack §1.1 prescribes. |
| `editor` | C++, Qt Widgets | The source editor widget (§4.2) bound to a Rust session, the find bar, document tabs, status-bar fields, recent files, external-change watching, the large-file view. |
| `viewmodels` | C++, Qt Core | Document and workspace view models the workspaces extend. |
| `preview` | C++ | The preview host for the Markdown workspace and the HTML/CSS workspace (§4.5). |

The ownership contract carries over from Jupiter Edit unchanged: the Rust session owns the text, revision, undo history and saved state; the editor's own undo is off and every user action becomes one edit sent to the session; Undo, Redo and every command are applied in Rust first and returned as edits; derived views (outline, preview, diagnostics) carry the revision they came from, and commands based on a stale view are refused; replacements come in descending position order.

The Jupiter app owns specialist code. Keep the shared library independent of Markdown, HTML and chess rules. On a tab change, connect the active document to its workspace view model and restore the relevant commands and panes. Loading a preview or an index must leave the editor responsive. Discard results from an old document or revision.

### 4.2 Source editor

**Recommended: Scintilla's own Qt platform layer (`ScintillaEdit`) with Lexilla**, built from source as a pinned dependency.

- It is the engine inside WinUIEdit, so the Jupiter contract and the control evaluation's findings carry over: UTF-8 byte positions (the Rust session's unit), exact text including CR, CRLF and U+FFFD, undo collection that can be switched off.
- Lexilla has lexers for HTML, CSS, JavaScript and Markdown; WinUIEdit's package lacked CSS and Markdown.
- Scintilla and Lexilla use a permissive licence. QScintilla, Riverbank's wrapper, is GPL or commercial and is not used.
- Alternatives: `QPlainTextEdit` with KSyntaxHighlighting (weak on very long lines, UTF-16 positions); a custom editor (not the default, per the Jupiter plan).

Phase 1 proves it before any app depends on it: IME, screen-reader access (Scintilla's Qt accessibility is limited and is the main risk), a 5 MB single line, 150% and mixed DPI, and the randomized synchronization run from the Jupiter evaluation. Results (10 Dec 2026, `HANDOFF.md`): the randomized run, simulated compositions and the 5 MB line pass; screen readers see nothing (ScintillaEditBase has no accessibility interface), so accessibility is open work before Jupiter is used by anyone who relies on one; real IME and mixed DPI still need a person at the proof app. The syntax colours are a content palette shared across workspaces, so they are defined once in `titania-ui` (style §2).

### 4.3 Homebase

A PGN file opens as a file. No database import is required. Draw on Homebase’s direct editing workflow for game selection, source text, headers, comments and moves. Show the location of a problem while preserving the original text for repair. Preserve untouched games byte for byte on save. Large collections need an index and a per-game editor.

For a first batch operation, select a file, filter by tag and preview the matching game count and a few sample headers. Write the result to a new file. Canceling leaves the input intact. Build sorting, splitting, merging, deduplication and tag cleanup on that model. Evaluate the existing PGN Tools code before deciding which downloads and enrichment features to bring over.

Homebase already offers direct editing in **PGN Source** (Ctrl+7). Keep its database, board, tournament and engine functions there. Review the smallest reusable source-editing component before introducing dependencies. Avoid simultaneous write access to the same PGN. This plan makes no changes to Homebase.

### 4.4 Large files

As the Jupiter plan describes: the file is memory-mapped; a background scan records sparse line checkpoints; a virtualized read-only view draws only visible lines; a range opens in the ordinary editor and its edits are kept as an overlay; Save rewrites the whole file to a temporary sibling with progress and cancel. A file above a measured threshold opens this way automatically and the status bar says "Large file".

### 4.5 Previews

the Markdown workspace's maths and diagrams need KaTeX and Mermaid, which are JavaScript, and the HTML/CSS workspace must run the site's own scripts. Both previews need a browser engine.

- The stack standard forbids "a web view for application UI". A preview of the user's document is content, not application UI, but the standard should say so explicitly. Ian prefers amending the standard to recording exceptions, so phase 4 proposes this addition to stack §1: *"A web engine may display the user's own web content (a page being written, or HTML generated from a document) when no native renderer can show it faithfully. It never draws the app's own interface."*
- **Recommended engine: WebView2** in a native child window. It uses the Evergreen runtime already on Windows 10 and 11, adds a few megabytes, and keeps Jupiter Edit's tested design: every request answered by the app (the folder as site root, unsaved text standing in for its file), network refused unless allowed per folder, nothing written. Qt WebEngine is the alternative: it bundles Chromium (well over 100 MB per app) but stays inside Qt.

### 4.6 Text Utilities in Jupiter

Jupiter 0.4.0 includes all 34 Text Utilities pages and the recipe editor from the local December source. Text Utilities opens a separate, on-demand tool window and offers native transfer controls. Transform provides 24 native commands with preview and repeat. Folder search, syntax highlighting, folding, bookmarks and reopening saved files are available. The detailed native pane and CLI below remain design targets.

**The Transform pane.** It is docked at the right of the window. Choosing an item in the Transform menu opens the pane with that operation selected. The pane's own list is searchable and grouped as the menu is.

- **Scope.** The selection when there is one, otherwise the whole document, and the pane says which ("Selection, 12 lines" or "Whole document"). Line operations widen a partial-line selection to whole lines.
- **Preview.** Options sit under the operation, and the result shows below them in a read-only editor with a count ("1,204 lines → 1,187 lines"), or as a difference view. The preview is computed on the thread pool 150 ms after an option or the text changes, as search is. A stale result is never applied: it carries the revision it was computed from, as Replace all does.
- **Effect.** Each operation declares one of three effects:
  - *Change the text*: Apply replaces the scope as one undo step. It is disabled when the result equals the input.
  - *New document*: the result opens in a new tab.
  - *Result*: hashes, validation and statistics are shown in the pane with Copy and Insert at caret.
- **Errors and cancelling.** An error is shown in the pane and leaves the document unchanged, for example "Not valid JSON: line 12, column 4", or a pattern that does not compile. Escape closes the pane.
- **Line endings.** Operations see lines without their endings. Kept lines keep their endings; new lines take the document's dominant one. The document's encoding is unchanged.
- **Repeat.** Repeat last transform applies the previous operation, with its options, to the current scope without opening the pane.

**Recipes.** A recipe is a named, ordered list of operations with their options. It runs like a single operation: one preview, one undo step. Recipes are kept in the app's settings and imported and exported in the website's version 1 format, `{"version": 1, "name": …, "steps": [{"id": …, "options": {…}}]}`. Operation ids are the website's where one exists (`trim`, `sort`, `json-format`, `replace`…), so a recipe exported from text-utils.net runs in Jupiter and in the CLI. The website writes JavaScript regular expressions; Jupiter uses Rust's `regex`, which has no look-around or back-references. On import, `$<name>` in a replacement becomes `${name}`, and a pattern that does not compile is refused with the reason (question 9).

**Where each tool goes.** Every operation is in `core/text-tools` unless the notes say otherwise.

| Menu, group | Operations | Website tool |
| --- | --- | --- |
| Transform › Clean up | Trim (start, end, both), remove blank lines, collapse blank lines, collapse repeated spaces, remove zero-width characters, unwrap lines, remove duplicates (all or adjacent only) | Line Operations |
| Transform › Lines | Sort A–Z, Z–A, 1–9, 9–1, natural, by length; reverse; shuffle; keep or remove lines containing text or matching a pattern; add prefix or suffix; number lines | Line Operations |
| Transform › Case | UPPERCASE, lowercase, Title Case, Sentence case, camelCase, PascalCase, snake_case, kebab-case, slug | Case Converter |
| Transform › Quotes | To curly quotes in the English, French, German, Swedish, Norwegian, Finnish or Japanese style, as characters or entities; to straight quotes | Curly Quoter |
| Transform › Markup | Encode HTML entities (unsafe characters, non-ASCII, both or all; named, decimal or hex); decode entities; strip tags; clean Project Gutenberg text (HTML or plain, to cleaned HTML or plain text) | HTML Entity Encoder/Decoder, HTML Tag Remover, Project Gutenberg Cleaner |
| Transform › Encode and decode | Base64, Base64-URL, Base32, URL, hexadecimal, binary, decimal, Morse; ROT13, ROT47, Caesar shift | Hashing & Encoding |
| Transform › Hash (result) | MD5, SHA-1, SHA-256, SHA-384, SHA-512, CRC-32 of the scope's UTF-8 bytes | Hashing & Encoding |
| Transform › JSON and CSV | Format (2 spaces, 4 or tab), minify, sort keys, sort array, validate (result), JSON ↔ JSON Lines, JSON ↔ CSV, extract a value by path. The formatter works on tokens, as the website's does, so numbers, escapes and duplicate keys stay as written. | JSON Tools (the old JSON Formatter and JSON & CSV Converter pages redirect to it) |
| Transform › Regular expressions | Replace; extract matches or one group to a new document, or to CSV | Regex Extractor |
| Transform › Format code | JSON, JavaScript and TypeScript, CSS, SCSS and Less, HTML, Markdown (CommonMark or GitHub, optionally normalizing headings), YAML. Rust formatters replace Prettier: `dprint-plugin-json`, `dprint-plugin-typescript`, `dprint-plugin-markdown`, `malva`, `markup_fmt`, `pretty_yaml`. Results are close to Prettier's, not identical. The website's Pandoc and MultiMarkdown conversion is not carried over (question 1). | Pretty Printer, Markdown Formatter |
| Transform › Effects | Reverse (by grapheme), upside down, mirror, full-width ("vaporwave"), small caps, alternating case, Zalgo | Text Effects |
| Search | Find's regular-expression mode gains a match list: every match with its capture groups, numbered, selected on click | Regex Tester |
| Insert | Lorem ipsum (words, sentences, paragraphs); sequence (start, count, step, order, prefix, suffix, separator); random numbers (range, quantity, decimals, unique, sorted, separator, dice and lottery presets); snippet (the website's `src/data/snippets`, by language); Unicode character (by block from `unicode-blocks.json` or by name; inserts the character or its escape for HTML, CSS, C++, C#, Python or Rust) | Lorem Ipsum, Sequence Generator, Random Numbers, Code Snippets, Unicode Chooser |
| Insert › Icon | Font Awesome Free and Material Symbols: search, preview, insert the usage code. The icon fonts ship with the app (Font Awesome Free: OFL fonts and CC BY 4.0 icons; Material Symbols: Apache-2.0); see question 10. | Font Awesome Chooser, Google Icons Chooser |
| Tools | Statistics: words, characters with and without spaces, lines, sentences, paragraphs, reading time, for the selection or the document | Text Info |
| Tools | Compare: two tabs, or a tab with its file on disk; by lines, words or characters; side by side, with next and previous difference. Uses the `similar` crate. The widget is shared with the HTML/CSS workspace's block compare. | Text Diff |
| Tools | Copy as HTML, RTF or BBCode, and save as PNG, with the editor's highlighting and colours. This waits for the syntax colours in `titania-ui` (§4.2). | Syntax Highlighter |
| Tools | Markdown preview with Qt's own Markdown support (`QTextBrowser`): CommonMark with GitHub tables and task lists, but no maths or diagrams. The Markdown workspace provides full preview. | Markdown Previewer |
| Tools › Design | Colours: named colours by family, a picker with a screen eyedropper, the closest named colour, hex, RGB and HSL, and combinations (monochromatic, analogous, triadic, complementary, split-complementary) copied as CSS variables. Gradient: linear, radial and conic, drawn with Qt's gradients, with stops you can drag; copy as CSS or save as PNG. CSS units: px, rem, em, %, vw, vh and pt from a root font size and viewport. Fonts: installed fonts with sample text and a CSS font stack. A Google Fonts list would need a network service and its notice, so it comes later or not at all. These are widgets in `jupiter-shared` so the HTML/CSS workspace uses the same ones. The named-colour table and colour maths are in Rust, which keeps colour literals out of the widgets. | Color Chooser, Color Combinations, CSS Gradient Generator, CSS Unit Converter, Font Chooser |

The embedded catalogue also includes Grateful Dead Archive Search, IP Info, Clock Face Generator, Text to Speech and XML Sitemap Generator. Network-backed features need their respective external services.

**Large files (phase 3).** Each operation declares whether it works in large-file mode:

- **Streams line by line:** Replace all, keep or remove matching lines, blank lines, trim, case, quotes, entities, tag removal, line numbers, extracting matches to a new file, hashes and statistics.
- **Needs temporary files on the same drive:** sorting, and removing duplicates anywhere in the file. The space needed is stated before starting. Removing adjacent duplicates streams.
- **Unavailable:** shuffle, reversing lines, JSON and the other parsers and formatters, and compare. The menu item says why and offers to run the operation on a selected block.

**Libraries.** The libraries are `regex` (already in use), `similar`, `sha1`, `sha2`, `md-5`, `crc32fast`, `data-encoding`, `csv`, `rand`, `unicode-segmentation` and the formatters named above. All are MIT or Apache-2.0; each licence is checked and listed in `THIRD_PARTY.md` when the crate is added.

### 4.7 The command line

`jupiter-cli` becomes the Text Utilities operations without the window, for files and whole folders. Stack §1 already gives the CLI headless operations, batch work and benchmarks. It calls the same `core/text-tools` and `core/document` code as the Transform pane, so the same input and options give byte-identical output in both. A test runs every operation through both and compares the bytes.

```text
jupiter-cli list                                   operations, their ids and options
jupiter-cli run <operation> [options] [paths…]     e.g. run sort --unique notes.txt
jupiter-cli recipe <recipe.json> [paths…]          a recipe exported from the app or text-utils.net
jupiter-cli info [paths…]                          statistics
jupiter-cli hash --sha256 [paths…]                 hashes of the files' bytes
jupiter-cli compare <a> <b>                        differences; exit code 1 when they differ
jupiter-cli find <pattern> <folder>                find in files, as the app's
jupiter-cli convert --encoding utf-8 --line-endings lf [paths…]
jupiter-cli bench                                  the timed heavy paths recorded in HANDOFF.md
```

- **Input and output.** With no paths it reads standard input and writes standard output. One file without `--in-place` writes the result to standard output. Several files need `--in-place` or `--out-dir`.
- **Files.** Files are read and written through `core/document`: the encoding and line endings are detected and kept, and saving goes through a temporary file, as the app's does. `--encoding` and `--line-endings` change them.
- **Trying first.** `--dry-run` reports each file ("notes.txt: 1,204 lines → 1,187 lines") and writes nothing. `--diff` prints a unified diff. `--check` exits with 1 if any file would change, for scripts and CI.
- **Folders.** `--recursive`, with `--include` and `--exclude` patterns, optionally honouring `.gitignore` (the `ignore` crate). Binary files are skipped, files are processed in parallel, and a summary follows.
- **Results.** Exit codes are 0 for success, 1 for "changes found", "files differ" or "no match", and 2 for an error. `--json` gives machine-readable output for `list`, `info`, `hash`, `find` and `--dry-run`.
- **Large files.** Above the large-file threshold, streaming operations stream (§4.6) and the others refuse with the reason.

It is built as a Rust binary, which stack §1 allows, in a Cargo workspace that jupiter-edit gains for it. Its crate depends on jupiter-shared's `jupiter_document` and `jupiter_text_tools` at the git tag CMake fetches, and a test fails if the two tags differ. To build against a working copy, use a `[patch]` in an ignored `.cargo/config.toml`. Setup already installs the CLI beside the app; it gains an option to add that folder to the user's PATH, removed again on uninstall (question 8).

No third-party command-line program needs to ship with it. The usual candidates are available as libraries in the same process: ripgrep's `grep-searcher` and `ignore` for find in files, and `jaq` (a jq implementation) if JSON queries in jq syntax are wanted (question 11). Pandoc belongs to the Markdown workspace's question 1.

## 5. Order of work

| Phase | Work | Done when |
| --- | --- | --- |
| 0 | Skeletons: the three apps from the template, this repository with the plan | Each app passes Debug and Release. *(9 Dec 2026)* |
| 1 | jupiter-shared: Cargo workspace with `document` moved across, the bridge and C header, Scintilla and Lexilla built, the editor widget bound to a session, CMake package for `FetchContent`, tests, tag `v0.1.0`. The editor proof of §4.2. | A test app types, undoes and saves through the Rust session; the proof's measurements are recorded. *(10 Dec 2026, v0.1.0; accessibility and hands-on IME and DPI checks outstanding)* |
| 2 | Jupiter: tabs, open and save, encodings, undo, find and replace, find in files, the Transform pane with the Text Utilities operations (§4.6), `jupiter-cli` (§4.7) | Installed and launched from Start; used for everyday text. All 34 bundled tools have a home. Matching CLI operations should give identical output. *(In progress. 10 Dec 2026, v0.2.0 and Jupiter 0.3.0: tabs, recent files, find and replace with regular expressions, encoding and line-ending choice, change on disk and reload, Go to line, word wrap, zoom, drag-and-drop.)* |
| 3 | Large-file model in jupiter-shared; Jupiter's large-file mode | A 10 GB file opens, scrolls, edits a range and saves; timings in `HANDOFF.md`. |
| 4 | Preview host and the stack amendment; the Markdown workspace: outline, structure commands, preview with KaTeX and Mermaid | Installed; MD Viewer no longer needed for writing. |
| 5 | HTML/CSS workspace: site pane, preview, find in files, compare across files, diagnostics | Installed; a real site edited across all pages. |
| 6 | Jupiter PGN workspace | Edit a game without importing it, preserve unrelated games, then filter a collection to a new file. |

The original phase 2 checklist below groups the editor and CLI goals. The desktop commands shipped first.

1. *Done (0.3.0).* The everyday editor.
2. The Transform pane, recipes, Repeat last transform, and Clean up, Lines, Case and Quotes. Find in files. The CLI's `list`, `run`, `recipe` and `find`, with `--dry-run`, `--check`, `--diff` and folders. The PATH option in Setup.
3. Markup, Encode and decode, Hash, JSON and CSV, Regular expressions and Effects. The match list in Find. The CLI's `hash` and `convert`.
4. Format code, Statistics, Compare, Markdown preview, and, once the syntax colours exist, Copy as HTML, RTF or BBCode. The CLI's `info` and `compare`.
5. Insert: lorem ipsum, sequence, random numbers, snippets, Unicode characters, icons.
6. Tools › Design: colours, gradient, CSS units, fonts.

## 6. Open questions

1. **MD Viewer.** MD Viewer 3.0 also converts with Pandoc, reads PDF with OCR and crawls. Which of those does the Markdown workspace keep, and which go elsewhere (Folio already reads PDF with OCR)?
2. **Jupiter installs.** EditText, EditMarkdown, EditPGN, EditHTML 0.1.0 and MD Viewer are installed. Should each Jupiter app's Setup remove its predecessor, as Folio's did?
3. **Icon.** Choose a single Jupiter application icon to replace the template monogram.
4. **Transform scope.** Which text operations suit a selected PGN game, and which should be limited to plain text?
5. **Library name.** `jupiter-shared` is a working name.
6. **Light theme.** Titania is dark only. Is that right for a writing app, or should the standard gain a light theme?
7. **Preview engine.** WebView2 or Qt WebEngine, and the wording of the stack amendment (§4.5).
8. **CLI and PATH.** Should Setup offer to add the folder containing `jupiter-cli` to PATH?
9. **Regular-expression flavour.** Use `regex` everywhere: fast, no look-around, the same as Find. Or use `fancy-regex` for Transform and recipes, so the website's JavaScript patterns carry over more often?
10. **Design tools and icon fonts.** Should the design tools come to the Text workspace first, or to the HTML/CSS workspace, where CSS work happens? Either way they are shared widgets. The two icon fonts add a few megabytes to Setup.
11. **JSON queries.** Add a jq-syntax query (through `jaq`) to JSON Tools and the CLI? The website does not have one.

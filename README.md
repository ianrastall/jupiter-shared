# jupiter-shared

The shared library of the Jupiter editors: JupiterEdit, JupiterMD and JupiterHTML. Each app fetches it at a pinned tag, as it fetches `titania-ui`. [The plan](docs/plan.md) records the earlier Jupiter Edit family, the decisions, the design and the order of work.

| Target | Contents |
| --- | --- |
| `jupiter::core` | The Rust document core (`core/document`, `core/bridge`) seen through `jupiter/core.h` and the C++ wrapper `jupiter/core.hpp`: sessions, undo, encodings, line endings, saving through a temporary file, search, replace, reload |
| `jupiter::viewmodels` | Qt Core: `DocumentViewModel` (one open document; opening, saving, reloading, search and Replace all on the thread pool; the file watched for changes), `WorkspaceViewModel` (the documents of a window), `RecentFiles` |
| `jupiter::editor` | Qt Widgets and `titania::ui`: `SourceEditor` (Scintilla bound to a `DocumentViewModel`, themed from the Titania palette), `DocumentTabs`, `FindBar`, `MessageStrip` |
| `jupiter::scintilla`, `jupiter::lexilla` | Scintilla 5.6.7 with its Qt layer and Lexilla 5.4.6, built from the pinned release archives |

## Use from an app

```cmake
set(JUPITER_SHARED_REPOSITORY "https://github.com/ianrastall/jupiter-shared.git" CACHE STRING "jupiter-shared Git repository")
FetchContent_Declare(jupiter_shared GIT_REPOSITORY "${JUPITER_SHARED_REPOSITORY}" GIT_TAG v0.2.0)
FetchContent_MakeAvailable(jupiter_shared)
target_link_libraries(app PRIVATE jupiter::editor)
```

Include it after `titania_configure_project()`. Cargo builds the core into `<build>/jupiter-cargo`. To build against a working copy, configure with `-DFETCHCONTENT_SOURCE_DIR_JUPITER_SHARED=D:/titania/jupiter-shared`.

## Build and test

```powershell
. D:\titania\toolchain\Enter-Toolchain.ps1
cmake --preset windows-msvc-release
cmake --build --preset windows-msvc-release
ctest --preset windows-msvc-release
```

`build\windows-msvc-release\bin\JupiterEditorProof.exe [file]` is the editor proof: a plain window around the editor for the checks only a person can make (input methods, screen readers, mixed DPI). `editor_tests "[measure]"` prints the timings recorded in [HANDOFF.md](HANDOFF.md).

Licensed under the [MIT License](LICENSE). See [third-party dependencies](THIRD_PARTY.md).

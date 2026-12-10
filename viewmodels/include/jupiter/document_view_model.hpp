#pragma once

// One open document for the Qt layers: the Rust session (core.hpp) with its file, encoding and
// undo state as properties. The session owns the text and the undo history (plan §4.1): the editor
// reports every user action here, and undo, redo and every command come back as edits for the
// editor to apply. Opening, saving, reloading, searching and Replace all run on the thread pool.
//
// Qt Core only. Used on the GUI thread.

#include <jupiter/core.hpp>

#include <QByteArray>
#include <QFileSystemWatcher>
#include <QObject>
#include <QString>
#include <QTimer>

#include <optional>
#include <span>
#include <vector>

namespace jupiter {

class DocumentViewModel : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString path READ path NOTIFY pathChanged)
    Q_PROPERTY(QString displayName READ displayName NOTIFY pathChanged)
    Q_PROPERTY(bool dirty READ isDirty NOTIFY dirtyChanged)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY canUndoChanged)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY canRedoChanged)
    Q_PROPERTY(QString encodingLabel READ encodingLabel NOTIFY encodingChanged)
    Q_PROPERTY(QString lineEndingsLabel READ lineEndingsLabel NOTIFY lineEndingsChanged)
    Q_PROPERTY(bool busy READ isBusy NOTIFY busyChanged)

public:
    // An empty, unsaved document.
    explicit DocumentViewModel(QObject* parent = nullptr);
    ~DocumentViewModel() override;

    [[nodiscard]] QString path() const { return m_path; }
    // The file name, or "Untitled".
    [[nodiscard]] QString displayName() const;
    [[nodiscard]] bool isDirty() const { return m_state.dirty; }
    [[nodiscard]] bool canUndo() const { return m_state.canUndo; }
    [[nodiscard]] bool canRedo() const { return m_state.canRedo; }
    [[nodiscard]] core::Encoding encoding() const { return m_state.encoding; }
    [[nodiscard]] QString encodingLabel() const;
    [[nodiscard]] QString lineEndingsLabel() const;
    // Opening, saving, reloading or replacing.
    [[nodiscard]] bool isBusy() const { return m_opening || m_saving || m_reloading || m_replacing; }
    [[nodiscard]] bool isOpening() const { return m_opening; }
    [[nodiscard]] bool isSaving() const { return m_saving; }
    [[nodiscard]] bool isReloading() const { return m_reloading; }
    [[nodiscard]] bool isReplacing() const { return m_replacing; }
    [[nodiscard]] std::uint64_t revision() const { return m_state.revision; }
    [[nodiscard]] std::uint64_t length() const { return m_state.length; }
    // The kind of line break the editor inserts for Enter.
    [[nodiscard]] core::LineEnding newLine() const { return m_lineEndings.dominant(); }
    // A new file is UTF-8 with CRLF; this says whether the open one could not be decoded exactly.
    [[nodiscard]] bool isLossy() const { return m_state.lossy; }
    // A new document nobody has typed in or is opening a file into: opening a file may take its place.
    [[nodiscard]] bool isUntouched() const;

    // The whole text, UTF-8, for loading the editor. Copies; call it after reset().
    [[nodiscard]] QByteArray text() const;

    // Replaces the document with a new, empty one.
    void clear();
    // Reads a file on the thread pool. On success the document is replaced and reset() follows;
    // on failure the current document stays and failed() then openFailed() say why.
    void open(const QString& path);
    // Writes the document to its file, or to `path` in `encoding` (Save as). The text is copied
    // first, so editing continues while the file is written; saved() or failed() follows.
    void save();
    void saveAs(const QString& path, std::optional<core::Encoding> encoding = {});

    // From the editor: the edits of one user action, which it has already applied. Returns false
    // when the session refused them; desynchronized() has then asked the editor to reload.
    bool applyUserEdits(std::span<const core::Edit> edits);
    // From the editor: the caret moved away or focus left, so typing starts a new undo step.
    void breakTyping();

    // Commands. Their edits arrive through editsReady().
    void undo();
    void redo();
    // Edits the app originates (a transform), as one undo step.
    bool applyExternalEdits(std::span<const core::Edit> edits);
    // Changes every line break to `kind`, as one undo step.
    bool convertLineEndings(core::LineEnding kind);

    // ---- The file on disk ----------------------------------------------------------------------

    // Whether another program changed or removed the file. Changes arrive through
    // diskStateChanged(); a change to a document without unsaved edits is reloaded instead.
    [[nodiscard]] core::DiskState diskState() const { return m_diskState; }
    // Compares the file with the last read or write now (the window was activated, say).
    void checkDisk();
    // Reads the file again, decoded as `encoding` or as detected, and applies it as one undo step:
    // Undo brings back the text before it. reloaded() or failed() follows.
    void reload(std::optional<core::Encoding> encoding = {});
    // Keeps the current text after the file changed; that change is not reported again.
    void keepCurrent();
    // Whether a change on disk to a document without unsaved edits is reloaded at once. Default on.
    void setReloadWhenClean(bool reload) { m_reloadWhenClean = reload; }

    // ---- Find and replace ------------------------------------------------------------------------

    // Finds every match of `query`, now and again after each change, until the query is cleared.
    // An empty pattern clears it. searchChanged() follows each result.
    void setSearch(const core::Query& query);
    void clearSearch() { setSearch({}); }
    [[nodiscard]] const core::Query& searchQuery() const { return m_query; }
    // Byte ranges, ascending. They belong to the text searched; edits since may have moved them.
    [[nodiscard]] const std::vector<core::Range>& searchMatches() const { return m_matches; }
    [[nodiscard]] bool searchTruncated() const { return m_truncated; }
    // Why the pattern cannot be searched for, or empty.
    [[nodiscard]] QString searchError() const { return m_searchError; }
    // Whether the matches describe the current text.
    [[nodiscard]] bool isSearchCurrent() const { return !m_searching && m_searchRevision == m_state.revision; }
    // Searches again now rather than after the pause that follows typing.
    void refreshSearch();

    // Replaces the match at start..end. Returns false, without failed(), when it is not a match.
    bool replaceMatch(const core::Query& query, const QString& replacement, std::size_t start, std::size_t end);
    // Replaces every match as one undo step. replacedAll() or failed() follows.
    void replaceAll(const core::Query& query, const QString& replacement);

signals:
    void pathChanged();
    void dirtyChanged(bool dirty);
    void canUndoChanged(bool canUndo);
    void canRedoChanged(bool canRedo);
    void encodingChanged();
    void lineEndingsChanged();
    void busyChanged(bool busy);

    // The whole text changed (a file was opened, the document was cleared): reload from text().
    void reset();
    // Edits the session made, for the editor to apply in order without reporting them back.
    // moveCaret: put the caret after the last edit (undo, redo, a replacement); otherwise the
    // caret stays where it is (a reload, Replace all, a conversion).
    void editsReady(const std::vector<jupiter::core::Edit>& edits, bool moveCaret);
    // The session refused the editor's edits; the editor must reload from text().
    void desynchronized();

    void opened();
    void openFailed();
    void saved();
    void reloaded();
    void diskStateChanged(jupiter::core::DiskState state);
    void searchChanged();
    void replacedAll(int count);
    // title says what failed ("Could not open notes.txt"); message says why and what to do.
    void failed(const QString& title, const QString& message);

private:
    void replaceDocument(core::Document document);
    void refresh();
    void refreshLineEndings();
    void deliver(core::Result<std::vector<core::Edit>> edits, bool moveCaret = true);
    void startSave(const QString& path, std::optional<core::Encoding> encoding);
    void startReload(std::optional<core::Encoding> encoding, int attempt);
    void startReplaceAll(const core::Query& query, const QString& replacement, int attempt);
    void startSearch();
    void setBusy(bool& flag, bool value);
    void setDiskState(core::DiskState state);
    void watch();

    core::Document m_document;
    core::DocumentState m_state;
    core::LineEndings m_lineEndings;
    QString m_path;
    bool m_opening = false;
    bool m_saving = false;
    bool m_reloading = false;
    bool m_replacing = false;
    // Bumped by clear() and open(), so a slower job that finishes later is dropped.
    std::uint64_t m_generation = 0;

    QFileSystemWatcher m_watcher;
    QTimer m_diskTimer;
    core::DiskState m_diskState = core::DiskState::Unchanged;
    // The user kept the text after the file was removed; not reported again until it returns.
    bool m_missingKept = false;
    bool m_reloadWhenClean = true;

    core::Query m_query;
    std::vector<core::Range> m_matches;
    bool m_truncated = false;
    QString m_searchError;
    std::optional<std::uint64_t> m_searchRevision;
    bool m_searching = false;
    QTimer m_searchTimer;
};

} // namespace jupiter

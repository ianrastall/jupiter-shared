#pragma once

// One open document for the Qt layers: the Rust session (core.hpp) with its file, encoding and
// undo state as properties. The session owns the text and the undo history (plan §4.1): the editor
// reports every user action here, and undo, redo and every command come back as edits for the
// editor to apply. Opening and saving run on the thread pool.
//
// Qt Core only. Used on the GUI thread.

#include <jupiter/core.hpp>

#include <QByteArray>
#include <QObject>
#include <QString>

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
    [[nodiscard]] QString encodingLabel() const;
    [[nodiscard]] QString lineEndingsLabel() const;
    // Opening or saving.
    [[nodiscard]] bool isBusy() const { return m_opening || m_saving; }
    [[nodiscard]] bool isSaving() const { return m_saving; }
    [[nodiscard]] std::uint64_t revision() const { return m_state.revision; }
    // The kind of line break the editor inserts for Enter.
    [[nodiscard]] core::LineEnding newLine() const { return m_lineEndings.dominant(); }
    // A new file is UTF-8 with CRLF; this says whether the open one could not be decoded exactly.
    [[nodiscard]] bool isLossy() const { return m_state.lossy; }

    // The whole text, UTF-8, for loading the editor. Copies; call it after reset().
    [[nodiscard]] QByteArray text() const;

    // Replaces the document with a new, empty one.
    void clear();
    // Reads a file on the thread pool. On success the document is replaced and reset() follows;
    // on failure the current document stays and failed() says why.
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
    // Edits the app originates (a transform, a replace-all), as one undo step.
    bool applyExternalEdits(std::span<const core::Edit> edits);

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
    void editsReady(const std::vector<jupiter::core::Edit>& edits);
    // The session refused the editor's edits; the editor must reload from text().
    void desynchronized();

    void opened();
    void saved();
    // title says what failed ("Could not open notes.txt"); message says why and what to do.
    void failed(const QString& title, const QString& message);

private:
    void replaceDocument(core::Document document);
    void refresh();
    void refreshLineEndings();
    void deliver(core::Result<std::vector<core::Edit>> edits);
    void startSave(const QString& path, std::optional<core::Encoding> encoding);

    core::Document m_document;
    core::DocumentState m_state;
    core::LineEndings m_lineEndings;
    QString m_path;
    bool m_opening = false;
    bool m_saving = false;
    // Bumped by clear() and open(), so a slower open that finishes later is dropped.
    std::uint64_t m_generation = 0;
};

} // namespace jupiter

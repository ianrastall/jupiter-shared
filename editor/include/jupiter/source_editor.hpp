#pragma once

// The source editor: Scintilla's own Qt widget bound to a DocumentViewModel (plan §4.1, §4.2).
//
// - Scintilla's undo keys are unbound and its own history is never used. Every user action (a key,
//   an input-method commit, a paste, a drop) is gathered into one list of edits and reported to the
//   document when the event that caused it returns.
// - Edits the document originates (undo, redo, commands) are applied with reporting suppressed.
// - Colours and the fixed-width font come from the application's palette and font, so the shared
//   Titania theme applies; nothing here names a colour.
// - The document's search matches are marked in the text; selectMatch() steps through them.

#include <jupiter/core.hpp>
#include <jupiter/document_view_model.hpp>

#include <ScintillaEditBase.h>

#include <QByteArray>
#include <QList>
#include <QPointer>

#include <vector>

class QAction;

namespace jupiter {

class SourceEditor : public ScintillaEditBase {
    Q_OBJECT

public:
    explicit SourceEditor(QWidget* parent = nullptr);
    ~SourceEditor() override;

    // The document to show and edit. Not owned. Null shows nothing and makes the editor read-only.
    void setDocument(DocumentViewModel* document);
    [[nodiscard]] DocumentViewModel* document() const { return m_document; }

    // The editor's own copy of the text, UTF-8. For tests and checks: it must equal the session's.
    [[nodiscard]] QByteArray editorText() const;

    // One-based caret line and column (in characters).
    [[nodiscard]] int caretLine() const;
    [[nodiscard]] int caretColumn() const;

    // Actions for the context menu, usually the app's own Edit menu actions, so the menu and the
    // menu bar share labels and shortcuts. Without them the editor builds a standard menu.
    void setContextActions(const QList<QAction*>& actions);

    [[nodiscard]] bool hasSelection() const;
    // The main selection as byte positions, start <= end.
    [[nodiscard]] core::Range selection() const;
    // The selected text when it is one line, for seeding the find field; empty otherwise.
    [[nodiscard]] QString selectedLine() const;
    [[nodiscard]] int lineCount() const;

    // Selects the next (or previous) match of the document's search after (or before) the
    // selection, wrapping past the end. Returns the match's index, or -1 when there is none.
    int selectMatch(bool forward, bool* wrapped = nullptr);
    // Selects the first match at or after `position`, wrapping. Returns its index or -1.
    int selectMatchFrom(std::size_t position);
    // The index of the match that is exactly the selection, or -1.
    [[nodiscard]] int currentMatchIndex() const;
    // Moves the caret to the start of a one-based line and shows it.
    void goToLine(int line);

    void setWordWrap(bool wrap);
    [[nodiscard]] bool wordWrap() const;
    // Scintilla's zoom: points added to every font size, -10 to 20.
    void setZoomLevel(int level);
    [[nodiscard]] int zoomLevel() const;

public slots:
    void undo();
    void redo();
    void cut();
    void copy();
    void paste();
    void deleteSelection();
    void selectAll();

signals:
    void caretMoved(int line, int column);
    void selectionChanged(bool hasSelection);

protected:
    bool event(QEvent* event) override;
    bool viewportEvent(QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    void onModified(Scintilla::ModificationFlags type, Scintilla::Position position, Scintilla::Position length,
                    const QByteArray& text);
    void onUpdateUi(Scintilla::Update updated);
    void flushPending();
    void loadText();
    void applyEdits(const std::vector<core::Edit>& edits, bool moveCaret);
    void updateSearchMarks();
    void select(const core::Range& range);
    void showLine(std::size_t position);
    void applyLook();
    void updateLineNumberWidth();
    void updateNewLine();

    QPointer<DocumentViewModel> m_document;
    QList<QMetaObject::Connection> m_connections;
    QList<QAction*> m_contextActions;
    std::vector<core::Edit> m_pending;
    bool m_applying = false;
    // An input method is composing: its text is in the editor but not yet reported.
    bool m_composing = false;
    int m_caretLine = 1;
    int m_caretColumn = 1;
    bool m_hadSelection = false;
    int m_lineDigits = 0;
};

} // namespace jupiter

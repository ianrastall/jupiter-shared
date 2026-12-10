#pragma once

// The find and replace bar: one per window, working on the current editor's document.
//
// Typing a pattern searches the whole document on the thread pool and marks every match; the
// first match after the caret is selected as you type. Enter and F3 step forward, Shift+Enter and
// Shift+F3 back, wrapping at the ends. Replace replaces the selected match and moves to the next;
// Replace all is one undo step. Escape closes the bar and clears the marks.

#include <jupiter/core.hpp>

#include <QPointer>
#include <QString>
#include <QWidget>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QToolButton;

namespace jupiter {

class DocumentViewModel;
class SourceEditor;

class FindBar : public QWidget {
    Q_OBJECT

public:
    explicit FindBar(QWidget* parent = nullptr);

    // The editor to search in: the current tab's. Null disables the bar.
    void setEditor(SourceEditor* editor);

    // Opens the bar (with the replace row for showReplace), seeded with the selected text.
    void showFind();
    void showReplace();
    // Steps to the next or previous match; opens the bar when there is nothing to find yet.
    void findNext();
    void findPrevious();
    void replaceOne();
    void replaceAll();
    // Hides the bar, clears the marks and returns focus to the editor.
    void close();

    [[nodiscard]] core::Query query() const;
    // "3 of 12", "No results", or why the pattern is not valid.
    [[nodiscard]] QString countText() const;

signals:
    // A short result for the status bar ("Replaced 12 matches", "Continued from the start").
    void message(const QString& text);

protected:
    void keyPressEvent(QKeyEvent* event) override;

private:
    enum class Pending { None, First, Next, Previous };

    void open(bool replace);
    void queryEdited();
    void apply();
    void onSearchChanged();
    void updateCount();
    void step(bool forward);

    QPointer<SourceEditor> m_editor;
    QPointer<DocumentViewModel> m_document;
    QList<QMetaObject::Connection> m_connections;

    QLineEdit* m_find = nullptr;
    QLineEdit* m_replace = nullptr;
    QCheckBox* m_matchCase = nullptr;
    QCheckBox* m_wholeWord = nullptr;
    QCheckBox* m_regex = nullptr;
    QLabel* m_count = nullptr;
    QToolButton* m_previous = nullptr;
    QToolButton* m_next = nullptr;
    QWidget* m_replaceRow = nullptr;
    QPushButton* m_replaceOne = nullptr;
    QPushButton* m_replaceAll = nullptr;

    Pending m_pending = Pending::None;
    // Where the caret was when the bar opened: typing selects the first match from here.
    std::size_t m_anchor = 0;
    QString m_countText;
};

} // namespace jupiter

#pragma once

// One tab per document of a WorkspaceViewModel, in its order, each holding a SourceEditor under a
// MessageStrip. The strip reports a file changed or removed by another program (with Reload and
// Keep my version, or Save) and a file whose bytes did not all decode.
//
// Files dropped on a tab are reported by filesDropped() instead of being inserted as their names.
//
// Closing a tab is the window's decision (it asks about unsaved changes): closeRequested() says
// which; the window then calls WorkspaceViewModel::close.

#include <QList>
#include <QPointer>
#include <QStringList>
#include <QTabWidget>

class QAction;

namespace jupiter {

class DocumentViewModel;
class MessageStrip;
class SourceEditor;
class WorkspaceViewModel;

class DocumentTabs : public QTabWidget {
    Q_OBJECT

public:
    explicit DocumentTabs(WorkspaceViewModel* workspace, QWidget* parent = nullptr);
    ~DocumentTabs() override;

    [[nodiscard]] SourceEditor* editor(int index) const;
    [[nodiscard]] SourceEditor* currentEditor() const { return editor(currentIndex()); }
    [[nodiscard]] MessageStrip* strip(int index) const;

    // The context menu of every editor, usually the window's Edit actions.
    void setContextActions(const QList<QAction*>& actions);

    // View settings shared by every editor.
    void setWordWrap(bool wrap);
    [[nodiscard]] bool wordWrap() const { return m_wordWrap; }
    void setZoomLevel(int level);
    [[nodiscard]] int zoomLevel() const { return m_zoom; }

signals:
    // The tab's close button or a middle click asked to close the document at `index`.
    void closeRequested(int index);
    void currentEditorChanged(jupiter::SourceEditor* editor);
    // Ctrl+wheel in an editor, or setZoomLevel.
    void zoomChanged(int level);
    // Files dropped on an editor or the tab bar, to open rather than insert as text.
    void filesDropped(const QStringList& paths);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void add(int index);
    void remove(int index);
    void updateTab(DocumentViewModel* document);
    void bindStrip(DocumentViewModel* document, MessageStrip* strip);

    QPointer<WorkspaceViewModel> m_workspace;
    QList<QAction*> m_contextActions;
    bool m_moving = false;
    bool m_wordWrap = false;
    int m_zoom = 0;
};

} // namespace jupiter

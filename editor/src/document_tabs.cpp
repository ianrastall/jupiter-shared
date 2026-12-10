#include <jupiter/document_tabs.hpp>

#include <jupiter/document_view_model.hpp>
#include <jupiter/message_strip.hpp>
#include <jupiter/source_editor.hpp>
#include <jupiter/workspace_view_model.hpp>

#include <QAction>
#include <QDir>
#include <QDropEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QPushButton>
#include <QTabBar>
#include <QVBoxLayout>

#include <algorithm>

namespace jupiter {

namespace {

// A tab's page: the strip above the editor.
class DocumentPage : public QWidget {
public:
    explicit DocumentPage(QWidget* parent) : QWidget(parent)
    {
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        strip = new MessageStrip(this);
        editor = new SourceEditor(this);
        layout->addWidget(strip);
        layout->addWidget(editor, 1);
    }

    MessageStrip* strip = nullptr;
    SourceEditor* editor = nullptr;
};

// Marks a strip that is showing a change on disk, so the next state can take it down.
const char* const diskMessage = "jupiterDiskMessage";

// The local files a drag carries, or nothing when it carries anything else.
QStringList localFiles(const QMimeData* data)
{
    QStringList files;
    if (!data || !data->hasUrls())
        return files;
    for (const QUrl& url : data->urls()) {
        if (!url.isLocalFile())
            return {};
        files.append(url.toLocalFile());
    }
    return files;
}

} // namespace

DocumentTabs::DocumentTabs(WorkspaceViewModel* workspace, QWidget* parent) : QTabWidget(parent), m_workspace(workspace)
{
    setDocumentMode(true);
    setTabsClosable(true);
    setMovable(true);
    setUsesScrollButtons(true);
    setElideMode(Qt::ElideRight);
    tabBar()->setExpanding(false);
    tabBar()->installEventFilter(this);
    tabBar()->setAcceptDrops(true);

    for (int i = 0; i < workspace->count(); ++i)
        add(i);
    setCurrentIndex(workspace->currentIndex());

    connect(workspace, &WorkspaceViewModel::documentAdded, this, &DocumentTabs::add);
    connect(workspace, &WorkspaceViewModel::documentRemoved, this, &DocumentTabs::remove);
    connect(workspace, &WorkspaceViewModel::documentMoved, this, [this](int from, int to) {
        if (m_moving)
            return;
        m_moving = true;
        tabBar()->moveTab(from, to);
        m_moving = false;
    });
    connect(workspace, &WorkspaceViewModel::currentChanged, this, [this](int index) { setCurrentIndex(index); });

    connect(this, &QTabWidget::currentChanged, this, [this](int index) {
        if (m_workspace)
            m_workspace->setCurrentIndex(index);
        SourceEditor* editor = currentEditor();
        if (editor)
            editor->setFocus();
        emit currentEditorChanged(editor);
    });
    connect(tabBar(), &QTabBar::tabMoved, this, [this](int from, int to) {
        if (m_moving || !m_workspace)
            return;
        m_moving = true;
        m_workspace->move(from, to);
        m_moving = false;
    });
    connect(this, &QTabWidget::tabCloseRequested, this, &DocumentTabs::closeRequested);
}

DocumentTabs::~DocumentTabs() = default;

SourceEditor* DocumentTabs::editor(int index) const
{
    auto* page = dynamic_cast<DocumentPage*>(widget(index));
    return page ? page->editor : nullptr;
}

MessageStrip* DocumentTabs::strip(int index) const
{
    auto* page = dynamic_cast<DocumentPage*>(widget(index));
    return page ? page->strip : nullptr;
}

void DocumentTabs::setContextActions(const QList<QAction*>& actions)
{
    m_contextActions = actions;
    for (int i = 0; i < count(); ++i)
        editor(i)->setContextActions(actions);
}

void DocumentTabs::setWordWrap(bool wrap)
{
    m_wordWrap = wrap;
    for (int i = 0; i < count(); ++i)
        editor(i)->setWordWrap(wrap);
}

void DocumentTabs::setZoomLevel(int level)
{
    level = std::clamp(level, -10, 20);
    const bool changed = level != m_zoom;
    m_zoom = level;
    for (int i = 0; i < count(); ++i) {
        if (editor(i)->zoomLevel() != level)
            editor(i)->setZoomLevel(level);
    }
    if (changed)
        emit zoomChanged(level);
}

void DocumentTabs::add(int index)
{
    DocumentViewModel* document = m_workspace->document(index);
    auto* page = new DocumentPage(this);
    SourceEditor* editor = page->editor;
    editor->setDocument(document);
    editor->setContextActions(m_contextActions);
    editor->setWordWrap(m_wordWrap);
    editor->setZoomLevel(m_zoom);
    // Ctrl+wheel zooms one editor; keep them all alike.
    connect(editor, &ScintillaEditBase::zoom, this, [this](int level) { setZoomLevel(level); });
    editor->viewport()->installEventFilter(this);
    bindStrip(document, page->strip);

    insertTab(index, page, QString());
    updateTab(document);
    connect(document, &DocumentViewModel::pathChanged, this, [this, document] { updateTab(document); });
    connect(document, &DocumentViewModel::dirtyChanged, this, [this, document] { updateTab(document); });
}

void DocumentTabs::remove(int index)
{
    QWidget* page = widget(index);
    removeTab(index);
    if (page)
        page->deleteLater();
}

void DocumentTabs::updateTab(DocumentViewModel* document)
{
    if (!m_workspace)
        return;
    const int index = m_workspace->indexOf(document);
    if (index < 0 || index >= count())
        return;
    QString name = document->displayName();
    name.replace(QLatin1Char('&'), QStringLiteral("&&"));
    setTabText(index, document->isDirty() ? QLatin1Char('*') + name : name);
    setTabToolTip(index, document->path().isEmpty() ? tr("Not saved yet") : QDir::toNativeSeparators(document->path()));
}

void DocumentTabs::bindStrip(DocumentViewModel* document, MessageStrip* strip)
{
    connect(document, &DocumentViewModel::diskStateChanged, strip, [document, strip](core::DiskState state) {
        const QString name = document->displayName();
        switch (state) {
        case core::DiskState::Unchanged:
            if (strip->property(diskMessage).toBool())
                strip->hide();
            strip->setProperty(diskMessage, false);
            return;
        case core::DiskState::Changed: {
            strip->show(MessageStrip::Kind::Warning, tr("%1 changed on disk").arg(name),
                        tr("Another program changed the file. Reload shows its version, and Undo brings yours "
                           "back. Keep my version leaves your text; saving then replaces the file."));
            connect(strip->addButton(tr("Reload")), &QPushButton::clicked, document, [document] { document->reload(); });
            connect(strip->addButton(tr("Keep my version")), &QPushButton::clicked, document,
                    [document] { document->keepCurrent(); });
            break;
        }
        case core::DiskState::Missing:
            strip->show(MessageStrip::Kind::Warning, tr("%1 is no longer on disk").arg(name),
                        tr("It was deleted, renamed or moved. Save writes your text back to %1.")
                            .arg(QDir::toNativeSeparators(document->path())));
            connect(strip->addButton(tr("Save")), &QPushButton::clicked, document, [document] { document->save(); });
            break;
        }
        strip->setProperty(diskMessage, true);
    });
    connect(strip, &MessageStrip::dismissed, document, [document, strip] {
        if (strip->property(diskMessage).toBool())
            document->keepCurrent();
    });

    const auto reportLossy = [document, strip] {
        if (!document->isLossy())
            return;
        strip->show(MessageStrip::Kind::Warning,
                    tr("%1 is not all valid %2").arg(document->displayName(), document->encodingLabel()),
                    tr("Bytes that could not be read are shown as \uFFFD, and saving writes that character "
                       "in their place. If the encoding is wrong, use Reopen with encoding."));
        strip->setProperty(diskMessage, false);
    };
    connect(document, &DocumentViewModel::opened, strip, reportLossy);
    connect(document, &DocumentViewModel::reloaded, strip, [strip, reportLossy] {
        if (strip->isVisible() && !strip->property(diskMessage).toBool())
            strip->hide();
        reportLossy();
    });
}

bool DocumentTabs::eventFilter(QObject* watched, QEvent* event)
{
    switch (event->type()) {
    case QEvent::DragEnter:
    case QEvent::DragMove: {
        auto* drag = static_cast<QDragMoveEvent*>(event);
        if (!localFiles(drag->mimeData()).isEmpty()) {
            drag->acceptProposedAction();
            return true;
        }
        break;
    }
    case QEvent::Drop: {
        auto* drop = static_cast<QDropEvent*>(event);
        if (const QStringList files = localFiles(drop->mimeData()); !files.isEmpty()) {
            drop->acceptProposedAction();
            emit filesDropped(files);
            return true;
        }
        break;
    }
    default:
        break;
    }
    if (watched == tabBar() && event->type() == QEvent::MouseButtonRelease) {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() == Qt::MiddleButton) {
            const int index = tabBar()->tabAt(mouse->position().toPoint());
            if (index >= 0) {
                emit closeRequested(index);
                return true;
            }
        }
    }
    return QTabWidget::eventFilter(watched, event);
}

} // namespace jupiter

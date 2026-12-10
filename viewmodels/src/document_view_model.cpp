#include <jupiter/document_view_model.hpp>

#include <QFileInfo>
#include <QFuture>
#include <QFutureWatcher>
#include <QPromise>
#include <QThreadPool>

#include <memory>
#include <utility>

namespace jupiter {

namespace {

QString fromUtf8(std::string_view text)
{
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

std::string toUtf8(const QString& text)
{
    const QByteArray bytes = text.toUtf8();
    return {bytes.constData(), static_cast<std::size_t>(bytes.size())};
}

// Runs `work` on the global thread pool and hands its result to `done` on `context`'s thread.
// Nothing is delivered if `context` is destroyed first.
template <typename T, typename Work, typename Done>
void runInPool(QObject* context, Work work, Done done)
{
    auto promise = std::make_shared<QPromise<T>>();
    auto* watcher = new QFutureWatcher<T>(context);
    QObject::connect(watcher, &QFutureWatcherBase::finished, context, [watcher, done = std::move(done)]() mutable {
        watcher->deleteLater();
        done(watcher->future().takeResult());
    });
    watcher->setFuture(promise->future());
    promise->start();
    QThreadPool::globalInstance()->start([promise, work = std::move(work)]() mutable {
        promise->addResult(work());
        promise->finish();
    });
}

core::Document emptyDocument()
{
    auto document = core::Document::create();
    return document ? std::move(*document) : core::Document();
}

} // namespace

DocumentViewModel::DocumentViewModel(QObject* parent) : QObject(parent), m_document(emptyDocument())
{
    m_state = m_document.state();
}

DocumentViewModel::~DocumentViewModel() = default;

QString DocumentViewModel::displayName() const
{
    return m_path.isEmpty() ? tr("Untitled") : QFileInfo(m_path).fileName();
}

QString DocumentViewModel::encodingLabel() const
{
    return fromUtf8(core::encodingLabel(m_state.encoding));
}

QString DocumentViewModel::lineEndingsLabel() const
{
    return fromUtf8(m_lineEndings.label());
}

QByteArray DocumentViewModel::text() const
{
    const std::string text = m_document.text();
    return {text.data(), static_cast<qsizetype>(text.size())};
}

void DocumentViewModel::clear()
{
    ++m_generation;
    if (m_opening) {
        m_opening = false;
        emit busyChanged(isBusy());
    }
    replaceDocument(emptyDocument());
}

void DocumentViewModel::open(const QString& path)
{
    const std::uint64_t generation = ++m_generation;
    const bool wasBusy = isBusy();
    m_opening = true;
    if (!wasBusy)
        emit busyChanged(true);

    runInPool<core::Result<core::Document>>(
        this, [file = toUtf8(path)] { return core::Document::open(file); },
        [this, path, generation](core::Result<core::Document> result) {
            if (generation != m_generation)
                return;
            m_opening = false;
            if (!isBusy())
                emit busyChanged(false);
            if (!result) {
                emit failed(tr("Could not open %1").arg(QFileInfo(path).fileName()), fromUtf8(result.error().message));
                return;
            }
            replaceDocument(std::move(*result));
            emit opened();
        });
}

void DocumentViewModel::replaceDocument(core::Document document)
{
    const QString oldPath = m_path;
    const core::Encoding oldEncoding = m_state.encoding;
    const QString oldEndings = lineEndingsLabel();
    const core::DocumentState old = m_state;

    m_document = std::move(document);
    m_state = m_document.state();
    m_lineEndings = m_document.lineEndings();
    m_path = fromUtf8(m_document.path());

    emit reset();
    if (m_path != oldPath)
        emit pathChanged();
    if (m_state.encoding != oldEncoding)
        emit encodingChanged();
    if (lineEndingsLabel() != oldEndings)
        emit lineEndingsChanged();
    if (m_state.dirty != old.dirty)
        emit dirtyChanged(m_state.dirty);
    if (m_state.canUndo != old.canUndo)
        emit canUndoChanged(m_state.canUndo);
    if (m_state.canRedo != old.canRedo)
        emit canRedoChanged(m_state.canRedo);
}

void DocumentViewModel::save()
{
    if (m_path.isEmpty()) {
        emit failed(tr("Could not save %1").arg(displayName()), tr("The document has no file yet. Use Save as."));
        return;
    }
    startSave({}, std::nullopt);
}

void DocumentViewModel::saveAs(const QString& path, std::optional<core::Encoding> encoding)
{
    startSave(path, encoding);
}

void DocumentViewModel::startSave(const QString& path, std::optional<core::Encoding> encoding)
{
    const QString name = path.isEmpty() ? displayName() : QFileInfo(path).fileName();
    if (m_saving) {
        emit failed(tr("Could not save %1").arg(name), tr("A save is still running. Try again when it finishes."));
        return;
    }
    auto job = m_document.beginSave(toUtf8(path), encoding);
    if (!job) {
        emit failed(tr("Could not save %1").arg(name), fromUtf8(job.error().message));
        return;
    }
    const bool wasBusy = isBusy();
    m_saving = true;
    if (!wasBusy)
        emit busyChanged(true);

    const std::uint64_t generation = m_generation;
    runInPool<core::SaveJob>(
        this,
        [job = std::move(*job)]() mutable {
            job.run();
            return std::move(job);
        },
        [this, name, generation](core::SaveJob job) {
            m_saving = false;
            if (!isBusy())
                emit busyChanged(false);
            // The document was replaced while its copy was written: the file is written, but
            // there is nothing left to mark as saved.
            if (generation != m_generation)
                return;
            const QString oldPath = m_path;
            const core::Encoding oldEncoding = m_state.encoding;
            if (auto finished = m_document.finishSave(job); !finished) {
                emit failed(tr("Could not save %1").arg(name), fromUtf8(finished.error().message));
                return;
            }
            m_path = fromUtf8(m_document.path());
            refresh();
            if (m_path != oldPath)
                emit pathChanged();
            if (m_state.encoding != oldEncoding)
                emit encodingChanged();
            refreshLineEndings();
            emit saved();
        });
}

bool DocumentViewModel::applyUserEdits(std::span<const core::Edit> edits)
{
    if (edits.empty())
        return true;
    if (auto applied = m_document.applyUser(edits); !applied) {
        // The editor and the session disagree. The session is authoritative: reload the editor.
        emit failed(tr("The editor lost track of %1").arg(displayName()),
                    tr("The last change could not be recorded and was undone: %1")
                        .arg(fromUtf8(applied.error().message)));
        emit desynchronized();
        return false;
    }
    refresh();
    return true;
}

void DocumentViewModel::breakTyping()
{
    m_document.breakTyping();
}

void DocumentViewModel::undo()
{
    deliver(m_document.undo());
}

void DocumentViewModel::redo()
{
    deliver(m_document.redo());
}

bool DocumentViewModel::applyExternalEdits(std::span<const core::Edit> edits)
{
    auto applied = m_document.applyExternal(edits);
    const bool ok = applied.has_value();
    deliver(std::move(applied));
    return ok;
}

void DocumentViewModel::deliver(core::Result<std::vector<core::Edit>> edits)
{
    if (!edits) {
        emit failed(tr("Could not change %1").arg(displayName()), fromUtf8(edits.error().message));
        return;
    }
    if (edits->empty())
        return;
    emit editsReady(*edits);
    refresh();
}

void DocumentViewModel::refresh()
{
    const core::DocumentState old = m_state;
    m_state = m_document.state();
    if (m_state.dirty != old.dirty)
        emit dirtyChanged(m_state.dirty);
    if (m_state.canUndo != old.canUndo)
        emit canUndoChanged(m_state.canUndo);
    if (m_state.canRedo != old.canRedo)
        emit canRedoChanged(m_state.canRedo);
}

void DocumentViewModel::refreshLineEndings()
{
    const QString old = lineEndingsLabel();
    m_lineEndings = m_document.lineEndings();
    if (lineEndingsLabel() != old)
        emit lineEndingsChanged();
}

} // namespace jupiter

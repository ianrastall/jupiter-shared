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

// After a file-change notification, wait for the writer to finish before comparing.
constexpr int diskSettleMs = 250;
// After an edit, wait for typing to pause before searching again.
constexpr int searchPauseMs = 150;
// A job whose result went stale because the text changed meanwhile is retried this often.
constexpr int staleRetries = 3;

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

    m_diskTimer.setSingleShot(true);
    m_diskTimer.setInterval(diskSettleMs);
    connect(&m_diskTimer, &QTimer::timeout, this, &DocumentViewModel::checkDisk);
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, [this] { m_diskTimer.start(); });

    m_searchTimer.setSingleShot(true);
    m_searchTimer.setInterval(searchPauseMs);
    connect(&m_searchTimer, &QTimer::timeout, this, &DocumentViewModel::startSearch);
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

bool DocumentViewModel::isUntouched() const
{
    return m_path.isEmpty() && !isBusy() && m_state.length == 0 && !m_state.canUndo && !m_state.canRedo;
}

QByteArray DocumentViewModel::text() const
{
    const std::string text = m_document.text();
    return {text.data(), static_cast<qsizetype>(text.size())};
}

void DocumentViewModel::setBusy(bool& flag, bool value)
{
    const bool wasBusy = isBusy();
    flag = value;
    if (isBusy() != wasBusy)
        emit busyChanged(isBusy());
}

void DocumentViewModel::clear()
{
    ++m_generation;
    setBusy(m_opening, false);
    replaceDocument(emptyDocument());
}

void DocumentViewModel::open(const QString& path)
{
    const std::uint64_t generation = ++m_generation;
    setBusy(m_opening, true);

    runInPool<core::Result<core::Document>>(
        this, [file = toUtf8(path)] { return core::Document::open(file); },
        [this, path, generation](core::Result<core::Document> result) {
            if (generation != m_generation)
                return;
            setBusy(m_opening, false);
            if (!result) {
                emit failed(tr("Could not open %1").arg(QFileInfo(path).fileName()), fromUtf8(result.error().message));
                emit openFailed();
                return;
            }
            replaceDocument(std::move(*result));
            emit opened();
        });
}

void DocumentViewModel::replaceDocument(core::Document document)
{
    const QString oldPath = m_path;
    const QString oldEndings = lineEndingsLabel();
    const core::DocumentState old = m_state;

    m_document = std::move(document);
    m_state = m_document.state();
    m_lineEndings = m_document.lineEndings();
    m_path = fromUtf8(m_document.path());
    m_missingKept = false;
    m_searchRevision.reset();
    m_matches.clear();

    emit reset();
    if (m_path != oldPath)
        emit pathChanged();
    if (m_state.encoding != old.encoding || m_state.lossy != old.lossy)
        emit encodingChanged();
    if (lineEndingsLabel() != oldEndings)
        emit lineEndingsChanged();
    if (m_state.dirty != old.dirty)
        emit dirtyChanged(m_state.dirty);
    if (m_state.canUndo != old.canUndo)
        emit canUndoChanged(m_state.canUndo);
    if (m_state.canRedo != old.canRedo)
        emit canRedoChanged(m_state.canRedo);
    setDiskState(core::DiskState::Unchanged);
    watch();
    if (!m_query.pattern.empty())
        startSearch();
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
    if (m_saving || m_reloading) {
        emit failed(tr("Could not save %1").arg(name),
                    m_saving ? tr("A save is still running. Try again when it finishes.")
                             : tr("The file is being read again. Try again when it finishes."));
        return;
    }
    auto job = m_document.beginSave(toUtf8(path), encoding);
    if (!job) {
        emit failed(tr("Could not save %1").arg(name), fromUtf8(job.error().message));
        return;
    }
    setBusy(m_saving, true);

    const std::uint64_t generation = m_generation;
    runInPool<core::SaveJob>(
        this,
        [job = std::move(*job)]() mutable {
            job.run();
            return std::move(job);
        },
        [this, name, generation](core::SaveJob job) {
            setBusy(m_saving, false);
            // The document was replaced while its copy was written: the file is written, but
            // there is nothing left to mark as saved.
            if (generation != m_generation)
                return;
            const QString oldPath = m_path;
            if (auto finished = m_document.finishSave(job); !finished) {
                emit failed(tr("Could not save %1").arg(name), fromUtf8(finished.error().message));
                return;
            }
            m_path = fromUtf8(m_document.path());
            m_missingKept = false;
            refresh();
            if (m_path != oldPath)
                emit pathChanged();
            refreshLineEndings();
            setDiskState(core::DiskState::Unchanged);
            watch();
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

bool DocumentViewModel::convertLineEndings(core::LineEnding kind)
{
    auto applied = m_document.convertLineEndings(kind);
    const bool ok = applied.has_value();
    deliver(std::move(applied), false);
    if (ok)
        refreshLineEndings();
    return ok;
}

void DocumentViewModel::deliver(core::Result<std::vector<core::Edit>> edits, bool moveCaret)
{
    if (!edits) {
        emit failed(tr("Could not change %1").arg(displayName()), fromUtf8(edits.error().message));
        return;
    }
    if (edits->empty())
        return;
    emit editsReady(*edits, moveCaret);
    refresh();
}

void DocumentViewModel::refresh()
{
    const core::DocumentState old = m_state;
    m_state = m_document.state();
    if (m_state.encoding != old.encoding || m_state.lossy != old.lossy)
        emit encodingChanged();
    if (m_state.dirty != old.dirty)
        emit dirtyChanged(m_state.dirty);
    if (m_state.canUndo != old.canUndo)
        emit canUndoChanged(m_state.canUndo);
    if (m_state.canRedo != old.canRedo)
        emit canRedoChanged(m_state.canRedo);
    if (m_state.revision != old.revision && !m_query.pattern.empty())
        m_searchTimer.start();
}

void DocumentViewModel::refreshLineEndings()
{
    const QString old = lineEndingsLabel();
    m_lineEndings = m_document.lineEndings();
    if (lineEndingsLabel() != old)
        emit lineEndingsChanged();
}

// ---- The file on disk ------------------------------------------------------------------------

void DocumentViewModel::watch()
{
    // An atomic save (ours or another program's) replaces the file, and the watcher may drop it.
    const QStringList watched = m_watcher.files();
    if (!watched.isEmpty() && watched != QStringList{m_path})
        m_watcher.removePaths(watched);
    if (!m_path.isEmpty() && !m_watcher.files().contains(m_path) && QFileInfo::exists(m_path))
        m_watcher.addPath(m_path);
}

void DocumentViewModel::setDiskState(core::DiskState state)
{
    if (state == m_diskState)
        return;
    m_diskState = state;
    emit diskStateChanged(state);
}

void DocumentViewModel::checkDisk()
{
    // A job in progress checks again when it finishes, or owns the change (a save).
    if (m_path.isEmpty() || isBusy())
        return;
    watch();
    const core::DiskState state = m_document.diskState();
    if (state == core::DiskState::Missing && m_missingKept)
        return;
    m_missingKept = false;
    if (state == core::DiskState::Changed && m_reloadWhenClean && !m_state.dirty) {
        reload();
        return;
    }
    setDiskState(state);
}

void DocumentViewModel::keepCurrent()
{
    m_document.acknowledgeDisk();
    m_missingKept = m_document.diskState() == core::DiskState::Missing;
    setDiskState(core::DiskState::Unchanged);
}

void DocumentViewModel::reload(std::optional<core::Encoding> encoding)
{
    if (m_path.isEmpty()) {
        emit failed(tr("Could not reload %1").arg(displayName()), tr("The document has no file yet."));
        return;
    }
    if (m_saving || m_reloading || m_opening) {
        emit failed(tr("Could not reload %1").arg(displayName()),
                    tr("The file is being read or written. Try again when that finishes."));
        return;
    }
    startReload(encoding, 0);
}

void DocumentViewModel::startReload(std::optional<core::Encoding> encoding, int attempt)
{
    auto job = m_document.beginReload(encoding);
    if (!job) {
        emit failed(tr("Could not reload %1").arg(displayName()), fromUtf8(job.error().message));
        return;
    }
    setBusy(m_reloading, true);
    const std::uint64_t generation = m_generation;
    runInPool<core::ReloadJob>(
        this,
        [job = std::move(*job)]() mutable {
            job.run();
            return std::move(job);
        },
        [this, encoding, attempt, generation](core::ReloadJob job) {
            setBusy(m_reloading, false);
            if (generation != m_generation)
                return;
            auto edits = m_document.finishReload(job);
            if (!edits) {
                // Typing while the file was read: read it again against the new text.
                if (edits.error().kind == core::ErrorKind::Stale && attempt < staleRetries) {
                    startReload(encoding, attempt + 1);
                    return;
                }
                emit failed(tr("Could not reload %1").arg(displayName()), fromUtf8(edits.error().message));
                return;
            }
            if (!edits->empty())
                emit editsReady(*edits, false);
            refresh();
            refreshLineEndings();
            m_missingKept = false;
            setDiskState(core::DiskState::Unchanged);
            watch();
            emit reloaded();
        });
}

// ---- Find and replace --------------------------------------------------------------------------

void DocumentViewModel::setSearch(const core::Query& query)
{
    if (query == m_query)
        return;
    m_query = query;
    m_matches.clear();
    m_truncated = false;
    m_searchError.clear();
    m_searchRevision.reset();
    m_searchTimer.stop();
    if (m_query.pattern.empty()) {
        emit searchChanged();
        return;
    }
    startSearch();
}

void DocumentViewModel::refreshSearch()
{
    if (m_query.pattern.empty() || isSearchCurrent())
        return;
    m_searchTimer.stop();
    startSearch();
}

void DocumentViewModel::startSearch()
{
    // A search already running starts the next one when it finishes.
    if (m_query.pattern.empty() || m_searching)
        return;
    m_searchTimer.stop();
    auto job = m_document.beginSearch(m_query);
    if (!job) {
        m_matches.clear();
        m_truncated = false;
        m_searchError = fromUtf8(job.error().message);
        m_searchRevision = m_state.revision;
        emit searchChanged();
        return;
    }
    m_searching = true;
    const std::uint64_t revision = m_state.revision;
    const std::uint64_t generation = m_generation;
    runInPool<core::SearchJob>(
        this,
        [job = std::move(*job)]() mutable {
            job.run();
            return std::move(job);
        },
        [this, revision, generation, query = m_query](core::SearchJob job) {
            m_searching = false;
            if (generation != m_generation || query != m_query) {
                startSearch();
                return;
            }
            m_matches = job.matches();
            m_truncated = job.truncated();
            m_searchError.clear();
            m_searchRevision = revision;
            emit searchChanged();
            if (revision != m_state.revision)
                m_searchTimer.start();
        });
}

bool DocumentViewModel::replaceMatch(const core::Query& query, const QString& replacement, std::size_t start,
                                     std::size_t end)
{
    auto edits = m_document.replaceMatch(query, toUtf8(replacement), start, end);
    if (!edits) {
        // Not a match (or a pattern the find bar already reports as invalid): the caller finds one.
        if (edits.error().kind != core::ErrorKind::InvalidArgument)
            emit failed(tr("Could not replace in %1").arg(displayName()), fromUtf8(edits.error().message));
        return false;
    }
    deliver(std::move(edits));
    return true;
}

void DocumentViewModel::replaceAll(const core::Query& query, const QString& replacement)
{
    if (m_replacing)
        return;
    startReplaceAll(query, replacement, 0);
}

void DocumentViewModel::startReplaceAll(const core::Query& query, const QString& replacement, int attempt)
{
    auto job = m_document.beginReplaceAll(query, toUtf8(replacement));
    if (!job) {
        emit failed(tr("Could not replace in %1").arg(displayName()), fromUtf8(job.error().message));
        return;
    }
    setBusy(m_replacing, true);
    const std::uint64_t generation = m_generation;
    runInPool<core::ReplaceJob>(
        this,
        [job = std::move(*job)]() mutable {
            job.run();
            return std::move(job);
        },
        [this, query, replacement, attempt, generation](core::ReplaceJob job) {
            setBusy(m_replacing, false);
            if (generation != m_generation)
                return;
            auto replaced = m_document.finishReplaceAll(job);
            if (!replaced) {
                if (replaced.error().kind == core::ErrorKind::Stale && attempt < staleRetries) {
                    startReplaceAll(query, replacement, attempt + 1);
                    return;
                }
                emit failed(tr("Could not replace in %1").arg(displayName()), fromUtf8(replaced.error().message));
                return;
            }
            if (!replaced->edits.empty())
                emit editsReady(replaced->edits, false);
            refresh();
            emit replacedAll(static_cast<int>(replaced->count));
        });
}

} // namespace jupiter

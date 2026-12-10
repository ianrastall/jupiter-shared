#include <jupiter/workspace_view_model.hpp>

#include <jupiter/document_view_model.hpp>
#include <jupiter/recent_files.hpp>

#include <QDir>
#include <QFileInfo>
#include <QVariant>

#include <algorithm>
#include <array>
#include <memory>

namespace jupiter {

namespace {

QString comparable(const QString& path)
{
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

bool samePath(const QString& a, const QString& b)
{
    return !a.isEmpty() && !b.isEmpty() && comparable(a).compare(comparable(b), Qt::CaseInsensitive) == 0;
}

} // namespace

WorkspaceViewModel::WorkspaceViewModel(QObject* parent) : QObject(parent)
{
    insert(0);
    m_current = 0;
}

WorkspaceViewModel::~WorkspaceViewModel() = default;

DocumentViewModel* WorkspaceViewModel::document(int index) const
{
    return index >= 0 && index < count() ? m_documents.at(index) : nullptr;
}

int WorkspaceViewModel::indexOf(const DocumentViewModel* document) const
{
    for (int i = 0; i < count(); ++i) {
        if (m_documents.at(i) == document)
            return i;
    }
    return -1;
}

int WorkspaceViewModel::indexOfPath(const QString& path) const
{
    for (int i = 0; i < count(); ++i) {
        const DocumentViewModel* d = m_documents.at(i);
        if (samePath(d->path(), path) || samePath(d->property("jupiterOpening").toString(), path))
            return i;
    }
    return -1;
}

void WorkspaceViewModel::setCurrentIndex(int index)
{
    if (index < 0 || index >= count() || index == m_current)
        return;
    m_current = index;
    emit currentChanged(index);
}

QList<DocumentViewModel*> WorkspaceViewModel::dirtyDocuments() const
{
    QList<DocumentViewModel*> dirty;
    for (DocumentViewModel* d : m_documents) {
        if (d->isDirty())
            dirty.append(d);
    }
    return dirty;
}

DocumentViewModel* WorkspaceViewModel::insert(int index)
{
    auto* document = new DocumentViewModel(this);
    m_documents.insert(index, document);
    if (index <= m_current)
        ++m_current;
    connect(document, &DocumentViewModel::opened, this, [this, document] {
        if (m_recent)
            m_recent->add(document->path());
    });
    connect(document, &DocumentViewModel::saved, this, [this, document] {
        if (m_recent)
            m_recent->add(document->path());
    });
    emit documentAdded(index);
    return document;
}

DocumentViewModel* WorkspaceViewModel::newDocument()
{
    DocumentViewModel* document = insert(m_current + 1);
    setCurrentIndex(indexOf(document));
    return document;
}

DocumentViewModel* WorkspaceViewModel::open(const QString& path)
{
    if (const int existing = indexOfPath(path); existing >= 0) {
        setCurrentIndex(existing);
        return document(existing);
    }
    DocumentViewModel* document = current();
    const bool reuse = document && document->isUntouched();
    if (!reuse)
        document = newDocument();

    // Until it is read, the document answers to its file, so opening it twice switches to it.
    document->setProperty("jupiterOpening", path);
    auto connections = std::make_shared<std::array<QMetaObject::Connection, 2>>();
    const auto done = [document, connections] {
        document->setProperty("jupiterOpening", QVariant());
        for (const QMetaObject::Connection& c : *connections)
            QObject::disconnect(c);
    };
    (*connections)[0] = connect(document, &DocumentViewModel::opened, this, done);
    (*connections)[1] = connect(document, &DocumentViewModel::openFailed, this, [this, document, path, reuse, done] {
        done();
        if (m_recent && !QFileInfo::exists(path))
            m_recent->remove(path);
        if (!reuse && count() > 1 && document->isUntouched())
            close(indexOf(document));
    });
    document->open(path);
    return document;
}

void WorkspaceViewModel::close(int index)
{
    if (index < 0 || index >= count())
        return;
    DocumentViewModel* document = m_documents.takeAt(index);
    const int before = m_current;
    if (index < m_current || (index == m_current && m_current >= count()))
        --m_current;
    m_current = std::max(m_current, 0);
    emit documentRemoved(index);
    document->deleteLater();
    if (m_documents.isEmpty()) {
        m_current = -1;
        insert(0);
        m_current = 0;
        emit currentChanged(0);
        return;
    }
    if (index == before || m_current != before)
        emit currentChanged(m_current);
}

void WorkspaceViewModel::move(int from, int to)
{
    if (from < 0 || from >= count() || to < 0 || to >= count() || from == to)
        return;
    DocumentViewModel* current = this->current();
    m_documents.move(from, to);
    m_current = indexOf(current);
    emit documentMoved(from, to);
}

} // namespace jupiter

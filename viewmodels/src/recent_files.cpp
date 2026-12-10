#include <jupiter/recent_files.hpp>

#include <QDir>
#include <QSettings>

namespace jupiter {

namespace {

const char* const key = "documents/recentFiles";

QString normalized(const QString& path)
{
    return QDir::toNativeSeparators(QDir::cleanPath(path));
}

} // namespace

RecentFiles::RecentFiles(QObject* parent) : QObject(parent)
{
    const QStringList stored = QSettings().value(key).toStringList();
    for (const QString& path : stored) {
        if (!path.isEmpty() && !m_files.contains(normalized(path), Qt::CaseInsensitive) && m_files.size() < limit)
            m_files.append(normalized(path));
    }
}

void RecentFiles::add(const QString& path)
{
    const QString file = normalized(path);
    if (file.isEmpty() || (!m_files.isEmpty() && m_files.front() == file))
        return;
    m_files.removeIf([&](const QString& f) { return f.compare(file, Qt::CaseInsensitive) == 0; });
    m_files.prepend(file);
    while (m_files.size() > limit)
        m_files.removeLast();
    store();
}

void RecentFiles::remove(const QString& path)
{
    const QString file = normalized(path);
    if (m_files.removeIf([&](const QString& f) { return f.compare(file, Qt::CaseInsensitive) == 0; }) > 0)
        store();
}

void RecentFiles::clear()
{
    if (m_files.isEmpty())
        return;
    m_files.clear();
    store();
}

void RecentFiles::store()
{
    QSettings().setValue(key, m_files);
    emit changed();
}

} // namespace jupiter

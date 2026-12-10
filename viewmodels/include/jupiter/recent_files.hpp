#pragma once

// The files opened or saved most recently, newest first, kept in the app's settings.
//
// Qt Core only.

#include <QObject>
#include <QStringList>

namespace jupiter {

class RecentFiles : public QObject {
    Q_OBJECT

public:
    static constexpr int limit = 10;

    explicit RecentFiles(QObject* parent = nullptr);

    [[nodiscard]] QStringList files() const { return m_files; }
    // Moves `path` to the top, adding it if needed.
    void add(const QString& path);
    void remove(const QString& path);
    void clear();

signals:
    void changed();

private:
    void store();

    QStringList m_files;
};

} // namespace jupiter

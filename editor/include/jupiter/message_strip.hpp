#pragma once

// A message strip at the top of a pane (style §7): a recoverable issue with a one-line title, a
// message, action buttons and a close button. Hidden until show() is called.

#include <QFrame>
#include <QString>

class QHBoxLayout;
class QLabel;
class QPushButton;

namespace jupiter {

class MessageStrip : public QFrame {
    Q_OBJECT

public:
    enum class Kind { Information, Warning, Error };

    explicit MessageStrip(QWidget* parent = nullptr);

    // Shows the strip with no buttons but Close; add them with addButton().
    void show(Kind kind, const QString& title, const QString& message);
    QPushButton* addButton(const QString& text);
    [[nodiscard]] QString title() const;

signals:
    // The Close button was pressed; the strip has hidden itself.
    void dismissed();

private:
    QLabel* m_icon = nullptr;
    QLabel* m_title = nullptr;
    QLabel* m_message = nullptr;
    QHBoxLayout* m_buttons = nullptr;
};

} // namespace jupiter

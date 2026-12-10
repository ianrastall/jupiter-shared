#include <jupiter/message_strip.hpp>

#include <titania/icons.hpp>
#include <titania/theme.hpp>

#include <QColor>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QToolButton>

namespace jupiter {

namespace {

// Segoe Fluent Icons glyphs; status colours mark the icon only (style §2).
constexpr char16_t infoGlyph = 0xE946;
constexpr char16_t warningGlyph = 0xE7BA;
constexpr char16_t errorGlyph = 0xE783;
constexpr char16_t closeGlyph = 0xE711;

} // namespace

MessageStrip::MessageStrip(QWidget* parent) : QFrame(parent)
{
    setFrameShape(QFrame::StyledPanel);
    setBackgroundRole(QPalette::Button);
    setAutoFillBackground(true);

    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(12, 8, 8, 8);
    layout->setSpacing(8);

    m_icon = new QLabel(this);
    m_icon->setTextFormat(Qt::RichText);
    layout->addWidget(m_icon, 0, Qt::AlignTop);

    m_title = new QLabel(this);
    QFont bold = m_title->font();
    bold.setWeight(QFont::DemiBold);
    m_title->setFont(bold);
    m_title->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_title, 0, Qt::AlignTop);

    m_message = new QLabel(this);
    m_message->setWordWrap(true);
    m_message->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_message, 1, Qt::AlignTop);

    m_buttons = new QHBoxLayout;
    m_buttons->setSpacing(8);
    layout->addLayout(m_buttons);

    auto* close = new QToolButton(this);
    close->setAutoRaise(true);
    close->setIcon(titania::fluentIcon(closeGlyph));
    close->setToolTip(tr("Close"));
    close->setAccessibleName(tr("Close"));
    layout->addWidget(close, 0, Qt::AlignTop);
    connect(close, &QToolButton::clicked, this, [this] {
        hide();
        emit dismissed();
    });

    hide();
}

void MessageStrip::show(Kind kind, const QString& title, const QString& message)
{
    while (QLayoutItem* item = m_buttons->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    QRgb colour = titania::colors::text;
    char16_t glyph = infoGlyph;
    switch (kind) {
    case Kind::Information:
        break;
    case Kind::Warning:
        colour = titania::colors::warning;
        glyph = warningGlyph;
        break;
    case Kind::Error:
        colour = titania::colors::error;
        glyph = errorGlyph;
        break;
    }
    m_icon->setText(QStringLiteral("<span style=\"font-family:'Segoe Fluent Icons','Segoe MDL2 Assets'; color:%1\">%2</span>")
                        .arg(QColor::fromRgb(colour).name(), QString(QChar(glyph))));
    m_title->setText(title);
    m_message->setText(message);
    setAccessibleName(title);
    setAccessibleDescription(message);
    QFrame::show();
}

QPushButton* MessageStrip::addButton(const QString& text)
{
    auto* button = new QPushButton(text, this);
    m_buttons->addWidget(button);
    return button;
}

QString MessageStrip::title() const
{
    return m_title->text();
}

} // namespace jupiter

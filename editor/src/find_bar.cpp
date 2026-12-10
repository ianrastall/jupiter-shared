#include <jupiter/find_bar.hpp>

#include <jupiter/document_view_model.hpp>
#include <jupiter/source_editor.hpp>

#include <titania/icons.hpp>
#include <titania/theme.hpp>

#include <QCheckBox>
#include <QColor>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QToolButton>

namespace jupiter {

namespace {

// Segoe Fluent Icons glyphs.
constexpr char16_t chevronUp = 0xE70E;
constexpr char16_t chevronDown = 0xE70D;
constexpr char16_t closeGlyph = 0xE711;

// Escapes the regex crate's special characters, so selected text seeds a regular expression literally.
QString escapePattern(const QString& text)
{
    static const QString special = QStringLiteral("\\.+*?()|[]{}^$#&-~");
    QString out;
    out.reserve(text.size() * 2);
    for (const QChar c : text) {
        if (special.contains(c))
            out += QLatin1Char('\\');
        out += c;
    }
    return out;
}

QToolButton* iconButton(QWidget* parent, char16_t glyph, const QString& tip)
{
    auto* button = new QToolButton(parent);
    button->setAutoRaise(true);
    button->setIcon(titania::fluentIcon(glyph));
    button->setToolTip(tip);
    button->setAccessibleName(tip);
    return button;
}

} // namespace

FindBar::FindBar(QWidget* parent) : QWidget(parent)
{
    auto* grid = new QGridLayout(this);
    grid->setContentsMargins(12, 8, 12, 8);
    grid->setHorizontalSpacing(8);
    grid->setVerticalSpacing(8);

    m_find = new QLineEdit(this);
    m_find->setPlaceholderText(tr("Find"));
    m_find->setAccessibleName(tr("Find"));
    m_find->setClearButtonEnabled(true);
    grid->addWidget(m_find, 0, 0);

    auto* options = new QHBoxLayout;
    options->setSpacing(16);
    m_matchCase = new QCheckBox(tr("Match &case"), this);
    m_wholeWord = new QCheckBox(tr("&Whole word"), this);
    m_regex = new QCheckBox(tr("Regular e&xpression"), this);
    m_regex->setToolTip(tr("Rust regular expression syntax. $1 or ${name} in the replacement inserts a group."));
    options->addWidget(m_matchCase);
    options->addWidget(m_wholeWord);
    options->addWidget(m_regex);
    grid->addLayout(options, 0, 1);

    m_count = new QLabel(this);
    m_count->setTextFormat(Qt::RichText);
    m_count->setMinimumWidth(m_count->fontMetrics().horizontalAdvance(QStringLiteral("000,000 of 000,000")));
    grid->addWidget(m_count, 0, 2);

    auto* buttons = new QHBoxLayout;
    buttons->setSpacing(4);
    m_previous = iconButton(this, chevronUp, tr("Previous match (Shift+F3)"));
    m_next = iconButton(this, chevronDown, tr("Next match (F3)"));
    QToolButton* closeButton = iconButton(this, closeGlyph, tr("Close (Esc)"));
    buttons->addWidget(m_previous);
    buttons->addWidget(m_next);
    buttons->addWidget(closeButton);
    grid->addLayout(buttons, 0, 3);

    m_replaceRow = new QWidget(this);
    auto* replaceRow = new QHBoxLayout(m_replaceRow);
    replaceRow->setContentsMargins(0, 0, 0, 0);
    replaceRow->setSpacing(8);
    m_replace = new QLineEdit(m_replaceRow);
    m_replace->setPlaceholderText(tr("Replace with"));
    m_replace->setAccessibleName(tr("Replace with"));
    m_replaceOne = new QPushButton(tr("&Replace"), m_replaceRow);
    m_replaceAll = new QPushButton(tr("Replace &all"), m_replaceRow);
    replaceRow->addWidget(m_replace, 1);
    replaceRow->addWidget(m_replaceOne);
    replaceRow->addWidget(m_replaceAll);
    grid->addWidget(m_replaceRow, 1, 0, 1, 2);
    grid->setColumnStretch(0, 1);

    connect(m_find, &QLineEdit::textEdited, this, &FindBar::queryEdited);
    for (QCheckBox* box : {m_matchCase, m_wholeWord, m_regex})
        connect(box, &QCheckBox::toggled, this, &FindBar::queryEdited);
    connect(m_find, &QLineEdit::returnPressed, this,
            [this] { step(!(QGuiApplication::keyboardModifiers() & Qt::ShiftModifier)); });
    connect(m_replace, &QLineEdit::returnPressed, this, &FindBar::replaceOne);
    connect(m_previous, &QToolButton::clicked, this, &FindBar::findPrevious);
    connect(m_next, &QToolButton::clicked, this, &FindBar::findNext);
    connect(closeButton, &QToolButton::clicked, this, &FindBar::close);
    connect(m_replaceOne, &QPushButton::clicked, this, &FindBar::replaceOne);
    connect(m_replaceAll, &QPushButton::clicked, this, &FindBar::replaceAll);

    hide();
}

core::Query FindBar::query() const
{
    const QByteArray pattern = m_find->text().toUtf8();
    return {std::string(pattern.constData(), static_cast<std::size_t>(pattern.size())), m_regex->isChecked(),
            m_matchCase->isChecked(), m_wholeWord->isChecked()};
}

QString FindBar::countText() const
{
    return m_countText;
}

void FindBar::setEditor(SourceEditor* editor)
{
    for (const auto& c : std::as_const(m_connections))
        disconnect(c);
    m_connections.clear();
    // The previous document keeps no marks once it is no longer shown with the bar.
    if (m_document && m_document != (editor ? editor->document() : nullptr))
        m_document->clearSearch();

    m_editor = editor;
    m_document = editor ? editor->document() : nullptr;
    m_pending = Pending::None;
    setEnabled(m_document != nullptr);
    if (m_document) {
        m_connections << connect(m_document, &DocumentViewModel::searchChanged, this, &FindBar::onSearchChanged)
                      << connect(m_document, &DocumentViewModel::replacedAll, this, [this](int count) {
                             const QString n = QLocale().toString(count);
                             emit message(count == 0   ? tr("No matches to replace")
                                          : count == 1 ? tr("Replaced 1 match")
                                                       : tr("Replaced %1 matches").arg(n));
                         });
        m_connections << connect(m_editor, &SourceEditor::selectionChanged, this, &FindBar::updateCount)
                      << connect(m_editor, &SourceEditor::caretMoved, this, &FindBar::updateCount);
        if (isVisible())
            apply();
    }
    updateCount();
}

void FindBar::showFind()
{
    open(false);
}

void FindBar::showReplace()
{
    open(true);
}

void FindBar::open(bool replace)
{
    if (!m_editor)
        return;
    const QString selected = m_editor->selectedLine();
    if (!selected.isEmpty())
        m_find->setText(m_regex->isChecked() ? escapePattern(selected) : selected);
    m_anchor = m_editor->selection().start;
    m_replaceRow->setVisible(replace);
    show();
    m_find->setFocus();
    m_find->selectAll();
    m_pending = Pending::None;
    apply();
    updateCount();
}

void FindBar::close()
{
    hide();
    m_pending = Pending::None;
    if (m_document)
        m_document->clearSearch();
    if (m_editor)
        m_editor->setFocus();
}

void FindBar::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Escape) {
        close();
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

void FindBar::queryEdited()
{
    if (!m_editor)
        return;
    m_pending = Pending::First;
    apply();
    updateCount();
}

void FindBar::apply()
{
    if (m_document)
        m_document->setSearch(query());
}

void FindBar::onSearchChanged()
{
    if (!m_document || !m_document->isSearchCurrent() || m_document->searchQuery() != query())
        return;
    const Pending pending = std::exchange(m_pending, Pending::None);
    if (m_editor && m_document->searchError().isEmpty()) {
        switch (pending) {
        case Pending::First:
            m_editor->selectMatchFrom(m_anchor);
            break;
        case Pending::Next:
            step(true);
            break;
        case Pending::Previous:
            step(false);
            break;
        case Pending::None:
            break;
        }
    }
    updateCount();
}

void FindBar::findNext()
{
    step(true);
}

void FindBar::findPrevious()
{
    step(false);
}

void FindBar::step(bool forward)
{
    if (!m_editor || !m_document)
        return;
    if (m_find->text().isEmpty()) {
        showFind();
        return;
    }
    if (m_document->searchQuery() != query())
        apply();
    if (!m_document->isSearchCurrent()) {
        m_pending = forward ? Pending::Next : Pending::Previous;
        m_document->refreshSearch();
        return;
    }
    if (!m_document->searchError().isEmpty()) {
        emit message(m_document->searchError());
        return;
    }
    bool wrapped = false;
    if (m_editor->selectMatch(forward, &wrapped) < 0)
        emit message(tr("No results for \"%1\"").arg(m_find->text()));
    else if (wrapped)
        emit message(forward ? tr("Continued from the start") : tr("Continued from the end"));
    updateCount();
}

void FindBar::replaceOne()
{
    if (!m_editor || !m_document || m_find->text().isEmpty())
        return;
    if (m_document->searchQuery() != query())
        apply();
    const core::Range selected = m_editor->selection();
    // The document checks that the selection is still a whole match; otherwise find one first.
    if (selected.start != selected.end &&
        m_document->replaceMatch(query(), m_replace->text(), selected.start, selected.end)) {
        m_pending = Pending::Next;
        m_document->refreshSearch();
        return;
    }
    step(true);
}

void FindBar::replaceAll()
{
    if (!m_document || m_find->text().isEmpty())
        return;
    m_document->replaceAll(query(), m_replace->text());
}

void FindBar::updateCount()
{
    QString text;
    QString tip;
    bool invalid = false;
    if (m_document && !m_find->text().isEmpty() && m_document->searchQuery() == query()) {
        const QString error = m_document->searchError();
        const auto& matches = m_document->searchMatches();
        if (!error.isEmpty()) {
            text = tr("Not a valid pattern");
            tip = error;
            invalid = true;
        } else if (matches.empty()) {
            if (m_document->isSearchCurrent())
                text = tr("No results");
        } else {
            const QLocale locale;
            QString total = locale.toString(static_cast<qulonglong>(matches.size()));
            if (m_document->searchTruncated())
                total += QLatin1Char('+');
            const int index = m_document->isSearchCurrent() && m_editor ? m_editor->currentMatchIndex() : -1;
            if (index >= 0)
                text = tr("%1 of %2").arg(locale.toString(index + 1), total);
            else
                text = matches.size() == 1 ? tr("1 result") : tr("%1 results").arg(total);
        }
    }
    m_countText = text;
    // Field errors are captions in the error colour (style §7).
    m_count->setText(invalid ? QStringLiteral("<span style=\"color:%1\">%2</span>")
                                   .arg(QColor::fromRgb(titania::colors::error).name(), text.toHtmlEscaped())
                             : text.toHtmlEscaped());
    m_count->setToolTip(tip);
    m_find->setToolTip(tip);
}

} // namespace jupiter

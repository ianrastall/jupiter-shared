#include <jupiter/source_editor.hpp>

#include <jupiter/document_view_model.hpp>

#include <QAction>
#include <QApplication>
#include <QContextMenuEvent>
#include <QFocusEvent>
#include <QFontDatabase>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QKeySequence>
#include <QMenu>
#include <QMouseEvent>
#include <QPalette>

#include <algorithm>
#include <string>

namespace jupiter {

namespace {

// Scintilla's colour forms: BGR for styles, RGBA for elements.
sptr_t styleColour(const QColor& c)
{
    return c.red() | (c.green() << 8) | (c.blue() << 16);
}

sptr_t elementColour(const QColor& c)
{
    return styleColour(c) | (static_cast<sptr_t>(c.alpha()) << 24);
}

constexpr int modificationMask = SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT;

// The first indicator Scintilla leaves to containers; marks search matches.
constexpr int searchIndicator = INDICATOR_CONTAINER;

// Folds `next` into `last` when together they are one replacement. Covers typing over a selection
// (delete, then insert at the same place) and input-method composition, where Scintilla inserts
// the composing text, removes it, and inserts the next state or the result.
bool merge(core::Edit& last, const core::Edit& next)
{
    if (next.start == last.start && next.removed == last.inserted.size()) {
        last.inserted = next.inserted;
        return true;
    }
    if (next.removed == 0 && next.start == last.start + last.inserted.size()) {
        last.inserted += next.inserted;
        return true;
    }
    return false;
}

} // namespace

SourceEditor::SourceEditor(QWidget* parent) : ScintillaEditBase(parent)
{
    send(SCI_SETCODEPAGE, SC_CP_UTF8);
    send(SCI_SETMODEVENTMASK, modificationMask);
    // Undo and redo belong to the session. Scintilla still collects its own history, because it
    // removes input-method composition text through it, but the history is emptied after every
    // reported action and nothing ever undoes through it.
    for (const int key : {'Z' + (SCMOD_CTRL << 16), 'Y' + (SCMOD_CTRL << 16), 'Z' + ((SCMOD_CTRL | SCMOD_SHIFT) << 16),
                          SCK_BACK + (SCMOD_ALT << 16), SCK_BACK + ((SCMOD_ALT | SCMOD_SHIFT) << 16)})
        send(SCI_CLEARCMDKEY, static_cast<uptr_t>(key));
    send(SCI_USEPOPUP, SC_POPUP_NEVER);
    send(SCI_SETMULTIPLESELECTION, 1);
    send(SCI_SETADDITIONALSELECTIONTYPING, 1);
    send(SCI_SETMULTIPASTE, SC_MULTIPASTE_EACH);
    send(SCI_SETTABWIDTH, 4);
    send(SCI_SETSCROLLWIDTH, 1);
    send(SCI_SETSCROLLWIDTHTRACKING, 1);
    send(SCI_SETMARGINWIDTHN, 1, 0);
    send(SCI_SETMARGINLEFT, 0, 4);
    send(SCI_SETREADONLY, 1);

    connect(this, &ScintillaEditBase::modified, this,
            [this](Scintilla::ModificationFlags type, Scintilla::Position position, Scintilla::Position length,
                   Scintilla::Position, const QByteArray& text, Scintilla::Position, Scintilla::FoldLevel,
                   Scintilla::FoldLevel) { onModified(type, position, length, text); });
    connect(this, &ScintillaEditBase::updateUi, this, &SourceEditor::onUpdateUi);
    connect(this, &ScintillaEditBase::linesAdded, this, &SourceEditor::updateLineNumberWidth);
    connect(this, &ScintillaEditBase::zoom, this, [this] {
        m_lineDigits = 0;
        updateLineNumberWidth();
    });
    send(SCI_INDICSETSTYLE, searchIndicator, INDIC_ROUNDBOX);
    send(SCI_INDICSETUNDER, searchIndicator, 1);
    send(SCI_INDICSETALPHA, searchIndicator, 90);
    send(SCI_INDICSETOUTLINEALPHA, searchIndicator, 220);
    applyLook();
}

SourceEditor::~SourceEditor() = default;

void SourceEditor::setDocument(DocumentViewModel* document)
{
    flushPending();
    for (const auto& c : std::as_const(m_connections))
        disconnect(c);
    m_connections.clear();
    m_document = document;

    if (!document) {
        m_applying = true;
        send(SCI_SETREADONLY, 0);
        send(SCI_CLEARALL);
        send(SCI_EMPTYUNDOBUFFER);
        send(SCI_SETREADONLY, 1);
        m_applying = false;
        return;
    }
    m_connections << connect(document, &DocumentViewModel::reset, this, &SourceEditor::loadText)
                  << connect(document, &DocumentViewModel::desynchronized, this, &SourceEditor::loadText)
                  << connect(document, &DocumentViewModel::editsReady, this, &SourceEditor::applyEdits)
                  << connect(document, &DocumentViewModel::lineEndingsChanged, this, &SourceEditor::updateNewLine)
                  << connect(document, &DocumentViewModel::searchChanged, this, &SourceEditor::updateSearchMarks);
    send(SCI_SETREADONLY, 0);
    loadText();
}

QByteArray SourceEditor::editorText() const
{
    const auto length = static_cast<qsizetype>(send(SCI_GETLENGTH));
    const auto* characters = reinterpret_cast<const char*>(send(SCI_GETCHARACTERPOINTER));
    return length > 0 ? QByteArray(characters, length) : QByteArray();
}

bool SourceEditor::hasSelection() const
{
    return send(SCI_GETSELECTIONEMPTY) == 0;
}

core::Range SourceEditor::selection() const
{
    return {static_cast<std::size_t>(send(SCI_GETSELECTIONSTART)), static_cast<std::size_t>(send(SCI_GETSELECTIONEND))};
}

QString SourceEditor::selectedLine() const
{
    const core::Range range = selection();
    if (range.start == range.end || send(SCI_LINEFROMPOSITION, range.start) != send(SCI_LINEFROMPOSITION, range.end))
        return {};
    const auto* characters = reinterpret_cast<const char*>(send(SCI_GETRANGEPOINTER, range.start,
                                                                 static_cast<sptr_t>(range.end - range.start)));
    return QString::fromUtf8(characters, static_cast<qsizetype>(range.end - range.start));
}

int SourceEditor::lineCount() const
{
    return static_cast<int>(send(SCI_GETLINECOUNT));
}

void SourceEditor::setContextActions(const QList<QAction*>& actions)
{
    m_contextActions = actions;
}

// ---- Reporting user edits ---------------------------------------------------------------------

void SourceEditor::onModified(Scintilla::ModificationFlags type, Scintilla::Position position,
                              Scintilla::Position length, const QByteArray& text)
{
    if (m_applying || !m_document)
        return;
    const auto flags = static_cast<int>(type);
    core::Edit edit{static_cast<std::size_t>(position), 0, {}};
    if (flags & SC_MOD_INSERTTEXT)
        edit.inserted.assign(text.constData(), static_cast<std::size_t>(text.size()));
    else if (flags & SC_MOD_DELETETEXT)
        edit.removed = static_cast<std::size_t>(length);
    else
        return;
    if (m_pending.empty() || !merge(m_pending.back(), edit))
        m_pending.push_back(std::move(edit));
    // Normally the event that made the edit reports it as it returns (event, viewportEvent); this
    // catches an edit made anywhere else.
    if (m_pending.size() == 1)
        QMetaObject::invokeMethod(this, &SourceEditor::flushPending, Qt::QueuedConnection);
}

void SourceEditor::flushPending()
{
    // A composition is reported once, as its result.
    if (m_composing)
        return;
    if (!m_pending.empty() && m_document) {
        std::vector<core::Edit> edits;
        edits.swap(m_pending);
        std::erase_if(edits, [](const core::Edit& e) { return e.removed == 0 && e.inserted.empty(); });
        m_document->applyUserEdits(edits);
    }
    m_pending.clear();
    send(SCI_EMPTYUNDOBUFFER);
}

bool SourceEditor::event(QEvent* event)
{
    const bool result = ScintillaEditBase::event(event);
    if (event->type() == QEvent::InputMethod)
        m_composing = !static_cast<QInputMethodEvent*>(event)->preeditString().isEmpty();
    if (!m_pending.empty())
        flushPending();
    return result;
}

bool SourceEditor::viewportEvent(QEvent* event)
{
    // Mouse, drag-and-drop and context-menu events reach the editor through its viewport.
    const bool result = ScintillaEditBase::viewportEvent(event);
    if (!m_pending.empty())
        flushPending();
    return result;
}

void SourceEditor::keyPressEvent(QKeyEvent* event)
{
    if (event->matches(QKeySequence::Undo)) {
        undo();
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::Redo)) {
        redo();
        event->accept();
        return;
    }
    ScintillaEditBase::keyPressEvent(event);
}

void SourceEditor::mousePressEvent(QMouseEvent* event)
{
    if (m_document)
        m_document->breakTyping();
    ScintillaEditBase::mousePressEvent(event);
}

void SourceEditor::focusOutEvent(QFocusEvent* event)
{
    flushPending();
    if (m_document)
        m_document->breakTyping();
    ScintillaEditBase::focusOutEvent(event);
}

// ---- Applying the session's edits ------------------------------------------------------------

void SourceEditor::loadText()
{
    m_pending.clear();
    m_composing = false;
    if (!m_document)
        return;
    const QByteArray text = m_document->text();
    m_applying = true;
    // No modification notices for the whole text: nobody needs them, and each would copy it.
    send(SCI_SETMODEVENTMASK, 0);
    send(SCI_CLEARALL);
    send(SCI_ALLOCATE, static_cast<uptr_t>(text.size()) + 1);
    send(SCI_APPENDTEXT, static_cast<uptr_t>(text.size()), reinterpret_cast<sptr_t>(text.constData()));
    send(SCI_SETMODEVENTMASK, modificationMask);
    send(SCI_EMPTYUNDOBUFFER);
    send(SCI_GOTOPOS, 0);
    m_applying = false;
    updateNewLine();
    updateLineNumberWidth();
    updateSearchMarks();
    onUpdateUi(Scintilla::Update::Selection);
}

void SourceEditor::applyEdits(const std::vector<core::Edit>& edits, bool moveCaret)
{
    if (!m_pending.empty()) {
        // An action of the user's not yet reported would land in the wrong place. The session is
        // authoritative; show its text. Not expected: every event reports its edits as it returns.
        m_composing = false;
        loadText();
        return;
    }
    m_applying = true;
    std::size_t caret = 0;
    for (const core::Edit& e : edits) {
        send(SCI_SETTARGETRANGE, e.start, static_cast<sptr_t>(e.start + e.removed));
        send(SCI_REPLACETARGET, e.inserted.size(), reinterpret_cast<sptr_t>(e.inserted.data()));
        caret = e.start + e.inserted.size();
    }
    send(SCI_EMPTYUNDOBUFFER);
    m_applying = false;
    if (!edits.empty() && moveCaret)
        send(SCI_GOTOPOS, caret);
}

// ---- Search ----------------------------------------------------------------------------------

void SourceEditor::updateSearchMarks()
{
    // Marks of an older result have moved with the edits since; keep them until the new one.
    if (m_document && !m_document->searchQuery().pattern.empty() && !m_document->isSearchCurrent())
        return;
    send(SCI_SETINDICATORCURRENT, searchIndicator);
    send(SCI_INDICATORCLEARRANGE, 0, send(SCI_GETLENGTH));
    if (!m_document)
        return;
    for (const core::Range& m : m_document->searchMatches())
        send(SCI_INDICATORFILLRANGE, m.start, static_cast<sptr_t>(m.end - m.start));
}

void SourceEditor::showLine(std::size_t position)
{
    // A line off screen is brought to the middle, so what surrounds it shows too.
    const auto line = send(SCI_LINEFROMPOSITION, position);
    const auto visible = send(SCI_VISIBLEFROMDOCLINE, static_cast<uptr_t>(line));
    const auto first = send(SCI_GETFIRSTVISIBLELINE);
    const auto onScreen = send(SCI_LINESONSCREEN);
    if (visible < first || visible >= first + onScreen)
        send(SCI_SETFIRSTVISIBLELINE, static_cast<uptr_t>(std::max<sptr_t>(0, visible - onScreen / 2)));
}

void SourceEditor::select(const core::Range& range)
{
    flushPending();
    if (m_document)
        m_document->breakTyping();
    showLine(range.start);
    send(SCI_SETSEL, range.start, static_cast<sptr_t>(range.end));
    send(SCI_SCROLLRANGE, range.start, static_cast<sptr_t>(range.end));
}

int SourceEditor::selectMatch(bool forward, bool* wrapped)
{
    if (wrapped)
        *wrapped = false;
    if (!m_document || m_document->searchMatches().empty())
        return -1;
    const std::vector<core::Range>& matches = m_document->searchMatches();
    const core::Range current = selection();
    std::size_t index = 0;
    if (forward) {
        const auto next = std::ranges::lower_bound(matches, current.end, {}, &core::Range::start);
        const bool wrap = next == matches.end();
        index = wrap ? 0 : static_cast<std::size_t>(next - matches.begin());
        if (wrapped)
            *wrapped = wrap;
    } else {
        // The first match ending after the selection's start; the one before it is the previous.
        const auto after = std::ranges::upper_bound(matches, current.start, {}, &core::Range::end);
        const bool wrap = after == matches.begin();
        index = wrap ? matches.size() - 1 : static_cast<std::size_t>(after - matches.begin()) - 1;
        if (wrapped)
            *wrapped = wrap;
    }
    select(matches[index]);
    return static_cast<int>(index);
}

int SourceEditor::selectMatchFrom(std::size_t position)
{
    if (!m_document || m_document->searchMatches().empty())
        return -1;
    const std::vector<core::Range>& matches = m_document->searchMatches();
    const auto next = std::ranges::lower_bound(matches, position, {}, &core::Range::start);
    const std::size_t index = next == matches.end() ? 0 : static_cast<std::size_t>(next - matches.begin());
    select(matches[index]);
    return static_cast<int>(index);
}

int SourceEditor::currentMatchIndex() const
{
    if (!m_document)
        return -1;
    const std::vector<core::Range>& matches = m_document->searchMatches();
    const core::Range current = selection();
    const auto found = std::ranges::lower_bound(matches, current.start, {}, &core::Range::start);
    return found != matches.end() && *found == current ? static_cast<int>(found - matches.begin()) : -1;
}

void SourceEditor::goToLine(int line)
{
    const auto count = send(SCI_GETLINECOUNT);
    const auto target = std::clamp<sptr_t>(line - 1, 0, count - 1);
    const auto position = send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(target));
    flushPending();
    if (m_document)
        m_document->breakTyping();
    showLine(static_cast<std::size_t>(position));
    send(SCI_GOTOPOS, static_cast<uptr_t>(position));
}

void SourceEditor::setWordWrap(bool wrap)
{
    send(SCI_SETWRAPMODE, wrap ? SC_WRAP_WORD : SC_WRAP_NONE);
}

bool SourceEditor::wordWrap() const
{
    return send(SCI_GETWRAPMODE) != SC_WRAP_NONE;
}

void SourceEditor::setZoomLevel(int level)
{
    send(SCI_SETZOOM, static_cast<uptr_t>(std::clamp(level, -10, 20)));
}

int SourceEditor::zoomLevel() const
{
    return static_cast<int>(send(SCI_GETZOOM));
}

// ---- Commands ---------------------------------------------------------------------------------

void SourceEditor::undo()
{
    flushPending();
    if (m_document)
        m_document->undo();
}

void SourceEditor::redo()
{
    flushPending();
    if (m_document)
        m_document->redo();
}

void SourceEditor::cut()
{
    send(SCI_CUT);
    flushPending();
}

void SourceEditor::copy()
{
    send(SCI_COPY);
}

void SourceEditor::paste()
{
    send(SCI_PASTE);
    flushPending();
}

void SourceEditor::deleteSelection()
{
    send(SCI_CLEAR);
    flushPending();
}

void SourceEditor::selectAll()
{
    send(SCI_SELECTALL);
}

void SourceEditor::contextMenuEvent(QContextMenuEvent* event)
{
    // Right-clicking outside the selection moves the caret there, as the base widget does.
    const auto at = send(SCI_POSITIONFROMPOINT, static_cast<uptr_t>(event->pos().x()), event->pos().y());
    const auto start = send(SCI_GETSELECTIONSTART);
    const auto end = send(SCI_GETSELECTIONEND);
    if (at < start || at > end || start == end)
        send(SCI_GOTOPOS, static_cast<uptr_t>(at));

    QMenu menu(this);
    if (!m_contextActions.isEmpty()) {
        menu.addActions(m_contextActions);
    } else {
        const bool editable = m_document != nullptr;
        menu.addAction(tr("Undo"), this, &SourceEditor::undo)->setEnabled(editable && m_document->canUndo());
        menu.addAction(tr("Redo"), this, &SourceEditor::redo)->setEnabled(editable && m_document->canRedo());
        menu.addSeparator();
        menu.addAction(tr("Cut"), this, &SourceEditor::cut)->setEnabled(editable && hasSelection());
        menu.addAction(tr("Copy"), this, &SourceEditor::copy)->setEnabled(hasSelection());
        menu.addAction(tr("Paste"), this, &SourceEditor::paste)->setEnabled(editable && send(SCI_CANPASTE) != 0);
        menu.addAction(tr("Delete"), this, &SourceEditor::deleteSelection)->setEnabled(editable && hasSelection());
        menu.addSeparator();
        menu.addAction(tr("Select all"), this, &SourceEditor::selectAll);
    }
    menu.exec(event->globalPos());
    event->accept();
}

// ---- Presentation -----------------------------------------------------------------------------

int SourceEditor::caretLine() const
{
    return static_cast<int>(send(SCI_LINEFROMPOSITION, static_cast<uptr_t>(send(SCI_GETCURRENTPOS)))) + 1;
}

int SourceEditor::caretColumn() const
{
    const auto position = send(SCI_GETCURRENTPOS);
    const auto lineStart = send(SCI_POSITIONFROMLINE, static_cast<uptr_t>(send(SCI_LINEFROMPOSITION, static_cast<uptr_t>(position))));
    return static_cast<int>(send(SCI_COUNTCHARACTERS, static_cast<uptr_t>(lineStart), position)) + 1;
}

void SourceEditor::onUpdateUi(Scintilla::Update updated)
{
    // Scintilla reports these as it paints, so the status bar follows the screen.
    if (!(static_cast<int>(updated) & (SC_UPDATE_SELECTION | SC_UPDATE_CONTENT)))
        return;
    const int caretLine = this->caretLine();
    const int caretColumn = this->caretColumn();
    if (caretLine != m_caretLine || caretColumn != m_caretColumn) {
        m_caretLine = caretLine;
        m_caretColumn = caretColumn;
        emit caretMoved(caretLine, caretColumn);
    }
    const bool selected = hasSelection();
    if (selected != m_hadSelection) {
        m_hadSelection = selected;
        emit selectionChanged(selected);
    }
}

void SourceEditor::updateNewLine()
{
    if (!m_document)
        return;
    switch (m_document->newLine()) {
    case core::LineEnding::Lf:
        send(SCI_SETEOLMODE, SC_EOL_LF);
        break;
    case core::LineEnding::Cr:
        send(SCI_SETEOLMODE, SC_EOL_CR);
        break;
    case core::LineEnding::CrLf:
        send(SCI_SETEOLMODE, SC_EOL_CRLF);
        break;
    }
}

void SourceEditor::updateLineNumberWidth()
{
    int digits = 3;
    for (auto lines = send(SCI_GETLINECOUNT); lines >= 1000; lines /= 10)
        ++digits;
    if (digits == m_lineDigits)
        return;
    m_lineDigits = digits;
    const std::string sample(static_cast<std::size_t>(digits), '9');
    const auto width = send(SCI_TEXTWIDTH, STYLE_LINENUMBER, reinterpret_cast<sptr_t>(sample.c_str()));
    send(SCI_SETMARGINWIDTHN, 0, width + 12);
}

void SourceEditor::applyLook()
{
    const QPalette p = palette();
    // Fixed-width content uses Cascadia Mono, falling back to Consolas (style §3).
    const QString family = QFontDatabase::hasFamily(QStringLiteral("Cascadia Mono")) ? QStringLiteral("Cascadia Mono")
                                                                                       : QStringLiteral("Consolas");
    const QByteArray familyUtf8 = family.toUtf8();
    const double points = QApplication::font().pointSizeF() > 0 ? QApplication::font().pointSizeF() : 10.0;

    send(SCI_STYLESETFONT, STYLE_DEFAULT, reinterpret_cast<sptr_t>(familyUtf8.constData()));
    send(SCI_STYLESETSIZEFRACTIONAL, STYLE_DEFAULT, static_cast<sptr_t>(points * SC_FONT_SIZE_MULTIPLIER));
    send(SCI_STYLESETFORE, STYLE_DEFAULT, styleColour(p.color(QPalette::Text)));
    send(SCI_STYLESETBACK, STYLE_DEFAULT, styleColour(p.color(QPalette::Base)));
    // The font is fixed-width: Scintilla then places ASCII text arithmetically instead of measuring
    // it, which keeps typing in a line of megabytes as fast as in a short one.
    send(SCI_STYLESETCHECKMONOSPACED, STYLE_DEFAULT, 1);
    send(SCI_STYLECLEARALL);
    send(SCI_STYLESETFORE, STYLE_LINENUMBER, styleColour(p.color(QPalette::PlaceholderText)));
    send(SCI_STYLESETBACK, STYLE_LINENUMBER, styleColour(p.color(QPalette::Window)));

    send(SCI_SETELEMENTCOLOUR, SC_ELEMENT_CARET, elementColour(p.color(QPalette::Text)));
    send(SCI_SETELEMENTCOLOUR, SC_ELEMENT_CARET_ADDITIONAL, elementColour(p.color(QPalette::PlaceholderText)));
    send(SCI_SETELEMENTCOLOUR, SC_ELEMENT_CARET_LINE_BACK, elementColour(p.color(QPalette::AlternateBase)));
    for (const int element : {SC_ELEMENT_SELECTION_BACK, SC_ELEMENT_SELECTION_ADDITIONAL_BACK})
        send(SCI_SETELEMENTCOLOUR, static_cast<uptr_t>(element), elementColour(p.color(QPalette::Highlight)));
    for (const int element : {SC_ELEMENT_SELECTION_TEXT, SC_ELEMENT_SELECTION_ADDITIONAL_TEXT})
        send(SCI_SETELEMENTCOLOUR, static_cast<uptr_t>(element), elementColour(p.color(QPalette::HighlightedText)));
    for (const int element : {SC_ELEMENT_SELECTION_INACTIVE_BACK, SC_ELEMENT_SELECTION_INACTIVE_ADDITIONAL_BACK,
                              SC_ELEMENT_SELECTION_SECONDARY_BACK})
        send(SCI_SETELEMENTCOLOUR, static_cast<uptr_t>(element), elementColour(p.color(QPalette::Button)));
    send(SCI_SETELEMENTCOLOUR, SC_ELEMENT_WHITE_SPACE, elementColour(p.color(QPalette::PlaceholderText)));
    send(SCI_INDICSETFORE, searchIndicator, styleColour(p.color(QPalette::Highlight)));

    m_lineDigits = 0;
    updateLineNumberWidth();
}

void SourceEditor::changeEvent(QEvent* event)
{
    ScintillaEditBase::changeEvent(event);
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::FontChange ||
        event->type() == QEvent::ApplicationFontChange)
        applyLook();
}

} // namespace jupiter

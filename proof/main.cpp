// The editor proof (plan §4.2): SourceEditor in a plain window, for the checks only a person can
// make: input methods, Narrator and NVDA, 150% and mixed DPI, long lines. Pass a file to open it.

#include <jupiter/document_view_model.hpp>
#include <jupiter/source_editor.hpp>

#include <titania/application.hpp>

#include <QAction>
#include <QApplication>
#include <QCommandLineParser>
#include <QFileDialog>
#include <QLabel>
#include <QMainWindow>
#include <QMenuBar>
#include <QMessageBox>
#include <QStatusBar>
#include <QTimer>

namespace {

class ProofWindow final : public QMainWindow {
public:
    ProofWindow()
    {
        m_editor = new jupiter::SourceEditor(this);
        m_editor->setDocument(&m_document);
        setCentralWidget(m_editor);
        resize(1280, 800);

        auto* caret = new QLabel(this);
        auto* encoding = new QLabel(m_document.encodingLabel(), this);
        auto* endings = new QLabel(m_document.lineEndingsLabel(), this);
        statusBar()->addWidget(new QLabel(this), 1);
        statusBar()->addPermanentWidget(caret);
        statusBar()->addPermanentWidget(encoding);
        statusBar()->addPermanentWidget(endings);
        connect(m_editor, &jupiter::SourceEditor::caretMoved, caret,
                [caret](int line, int column) { caret->setText(tr("Ln %1, Col %2").arg(line).arg(column)); });
        connect(&m_document, &jupiter::DocumentViewModel::encodingChanged, encoding,
                [this, encoding] { encoding->setText(m_document.encodingLabel()); });
        connect(&m_document, &jupiter::DocumentViewModel::lineEndingsChanged, endings,
                [this, endings] { endings->setText(m_document.lineEndingsLabel()); });
        connect(&m_document, &jupiter::DocumentViewModel::pathChanged, this, &ProofWindow::updateTitle);
        connect(&m_document, &jupiter::DocumentViewModel::dirtyChanged, this, &ProofWindow::updateTitle);
        connect(&m_document, &jupiter::DocumentViewModel::saved, this,
                [this] { statusBar()->showMessage(tr("Saved %1").arg(m_document.displayName()), 4000); });
        connect(&m_document, &jupiter::DocumentViewModel::failed, this,
                [this](const QString& title, const QString& message) { QMessageBox::warning(this, title, message); });

        QMenu* file = menuBar()->addMenu(tr("&File"));
        file->addAction(tr("&Open…"), QKeySequence::Open, this, [this] {
            const QString path = QFileDialog::getOpenFileName(this, tr("Open"));
            if (!path.isEmpty())
                m_document.open(path);
        });
        file->addSeparator();
        file->addAction(tr("&Save"), QKeySequence::Save, this, [this] {
            if (m_document.path().isEmpty())
                saveAs();
            else
                m_document.save();
        });
        file->addAction(tr("Save &as…"), QKeySequence::SaveAs, this, &ProofWindow::saveAs);
        file->addSeparator();
        file->addAction(tr("E&xit"), this, &QWidget::close);

        QMenu* edit = menuBar()->addMenu(tr("&Edit"));
        QAction* undo = edit->addAction(tr("&Undo"), QKeySequence::Undo, m_editor, &jupiter::SourceEditor::undo);
        QAction* redo = edit->addAction(tr("&Redo"), QKeySequence::Redo, m_editor, &jupiter::SourceEditor::redo);
        undo->setEnabled(false);
        redo->setEnabled(false);
        connect(&m_document, &jupiter::DocumentViewModel::canUndoChanged, undo, &QAction::setEnabled);
        connect(&m_document, &jupiter::DocumentViewModel::canRedoChanged, redo, &QAction::setEnabled);
        edit->addSeparator();
        edit->addAction(tr("Cu&t"), QKeySequence::Cut, m_editor, &jupiter::SourceEditor::cut);
        edit->addAction(tr("&Copy"), QKeySequence::Copy, m_editor, &jupiter::SourceEditor::copy);
        edit->addAction(tr("&Paste"), QKeySequence::Paste, m_editor, &jupiter::SourceEditor::paste);
        edit->addAction(tr("&Delete"), m_editor, &jupiter::SourceEditor::deleteSelection);
        edit->addSeparator();
        edit->addAction(tr("Select &all"), QKeySequence::SelectAll, m_editor, &jupiter::SourceEditor::selectAll);
        m_editor->setContextActions(edit->actions());

        updateTitle();
    }

    void open(const QString& path) { m_document.open(path); }

    [[nodiscard]] bool smokeTest() const { return m_editor->document() == &m_document && menuBar()->actions().size() == 2; }

private:
    void saveAs()
    {
        const QString path = QFileDialog::getSaveFileName(this, tr("Save as"), m_document.path());
        if (!path.isEmpty())
            m_document.saveAs(path);
    }

    void updateTitle()
    {
        setWindowTitle(QStringLiteral("%1%2 - %3")
                           .arg(m_document.displayName(), m_document.isDirty() ? QStringLiteral(" *") : QString(),
                                titania::identity().name));
    }

    jupiter::DocumentViewModel m_document;
    jupiter::SourceEditor* m_editor = nullptr;
};

} // namespace

int main(int argc, char* argv[])
{
    const titania::AppIdentity identity{
        QStringLiteral("Jupiter editor proof"),
        QStringLiteral("Titania.JupiterEditorProof"),
        QStringLiteral(JUPITER_SHARED_VERSION),
        QStringLiteral("MIT"),
    };
    titania::prepareProcess(identity);
    QApplication app(argc, argv);
    titania::initialize(app, identity);

    QCommandLineParser arguments;
    arguments.addHelpOption();
    QCommandLineOption smokeTest(QStringLiteral("smoke-test"));
    smokeTest.setFlags(QCommandLineOption::HiddenFromHelp);
    arguments.addOption(smokeTest);
    arguments.addPositionalArgument(QStringLiteral("file"), QStringLiteral("A file to open."));
    arguments.process(app);

    ProofWindow window;
    window.show();
    if (!arguments.positionalArguments().isEmpty())
        window.open(arguments.positionalArguments().constFirst());
    if (arguments.isSet(smokeTest))
        QTimer::singleShot(0, &app, [&] { app.exit(window.smokeTest() ? 0 : 1); });
    return app.exec();
}

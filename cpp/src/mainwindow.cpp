#include "mainwindow.h"

#include "assets.h"
#include "page.h"
#include "settings.h"
#include "renderer.h"
#include "titles.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonDocument>
#include <QFileInfo>
#include <QCheckBox>
#include <QClipboard>
#include <QFileSystemWatcher>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QKeySequence>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSize>
#include <QSizePolicy>
#include <QSet>
#include <QTextBrowser>
#include <QToolBar>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QWebEngineContextMenuRequest>
#include <QWebEnginePage>
#include <QWebEngineSettings>
#include <QWebEngineView>

namespace {
// Shown when no document is open. The ports are ordinary single-window apps and
// can be launched with no file, which the SwiftUI original never could - it was
// document-based, so macOS put up the open panel instead. See shared/spec.
constexpr auto kEmptyStateBody =
    "<p style='opacity:.6;padding:1rem'>Open a Markdown file to view it.</p>";

#if defined(Q_OS_MACOS)
constexpr auto kRevealText = "Show in Finder";
#elif defined(Q_OS_WIN)
constexpr auto kRevealText = "Show in Explorer";
#else
constexpr auto kRevealText = "Show in File Manager";
#endif

// Toolbar glyphs, from the set shared with the other two ports so all three
// draw the same icons. They are stroke="currentColor", so they follow the
// palette and one set covers light and dark. See shared/icons/ICONS.md.
QIcon icon(const QString &name) {
    return QIcon(assets::iconsDir() + "/" + name + ".svg");
}
} // namespace

MainWindow::MainWindow() {
    setWindowTitle(titles::forDocument(QString(), titles::kDocumentOnly));
    resize(900, 720);

    m_watcher = new QFileSystemWatcher(this);
    connect(m_watcher, &QFileSystemWatcher::fileChanged, this, &MainWindow::onFileChanged);

    m_view = new QWebEngineView(this);
    // Our own context menu, not the webview's. Qt's is a browser's - Back,
    // Forward, Reload, Save Page As, View Source - and two of those fight the
    // app: its Back/Forward drive the webview's history rather than the
    // document history the toolbar's Back uses, and its Reload reloads the page
    // instead of going through the render pipeline, so it would miss a change
    // on disk. Leaving each platform's native menu in place would also give
    // three different menus across the three ports.
    m_view->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_view, &QWidget::customContextMenuRequested, this, &MainWindow::showContextMenu);
    m_page = new MarkdownPage(m_view);
    // Queued, NOT direct: openDocument fires from inside the page's
    // acceptNavigationRequest, and openPath calls setHtml. Re-entering
    // QtWebEngine's navigation machinery synchronously traps (SIGTRAP), so
    // defer the load until the current navigation callback has returned.
    connect(m_page, &MarkdownPage::openDocument, this,
            [this](const QString &p, const QString &frag) { openPath(p, true, frag); },
            Qt::QueuedConnection);
    m_view->setPage(m_page);
    // A same-document #fragment click never reaches acceptNavigationRequest -
    // Qt scrolls without asking - but it does change the page URL, so this is
    // what tells us an in-page move happened and Back now has somewhere to go.
    connect(m_page, &QWebEnginePage::urlChanged, this,
            [this](const QUrl &) { refreshBackState(); });
    // Honour a #fragment that arrived with a link to *another* document.
    // Same-document anchors are handled by the view itself (see page.cpp); this
    // is the cross-file case, which cannot act until the new page is rendered.
    // A re-render replaces the document, so the engine's find state goes with
    // it: the highlights vanish and the count goes stale. Auto-reload does this
    // on every save of the file being read, so an edit in another window would
    // silently drop your search. Re-running it here puts the highlights back
    // without being asked. It has to wait for the load - setHtml is
    // asynchronous, and searching before it lands searches the old document.
    connect(m_view, &QWebEngineView::loadFinished, this, [this](bool ok) {
        if (ok && m_findBar->isVisible() && !m_find->text().isEmpty())
            findText(false);
    });

    connect(m_view, &QWebEngineView::loadFinished, this, [this](bool ok) {
        // Only a SUCCESSFUL load consumes it. Refusing a link navigation makes
        // QtWebEngine emit loadFinished(false), and that arrives after the
        // queued openPath has already stored the fragment - so clearing it here
        // unconditionally threw the fragment away just before the document it
        // belonged to was rendered.
        if (!ok)
            return;
        const QString fragment = m_pendingFragment;
        m_pendingFragment.clear();
        if (fragment.isEmpty())
            return;
        // The fragment is arbitrary text from a document and is about to be
        // pasted into JavaScript source, so quote it as a JSON string.
        const QString target =
            QString::fromUtf8(QJsonDocument(QJsonArray{fragment}).toJson(QJsonDocument::Compact))
                .mid(1)
                .chopped(1);
        m_view->page()->runJavaScript("(document.getElementById(" + target +
                                      ") || document.getElementsByName(" + target +
                                      ")[0])?.scrollIntoView()");
    });
    // Assets are referenced by absolute file:// URLs from the doc-folder base;
    // allow local content to load them.
    m_view->settings()->setAttribute(QWebEngineSettings::LocalContentCanAccessFileUrls, true);
    setCentralWidget(m_view);

    buildUi();
}

void MainWindow::buildUi() {
    // One QAction per command, shared between the menu bar (filled out on
    // macOS, unlike a toolbar-only app) and the toolbar.
    auto make = [&](const QString &text, auto slot, const QKeySequence &sc = {}) {
        auto *a = new QAction(text, this);
        connect(a, &QAction::triggered, this, slot);
        if (!sc.isEmpty())
            a->setShortcut(sc);
        return a;
    };

    auto *openAct = make("Open…", &MainWindow::openDialog, QKeySequence::Open);
    m_reload = make("Reload", &MainWindow::reload, QKeySequence::Refresh);
    auto *pdfAct = make("Export as PDF…", &MainWindow::exportPdf, QKeySequence("Ctrl+Shift+E"));
    auto *revealAct = make(kRevealText, &MainWindow::reveal);
    auto *closeAct = make("Close", [this] { close(); }, QKeySequence::Close);

    // Reload the view automatically when the file changes on disk (on by
    // default). Matches the Swift app's File ▸ Auto-Reload on Change.
    auto *autoReloadAct = new QAction("Auto-Reload on Change", this);
    autoReloadAct->setCheckable(true);
    autoReloadAct->setChecked(m_autoReload);
    connect(autoReloadAct, &QAction::toggled, this, [this](bool on) { m_autoReload = on; });

    m_back = make("Back", &MainWindow::goBack, QKeySequence("Ctrl+["));
    m_back->setEnabled(false);
    auto *zoomInAct = make("Zoom In", [this] { zoom(+1); }, QKeySequence("Ctrl+="));
    auto *zoomOutAct = make("Zoom Out", [this] { zoom(-1); }, QKeySequence("Ctrl+-"));
    auto *zoomResetAct = make("Actual Size", &MainWindow::zoomReset, QKeySequence("Ctrl+0"));

    // Find shows the find bar (created below) and puts the caret in it.
    auto *findAct = make("Find…", &MainWindow::toggleFind, QKeySequence::Find);
    auto *findNextAct = make("Find Next", [this] { findText(false); }, QKeySequence::FindNext);
    auto *findPrevAct =
        make("Find Previous", [this] { findText(true); }, QKeySequence::FindPrevious);

    auto *helpAct = make("Marklens Help", &MainWindow::showHelp, QKeySequence::HelpContents);
    auto *aboutAct = make("About Marklens", &MainWindow::showAbout);
    aboutAct->setMenuRole(QAction::AboutRole); // → application menu on macOS

    // --- menu bar ---
    auto *fileMenu = menuBar()->addMenu("File");
    fileMenu->addAction(openAct);
    m_recentMenu = fileMenu->addMenu("Open Recent");
    rebuildRecentMenu();
    fileMenu->addAction(m_reload);
    fileMenu->addAction(autoReloadAct);
    fileMenu->addSeparator();
    fileMenu->addAction(pdfAct);
    fileMenu->addAction(revealAct);
    fileMenu->addSeparator();
    fileMenu->addAction(closeAct);

    auto *editMenu = menuBar()->addMenu("Edit");
    editMenu->addAction(findAct);
    editMenu->addAction(findNextAct);
    editMenu->addAction(findPrevAct);

    auto *viewMenu = menuBar()->addMenu("View");
    viewMenu->addAction(m_back);
    viewMenu->addSeparator();
    viewMenu->addAction(zoomInAct);
    viewMenu->addAction(zoomOutAct);
    viewMenu->addAction(zoomResetAct);

    auto *windowMenu = menuBar()->addMenu("Window");
    windowMenu->addAction(make("Minimize", &MainWindow::showMinimized, QKeySequence("Ctrl+M")));
    windowMenu->addAction(make("Zoom", &MainWindow::toggleZoom));

    auto *helpMenu = menuBar()->addMenu("Help");
    helpMenu->addAction(helpAct);
    helpMenu->addAction(aboutAct);

    // --- toolbar ---
    // Icons rather than labels, in the Swift app's order, pushed to the right
    // as its toolbar items are. The document name is not repeated here: Swift
    // shows it as the title bar's proxy icon, which Qt 6 cannot reproduce
    // (setUnifiedTitleAndToolBarOnMac is gone), and the window title already
    // carries it.
    //
    // Open is deliberately absent, as it is in the Swift toolbar - a document
    // app opens documents through File ▸ Open and the Open Recent menu.
    // Back is deliberately present, though that toolbar has none: Swift opens a
    // link in a new window, while all three ports here replace the document in
    // place and so need a way back. Its glyph is the one Swift uses for exactly
    // that button on iOS, where the same thing happens.
    m_toolBar = addToolBar("Main");
    auto *tb = m_toolBar;
    tb->setMovable(false);
    tb->setIconSize(QSize(18, 18));

    // Right-clicking the toolbar offers icon / text / icon and text, which is
    // what the macOS toolbar's own context menu offers. QMainWindow's default
    // menu there lists the toolbars to show and hide, which is no use when
    // neither of them is optional.
    tb->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(tb, &QWidget::customContextMenuRequested, this, &MainWindow::showToolBarMenu);

    // The document's name sits on the same row as the icons, with a menu
    // listing its path. On macOS that is what the title-bar proxy icon does;
    // Windows and Linux have no such thing, so it is drawn here instead and all
    // three platforms get the same affordance in the same place.
    m_pathMenu = new QMenu(this);
    connect(m_pathMenu, &QMenu::aboutToShow, this, &MainWindow::buildPathMenu);

    m_docButton = new QToolButton(this);
    m_docButton->setIcon(icon("document"));
    m_docButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_docButton->setAutoRaise(true);
    m_docButton->setPopupMode(QToolButton::InstantPopup);
    m_docButton->setMenu(m_pathMenu);
    m_docButton->setToolTip("Show the document's path");
    // The style's own menu arrow is drawn in the button's bottom-right corner,
    // where it collides with the filename's baseline, and it ignores any size
    // asked of it - next to a 13pt filename it reads as oversized. Hiding it
    // and putting a small triangle in the text instead gives a marker that is
    // set in the same font as the name, so it scales and recolours with it.
    m_docButton->setStyleSheet("QToolButton::menu-indicator { image: none; width: 0; }");
    tb->addWidget(m_docButton);

    auto *spacer = new QWidget(this);
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    tb->addWidget(spacer);

    m_back->setIcon(icon("back"));
    findAct->setIcon(icon("find"));
    zoomOutAct->setIcon(icon("zoom-out"));
    zoomInAct->setIcon(icon("zoom-in"));
    zoomResetAct->setIcon(icon("actual-size"));
    pdfAct->setIcon(icon("export"));
    revealAct->setIcon(icon("reveal"));
    m_reload->setIcon(icon("reload"));

    tb->addAction(m_back);
    tb->addAction(findAct);
    tb->addAction(zoomOutAct);
    tb->addAction(zoomInAct);
    tb->addAction(zoomResetAct);
    tb->addAction(pdfAct);
    tb->addAction(revealAct);
    tb->addAction(m_reload);

    // Restore the display mode chosen last time. Not remembered again here,
    // which would be writing back what was just read.
    setToolBarStyle(static_cast<Qt::ToolButtonStyle>(
                        settings::toolBarStyle(Qt::ToolButtonIconOnly)),
                    false);

    buildFindBar();

    render(); // nothing open yet, so this puts up the empty state
}

void MainWindow::showHelp() {
    auto *dlg = new QDialog(this);
    dlg->setWindowTitle("Marklens Help");
    dlg->resize(580, 620);
    dlg->setAttribute(Qt::WA_DeleteOnClose);

    auto *browser = new QTextBrowser(dlg);
    browser->setOpenExternalLinks(true);
    browser->setHtml(assets::helpHtml());

    auto *layout = new QVBoxLayout(dlg);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(browser);
    dlg->show(); // modeless, like the Swift help window
}

void MainWindow::showAbout() {
    // "0.1.0 (4)" - base version, then the build number, which is the git
    // commit count baked in at configure time. See CMakeLists.txt.
    const QString version = QStringLiteral(MARKLENS_BUILD).isEmpty()
                                ? QStringLiteral(MARKLENS_VERSION)
                                : QStringLiteral(MARKLENS_VERSION " (" MARKLENS_BUILD ")");
    QMessageBox::about(
        this, "About Marklens",
        QStringLiteral("<h3>Marklens</h3>"
                       "<p>A native Markdown viewer, C++/Qt port.</p>"
                       "<p>Version %1<br>Qt %2</p>"
                       "<p><a href='%3'>%3</a></p>"
                       "<p>One of three ports of the same viewer -- Python/PySide6, "
                       "C++/Qt and Rust/Tauri -- kept behaviourally identical by a "
                       "shared specification.</p>"
                       "<p>A reimplementation of <a href='%4'>Marklens</a> by "
                       "Donald Jackson.</p>"
                       "<p>Licensed under the MIT License.</p>")
            .arg(version, QStringLiteral(QT_VERSION_STR),
                 QStringLiteral("https://github.com/dwsdolce/marklens-ports"),
                 QStringLiteral("https://github.com/donald-jackson/marklens")));
}

// A document opened as a document gets an instance of its own, because there is
// no relationship between it and whatever is already open: replacing in place
// would put a file you never navigated to on the Back stack, and Back means
// "the page I came from".
//
// One document, one process - see shared/spec/SPEC.md.
void MainWindow::openDocumentRequest(const QString &path) {
    // Asking for the document already on screen means "show me that", not
    // "give me a second copy of it" - and Open Recent lists the current
    // document first, so this is the easiest of all of these to hit.
    if (QFileInfo(path).absoluteFilePath() == m_current) {
        show();
        raise();
        activateWindow();
        return;
    }
    // An empty window has nothing to displace, and leaving one behind while a
    // second instance starts is what no document application does.
    if (hasDocument() && startNewInstance(path))
        return;
    openPath(path);
    show();
    raise();
    activateWindow();
}

// False when there is nothing to start, which is a development build run from
// the build tree. Opening in place is then the only thing left.
bool MainWindow::startNewInstance(const QString &path) {
#if defined(Q_OS_MACOS)
    // -n is what overrides the single-instance rule; without it the open is
    // handed straight back to this process and nothing happens. Running the
    // executable inside the bundle directly would start a process the window
    // server does not treat as a second copy of the application.
    QDir bundle(QCoreApplication::applicationDirPath()); // <app>.app/Contents/MacOS
    if (!bundle.cdUp() || !bundle.cdUp() || !bundle.absolutePath().endsWith(".app"))
        return false;
    return QProcess::startDetached("/usr/bin/open",
                                   {"-n", "-a", bundle.absolutePath(), path});
#else
    // Windows and Linux have no single-instance rule to work around: their file
    // managers already start another process, and this is the same thing done
    // from inside the application.
    return QProcess::startDetached(QCoreApplication::applicationFilePath(), {path});
#endif
}

void MainWindow::openPath(const QString &path, bool recordHistory, const QString &fragment) {
    const QString resolved = QFileInfo(path).absoluteFilePath();
    m_pendingFragment = fragment;
    if (recordHistory && !m_current.isEmpty() && m_current != resolved) {
        m_history.append(m_current);
    }
    if (resolved != m_current)
        m_inPageDepth = 0; // new page, new (empty) in-page stack
    watch(resolved);
    m_current = resolved;
    m_page->setDocumentPath(resolved);
    addRecent(resolved);
    render();
    updateBackEnabled();
}

// --- recent files (persisted in the shared settings file) ------------------
//
// The spelling and de-duplication rules live in settings.cpp, where all three
// ports can agree on them; this file only decides when to read and write.

// Reopen the document last looked at, which is what the Swift app does and
// what the recent list is already there to remember. The list outlives the
// files in it - renamed, deleted, on a volume that is not mounted - so it is
// walked until something opens rather than trusting the first entry.
bool MainWindow::openMostRecent() {
    for (const QString &path : settings::recentFiles()) {
        if (QFileInfo::exists(path)) {
            openPath(path);
            return true;
        }
    }
    return false;
}

void MainWindow::addRecent(const QString &path) {
    settings::addRecent(path);
    rebuildRecentMenu();
}

void MainWindow::rebuildRecentMenu() {
    m_recentMenu->clear();
    const QStringList recent = settings::recentFiles();
    if (recent.isEmpty()) {
        m_recentMenu->addAction("No Recent Documents")->setEnabled(false);
        return;
    }
    for (const QString &path : recent) {
        QAction *a = m_recentMenu->addAction(QFileInfo(path).fileName());
        a->setToolTip(path);
        connect(a, &QAction::triggered, this, [this, path] { openDocumentRequest(path); });
    }
    m_recentMenu->addSeparator();
    m_recentMenu->addAction("Clear Menu", this, &MainWindow::clearRecent);
}

void MainWindow::clearRecent() {
    settings::clearRecent();
    rebuildRecentMenu();
}

void MainWindow::toggleZoom() {
    isMaximized() ? showNormal() : showMaximized();
}

void MainWindow::render() {
    if (m_current.isEmpty()) {
        m_view->setHtml(renderer::page(kEmptyStateBody, assets::assetBaseUrl()));
        setWindowTitle(titles::forDocument(QString(), titles::kDocumentOnly));
        updateDocButton();
        return;
    }
    QFile f(m_current);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return;
    const QString text = QString::fromUtf8(f.readAll());
    const QString html = renderer::page(renderer::renderBody(text), assets::assetBaseUrl());
    const QUrl base = QUrl::fromLocalFile(QFileInfo(m_current).absolutePath() + "/");
    m_view->setHtml(html, base);
    setWindowTitle(titles::forDocument(QFileInfo(m_current).fileName(), titles::kDocumentOnly));
    updateDocButton();
    setStale(false); // whatever changed on disk is now on screen
}

void MainWindow::reload() { render(); }

// Back means the previous position, which may be inside this document. The
// page is asked first: following an anchor is a move, and undoing it should
// return to where the link was read rather than reopening whatever was on
// screen before. Only when the page has no position left does this fall
// through to the previous document.
void MainWindow::goBack() {
    m_view->page()->runJavaScript(
        QStringLiteral("window.__mlBack ? window.__mlBack() : false"),
        [this](const QVariant &wentBack) {
            if (wentBack.toBool()) {
                refreshBackState();
                return;
            }
            if (m_history.isEmpty())
                return;
            const QString previous = m_history.takeLast();
            openPath(previous, /*recordHistory=*/false);
        });
}

void MainWindow::refreshBackState() {
    m_view->page()->runJavaScript(
        QStringLiteral("window.__mlBackDepth ? window.__mlBackDepth() : 0"),
        [this](const QVariant &depth) {
            m_inPageDepth = depth.toInt();
            updateBackEnabled();
        });
}

void MainWindow::updateBackEnabled() {
    m_back->setEnabled(!m_history.isEmpty() || m_inPageDepth > 0);
}

void MainWindow::watch(const QString &path) {
    if (!m_watcher->files().isEmpty())
        m_watcher->removePaths(m_watcher->files());
    m_watcher->addPath(path);
}

void MainWindow::onFileChanged(const QString &changed) {
    // Atomic saves (write-temp-then-rename) drop the watch — re-add, mirroring
    // the Swift kqueue re-arm, then re-render.
    if (QFileInfo::exists(changed) && !m_watcher->files().contains(changed))
        m_watcher->addPath(changed);
    if (changed != m_current)
        return;
    if (m_autoReload)
        render();
    else
        setStale(true); // badge the reload glyph; the user decides when
}

void MainWindow::openDialog() {
    // An empty directory does not mean "wherever you were last": Qt substitutes
    // its own last-visited path, which is per-process and resets to the working
    // directory - the install folder - on every launch. The folder is
    // remembered explicitly instead, in the file all three ports share, so the
    // three agree about where browsing starts.
    const QString name = QFileDialog::getOpenFileName(
        this, "Open Markdown", settings::lastOpenDir(),
        "Markdown (*.md *.markdown *.mdown *.mkd);;All files (*)");
    if (!name.isEmpty()) {
        settings::setLastOpenDir(QFileInfo(name).absolutePath());
        openDocumentRequest(name);
    }
}

void MainWindow::zoom(int direction) {
    m_view->setZoomFactor(m_view->zoomFactor() * (direction > 0 ? 1.1 : 1.0 / 1.1));
}

void MainWindow::zoomReset() { m_view->setZoomFactor(1.0); }

// A bar of its own below the toolbar, rather than a field inside it. That is
// where the Swift app puts it, and it leaves room for the match count and the
// previous/next/close buttons that a toolbar field had nowhere to show.
void MainWindow::buildFindBar() {
    m_findBar = new QToolBar("Find", this);
    m_findBar->setMovable(false);
    addToolBarBreak();
    addToolBar(m_findBar);

    auto *glyph = new QLabel(this);
    glyph->setPixmap(icon("find").pixmap(16, 16));
    glyph->setContentsMargins(6, 0, 2, 0);
    m_findBar->addWidget(glyph);

    m_find = new QLineEdit(this);
    m_find->setPlaceholderText("Find");
    m_find->setClearButtonEnabled(true);
    m_find->setMaximumWidth(240);
    // Searching as you type, as the Swift bar does; Return steps to the next.
    // Typing searches from the top rather than stepping: the phrase has
    // changed, so the hits the last one left are not the ones to step through.
    connect(m_find, &QLineEdit::textChanged, this, [this] { runSearch(); });
    connect(m_find, &QLineEdit::returnPressed, this, [this] { findText(false); });
    m_findBar->addWidget(m_find);

    m_findCount = new QLabel(this);
    m_findCount->setEnabled(false); // reads as secondary text in every style
    m_findCount->setContentsMargins(6, 0, 6, 0);
    m_findBar->addWidget(m_findCount);

    auto button = [this](const QString &name, const QString &tip, auto slot) {
        auto *b = new QPushButton(icon(name), {}, this);
        b->setFlat(true);
        b->setToolTip(tip);
        b->setFixedWidth(28);
        connect(b, &QPushButton::clicked, this, slot);
        m_findBar->addWidget(b);
    };
    m_findOptionsButton = new QToolButton(this);
    m_findOptionsButton->setText(QStringLiteral("\u25be"));
    m_findOptionsButton->setAutoRaise(true);
    m_findOptionsButton->setCheckable(true);
    m_findOptionsButton->setToolTip("Search options and all matches");
    connect(m_findOptionsButton, &QToolButton::toggled, this, &MainWindow::toggleFindPanel);
    m_findBar->addWidget(m_findOptionsButton);

    button("find-prev", "Previous match", [this] { findText(true); });
    button("find-next", "Next match", [this] { findText(false); });
    button("close", "Close find bar", [this] { hideFind(); });

    m_findBar->hide();
    buildFindPanel();

    // Escape closes it, as in the Swift bar.
    auto *esc = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    connect(esc, &QShortcut::activated, this, [this] {
        if (m_findBar->isVisible())
            hideFind();
    });
}

void MainWindow::toggleFind() {
    // Cmd+F on an open bar that already has the caret means "put it away";
    // on an open bar that does not, it means "come back to it".
    if (m_findBar->isVisible() && m_find->hasFocus()) {
        hideFind();
        return;
    }
    m_findBar->show();
    m_find->setFocus();
    m_find->selectAll();
}

void MainWindow::hideFind() {
    m_findBar->hide();
    m_findOptionsButton->setChecked(false);
    m_findPanel->hide();
    clearSearch();
    m_view->setFocus();
}

// The search options and the list of every match. A row of its own under the
// find bar, hidden until the disclosure button is pressed. The options do not
// go in the bar itself: four checkboxes with readable labels do not fit on one
// line, and abbreviating them to "Aa" and ".*" asks the reader to know what
// those mean. Another toolbar rather than something in the central widget,
// because that is already how the find bar sits above the document.
void MainWindow::buildFindPanel() {
    m_findPanel = new QToolBar("Find options", this);
    m_findPanel->setMovable(false);
    addToolBarBreak();
    addToolBar(m_findPanel);

    auto *holder = new QWidget(this);
    auto *layout = new QVBoxLayout(holder);
    layout->setContentsMargins(8, 4, 8, 4);
    layout->setSpacing(4);

    auto *options = new QHBoxLayout;
    options->setSpacing(18);
    m_findCase = new QCheckBox("Case sensitive", holder);
    m_findWord = new QCheckBox("Whole words only", holder);
    m_findRegex = new QCheckBox("Regular expression", holder);
    m_findRegex->setToolTip(
        // Delimited, because the text itself contains )" - the default raw
        // string would end in the middle of the example.
        R"tip(Interpret the text as a regular expression, so that "tap(s|ping)" matches either word.)tip");
    m_findWrap = new QCheckBox("Wrap around", holder);
    m_findWrap->setChecked(true);
    m_findWrap->setToolTip(
        "Carry on from the other end of the document when the last match is passed.");
    for (auto *box : {m_findCase, m_findWord, m_findRegex, m_findWrap})
        options->addWidget(box);
    options->addStretch(1);
    layout->addLayout(options);

    for (auto *box : {m_findCase, m_findWord, m_findRegex}) {
        // An option changes what matches, so it searches at once rather than
        // waiting to be told again: the click *is* the deliberate act.
        connect(box, &QCheckBox::toggled, this, &MainWindow::optionChanged);
    }
    // Wrap is the exception: it changes what the *next* step does, not what
    // matches, so re-running on it would throw away your place for nothing.

    m_findError = new QLabel(holder);
    m_findError->setStyleSheet("color: palette(link-visited)");
    m_findError->hide();
    layout->addWidget(m_findError);

    m_findResults = new QListWidget(holder);
    m_findResults->setMaximumHeight(160);
    m_findResults->setUniformItemSizes(true);
    connect(m_findResults, &QListWidget::currentRowChanged, this, &MainWindow::rowChosen);
    layout->addWidget(m_findResults);

    m_findPanel->addWidget(holder);
    m_findPanel->hide();
}

void MainWindow::toggleFindPanel(bool shown) {
    m_findPanel->setVisible(shown);
    if (shown)
        fillResults(-1);
}

void MainWindow::optionChanged() {
    // A regular expression brings its own word boundaries, and wrapping
    // somebody's pattern in lookarounds behind their back is worse than
    // refusing the combination.
    m_findWord->setEnabled(!m_findRegex->isChecked());
    runSearch();
}

// The search, as the JSON literal the engine takes.
QString MainWindow::query() const {
    QJsonObject object{
        {"phrase", m_find->text()},
        {"caseSensitive", m_findCase->isChecked()},
        {"wholeWord", m_findWord->isChecked()},
        {"regex", m_findRegex->isChecked()},
    };
    return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
}

// Everything the find bar does goes through here. The page may not have the
// engine yet - between a reload starting and the script running - so every
// call site tolerates a null result rather than assuming it.
void MainWindow::runFindJs(const QString &expression,
                           const std::function<void(const QVariant &)> &callback) {
    if (callback)
        m_view->page()->runJavaScript(expression, 0, callback);
    else
        // No world id: 0 is the default, and Qt 6.12's deprecated
        // runJavaScript(script, std::nullptr_t) makes a literal 0 ambiguous
        // between that and the quint32 world id, which MSVC refuses.
        m_view->page()->runJavaScript(expression);
}

void MainWindow::clearSearch() {
    runFindJs(QStringLiteral("window.MarklensFind && window.MarklensFind.clear()"));
    m_findCount->clear();
    m_findResults->clear();
    m_findError->hide();
}

// Search and go to the first match. What typing does.
void MainWindow::runSearch() {
    if (m_find->text().isEmpty()) {
        clearSearch();
        return;
    }
    runFindJs(QStringLiteral("JSON.stringify(window.MarklensFind "
                             "? window.MarklensFind.run(%1) : null)")
                  .arg(query()),
              [this](const QVariant &raw) { searchDone(raw); });
}

// Step to the next or previous match. What Return and the arrows do.
void MainWindow::findText(bool backward) {
    if (m_find->text().isEmpty()) {
        clearSearch();
        return;
    }
    runFindJs(QStringLiteral("JSON.stringify(window.MarklensFind "
                             "? window.MarklensFind.advance(%1, %2, %3) : null)")
                  .arg(query(),
                       backward ? QStringLiteral("true") : QStringLiteral("false"),
                       m_findWrap->isChecked() ? QStringLiteral("true")
                                               : QStringLiteral("false")),
              [this](const QVariant &raw) { searchDone(raw); });
}

// Put the count, any error, and the list up. Called from the page.
void MainWindow::searchDone(const QVariant &raw) {
    const QJsonDocument parsed = QJsonDocument::fromJson(raw.toString().toUtf8());
    if (!parsed.isObject()) {
        m_findCount->clear();
        return;
    }
    const QJsonObject state = parsed.object();
    const QString error = state.value("error").toString();
    const int count = state.value("count").toInt();
    const int index = state.value("index").toInt(-1);

    m_findError->setVisible(!error.isEmpty());
    if (!error.isEmpty())
        m_findError->setText(error);

    if (!error.isEmpty())
        m_findCount->setText(QStringLiteral("Bad pattern"));
    else if (count == 0)
        m_findCount->setText(QStringLiteral("No matches"));
    else
        m_findCount->setText(QStringLiteral("%1 of %2%3")
                                 .arg(index < 0 ? 1 : index + 1)
                                 .arg(count)
                                 .arg(state.value("truncated").toBool() ? "+" : ""));

    if (m_findPanel->isVisible())
        fillResults(index);
    markCurrentRow(index);
}

void MainWindow::fillResults(int current) {
    runFindJs(
        QStringLiteral("JSON.stringify(window.MarklensFind ? window.MarklensFind.list() : [])"),
        [this, current](const QVariant &raw) {
            const QJsonArray rows = QJsonDocument::fromJson(raw.toString().toUtf8()).array();
            const QSignalBlocker blocker(m_findResults);
            m_findResults->clear();
            for (const QJsonValue &value : rows) {
                const QJsonObject hit = value.toObject();
                m_findResults->addItem(hit.value("before").toString()
                                       + hit.value("text").toString()
                                       + hit.value("after").toString());
            }
            markCurrentRow(current);
        });
}

// Keep the list and the document agreeing about where you are.
void MainWindow::markCurrentRow(int index) {
    if (index >= 0 && index < m_findResults->count()) {
        const QSignalBlocker blocker(m_findResults);
        m_findResults->setCurrentRow(index);
    }
}

void MainWindow::rowChosen(int row) {
    if (row < 0)
        return;
    runFindJs(QStringLiteral("JSON.stringify(window.MarklensFind "
                             "? window.MarklensFind.show(%1) : null)")
                  .arg(row),
              [this](const QVariant &raw) { searchDone(raw); });
}

void MainWindow::showContextMenu(const QPoint &pos) {
    QMenu *menu = buildContextMenu();
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->popup(m_view->mapToGlobal(pos));
}

QMenu *MainWindow::buildContextMenu() {
    auto *request = m_view->lastContextMenuRequest();
    const QString selected = request ? request->selectedText() : QString();
    const QUrl link = request ? request->linkUrl() : QUrl();

    auto *menu = new QMenu(this);
    auto *copy = menu->addAction("Copy");
    copy->setEnabled(!selected.isEmpty());
    connect(copy, &QAction::triggered, this,
            [this] { m_view->triggerPageAction(QWebEnginePage::Copy); });

    if (!link.isEmpty()) {
        // For a link into the filesystem the path is what is worth having; a
        // file:// URL is not what anyone wants to paste.
        const QString text = link.isLocalFile() ? link.toLocalFile() : link.toString();
        auto *copyLink = menu->addAction("Copy Link Address");
        connect(copyLink, &QAction::triggered, this,
                [text] { QGuiApplication::clipboard()->setText(text); });
    }

    menu->addSeparator();
    auto *back = menu->addAction(icon("back"), "Back");
    back->setEnabled(!m_history.isEmpty());
    connect(back, &QAction::triggered, this, &MainWindow::goBack);
    auto *reloadAction = menu->addAction(icon("reload"), "Reload");
    connect(reloadAction, &QAction::triggered, this, &MainWindow::reload);

    menu->addSeparator();
    auto *revealAction = menu->addAction(icon("reveal"), kRevealText);
    revealAction->setEnabled(!m_current.isEmpty());
    connect(revealAction, &QAction::triggered, this, &MainWindow::reveal);
    return menu;
}

void MainWindow::showToolBarMenu(const QPoint &pos) {
    QMenu menu(this);
    auto *group = new QActionGroup(&menu);
    const struct {
        const char *label;
        Qt::ToolButtonStyle style;
    } modes[] = {
        {"Icon Only", Qt::ToolButtonIconOnly},
        {"Text Only", Qt::ToolButtonTextOnly},
        {"Icon and Text", Qt::ToolButtonTextBesideIcon},
    };
    for (const auto &mode : modes) {
        auto *action = menu.addAction(mode.label);
        action->setCheckable(true);
        action->setChecked(m_toolBar->toolButtonStyle() == mode.style);
        group->addAction(action);
        const Qt::ToolButtonStyle style = mode.style;
        connect(action, &QAction::triggered, this, [this, style] { setToolBarStyle(style); });
    }
    menu.exec(m_toolBar->mapToGlobal(pos));
}

void MainWindow::setToolBarStyle(Qt::ToolButtonStyle style, bool remember) {
    m_toolBar->setToolButtonStyle(style);
    // The document's name is not one of the toolbar's actions and keeps its own
    // style: hiding it in Icon Only would leave the row with nothing naming the
    // open document, which is the one thing the title bar no longer says.
    m_docButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    if (remember)
        settings::setToolBarStyle(static_cast<int>(style));
}

void MainWindow::updateDocButton() {
    const bool open = !m_current.isEmpty();
    // U+25BE, the small triangle macOS uses to mark a pull-down.
    m_docButton->setText(open ? QFileInfo(m_current).fileName() + QStringLiteral("  \u25BE")
                              : QString());
    m_docButton->setEnabled(open);
    m_docButton->setVisible(open); // nothing to name, nothing to show
}

// The file, then each enclosing folder out to the root - the same list the
// macOS title-bar proxy icon offers. It stops at the filesystem root: Finder's
// "Macintosh HD" and computer entries are Finder's own and have no counterpart
// on the other two platforms.
//
// Built on demand rather than kept in step with the document, because it is
// only ever looked at while it is open.
void MainWindow::buildPathMenu() {
    m_pathMenu->clear();
    if (m_current.isEmpty())
        return;

    const QFileInfo info(m_current);
    auto *file = m_pathMenu->addAction(icon("document"), info.fileName());
    connect(file, &QAction::triggered, this, &MainWindow::reveal);
    m_pathMenu->addSeparator();

    QDir dir = info.absoluteDir();
    while (true) {
        const QString path = dir.absolutePath();
        const QString name = dir.isRoot() ? path : dir.dirName();
        auto *folder = m_pathMenu->addAction(icon("reveal"), name);
        connect(folder, &QAction::triggered, this, [path] {
            QDesktopServices::openUrl(QUrl::fromLocalFile(path));
        });
        if (dir.isRoot() || !dir.cdUp())
            break;
    }
}

// The Swift app fills in its reload glyph when the file has changed underneath
// and auto-reload is off, so there is something to notice before acting on it.
void MainWindow::setStale(bool stale) {
    if (m_stale == stale)
        return;
    m_stale = stale;
    m_reload->setIcon(icon(stale ? "reload-alert" : "reload"));
}

void MainWindow::exportPdf() {
    if (m_current.isEmpty())
        return;
    const QString suggested = QFileInfo(m_current).completeBaseName() + ".pdf";
    const QString name = QFileDialog::getSaveFileName(this, "Export PDF", suggested, "PDF (*.pdf)");
    if (!name.isEmpty())
        m_page->printToPdf(name);
}

void MainWindow::reveal() {
    if (m_current.isEmpty())
        return;
#if defined(Q_OS_MACOS)
    QProcess::startDetached("open", {"-R", m_current});
#elif defined(Q_OS_WIN)
    QProcess::startDetached("explorer", {"/select," + QDir::toNativeSeparators(m_current)});
#else
    QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(m_current).absolutePath()));
#endif
}

// SPDX-License-Identifier: MIT
#include "mainwindow.hpp"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QStyleHints>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSettings>
#include <QSplitter>
#include <QStatusBar>
#include <QStyle>
#include <QTabWidget>
#include <QTextBrowser>
#include <QThread>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>
#include <cstdio>

#include "highlighter.hpp"
#include "i18n.hpp"
#include "theme.hpp"
#include "util.hpp"

namespace gui {

namespace {

const char* const kRepoUrl = "https://github.com/Siyavush3/ddl2dq";

QString qs(const std::string& s) { return QString::fromUtf8(s.c_str(), static_cast<int>(s.size())); }
std::string us(const QString& s) { return s.toUtf8().toStdString(); }

bool isDdlFile(const QString& path) {
    QString suffix = QFileInfo(path).suffix().toLower();
    return suffix == "sql" || suffix == "ddl";
}

bool isRulesFile(const QString& path) {
    QString suffix = QFileInfo(path).suffix().toLower();
    return suffix == "yml" || suffix == "yaml";
}

// A folder with Python files is most likely a DAG project.
bool hasPythonFiles(const QString& dir) {
    QDirIterator it(dir, QStringList() << "*.py", QDir::Files, QDirIterator::Subdirectories);
    return it.hasNext();
}

// Template for "New dq-rules.yml". All keys are optional; values are the defaults.
const char* const kRulesTemplate = R"(# Data quality policy for ddl2dq. All keys are optional.
# Reference: https://github.com/Siyavush3/ddl2dq/blob/main/docs/ru/rules.md
version: 1

defaults:
  window_days: 1          # checks read rows from today - 1 (0: the whole table)
  null_share_max: 5%      # NULL in a nullable key-like column
  empty_share_max: 5%     # placeholders: '', 0, 1970-01-01
  row_count_drop_max: 50% # a copy may have at most 50% fewer rows than its source
  volume_drop_max: 50%    # yesterday against the average of the days before
  freshness_grace: 25%    # SLA = schedule period + 25%
  max_lag_hours: 26       # SLA when no DAG writes the table

roles:
  final:
    max_lag_hours: 24
  intermediate: [unknown_values, orphan_values]   # checks from the SQL that reads the table
  temp: []

exclude:
  - "*_backup"

tables:
  # schema.table:
  #   key: [id]
  #   freshness_column: load_dttm
  #   accepted_values:
  #     status: [new, done]
  #   copy_of: stg.table
  #   known_values:          # values the code does not list but expects
  #     status: [draft]
  #   value_columns: [channel]           # new_values: these columns
  #   references:                        # orphan_values: join keys
  #     shop_id: ref.shops.shop_id
  #   skip_checks: [volume]
)";

}  // namespace

// ---------------------------------------------------------------------------
// Worker
// ---------------------------------------------------------------------------
std::shared_ptr<RunOutput> runChecks(const dq::Options& opt, const std::string& folder) {
    auto out = std::make_shared<RunOutput>();
    QElapsedTimer timer;
    timer.start();
    out->gen.reset(new dq::Generated());
    auto logFn = [&out](const std::string& line) { out->log.push_back(line); };
    try {
        if (!dq::generate(opt, *out->gen, out->result, out->error, logFn)) return out;
        if (!folder.empty()) {
            if (!dq::writeFiles(*out->gen, folder, out->result, out->error)) return out;
            out->folder = folder;
        }
        out->ok = true;
    } catch (const std::exception& e) {
        out->error = std::string("internal error: ") + e.what();
    }
    out->seconds = static_cast<double>(timer.elapsed()) / 1000.0;
    return out;
}

// ---------------------------------------------------------------------------
// Window
// ---------------------------------------------------------------------------
MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    setAcceptDrops(true);
    buildUi();
    buildMenus();
    loadSettings();
    retranslate();
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    // "As in the system" follows the system switching between light and dark.
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, [this](Qt::ColorScheme) {
        if (theme_ == 0) setTheme(0);
    });
#endif
    updateGraphUi();
    updatePlaceholder();
}

MainWindow::~MainWindow() {
    if (worker_) {
        worker_->wait();
    }
}

void MainWindow::buildUi() {
    auto* central = new QWidget(this);
    auto* root = new QVBoxLayout(central);
    root->setContentsMargins(6, 6, 6, 6);
    mainSplit_ = new QSplitter(Qt::Horizontal, central);
    root->addWidget(mainSplit_);
    setCentralWidget(central);

    // ---- Left: inputs and options
    auto* left = new QWidget;
    left->setObjectName("leftPane");
    auto* lv = new QVBoxLayout(left);
    lv->setContentsMargins(0, 0, 4, 0);

    ddlBox_ = new QGroupBox;
    auto* dv = new QVBoxLayout(ddlBox_);
    dropHint_ = new QLabel;
    dropHint_->setWordWrap(true);
    dropHint_->setObjectName("dropHint");
    inputs_ = new QListWidget;
    inputs_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    inputs_->setMinimumHeight(90);
    dv->addWidget(inputs_);
    dv->addWidget(dropHint_);
    auto* db = new QHBoxLayout;
    addFolderBtn_ = new QPushButton;
    addFileBtn_ = new QPushButton;
    removeBtn_ = new QToolButton;
    removeBtn_->setIcon(style()->standardIcon(QStyle::SP_DialogDiscardButton));
    clearBtn_ = new QToolButton;
    clearBtn_->setIcon(style()->standardIcon(QStyle::SP_TrashIcon));
    db->addWidget(addFolderBtn_);
    db->addWidget(addFileBtn_);
    db->addStretch();
    db->addWidget(removeBtn_);
    db->addWidget(clearBtn_);
    dv->addLayout(db);
    auto* dl = new QHBoxLayout;
    dialectLabel_ = new QLabel;
    dialect_ = new QComboBox;
    dialect_->addItems({"", "ClickHouse", "PostgreSQL", "Greenplum"});
    dl->addWidget(dialectLabel_);
    dl->addWidget(dialect_, 1);
    dv->addLayout(dl);
    lv->addWidget(ddlBox_);

    graphBox_ = new QGroupBox;
    auto* gv = new QVBoxLayout(graphBox_);
    graphKind_ = new QComboBox;
    graphKind_->addItems({"", "", ""});
    gv->addWidget(graphKind_);
    auto* gp = new QHBoxLayout;
    graphPath_ = new QLineEdit;
    graphBtn_ = new QToolButton;
    graphBtn_->setText("...");
    gp->addWidget(graphPath_, 1);
    gp->addWidget(graphBtn_);
    gv->addLayout(gp);
    graphHelp_ = new QLabel;
    graphHelp_->setWordWrap(true);
    graphHelp_->setObjectName("hint");
    gv->addWidget(graphHelp_);
    lv->addWidget(graphBox_);

    rulesBox_ = new QGroupBox;
    auto* rv = new QGridLayout(rulesBox_);
    rules_ = new QLineEdit;
    rules_->setPlaceholderText("dq-rules.yml");
    rulesBtn_ = new QToolButton;
    rulesBtn_->setText("...");
    newRulesBtn_ = new QPushButton;
    onlyLabel_ = new QLabel;
    only_ = new QLineEdit;
    only_->setPlaceholderText("dm.*, raw.orders");
    rv->addWidget(rules_, 0, 0, 1, 2);
    rv->addWidget(rulesBtn_, 0, 2);
    rv->addWidget(newRulesBtn_, 1, 0, 1, 3, Qt::AlignLeft);
    rv->addWidget(onlyLabel_, 2, 0);
    rv->addWidget(only_, 2, 1, 1, 2);
    rv->setColumnStretch(1, 1);
    lv->addWidget(rulesBox_);

    outBox_ = new QGroupBox;
    auto* ov = new QGridLayout(outBox_);
    fmtSql_ = new QCheckBox("SQL");
    fmtDbt_ = new QCheckBox("dbt");
    fmtSoda_ = new QCheckBox("SodaCL");
    fmtMd_ = new QCheckBox("Markdown");
    fmtHtml_ = new QCheckBox("HTML");
    for (auto* c : {fmtSql_, fmtDbt_, fmtSoda_, fmtMd_, fmtHtml_}) c->setChecked(true);
    auto* fr = new QHBoxLayout;
    fr->addWidget(fmtSql_);
    fr->addWidget(fmtDbt_);
    fr->addWidget(fmtSoda_);
    fr->addWidget(fmtMd_);
    fr->addWidget(fmtHtml_);
    fr->addStretch();
    ov->addLayout(fr, 0, 0, 1, 3);
    checkOnly_ = new QCheckBox;
    ov->addWidget(checkOnly_, 1, 0, 1, 3);
    mdLangLabel_ = new QLabel;
    mdLang_ = new QComboBox;
    mdLang_->addItems({"English", QString::fromUtf8("Русский")});
    ov->addWidget(mdLangLabel_, 2, 0);
    ov->addWidget(mdLang_, 2, 1, 1, 2);
    outputLabel_ = new QLabel;
    output_ = new QLineEdit;
    outputBtn_ = new QToolButton;
    outputBtn_->setText("...");
    ov->addWidget(outputLabel_, 3, 0);
    ov->addWidget(output_, 3, 1);
    ov->addWidget(outputBtn_, 3, 2);
    ov->setColumnStretch(1, 1);
    lv->addWidget(outBox_);

    runBtn_ = new QPushButton;
    runBtn_->setObjectName("primary");
    runBtn_->setCursor(Qt::PointingHandCursor);
    runBtn_->setDefault(true);
    lv->addWidget(runBtn_);
    lv->addStretch();

    leftScroll_ = new QScrollArea;
    leftScroll_->setWidget(left);
    leftScroll_->setWidgetResizable(true);
    leftScroll_->setFrameShape(QFrame::NoFrame);
    leftScroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    leftScroll_->setMinimumWidth(360);
    mainSplit_->addWidget(leftScroll_);

    // ---- Right: results
    auto* right = new QWidget;
    auto* rvb = new QVBoxLayout(right);
    rvb->setContentsMargins(4, 0, 0, 0);
    // Summary cards: tables, checks, in SQL, enforced by the database, DAGs, skipped.
    auto* top = new QHBoxLayout;
    top->setSpacing(8);
    for (int i = 0; i < 6; ++i) {
        statFrame_[i] = new QFrame;
        statFrame_[i]->setObjectName("stat");
        auto* sv = new QVBoxLayout(statFrame_[i]);
        sv->setContentsMargins(14, 8, 14, 8);
        sv->setSpacing(0);
        statNum_[i] = new QLabel("—");
        statNum_[i]->setObjectName("statNum");
        statLbl_[i] = new QLabel;
        statLbl_[i]->setObjectName("statLbl");
        sv->addWidget(statNum_[i]);
        sv->addWidget(statLbl_[i]);
        top->addWidget(statFrame_[i]);
    }
    top->addStretch(1);
    auto* topButtons = new QVBoxLayout;
    browserBtn_ = new QPushButton;
    browserBtn_->setEnabled(false);
    folderBtn_ = new QPushButton;
    folderBtn_->setEnabled(false);
    topButtons->addWidget(browserBtn_);
    topButtons->addWidget(folderBtn_);
    top->addLayout(topButtons);
    rvb->addLayout(top);
    summary_ = new QLabel;
    summary_->setObjectName("summaryNote");
    summary_->setWordWrap(true);
    rvb->addWidget(summary_);

    const QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    tabs_ = new QTabWidget;
    tabs_->setDocumentMode(true);

    // Report
    auto* reportPage = new QWidget;
    auto* mv = new QVBoxLayout(reportPage);
    mv->setContentsMargins(0, 6, 0, 0);
    report_ = new QTextBrowser;
    report_->setOpenLinks(false);
    mv->addWidget(report_, 1);
    auto* rb = new QHBoxLayout;
    rb->addStretch(1);
    copyMdBtn_ = new QPushButton;
    copyMdBtn_->setEnabled(false);
    rb->addWidget(copyMdBtn_);
    mv->addLayout(rb);
    tabs_->addTab(reportPage, "");

    // Tables
    auto* tablesSplit = new QSplitter(Qt::Vertical);
    tables_ = new QTreeWidget;
    tables_->setRootIsDecorated(false);
    tables_->setAlternatingRowColors(true);
    tables_->setUniformRowHeights(true);
    tables_->setColumnCount(5);
    tables_->header()->setStretchLastSection(false);
    tables_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    tablesSplit->addWidget(tables_);
    auto* detailSplit = new QSplitter(Qt::Horizontal);
    tableDetails_ = new QTextBrowser;
    tableDetails_->setOpenExternalLinks(true);
    tableDetails_->setOpenLinks(false);
    tableSql_ = new QPlainTextEdit;
    tableSql_->setReadOnly(true);
    tableSql_->setFont(mono);
    tableSql_->setLineWrapMode(QPlainTextEdit::NoWrap);
    tableSqlHl_ = new Highlighter(tableSql_->document());
    tableSqlHl_->setMode(Highlighter::Mode::Sql);
    detailSplit->addWidget(tableDetails_);
    detailSplit->addWidget(tableSql_);
    detailSplit->setStretchFactor(0, 1);
    detailSplit->setStretchFactor(1, 1);
    tablesSplit->addWidget(detailSplit);
    tablesSplit->setStretchFactor(0, 1);
    tablesSplit->setStretchFactor(1, 3);
    tablesSplit->setSizes({200, 600});
    tabs_->addTab(tablesSplit, "");

    // Files
    auto* filesPage = new QWidget;
    auto* fv = new QVBoxLayout(filesPage);
    fv->setContentsMargins(0, 4, 0, 0);
    auto* filesSplit = new QSplitter(Qt::Horizontal);
    files_ = new QListWidget;
    fileView_ = new QPlainTextEdit;
    fileView_->setReadOnly(true);
    fileView_->setFont(mono);
    fileView_->setLineWrapMode(QPlainTextEdit::NoWrap);
    fileHl_ = new Highlighter(fileView_->document());
    filesSplit->addWidget(files_);
    filesSplit->addWidget(fileView_);
    filesSplit->setStretchFactor(0, 1);
    filesSplit->setStretchFactor(1, 4);
    fv->addWidget(filesSplit, 1);
    copyFileBtn_ = new QPushButton;
    copyFileBtn_->setEnabled(false);
    fv->addWidget(copyFileBtn_, 0, Qt::AlignRight);
    tabs_->addTab(filesPage, "");

    // Log
    log_ = new QPlainTextEdit;
    log_->setReadOnly(true);
    log_->setFont(mono);
    tabs_->addTab(log_, "");

    rvb->addWidget(tabs_, 1);
    mainSplit_->addWidget(right);
    mainSplit_->setStretchFactor(0, 0);
    mainSplit_->setStretchFactor(1, 1);
    mainSplit_->setSizes({400, 900});

    status_ = new QLabel;
    statusBar()->addWidget(status_, 1);

    // ---- Signals
    connect(addFolderBtn_, &QPushButton::clicked, this, [this]() { pickDdlFolder(); });
    connect(addFileBtn_, &QPushButton::clicked, this, [this]() { pickDdlFiles(); });
    connect(removeBtn_, &QToolButton::clicked, this, [this]() { removeSelectedInputs(); });
    connect(clearBtn_, &QToolButton::clicked, this, [this]() {
        inputs_->clear();
        updatePlaceholder();
        suggestOutput();
    });
    connect(graphKind_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { updateGraphUi(); });
    connect(graphBtn_, &QToolButton::clicked, this, [this]() { pickGraph(); });
    connect(rulesBtn_, &QToolButton::clicked, this, [this]() { pickRules(); });
    connect(newRulesBtn_, &QPushButton::clicked, this, [this]() { createRules(); });
    connect(outputBtn_, &QToolButton::clicked, this, [this]() { pickOutput(); });
    connect(output_, &QLineEdit::textEdited, this, [this](const QString&) { outputAuto_ = false; });
    connect(runBtn_, &QPushButton::clicked, this, [this]() { startRun(); });
    connect(folderBtn_, &QPushButton::clicked, this, [this]() { openOutputFolder(); });
    connect(tables_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* item, QTreeWidgetItem*) {
        showTable(item ? item->data(0, Qt::UserRole).toInt() : -1);
    });
    connect(files_, &QListWidget::currentRowChanged, this, [this](int row) { showFile(row); });
    connect(copyFileBtn_, &QPushButton::clicked, this, [this]() { copyCurrentFile(); });
    connect(copyMdBtn_, &QPushButton::clicked, this, [this]() { copyChecklist(); });
    connect(browserBtn_, &QPushButton::clicked, this, [this]() {
        QString f = QDir(lastFolder_).filePath("dq-report.html");
        if (QFileInfo::exists(f)) QDesktopServices::openUrl(QUrl::fromLocalFile(f));
    });
    connect(report_, &QTextBrowser::anchorClicked, this, [this](const QUrl& url) {
        // Links inside the report scroll to the table; links to SQL files open the file on the Files tab.
        if (url.toString().startsWith("#")) {
            report_->scrollToAnchor(url.fragment());
            return;
        }
        QString path = url.toString();
        for (int i = 0; i < files_->count(); ++i) {
            if (files_->item(i)->text() == path) {
                files_->setCurrentRow(i);
                tabs_->setCurrentIndex(2);
                return;
            }
        }
        if (url.scheme().startsWith("http")) QDesktopServices::openUrl(url);
    });
    auto* delAct = new QAction(inputs_);
    delAct->setShortcut(QKeySequence::Delete);
    delAct->setShortcutContext(Qt::WidgetShortcut);
    inputs_->addAction(delAct);
    connect(delAct, &QAction::triggered, this, [this]() { removeSelectedInputs(); });
}

void MainWindow::buildMenus() {
    fileMenu_ = menuBar()->addMenu("");
    actAddFolder_ = fileMenu_->addAction("", this, [this]() { pickDdlFolder(); });
    actAddFile_ = fileMenu_->addAction("", this, [this]() { pickDdlFiles(); });
    fileMenu_->addSeparator();
    actRun_ = fileMenu_->addAction("", this, [this]() { startRun(); });
    actRun_->setShortcuts({QKeySequence(Qt::Key_F5), QKeySequence(Qt::CTRL | Qt::Key_R)});
    actOpenFolder_ = fileMenu_->addAction("", this, [this]() { openOutputFolder(); });
    actOpenFolder_->setEnabled(false);
    fileMenu_->addSeparator();
    actQuit_ = fileMenu_->addAction("", this, [this]() { close(); });
    actQuit_->setShortcut(QKeySequence::Quit);

    langMenu_ = menuBar()->addMenu("");
    auto* group = new QActionGroup(this);
    actEn_ = langMenu_->addAction("English");
    actRu_ = langMenu_->addAction(QString::fromUtf8("Русский"));
    for (auto* a : {actEn_, actRu_}) {
        a->setCheckable(true);
        group->addAction(a);
    }
    connect(actEn_, &QAction::triggered, this, [this]() { setLanguage(0); });
    connect(actRu_, &QAction::triggered, this, [this]() { setLanguage(1); });

    themeMenu_ = menuBar()->addMenu("");
    auto* tgroup = new QActionGroup(this);
    actThemeSystem_ = themeMenu_->addAction("");
    actThemeLight_ = themeMenu_->addAction("");
    actThemeDark_ = themeMenu_->addAction("");
    int mode = 0;
    for (auto* a : {actThemeSystem_, actThemeLight_, actThemeDark_}) {
        a->setCheckable(true);
        tgroup->addAction(a);
        connect(a, &QAction::triggered, this, [this, mode]() { setTheme(mode); });
        ++mode;
    }

    helpMenu_ = menuBar()->addMenu("");
    actDocs_ = helpMenu_->addAction("", this, []() {
        QString page = language() == Lang::Ru ? "/blob/main/README.ru.md" : "#readme";
        QDesktopServices::openUrl(QUrl(QString(kRepoUrl) + page));
    });
    actDocs_->setShortcut(QKeySequence::HelpContents);
    actIssue_ = helpMenu_->addAction("", this, []() { QDesktopServices::openUrl(QUrl(QString(kRepoUrl) + "/issues")); });
    helpMenu_->addSeparator();
    actAbout_ = helpMenu_->addAction("", this, [this]() { showAbout(); });
}

void MainWindow::retranslate() {
    setWindowTitle("ddl2dq");
    fileMenu_->setTitle(L("&File"));
    langMenu_->setTitle(L("&Language"));
    themeMenu_->setTitle(L("&Theme"));
    actThemeSystem_->setText(L("As in the system"));
    actThemeLight_->setText(L("Light"));
    actThemeDark_->setText(L("Dark"));
    actThemeSystem_->setChecked(theme_ == 0);
    actThemeLight_->setChecked(theme_ == 1);
    actThemeDark_->setChecked(theme_ == 2);
    helpMenu_->setTitle(L("&Help"));
    actAddFolder_->setText(L("Add DDL folder..."));
    actAddFile_->setText(L("Add DDL files..."));
    actRun_->setText(L("Generate checks"));
    actOpenFolder_->setText(L("Open output folder"));
    actQuit_->setText(L("Exit"));
    actDocs_->setText(L("Documentation"));
    actIssue_->setText(L("Report a problem"));
    actAbout_->setText(L("About ddl2dq"));
    actEn_->setChecked(language() == Lang::En);
    actRu_->setChecked(language() == Lang::Ru);

    ddlBox_->setTitle(L("1. Table DDL"));
    dropHint_->setText(L("Drop folders or .sql / .ddl files with CREATE TABLE here"));
    addFolderBtn_->setText(L("Add folder..."));
    addFileBtn_->setText(L("Add files..."));
    removeBtn_->setToolTip(L("Remove the selected items (Delete)"));
    clearBtn_->setToolTip(L("Clear the list"));
    dialectLabel_->setText(L("Dialect"));
    dialect_->setItemText(0, L("detect automatically"));
    dialect_->setToolTip(L("For DDL without clear marks of the database (no ENGINE, no DISTRIBUTED BY)"));

    graphBox_->setTitle(L("2. Pipelines (optional)"));
    graphKind_->setItemText(0, L("No graph: checks from the DDL only"));
    graphKind_->setItemText(1, L("Folder with DAGs and SQL"));
    graphKind_->setItemText(2, L("dag2drawio JSON file"));
    updateGraphUi();

    rulesBox_->setTitle(L("3. Policy (optional)"));
    rules_->setToolTip(L("dq-rules.yml: thresholds, roles, keys and exceptions"));
    newRulesBtn_->setText(L("New dq-rules.yml..."));
    onlyLabel_->setText(L("Only tables"));
    only_->setToolTip(L("Comma separated, * and ? allowed. For example the tables changed in a pull request."));

    outBox_->setTitle(L("4. Output"));
    fmtSql_->setToolTip(L("One query per table with ok_* columns"));
    fmtDbt_->setToolTip(L("dbt sources with data tests"));
    fmtSoda_->setToolTip(L("SodaCL checks, one file per schema"));
    fmtMd_->setToolTip(L("Checklist for a pull request"));
    fmtHtml_->setToolTip(L("Report to read in a browser"));
    checkOnly_->setText(L("SQL returns only the ok_* columns (SQLCheckOperator)"));
    mdLangLabel_->setText(L("Checklist language"));
    outputLabel_->setText(L("Folder"));
    runBtn_->setText(L("Generate checks"));
    runBtn_->setToolTip("F5");

    folderBtn_->setText(L("Open folder"));
    browserBtn_->setText(L("Open in browser"));
    browserBtn_->setToolTip("dq-report.html");
    tabs_->setTabText(0, L("Report"));
    tabs_->setTabText(1, L("Tables"));
    tabs_->setTabText(2, L("Files"));
    tabs_->setTabText(3, L("Log"));
    const char* statNames[] = {"tables", "checks", "in SQL", "enforced by the DB", "DAGs", "skipped"};
    for (int i = 0; i < 6; ++i) statLbl_[i]->setText(L(statNames[i]));
    tables_->setHeaderLabels({L("Table"), L("Role"), L("DAG"), L("Checks"), L("In SQL")});
    copyFileBtn_->setText(L("Copy"));
    copyMdBtn_->setText(L("Copy Markdown for the pull request"));

    if (last_ && last_->ok) {
        onFinished(last_);
    } else {
        summary_->setText(L("Add the DDL of your tables and press \"Generate checks\"."));
        fillStats();
        tableDetails_->clear();
        const QString accent = themeAccent().name();
        report_->setHtml("<html><body style=\"margin: 28px 34px;\"><div style=\"font-size: 11pt;\">" +
                         QString(L("<h3>ddl2dq</h3>"
                                 "<p>Data quality checks from your DDL and pipeline graph.</p>"
                                 "<ol><li>Add CREATE TABLE files for ClickHouse, PostgreSQL or Greenplum.</li>"
                                 "<li>Optional: add the folder with your Airflow DAGs. Then ddl2dq knows which "
                                 "tables are sources and which are final marts, and how often they are loaded.</li>"
                                 "<li>Optional: a dq-rules.yml with your thresholds and keys.</li>"
                                 "<li>Press <b>Generate checks</b>.</li></ol>"
                                 "<p>The result: SQL for Airflow, dbt tests, SodaCL and a checklist for the "
                                 "pull request.</p>"))
                             .replace("<h3>", "<h3 style=\"font-size: 18pt; color: " + accent + ";\">") +
                         "</div></body></html>");
    }
    if (status_->text().isEmpty() || !last_) status_->setText(L("Ready"));
}

void MainWindow::updateGraphUi() {
    int kind = graphKind_->currentIndex();
    graphPath_->setEnabled(kind != 0);
    graphBtn_->setEnabled(kind != 0);
    if (kind == 0) {
        graphPath_->setPlaceholderText("");
        graphHelp_->setText(L("Without a graph every table gets the checks of a single table."));
    } else if (kind == 1) {
        graphPath_->setPlaceholderText(L("Folder with the DAG code"));
        graphHelp_->setText(L("The DAG code is read without running it: table roles (source, final), "
                              "direct copies, the schedule for the freshness SLA, and the values and joins of the SQL."));
    } else {
        graphPath_->setPlaceholderText("graph.json");
        graphHelp_->setText(L("Made by dag2drawio: dag2drawio PROJECT -f json -o graph.json"));
    }
}

void MainWindow::updatePlaceholder() { dropHint_->setVisible(inputs_->count() == 0); }

QStringList MainWindow::ddlInputs() const {
    QStringList out;
    for (int i = 0; i < inputs_->count(); ++i) out << inputs_->item(i)->data(Qt::UserRole).toString();
    return out;
}

void MainWindow::addInputs(const QStringList& paths) {
    QStringList have = ddlInputs();
    for (const auto& raw : paths) {
        QFileInfo fi(raw);
        if (!fi.exists()) continue;
        QString path = QDir::cleanPath(fi.absoluteFilePath());
        if (fi.isFile() && fi.suffix().toLower() == "json") {
            graphKind_->setCurrentIndex(2);
            graphPath_->setText(QDir::toNativeSeparators(path));
            continue;
        }
        if (fi.isFile() && isRulesFile(path)) {
            rules_->setText(QDir::toNativeSeparators(path));
            continue;
        }
        if (fi.isDir() && graphKind_->currentIndex() == 0 && hasPythonFiles(path)) {
            graphKind_->setCurrentIndex(1);
            graphPath_->setText(QDir::toNativeSeparators(path));
        }
        if (fi.isFile() && !isDdlFile(path)) continue;
        if (have.contains(path)) continue;
        have << path;
        // The name first: long paths are cut on the right.
        auto* item = new QListWidgetItem(fi.fileName() + QString::fromUtf8("   —   ") +
                                         QDir::toNativeSeparators(fi.absolutePath()));
        item->setData(Qt::UserRole, path);
        item->setIcon(style()->standardIcon(fi.isDir() ? QStyle::SP_DirIcon : QStyle::SP_FileIcon));
        item->setToolTip(QDir::toNativeSeparators(path));
        inputs_->addItem(item);
        lastDir_ = fi.isDir() ? path : fi.absolutePath();
    }
    updatePlaceholder();
    suggestOutput();
}

void MainWindow::clearInputs() {
    inputs_->clear();
    graphKind_->setCurrentIndex(0);
    graphPath_->clear();
    outputAuto_ = true;
    output_->clear();
    updatePlaceholder();
}

void MainWindow::suggestOutput() {
    if (!outputAuto_ && !output_->text().isEmpty()) return;
    QStringList in = ddlInputs();
    if (in.isEmpty()) return;
    QFileInfo fi(in.first());
    QString base = fi.isDir() ? fi.absoluteFilePath() : fi.absolutePath();
    output_->setText(QDir::toNativeSeparators(QDir(base).filePath("dq-checks")));
    outputAuto_ = true;
}

void MainWindow::pickDdlFolder() {
    QString dir = QFileDialog::getExistingDirectory(this, L("Folder with DDL"), lastDir_);
    if (!dir.isEmpty()) addInputs({dir});
}

void MainWindow::pickDdlFiles() {
    QStringList files = QFileDialog::getOpenFileNames(this, L("DDL files"), lastDir_,
                                                      L("SQL and DDL") + " (*.sql *.ddl);;" + L("All files") + " (*)");
    if (!files.isEmpty()) addInputs(files);
}

void MainWindow::pickGraph() {
    if (graphKind_->currentIndex() == 1) {
        QString dir = QFileDialog::getExistingDirectory(this, L("Folder with the DAG code"),
                                                        graphPath_->text().isEmpty() ? lastDir_ : graphPath_->text());
        if (!dir.isEmpty()) graphPath_->setText(QDir::toNativeSeparators(dir));
    } else {
        QString f = QFileDialog::getOpenFileName(this, L("dag2drawio JSON file"), lastDir_, "JSON (*.json)");
        if (!f.isEmpty()) graphPath_->setText(QDir::toNativeSeparators(f));
    }
}

void MainWindow::pickRules() {
    QString f = QFileDialog::getOpenFileName(this, "dq-rules.yml", rules_->text().isEmpty() ? lastDir_ : rules_->text(),
                                             "YAML (*.yml *.yaml);;" + L("All files") + " (*)");
    if (!f.isEmpty()) rules_->setText(QDir::toNativeSeparators(f));
}

void MainWindow::createRules() {
    QString start = QDir(lastDir_.isEmpty() ? QDir::homePath() : lastDir_).filePath("dq-rules.yml");
    QString f = QFileDialog::getSaveFileName(this, L("New dq-rules.yml"), start, "YAML (*.yml *.yaml)");
    if (f.isEmpty()) return;
    QFile file(f);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::warning(this, "ddl2dq", L("Cannot write the file:") + "\n" + QDir::toNativeSeparators(f));
        return;
    }
    file.write(kRulesTemplate);
    file.close();
    rules_->setText(QDir::toNativeSeparators(f));
    QDesktopServices::openUrl(QUrl::fromLocalFile(f));
}

void MainWindow::pickOutput() {
    QString dir = QFileDialog::getExistingDirectory(this, L("Output folder"),
                                                    output_->text().isEmpty() ? lastDir_ : output_->text());
    if (dir.isEmpty()) return;
    output_->setText(QDir::toNativeSeparators(dir));
    outputAuto_ = false;
}

void MainWindow::removeSelectedInputs() {
    qDeleteAll(inputs_->selectedItems());
    updatePlaceholder();
}

void MainWindow::openOutputFolder() {
    if (!lastFolder_.isEmpty()) QDesktopServices::openUrl(QUrl::fromLocalFile(lastFolder_));
}

bool MainWindow::collectOptions(dq::Options& opt, QString& error) {
    QStringList in = ddlInputs();
    if (in.isEmpty()) {
        error = L("Add at least one DDL file or folder.");
        return false;
    }
    for (const auto& p : in) opt.ddl.push_back(us(p));
    QString gpath = graphPath_->text().trimmed();
    if (graphKind_->currentIndex() != 0) {
        if (gpath.isEmpty()) {
            error = graphKind_->currentIndex() == 1 ? L("Choose the folder with the DAG code, or choose \"No graph\".")
                                                    : L("Choose the dag2drawio JSON file, or choose \"No graph\".");
            return false;
        }
        if (graphKind_->currentIndex() == 1) opt.projects.push_back(us(QDir::fromNativeSeparators(gpath)));
        else opt.graph = us(QDir::fromNativeSeparators(gpath));
    }
    QString rules = rules_->text().trimmed();
    if (!rules.isEmpty()) opt.rules = us(QDir::fromNativeSeparators(rules));
    for (const auto& t : only_->text().split(',', Qt::SkipEmptyParts)) {
        if (!t.trimmed().isEmpty()) opt.only.push_back(us(t.trimmed()));
    }
    static const dq::Dialect dialects[] = {dq::Dialect::Unknown, dq::Dialect::ClickHouse, dq::Dialect::Postgres,
                                           dq::Dialect::Greenplum};
    opt.dialect = dialects[std::max(0, dialect_->currentIndex())];
    opt.formats.clear();
    if (fmtSql_->isChecked()) opt.formats.push_back("sql");
    if (fmtDbt_->isChecked()) opt.formats.push_back("dbt");
    if (fmtSoda_->isChecked()) opt.formats.push_back("soda");
    if (fmtMd_->isChecked()) opt.formats.push_back("md");
    if (fmtHtml_->isChecked()) opt.formats.push_back("html");
    if (opt.formats.empty()) {
        error = L("Choose at least one output format.");
        return false;
    }
    opt.checkOnly = checkOnly_->isChecked();
    opt.lang = mdLang_->currentIndex() == 1 ? "ru" : "en";
    if (output_->text().trimmed().isEmpty()) suggestOutput();
    opt.output = us(QDir::fromNativeSeparators(output_->text().trimmed()));
    if (opt.output.empty()) {
        error = L("Choose the output folder.");
        return false;
    }
    return true;
}

void MainWindow::setBusy(bool busy) {
    runBtn_->setEnabled(!busy);
    actRun_->setEnabled(!busy);
    if (busy) {
        QApplication::setOverrideCursor(Qt::BusyCursor);
        status_->setText(L("Working..."));
    } else {
        QApplication::restoreOverrideCursor();
    }
}

void MainWindow::startRun() {
    if (worker_) return;
    dq::Options opt;
    QString error;
    if (!collectOptions(opt, error)) {
        QMessageBox::information(this, "ddl2dq", error);
        return;
    }
    saveSettings();
    log(L("Run: ") + QString::number(opt.ddl.size()) + L(" DDL inputs") +
        (opt.projects.empty() && opt.graph.empty() ? QString() : L(", with the pipeline graph")));
    setBusy(true);
    auto holder = std::make_shared<std::shared_ptr<RunOutput>>();
    std::string folder = opt.output;
    worker_ = QThread::create([opt, folder, holder]() { *holder = runChecks(opt, folder); });
    connect(worker_, &QThread::finished, this, [this, holder]() {
        worker_->deleteLater();
        worker_ = nullptr;
        setBusy(false);
        onFinished(*holder);
    });
    worker_->start();
}

QString MainWindow::roleText(const std::string& role) const {
    if (role == "source") return L("source");
    if (role == "final") return L("final");
    if (role == "intermediate") return L("intermediate");
    if (role == "temp") return L("temporary");
    return L("not in the graph");
}

void MainWindow::onFinished(std::shared_ptr<RunOutput> out) {
    if (!out) return;
    const bool fresh = out != last_;
    if (fresh) {
        for (const auto& l : out->log) log(qs(l));
        for (const auto& w : out->result.warnings) log(L("warning: ") + qs(w));
    }
    if (!out->ok) {
        if (fresh) {
            log(L("error: ") + qs(out->error));
            status_->setText(L("Error"));
            tabs_->setCurrentIndex(3);
            QMessageBox::warning(this, "ddl2dq", qs(out->error));
        }
        return;
    }
    last_ = out;
    lastFolder_ = qs(out->folder);
    folderBtn_->setEnabled(!lastFolder_.isEmpty());
    actOpenFolder_->setEnabled(!lastFolder_.isEmpty());
    bool htmlWritten = false;
    for (const auto& f : out->gen->files) htmlWritten |= f.format == "html";
    browserBtn_->setEnabled(!lastFolder_.isEmpty() && htmlWritten);
    const auto& r = out->result;
    const auto& plan = out->gen->plan;
    fillStats();

    QStringList notes;
    if (r.graphTables > 0) notes << L("Graph: %1 tables, %2 DAGs.").arg(r.graphTables).arg(r.dags);
    if (!lastFolder_.isEmpty()) notes << L("Files: %1").arg(QDir::toNativeSeparators(lastFolder_));
    if (!r.warnings.empty()) notes << L("Warnings: %1 (see Log).").arg(r.warnings.size());
    summary_->setText(notes.join("   ·   "));

    // Tables
    tables_->clear();
    QFont monoBold = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    monoBold.setBold(true);
    for (size_t i = 0; i < plan.tables.size(); ++i) {
        const auto& tp = plan.tables[i];
        QStringList dags;
        for (const auto* d : tp.dags) dags << qs(d->name) + (d->schedule.empty() ? QString() : "  (" + qs(d->schedule) + ")");
        int inSql = 0;
        for (const auto& c : tp.checks) inSql += !c.enforced;
        auto* item = new QTreeWidgetItem(QStringList() << qs(tp.name()) << roleText(tp.role) << dags.join(", ")
                                                       << QString::number(tp.checks.size()) << QString::number(inSql));
        item->setData(0, Qt::UserRole, static_cast<int>(i));
        item->setToolTip(0, qs(dq::dialectName(tp.table->dialect)) + "  " + qs(tp.table->file));
        item->setFont(0, monoBold);
        item->setForeground(1, roleColor(qs(tp.role)));
        QFont bold = item->font(1);
        bold.setBold(true);
        item->setFont(1, bold);
        item->setTextAlignment(3, Qt::AlignRight | Qt::AlignVCenter);
        item->setTextAlignment(4, Qt::AlignRight | Qt::AlignVCenter);
        tables_->addTopLevelItem(item);
    }
    for (int c = 1; c < 5; ++c) tables_->resizeColumnToContents(c);
    if (tables_->topLevelItemCount() > 0) {
        tables_->setCurrentItem(tables_->topLevelItem(0));
        showTable(0);
    } else {
        tableSql_->clear();
        tableDetails_->setHtml(L("<p>No table got checks.</p>") +
                               (plan.skipped.empty() ? QString() : L("<p>See the skipped tables on the Report tab.</p>")));
    }

    // Files
    int keepRow = files_->currentRow();
    files_->clear();
    for (const auto& f : out->gen->files) files_->addItem(qs(f.path));
    if (files_->count() > 0) files_->setCurrentRow(std::max(0, std::min(keepRow, files_->count() - 1)));
    else fileView_->clear();
    copyFileBtn_->setEnabled(files_->count() > 0);

    renderReport();
    copyMdBtn_->setEnabled(true);
    if (fresh) tabs_->setCurrentIndex(0);

    if (fresh) {
        QString where = lastFolder_.isEmpty() ? QString() : " " + L("to") + " " + QDir::toNativeSeparators(lastFolder_);
        log(L("Done in %1 s: %2 files written").arg(out->seconds, 0, 'f', 2).arg(r.written.size()) + where);
        status_->setText(L("Done: %1 files").arg(r.written.size()) + where);
    }
}

void MainWindow::fillStats() {
    const bool have = last_ && last_->ok && last_->gen;
    int values[6] = {0, 0, 0, 0, 0, 0};
    if (have) {
        const auto& r = last_->result;
        values[0] = r.tables;
        values[1] = r.checks;
        values[2] = r.sqlChecks;
        values[3] = r.checks - r.sqlChecks;
        values[4] = r.dags;
        values[5] = r.skipped;
    }
    for (int i = 0; i < 6; ++i) {
        statNum_[i]->setText(have ? QString::number(values[i]) : QString::fromUtf8("—"));
        // DAGs only when a graph was read.
        statFrame_[i]->setVisible(i != 4 || (have && last_->result.graphTables > 0));
    }
}

// The report on the first tab: the same HTML as dq-report.html, in the theme of the app.
void MainWindow::renderReport() {
    if (!last_ || !last_->ok || !last_->gen) return;
    dq::EmitOptions eo;
    eo.lang = language() == Lang::Ru ? "ru" : "en";
    eo.version = dq::kVersion;
    bool sqlWritten = false;
    for (const auto& f : last_->gen->files) sqlWritten |= f.format == "sql";
    int pos = report_->verticalScrollBar() ? report_->verticalScrollBar()->value() : 0;
    QString html = qs(dq::emitHtml(last_->gen->plan, eo, sqlWritten ? "sql" : "", themeIsDark() ? "dark" : "light"));
    // The window shows the summary cards above the tabs already.
    int a = html.indexOf("<!--stats-->");
    int b = html.indexOf("<!--/stats-->");
    if (a >= 0 && b > a) html.remove(a, b - a);
    report_->setHtml(html);
    report_->verticalScrollBar()->setValue(pos);
}

void MainWindow::showTable(int index) {
    if (!last_ || !last_->gen || index < 0 || index >= static_cast<int>(last_->gen->plan.tables.size())) {
        tableSql_->clear();
        return;
    }
    const auto& tp = last_->gen->plan.tables[static_cast<size_t>(index)];
    dq::Plan one;
    one.tables.push_back(tp);
    dq::EmitOptions eo;
    eo.lang = language() == Lang::Ru ? "ru" : "en";
    QString html = qs(dq::emitHtml(one, eo, "", themeIsDark() ? "dark" : "light", false));
    html.replace("</body>", "<p class=\"sub\">DDL: <code>" + QDir::toNativeSeparators(qs(tp.table->file)).toHtmlEscaped() +
                                ":" + QString::number(tp.table->line) + "</code></p></body>");
    tableDetails_->setHtml(html);
    dq::EmitOptions so;
    so.checkOnly = checkOnly_->isChecked();
    so.version = dq::kVersion;
    std::string sql = dq::emitSql(tp, so);
    tableSql_->setPlainText(sql.empty() ? L("-- Every check of this table is enforced by the database: no SQL needed.")
                                        : qs(sql));
}

void MainWindow::showFile(int index) {
    if (!last_ || !last_->gen || index < 0 || index >= static_cast<int>(last_->gen->files.size())) {
        fileView_->clear();
        return;
    }
    const auto& f = last_->gen->files[static_cast<size_t>(index)];
    fileHl_->setMode(f.format == "sql"                         ? Highlighter::Mode::Sql
                     : f.format == "dbt" || f.format == "soda" ? Highlighter::Mode::Yaml
                                                               : Highlighter::Mode::Plain);
    fileView_->setPlainText(qs(f.text));
}

void MainWindow::copyCurrentFile() {
    QApplication::clipboard()->setText(fileView_->toPlainText());
    status_->setText(L("Copied to the clipboard"));
}

void MainWindow::copyChecklist() {
    if (!last_ || !last_->gen) return;
    dq::EmitOptions eo;
    eo.lang = mdLang_->currentIndex() == 1 ? "ru" : "en";
    eo.version = dq::kVersion;
    QApplication::clipboard()->setText(qs(dq::emitMarkdown(last_->gen->plan, eo, "")));
    status_->setText(L("Checklist copied: paste it into the pull request comment"));
}

void MainWindow::log(const QString& line) {
    log_->appendPlainText(QDateTime::currentDateTime().toString("HH:mm:ss") + "  " + line);
}

void MainWindow::showAbout() {
    QMessageBox::about(
        this, L("About ddl2dq"),
        QString("<h3>ddl2dq %1</h3><p>%2</p><p><a href=\"%3\">%3</a></p><p>%4</p>")
            .arg(qs(dq::kVersion), L("Data quality checks from DDL and the pipeline graph: SQL, dbt, SodaCL "
                                     "and a checklist for pull requests. Works offline, reads files only."),
                 kRepoUrl, L("MIT License. Uses the analysis core of dag2drawio.")));
}

void MainWindow::setTheme(int mode) {
    theme_ = std::min(2, std::max(0, mode));
    QSettings().setValue("theme", theme_);
    bool dark = applyTheme(static_cast<ThemeMode>(theme_));
    tableSqlHl_->setDark(dark);
    fileHl_->setDark(dark);
    retranslate();  // also redraws the report and the table view in the new colors
}

void MainWindow::setLanguage(int lang) {
    gui::setLanguage(lang == 1 ? Lang::Ru : Lang::En);
    QSettings().setValue("language", lang == 1 ? "ru" : "en");
    retranslate();
}

// ---------------------------------------------------------------------------
// Drag and drop, settings, close
// ---------------------------------------------------------------------------
void MainWindow::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData()->hasUrls()) event->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent* event) {
    QStringList paths;
    for (const auto& url : event->mimeData()->urls()) {
        if (url.isLocalFile()) paths << url.toLocalFile();
    }
    addInputs(paths);
    event->acceptProposedAction();
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (worker_) worker_->wait();
    saveSettings();
    event->accept();
}

void MainWindow::loadSettings() {
    QSettings s;
    theme_ = std::min(2, std::max(0, s.value("theme", 0).toInt()));
    tableSqlHl_->setDark(themeIsDark());
    fileHl_->setDark(themeIsDark());
    restoreGeometry(s.value("geometry").toByteArray());
    if (s.contains("split")) mainSplit_->restoreState(s.value("split").toByteArray());
    QStringList in = s.value("inputs").toStringList();
    QStringList existing;
    for (const auto& p : in) {
        if (QFileInfo::exists(p)) existing << p;
    }
    graphKind_->setCurrentIndex(std::min(2, std::max(0, s.value("graphKind", 0).toInt())));
    graphPath_->setText(s.value("graphPath").toString());
    rules_->setText(s.value("rules").toString());
    only_->setText(s.value("only").toString());
    dialect_->setCurrentIndex(std::min(3, std::max(0, s.value("dialect", 0).toInt())));
    QStringList formats = s.value("formats", QStringList{"sql", "dbt", "soda", "md", "html"}).toStringList();
    fmtSql_->setChecked(formats.contains("sql"));
    fmtDbt_->setChecked(formats.contains("dbt"));
    fmtSoda_->setChecked(formats.contains("soda"));
    fmtMd_->setChecked(formats.contains("md"));
    fmtHtml_->setChecked(formats.contains("html"));
    checkOnly_->setChecked(s.value("checkOnly", false).toBool());
    int mdLang = s.value("mdLang", -1).toInt();
    mdLang_->setCurrentIndex(mdLang >= 0 ? std::min(1, mdLang) : (language() == Lang::Ru ? 1 : 0));
    lastDir_ = s.value("lastDir").toString();
    outputAuto_ = s.value("outputAuto", true).toBool();
    output_->setText(s.value("output").toString());
    // Inputs last: adding them must not change the saved graph and output choice.
    int kind = graphKind_->currentIndex();
    QString gpath = graphPath_->text();
    addInputs(existing);
    graphKind_->setCurrentIndex(kind);
    graphPath_->setText(gpath);
    if (!outputAuto_) output_->setText(s.value("output").toString());
}

void MainWindow::saveSettings() {
    QSettings s;
    s.setValue("geometry", saveGeometry());
    s.setValue("split", mainSplit_->saveState());
    s.setValue("inputs", ddlInputs());
    s.setValue("graphKind", graphKind_->currentIndex());
    s.setValue("graphPath", graphPath_->text());
    s.setValue("rules", rules_->text());
    s.setValue("only", only_->text());
    s.setValue("dialect", dialect_->currentIndex());
    QStringList formats;
    if (fmtSql_->isChecked()) formats << "sql";
    if (fmtDbt_->isChecked()) formats << "dbt";
    if (fmtSoda_->isChecked()) formats << "soda";
    if (fmtMd_->isChecked()) formats << "md";
    if (fmtHtml_->isChecked()) formats << "html";
    s.setValue("formats", formats);
    s.setValue("checkOnly", checkOnly_->isChecked());
    s.setValue("mdLang", mdLang_->currentIndex());
    s.setValue("lastDir", lastDir_);
    s.setValue("outputAuto", outputAuto_);
    s.setValue("output", output_->text());
}

// ---------------------------------------------------------------------------
// Automatic test
// ---------------------------------------------------------------------------
int MainWindow::selfTest(const QStringList& ddl, const QString& project, const QString& graph, const QString& rules,
                         const QString& output) {
    inputs_->clear();
    graphKind_->setCurrentIndex(0);
    addInputs(ddl);
    if (!project.isEmpty()) {
        graphKind_->setCurrentIndex(1);
        graphPath_->setText(project);
    } else if (!graph.isEmpty()) {
        graphKind_->setCurrentIndex(2);
        graphPath_->setText(graph);
    } else {
        graphKind_->setCurrentIndex(0);
    }
    rules_->setText(rules);
    output_->setText(output);
    outputAuto_ = false;
    dq::Options opt;
    QString error;
    if (!collectOptions(opt, error)) {
        std::fprintf(stderr, "self-test: %s\n", us(error).c_str());
        return 2;
    }
    auto out = runChecks(opt, opt.output);
    onFinished(out);
    if (!out->ok) {
        std::fprintf(stderr, "self-test: %s\n", out->error.c_str());
        return 1;
    }
    // Every view must have content; switch the language to check both translations.
    bool ok = tables_->topLevelItemCount() > 0 && files_->count() > 0 && !report_->toPlainText().isEmpty() &&
              !tableSql_->toPlainText().isEmpty() && !out->result.written.empty();
    const Lang was = language();
    setLanguage(was == Lang::Ru ? 0 : 1);
    ok = ok && tables_->topLevelItemCount() > 0 && !report_->toPlainText().isEmpty();
    setLanguage(was == Lang::Ru ? 1 : 0);
    for (int i = 0; i < files_->count(); ++i) files_->setCurrentRow(i);
    std::printf("self-test: %d tables, %d files, %s\n", tables_->topLevelItemCount(), files_->count(),
                ok ? "ok" : "FAILED");
    return ok ? 0 : 1;
}

int MainWindow::screenshot(const QString& png) {
    resize(1360, 820);
    mainSplit_->setSizes({420, 940});
    show();
    QApplication::processEvents();
    if (tables_->topLevelItemCount() > 1) tables_->setCurrentItem(tables_->topLevelItem(2 % tables_->topLevelItemCount()));
    bool ok = true;
    const QString base = png.endsWith(".png") ? png.left(png.size() - 4) : png;
    const QString names[] = {base + ".png", base + "-tables.png", base + "-files.png"};
    for (int tab = 0; tab < 3; ++tab) {
        tabs_->setCurrentIndex(tab);
        if (tab == 2 && files_->count() > 0) files_->setCurrentRow(0);
        QApplication::processEvents();
        ok = grab().save(names[tab]) && ok;
    }
    return ok ? 0 : 1;
}

}  // namespace gui

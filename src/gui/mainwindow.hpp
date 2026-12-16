// SPDX-License-Identifier: MIT
// Main window of the ddl2dq desktop app.
#pragma once

#include <QMainWindow>
#include <QString>
#include <QStringList>
#include <memory>
#include <string>
#include <vector>

#include "app.hpp"

class QAction;
class QCheckBox;
class QComboBox;
class QGroupBox;
class QLabel;
class QLineEdit;
class QFrame;
class QListWidget;
class QMenu;
class QPlainTextEdit;
class QPushButton;
class QScrollArea;
class QSplitter;
class QTabWidget;
class QTextBrowser;
class QThread;
class QToolButton;
class QTreeWidget;

namespace gui {

class Highlighter;

// Result of one run, made in a worker thread.
struct RunOutput {
    bool ok = false;
    std::string error;
    dq::RunResult result;
    std::unique_ptr<dq::Generated> gen;
    std::vector<std::string> log;
    std::string folder;  // where the files were written ("" if not written)
    double seconds = 0;
};

// Reads, plans, renders and (when `folder` is not empty) writes. Safe to call from any thread.
std::shared_ptr<RunOutput> runChecks(const dq::Options& opt, const std::string& folder);

class MainWindow : public QMainWindow {
public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    // Adds DDL files or folders; .json goes to the graph, .yml/.yaml to the rules.
    void addInputs(const QStringList& paths);
    // Empties the DDL list and the graph choice (for paths given on the command line).
    void clearInputs();
    void startRun();

    // Runs synchronously, fills the window and writes to `output`. Used by the automatic GUI test.
    // Returns 0 on success.
    int selfTest(const QStringList& ddl, const QString& project, const QString& graph, const QString& rules,
                 const QString& output);

    // Saves pictures of the window after selfTest: PNG with the Tables tab, and "-checklist" / "-files"
    // variants for the other tabs. Returns 0 on success.
    int screenshot(const QString& png);

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private:
    void buildUi();
    void buildMenus();
    void retranslate();
    void loadSettings();
    void saveSettings();
    void setLanguage(int lang);
    void setTheme(int mode);
    void renderReport();
    void fillStats();

    bool collectOptions(dq::Options& opt, QString& error);
    QStringList ddlInputs() const;
    void suggestOutput();
    void updateGraphUi();
    void updatePlaceholder();

    void pickDdlFolder();
    void pickDdlFiles();
    void pickGraph();
    void pickRules();
    void createRules();
    void pickOutput();
    void removeSelectedInputs();
    void openOutputFolder();
    void showAbout();

    void onFinished(std::shared_ptr<RunOutput> out);
    void showTable(int index);
    void showFile(int index);
    void copyCurrentFile();
    void copyChecklist();
    void log(const QString& line);
    void setBusy(bool busy);
    QString roleText(const std::string& role) const;

    // 1. DDL
    QGroupBox* ddlBox_ = nullptr;
    QListWidget* inputs_ = nullptr;
    QLabel* dropHint_ = nullptr;
    QPushButton* addFolderBtn_ = nullptr;
    QPushButton* addFileBtn_ = nullptr;
    QToolButton* removeBtn_ = nullptr;
    QToolButton* clearBtn_ = nullptr;
    QLabel* dialectLabel_ = nullptr;
    QComboBox* dialect_ = nullptr;
    // 2. Graph
    QGroupBox* graphBox_ = nullptr;
    QComboBox* graphKind_ = nullptr;
    QLineEdit* graphPath_ = nullptr;
    QToolButton* graphBtn_ = nullptr;
    QLabel* graphHelp_ = nullptr;
    // 3. Policy
    QGroupBox* rulesBox_ = nullptr;
    QLineEdit* rules_ = nullptr;
    QToolButton* rulesBtn_ = nullptr;
    QPushButton* newRulesBtn_ = nullptr;
    QLabel* onlyLabel_ = nullptr;
    QLineEdit* only_ = nullptr;
    // 4. Output
    QGroupBox* outBox_ = nullptr;
    QCheckBox* fmtSql_ = nullptr;
    QCheckBox* fmtDbt_ = nullptr;
    QCheckBox* fmtSoda_ = nullptr;
    QCheckBox* fmtMd_ = nullptr;
    QCheckBox* fmtHtml_ = nullptr;
    QCheckBox* checkOnly_ = nullptr;
    QLabel* mdLangLabel_ = nullptr;
    QComboBox* mdLang_ = nullptr;
    QLabel* outputLabel_ = nullptr;
    QLineEdit* output_ = nullptr;
    QToolButton* outputBtn_ = nullptr;
    QPushButton* runBtn_ = nullptr;
    // Right side
    QScrollArea* leftScroll_ = nullptr;
    QLabel* summary_ = nullptr;
    QFrame* statFrame_[6] = {};
    QLabel* statNum_[6] = {};
    QLabel* statLbl_[6] = {};
    QPushButton* folderBtn_ = nullptr;
    QPushButton* browserBtn_ = nullptr;
    QTabWidget* tabs_ = nullptr;
    QTreeWidget* tables_ = nullptr;
    QTextBrowser* tableDetails_ = nullptr;
    QPlainTextEdit* tableSql_ = nullptr;
    QListWidget* files_ = nullptr;
    QPlainTextEdit* fileView_ = nullptr;
    QPushButton* copyFileBtn_ = nullptr;
    QTextBrowser* report_ = nullptr;
    QPushButton* copyMdBtn_ = nullptr;
    QPlainTextEdit* log_ = nullptr;
    QLabel* status_ = nullptr;
    QSplitter* mainSplit_ = nullptr;
    Highlighter* tableSqlHl_ = nullptr;
    Highlighter* fileHl_ = nullptr;
    // Menus
    QMenu* fileMenu_ = nullptr;
    QMenu* langMenu_ = nullptr;
    QMenu* themeMenu_ = nullptr;
    QAction* actThemeSystem_ = nullptr;
    QAction* actThemeLight_ = nullptr;
    QAction* actThemeDark_ = nullptr;
    QMenu* helpMenu_ = nullptr;
    QAction* actAddFolder_ = nullptr;
    QAction* actAddFile_ = nullptr;
    QAction* actRun_ = nullptr;
    QAction* actOpenFolder_ = nullptr;
    QAction* actQuit_ = nullptr;
    QAction* actRu_ = nullptr;
    QAction* actEn_ = nullptr;
    QAction* actDocs_ = nullptr;
    QAction* actIssue_ = nullptr;
    QAction* actAbout_ = nullptr;

    QThread* worker_ = nullptr;
    std::shared_ptr<RunOutput> last_;
    QString lastFolder_;
    QString lastDir_;
    bool outputAuto_ = true;
    int theme_ = 0;  // ThemeMode
};

}  // namespace gui

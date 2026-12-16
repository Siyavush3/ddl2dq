// SPDX-License-Identifier: MIT
// ddl2dq desktop application (Qt Widgets).
#include <QApplication>
#include <QDir>
#include <QIcon>
#include <QSettings>
#include <QStringList>
#include <QTimer>
#include <cstdio>

#include "app.hpp"
#include "i18n.hpp"
#include "mainwindow.hpp"
#include "theme.hpp"

namespace {

// Removes "--name value" from args and returns the value ("" if absent).
QString takeOption(QStringList& args, const QString& name) {
    int pos = args.indexOf(name);
    if (pos < 0 || pos + 1 >= args.size()) return QString();
    QString value = args.at(pos + 1);
    args.removeAt(pos + 1);
    args.removeAt(pos);
    return value;
}

}  // namespace

int main(int argc, char** argv) {
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    QCoreApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    QCoreApplication::setAttribute(Qt::AA_UseHighDpiPixmaps);
#endif
    QApplication app(argc, argv);
    QApplication::setOrganizationName("ddl2dq");
    QApplication::setApplicationName("ddl2dq");
    QApplication::setApplicationVersion(QString::fromUtf8(dq::kVersion));
    QApplication::setWindowIcon(QIcon(":/ddl2dq/app.png"));

    QStringList args = QApplication::arguments();
    args.removeFirst();
    // Options that may stand anywhere: --lang ru|en and --theme light|dark for this run.
    QString langArg = takeOption(args, "--lang");
    QString themeArg = takeOption(args, "--theme");
    const bool selfTest = !args.isEmpty() && args.first() == "--self-test";
    if (selfTest) {
        // Start from the default settings, not from the ones the user saved.
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, QDir::temp().filePath("ddl2dq-self-test"));
    }

    QSettings settings;
    gui::applyTheme(static_cast<gui::ThemeMode>(qBound(0, settings.value("theme", 0).toInt(), 2)));
    QString lang = settings.value("language").toString();
    if (lang == "ru") gui::setLanguage(gui::Lang::Ru);
    else if (lang == "en") gui::setLanguage(gui::Lang::En);
    else gui::setLanguage(gui::systemLanguage());
    if (themeArg == "dark") gui::applyTheme(gui::ThemeMode::Dark);
    else if (themeArg == "light") gui::applyTheme(gui::ThemeMode::Light);
    if (!langArg.isEmpty()) gui::setLanguage(langArg == "ru" ? gui::Lang::Ru : gui::Lang::En);

    if (!args.isEmpty() && (args.first() == "--version" || args.first() == "-v")) {
        std::printf("ddl2dq %s\n", dq::kVersion);
        return 0;
    }
    // ddl2dq-gui --self-test <output> <ddl>... [--project DIR] [--graph FILE] [--rules FILE] [--screenshot PNG]
    if (selfTest) {
        args.removeFirst();
        QString project = takeOption(args, "--project");
        QString graph = takeOption(args, "--graph");
        QString rules = takeOption(args, "--rules");
        QString shot = takeOption(args, "--screenshot");
        if (args.size() < 2) {
            std::fprintf(stderr,
                         "usage: ddl2dq-gui --self-test <output> <ddl>... [--project DIR] [--graph FILE] [--rules FILE]\n"
                         "       [--screenshot PNG]\n");
            return 2;
        }
        gui::MainWindow w;
        QString output = args.takeFirst();
        int rc = w.selfTest(args, project, graph, rules, output);
        if (rc == 0 && !shot.isEmpty()) rc = w.screenshot(shot);
        return rc;
    }

    gui::MainWindow w;
    w.show();
    // Paths from the command line (for example from the Explorer context menu) are added at once.
    QStringList paths;
    for (const auto& a : args) {
        if (!a.startsWith("--")) paths << a;
    }
    if (!paths.isEmpty()) {
        w.clearInputs();
        w.addInputs(paths);
        QTimer::singleShot(200, &w, [&w]() { w.startRun(); });
    }
    return QApplication::exec();
}

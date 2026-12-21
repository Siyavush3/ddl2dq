// SPDX-License-Identifier: MIT
#include "i18n.hpp"

#include <QHash>
#include <QLocale>

namespace gui {

namespace {

Lang gLang = Lang::En;

const QHash<QString, QString>& russian() {
    static const QHash<QString, QString> t = [] {
        QHash<QString, QString> m;
        auto add = [&m](const char* en, const char* ru) { m.insert(QString::fromUtf8(en), QString::fromUtf8(ru)); };
        // Menus
        add("&File", "&Файл");
        add("&Language", "&Язык");
        add("&Help", "&Справка");
        add("&Theme", "&Тема");
        add("As in the system", "Как в системе");
        add("Light", "Светлая");
        add("Dark", "Тёмная");
        add("Add DDL folder...", "Добавить папку с DDL...");
        add("Add DDL files...", "Добавить файлы DDL...");
        add("Generate checks", "Сгенерировать проверки");
        add("Open output folder", "Открыть папку с результатом");
        add("Exit", "Выход");
        add("Documentation", "Документация");
        add("Report a problem", "Сообщить о проблеме");
        add("About ddl2dq", "О программе ddl2dq");
        // 1. DDL
        add("1. Table DDL", "1. DDL таблиц");
        add("Drop folders or .sql / .ddl files with CREATE TABLE here",
            "Перетащите сюда папки или файлы .sql / .ddl с CREATE TABLE");
        add("Add folder...", "Добавить папку...");
        add("Add files...", "Добавить файлы...");
        add("Remove the selected items (Delete)", "Убрать выбранные (Delete)");
        add("Clear the list", "Очистить список");
        add("Dialect", "Диалект");
        add("detect automatically", "определить автоматически");
        add("For DDL without clear marks of the database (no ENGINE, no DISTRIBUTED BY)",
            "Для DDL без явных признаков базы (нет ENGINE, нет DISTRIBUTED BY)");
        add("Folder with DDL", "Папка с DDL");
        add("DDL files", "Файлы DDL");
        add("SQL and DDL", "SQL и DDL");
        add("All files", "Все файлы");
        // 2. Graph
        add("2. Pipelines (optional)", "2. Пайплайны (необязательно)");
        add("No graph: checks from the DDL only", "Без графа: проверки только по DDL");
        add("Folder with DAGs and SQL", "Папка с DAG и SQL");
        add("dag2drawio JSON file", "JSON-файл dag2drawio");
        add("Without a graph every table gets the checks of a single table.",
            "Без графа каждая таблица получает проверки одной таблицы.");
        add("Folder with the DAG code", "Папка с кодом DAG");
        add("The DAG code is read without running it: table roles (source, final), direct copies, the schedule "
            "for the freshness SLA, and the values and joins of the SQL.",
            "Код DAG читается без запуска: роли таблиц (источник, витрина), прямые копии, расписание для SLA "
            "свежести, значения и join-ы из SQL.");
        add("Made by dag2drawio: dag2drawio PROJECT -f json -o graph.json",
            "Делается в dag2drawio: dag2drawio ПРОЕКТ -f json -o graph.json");
        // 3. Policy
        add("3. Policy (optional)", "3. Политика (необязательно)");
        add("dq-rules.yml: thresholds, roles, keys and exceptions", "dq-rules.yml: пороги, роли, ключи и исключения");
        add("New dq-rules.yml...", "Новый dq-rules.yml...");
        add("New dq-rules.yml", "Новый dq-rules.yml");
        add("Cannot write the file:", "Не удалось записать файл:");
        add("Only tables", "Только таблицы");
        add("Comma separated, * and ? allowed. For example the tables changed in a pull request.",
            "Через запятую, можно * и ?. Например, таблицы, которые меняются в MR.");
        // 4. Output
        add("4. Output", "4. Результат");
        add("One query per table with ok_* columns", "Один запрос на таблицу с колонками ok_*");
        add("dbt sources with data tests", "dbt sources с тестами");
        add("SodaCL checks, one file per schema", "Проверки SodaCL, файл на схему");
        add("Checklist for a pull request", "Чек-лист для MR/PR");
        add("Report to read in a browser", "Отчёт для чтения в браузере");
        add("SQL returns only the ok_* columns (SQLCheckOperator)", "SQL возвращает только колонки ok_* (SQLCheckOperator)");
        add("Checklist language", "Язык чек-листа");
        add("Folder", "Папка");
        add("Output folder", "Папка для результата");
        // Results
        add("Open folder", "Открыть папку");
        add("Open in browser", "Открыть в браузере");
        add("Report", "Отчёт");
        add("tables", "таблиц");
        add("checks", "проверок");
        add("in SQL", "в SQL");
        add("enforced by the DB", "гарантирует БД");
        add("DAGs", "DAG");
        add("skipped", "пропущено");
        add("Files: %1", "Файлы: %1");
        add("Copy Markdown for the pull request", "Копировать Markdown для MR");
        add("<p>See the skipped tables on the Report tab.</p>", "<p>Пропущенные таблицы и причины — на вкладке «Отчёт».</p>");
        add("Tables", "Таблицы");
        add("Files", "Файлы");
        add("Checklist", "Чек-лист");
        add("Log", "Журнал");
        add("Table", "Таблица");
        add("Role", "Роль");
        add("DAG", "DAG");
        add("Checks", "Проверки");
        add("In SQL", "В SQL");
        add("Copy", "Копировать");
        add("Copy Markdown", "Копировать Markdown");
        add("Add the DDL of your tables and press \"Generate checks\".",
            "Добавьте DDL таблиц и нажмите «Сгенерировать проверки».");
        add("<h3>ddl2dq</h3>"
            "<p>Data quality checks from your DDL and pipeline graph.</p>"
            "<ol><li>Add CREATE TABLE files for ClickHouse, PostgreSQL or Greenplum.</li>"
            "<li>Optional: add the folder with your Airflow DAGs. Then ddl2dq knows which "
            "tables are sources and which are final marts, and how often they are loaded.</li>"
            "<li>Optional: a dq-rules.yml with your thresholds and keys.</li>"
            "<li>Press <b>Generate checks</b>.</li></ol>"
            "<p>The result: SQL for Airflow, dbt tests, SodaCL and a checklist for the "
            "pull request.</p>",
            "<h3>ddl2dq</h3>"
            "<p>Проверки качества данных из DDL и графа пайплайнов.</p>"
            "<ol><li>Добавьте файлы CREATE TABLE для ClickHouse, PostgreSQL или Greenplum.</li>"
            "<li>Необязательно: папку с DAG-ами Airflow. Тогда ddl2dq знает, какие таблицы — источники, "
            "какие — итоговые витрины, и как часто они грузятся.</li>"
            "<li>Необязательно: dq-rules.yml с вашими порогами и ключами.</li>"
            "<li>Нажмите <b>Сгенерировать проверки</b>.</li></ol>"
            "<p>Результат: SQL для Airflow, тесты dbt, SodaCL и чек-лист для MR.</p>");
        add("Ready", "Готово к работе");
        add("Working...", "Работаю...");
        add("Run: ", "Запуск: ");
        add(" DDL inputs", " входов DDL");
        add(", with the pipeline graph", ", с графом пайплайнов");
        add("Add at least one DDL file or folder.", "Добавьте хотя бы один файл или папку с DDL.");
        add("Choose the folder with the DAG code, or choose \"No graph\".",
            "Выберите папку с кодом DAG или вариант «Без графа».");
        add("Choose the dag2drawio JSON file, or choose \"No graph\".",
            "Выберите JSON-файл dag2drawio или вариант «Без графа».");
        add("Choose at least one output format.", "Выберите хотя бы один формат.");
        add("Choose the output folder.", "Выберите папку для результата.");
        // Roles
        add("source", "источник");
        add("final", "витрина");
        add("intermediate", "промежуточная");
        add("temporary", "временная");
        add("not in the graph", "нет в графе");
        // Run result
        add("warning: ", "предупреждение: ");
        add("error: ", "ошибка: ");
        add("Error", "Ошибка");
        add("Tables: %1, checks: %2 (%3 in SQL, %4 enforced by the database). Skipped: %5.",
            "Таблиц: %1, проверок: %2 (%3 в SQL, %4 гарантирует сама БД). Пропущено: %5.");
        add("Graph: %1 tables, %2 DAGs.", "Граф: таблиц %1, DAG %2.");
        add("Warnings: %1 (see Log).", "Предупреждений: %1 (см. Журнал).");
        add("<p>No table got checks.</p>", "<p>Ни одна таблица не получила проверок.</p>");
        add("<p>See the skipped tables on the Checklist tab.</p>",
            "<p>Пропущенные таблицы и причины — на вкладке «Чек-лист».</p>");
        add("to", "в");
        add("Done in %1 s: %2 files written", "Готово за %1 с: записано файлов: %2");
        add("Done: %1 files", "Готово: файлов %1");
        add("DDL", "DDL");
        add("-- Every check of this table is enforced by the database: no SQL needed.",
            "-- Все проверки этой таблицы гарантирует сама БД: SQL не нужен.");
        add("Copied to the clipboard", "Скопировано в буфер обмена");
        add("Checklist copied: paste it into the pull request comment",
            "Чек-лист скопирован: вставьте его в комментарий к MR");
        // About
        add("Data quality checks from DDL and the pipeline graph: SQL, dbt, SodaCL and a checklist for pull requests. "
            "Works offline, reads files only.",
            "Проверки качества данных из DDL и графа пайплайнов: SQL, dbt, SodaCL и чек-лист для MR. "
            "Работает без сети, только читает файлы.");
        add("MIT License. Uses the analysis core of dag2drawio.", "Лицензия MIT. Использует ядро разбора dag2drawio.");
        return m;
    }();
    return t;
}

}  // namespace

void setLanguage(Lang lang) { gLang = lang; }
Lang language() { return gLang; }

Lang systemLanguage() {
    switch (QLocale::system().language()) {
        case QLocale::Russian:
        case QLocale::Belarusian:
        case QLocale::Ukrainian:
        case QLocale::Kazakh:
        case QLocale::Uzbek:
            return Lang::Ru;
        default:
            return Lang::En;
    }
}

QString L(const char* en) {
    QString key = QString::fromUtf8(en);
    if (gLang == Lang::Ru) {
        auto it = russian().constFind(key);
        if (it != russian().constEnd()) return it.value();
    }
    return key;
}

}  // namespace gui

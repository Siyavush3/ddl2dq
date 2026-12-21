# Форматы вывода и как их подключить

`-f` выбирает форматы через запятую: `sql`, `dbt`, `soda`, `md`, `html`. По
умолчанию пишутся все пять в папку `-o` (по умолчанию `dq-checks`). С `-o -` один
формат печатается в stdout.

## SQL

Файл `sql/<schema.table>.sql` на каждую таблицу, у которой есть проверки
для SQL. Запрос читает таблицу один раз:

```sql
WITH m AS (
    SELECT count() AS total_rows, countIf(order_id = 0) AS empty_order_id, ...
    FROM dm.orders WHERE order_date >= today() - 1
)
SELECT *, total_rows > 0 AS ok_not_empty, empty_order_id = 0 AS ok_empty_order_id, ...
FROM m;
```

- Колонки-метрики: числа (строк, NULL, заглушек, часов отставания).
- Колонки `ok_*`: результат каждой проверки, `1`/`true` — хорошо.
- Колонки `warn_*`: предупреждения (новые значения, справочники, значения,
  которые код обработает через `ELSE`). Данные могут быть неверны, но
  загрузка не упадёт. `*_sample` показывает до 10 таких значений (в
  PostgreSQL и Greenplum — одно).
- С `--check-only` запрос возвращает только `ok_*`, без предупреждений. Это
  формат `SQLCheckOperator`: задача падает, если хотя бы одно значение ложно.

Пример в Airflow:

```python
from airflow.providers.common.sql.operators.sql import SQLCheckOperator

SQLCheckOperator(task_id="dq_dm_orders", conn_id="clickhouse", sql="dq/dm.orders.sql")
```

Без `--check-only` результат удобно писать в таблицу с историей метрик и
строить по ней дашборд.

Проверки, которые гарантирует сама база, перечислены в комментарии в начале
файла, но в запросе их нет.

## dbt

`dbt/dq_sources.yml` — файл `sources` для dbt с тестами. Положите его в папку
`models/` и запустите `dbt test --select source:*` и `dbt source freshness`.

Нужен пакет `dbt_utils` (`at_least_one`, `unique_combination_of_columns`,
`not_null_proportion`, `expression_is_true`). Для dbt старше 1.8 замените
`data_tests` на `tests`.

`unknown_values` становится `accepted_values`, `orphan_values` —
`relationships` (если справочник тоже есть в файле); у предупреждений
`config: severity: warn`. Проверки, которых нет среди стандартных тестов
dbt (`unmerged`, `row_count_diff`, `volume`, `new_values`), указаны в
комментарии у таблицы: для них используйте SQL-файл.

## SodaCL

`soda/<schema>.yml` — по файлу на схему. Источник данных Soda должен
указывать на эту схему:

```
soda scan -d dm -c configuration.yml soda/dm.yml
```

Используются `row_count`, `schema`, `duplicate_count`, `missing_count`/
`missing_percent`, `invalid_count`/`invalid_percent` (заглушки и допустимые
значения), `freshness`.

## Markdown

`dq-checklist.md` — чек-лист для комментария к MR/PR: сводка, таблица
(роль, DAG, число проверок, ссылка на SQL), пункты по каждой таблице с
причиной, что не проверяется и почему, пропущенные таблицы.

`--lang ru` — на русском (и чек-лист, и причины проверок). В CI удобно делать так:

```
ddl2dq ddl/ -g graph.json -f md -o - --lang ru --tables "$(changed_tables)" > dq.md
```

где `changed_tables` — список таблиц, чей DDL изменился в MR, через запятую.

## HTML-отчёт

`dq-report.html` — тот же отчёт, что на вкладке «Отчёт» в приложении: сводка,
таблица таблиц с ролями и DAG, по каждой таблице — проверки, причина каждой,
пометка «SQL» (проверяет запрос) или «БД» (гарантирует сама база), что не
проверяется и почему, пропущенные таблицы. Один файл без скриптов и внешних
ресурсов; светлый или тёмный — как настроен браузер. Ссылки на SQL ведут в
папку `sql/` рядом.

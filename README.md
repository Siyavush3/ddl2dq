<p align="center"><img src="docs/logo.png" width="96" alt="ddl2dq logo"></p>

<h1 align="center">ddl2dq</h1>

<p align="center">
Data quality checks from your <code>CREATE TABLE</code> statements and the graph of your Airflow DAGs.<br>
ClickHouse, PostgreSQL, Greenplum. SQL, dbt, SodaCL, a Markdown checklist and an HTML report.<br>
Offline. No database connection. A desktop app and a small command line tool.
</p>

<p align="center">
<a href="https://github.com/Siyavush3/ddl2dq/actions/workflows/ci.yml"><img src="https://github.com/Siyavush3/ddl2dq/actions/workflows/ci.yml/badge.svg" alt="CI"></a>
<a href="https://github.com/Siyavush3/ddl2dq/releases/latest"><img src="https://img.shields.io/github/v/release/Siyavush3/ddl2dq" alt="Release"></a>
<a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-blue.svg" alt="MIT"></a>
</p>

<p align="center"><b>English</b> · <a href="README.ru.md">Русский</a> · <a href="docs/ru/README.md">Документация на русском</a></p>

---

![ddl2dq app](docs/images/app-en-report.png)

## What it does

A new table usually gets its checks late, after the first incident. Most of
these checks are already written in the DDL: the primary key, `NOT NULL`, the
`Enum` values, the partition column. The DAG says how often the table is loaded,
and the lineage says which table is a source and which is a final mart.
ddl2dq turns that into checks, so a reviewer sees them in the same pull request.

* **From the DDL.** Uniqueness, NULL share, ClickHouse placeholders (`''`, `0`,
  `1970-01-01`), unmerged duplicates in `ReplacingMergeTree`, accepted values
  from `Enum` and `CHECK`, freshness, schema.
* **From the pipeline graph.** Table roles (source, intermediate, final), the
  freshness SLA from the DAG schedule, row counts against the source for direct
  copies, the daily volume of final tables. The graph comes from the built-in
  [dag2drawio](https://github.com/Siyavush3/dag2drawio) core or from its JSON.
* **From the SQL of the pipelines.** A new status in the source should not
  break a mart. ddl2dq reads how the code maps each column (`CASE`, `multiIf`,
  `transform`, `CAST` to `Enum`, an `Enum` column of the target) and checks that
  only the values the code knows arrive. A status-like column without such code
  is checked against its own history: no values that were not there in the 30
  days before. Join keys are checked against the reference table of the `JOIN`
  or `dictGet`. No access to the data is needed to build these checks.
* **With a reason for each check.** Every check says where it came from:
  "`PRIMARY KEY`", "ReplacingMergeTree merges rows by ORDER BY (order_id)",
  "schedule `0 3 * * *` + 25%". Checks that the database already enforces are
  listed, but the SQL does not spend time on them.
* **Your policy.** Thresholds, keys, copies and exclusions go to one
  `dq-rules.yml` ([example](examples/dq-rules.yml)).

You get five outputs in `dq-checks/`:

| File | What it is | Use it in |
|---|---|---|
| `sql/<schema.table>.sql` | One query per table, all metrics in one pass, one `ok_*` column per check | `SQLCheckOperator`, `ClickHouseOperator`, `PostgresOperator`, a dashboard |
| `dbt/dq_sources.yml` | dbt sources with `unique`, `not_null`, `accepted_values`, `freshness`, `dbt_utils` tests | `dbt test`, `dbt source freshness` |
| `soda/<schema>.yml` | SodaCL: `row_count`, `duplicate_count`, `missing_*`, `invalid_*`, `freshness`, `schema` | `soda scan` |
| `dq-checklist.md` | Checklist with a reason for each check | a pull request comment |
| `dq-report.html` | The same as a report, light or dark like the system | a browser, a wiki, an email |

<table>
<tr>
<td><img src="docs/images/app-en-dark.png" alt="Dark theme"></td>
<td><img src="docs/images/app-en-tables.png" alt="A table with its SQL"></td>
</tr>
<tr>
<td align="center">Dark theme</td>
<td align="center">A table, its checks and its SQL</td>
</tr>
</table>

## Why it is safe and light

* **Nothing is executed.** DDL and DAG files are only read. The DAG code is
  never imported or run, so no Airflow, Python or database is needed.
* **Nothing leaves your computer.** No network calls, no telemetry, no API keys.
  The checks run later, in your database, by your scheduler.
* **Light.** The core is plain C++17 with no third-party libraries; the app uses Qt.
  Any PC with 4 GB of RAM is enough.

## Install

Download a file from the [latest release](https://github.com/Siyavush3/ddl2dq/releases/latest):

| System | File | Notes |
|---|---|---|
| Windows 10/11 64-bit | `ddl2dq-<ver>-setup-x64.exe` | Installer: app and command line tool. Optional PATH entry and "Data quality checks with ddl2dq" in the folder context menu. No admin rights needed. |
| Windows 7/8/10 32-bit | `ddl2dq-<ver>-setup-x86.exe` | The same app built with Qt 5.15 for old systems. |
| Windows portable | `ddl2dq-<ver>-win64.zip` / `-win32.zip` | Unpack and run `bin\ddl2dq-gui.exe`. |
| Debian / Ubuntu 22.04+ | `ddl2dq_<ver>_amd64.deb` | `sudo apt install ./ddl2dq_<ver>_amd64.deb` |
| Linux, other | `ddl2dq-<ver>-Linux.tar.gz` | The app needs Qt 6 from your distribution. |
| macOS 12+ | `ddl2dq-<ver>-Darwin.tar.gz` | `ddl2dq.app` and the command line tool. Intel and Apple Silicon. |
| Command line only | `ddl2dq-windows-x64.exe`, `ddl2dq-linux-x64`, `ddl2dq-macos` | A single file. |

The Windows builds include Qt and the runtime. You do not need to install anything else.

## Usage

### The app

1. Start **ddl2dq**. Drag the folders with `CREATE TABLE` files onto the window,
   or press **Add folder...**.
2. Optional: choose the folder with your DAGs (or a dag2drawio JSON) and a
   `dq-rules.yml`. **New dq-rules.yml...** writes a commented template.
3. Press **Generate checks** (F5). The files are written, and the report appears in the window.
4. **Tables** shows the checks and the SQL of each table, **Files** everything that was written.
5. **Copy Markdown for the pull request** puts the checklist on the clipboard.
   **Open in browser** opens `dq-report.html`.

The interface is in English and Russian (**Language**), with light and dark
themes (**Theme**; "As in the system" follows Windows and macOS). You can also
right-click a folder in Explorer and choose **Data quality checks with ddl2dq**.

### Command line

```
ddl2dq ddl/                                   # checks from the DDL only
ddl2dq ddl/ -p dags/ -r dq-rules.yml          # + roles and schedules from the DAGs
ddl2dq ddl/ -g graph.json -f sql --check-only # SQL for SQLCheckOperator
ddl2dq ddl/ -p dags/ -f md -o - --tables "dm.*" > comment.md
```

Try it on the examples in this repository:

```
ddl2dq examples/ddl -p examples/pipelines -r examples/dq-rules.yml
```

```
ddl2dq [options] DDL...
  -g, --graph FILE      dag2drawio JSON (dag2drawio PROJECT -f json -o graph.json)
  -p, --project DIR     read DAGs and SQL from DIR with the built-in dag2drawio core
  -r, --rules FILE      dq-rules.yml
  -f, --format LIST     sql,dbt,soda,md,html (default: all five)
  -o, --output DIR      output folder (default: dq-checks); "-" prints one format
  -t, --tables LIST     only these tables (* and ? allowed)
  -d, --dialect NAME    clickhouse, postgres or greenplum
      --check-only      SQL returns only the ok_* columns
      --lang en|ru      language of the checklist and the report
```

Exit code: 0 success, 1 error, 2 bad arguments.

### Checks in every pull request

```yaml
- name: Data quality checks
  run: |
    curl -sLo ddl2dq https://github.com/Siyavush3/ddl2dq/releases/latest/download/ddl2dq-linux-x64
    chmod +x ddl2dq
    ./ddl2dq ddl/ -p dags/ -r dq-rules.yml -o dq-checks
    ./ddl2dq ddl/ -p dags/ -f md -o - --tables "$CHANGED_TABLES" > dq-comment.md
```

## Run in Airflow

```python
from airflow.providers.common.sql.operators.sql import SQLCheckOperator

check_orders = SQLCheckOperator(
    task_id="dq_dm_orders",
    conn_id="clickhouse",
    sql="dq-checks/sql/dm.orders.sql",   # generated with --check-only
)
```

`SQLCheckOperator` fails the task if any value of the first row is false.
Generate with `--check-only` so the query returns only the `ok_*` columns.
Without it the query also returns the metrics, which is useful for a dashboard.

## What is checked

From the DDL:

| Check | Where it comes from |
|---|---|
| Uniqueness | PostgreSQL/Greenplum `PRIMARY KEY`, `UNIQUE`, unique indexes; a `key` in the rules |
| Unmerged duplicates | ClickHouse `ReplacingMergeTree`, `CollapsingMergeTree` and similar: rows with `FINAL` against rows without |
| NULL share | Nullable key-like columns (`*_id`, `*_key`, `*_uuid`, `id`) |
| Placeholders | `''`, `0`, `1970-01-01` in non-Nullable ClickHouse columns (in ClickHouse a missing value becomes the default) |
| Freshness | Load time columns (`updated_at`, `load_dttm` ...), then the `PARTITION BY` column, then other date columns |
| Accepted values | `Enum8/16`, `CHECK (x IN (...))`, `accepted_values` in the rules |
| Schema | All columns from the DDL exist (`system.columns`, `information_schema`) |

From the graph (dag2drawio JSON or `--project`):

| Check | Rule |
|---|---|
| Role | No reads → source; no writes → final; both → intermediate; `_tmp`, `_temp` → temp |
| Row count against the source | Only for a copy: one source with the same base name (`stg.orders` → `dm.orders`) or `copy_of` in the rules. Aggregates are not compared |
| Freshness SLA | The DAG schedule period + 25% (`0 3 * * *` → 30 h, `@hourly` → 2 h) |
| Volume | Rows of yesterday against the average of the 7 days before (final tables) |

From the SQL of the pipelines (`--project` only: the graph JSON has no SQL):

| Check | Rule |
|---|---|
| Values the code knows (`unknown_values`) | The code maps the column with `CASE` (two branches or more), `multiIf`, an `if` chain, `transform`, `CAST` to `Enum`, or copies it into an `Enum` / `CHECK IN` column. The check runs on the table the code reads, before the mart is loaded. A warning when an unknown value goes to `ELSE` or becomes NULL; an error when it fails the load (`CAST` to `Enum`, `Enum` column, `throwIf`) |
| New values (`new_values`) | Status-like text columns (`status`, `type`, `kind`, `category`, `channel`, `source`, `segment` ...) or `value_columns` in the rules: values of the window that were not there in the 30 days before. A warning |
| References (`orphan_values`) | `JOIN` with a table keyed by the join columns (or named like a reference: `dim_`, `dict`, `ref_` ...), `dictGet`, or `references` in the rules: keys that the reference table does not have. A warning: `JOIN` drops such rows, `LEFT JOIN` and `dictGet` give empty attributes |

Warnings are separate `warn_*` columns in the SQL (`--check-only` leaves them
out), `severity: warn` in dbt and `warn:` in SodaCL. Each value check also
returns up to 10 offending values (`*_sample`).

What each role gets by default:

| Role | Checks |
|---|---|
| source | contract: not empty, schema, NULL, placeholders, freshness, accepted values, values the code knows, new values, references |
| final | integrity and volume: everything except schema |
| intermediate | only the checks from the SQL: values the code knows, references |
| temp | nothing |
| not in the graph | single-table checks |

Checks that the database already enforces (`NOT NULL`, `PRIMARY KEY` in
PostgreSQL, `CHECK`, `Enum`) are listed in the checklist and in dbt/Soda, but
the SQL does not spend time on them.

Each SQL file starts with a comment with the reason for every check:

```sql
-- dm.orders (clickhouse), final table
-- written by DAG load_orders, schedule 0 3 * * *
-- unmerged: ReplacingMergeTree merges rows by ORDER BY (order_id)
-- row_count_diff: built only from stg.orders (1 to 1 in the graph)
WITH m AS (
    SELECT
        count() AS total_rows,
        (SELECT count() FROM dm.orders FINAL WHERE order_date >= today() - 1) AS rows_after_final,
        ...
    FROM dm.orders WHERE order_date >= today() - 1
)
SELECT
    *,
    total_rows > 0 AS ok_not_empty,
    total_rows - rows_after_final <= total_rows * 0.1 AS ok_unmerged,
    ...
FROM m;
```

## Project policy: dq-rules.yml

All keys are optional. A full example: [examples/dq-rules.yml](examples/dq-rules.yml).

```yaml
version: 1
defaults:
  window_days: 1          # read rows from today - 1 (0: the whole table)
  null_share_max: 5%
roles:
  final:
    max_lag_hours: 24
exclude: ["*_backup"]
tables:
  dm.daily_sales:
    key: [sale_date, shop_id]
    freshness_column: load_dttm
  dm.orders_flat:
    copy_of: stg.orders
  legacy.*: skip
```

The reference (in Russian): [docs/ru/rules.md](docs/ru/rules.md).

## Limits

- Only `CREATE TABLE`, `ALTER TABLE ... ADD CONSTRAINT` and `CREATE UNIQUE INDEX`
  are read. `CREATE TABLE ... AS SELECT` has no columns to read and is skipped.
- The graph comes from static analysis of the DAG code (see
  [dag2drawio](https://github.com/Siyavush3/dag2drawio)). Tables built from
  variables at run time may be missing from it.
- The value checks see the values written in the SQL. Values that come from
  a table, a UDF, a dbt macro or SQL built in Python at run time are not seen:
  add them with `known_values` or `references`. `CREATE DICTIONARY` is not read:
  `dictGet` is checked when a table with the dictionary name is in the DDL.
- Thresholds are defaults. Tune them in `dq-rules.yml` for your data.

## Build from source

You need CMake 3.16+ and a C++17 compiler (MSVC 2019+, GCC 9+, Clang 9+, MinGW-w64 with GCC 9+).
The app needs Qt 6 (or Qt 5.15) with the Widgets module. Without Qt only the
command line tool is built.

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release      # add -DCMAKE_PREFIX_PATH=<Qt dir> if needed
cmake --build build --config Release
ctest --test-dir build -C Release
cmake --install build --prefix ./dist      # copies Qt next to the app on Windows and macOS
```

CMake options: `DDL2DQ_BUILD_GUI`, `DDL2DQ_BUILD_TESTS`, `DDL2DQ_STATIC_RUNTIME`,
`DDL2DQ_DEPLOY_QT`, `DDL2DQ_WIN_RESOURCES`. All are `ON` by default.

The Windows installer is made with [Inno Setup 6](https://jrsoftware.org/isinfo.php):

```
iscc /DAppVersion=0.1.0 /DArch=x64 /DSourceDir=%CD%\dist packaging\windows\ddl2dq.iss
```

### Project layout

```
src/core/          DDL parser, rules, check planner, SQL/dbt/Soda/Markdown/HTML output
src/cli/           command line tool
src/gui/           desktop app (Qt Widgets)
third_party/       the dag2drawio core (DAG and SQL analysis), unchanged
tests/             unit tests (no test framework needed)
examples/          DDL for ClickHouse, PostgreSQL, Greenplum, Airflow DAGs, dq-rules.yml
packaging/         Windows installer script
tools/             SQL syntax check and ClickHouse runner used in CI
docs/              documentation (Russian: docs/ru), screenshots
```

## Related

ddl2dq uses the analysis core of
[dag2drawio](https://github.com/Siyavush3/dag2drawio), which draws Airflow DAGs
and SQL lineage as editable draw.io diagrams. One graph, two tools: the diagram
for people, the checks for the database.

## Contributing

Bug reports with a small DDL sample are the most useful help. See
[CONTRIBUTING.md](CONTRIBUTING.md).

## License

[MIT](LICENSE)

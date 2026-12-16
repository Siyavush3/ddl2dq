# ddl2dq

**Data quality checks from your DDL and pipeline graph.** ddl2dq reads
`CREATE TABLE` statements for ClickHouse, PostgreSQL and Greenplum, and the
graph of your Airflow DAGs. It writes ready checks:

- SQL, one query per table, for `ClickHouseOperator`, `PostgresOperator` or
  `SQLCheckOperator`;
- dbt `sources` with data tests;
- SodaCL `checks.yml`;
- a Markdown checklist for a pull request comment.

It is a single small program in C++17. It needs no database connection, no
network and no Python. It reads files only and never runs them.

[Русская версия](README.ru.md)

## Why

A new table usually gets its checks late, after the first incident. Most of
these checks are already written in the DDL: the primary key, `NOT NULL`, the
`Enum` values, the partition column. The DAG says how often the table is loaded,
and the lineage says which table is a source and which is a final mart.
ddl2dq turns that into checks, so a reviewer sees them in the same pull request.

## Quick start

```
ddl2dq ddl/                                 # checks from the DDL only
ddl2dq ddl/ -p dags/ -r dq-rules.yml        # + roles and schedules from the DAGs
ddl2dq ddl/ -g graph.json -f md -o - --tables "dm.*" > comment.md
```

Output in `dq-checks/`:

| File | What it is |
|---|---|
| `sql/<schema.table>.sql` | One query per table. All metrics in one pass, one `ok_*` column per check |
| `dbt/dq_sources.yml` | dbt sources: `unique`, `not_null`, `accepted_values`, `freshness`, `dbt_utils` tests |
| `soda/<schema>.yml` | SodaCL: `row_count`, `duplicate_count`, `missing_*`, `invalid_*`, `freshness`, `schema` |
| `dq-checklist.md` | Checklist for the pull request, with a reason for each check |

Try it on the examples in this repository:

```
ddl2dq examples/ddl -p examples/pipelines -r examples/dq-rules.yml
```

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

What each role gets by default:

| Role | Checks |
|---|---|
| source | contract: not empty, schema, NULL, placeholders, freshness, accepted values |
| final | integrity and volume: everything except schema |
| intermediate, temp | nothing |
| not in the graph | single-table checks |

Checks that the database already enforces (`NOT NULL`, `PRIMARY KEY` in
PostgreSQL, `CHECK`, `Enum`) are listed in the checklist and in dbt/Soda, but
the SQL does not spend time on them.

Each SQL file has a comment with the reason for every check:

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

## Options

```
ddl2dq [options] DDL...
  -g, --graph FILE      dag2drawio JSON (dag2drawio PROJECT -f json -o graph.json)
  -p, --project DIR     read DAGs and SQL from DIR with the built-in dag2drawio core
  -r, --rules FILE      dq-rules.yml
  -f, --format LIST     sql,dbt,soda,md (default: all four)
  -o, --output DIR      output folder (default: dq-checks); "-" prints one format
  -t, --tables LIST     only these tables (* and ? allowed)
  -d, --dialect NAME    clickhouse, postgres or greenplum
      --check-only      SQL returns only the ok_* columns
      --lang en|ru      language of the Markdown checklist
```

Exit code: 0 success, 1 error, 2 bad arguments.

## Install

Download a file from [Releases](https://github.com/Siyavush3/ddl2dq/releases):
a zip for Windows, `.deb` or `tar.gz` for Linux, a single binary for macOS.

Or build it. It needs CMake 3.16+ and a C++17 compiler, nothing else:

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release
```

## Limits

- Only `CREATE TABLE`, `ALTER TABLE ... ADD CONSTRAINT` and `CREATE UNIQUE INDEX`
  are read. `CREATE TABLE ... AS SELECT` has no columns to read and is skipped.
- The graph comes from static analysis of the DAG code (see
  [dag2drawio](https://github.com/Siyavush3/dag2drawio)). Tables built from
  variables at run time may be missing from it.
- Thresholds are defaults. Tune them in `dq-rules.yml` for your data.

## Related

ddl2dq uses the analysis core of
[dag2drawio](https://github.com/Siyavush3/dag2drawio), which draws Airflow DAGs
and SQL lineage as draw.io diagrams. The core is copied to
`third_party/dag2drawio` without changes.

## License

[MIT](LICENSE)

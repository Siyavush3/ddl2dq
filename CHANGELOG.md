# Changelog

All notable changes to this project are listed here. The format is based on
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the project uses
[Semantic Versioning](https://semver.org/).

## [Unreleased]

### Added

- Checks from the SQL of the pipelines (`--project`), so that a new value in a
  source does not break a mart:
  - `unknown_values`: only the values the code knows. The values come from
    `CASE`, `multiIf`, `if` chains, `transform`, `CAST` to `Enum` and `Enum` /
    `CHECK IN` columns of the target, through CTEs and subqueries. The check
    runs on the table the code reads. It is an error when an unknown value
    fails the load, a warning when it falls into `ELSE` or becomes NULL.
  - `new_values`: status-like columns against their own history
    (`new_values_days`, 30 by default).
  - `orphan_values`: join keys that the reference table of a `JOIN` or a
    `dictGet` does not have.
- Warnings: `warn_*` columns in the SQL (left out with `--check-only`),
  `severity: warn` in dbt, `warn:` in SodaCL, a badge in the report. Every
  value check returns sample values.
- Rules: `known_values`, `value_columns`, `references`, `new_values_days`.
- Intermediate tables get the checks from the SQL by default.

## [0.1.0] - 2026-12-16

First release.

- Reads `CREATE TABLE` DDL for ClickHouse, PostgreSQL and Greenplum:
  engines, `ORDER BY`, `PARTITION BY`, `Distributed`, `AS other`, `LIKE`,
  constraints, `ALTER TABLE ... ADD CONSTRAINT`, unique indexes.
- Reads the pipeline graph from dag2drawio JSON (`-g`) or analyzes DAG code
  directly with the built-in dag2drawio core (`-p`).
- Table roles (source, intermediate, final, temp) and freshness SLA from the
  DAG schedule.
- Checks: not_empty, schema, unique, unmerged, not_null, empty_values,
  freshness, accepted_values, row_count_diff, volume.
- Output: SQL per table, dbt sources, SodaCL, Markdown checklist and an HTML
  report (en/ru; the report has light and dark themes).
- Desktop app (Qt 6 / Qt 5.15): report, tables with their SQL, generated files,
  light and dark themes, English and Russian.
- Windows installer (x64 and x86) with an optional PATH entry and an Explorer
  folder menu item; `.deb` and `tar.gz` for Linux, an app bundle for macOS.
- Project policy in `dq-rules.yml`.

[0.1.0]: https://github.com/Siyavush3/ddl2dq/releases/tag/v0.1.0

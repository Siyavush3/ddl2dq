# ddl2dq: документация на русском

[← README](../../README.ru.md)

ddl2dq строит проверки качества данных из `CREATE TABLE` (ClickHouse,
PostgreSQL, Greenplum) и графа DAG-ов Airflow.

| Раздел | О чём |
|---|---|
| [checks.md](checks.md) | Какие проверки бывают, откуда берётся каждая и что получает каждая роль таблицы |
| [rules.md](rules.md) | `dq-rules.yml`: все ключи политики проекта |
| [outputs.md](outputs.md) | SQL, dbt, SodaCL, Markdown, HTML и как их подключить в Airflow, dbt, Soda и CI |

Установка, приложение и командная строка описаны в [README](../../README.ru.md).

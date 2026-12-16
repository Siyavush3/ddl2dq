# ddl2dq

**Проверки качества данных из DDL и графа пайплайнов.** ddl2dq читает
`CREATE TABLE` для ClickHouse, PostgreSQL и Greenplum и граф DAG-ов Airflow.
На выходе готовые проверки:

- SQL, один запрос на таблицу, для `ClickHouseOperator`, `PostgresOperator`
  или `SQLCheckOperator`;
- dbt `sources` с тестами;
- SodaCL `checks.yml`;
- чек-лист в Markdown для комментария к MR/PR;
- HTML-отчёт для чтения в браузере (светлая и тёмная тема).

Есть приложение с окном (установщик для Windows, Linux, macOS) и программа
командной строки. Обе — небольшие программы на C++17. Ей не нужны подключение к БД, сеть и
Python. Она только читает файлы и ничего не запускает.

[English version](README.md)

## Зачем

Обычно проверки на новую таблицу появляются поздно, после первого инцидента.
Но большая часть из них уже записана в DDL: первичный ключ, `NOT NULL`,
значения `Enum`, колонка партиционирования. DAG говорит, как часто таблица
грузится, а lineage говорит, где источник, а где итоговая витрина. ddl2dq
собирает из этого проверки, и ревьюер видит их в том же MR.

## Быстрый старт

```
ddl2dq ddl/                                 # только по DDL
ddl2dq ddl/ -p dags/ -r dq-rules.yml        # + роли и расписания из DAG-ов
ddl2dq ddl/ -g graph.json -f md -o - --lang ru --tables "dm.*" > comment.md
```

Результат в папке `dq-checks/`:

| Файл | Что это |
|---|---|
| `sql/<schema.table>.sql` | Один запрос на таблицу. Все метрики за один проход, по колонке `ok_*` на проверку |
| `dbt/dq_sources.yml` | dbt sources: `unique`, `not_null`, `accepted_values`, `freshness`, тесты `dbt_utils` |
| `soda/<schema>.yml` | SodaCL: `row_count`, `duplicate_count`, `missing_*`, `invalid_*`, `freshness`, `schema` |
| `dq-checklist.md` | Чек-лист для MR, у каждой проверки указана причина |
| `dq-report.html` | То же в виде отчёта для браузера, светлый или тёмный — как в системе |

Попробовать на примерах из репозитория:

```
ddl2dq examples/ddl -p examples/pipelines -r examples/dq-rules.yml --lang ru
```

## Приложение

`ddl2dq-gui` (в меню «Пуск»: **ddl2dq**) делает то же, что программа командной строки:

1. Перетащите в окно папки с файлами `CREATE TABLE`.
2. Необязательно: выберите папку с DAG-ами и `dq-rules.yml`
   (**Новый dq-rules.yml...** создаёт шаблон с комментариями).
3. Нажмите **Сгенерировать проверки** (F5).

Вкладка **Отчёт** показывает все таблицы, их проверки и причину каждой.
**Таблицы** — SQL выбранной таблицы, **Файлы** — всё, что записано.
**Копировать Markdown для MR** кладёт чек-лист в буфер обмена. Интерфейс на
русском и английском, светлая и тёмная тема (меню **Тема**; «Как в системе»
следует за настройкой Windows и macOS).

Установщик для Windows может добавить программу командной строки в `PATH` и
пункт «Проверки качества в ddl2dq» в меню папок Проводника.

## Что проверяется

Из DDL:

| Проверка | Откуда берётся |
|---|---|
| Уникальность | `PRIMARY KEY`, `UNIQUE`, уникальные индексы PostgreSQL/Greenplum; `key` в правилах |
| Несхлопнутые дубли | ClickHouse `ReplacingMergeTree`, `CollapsingMergeTree` и похожие: строки с `FINAL` против строк без него |
| Доля NULL | Nullable-колонки, похожие на ключи (`*_id`, `*_key`, `*_uuid`, `id`) |
| Заглушки | `''`, `0`, `1970-01-01` в не-Nullable колонках ClickHouse (там пропуск превращается в значение по умолчанию) |
| Свежесть | Колонки времени загрузки (`updated_at`, `load_dttm` ...), потом колонка `PARTITION BY`, потом другие даты |
| Допустимые значения | `Enum8/16`, `CHECK (x IN (...))`, `accepted_values` в правилах |
| Схема | Все колонки из DDL есть в базе (`system.columns`, `information_schema`) |

Из графа (JSON dag2drawio или `--project`):

| Проверка | Правило |
|---|---|
| Роль | Не читается никем → источник; никуда не пишет → витрина; и то и другое → промежуточная; `_tmp`, `_temp` → временная |
| Число строк против источника | Только для копии: один источник с тем же базовым именем (`stg.orders` → `dm.orders`) или `copy_of` в правилах. Агрегаты не сравниваются |
| SLA свежести | Период расписания DAG + 25% (`0 3 * * *` → 30 ч, `@hourly` → 2 ч) |
| Объём | Строки за вчера против среднего за 7 дней до этого (витрины) |

Что получает каждая роль по умолчанию:

| Роль | Проверки |
|---|---|
| источник | контракт: не пустая, схема, NULL, заглушки, свежесть, допустимые значения |
| витрина | целостность и объём: всё, кроме схемы |
| промежуточная, временная | ничего |
| нет в графе | проверки одной таблицы |

Проверки, которые уже гарантирует сама БД (`NOT NULL`, `PRIMARY KEY` в
PostgreSQL, `CHECK`, `Enum`), есть в чек-листе и в dbt/Soda, но SQL на них
время не тратит.

Подробно о каждой проверке: [docs/ru/checks.md](docs/ru/checks.md).

## Политика проекта: dq-rules.yml

Все ключи необязательные. Полный пример: [examples/dq-rules.yml](examples/dq-rules.yml).

```yaml
version: 1
defaults:
  window_days: 1          # читать строки с today - 1 (0: вся таблица)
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

Справочник по всем ключам: [docs/ru/rules.md](docs/ru/rules.md).

## Запуск в Airflow

```python
from airflow.providers.common.sql.operators.sql import SQLCheckOperator

check_orders = SQLCheckOperator(
    task_id="dq_dm_orders",
    conn_id="clickhouse",
    sql="dq-checks/sql/dm.orders.sql",   # сгенерирован с --check-only
)
```

`SQLCheckOperator` роняет задачу, если в первой строке есть ложное значение.
С `--check-only` запрос возвращает только колонки `ok_*`. Без него запрос
возвращает ещё и метрики, это удобно для дашборда.

Другие форматы и как их подключить: [docs/ru/outputs.md](docs/ru/outputs.md).

## Параметры

```
ddl2dq [параметры] DDL...
  -g, --graph FILE      JSON из dag2drawio (dag2drawio PROJECT -f json -o graph.json)
  -p, --project DIR     прочитать DAG-и и SQL из DIR встроенным ядром dag2drawio
  -r, --rules FILE      dq-rules.yml
  -f, --format LIST     sql,dbt,soda,md,html (по умолчанию все пять)
  -o, --output DIR      папка (по умолчанию dq-checks); "-" печатает один формат
  -t, --tables LIST     только эти таблицы (можно * и ?)
  -d, --dialect NAME    clickhouse, postgres или greenplum
      --check-only      SQL возвращает только колонки ok_*
      --lang en|ru      язык чек-листа и отчёта
```

Код выхода: 0 успех, 1 ошибка, 2 неверные параметры.

## Установка

Скачайте файл из [Releases](https://github.com/Siyavush3/ddl2dq/releases):

| Система | Файл |
|---|---|
| Windows 10/11 64-bit | `ddl2dq-*-setup-x64.exe` (установщик) или `ddl2dq-*-win64.zip` (без установки) |
| Windows 7/8/10 32-bit | `ddl2dq-*-setup-x86.exe` или `ddl2dq-*-win32.zip` |
| Debian / Ubuntu 22.04+ | `ddl2dq_*_amd64.deb` (приложение + командная строка) |
| macOS 12+ | `ddl2dq-*-Darwin.tar.gz` (ddl2dq.app + командная строка) |
| Только командная строка | `ddl2dq-windows-x64.exe`, `ddl2dq-linux-x64`, `ddl2dq-macos` (по одному файлу) |

Или соберите сами. Программе командной строки нужны только CMake 3.16+ и
компилятор C++17. Приложению нужен ещё Qt 6 (или Qt 5.15) с Widgets; без Qt
собирается только программа командной строки.

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release
```

## Ограничения

- Читаются только `CREATE TABLE`, `ALTER TABLE ... ADD CONSTRAINT` и
  `CREATE UNIQUE INDEX`. У `CREATE TABLE ... AS SELECT` нет списка колонок,
  такие таблицы пропускаются.
- Граф строится статическим разбором кода DAG-ов (см.
  [dag2drawio](https://github.com/Siyavush3/dag2drawio)). Таблиц, имена которых
  собираются из переменных во время работы, в нём может не быть.
- Пороги заданы по умолчанию. Настройте их в `dq-rules.yml` под свои данные.

## Связанный проект

ddl2dq использует ядро разбора из
[dag2drawio](https://github.com/Siyavush3/dag2drawio), который рисует DAG-и
Airflow и lineage SQL в draw.io. Ядро скопировано в `third_party/dag2drawio`
без изменений.

## Лицензия

[MIT](LICENSE)

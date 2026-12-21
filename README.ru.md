<p align="center"><img src="docs/logo.png" width="96" alt="ddl2dq logo"></p>

<h1 align="center">ddl2dq</h1>

<p align="center">
Проверки качества данных из ваших <code>CREATE TABLE</code> и графа DAG-ов Airflow.<br>
ClickHouse, PostgreSQL, Greenplum. SQL, dbt, SodaCL, чек-лист в Markdown и HTML-отчёт.<br>
Без сети и подключения к БД. Приложение с окном и небольшая программа командной строки.
</p>

<p align="center">
<a href="https://github.com/Siyavush3/ddl2dq/actions/workflows/ci.yml"><img src="https://github.com/Siyavush3/ddl2dq/actions/workflows/ci.yml/badge.svg" alt="CI"></a>
<a href="https://github.com/Siyavush3/ddl2dq/releases/latest"><img src="https://img.shields.io/github/v/release/Siyavush3/ddl2dq" alt="Release"></a>
<a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-blue.svg" alt="MIT"></a>
</p>

<p align="center"><a href="README.md">English</a> · <b>Русский</b> · <a href="docs/ru/README.md">Документация на русском</a></p>

---

![Приложение ddl2dq](docs/images/app-ru-report.png)

## Что делает

Обычно проверки на новую таблицу появляются поздно, после первого инцидента.
Но большая часть из них уже записана в DDL: первичный ключ, `NOT NULL`,
значения `Enum`, колонка партиционирования. DAG говорит, как часто таблица
грузится, а lineage говорит, где источник, а где итоговая витрина. ddl2dq
собирает из этого проверки, и ревьюер видит их в том же MR.

* **Из DDL.** Уникальность, доля NULL, заглушки ClickHouse (`''`, `0`,
  `1970-01-01`), несхлопнутые дубли в `ReplacingMergeTree`, допустимые значения
  из `Enum` и `CHECK`, свежесть, схема.
* **Из графа пайплайнов.** Роли таблиц (источник, промежуточная, витрина), SLA
  свежести по расписанию DAG, число строк против источника для прямых копий,
  дневной объём витрин. Граф строит встроенное ядро
  [dag2drawio](https://github.com/Siyavush3/dag2drawio) или берётся из его JSON.
* **Из SQL пайплайнов.** Новый статус в источнике не должен ронять витрину.
  ddl2dq читает, как код раскладывает каждую колонку (`CASE`, `multiIf`,
  `transform`, `CAST` в `Enum`, колонка `Enum` в целевой таблице), и проверяет,
  что приходят только значения, которые код знает. Колонку со статусами без
  такого кода сравнивает с её же историей: нет значений, которых не было
  30 дней до этого. Ключи join сверяет со справочником из `JOIN` или
  `dictGet`. Доступ к данным для этого не нужен.
* **С причиной у каждой проверки.** Каждая проверка говорит, откуда она:
  «`PRIMARY KEY`», «ReplacingMergeTree схлопывает строки по ORDER BY (order_id)»,
  «расписание `0 3 * * *` + 25%». Проверки, которые уже гарантирует база,
  перечислены, но SQL на них время не тратит.
* **Ваша политика.** Пороги, ключи, копии и исключения — в одном
  `dq-rules.yml` ([пример](examples/dq-rules.yml)).

На выходе пять форматов в папке `dq-checks/`:

| Файл | Что это | Где использовать |
|---|---|---|
| `sql/<schema.table>.sql` | Один запрос на таблицу, все метрики за один проход, по колонке `ok_*` на проверку | `SQLCheckOperator`, `ClickHouseOperator`, `PostgresOperator`, дашборд |
| `dbt/dq_sources.yml` | dbt sources с тестами `unique`, `not_null`, `accepted_values`, `freshness`, `dbt_utils` | `dbt test`, `dbt source freshness` |
| `soda/<schema>.yml` | SodaCL: `row_count`, `duplicate_count`, `missing_*`, `invalid_*`, `freshness`, `schema` | `soda scan` |
| `dq-checklist.md` | Чек-лист с причиной у каждой проверки | комментарий к MR/PR |
| `dq-report.html` | То же в виде отчёта, светлый или тёмный — как в системе | браузер, вики, письмо |

<table>
<tr>
<td><img src="docs/images/app-ru-dark.png" alt="Тёмная тема"></td>
<td><img src="docs/images/app-ru-tables.png" alt="Таблица и её SQL"></td>
</tr>
<tr>
<td align="center">Тёмная тема</td>
<td align="center">Таблица, её проверки и SQL</td>
</tr>
</table>

## Почему это безопасно и легко

* **Ничего не запускается.** Файлы DDL и DAG только читаются. Код DAG-ов не
  импортируется и не выполняется: не нужны ни Airflow, ни Python, ни база.
* **Ничего не уходит с компьютера.** Нет сетевых запросов, телеметрии и ключей API.
  Сами проверки потом запускает ваш планировщик в вашей базе.
* **Легко.** Ядро — чистый C++17 без сторонних библиотек, приложение на Qt.
  Хватит любого ПК с 4 ГБ памяти.

## Установка

Скачайте файл из [последнего релиза](https://github.com/Siyavush3/ddl2dq/releases/latest):

| Система | Файл | Примечание |
|---|---|---|
| Windows 10/11 64-bit | `ddl2dq-<ver>-setup-x64.exe` | Установщик: приложение и программа командной строки. По желанию — запись в PATH и пункт «Проверки качества в ddl2dq» в меню папок. Права администратора не нужны. |
| Windows 7/8/10 32-bit | `ddl2dq-<ver>-setup-x86.exe` | То же приложение на Qt 5.15 для старых систем. |
| Windows без установки | `ddl2dq-<ver>-win64.zip` / `-win32.zip` | Распакуйте и запустите `bin\ddl2dq-gui.exe`. |
| Debian / Ubuntu 22.04+ | `ddl2dq_<ver>_amd64.deb` | `sudo apt install ./ddl2dq_<ver>_amd64.deb` |
| Другой Linux | `ddl2dq-<ver>-Linux.tar.gz` | Приложению нужен Qt 6 из вашего дистрибутива. |
| macOS 12+ | `ddl2dq-<ver>-Darwin.tar.gz` | `ddl2dq.app` и программа командной строки. Intel и Apple Silicon. |
| Только командная строка | `ddl2dq-windows-x64.exe`, `ddl2dq-linux-x64`, `ddl2dq-macos` | Один файл. |

В сборки для Windows уже входят Qt и runtime. Больше ничего ставить не нужно.

## Как пользоваться

### Приложение

1. Запустите **ddl2dq**. Перетащите в окно папки с файлами `CREATE TABLE`
   или нажмите **Добавить папку...**.
2. Необязательно: выберите папку с DAG-ами (или JSON из dag2drawio) и
   `dq-rules.yml`. **Новый dq-rules.yml...** создаёт шаблон с комментариями.
3. Нажмите **Сгенерировать проверки** (F5). Файлы записываются, отчёт появляется в окне.
4. **Таблицы** — проверки и SQL каждой таблицы, **Файлы** — всё, что записано.
5. **Копировать Markdown для MR** кладёт чек-лист в буфер обмена.
   **Открыть в браузере** открывает `dq-report.html`.

Интерфейс на русском и английском (**Язык**), светлая и тёмная тема
(**Тема**; «Как в системе» следует за настройкой Windows и macOS). Ещё можно
щёлкнуть папку правой кнопкой в Проводнике и выбрать **Проверки качества в ddl2dq**.

### Командная строка

```
ddl2dq ddl/                                   # только по DDL
ddl2dq ddl/ -p dags/ -r dq-rules.yml          # + роли и расписания из DAG-ов
ddl2dq ddl/ -g graph.json -f sql --check-only # SQL для SQLCheckOperator
ddl2dq ddl/ -p dags/ -f md -o - --lang ru --tables "dm.*" > comment.md
```

Попробовать на примерах из репозитория:

```
ddl2dq examples/ddl -p examples/pipelines -r examples/dq-rules.yml --lang ru
```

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

### Проверки в каждом MR

```yaml
- name: Data quality checks
  run: |
    curl -sLo ddl2dq https://github.com/Siyavush3/ddl2dq/releases/latest/download/ddl2dq-linux-x64
    chmod +x ddl2dq
    ./ddl2dq ddl/ -p dags/ -r dq-rules.yml -o dq-checks
    ./ddl2dq ddl/ -p dags/ -f md -o - --lang ru --tables "$CHANGED_TABLES" > dq-comment.md
```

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

Из SQL пайплайнов (только с `--project`: в JSON графа SQL нет):

| Проверка | Правило |
|---|---|
| Значения, которые знает код (`unknown_values`) | Код раскладывает колонку через `CASE` (от двух веток), `multiIf`, цепочку `if`, `transform`, `CAST` в `Enum` или копирует её в колонку `Enum` / `CHECK IN`. Проверка ставится на таблицу, которую код читает, то есть до загрузки витрины. Предупреждение, если неизвестное значение уйдёт в `ELSE` или станет NULL; ошибка, если уронит загрузку (`CAST` в `Enum`, колонка `Enum`, `throwIf`) |
| Новые значения (`new_values`) | Текстовые колонки со статусами и типами (`status`, `type`, `kind`, `category`, `channel`, `source`, `segment` ...) или `value_columns` в правилах: значения окна, которых не было 30 дней до этого. Предупреждение |
| Справочники (`orphan_values`) | `JOIN` с таблицей, у которой колонки join — ключ (или имя похоже на справочник: `dim_`, `dict`, `ref_` ...), `dictGet` или `references` в правилах: ключи, которых нет в справочнике. Предупреждение: `JOIN` отбросит такие строки, `LEFT JOIN` и `dictGet` дадут пустые атрибуты |

Предупреждения в SQL — отдельные колонки `warn_*` (`--check-only` их не
выводит), в dbt — `severity: warn`, в SodaCL — `warn:`. Каждая проверка
значений ещё возвращает до 10 найденных значений (`*_sample`).

Что получает каждая роль по умолчанию:

| Роль | Проверки |
|---|---|
| источник | контракт: не пустая, схема, NULL, заглушки, свежесть, допустимые значения, значения кода, новые значения, справочники |
| витрина | целостность и объём: всё, кроме схемы |
| промежуточная | только проверки из SQL: значения, которые знает код, справочники |
| временная | ничего |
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

## Ограничения

- Читаются только `CREATE TABLE`, `ALTER TABLE ... ADD CONSTRAINT` и
  `CREATE UNIQUE INDEX`. У `CREATE TABLE ... AS SELECT` нет списка колонок,
  такие таблицы пропускаются.
- Граф строится статическим разбором кода DAG-ов (см.
  [dag2drawio](https://github.com/Siyavush3/dag2drawio)). Таблиц, имена которых
  собираются из переменных во время работы, в нём может не быть.
- Проверки значений видят только значения, записанные в SQL. Значения из
  таблицы, UDF, макроса dbt или SQL, собранного в Python во время работы, не
  видны: добавьте их через `known_values` или `references`. `CREATE DICTIONARY`
  не читается: `dictGet` проверяется, если в DDL есть таблица с именем словаря.
- Пороги заданы по умолчанию. Настройте их в `dq-rules.yml` под свои данные.

## Сборка из исходников

Нужны CMake 3.16+ и компилятор C++17 (MSVC 2019+, GCC 9+, Clang 9+, MinGW-w64 с GCC 9+).
Приложению нужен Qt 6 (или Qt 5.15) с модулем Widgets. Без Qt собирается только
программа командной строки.

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release      # при необходимости -DCMAKE_PREFIX_PATH=<папка Qt>
cmake --build build --config Release
ctest --test-dir build -C Release
cmake --install build --prefix ./dist      # на Windows и macOS кладёт Qt рядом с приложением
```

Параметры CMake: `DDL2DQ_BUILD_GUI`, `DDL2DQ_BUILD_TESTS`, `DDL2DQ_STATIC_RUNTIME`,
`DDL2DQ_DEPLOY_QT`, `DDL2DQ_WIN_RESOURCES`. Все включены по умолчанию.

Установщик для Windows собирается [Inno Setup 6](https://jrsoftware.org/isinfo.php):

```
iscc /DAppVersion=0.1.0 /DArch=x64 /DSourceDir=%CD%\dist packaging\windows\ddl2dq.iss
```

### Структура проекта

```
src/core/          разбор DDL, правила, план проверок, вывод SQL/dbt/Soda/Markdown/HTML
src/cli/           программа командной строки
src/gui/           приложение (Qt Widgets)
third_party/       ядро dag2drawio (разбор DAG и SQL) без изменений
tests/             unit-тесты (без сторонних фреймворков)
examples/          DDL для ClickHouse, PostgreSQL, Greenplum, DAG-и Airflow, dq-rules.yml
packaging/         скрипт установщика Windows
tools/             проверка синтаксиса SQL и запуск в ClickHouse для CI
docs/              документация (на русском: docs/ru), скриншоты
```

## Связанный проект

ddl2dq использует ядро разбора
[dag2drawio](https://github.com/Siyavush3/dag2drawio), который рисует DAG-и
Airflow и lineage SQL в виде редактируемых схем draw.io. Один граф — два
инструмента: схема для людей, проверки для базы.

## Участие

Больше всего помогают сообщения об ошибках с небольшим примером DDL. См.
[CONTRIBUTING.md](CONTRIBUTING.md).

## Лицензия

[MIT](LICENSE)

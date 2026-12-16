# Contributing

Thank you for helping. Issues and pull requests are welcome in English or Russian.

## Report a problem

The best report has:

1. The command you ran.
2. A small DDL file (and `dq-rules.yml` or graph, if they matter) that shows
   the problem. Remove secrets and internal names first.
3. The check that ddl2dq generated and what you expected.
4. The output of `ddl2dq --version`.

## Build and test

It needs CMake 3.16+ and a C++17 compiler. The desktop app also needs Qt 6
(or Qt 5.15) with Widgets; pass `-DCMAKE_PREFIX_PATH=<Qt dir>` if CMake cannot
find it, or `-DDDL2DQ_BUILD_GUI=OFF` to build only the command line tool.

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

## Rules for code

- The core (`src/core`) and the command line tool use C++17 and the standard
  library only. Qt is used only in `src/gui`. Do not add other dependencies.
- New interface text goes through `L("...")`. Add the Russian translation to
  `src/gui/i18n.cpp`.
- Never execute user code and never connect to a database. The analysis must
  stay static.
- Generated SQL must stay valid for the dialect. Quote names with
  `quoteIdent`, never paste a name into SQL as is.
- Add a test in `tests/test_main.cpp` for each change in parsing, check
  selection or output.
- `third_party/dag2drawio` is a copy of the dag2drawio core. Do not change it
  here: fix it in dag2drawio and copy the new version.
- Format code with `clang-format` (the style is in `.clang-format`).

## Where things are

| File | What it does |
|---|---|
| `src/core/ddl.cpp` | DDL tokenizer and parser, dialect detection |
| `src/core/pipeline.cpp` | Graph: roles, sources, DAG schedules |
| `src/core/rules.cpp` | `dq-rules.yml` and defaults |
| `src/core/checks.cpp` | Which checks each table gets, and why |
| `src/core/emit.cpp` | SQL, dbt, SodaCL and Markdown output, Russian reasons |
| `src/core/report.cpp` | HTML report (also shown in the app) |
| `src/core/data.cpp` | JSON and YAML readers |
| `src/core/app.cpp` | File scanning and the whole run |
| `src/cli/main.cpp` | Command line tool |
| `src/gui/mainwindow.cpp` | App window, settings, background run, self-test |
| `src/gui/theme.cpp` | Light and dark themes |
| `src/gui/i18n.cpp` | Russian translation of the interface |
| `packaging/windows/ddl2dq.iss` | Inno Setup installer |
| `third_party/dag2drawio` | DAG and SQL analysis (dag2drawio core) |

## Releases

1. Update the version in `CMakeLists.txt` and add a section to `CHANGELOG.md`.
2. Commit, then push a tag: `git tag v1.2.3 && git push origin v1.2.3`.
3. The `release` workflow builds all packages and creates the GitHub release.

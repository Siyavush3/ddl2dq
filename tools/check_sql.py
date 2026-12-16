#!/usr/bin/env python3
"""Parse every generated SQL file with sqlglot: python tools/check_sql.py DIR..."""
import pathlib
import sys

import sqlglot

bad = 0
files = 0
for d in sys.argv[1:]:
    for f in sorted(pathlib.Path(d).rglob("*.sql")):
        files += 1
        text = f.read_text(encoding="utf-8")
        dialect = "clickhouse" if "(clickhouse)" in text.splitlines()[0] else "postgres"
        try:
            sqlglot.parse_one(text, read=dialect, error_level=sqlglot.ErrorLevel.RAISE)
            print("ok  ", dialect.ljust(10), f)
        except Exception as e:  # noqa: BLE001 - report every parse error
            bad += 1
            print("FAIL", dialect.ljust(10), f, str(e)[:500])
if files == 0:
    print("no .sql files found")
    sys.exit(1)
sys.exit(1 if bad else 0)

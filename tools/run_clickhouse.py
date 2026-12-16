#!/usr/bin/env python3
"""Run a SQL file on a ClickHouse server over HTTP: python tools/run_clickhouse.py URL FILE

Used by CI. DDL written for a cluster is changed to run on one server:
ON CLUSTER is removed, Replicated*MergeTree becomes *MergeTree and
Distributed tables use the built-in "default" cluster.
"""
import re
import sys
import urllib.error
import urllib.request


def run(url: str, sql: str) -> str:
    req = urllib.request.Request(url, data=sql.encode("utf-8"), method="POST")
    try:
        with urllib.request.urlopen(req, timeout=60) as r:
            return r.read().decode("utf-8")
    except urllib.error.HTTPError as e:
        raise SystemExit(f"ClickHouse error:\n{e.read().decode('utf-8', 'replace')}\n--- query:\n{sql}")


def single_server(sql: str) -> str:
    sql = re.sub(r"\s+ON\s+CLUSTER\s+\w+", "", sql, flags=re.I)
    sql = re.sub(r"Replicated(\w*MergeTree)\(\s*'[^']*'\s*,\s*'[^']*'\s*,?\s*", r"\1(", sql)
    sql = re.sub(r"Distributed\(\s*\w+\s*,", "Distributed(default,", sql)
    return sql


def statements(text: str):
    text = "\n".join(line for line in text.splitlines() if not line.lstrip().startswith("--"))
    for part in text.split(";"):
        if part.strip():
            yield part.strip()


def main() -> None:
    url, path = sys.argv[1], sys.argv[2]
    text = open(path, encoding="utf-8").read()
    stmts = list(statements(single_server(text)))
    if len(stmts) > 1:  # DDL file
        for db in sorted(set(re.findall(r"CREATE TABLE (?:IF NOT EXISTS )?(\w+)\.", text))):
            run(url, f"CREATE DATABASE IF NOT EXISTS {db}")
        for s in stmts:
            run(url, s)
        print(f"{len(stmts)} statements ok")
        return
    out = run(url + "?default_format=PrettyCompactMonoBlock", stmts[0])
    print(out)


if __name__ == "__main__":
    main()

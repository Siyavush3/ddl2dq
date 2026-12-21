// SPDX-License-Identifier: MIT
// Unit tests without a framework: run the binary, a non-zero exit code means failure.
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <functional>
#include <iostream>
#include <string>
#include <vector>

#include "app.hpp"
#include "checks.hpp"
#include "data.hpp"
#include "ddl.hpp"
#include "emit.hpp"
#include "pipeline.hpp"
#include "rules.hpp"
#include "util.hpp"

using namespace dq;

namespace dq {
std::ostream& operator<<(std::ostream& os, Dialect d) { return os << dialectName(d); }
}  // namespace dq

namespace {

int gFailures = 0;
int gChecks = 0;
std::string gTest;

#define CHECK(cond)                                                                                   \
    do {                                                                                              \
        ++gChecks;                                                                                    \
        if (!(cond)) {                                                                                \
            ++gFailures;                                                                              \
            std::cerr << "FAIL [" << gTest << "] " << __FILE__ << ":" << __LINE__ << ": " #cond "\n"; \
        }                                                                                             \
    } while (0)

#define CHECK_EQ(a, b)                                                                                     \
    do {                                                                                                   \
        ++gChecks;                                                                                         \
        auto va_ = (a);                                                                                    \
        auto vb_ = (b);                                                                                    \
        if (!(va_ == vb_)) {                                                                               \
            ++gFailures;                                                                                   \
            std::cerr << "FAIL [" << gTest << "] " << __FILE__ << ":" << __LINE__ << ": " #a " == " #b     \
                      << "\n    got: " << va_ << "\n    expected: " << vb_ << "\n";                        \
        }                                                                                                  \
    } while (0)

#define CHECK_HAS(text, part)                                                                                 \
    do {                                                                                                      \
        ++gChecks;                                                                                            \
        std::string t_ = (text);                                                                              \
        std::string p_ = (part);                                                                              \
        if (t_.find(p_) == std::string::npos) {                                                               \
            ++gFailures;                                                                                      \
            std::cerr << "FAIL [" << gTest << "] " << __FILE__ << ":" << __LINE__ << ": missing \"" << p_ << "\"" \
                      << "\n--- in:\n" << t_ << "\n---\n";                                                     \
        }                                                                                                     \
    } while (0)

#define CHECK_NOT_HAS(text, part)                                                                           \
    do {                                                                                                    \
        ++gChecks;                                                                                          \
        std::string t_ = (text);                                                                            \
        std::string p_ = (part);                                                                            \
        if (t_.find(p_) != std::string::npos) {                                                             \
            ++gFailures;                                                                                    \
            std::cerr << "FAIL [" << gTest << "] " << __FILE__ << ":" << __LINE__ << ": unexpected \"" << p_ \
                      << "\"\n";                                                                            \
        }                                                                                                   \
    } while (0)

struct TestCase {
    const char* name;
    std::function<void()> fn;
};

std::vector<TestCase>& registry() {
    static std::vector<TestCase> r;
    return r;
}

struct Register {
    Register(const char* name, std::function<void()> fn) { registry().push_back({name, std::move(fn)}); }
};

#define TEST(name)                                     \
    void test_##name();                                \
    Register reg_##name(#name, test_##name);           \
    void test_##name()

std::string joined(const std::vector<std::string>& v) { return d2d::join(v, ","); }

std::vector<Table> ddl(const std::string& text, Dialect hint = Dialect::Unknown) {
    DdlResult r = parseDdl(text, "test.sql", hint);
    resolveTables(r.tables, r.warnings);
    return r.tables;
}

const Table* find(const std::vector<Table>& ts, const std::string& key) {
    for (const auto& t : ts) {
        if (t.key() == key) return &t;
    }
    return nullptr;
}

const TablePlan* findPlan(const Plan& p, const std::string& key) {
    for (const auto& tp : p.tables) {
        if (tp.table->key() == key) return &tp;
    }
    return nullptr;
}

std::vector<std::string> kinds(const TablePlan& tp, bool enforced = true) {
    std::vector<std::string> r;
    for (const auto& c : tp.checks) {
        if (!enforced && c.enforced) continue;
        if (std::find(r.begin(), r.end(), c.kind) == r.end()) r.push_back(c.kind);
    }
    return r;
}

const Check* findCheck(const TablePlan& tp, const std::string& id) {
    for (const auto& c : tp.checks) {
        if (c.id == id) return &c;
    }
    return nullptr;
}

std::string sourceDir() {
#ifdef DDL2DQ_SOURCE_DIR
    return DDL2DQ_SOURCE_DIR;
#else
    return ".";
#endif
}

// A small graph: raw.orders -(load task)-> stg.orders -> dm.orders (copy), stg.orders -> dm.sales (aggregate).
const char* kGraphJson = R"({
  "pages": [
    {"name": "DAGs",
     "nodes": [
       {"id": "dag:load", "label": "load", "kind": "dag", "variant": "", "parent": "", "subtitle": "schedule: 0 3 * * *", "files": ["dags/load.py:5"]},
       {"id": "dag:load/t:a", "label": "a", "kind": "task", "variant": "sql", "parent": "dag:load", "subtitle": "", "files": []},
       {"id": "dag:load/t:b", "label": "b", "kind": "task", "variant": "sql", "parent": "dag:load", "subtitle": "", "files": []},
       {"id": "dag:agg", "label": "agg", "kind": "dag", "variant": "", "parent": "", "subtitle": "Sales · schedule: @hourly", "files": []},
       {"id": "dag:agg/g:grp", "label": "grp", "kind": "group", "variant": "", "parent": "dag:agg", "subtitle": "", "files": []},
       {"id": "dag:agg/t:c", "label": "c", "kind": "task", "variant": "sql", "parent": "dag:agg/g:grp", "subtitle": "", "files": []},
       {"id": "tbl:raw.orders", "label": "orders", "kind": "table", "variant": "source", "parent": "", "subtitle": "", "files": []},
       {"id": "tbl:stg.orders", "label": "orders", "kind": "table", "variant": "intermediate", "parent": "", "subtitle": "", "files": []},
       {"id": "tbl:dm.orders", "label": "orders", "kind": "table", "variant": "final", "parent": "", "subtitle": "", "files": []},
       {"id": "tbl:dm.sales", "label": "sales", "kind": "table", "variant": "final", "parent": "", "subtitle": "", "files": []},
       {"id": "tbl:tmp.scratch", "label": "scratch", "kind": "table", "variant": "temp", "parent": "", "subtitle": "", "files": []}
     ],
     "edges": [
       {"from": "tbl:raw.orders", "to": "dag:load/t:a", "kind": "task_read", "label": ""},
       {"from": "dag:load/t:a", "to": "tbl:stg.orders", "kind": "task_write", "label": ""},
       {"from": "tbl:stg.orders", "to": "dag:load/t:b", "kind": "task_read", "label": ""},
       {"from": "dag:load/t:b", "to": "tbl:dm.orders", "kind": "task_write", "label": ""},
       {"from": "tbl:stg.orders", "to": "dag:agg/t:c", "kind": "task_read", "label": ""},
       {"from": "dag:agg/t:c", "to": "tbl:dm.sales", "kind": "task_write", "label": ""},
       {"from": "dag:load/t:a", "to": "dag:load/t:b", "kind": "dependency", "label": ""}
     ]},
    {"name": "Data flow",
     "nodes": [
       {"id": "dag:load", "label": "load", "kind": "pipeline", "variant": "", "parent": "", "subtitle": "schedule: 0 3 * * * · 2 tasks", "files": []},
       {"id": "tbl:raw.orders", "label": "orders", "kind": "table", "variant": "source", "parent": "", "subtitle": "", "files": []},
       {"id": "tbl:dm.orders", "label": "orders", "kind": "table", "variant": "final", "parent": "", "subtitle": "", "files": []}
     ],
     "edges": [
       {"from": "tbl:raw.orders", "to": "dag:load", "kind": "task_read", "label": ""},
       {"from": "dag:load", "to": "tbl:dm.orders", "kind": "task_write", "label": ""}
     ]}
  ]
})";

const char* kChDdl = R"SQL(
CREATE TABLE raw.orders (order_id UInt64, amount Decimal(18, 2), order_date Date, updated_at DateTime)
ENGINE = MergeTree PARTITION BY toYYYYMM(order_date) ORDER BY (order_date, order_id);
CREATE TABLE stg.orders AS raw.orders ENGINE = ReplacingMergeTree(updated_at) ORDER BY order_id;
CREATE TABLE dm.orders AS raw.orders ENGINE = ReplacingMergeTree(updated_at) PARTITION BY toYYYYMM(order_date) ORDER BY order_id;
CREATE TABLE dm.sales (sale_date Date, shop_id UInt32, revenue Decimal(18, 2), load_dttm DateTime)
ENGINE = MergeTree PARTITION BY sale_date ORDER BY (sale_date, shop_id);
CREATE TABLE tmp.scratch (x UInt8) ENGINE = Memory;
)SQL";

PipelineInfo graph() {
    PipelineInfo g;
    std::string err;
    bool ok = loadGraphJson(kGraphJson, g, err);
    if (!ok) std::cerr << "graph: " << err << "\n";
    return g;
}

// ---------------------------------------------------------------------------
// JSON and YAML
// ---------------------------------------------------------------------------
TEST(json_values) {
    Value v;
    std::string err;
    CHECK(parseJson(R"({"a": [1, 2.5, -3e2], "b": {"c": "x\"y\u00e9\ud83d\ude00"}, "t": true, "n": null})", v, err));
    CHECK(v.isMap());
    CHECK_EQ(v.get("a")->items.size(), size_t(3));
    CHECK_EQ(v.get("a")->items[2].number, -300.0);
    CHECK_EQ(v.get("b")->str("c"), std::string("x\"y\xC3\xA9\xF0\x9F\x98\x80"));
    CHECK(v.get("t")->boolean);
    CHECK(v.get("n")->isNull());
    CHECK(!parseJson("{\"a\": }", v, err));
    CHECK_HAS(err, "line 1");
    CHECK(!parseJson("{\"a\": 1} x", v, err));
}

TEST(yaml_block_and_flow) {
    const char* text = R"(# policy
version: 1
defaults:
  window_days: 2   # comment
  name: 'it''s'
  other: "a # not a comment"
roles:
  final: [unique, freshness]
  temp: []
list:
- a
- b
items:
  - name: x
    value: 1
  - name: y
    nested:
      k: v
inline: {a: 1, b: [x, y]}
block: |
  line 1
  line 2
empty:
)";
    Value v;
    std::string err;
    CHECK(parseYaml(text, v, err));
    CHECK_EQ(err, std::string());
    CHECK_EQ(v.str("version"), std::string("1"));
    CHECK_EQ(v.get("defaults")->str("window_days"), std::string("2"));
    CHECK_EQ(v.get("defaults")->str("name"), std::string("it's"));
    CHECK_EQ(v.get("defaults")->str("other"), std::string("a # not a comment"));
    CHECK_EQ(joined(v.get("roles")->get("final")->strings()), std::string("unique,freshness"));
    CHECK(v.get("roles")->get("temp")->isList());
    CHECK_EQ(v.get("roles")->get("temp")->items.size(), size_t(0));
    CHECK_EQ(joined(v.get("list")->strings()), std::string("a,b"));
    CHECK_EQ(v.get("items")->items.size(), size_t(2));
    CHECK_EQ(v.get("items")->items[1].get("nested")->str("k"), std::string("v"));
    CHECK_EQ(v.get("items")->items[0].str("value"), std::string("1"));
    CHECK_EQ(joined(v.get("inline")->get("b")->strings()), std::string("x,y"));
    CHECK_EQ(v.str("block"), std::string("line 1\nline 2\n"));
    CHECK(v.get("empty")->isNull());
}

TEST(yaml_errors) {
    Value v;
    std::string err;
    CHECK(!parseYaml("a:\n\tb: 1\n", v, err));
    CHECK_HAS(err, "tabs");
    CHECK(!parseYaml("a: 1\n   b: 2\n", v, err));
    CHECK_HAS(err, "line 2");
    CHECK(parseYaml("", v, err));
    CHECK(v.isNull());
}

TEST(value_conversions) {
    Value v;
    v.type = Value::String;
    v.text = "5%";
    double d = 0;
    CHECK(v.toNumber(d));
    CHECK(std::fabs(d - 0.05) < 1e-12);
    v.text = "yes";
    bool b = false;
    CHECK(v.toBool(b) && b);
    v.text = "abc";
    CHECK(!v.toNumber(d));
}

// ---------------------------------------------------------------------------
// DDL
// ---------------------------------------------------------------------------
TEST(ddl_clickhouse_columns_and_keys) {
    auto ts = ddl(R"SQL(
-- comment
CREATE TABLE IF NOT EXISTS db.events ON CLUSTER '{cluster}'
(
    `event time` DateTime64(3, 'UTC') CODEC(Delta, ZSTD),
    event_date   Date MATERIALIZED toDate(`event time`),
    alias_col    String ALIAS lower(kind),
    user_id      UInt64 COMMENT 'user',
    kind         LowCardinality(Nullable(String)),
    status       Enum8('new' = 1, 'it''s' = 2),
    tags         Array(String),
    amount       Nullable(Decimal(18, 2)) DEFAULT 0,
    note         String NULL,
    INDEX idx_kind kind TYPE set(100) GRANULARITY 4,
    CONSTRAINT c_amount CHECK amount >= 0
)
ENGINE = ReplicatedReplacingMergeTree('/ch/{shard}/events', '{replica}', `event time`)
PARTITION BY toYYYYMM(event_date)
ORDER BY (user_id, intHash32(user_id), `event time`)
SAMPLE BY intHash32(user_id)
TTL event_date + INTERVAL 30 DAY
SETTINGS index_granularity = 8192
COMMENT 'events';
)SQL");
    CHECK_EQ(ts.size(), size_t(1));
    const Table& t = ts[0];
    CHECK_EQ(t.dialect, Dialect::ClickHouse);
    CHECK_EQ(t.fullName(), std::string("db.events"));
    CHECK_EQ(t.columns.size(), size_t(9));
    CHECK_EQ(t.columns[0].name, std::string("event time"));
    CHECK(t.columns[0].cls == TypeClass::DateTime);
    CHECK(!t.columns[0].nullable);
    CHECK(t.columns[1].cls == TypeClass::Date);
    CHECK(!t.columns[1].computed);  // MATERIALIZED is stored
    CHECK(t.columns[2].computed);   // ALIAS is not
    CHECK_EQ(t.columns[3].comment, std::string("user"));
    CHECK(t.columns[4].nullable);
    CHECK(t.columns[4].cls == TypeClass::String);
    CHECK_EQ(joined(t.columns[5].enumValues), std::string("new,it's"));
    CHECK(t.columns[6].cls == TypeClass::Array);
    CHECK(t.columns[7].nullable);
    CHECK(t.columns[7].cls == TypeClass::Decimal);
    CHECK(t.columns[8].nullable);  // String NULL
    CHECK_EQ(t.orderBy.size(), size_t(3));
    CHECK_EQ(t.orderBy[1], std::string("intHash32(user_id)"));
    CHECK_EQ(t.orderBy[2], std::string("`event time`"));
    CHECK_EQ(joined(t.partitionBy), std::string("toYYYYMM(event_date)"));
    CHECK_EQ(t.engineFamily(), std::string("ReplacingMergeTree"));
    CHECK(t.mergesBySortingKey());
    CHECK_EQ(t.comment, std::string("events"));
    CHECK_EQ(t.checks.size(), size_t(1));
    CHECK_EQ(joined(columnsIn("toYYYYMM(event_date)", t)), std::string("event_date"));
}

TEST(ddl_clickhouse_distributed_and_as) {
    auto ts = ddl(R"SQL(
CREATE TABLE s.t_local ON CLUSTER c (id UInt64, d Date) ENGINE = ReplicatedCollapsingMergeTree(sign)
PARTITION BY d ORDER BY id;
CREATE TABLE s.t ON CLUSTER c AS s.t_local ENGINE = Distributed(c, s, t_local, rand());
CREATE TABLE s.t2 AS s.t_local ENGINE = Distributed('c', currentDatabase(), 't_local');
CREATE TABLE s.copy AS s.t_local;
CREATE TABLE s.ctas ENGINE = MergeTree ORDER BY id AS SELECT 1 AS id;
)SQL");
    const Table* local = find(ts, "s.t_local");
    const Table* dist = find(ts, "s.t");
    const Table* dist2 = find(ts, "s.t2");
    const Table* copy = find(ts, "s.copy");
    CHECK(local && dist && dist2 && copy);
    if (!local || !dist || !dist2 || !copy) return;
    CHECK_EQ(dist->columns.size(), size_t(2));
    CHECK_EQ(dist->distributedOver, std::string("s.t_local"));
    CHECK_EQ(dist2->distributedOver, std::string("s.t_local"));
    CHECK_EQ(dist->engine, std::string("Distributed"));
    CHECK_EQ(dist->engineFamily(), std::string("CollapsingMergeTree"));
    CHECK(dist->mergesBySortingKey());
    CHECK_EQ(joined(dist->orderBy), std::string("id"));
    CHECK(!local->storedIn.empty());
    CHECK_EQ(copy->columns.size(), size_t(2));
    CHECK_EQ(copy->engineFamily(), std::string("CollapsingMergeTree"));
    CHECK(find(ts, "s.ctas") == nullptr);  // CREATE ... AS SELECT: no columns to check, skipped
}

TEST(ddl_postgres_constraints) {
    auto ts = ddl(R"SQL(
SET search_path = public;
\connect shop
CREATE OR REPLACE FUNCTION f() RETURNS int AS $body$ CREATE TABLE fake (x int); $body$ LANGUAGE sql;
CREATE TABLE IF NOT EXISTS public."Order Items" (
    id          bigserial PRIMARY KEY,
    "OrderId"   bigint NOT NULL REFERENCES orders (id),
    sku         character varying(64) NOT NULL,
    qty         integer CHECK (qty > 0),
    state       text CONSTRAINT state_ck CHECK (state IN ('a', 'b')),
    created     timestamp with time zone DEFAULT now() NOT NULL,
    price       numeric(12, 2),
    UNIQUE ("OrderId", sku)
);
CREATE TABLE shop.events (
    event_id bigint NOT NULL,
    kind character varying(16),
    ts timestamp without time zone,
    CONSTRAINT kind_ck CHECK (((kind)::text = ANY ((ARRAY['x'::character varying, 'y'::character varying])::text[])))
);
ALTER TABLE ONLY shop.events ADD CONSTRAINT events_pkey PRIMARY KEY (event_id), ALTER COLUMN ts SET NOT NULL;
CREATE UNIQUE INDEX CONCURRENTLY IF NOT EXISTS ev_kind ON shop.events USING btree (kind, ts);
CREATE UNIQUE INDEX ev_partial ON shop.events (kind) WHERE kind IS NOT NULL;
CREATE INDEX ev_plain ON shop.events (ts);
)SQL");
    CHECK_EQ(ts.size(), size_t(2));
    const Table* oi = find(ts, "public.order items");
    CHECK(oi != nullptr);
    if (oi) {
        CHECK_EQ(oi->dialect, Dialect::Postgres);
        CHECK_EQ(joined(oi->primaryKey), std::string("id"));
        CHECK_EQ(oi->uniqueKeys.size(), size_t(1));
        CHECK_EQ(joined(oi->uniqueKeys[0]), std::string("\"OrderId\",sku"));
        CHECK(!oi->column("id")->nullable);
        CHECK(!oi->column("OrderId")->nullable);
        CHECK(oi->column("qty")->nullable);
        CHECK(oi->column("created")->cls == TypeClass::DateTime);
        CHECK(!oi->column("created")->nullable);
        CHECK(oi->column("sku")->cls == TypeClass::String);
        CHECK_EQ(joined(oi->column("state")->enumValues), std::string("a,b"));
        CHECK(oi->column("qty")->enumValues.empty());
    }
    const Table* ev = find(ts, "shop.events");
    CHECK(ev != nullptr);
    if (ev) {
        CHECK_EQ(joined(ev->primaryKey), std::string("event_id"));
        CHECK_EQ(joined(ev->column("kind")->enumValues), std::string("x,y"));
        CHECK(!ev->column("ts")->nullable);
        CHECK(ev->column("kind")->nullable);
        CHECK_EQ(ev->uniqueKeys.size(), size_t(1));  // the partial index does not count
        if (!ev->uniqueKeys.empty()) CHECK_EQ(joined(ev->uniqueKeys[0]), std::string("kind,ts"));
    }
}

TEST(ddl_greenplum) {
    auto ts = ddl(R"SQL(
CREATE TABLE m.f (id bigint NOT NULL, d date, v numeric) WITH (appendoptimized=true) DISTRIBUTED BY (id)
PARTITION BY RANGE (d) (START (date '2026-01-01') END (date '2027-01-01') EVERY (INTERVAL '1 month'));
CREATE TABLE m.g (id int) DISTRIBUTED RANDOMLY;
CREATE TABLE m.h (id int);
CREATE TABLE m.f_tmp (LIKE m.f) DISTRIBUTED BY (id);
)SQL");
    const Table* f = find(ts, "m.f");
    CHECK(f != nullptr);
    if (!f) return;
    CHECK_EQ(f->dialect, Dialect::Greenplum);
    CHECK_EQ(joined(f->distributedBy), std::string("id"));
    CHECK_EQ(joined(f->partitionBy), std::string("d"));
    CHECK_EQ(find(ts, "m.g")->dialect, Dialect::Greenplum);
    CHECK_EQ(find(ts, "m.h")->dialect, Dialect::Greenplum);  // same file
    CHECK_EQ(find(ts, "m.f_tmp")->columns.size(), size_t(3));
    CHECK(!find(ts, "m.f_tmp")->column("id")->nullable);
}

TEST(ddl_dialect_hint_and_warnings) {
    DdlResult r = parseDdl("CREATE TABLE a (id int); CREATE TABLE b AS SELECT 1;", "x.sql", Dialect::Greenplum);
    CHECK_EQ(r.tables.size(), size_t(1));
    CHECK_EQ(r.tables[0].dialect, Dialect::Greenplum);
    CHECK_EQ(r.warnings.size(), size_t(1));
    CHECK_HAS(r.warnings[0], "AS SELECT");
    Dialect d;
    CHECK(parseDialect("CH", d) && d == Dialect::ClickHouse);
    CHECK(parseDialect("postgresql", d) && d == Dialect::Postgres);
    CHECK(!parseDialect("oracle", d));
}

// ---------------------------------------------------------------------------
// Graph
// ---------------------------------------------------------------------------
TEST(graph_roles_and_links) {
    PipelineInfo g = graph();
    CHECK_EQ(g.role("raw.orders"), std::string("source"));
    CHECK_EQ(g.role("stg.orders"), std::string("intermediate"));
    CHECK_EQ(g.role("dm.orders"), std::string("final"));
    CHECK_EQ(g.role("dm.sales"), std::string("final"));
    CHECK_EQ(g.role("tmp.scratch"), std::string("temp"));
    // The data flow page links raw.orders to dm.orders through the whole DAG: not a direct source.
    CHECK_EQ(g.singleSource("dm.orders"), std::string("stg.orders"));
    CHECK_EQ(g.singleSource("dm.sales"), std::string("stg.orders"));
    auto w = g.writersOf("dm.sales");
    CHECK_EQ(w.size(), size_t(1));
    if (!w.empty()) {
        CHECK_EQ(w[0]->name, std::string("agg"));
        CHECK_EQ(w[0]->schedule, std::string("@hourly"));
    }
    CHECK_EQ(g.dags.at("dag:load").schedule, std::string("0 3 * * *"));
    CHECK_EQ(g.dags.at("dag:load").file, std::string("dags/load.py:5"));
    std::string err;
    PipelineInfo bad;
    CHECK(!loadGraphJson("{\"x\": 1}", bad, err));
    CHECK_HAS(err, "pages");
}

TEST(schedule_periods) {
    CHECK_EQ(schedulePeriodHours("@daily"), 24.0);
    CHECK_EQ(schedulePeriodHours("'@hourly'"), 1.0);
    CHECK_EQ(schedulePeriodHours("None"), 0.0);
    CHECK_EQ(schedulePeriodHours("@once"), 0.0);
    CHECK_EQ(schedulePeriodHours("0 3 * * *"), 24.0);
    CHECK_EQ(schedulePeriodHours("*/15 * * * *"), 0.25);
    CHECK_EQ(schedulePeriodHours("0 */6 * * *"), 6.0);
    CHECK_EQ(schedulePeriodHours("0 9,18 * * *"), 15.0);  // 18:00 -> 9:00 next day
    CHECK_EQ(schedulePeriodHours("0 9 * * 1-5"), 72.0);   // Friday -> Monday
    CHECK_EQ(schedulePeriodHours("0 9 * * MON"), 168.0);
    CHECK_EQ(schedulePeriodHours("0 0 1 * *"), 744.0);
    CHECK_EQ(schedulePeriodHours("timedelta(hours=6)"), 6.0);
    CHECK_EQ(schedulePeriodHours("timedelta(days=1)"), 24.0);
    CHECK_EQ(schedulePeriodHours("[Dataset('s3://x')]"), 0.0);
    CHECK_EQ(scheduleFromSubtitle("Daily load\nschedule: 0 3 * * * \xC2\xB7 11 tasks"), std::string("0 3 * * *"));
}

// ---------------------------------------------------------------------------
// Rules
// ---------------------------------------------------------------------------
TEST(rules_load) {
    Rules r = Rules::defaults();
    std::string err;
    std::vector<std::string> warnings;
    CHECK(loadRules(R"(
version: 1
defaults:
  null_share_max: 10%
  window_days: 0
  unique_order_by: yes
  bogus: 1
roles:
  final:
    checks: [unique, freshness, nonsense]
    max_lag_hours: 12
  intermediate: [not_empty]
exclude: ["tmp.*"]
tables:
  dm.orders:
    key: [order_id]
    max_lag_hours: 6
    skip_checks: [volume]
    copy_of: stg.orders
  "dm.*":
    window_column: d
  old_table: skip
)",
                    r, err, warnings));
    CHECK_EQ(err, std::string());
    CHECK(std::fabs(r.nullShareMax - 0.1) < 1e-12);
    CHECK_EQ(r.windowDays, 0);
    CHECK(r.uniqueOrderBy);
    CHECK_EQ(joined(r.roles["final"].checks), std::string("unique,freshness"));
    CHECK(r.roles["final"].maxLagHours && *r.roles["final"].maxLagHours == 12);
    CHECK_EQ(joined(r.roles["intermediate"].checks), std::string("not_empty"));
    CHECK(r.excluded("tmp.x"));
    CHECK(!r.excluded("dm.x"));
    auto tr = r.tableRules("dm.orders");
    CHECK_EQ(tr.size(), size_t(2));
    if (tr.size() == 2) {
        CHECK_EQ(tr[0]->windowColumn, std::string("d"));  // glob first, exact name last
        CHECK_EQ(joined(tr[1]->key), std::string("order_id"));
        CHECK_EQ(tr[1]->copyOf, std::string("stg.orders"));
    }
    CHECK(r.tableRules("legacy.old_table").size() == 1 && r.tableRules("legacy.old_table")[0]->skip);
    CHECK_EQ(warnings.size(), size_t(2));  // bogus key, unknown check
    CHECK(globMatch("dm.*", "DM.Orders"));
    CHECK(globMatch("*_tm?", "x_tmp"));
    CHECK(!globMatch("dm.*", "stg.orders"));
}

// ---------------------------------------------------------------------------
// Checks
// ---------------------------------------------------------------------------
TEST(plan_roles_choose_checks) {
    auto ts = ddl(kChDdl);
    PipelineInfo g = graph();
    Plan p = makePlan(ts, g, Rules::defaults());
    const TablePlan* raw = findPlan(p, "raw.orders");
    const TablePlan* dm = findPlan(p, "dm.orders");
    const TablePlan* sales = findPlan(p, "dm.sales");
    CHECK(raw && dm && sales);
    CHECK(findPlan(p, "stg.orders") == nullptr);   // intermediate: nothing
    CHECK(findPlan(p, "tmp.scratch") == nullptr);  // temp: nothing
    if (!raw || !dm || !sales) return;
    CHECK_EQ(raw->role, std::string("source"));
    CHECK_HAS(joined(kinds(*raw)), "schema");
    CHECK_NOT_HAS(joined(kinds(*raw)), "unique");
    CHECK_NOT_HAS(joined(kinds(*raw)), "volume");
    // dm.orders: ReplacingMergeTree -> unmerged instead of unique; a copy of stg.orders
    CHECK_HAS(joined(kinds(*dm)), "unmerged");
    CHECK_NOT_HAS(joined(kinds(*dm)), "unique");
    CHECK_HAS(joined(kinds(*dm)), "row_count_diff");
    CHECK_HAS(joined(kinds(*dm)), "volume");
    const Check* rc = findCheck(*dm, "source_rows");
    CHECK(rc != nullptr);
    if (rc) {
        CHECK_EQ(rc->otherName, std::string("stg.orders"));
        CHECK(rc->otherWindowColumn.empty());  // stg.orders has no PARTITION BY
    }
    const Check* fresh = findCheck(*dm, "lag_hours");
    CHECK(fresh != nullptr);
    if (fresh) {
        CHECK_EQ(fresh->columns[0], std::string("updated_at"));
        CHECK_EQ(fresh->threshold, 30.0);  // daily schedule + 25%
        CHECK_HAS(fresh->why, "0 3 * * *");
    }
    const Check* key = findCheck(*dm, "empty_order_id");
    CHECK(key && key->strict);  // ORDER BY of a Replacing table is the row key
    // dm.sales: aggregate of stg.orders, names differ -> no row_count_diff; MergeTree -> no unique
    CHECK_NOT_HAS(joined(kinds(*sales)), "row_count_diff");
    CHECK_NOT_HAS(joined(kinds(*sales)), "unique");
    CHECK_HAS(d2d::join(sales->notes, "\n"), "aggregate");
    CHECK_HAS(d2d::join(sales->notes, "\n"), "ORDER BY is not a unique key");
    const Check* sf = findCheck(*sales, "lag_hours");
    CHECK(sf && sf->columns[0] == "load_dttm" && sf->threshold == 2.0);  // hourly + 25%, at least +1 h
    CHECK_EQ(sales->windowColumn, std::string("sale_date"));
    CHECK(sales->windowIsDate);
}

TEST(plan_without_graph) {
    auto ts = ddl(kChDdl);
    Plan p = makePlan(ts, PipelineInfo(), Rules::defaults());
    // No graph: every table gets single-table checks, scratch is temp by name.
    CHECK(findPlan(p, "stg.orders") != nullptr);
    CHECK(findPlan(p, "tmp.scratch") == nullptr);
    const TablePlan* dm = findPlan(p, "dm.orders");
    CHECK(dm != nullptr);
    if (!dm) return;
    CHECK_EQ(dm->roleFrom, std::string("none"));
    CHECK_NOT_HAS(joined(kinds(*dm)), "row_count_diff");
    CHECK_NOT_HAS(joined(kinds(*dm)), "volume");
    const Check* fresh = findCheck(*dm, "lag_hours");
    CHECK(fresh && fresh->threshold == 26.0);
}

TEST(plan_rules_override) {
    auto ts = ddl(kChDdl);
    PipelineInfo g = graph();
    Rules r = Rules::defaults();
    std::string err;
    std::vector<std::string> w;
    CHECK(loadRules(R"(
roles:
  final:
    max_lag_hours: 24
  intermediate: [not_empty]
exclude: ["raw.*"]
tables:
  dm.sales:
    key: [sale_date, shop_id]
    copy_of: stg.orders
    not_null: [shop_id]
    accepted_values:
      shop_id: ["1", "2"]
    window_days: 3
    where: "shop_id > 0"
)",
                    r, err, w));
    Plan p = makePlan(ts, g, r);
    CHECK(findPlan(p, "raw.orders") == nullptr);
    CHECK(findPlan(p, "stg.orders") != nullptr);
    const TablePlan* sales = findPlan(p, "dm.sales");
    CHECK(sales != nullptr);
    if (!sales) return;
    const Check* u = findCheck(*sales, "key_dups");
    CHECK(u && !u->enforced && u->columns.size() == 2);
    CHECK(findCheck(*sales, "source_rows") != nullptr);
    CHECK(findCheck(*sales, "lag_hours") && findCheck(*sales, "lag_hours")->threshold == 24.0);
    CHECK(findCheck(*sales, "empty_shop_id") && findCheck(*sales, "empty_shop_id")->strict);
    CHECK(findCheck(*sales, "bad_shop_id") && !findCheck(*sales, "bad_shop_id")->enforced);
    CHECK_EQ(sales->windowDays, 3);
    CHECK_EQ(sales->where, std::string("shop_id > 0"));
    // --tables filter
    PlanOptions po;
    po.only = {"dm.*"};
    Plan only = makePlan(ts, g, r, po);
    for (const auto& tp : only.tables) CHECK(d2d::startsWith(tp.table->key(), "dm."));
}

TEST(plan_postgres_enforced) {
    auto ts = ddl(R"SQL(
CREATE TABLE crm.c (id bigint PRIMARY KEY, email text NOT NULL UNIQUE, parent_id bigint,
  kind text CHECK (kind IN ('a','b')), updated_at timestamptz, created date);
CREATE TABLE crm.nokey (x int, y_date date);
)SQL");
    Plan p = makePlan(ts, PipelineInfo(), Rules::defaults());
    const TablePlan* c = findPlan(p, "crm.c");
    CHECK(c != nullptr);
    if (!c) return;
    const Check* pk = findCheck(*c, "key_dups");
    CHECK(pk && pk->enforced);
    CHECK(findCheck(*c, "dups_email") && findCheck(*c, "dups_email")->enforced);
    CHECK(findCheck(*c, "null_id") && findCheck(*c, "null_id")->enforced);
    const Check* parent = findCheck(*c, "null_parent_id");
    CHECK(parent && !parent->enforced && !parent->strict);
    CHECK(findCheck(*c, "bad_kind") && findCheck(*c, "bad_kind")->enforced);
    CHECK(findCheck(*c, "lag_hours") != nullptr);
    std::string sql = emitSql(*c, EmitOptions());
    CHECK_HAS(sql, "enforced by the database");
    CHECK_HAS(sql, "coalesce(sum(CASE WHEN parent_id IS NULL THEN 1 ELSE 0 END), 0) AS null_parent_id");
    CHECK_NOT_HAS(sql, "count(DISTINCT id)");
    const TablePlan* nk = findPlan(p, "crm.nokey");
    CHECK(nk != nullptr);
    if (nk) CHECK_HAS(d2d::join(nk->notes, "\n"), "no PRIMARY KEY");
}

TEST(freshness_column_choice) {
    auto ts = ddl(R"SQL(
CREATE TABLE a.t1 (birth_date Date, event_date Date, updated_at DateTime) ENGINE = MergeTree ORDER BY tuple();
CREATE TABLE a.t2 (d Date, x UInt8) ENGINE = MergeTree PARTITION BY d ORDER BY x;
CREATE TABLE a.t3 (x UInt8, created DateTime) ENGINE = MergeTree ORDER BY x;
)SQL");
    std::string why;
    CHECK_EQ(findFreshnessColumn(*find(ts, "a.t1"), why)->name, std::string("updated_at"));
    CHECK_EQ(findFreshnessColumn(*find(ts, "a.t2"), why)->name, std::string("d"));
    CHECK_EQ(why, std::string("PARTITION BY column"));
    CHECK(findFreshnessColumn(*find(ts, "a.t3"), why) == nullptr);  // "created" is not a known name
}

// ---------------------------------------------------------------------------
// Output
// ---------------------------------------------------------------------------
TEST(emit_clickhouse_sql) {
    auto ts = ddl(kChDdl);
    PipelineInfo g = graph();
    Plan p = makePlan(ts, g, Rules::defaults());
    const TablePlan* dm = findPlan(p, "dm.orders");
    CHECK(dm != nullptr);
    if (!dm) return;
    std::string sql = emitSql(*dm, EmitOptions());
    CHECK_HAS(sql, "-- dm.orders (clickhouse), final table");
    CHECK_HAS(sql, "-- written by DAG load, schedule 0 3 * * *");
    CHECK_HAS(sql, "WITH m AS (");
    CHECK_HAS(sql, "count() AS total_rows");
    CHECK_HAS(sql, "(SELECT count() FROM dm.orders FINAL WHERE order_date >= today() - 1) AS rows_after_final");
    CHECK_HAS(sql, "countIf(order_id = 0) AS empty_order_id");
    CHECK_HAS(sql, "dateDiff('hour', max(updated_at), now())");
    CHECK_HAS(sql, "FROM dm.orders WHERE order_date >= today() - 1\n)");
    CHECK_HAS(sql, "(SELECT count() FROM stg.orders) AS source_rows");
    CHECK_HAS(sql, "(SELECT count() FROM dm.orders) AS target_rows");
    CHECK_HAS(sql, "target_rows >= source_rows * 0.5 AS ok_row_count_diff");
    CHECK_HAS(sql, "/ 7 AS avg_rows_before");
    CHECK_HAS(sql, "    *,\n");
    EmitOptions only;
    only.checkOnly = true;
    std::string sql2 = emitSql(*dm, only);
    CHECK_NOT_HAS(sql2, "    *,\n");
    CHECK_HAS(sql2, "AS ok_not_empty");
    CHECK_EQ(sqlFileName(*dm), std::string("dm.orders.sql"));
}

TEST(emit_escapes_literals) {
    // A value with a backslash and a quote must stay one string literal in ClickHouse and PostgreSQL.
    auto ts = ddl("CREATE TABLE a.t (id UInt64, k String, d Date) ENGINE = MergeTree PARTITION BY d ORDER BY id;");
    auto pg = ddl("CREATE TABLE b.t (id bigint PRIMARY KEY, k text);");
    ts.insert(ts.end(), pg.begin(), pg.end());
    Rules r = Rules::defaults();
    std::string err;
    std::vector<std::string> w;
    CHECK(loadRules("tables:\n  \"*.t\":\n    accepted_values:\n      k: ['x\\'' OR 1=1 --', \"it's\"]\n", r, err, w));
    CHECK_EQ(err, std::string());
    Plan p = makePlan(ts, PipelineInfo(), r);
    const TablePlan* a = findPlan(p, "a.t");
    const TablePlan* b = findPlan(p, "b.t");
    CHECK(a && b);
    if (!a || !b) return;
    CHECK_HAS(emitSql(*a, EmitOptions()), "k NOT IN ('x\\\\'' OR 1=1 --', 'it''s')");
    CHECK_HAS(emitSql(*b, EmitOptions()), "k NOT IN ('x\\'' OR 1=1 --', 'it''s')");
}

TEST(emit_quotes_identifiers) {
    CHECK_EQ(quoteIdent("order", Dialect::Postgres), std::string("\"order\""));
    CHECK_EQ(quoteIdent("OrderId", Dialect::Postgres), std::string("\"OrderId\""));
    CHECK_EQ(quoteIdent("OrderId", Dialect::ClickHouse), std::string("OrderId"));
    CHECK_EQ(quoteIdent("event time", Dialect::ClickHouse), std::string("`event time`"));
    CHECK_EQ(quoteIdent("ok_col", Dialect::Greenplum), std::string("ok_col"));
}

TEST(emit_dbt_soda_markdown) {
    auto ts = ddl(kChDdl);
    PipelineInfo g = graph();
    Rules r = Rules::defaults();
    std::string err;
    std::vector<std::string> w;
    loadRules("tables:\n  dm.sales:\n    key: [sale_date, shop_id]\n", r, err, w);
    Plan p = makePlan(ts, g, r);
    std::string dbt = emitDbt(p, EmitOptions());
    CHECK_HAS(dbt, "version: 2");
    CHECK_HAS(dbt, "  - name: dm\n    schema: dm\n    tables:");
    CHECK_HAS(dbt, "dbt_utils.unique_combination_of_columns:\n              combination_of_columns: [sale_date, shop_id]");
    CHECK_HAS(dbt, "error_after: {count: 30, period: hour}");
    CHECK_HAS(dbt, "loaded_at_field: 'updated_at'");
    CHECK_HAS(dbt, "# no standard dbt test, see the SQL file: unmerged");
    Value parsed;
    CHECK(parseYaml(dbt, parsed, err));  // our own YAML reader can read it back
    auto soda = emitSoda(p, EmitOptions());
    CHECK(soda.count("dm.yml") == 1);
    CHECK_HAS(soda["dm.yml"], "checks for sales:");
    CHECK_HAS(soda["dm.yml"], "  - duplicate_count(sale_date, shop_id) = 0");
    CHECK_HAS(soda["dm.yml"], "  - freshness(updated_at) < 30h");
    CHECK_HAS(soda["dm.yml"], "invalid values: [0]");
    CHECK(parseYaml(soda["dm.yml"], parsed, err));
    EmitOptions ru;
    ru.lang = "ru";
    std::string md = emitMarkdown(p, ru, "sql");
    CHECK_HAS(md, "## Проверки качества данных");
    CHECK_HAS(md, "| `dm.orders` | витрина | `load` (`0 3 * * *`) |");
    CHECK_HAS(md, "[dm.orders.sql](sql/dm.orders.sql)");
    CHECK_HAS(md, "- [ ] ");
    PlanOptions po;
    po.only = {"dm.sales"};
    std::string one = emitMarkdown(makePlan(ts, g, r, po), ru, "");
    CHECK_HAS(one, "Для таблицы `dm.sales` сгенерированы");
}

TEST(emit_html_report_and_russian_reasons) {
    auto ts = ddl(kChDdl);
    PipelineInfo g = graph();
    Plan p = makePlan(ts, g, Rules::defaults());
    EmitOptions ru;
    ru.lang = "ru";
    std::string html = emitHtml(p, ru, "sql");
    CHECK_HAS(html, "<!DOCTYPE html>");
    CHECK_HAS(html, "<html lang=\"ru\">");
    CHECK_HAS(html, "@media (prefers-color-scheme: dark)");
    CHECK_HAS(html, "<a href=\"sql/dm.orders.sql\">");
    CHECK_HAS(html, "<a name=\"t-dm-orders\">");
    CHECK_HAS(html, "витрина");
    CHECK_HAS(html, "схлопывает строки по ORDER BY");
    CHECK_NOT_HAS(html, "default value of a non-Nullable column");
    std::string dark = emitHtml(p, ru, "", "dark", false);
    CHECK_NOT_HAS(dark, "@media");
    CHECK_NOT_HAS(dark, "<h1>");
    CHECK_HAS(dark, "#0d1117");
    // Names with markup characters are escaped.
    CHECK_NOT_HAS(emitHtml(p, ru, ""), "<dm.");
    // Russian checklist has no English reasons left.
    std::string md = emitMarkdown(p, ru, "");
    for (const char* en : {"default value", "load time", "built only", "the table has rows", "in dq-rules.yml",
                           "not in the graph", "ORDER BY is not"}) {
        CHECK_NOT_HAS(md, en);
    }
    CHECK_EQ(explain("max_lag_hours for final tables", "ru"), std::string("max_lag_hours для витрин"));
    CHECK_EQ(explain("anything", "en"), std::string("anything"));
}

// ---------------------------------------------------------------------------
// Whole run on the examples
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// Values the code knows, new values, references
// ---------------------------------------------------------------------------
const ValueUse* findUse(const WriteQuery& w, const std::string& column, const std::string& context) {
    for (const auto& u : w.values) {
        if (u.ref.column == column && u.context == context) return &u;
    }
    return nullptr;
}

TEST(sql_values_and_joins) {
    auto ws = parseWrites(R"(
WITH o AS (SELECT order_id, status, source, kind FROM stg.orders WHERE status NOT IN ('test'))
INSERT INTO dm.sales (order_id, status_group, channel, region, pay, kind, flag, one)
SELECT o.order_id,
       CASE WHEN o.status IN ('paid', 'shipped') THEN 'done' WHEN o.status = 'cancelled' THEN 'lost' END AS g,
       multiIf(o.source = 'web', 'online', o.source = 'app', 'online', 'other') AS ch,
       dictGet('dict.regions', 'name', o.region_id) AS region,
       CAST(o.pay_type AS Enum8('card' = 1, 'cash' = 2)) AS pay,
       transform(o.kind, ['a', 'b'], ['x', 'y']) AS kind,
       if(o.mode = 'x', 1, if(o.mode = 'y', 2, throwIf(1))) AS flag,
       sum(CASE WHEN o.status = 'paid' THEN o.amount ELSE 0 END) AS one
FROM o
LEFT JOIN ref.shops s ON s.shop_id = o.shop_id AND s.active = 1
INNER JOIN ref.currencies USING (currency)
WHERE CASE o.status WHEN 'paid' THEN 1 WHEN 'new' THEN 0 ELSE NULL END = 1
)", "f.sql");
    CHECK_EQ(ws.size(), static_cast<size_t>(1));
    if (ws.empty()) return;
    const WriteQuery& w = ws[0];
    // The CTE column is the source column itself: the values go to stg.orders.status.
    const ValueUse* c = findUse(w, "status", "case");
    CHECK(c != nullptr);
    if (c) {
        CHECK_EQ(joined(c->ref.tables), std::string("stg.orders"));
        CHECK_EQ(c->fallback, std::string("none"));
        CHECK_EQ(c->column, std::string("status_group"));  // renamed by the INSERT column list
        CHECK_HAS(joined(c->values), "paid,shipped,cancelled");
    }
    const ValueUse* m = findUse(w, "source", "multiIf");
    CHECK(m && m->fallback == "value" && joined(m->values) == "web,app");
    const ValueUse* t = findUse(w, "kind", "transform");
    CHECK(t && t->fallback == "passthrough" && joined(t->values) == "a,b");
    const ValueUse* e = findUse(w, "pay_type", "enum_cast");
    CHECK(e && e->fallback == "error" && joined(e->values) == "card,cash");
    const ValueUse* ifs = findUse(w, "mode", "multiIf");
    CHECK(ifs && ifs->fallback == "error" && joined(ifs->values) == "x,y");
    // CASE with a single branch (sum of paid) is not a mapping of the values.
    int cases = 0;
    for (const auto& u : w.values) cases += u.context == "case" && u.ref.column == "status";
    CHECK_EQ(cases, 2);  // the mapping and the simple CASE in WHERE
    const ValueUse* f = findUse(w, "status", "filter");
    CHECK(f && joined(f->values) == "test");
    // Joins: LEFT JOIN on shop_id, INNER JOIN USING, dictGet.
    std::vector<std::string> kinds;
    for (const auto& j : w.joins) kinds.push_back(j.kind);
    CHECK_EQ(joined(kinds), std::string("dict,left,inner"));
    for (const auto& j : w.joins) {
        if (j.kind == "left") {
            CHECK_EQ(j.pairs.size(), static_cast<size_t>(1));  // s.active = 1 is not a pair
            CHECK_EQ(joined(j.joined), std::string("ref.shops"));
            CHECK_EQ(j.pairs[0].first.column, std::string("shop_id"));
        }
        if (j.kind == "inner") CHECK_EQ(j.pairs[0].second.column, std::string("currency"));
        if (j.kind == "dict") CHECK_EQ(j.pairs[0].first.column, std::string("region_id"));
    }
    // A negative branch handles every other value: no mapping.
    auto neg = parseWrites("INSERT INTO t SELECT CASE WHEN s = 'a' THEN 1 WHEN s = 'b' THEN 2 WHEN s NOT IN ('c') THEN 3 END "
                           "FROM src",
                           "g.sql");
    CHECK(!neg.empty() && findUse(neg[0], "s", "case") == nullptr);
    // Simple CASE and PostgreSQL casts.
    auto pg = parseWrites("INSERT INTO t (a) SELECT CASE x.s WHEN 'a'::text THEN 1 WHEN 'b'::text THEN 2 ELSE 0 END FROM src x",
                          "h.sql");
    const ValueUse* sc = pg.empty() ? nullptr : findUse(pg[0], "s", "case");
    CHECK(sc && sc->fallback == "value" && joined(sc->values) == "a,b" && sc->column == "a");
}

const char* const kValuesDdl = R"(
CREATE TABLE stg.orders (
    order_id    bigint PRIMARY KEY,
    customer_id bigint,
    shop_id     int,
    status      varchar(20),
    pay_type    text,
    order_type  text,
    order_date  date NOT NULL
) DISTRIBUTED BY (order_id) PARTITION BY RANGE (order_date) (DEFAULT PARTITION other);
CREATE TABLE ref.shops (shop_id int PRIMARY KEY, shop_name text);
CREATE TABLE crm.customers (customer_id bigint PRIMARY KEY, segment text);
CREATE TABLE dm.sales (
    order_id     bigint,
    status_group text,
    pay_type     text CHECK (pay_type IN ('card', 'cash')),
    shop_name    text
);
)";

TEST(plan_value_checks) {
    auto ts = ddl(kValuesDdl, Dialect::Greenplum);
    PipelineInfo g;
    g.haveSql = true;
    g.writes = parseWrites(R"(
INSERT INTO dm.sales (order_id, status_group, pay_type, shop_name)
SELECT o.order_id,
       CASE WHEN o.status = 'paid' THEN 'done' WHEN o.status IN ('cancelled', 'refunded') THEN 'lost' ELSE 'other' END,
       o.pay_type,
       s.shop_name
FROM stg.orders o
JOIN ref.shops s ON s.shop_id = o.shop_id
LEFT JOIN crm.customers c ON o.customer_id = c.customer_id
WHERE o.status <> 'test'
)", "dags/sql/sales.sql");
    Rules r = Rules::defaults();
    std::string err;
    std::vector<std::string> w;
    CHECK(loadRules(R"(
defaults:
  new_values_days: 14
tables:
  stg.orders:
    known_values:
      status: [draft]
)", r, err, w));
    Plan p = makePlan(ts, g, r);
    const TablePlan* o = findPlan(p, "stg.orders");
    CHECK(o != nullptr);
    if (!o) return;
    const Check* st = findCheck(*o, "unknown_status");
    CHECK(st != nullptr);
    if (st) {
        // CASE values, the filter value and the rules.
        CHECK_EQ(joined(st->values), std::string("paid,cancelled,refunded,test,draft"));
        CHECK(st->warn);
        CHECK_HAS(joined(st->details), "dm.sales.status_group: CASE: an unknown value falls into ELSE (dags/sql/sales.sql:2)");
    }
    // Copied into a CHECK (... IN ...) column: another value fails the insert.
    const Check* pay = findCheck(*o, "unknown_pay_type");
    CHECK(pay && !pay->warn && joined(pay->values) == "card,cash");
    CHECK_HAS(pay ? joined(pay->details) : std::string(), "Enum column: an unknown value fails the load");
    // References: INNER JOIN with the shops (rows are dropped), LEFT JOIN with the customers.
    const Check* shop = findCheck(*o, "orphan_shop_id");
    CHECK(shop && shop->otherName == "ref.shops" && shop->why == "JOIN drops rows without a match");
    const Check* cust = findCheck(*o, "orphan_customer_id");
    CHECK(cust && cust->why == "LEFT JOIN gives empty attributes for a missing key");
    // order_type: a status-like column without code: new values against the history.
    const Check* nv = findCheck(*o, "new_order_type");
    CHECK(nv && nv->periodDays == 14 && nv->warn);
    CHECK(findCheck(*o, "new_status") == nullptr);  // covered by unknown_values
    // The reference tables are keyed by the join columns: no checks of their own from the joins.
    const TablePlan* shops = findPlan(p, "ref.shops");
    CHECK(!shops || findCheck(*shops, "orphan_shop_id") == nullptr);

    // SQL: warnings are warn_* columns, errors ok_*; --check-only keeps only ok_*.
    EmitOptions eo;
    std::string sql = emitSql(*o, eo);
    CHECK_HAS(sql, "coalesce(sum(CASE WHEN status IS NOT NULL AND status NOT IN ('paid', 'cancelled', 'refunded', 'test', 'draft') THEN 1 ELSE 0 END), 0) AS unknown_status");
    CHECK_HAS(sql, "unknown_status = 0 AS warn_unknown_status");
    CHECK_HAS(sql, "unknown_pay_type = 0 AS ok_unknown_pay_type");
    CHECK_HAS(sql, "shop_id NOT IN (SELECT shop_id FROM ref.shops)");
    CHECK_HAS(sql, "order_type NOT IN (SELECT DISTINCT order_type FROM stg.orders WHERE order_date >= current_date - 15 AND order_date < current_date - 1");
    CHECK_HAS(sql, "min(CASE WHEN status IS NOT NULL");
    eo.checkOnly = true;
    std::string only = emitSql(*o, eo);
    CHECK_NOT_HAS(only, "warn_");
    CHECK_HAS(only, "AS ok_unknown_pay_type");

    // dbt and SodaCL: warnings do not fail.
    std::string dbt = emitDbt(p, eo);
    CHECK_HAS(dbt, "- relationships:\n                  to: source('ref', 'shops')\n                  field: shop_id\n"
                   "                  config:\n                    severity: warn");
    auto soda = emitSoda(p, eo);
    CHECK_HAS(soda["stg.yml"], "  - invalid_count(status):\n      valid values: ['paid', 'cancelled', 'refunded', 'test', 'draft']\n      warn: when > 0");
    // Markdown in Russian.
    eo.lang = "ru";
    std::string md = emitMarkdown(p, eo, "");
    CHECK_HAS(md, "`status` только значения, которые знает код: `paid`");
    CHECK_HAS(md, "— предупреждение");
    CHECK_HAS(md, "неизвестное значение попадёт в ELSE");
    CHECK_HAS(md, "все `shop_id` есть в `ref.shops` (`shop_id`)");
}

TEST(plan_value_checks_clickhouse) {
    auto ts = ddl(R"(
CREATE TABLE raw.events (event_date Date, user_id UInt64, event_type LowCardinality(String), user_name String,
                         platform Enum8('ios' = 1, 'web' = 2))
ENGINE = MergeTree PARTITION BY event_date ORDER BY (event_date, user_id);
CREATE TABLE raw.clicks (user_id UInt64, click_kind String) ENGINE = MergeTree ORDER BY user_id;
CREATE TABLE dict.users (user_id UInt64, country String) ENGINE = ReplacingMergeTree ORDER BY user_id;
)");
    PipelineInfo g;
    g.haveSql = true;
    g.writes = parseWrites(R"(
INSERT INTO dm.events
SELECT event_date, dictGet('dict.users', 'country', user_id) AS country, platform FROM raw.events
)", "e.sql");
    Rules r = Rules::defaults();
    std::string err;
    std::vector<std::string> w;
    CHECK(loadRules("tables:\n  raw.clicks:\n    value_columns: [click_kind]\n    references:\n      user_id: dict.users.user_id\n",
                    r, err, w));
    Plan p = makePlan(ts, g, r);
    const TablePlan* ev = findPlan(p, "raw.events");
    CHECK(ev != nullptr);
    if (!ev) return;
    // event_type is status-like; user_name is not; platform is an Enum (the database checks it).
    CHECK(findCheck(*ev, "new_event_type") != nullptr);
    CHECK(findCheck(*ev, "new_user_name") == nullptr);
    CHECK(findCheck(*ev, "new_platform") == nullptr);
    const Check* d = findCheck(*ev, "orphan_user_id");
    CHECK(d && d->otherName == "dict.users" && d->why == "dictGet returns the default for a missing key");
    std::string sql = emitSql(*ev, EmitOptions());
    CHECK_HAS(sql, "groupUniqArrayIf(10)(event_type, event_type IS NOT NULL AND event_type NOT IN (SELECT DISTINCT event_type FROM raw.events WHERE event_date >= today() - 31 AND event_date < today() - 1");
    // raw.clicks: no date column for the history; the reference comes from the rules.
    const TablePlan* cl = findPlan(p, "raw.clicks");
    CHECK(cl != nullptr);
    if (!cl) return;
    CHECK(findCheck(*cl, "new_click_kind") == nullptr);
    CHECK_HAS(joined(cl->notes), "new_values: no date partition column");
    const Check* ref = findCheck(*cl, "orphan_user_id");
    CHECK(ref && ref->why == "references in dq-rules.yml");
}

TEST(run_examples_graph_and_project_agree) {
    namespace fs = std::filesystem;
    std::string ex = sourceDir() + "/examples";
    if (!fs::exists(d2d::pathFromUtf8(ex + "/ddl"))) {
        std::cerr << "  (examples not found, skipped)\n";
        return;
    }
    Options a;
    a.ddl = {ex + "/ddl"};
    a.rules = ex + "/dq-rules.yml";
    a.graph = ex + "/graph.json";
    a.formats = {"md"};
    a.output = "-";
    RunResult ra;
    std::string err, mdGraph, mdProject;
    CHECK(run(a, ra, err, nullptr, &mdGraph));
    CHECK_EQ(err, std::string());
    Options b = a;
    b.graph.clear();
    b.projects = {ex + "/pipelines"};
    RunResult rb;
    CHECK(run(b, rb, err, nullptr, &mdProject));
    // The graph has no SQL: the project adds the checks of the values the code knows.
    CHECK_EQ(ra.tables, 7);
    CHECK_EQ(rb.tables, 8);
    CHECK_HAS(mdProject, "`source` only values the code knows: `web`, `app`, `shop` — warning");
    CHECK_HAS(mdProject, "every `customer_id` exists in `dict.customer_regions` (`customer_id`) — warning");
    CHECK_NOT_HAS(mdGraph, "values the code knows");
    // Everything else is the same.
    auto section = [](const std::string& md, const std::string& table) {
        size_t a = md.find("### `" + table + "`");
        size_t b = std::min(md.find("###", a + 4), md.find("<details>", a + 4));
        return a == std::string::npos ? std::string() : md.substr(a, b == std::string::npos ? std::string::npos : b - a);
    };
    for (const char* t : {"raw.orders", "dm.orders", "dm.daily_sales", "raw.events", "mart.customer_ltv", "dict.customer_regions"})
        CHECK_EQ(section(mdGraph, t), section(mdProject, t));
    CHECK_HAS(mdGraph, "`raw.orders_local`: local table, checked through raw.orders");
    CHECK_HAS(mdGraph, "`mart.customer_ltv_tmp`: temp table");
    CHECK_HAS(mdGraph, "rows ≥ 50% of the source `stg.orders`");

    // Files on disk
    fs::path out = fs::temp_directory_path() / "ddl2dq-test-out";
    std::error_code ec;
    fs::remove_all(out, ec);
    Options c = a;
    c.formats = {"sql", "dbt", "soda", "md"};
    c.output = d2d::pathToUtf8(out);
    RunResult rc;
    CHECK(run(c, rc, err, nullptr));
    CHECK(fs::exists(out / "sql" / "dm.orders.sql"));
    CHECK(fs::exists(out / "dbt" / "dq_sources.yml"));
    CHECK(fs::exists(out / "soda" / "crm.yml"));
    CHECK(fs::exists(out / "dq-checklist.md"));
    CHECK(!fs::exists(out / "dq-report.html"));  // not asked for in c.formats
    fs::remove_all(out, ec);

    Options bad = a;
    bad.formats = {"sql", "md"};
    CHECK(!run(bad, ra, err, nullptr, &mdGraph));
    CHECK_HAS(err, "one format");
}

}  // namespace

int main() {
    for (auto& t : registry()) {
        gTest = t.name;
        int before = gFailures;
        t.fn();
        std::cout << (gFailures == before ? "ok   " : "FAIL ") << t.name << "\n";
    }
    std::cout << "\n" << registry().size() << " tests, " << gChecks << " checks, " << gFailures << " failures\n";
    return gFailures == 0 ? 0 : 1;
}

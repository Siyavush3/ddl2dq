-- ClickHouse: local tables on every shard and Distributed tables over them.

CREATE TABLE IF NOT EXISTS raw.orders_local ON CLUSTER main
(
    order_id     UInt64,
    customer_id  UInt64,
    status       Enum8('new' = 1, 'paid' = 2, 'shipped' = 3, 'cancelled' = 4),
    source       LowCardinality(String),
    amount       Decimal(18, 2),
    promo_code   Nullable(String),
    order_date   Date,
    updated_at   DateTime
)
ENGINE = ReplicatedMergeTree('/clickhouse/tables/{shard}/raw/orders_local', '{replica}')
PARTITION BY toYYYYMM(order_date)
ORDER BY (order_date, order_id);

CREATE TABLE IF NOT EXISTS raw.orders ON CLUSTER main AS raw.orders_local
ENGINE = Distributed(main, raw, orders_local, cityHash64(order_id));

-- Orders after deduplication: the newest version of each order by updated_at.
CREATE TABLE IF NOT EXISTS stg.orders_local ON CLUSTER main AS raw.orders_local
ENGINE = ReplicatedReplacingMergeTree('/clickhouse/tables/{shard}/stg/orders_local', '{replica}', updated_at)
PARTITION BY toYYYYMM(order_date)
ORDER BY order_id;

CREATE TABLE IF NOT EXISTS stg.orders ON CLUSTER main AS stg.orders_local
ENGINE = Distributed(main, stg, orders_local, cityHash64(order_id));

CREATE TABLE IF NOT EXISTS dm.orders
(
    order_id     UInt64,
    customer_id  UInt64,
    status       Enum8('new' = 1, 'paid' = 2, 'shipped' = 3, 'cancelled' = 4),
    amount       Decimal(18, 2),
    order_date   Date,
    updated_at   DateTime,
    load_dttm    DateTime DEFAULT now()
)
ENGINE = ReplacingMergeTree(updated_at)
PARTITION BY toYYYYMM(order_date)
ORDER BY order_id;

CREATE TABLE IF NOT EXISTS dm.daily_sales
(
    sale_date    Date,
    shop_id      UInt32,
    channel      LowCardinality(String),
    region       LowCardinality(String),
    orders_cnt   UInt64,
    revenue      Decimal(18, 2),
    load_dttm    DateTime DEFAULT now()
)
ENGINE = MergeTree
PARTITION BY toYYYYMM(sale_date)
ORDER BY (sale_date, shop_id, channel, region)
COMMENT 'Sales by shop and day';

-- Reference table: the region of each customer, read with LEFT JOIN by daily_sales.
CREATE TABLE IF NOT EXISTS dict.customer_regions
(
    customer_id  UInt64,
    region_name  LowCardinality(String),
    updated_at   DateTime
)
ENGINE = ReplacingMergeTree(updated_at)
ORDER BY customer_id;

-- Not used by any pipeline in the examples: gets single-table checks only.
CREATE TABLE IF NOT EXISTS raw.events
(
    event_time   DateTime64(3),
    event_date   Date MATERIALIZED toDate(event_time),
    user_id      UInt64,
    event_type   LowCardinality(String),
    session_uuid UUID,
    payload      String
)
ENGINE = MergeTree
PARTITION BY event_date
ORDER BY (event_type, user_id, event_time)
TTL event_date + INTERVAL 90 DAY;

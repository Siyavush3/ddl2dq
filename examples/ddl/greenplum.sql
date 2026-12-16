-- Greenplum: the analytics mart.

CREATE TABLE mart.customer_ltv (
    customer_id  bigint NOT NULL,
    segment      text,
    orders_cnt   integer,
    ltv          numeric(18, 2),
    calc_date    date NOT NULL,
    updated_at   timestamp
)
WITH (appendoptimized = true, orientation = column, compresstype = zstd)
DISTRIBUTED BY (customer_id)
PARTITION BY RANGE (calc_date)
(
    START (date '2026-01-01') INCLUSIVE
    END (date '2027-01-01') EXCLUSIVE
    EVERY (INTERVAL '1 month')
);

-- Filled by the pipeline and swapped with the main table.
CREATE TABLE mart.customer_ltv_tmp (LIKE mart.customer_ltv)
DISTRIBUTED BY (customer_id);

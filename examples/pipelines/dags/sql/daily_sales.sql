-- Sales by shop, channel, region and day.
-- The channel comes from the order source; the region from the reference table.
INSERT INTO dm.daily_sales (sale_date, shop_id, channel, region, orders_cnt, revenue)
SELECT o.order_date,
       cityHash64(o.source) % 100 AS shop_id,
       CASE
           WHEN o.source IN ('web', 'app') THEN 'online'
           WHEN o.source = 'shop' THEN 'offline'
       END AS channel,
       r.region_name AS region,
       count(),
       sum(o.amount)
FROM stg.orders AS o FINAL
LEFT JOIN dict.customer_regions AS r ON r.customer_id = o.customer_id
WHERE o.order_date = yesterday()
GROUP BY o.order_date, shop_id, channel, region;

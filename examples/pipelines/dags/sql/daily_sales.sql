INSERT INTO dm.daily_sales (sale_date, shop_id, orders_cnt, revenue)
SELECT order_date, cityHash64(source) % 100 AS shop_id, count(), sum(amount)
FROM stg.orders FINAL
WHERE order_date = yesterday()
GROUP BY order_date, shop_id;

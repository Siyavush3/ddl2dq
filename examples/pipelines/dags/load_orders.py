"""Orders: deduplicate raw orders and publish them to the mart."""
from datetime import datetime

from airflow import DAG
from airflow.providers.common.sql.operators.sql import SQLExecuteQueryOperator

with DAG(
    dag_id="load_orders",
    schedule="0 3 * * *",
    start_date=datetime(2026, 1, 1),
    catchup=False,
    tags=["orders"],
    template_searchpath=["/opt/airflow/sql"],
) as dag:
    dedup = SQLExecuteQueryOperator(
        task_id="dedup_orders",
        conn_id="clickhouse",
        sql="""
            INSERT INTO stg.orders
            SELECT * FROM raw.orders
            WHERE order_date >= today() - 3
        """,
    )

    publish = SQLExecuteQueryOperator(
        task_id="publish_orders",
        conn_id="clickhouse",
        sql="""
            INSERT INTO dm.orders (order_id, customer_id, status, amount, order_date, updated_at)
            SELECT order_id, customer_id, status, amount, order_date, updated_at
            FROM stg.orders FINAL
            WHERE order_date >= today() - 3
        """,
    )

    dedup >> publish

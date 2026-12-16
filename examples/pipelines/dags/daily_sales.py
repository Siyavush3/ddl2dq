"""Sales by shop and day, built after the orders."""
from datetime import datetime

from airflow import DAG
from airflow.providers.common.sql.operators.sql import SQLExecuteQueryOperator

with DAG(
    dag_id="daily_sales",
    schedule="@daily",
    start_date=datetime(2026, 1, 1),
    catchup=False,
) as dag:
    SQLExecuteQueryOperator(
        task_id="build_daily_sales",
        conn_id="clickhouse",
        sql="sql/daily_sales.sql",
    )

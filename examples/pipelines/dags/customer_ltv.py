"""Customer lifetime value: CRM customers and orders into the Greenplum mart, every 6 hours."""
from datetime import datetime, timedelta

from airflow import DAG
from airflow.providers.postgres.operators.postgres import PostgresOperator

with DAG(
    dag_id="customer_ltv",
    schedule="0 */6 * * *",
    start_date=datetime(2026, 1, 1),
    catchup=False,
    default_args={"retries": 2, "retry_delay": timedelta(minutes=10)},
) as dag:
    fill = PostgresOperator(
        task_id="fill_tmp",
        postgres_conn_id="greenplum",
        sql="""
            TRUNCATE mart.customer_ltv_tmp;
            INSERT INTO mart.customer_ltv_tmp (customer_id, segment, calc_date, updated_at)
            SELECT customer_id, segment, current_date, now()
            FROM crm.customers;
        """,
    )
    swap = PostgresOperator(
        task_id="swap",
        postgres_conn_id="greenplum",
        sql="INSERT INTO mart.customer_ltv SELECT * FROM mart.customer_ltv_tmp;",
    )
    fill >> swap

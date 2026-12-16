-- PostgreSQL: the CRM database, partly as pg_dump writes it.

CREATE TABLE crm.customers (
    customer_id  bigint PRIMARY KEY,
    email        varchar(255) NOT NULL UNIQUE,
    phone        text,
    segment      text CHECK (segment IN ('b2c', 'b2b', 'vip')),
    region_code  varchar(8),
    created_at   timestamptz NOT NULL DEFAULT now(),
    updated_at   timestamptz
);

CREATE TABLE crm.customer_events (
    event_id     bigint NOT NULL,
    customer_id  bigint NOT NULL,
    event_type   character varying(32) NOT NULL,
    event_ts     timestamp without time zone NOT NULL,
    channel      text,
    CONSTRAINT customer_events_type_check CHECK (((event_type)::text = ANY ((ARRAY['login'::character varying, 'purchase'::character varying, 'refund'::character varying])::text[])))
);

ALTER TABLE ONLY crm.customer_events
    ADD CONSTRAINT customer_events_pkey PRIMARY KEY (event_id);

CREATE UNIQUE INDEX customers_phone_uq ON crm.customers USING btree (phone) WHERE (phone IS NOT NULL);

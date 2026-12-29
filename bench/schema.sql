-- Generic synthetic schema for driver benchmarks

CREATE TABLE bench_catalog_items (
    id            NUMBER(12)     NOT NULL,
    region_code   VARCHAR2(16)   NOT NULL,
    sku_code      VARCHAR2(32)   NOT NULL,
    category_name VARCHAR2(64)   NOT NULL,
    unit_price    NUMBER(12, 2)  NOT NULL,
    status        NUMBER(2)      NOT NULL,
    batch_tag     VARCHAR2(32)   NOT NULL,
    notes         VARCHAR2(200),
    created_at    TIMESTAMP      DEFAULT SYSTIMESTAMP NOT NULL,
    updated_at    TIMESTAMP      DEFAULT SYSTIMESTAMP NOT NULL,
    CONSTRAINT pk_bench_catalog_items PRIMARY KEY (id)
);

CREATE INDEX idx_bench_cat_reg_status ON bench_catalog_items (region_code, status);
CREATE INDEX idx_bench_cat_batch ON bench_catalog_items (batch_tag);

CREATE TABLE bench_metric_events (
    id           NUMBER(12)     NOT NULL,
    item_id      NUMBER(12)     NOT NULL,
    node_id      NUMBER(6)      NOT NULL,
    state        NUMBER(2)      NOT NULL,
    metric_value NUMBER(14, 4)  NOT NULL,
    payload      VARCHAR2(200),
    recorded_at  TIMESTAMP      DEFAULT SYSTIMESTAMP NOT NULL,
    CONSTRAINT pk_bench_metric_events PRIMARY KEY (id)
);

CREATE INDEX idx_bench_evt_item_state ON bench_metric_events (item_id, state);

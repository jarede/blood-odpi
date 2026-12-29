#!/usr/bin/env python3
import json
import os
import sys
import time
from pathlib import Path

import oracledb
from dotenv import load_dotenv

BENCH_ITEMS = 2000
BENCH_EVENTS = 3000
BENCH_SELECT_ITERS = 5
BENCH_SINGLE_UPDATES = 100
BENCH_FETCH_ARRAY_SIZE = 1000

REGIONS = [f"REG-{i:02d}" for i in range(10)]
CATEGORIES = ["ALPHA", "BETA", "GAMMA", "DELTA", "EPSILON", "ZETA", "ETA", "THETA"]


def percentile(xs: list[float], pct: float) -> float:
    if not xs:
        return 0.0
    s = sorted(xs)
    idx = int((len(s) - 1) * pct)
    return s[idx]


def init_schema(conn: oracledb.Connection) -> None:
    sql_path = Path(__file__).parent / "schema.sql"
    content = sql_path.read_text(encoding="utf-8")
    statements = []
    buf = []
    for line in content.splitlines():
        if line.strip().startswith("--"):
            continue
        buf.append(line)
        if line.strip().endswith(";"):
            stmt = "\n".join(buf).strip().rstrip(";")
            if stmt:
                statements.append(stmt)
            buf = []
    with conn.cursor() as cur:
        for stmt in statements:
            try:
                cur.execute(stmt)
            except oracledb.DatabaseError as e:
                err = e.args[0]
                if err.code in (955, 1408):  # name/index already exists
                    continue
                raise
    conn.commit()
    print("schema: ready")


def run_cleanup(conn: oracledb.Connection) -> None:
    with conn.cursor() as cur:
        cur.execute(
            "DELETE FROM bench_metric_events WHERE item_id BETWEEN :1 AND :2",
            [1, BENCH_ITEMS],
        )
        cur.execute(
            "DELETE FROM bench_catalog_items WHERE batch_tag = :1",
            ["BENCH_RUN"],
        )
    conn.commit()


def main() -> int:
    load_dotenv()
    user = os.environ["ORACLE_USER"]
    password = os.environ["ORACLE_PASSWORD"]
    connect_string = os.environ["ORACLE_CONNECT_STRING"]
    lib_dir = os.environ.get("ORACLE_CLIENT_LIB_DIR", "")

    t_total_start = time.perf_counter_ns()
    t_conn_start = time.perf_counter_ns()
    if lib_dir:
        oracledb.init_oracle_client(lib_dir=lib_dir)
    else:
        oracledb.init_oracle_client()
    conn = oracledb.connect(user=user, password=password, dsn=connect_string)
    conn.ping()
    connect_ms = (time.perf_counter_ns() - t_conn_start) / 1e6

    if "--init-schema" in sys.argv:
        init_schema(conn)
        conn.close()
        return 0

    try:
        run_cleanup(conn)

        cat_rows = [
            (
                i,
                REGIONS[i % 10],
                f"SKU-{i}",
                CATEGORIES[i % 8],
                (i % 500) * 1.37 + 9.99,
                1,
                "BENCH_RUN",
                f"synthetic catalog note for item {i}",
            )
            for i in range(1, BENCH_ITEMS + 1)
        ]
        evt_rows = [
            (
                i,
                ((i - 1) % BENCH_ITEMS) + 1,
                (i % 16) + 1,
                1,
                (i % 1000) * 0.42 + 1.5,
                f"event-payload-{i}-region-{REGIONS[(((i - 1) % BENCH_ITEMS) + 1) % 10]}",
            )
            for i in range(1, BENCH_EVENTS + 1)
        ]

        # Workload 1: Bulk INSERT
        t_ins_start = time.perf_counter_ns()
        with conn.cursor() as cur:
            cur.executemany(
                "INSERT INTO bench_catalog_items (id, region_code, sku_code, category_name, unit_price, status, batch_tag, notes) VALUES (:1, :2, :3, :4, :5, :6, :7, :8)",
                cat_rows,
            )
            inserted_cat = cur.rowcount
            cur.executemany(
                "INSERT INTO bench_metric_events (id, item_id, node_id, state, metric_value, payload) VALUES (:1, :2, :3, :4, :5, :6)",
                evt_rows,
            )
            inserted_evt = cur.rowcount
        conn.commit()
        insert_ms = (time.perf_counter_ns() - t_ins_start) / 1e6

        # Workload 2: Heavy CTE + JOIN + Aggregation SELECT
        select_sql = (
            "WITH item_stats AS ("
            "SELECT item_id, COUNT(*) AS evt_cnt, AVG(metric_value) AS avg_val, MAX(metric_value) AS max_val "
            "FROM bench_metric_events WHERE state = :1 GROUP BY item_id"
            ") "
            "SELECT c.id, c.region_code, c.sku_code, c.category_name, c.unit_price, c.status, "
            "e.id AS evt_id, e.node_id, e.metric_value, e.payload, "
            "s.evt_cnt, s.avg_val, s.max_val "
            "FROM bench_catalog_items c "
            "JOIN bench_metric_events e ON e.item_id = c.id "
            "JOIN item_stats s ON s.item_id = c.id "
            "WHERE c.batch_tag = :2 AND c.status = :3 "
            "ORDER BY c.region_code, c.id, e.id"
        )
        select_durs: list[float] = []
        select_rows = 0
        checksum = 0
        t_sel_start = time.perf_counter_ns()
        for _ in range(BENCH_SELECT_ITERS):
            t_it = time.perf_counter_ns()
            with conn.cursor() as cur:
                cur.arraysize = BENCH_FETCH_ARRAY_SIZE
                cur.execute(select_sql, [1, "BENCH_RUN", 1])
                for row in cur:
                    checksum += int(row[0]) + int(row[6])
                    _ = (
                        str(row[1]),
                        str(row[2]),
                        str(row[3]),
                        float(row[4]),
                        int(row[5]),
                        int(row[7]),
                        float(row[8]),
                        str(row[9]),
                        int(row[10]),
                        float(row[11]),
                        float(row[12]),
                    )
                    select_rows += 1
            select_durs.append((time.perf_counter_ns() - t_it) / 1e6)
        select_total_ms = (time.perf_counter_ns() - t_sel_start) / 1e6

        # Workload 3: 100 conditional single-row UPDATEs + 1 batch UPDATE of 1,900 rows
        upd_sql = (
            "UPDATE bench_catalog_items "
            "SET status = :1, updated_at = SYSTIMESTAMP, notes = :2 "
            "WHERE id = :3 AND status = :4"
        )
        upd_single_durs: list[float] = []
        updated_single = 0
        t_upd_single_start = time.perf_counter_ns()
        with conn.cursor() as cur:
            for i in range(1, BENCH_SINGLE_UPDATES + 1):
                t_it = time.perf_counter_ns()
                cur.execute(upd_sql, [2, f"updated single {i}", i, 1])
                updated_single += cur.rowcount
                upd_single_durs.append((time.perf_counter_ns() - t_it) / 1e6)
        upd_single_total_ms = (time.perf_counter_ns() - t_upd_single_start) / 1e6

        batch_rows = [
            (2, f"updated batch {i}", i, 1)
            for i in range(BENCH_SINGLE_UPDATES + 1, BENCH_ITEMS + 1)
        ]
        t_upd_batch_start = time.perf_counter_ns()
        with conn.cursor() as cur:
            cur.executemany(upd_sql, batch_rows)
            updated_batch = cur.rowcount
        conn.commit()
        upd_batch_ms = (time.perf_counter_ns() - t_upd_batch_start) / 1e6

        # Workload 4: DELETE cleanup
        t_del_start = time.perf_counter_ns()
        with conn.cursor() as cur:
            cur.execute(
                "DELETE FROM bench_metric_events WHERE item_id BETWEEN :1 AND :2",
                [1, BENCH_ITEMS],
            )
            del_evt = cur.rowcount
            cur.execute(
                "DELETE FROM bench_catalog_items WHERE batch_tag = :1",
                ["BENCH_RUN"],
            )
            del_cat = cur.rowcount
        conn.commit()
        delete_ms = (time.perf_counter_ns() - t_del_start) / 1e6

        total_ms = (time.perf_counter_ns() - t_total_start) / 1e6

        result = {
            "driver": f"python-oracledb {oracledb.__version__} (thick)",
            "connect_ms": round(connect_ms, 2),
            "insert_ms": round(insert_ms, 2),
            "inserted_rows": inserted_cat + inserted_evt,
            "select_total_ms": round(select_total_ms, 2),
            "select_p50_ms": round(percentile(select_durs, 0.50), 2),
            "select_p95_ms": round(percentile(select_durs, 0.95), 2),
            "select_rows": select_rows,
            "update_single_total_ms": round(upd_single_total_ms, 2),
            "update_single_p50_ms": round(percentile(upd_single_durs, 0.50), 2),
            "update_single_p95_ms": round(percentile(upd_single_durs, 0.95), 2),
            "update_batch_ms": round(upd_batch_ms, 2),
            "updated_rows": updated_single + updated_batch,
            "delete_ms": round(delete_ms, 2),
            "deleted_rows": del_evt + del_cat,
            "total_ms": round(total_ms, 2),
            "checksum": checksum,
        }
        print("BENCH_JSON:" + json.dumps(result))
        return 0
    finally:
        conn.close()


if __name__ == "__main__":
    raise SystemExit(main())

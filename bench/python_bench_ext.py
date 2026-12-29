#!/usr/bin/env python3
"""Extended feature benchmark for python-oracledb (thick mode) vs oracle-client-blood.

Covers:
  1. Pooled acquire + parameterized SELECT (100 iterations)
  2. MERGE INTO batch upsert (500 rows)
  3. 32 KB CLOB insert + fetch round-trip (20 iterations)
  4. SYS.ODCINUMBERLIST (1,200-item TABLE(:1) lookup, 10 iterations)
  5. PL/SQL OUT param + INSERT ... RETURNING INTO (50 iterations)
"""

import json
import os
import time
from pathlib import Path

import oracledb
from dotenv import load_dotenv


def load_config() -> dict:
    load_dotenv(Path(__file__).resolve().parent.parent / ".env")
    return {
        "user": os.environ["ORACLE_USER"],
        "password": os.environ["ORACLE_PASSWORD"],
        "dsn": os.environ["ORACLE_CONNECT_STRING"],
        "lib_dir": os.environ.get("ORACLE_CLIENT_LIB_DIR") or None,
    }


def main() -> None:
    cfg = load_config()
    if cfg["lib_dir"]:
        oracledb.init_oracle_client(lib_dir=cfg["lib_dir"])

    t_total = time.perf_counter()
    pool = oracledb.create_pool(
        user=cfg["user"],
        password=cfg["password"],
        dsn=cfg["dsn"],
        min=1,
        max=4,
        increment=1,
        getmode=oracledb.POOL_GETMODE_TIMEDWAIT,
        wait_timeout=5000,
    )

    tbl = "bench_ext_tmp_py"
    with pool.acquire() as conn:
        with conn.cursor() as cur:
            try:
                cur.execute(f"DROP TABLE {tbl} PURGE")
            except oracledb.DatabaseError:
                pass
            cur.execute(
                f"CREATE TABLE {tbl} (id NUMBER PRIMARY KEY, label VARCHAR2(64), body CLOB)"
            )
            conn.commit()

    try:
        # 1. Pooled acquire + SELECT (100 iters)
        t0 = time.perf_counter()
        acc = 0
        for i in range(1, 101):
            with pool.acquire() as conn:
                with conn.cursor() as cur:
                    cur.execute("SELECT :1 + 10 FROM DUAL", [i])
                    row = cur.fetchone()
                    acc += int(row[0])
        pool_select_ms = (time.perf_counter() - t0) * 1000.0

        # 2. MERGE INTO batch upsert (500 rows)
        rows = [(i, f"item-{i}") for i in range(1, 501)]
        t0 = time.perf_counter()
        with pool.acquire() as conn:
            with conn.cursor() as cur:
                cur.executemany(
                    f"MERGE INTO {tbl} t USING (SELECT :1 AS id, :2 AS label FROM DUAL) s "
                    "ON (t.id = s.id) "
                    "WHEN MATCHED THEN UPDATE SET t.label = s.label "
                    "WHEN NOT MATCHED THEN INSERT (id, label) VALUES (s.id, s.label)",
                    rows,
                )
            conn.commit()
        merge_ms = (time.perf_counter() - t0) * 1000.0

        # 3. 32 KB CLOB insert + fetch (20 iters)
        payload = "0123456789ABCDEF0123456789abcdef" * 1024  # 32,768 bytes
        t0 = time.perf_counter()
        clob_bytes = 0
        with pool.acquire() as conn:
            with conn.cursor() as cur:
                cur.setinputsizes(None, None, oracledb.DB_TYPE_CLOB)
                for i in range(1001, 1021):
                    cur.execute(
                        f"INSERT INTO {tbl} (id, label, body) VALUES (:1, :2, :3)",
                        [i, f"clob-{i}", payload],
                    )
                    cur.execute(f"SELECT body FROM {tbl} WHERE id = :1", [i])
                    lob = cur.fetchone()[0]
                    text = lob.read() if hasattr(lob, "read") else (lob or "")
                    clob_bytes += len(text)
            conn.commit()
        clob_ms = (time.perf_counter() - t0) * 1000.0

        # 4. SYS.ODCINUMBERLIST (1,200 items, 10 iters)
        t0 = time.perf_counter()
        coll_sum = 0
        with pool.acquire() as conn:
            num_type = conn.gettype("SYS.ODCINUMBERLIST")
            nums = list(range(1, 1201))
            with conn.cursor() as cur:
                for _ in range(10):
                    obj = num_type.newobject(nums)
                    cur.execute("SELECT COUNT(*), SUM(COLUMN_VALUE) FROM TABLE(:1)", [obj])
                    c, s = cur.fetchone()
                    coll_sum += int(c) + int(s)
        coll_ms = (time.perf_counter() - t0) * 1000.0

        # 5. PL/SQL OUT param + INSERT ... RETURNING INTO (50 iters)
        t0 = time.perf_counter()
        ret_sum = 0
        with pool.acquire() as conn:
            with conn.cursor() as cur:
                out_v = cur.var(oracledb.NUMBER)
                ret_id = cur.var(oracledb.NUMBER)
                for i in range(2001, 2051):
                    cur.execute("BEGIN :out_v := :a + :b; END;", out_v=out_v, a=i, b=7)
                    ret_sum += int(out_v.getvalue())
                    cur.execute(
                        f"INSERT INTO {tbl} (id, label) VALUES (:id, :lbl) RETURNING id INTO :rid",
                        id=i,
                        lbl=f"ret-{i}",
                        rid=ret_id,
                    )
                    val = ret_id.getvalue()
                    ret_sum += int(val[0] if isinstance(val, list) else val)
            conn.commit()
        plsql_ret_ms = (time.perf_counter() - t0) * 1000.0
    finally:
        with pool.acquire() as conn:
            with conn.cursor() as cur:
                try:
                    cur.execute(f"DROP TABLE {tbl} PURGE")
                except oracledb.DatabaseError:
                    pass
            conn.commit()
        pool.close()

    total_ms = (time.perf_counter() - t_total) * 1000.0
    result = {
        "driver": "python-oracledb",
        "pool_select_ms": round(pool_select_ms, 2),
        "merge_ms": round(merge_ms, 2),
        "clob_ms": round(clob_ms, 2),
        "clob_bytes": clob_bytes,
        "coll_ms": round(coll_ms, 2),
        "plsql_ret_ms": round(plsql_ret_ms, 2),
        "total_ms": round(total_ms, 2),
        "check_acc": acc,
        "check_coll": coll_sum,
        "check_ret": ret_sum,
    }
    print("BENCH_EXT_JSON:" + json.dumps(result))


if __name__ == "__main__":
    main()

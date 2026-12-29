# blood-odpi

Unofficial native [ODPI-C](https://oracle.github.io/odpi/) (`v26.1.0`) database client for the [Blood](https://github.com/anomalyco/blood) programming language.

> [!NOTE]
> `blood-odpi` is an independent, unofficial community project and is not affiliated with, endorsed by, or sponsored by Oracle Corporation. Oracle is a registered trademark of Oracle and/or its affiliates.

> [!WARNING]
> Early work-in-progress. Both Blood (`0.0.x`) and this client are pre-1.0 and APIs may change.

## Why ODPI-C?

- **Security:** Delegates TNS, authentication, TLS 1.3 / mTLS, and Native Network Encryption (NNE) to the audited Oracle Instant Client (`libclntsh`).
- **Performance:** Binary TNS wire protocol via a thin C11 shim over ODPI-C, with zero garbage collection on the Blood side.
- **Charset handling:** Forces UTF-8 client encoding so Oracle transparently transcodes server character sets (e.g. `WE8MSWIN1252`, `AL32UTF8`).

## Prerequisites

- [Blood](https://github.com/anomalyco/blood) `>= 0.0.26`
- Oracle Instant Client (`libclntsh`) installed on the host at runtime (not required at compile time thanks to ODPI-C dynamic loading)
- A C11 compiler (Xcode Command Line Tools on macOS, Clang/GCC on Linux)

## Quick Start

1. Copy `.env.example` to `.env` and fill in your Oracle connection details:

```sh
cp .env.example .env
```

2. Check, test, and build:

```sh
blood check
blood test
blood build -o build/blood_odpi
```

3. Run the smoke test against your Oracle database:

```sh
./build/blood_odpi
```

It connects, pings, runs `SELECT 1 FROM DUAL`, reads `v$version`, and executes a parameterized bind query (`SELECT :1 + :2 AS total, :3 AS greeting FROM DUAL`).

## Features

- **Connection pooling:** ODPI-C session pool (`PoolConfig`, `PoolGetMode`: `Wait`, `NoWait`, `ForceGet`, `TimedWait`, `open_count`, `busy_count`).
- **Structured errors:** `OracleError` exposes numeric `ora_code` and `is_recoverable` with helpers (`is_unique_violation`, `is_resource_busy`, `is_table_or_view_not_found`, `is_call_timeout`, `is_connection_lost`).
- **Resilience & transactions:** `set_call_timeout(ms)`, `set_stmt_cache_size(n)`, `break_execution()`, `execute_autocommit()`, `exec_dml()`, and `Tx` rollback guard helper.
- **Full Oracle types & dynamic buffers:** Dynamic-resizing `get_str` / `get_bytes` (no 16 KB truncation), direct `CLOB` / `NCLOB` / `BLOB` read & bind, `OracleTimestamp` (`DATE` / `TIMESTAMP` / `TIMESTAMP WITH TIME ZONE` + `to_iso8601`), exact `NUMBER` via `define_as_str`, `last_rowid()`, and `col_info()`.
- **Named binds & array DML:** Positional (`:1`) and named (`:name` or `name`) binds; bulk array binds (`bind_{i64,f64,str}_array`) + `execute_many_ext` with `batch_errors` and `array_dml_rowcounts`.
- **PL/SQL & collections:** `Var` handles for `OUT`, `IN OUT`, `RETURNING ... INTO`, and `SYS_REFCURSOR` (`get_cursor()`); `build_call_proc_sql` / `build_call_func_sql`; Oracle object collections (`SYS.ODCINUMBERLIST`, `SYS.ODCIVARCHAR2LIST`).
- **Effects & ergonomics:** `OracleObserver` telemetry effect (`Noop`, `StderrLog`, `Stmt.execute_observed`) and `SqlDb` adapter service with `SqlDb.OraclePool` layer.

## Benchmarks

Latest run: **`v0.6.0`** · **2026-12-29** · **Blood `0.0.26 (#26b18274)`** · **ODPI-C `v26.1.0`**

Tested against **Oracle Database 19c ATP** (`sa-saopaulo-1`, 1-way TLS) using **Oracle Instant Client 23.26**, identical SQL, `fetchArraySize = 1000`, and matching integrity checks across both drivers:

### Extended Feature Benchmark (`v0.6.0`)

| Metric | `python-oracledb 26.2.0` (thick) | `blood-odpi` (release) | Improvement |
|---|---:|---:|---|
| **Total wall time** | `8.98 s` | **`6.94 s`** | **1.29× faster** |
| **32 KB `CLOB` round-trip (20×)** | `2,255.5 ms` | **`1,415.0 ms`** | **1.59× faster** |
| **`SYS.ODCINUMBERLIST` (1,200×, 10×)** | `606.6 ms` | **`397.6 ms`** | **1.53× faster** |
| **Total CPU (user + sys)** | `1.06 s` | **`0.31 s`** | **3.42× less CPU** |
| **Instructions retired** | `12.68 B` | **`3.06 B`** | **4.15× fewer** |
| **Peak memory footprint** | `38.9 MB` | **`14.7 MB`** | **2.65× less memory** |

### Core Workload (`v0.5.0`, 27,000 rows, checksum `35015000`)

| Metric | `python-oracledb 26.2.0` (thick) | `blood-odpi` (release) | Improvement |
|---|---:|---:|---|
| **Total wall time** | `5.91 s` | **`5.17 s`** | **1.14× faster** |
| **Connect + Ping (cold)** | `897.7 ms` | **`381.0 ms`** | **2.36× faster** |
| **Total CPU (user + sys)** | `0.95 s` | **`0.30 s`** | **3.17× less CPU** |
| **Instructions retired** | `13.14 B` | **`3.31 B`** | **3.97× fewer** |
| **Peak memory footprint** | `45.9 MB` | **`16.7 MB`** | **2.75× less memory** |
| **Max RSS** | `76.4 MB` | **`37.0 MB`** | **2.07× less RSS** |
| **Artifact size on disk** | `32 MB` (venv) | **`557 KB`** (binary) | **~59× smaller** |

See full methodology, per-operation latency, the extended feature benchmark (pool acquire+SELECT, `MERGE INTO`, 32 KB `CLOB`, 1,200-item `SYS.ODCINUMBERLIST`, PL/SQL `OUT` + `RETURNING INTO`), and release history in [`bench/RESULTS.md`](bench/RESULTS.md).

## Layout

- `package.blood` — Blood manifest and native C build configuration
- `ffi.blood` — `extern service` bindings to the C shim
- `oracle.blood` — Core Blood API (`Context`, `Pool`, `Conn`, `Tx`, `Stmt`, `Var`, `OracleError`, `OracleTimestamp`, `ColInfo`, `BatchResult`, collections, named binds)
- `observer.blood` — `OracleObserver` telemetry service (`Noop`, `StderrLog`, `execute_observed`)
- `sql_adapter.blood` — Generic `SqlDb` service, `SqlValue`, `Row`, and `SqlDb.OraclePool` layer
- `live_verify.blood` — Live Oracle integration test suite (`ORACLE_TEST_LIVE=1`)
- `main.blood` — Smoke test binary & `.env` loader
- `bench.blood` — Core (`ORACLE_BENCH=1`) and extended (`ORACLE_BENCH_EXT=1`) benchmark runners
- `bench/` — Synthetic schema (`schema.sql`), `python_bench.py`, `python_bench_ext.py`, and results (`RESULTS.md`)
- `csrc/blood_oracle.{h,c}` — Flat C11 shim wrapping ODPI-C
- `vendor/odpi/` — Vendored ODPI-C `v26.1.0` (Apache-2.0 / UPL)

## License

Apache-2.0. Vendored ODPI-C is dual-licensed under Apache-2.0 and UPL; see `vendor/odpi/LICENSE.txt`.

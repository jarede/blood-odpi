# Benchmark Results: `oracle-client-blood` vs `python-oracledb`

Apples-to-apples benchmark comparing `oracle-client-blood` (release build, ODPI-C `v26.1.0` native C11 FFI) against `python-oracledb 26.2.0` (thick mode, Python 3.14.11) on identical SQL, identical dataset sizes, and the same Oracle Instant Client.

## Release History

| Date | `oracle-client-blood` | Blood Compiler | `python-oracledb` | Total Wall Time | Total CPU | Peak Memory | Artifact Size |
|---|---|---|---|---:|---:|---:|---:|
| **2026-12-29** | [`v0.1.0`](#v010--2026-12-29) | `0.0.26 (#26b18274)` | `26.2.0` (thick) | `5.45 s` (vs `6.06 s`) | `0.33 s` (vs `0.99 s`) | `18.5 MB` (vs `45.3 MB`) | `440 KB` (vs `32 MB`) |

---

## v0.1.0 — 2026-12-29

### Environment & Methodology

- **Date:** `2026-12-29`
- **`oracle-client-blood` version:** `v0.1.0` (ODPI-C `v26.1.0`)
- **Blood compiler version:** `blood 0.0.26 (#26b18274, store vintage #33f2e756)`
- **Database:** Oracle Database 19c Enterprise Edition (`19.33.0.1.0`) — Autonomous Transaction Processing (Always Free), `sa-saopaulo-1` (1-way TLS)
- **Client Library:** Oracle Instant Client `23.26` (`arm64`)
- **Platform:** macOS on Apple Silicon (`arm64`)
- **Build & Runtime:**
  - `oracle-client-blood`: `blood build --release -o build/oracle_client` (`448,746 bytes` / `440 KB`)
  - `python-oracledb`: `26.2.0` thick mode inside an isolated venv (`bench/.venv`, `32 MB` total; `oracledb` package alone is `18 MB`)
- **Protocol:** 1 warm-up run + 1 measured run per driver, wrapped in `/usr/bin/time -l`
- **Integrity check:** Both drivers produced the exact same row counts and checksum (`35015000`)

## Workload

Schema defined in [`schema.sql`](schema.sql):
- `bench_catalog_items` (PK + indexes on `(region_code, status)` and `(batch_tag)`)
- `bench_metric_events` (PK + index on `(item_id, state)`)

Operations executed per run (**27,000 rows processed**, `fetchArraySize = 1000`):
1. **Connect + Ping:** cold connection creation and `ping()`
2. **Bulk INSERT:** `executeMany` 2,000 rows into `bench_catalog_items` + 3,000 rows into `bench_metric_events` + `commit()`
3. **Heavy CTE + JOIN + Aggregation SELECT:** 5 iterations × 3,000 rows = **15,000 rows fetched**, materializing all 13 columns (`i64`, `f64`, `str`) on every row
4. **UPDATE:** 100 conditional single-row OLTP updates (`WHERE id = :3 AND status = :4`) + 1 batch `executeMany` update of 1,900 rows + `commit()`
5. **DELETE:** cleanup of all 5,000 rows + `commit()`

## Results

### Timing & Throughput

| KPI | `python-oracledb` (thick) | `oracle-client-blood` (release) | Comparison |
|---|---:|---:|---|
| **Total wall time** | `6.06 s` (`5,882.6 ms` internal) | **`5.45 s`** (`5,419.5 ms` internal) | **1.11× faster** |
| **Connect + Ping (cold start)** | `916.6 ms` | **`442.3 ms`** | **2.07× faster** |
| **Bulk INSERT (5,000 rows)** | `271.8 ms` (`18.4k rows/s`) | **`219.8 ms`** (`22.7k rows/s`) | **1.24× faster** |
| **SELECT CTE+JOIN (5×3,000 = 15,000 rows)** | `877.6 ms` (p50 `171.9` / p95 `178.0 ms`) | **`798.9 ms`** (p50 `156.2` / p95 `159.6 ms`) | **1.10× faster** |
| **UPDATE single (100× OLTP)** | `3,474.8 ms` (p50 `29.0` / p95 `62.0 ms`) | `3,620.2 ms` (p50 `36.4` / p95 `75.1 ms`) | ~tie (network RTT-bound) |
| **UPDATE batch (1,900 rows)** | `118.9 ms` | **`112.0 ms`** | **1.06× faster** |
| **DELETE (5,000 rows)** | **`160.1 ms`** | `169.5 ms` | ~tie |

### CPU & Compute Efficiency

| KPI | `python-oracledb` (thick) | `oracle-client-blood` (release) | Comparison |
|---|---:|---:|---|
| **User CPU** | `0.92 s` | **`0.28 s`** | **3.29× less** |
| **System CPU** | `0.07 s` | **`0.05 s`** | **1.40× less** |
| **Total CPU** | `0.99 s` | **`0.33 s`** | **3.00× less** |
| **CPU ms / 1k rows** | `36.7 ms` | **`12.2 ms`** | **3.00× more efficient** |
| **Instructions retired** | `13.20 B` | **`3.37 B`** | **3.92× fewer** |
| **CPU cycles elapsed** | `3.16 B` | **`0.85 B`** | **3.73× fewer** |

### Memory, Disk & OS Overhead

| KPI | `python-oracledb` (thick) | `oracle-client-blood` (release) | Comparison |
|---|---:|---:|---|
| **Peak memory footprint** | `45.3 MB` | **`18.5 MB`** | **2.44× smaller** |
| **Max RSS** | `76.6 MB` | **`39.8 MB`** | **1.92× smaller** |
| **Disk footprint (binary vs venv)** | `32 MB` (`oracledb`: `18 MB`) | **`440 KB`** (`448,746 bytes`) | **~74× smaller** |
| **Page reclaims / page faults** | `7,558` / `41` | **`3,366`** / **`16`** | **2.25× / 2.56× fewer** |
| **Block I/O (in / out)** | `0` / `0` | `0` / `0` | tie |
| **Context switches (voluntary / involuntary)** | `226` / `2,422` | **`6`** / **`1,515`** | **37.7× / 1.6× fewer** |

## Key Takeaways

1. **Compute & footprint win decisively:** In containerized or high-density deployments, `oracle-client-blood` uses **3.0× less CPU**, **3.9× fewer instructions**, **2.4× less peak memory**, **2.1× faster cold connect + ping**, and ships as a **440 KB native binary** (~74× smaller than the Python venv, with no Python interpreter required).
2. **Bulk & analytical queries:** `oracle-client-blood` edges out `python-oracledb` on bulk `INSERT` (1.24×), wide CTE+JOIN `SELECT` (1.10×), and batch `UPDATE` (1.06×).
3. **RTT-bound OLTP:** On 100 sequential single-row `UPDATE`s, both drivers are virtually tied because network round-trip time dominates execution.

## Reproduce

1. Configure `.env` (see [`.env.example`](../.env.example)).
2. Create the synthetic schema using the Python helper:

```sh
uv venv bench/.venv
uv pip install --python bench/.venv/bin/python oracledb python-dotenv
bench/.venv/bin/python bench/python_bench.py --init-schema
```

3. Build the release binary and run both drivers under `/usr/bin/time -l`:

```sh
blood build --release -o build/oracle_client
/usr/bin/time -l bench/.venv/bin/python bench/python_bench.py
/usr/bin/time -l env ORACLE_BENCH=1 ./build/oracle_client
```

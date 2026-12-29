# oracle-client-blood

Native Oracle Database client for the [Blood](https://github.com/anomalyco/blood) programming language, powered by [ODPI-C](https://oracle.github.io/odpi/) (`v26.1.0`).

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
blood build -o build/oracle_client
```

3. Run the smoke test against your Oracle database:

```sh
./build/oracle_client
```

It connects, pings, runs `SELECT 1 FROM DUAL`, reads `v$version`, and executes a parameterized bind query (`SELECT :1 + :2 AS total, :3 AS greeting FROM DUAL`).

## Benchmarks

Latest run: **`v0.1.0`** · **2026-12-29** · **Blood `0.0.26 (#26b18274)`** · **ODPI-C `v26.1.0`**

Tested against **Oracle Database 19c ATP** (`sa-saopaulo-1`, 1-way TLS) using **Oracle Instant Client 23.26**, identical SQL, `fetchArraySize = 1000`, and **27,000 rows processed** per run (checksum `35015000` in both drivers):

| Metric | `python-oracledb 26.2.0` (thick) | `oracle-client-blood` (release) | Improvement |
|---|---:|---:|---|
| **Total wall time** | `6.06 s` | **`5.45 s`** | **1.11× faster** |
| **Connect + Ping (cold)** | `916.6 ms` | **`442.3 ms`** | **2.07× faster** |
| **Total CPU (user + sys)** | `0.99 s` | **`0.33 s`** | **3.00× less CPU** |
| **Instructions retired** | `13.20 B` | **`3.37 B`** | **3.92× fewer** |
| **Peak memory footprint** | `45.3 MB` | **`18.5 MB`** | **2.44× less memory** |
| **Max RSS** | `76.6 MB` | **`39.8 MB`** | **1.92× less RSS** |
| **Artifact size on disk** | `32 MB` (venv) | **`440 KB`** (binary) | **~74× smaller** |

See full methodology, per-operation latency (INSERT, CTE+JOIN SELECT, OLTP/batch UPDATE, DELETE), OS counters, and reproduction steps in [`bench/RESULTS.md`](bench/RESULTS.md).

## Layout

- `package.blood` — Blood manifest and native C build configuration
- `ffi.blood` — `extern service` bindings to the C shim
- `oracle.blood` — Idiomatic Blood API (`Config`, `OracleError`, `Context`, `Conn`, `Stmt`, array binds, `execute_many`)
- `main.blood` — Smoke test binary & `.env` loader
- `bench.blood` — Blood benchmark runner (`ORACLE_BENCH=1`)
- `bench/` — Synthetic schema (`schema.sql`), `python-oracledb` benchmark (`python_bench.py`), and full results (`RESULTS.md`)
- `csrc/blood_oracle.{h,c}` — Flat C11 shim wrapping ODPI-C
- `vendor/odpi/` — Vendored ODPI-C `v26.1.0` (Apache-2.0 / UPL)

## License

Apache-2.0. Vendored ODPI-C is dual-licensed under Apache-2.0 and UPL; see `vendor/odpi/LICENSE.txt`.

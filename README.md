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

## Layout

- `package.blood` — Blood manifest and native C build configuration
- `ffi.blood` — `extern service` bindings to the C shim
- `oracle.blood` — Idiomatic Blood API (`Config`, `OracleError`, `Context`, `Conn`, `Stmt`)
- `main.blood` — Smoke test binary & `.env` loader
- `csrc/blood_oracle.{h,c}` — Flat C11 shim wrapping ODPI-C
- `vendor/odpi/` — Vendored ODPI-C `v26.1.0` (Apache-2.0 / UPL)

## License

Apache-2.0. Vendored ODPI-C is dual-licensed under Apache-2.0 and UPL; see `vendor/odpi/LICENSE.txt`.

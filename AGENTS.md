# AGENTS.md

Guidelines for contributing to `oracle-client-blood` (public repository). Keep all code, comments, commit messages, documentation, and benchmark schemas in **English** and strictly generic.

## Architecture

- **Two-layer FFI boundary:**
  - `csrc/blood_oracle.{h,c}` exposes a flat C11 API over vendored **ODPI-C** (`vendor/odpi/`, `v26.1.0`).
  - `ffi.blood` declares `shareable extern service OracleSys` bound to `blood_ora_*`.
  - `oracle.blood` wraps those calls into an ergonomic Blood API (`Context`, `Conn`, `Stmt`, `OracleError`, `Config`).
- **Keep the C ABI flat and safe:**
  - Pass string inputs as UTF-8 slices (`[u8]` → `const uint8_t *ptr, size_t len`), not NUL-terminated C strings.
  - Pass opaque handles (`ctx`, `conn`, `stmt`) as `uint64_t` so Blood does not mirror ODPI-C structs/unions or require `std.Unsafe`.
  - Return `0` on success and non-zero on failure, writing UTF-8 error details into `(err_buf, out_err_len)`.
- **Oracle / ODPI-C rules:**
  - Always set `common_params.encoding = "UTF-8"` and `common_params.nencoding = "UTF-8"` so Oracle transparently transcodes server charsets (e.g. `WE8MSWIN1252`, `AL32UTF8`).
  - Forward `ORACLE_CLIENT_LIB_DIR` to `dpiContextCreateParams.oracleClientLibDir` so Instant Client loads cleanly on macOS without `DYLD_LIBRARY_PATH`.
  - Keep `vendor/odpi/` unmodified; put all custom logic in `csrc/blood_oracle.{h,c}`.

## Blood `0.0.26` Notes

- No `as` cast operator: use `.to_i64()`, `.to_u32()`, `.to_u64()`, `.to_f64()`.
- `$` interpolates in strings: escape literal `$` in SQL identifiers as `$$` (e.g. `"SELECT banner_full FROM v$$version"`).
- String/byte conversion: use `std.bytes.of_str(s)` and `std.text.from_utf8(bytes)`.
- `std.sys.Stdio.write_out` returns a `Result` (no `println` method on `Stdio`).
- Program entry `main()` must return `()` or `u8` and cannot list an `extern service` in `needs`; wrap its body in `provide { oracle_client.OracleSys } { ... }`.
- Functions taking `mut` parameters require `mut` at the call site too (e.g. `sort_f64(mut xs)`).

## Verification

Before committing:

```sh
blood check
blood test
blood build --release -o build/oracle_client
```

For live smoke tests and benchmarks (requires `.env` and Instant Client):

```sh
./build/oracle_client
ORACLE_BENCH=1 ./build/oracle_client
```

## Benchmarks & Releases

- Keep benchmark tables, SQL, and docs generic (`bench/schema.sql`, `bench/python_bench.py`, `bench.blood`).
- Verify both drivers produce the exact same row counts and checksum (`35015000` for the current workload).
- For every published benchmark run in `bench/RESULTS.md` and `README.md`, record:
  - Date (`YYYY-MM-DD`)
  - `oracle-client-blood` version & tag
  - Blood compiler version (`blood --version`)
  - `python-oracledb` version
  - Append a row to the **Release History** table in `bench/RESULTS.md`.
- Publish results in English.

## Upstream Blood Feedback (`anomalyco/blood`)

When you encounter a compiler/stdlib/toolchain bug, misleading diagnostic, or ergonomic gap in Blood while working on this project:

1. Search existing issues in `anomalyco/blood` first (`gh issue list -R anomalyco/blood --state all --search "..."`) to avoid duplicates.
2. Read the matching template under `.github/ISSUE_TEMPLATE/` in `anomalyco/blood` (`compiler_bug.md`, `bug_report.md`, or `feature_request.md`) and follow its exact sections.
3. Include a minimal, self-contained reproduction verified locally (`blood check`, `blood test`, or `blood build`) whenever possible.
4. Present a short English draft for review before opening an issue.
5. When opening an issue on `anomalyco/blood`, always reference this repository (`https://github.com/jarede/oracle-client-blood`) as real-world context.
6. For agent-discovered issues, include the footer using the exact model name and effort: `_Clanked with <agent> (<exact model>, <effort>) — reviewed by @jarede._` (e.g. `_Clanked with Antigravity (Gemini Neon, medium effort) — reviewed by @jarede._`).

## Secrets & Hygiene

- Never commit `.env`, `.env.*` (except `.env.example`), `wallet/`, `build/`, `bench/.venv/`, or `bench/results/`.
- Never include private credentials, hostnames, or internal/company-specific names anywhere in the repository.

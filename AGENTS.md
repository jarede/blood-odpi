# AGENTS.md

Guidelines for contributing to `oracle-client-blood` (public repository). Keep all code, comments, commit messages, documentation, and benchmark schemas in **English** and strictly generic.

## Architecture & FFI Invariants

- **Layout:** `csrc/blood_oracle.{h,c}` (flat C11 shim over unmodified `vendor/odpi/`, ODPI-C `v26.1.0`), `ffi.blood` (`shareable extern service OracleSys` bound to `blood_ora_*`), `oracle.blood` (Blood API: `Context`, `Conn`, `Stmt`, `OracleError`, `Config`, `ExecResult`, `pack_str_array`), `main.blood` (smoke test & `.env` loader), `bench.blood` / `bench/` (benchmark suite).
- **C ABI:**
  - Prefix C symbols with `blood_ora_` (required by `package.blood` `ffi.symbols`) and keep `@target(os: "linux", os: "macos")` on `ffi.blood` declarations.
  - Pass slices (`[T]` / `mut [T]`) as `(ptr, size_t len)` — UTF-8 `[u8]` for strings (no NUL-termination) and typed slices for array binds/buffers.
  - Fallible functions return `i32` (`0` = ok, non-zero = error) writing UTF-8 details via `(mut err_buf: [u8], mut out_err_len: u64)` → `(uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len)`. Destructors return `void`; `blood_ora_now_ns` returns `u64`.
- **Handle lifetime & indexing:** Handles are raw C pointers exposed as `uint64_t`. Close each handle **exactly once** in strict LIFO order (`Stmt` → `Conn` → `Context`, via `defer` right after creation). Never use a handle after closing it or its parent. Bind and column positions (`pos`, `col_pos`) are 1-based.
- **Oracle / ODPI-C:** Keep `common_params.encoding = "UTF-8"` and `common_params.nencoding = "UTF-8"` for transparent server charset transcoding. Forward `ORACLE_CLIENT_LIB_DIR` to `dpiContextCreateParams.oracleClientLibDir` (required on macOS without `DYLD_LIBRARY_PATH`).
- **Known limits (do not add new silent truncation):** `get_str` truncates at 16,384 B (cutting mid-UTF-8 yields `"<invalid utf-8>"`), `col_name` at 512 B, errors at 1,024 B; unsupported types return `"<native_type:N>"`; `get_i64` truncates decimals.

## Blood Toolchain

Blood is pre-1.0 and evolves quickly. Instead of relying on cached syntax notes, treat the installed toolchain as the source of truth:

- `blood guide <topic>` (`std`, `ffi`, `effects`, `traps`)
- `blood show --sig <symbol>`

## Verification

Offline checks (no `.env` or Instant Client required):

```sh
blood check
blood test
blood build --release -o build/oracle_client
```

> **FFI warning:** `blood check` does **not** compile C, and nothing automatically checks that `ffi.blood` matches `csrc/blood_oracle.h`. For any FFI change, update `.h`, `.c`, `ffi.blood`, and `oracle.blood` together, verify types and argument order manually, and run the live smoke test (`./build/oracle_client`). State clearly if you could not run it.

## Benchmarks & Releases

- `ORACLE_BENCH=1 ./build/oracle_client` **inserts, updates, deletes, and commits** in `bench_*` tables. Use only a disposable schema, ask before running, and never put `ORACLE_BENCH=1` in `.env`. Initialize first with `bench/.venv/bin/python bench/python_bench.py --init-schema` (see `bench/RESULTS.md`).
- Confirm both drivers produce the same row counts and checksum (`35015000` for the current workload).
- Record date (`YYYY-MM-DD`), `oracle-client-blood` version/tag, `blood --version`, and `python-oracledb` version in `README.md` and the **Release History** table in `bench/RESULTS.md`.
- On version bumps, update `package.blood` (`version`), `csrc/blood_oracle.c` (`params.defaultDriverName`), `README.md`, and `bench/RESULTS.md`, then tag `vX.Y.Z`.

## Upstream Blood Feedback (`anomalyco/blood`)

1. Search existing issues first (`gh issue list -R anomalyco/blood --state all --search "..."`) to avoid duplicates.
2. Read `.github/ISSUE_TEMPLATE/` in `anomalyco/blood` (`compiler_bug.md` for compiler/`std`/`pkg`, `bug_report.md` for `apps/`, `feature_request.md` for enhancements) and follow its sections. Report security issues privately via GitHub Security Advisories, never as public issues.
3. Include a minimal, self-contained reproduction verified locally whenever possible.
4. Present an English draft and **wait for explicit approval** before opening the issue.
5. Reference `https://github.com/jarede/oracle-client-blood` as context, and add the attribution footer: `_Clanked with <agent> (<exact model>, <effort>) — reviewed by @jarede._`

## Secrets & Hygiene

- Never commit `.env`, `.env.*` (except `.env.example`), `wallet/`, `build/`, `bench/.venv/`, or `bench/results/`.
- Never include private credentials, hostnames, or internal/company-specific names anywhere in files or git metadata.
- Always commit with a personal or GitHub noreply address (verify `git config user.email` before committing).

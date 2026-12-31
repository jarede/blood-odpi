#ifndef BLOOD_ORACLE_H
#define BLOOD_ORACLE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* All functions return 0 on success and non-zero on failure.
 * String inputs are (ptr, len) UTF-8 slices (not required to be NUL-terminated).
 * Opaque handles (ctx, conn, stmt) are passed as uint64_t.
 * On failure, err_buf receives a UTF-8 message and *out_err_len its byte length. */

int32_t blood_ora_context_create(
    const uint8_t *lib_dir,
    size_t lib_dir_len,
    uint64_t *out_ctx,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_context_client_version(
    uint64_t ctx,
    uint8_t *ver_buf,
    size_t ver_buf_len,
    uint64_t *out_len,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

void blood_ora_context_destroy(uint64_t ctx);

int32_t blood_ora_last_err_code(void);
int32_t blood_ora_last_err_recoverable(void);
uint32_t blood_ora_last_err_offset(void);

int32_t blood_ora_pool_create(
    uint64_t ctx,
    const uint8_t *user,
    size_t user_len,
    const uint8_t *pass,
    size_t pass_len,
    const uint8_t *conn_str,
    size_t conn_str_len,
    uint32_t min_sessions,
    uint32_t max_sessions,
    uint32_t session_increment,
    uint32_t timeout_secs,
    uint32_t wait_timeout_ms,
    int32_t ping_interval_secs,
    int32_t ping_timeout_ms,
    uint32_t max_lifetime_session_secs,
    uint32_t get_mode,
    uint64_t *out_pool,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_pool_acquire(
    uint64_t pool,
    uint64_t *out_conn,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_pool_open_count(
    uint64_t pool,
    uint32_t *out_count,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_pool_busy_count(
    uint64_t pool,
    uint32_t *out_count,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

void blood_ora_pool_close(uint64_t pool);

int32_t blood_ora_conn_create(
    uint64_t ctx,
    const uint8_t *user,
    size_t user_len,
    const uint8_t *pass,
    size_t pass_len,
    const uint8_t *conn_str,
    size_t conn_str_len,
    uint64_t *out_conn,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_conn_ping(
    uint64_t conn,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_conn_commit(
    uint64_t conn,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_conn_rollback(
    uint64_t conn,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_conn_set_call_timeout(
    uint64_t conn,
    uint32_t timeout_ms,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_conn_set_stmt_cache_size(
    uint64_t conn,
    uint32_t cache_size,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_conn_break_execution(
    uint64_t conn,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_conn_server_version(
    uint64_t conn,
    uint8_t *ver_buf,
    size_t ver_buf_len,
    uint64_t *out_len,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_conn_set_module(
    uint64_t conn,
    const uint8_t *val,
    size_t val_len,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_conn_set_action(
    uint64_t conn,
    const uint8_t *val,
    size_t val_len,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_conn_set_client_identifier(
    uint64_t conn,
    const uint8_t *val,
    size_t val_len,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_conn_set_client_info(
    uint64_t conn,
    const uint8_t *val,
    size_t val_len,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_conn_set_current_schema(
    uint64_t conn,
    const uint8_t *val,
    size_t val_len,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

void blood_ora_conn_close(uint64_t conn);

int32_t blood_ora_stmt_prepare(
    uint64_t conn,
    const uint8_t *sql,
    size_t sql_len,
    uint64_t *out_stmt,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_bind_i64(
    uint64_t stmt,
    uint32_t pos,
    int64_t val,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_bind_f64(
    uint64_t stmt,
    uint32_t pos,
    double val,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_bind_str(
    uint64_t stmt,
    uint32_t pos,
    const uint8_t *val,
    size_t val_len,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_bind_null(
    uint64_t stmt,
    uint32_t pos,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_bind_bytes(
    uint64_t stmt,
    uint32_t pos,
    const uint8_t *val,
    size_t val_len,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_bind_clob(
    uint64_t stmt,
    uint32_t pos,
    const uint8_t *val,
    size_t val_len,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_bind_timestamp(
    uint64_t stmt,
    uint32_t pos,
    int16_t year,
    uint8_t month,
    uint8_t day,
    uint8_t hour,
    uint8_t minute,
    uint8_t second,
    uint32_t fsecond,
    int8_t tz_hour,
    int8_t tz_minute,
    int32_t with_tz,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

/* Binds an Oracle DATE at midnight. The caller validates the calendar date. */
int32_t blood_ora_stmt_bind_date(
    uint64_t stmt,
    uint32_t pos,
    int16_t year,
    uint8_t month,
    uint8_t day,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_bind_date_by_name(
    uint64_t stmt,
    const uint8_t *name,
    size_t name_len,
    int16_t year,
    uint8_t month,
    uint8_t day,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

/* Binds NULL typed as DATE, TIMESTAMP or TIMESTAMP WITH TIME ZONE (a dpiOracleTypeNum).
 * An untyped NULL goes as VARCHAR2, which changes how COALESCE and NVL resolve. */
int32_t blood_ora_stmt_bind_null_temporal(
    uint64_t stmt,
    uint32_t pos,
    uint32_t oracle_type,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_bind_null_temporal_by_name(
    uint64_t stmt,
    const uint8_t *name,
    size_t name_len,
    uint32_t oracle_type,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_bind_i64_by_name(
    uint64_t stmt,
    const uint8_t *name,
    size_t name_len,
    int64_t val,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_bind_f64_by_name(
    uint64_t stmt,
    const uint8_t *name,
    size_t name_len,
    double val,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_bind_str_by_name(
    uint64_t stmt,
    const uint8_t *name,
    size_t name_len,
    const uint8_t *val,
    size_t val_len,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_bind_null_by_name(
    uint64_t stmt,
    const uint8_t *name,
    size_t name_len,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_bind_bytes_by_name(
    uint64_t stmt,
    const uint8_t *name,
    size_t name_len,
    const uint8_t *val,
    size_t val_len,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_bind_clob_by_name(
    uint64_t stmt,
    const uint8_t *name,
    size_t name_len,
    const uint8_t *val,
    size_t val_len,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_bind_timestamp_by_name(
    uint64_t stmt,
    const uint8_t *name,
    size_t name_len,
    int16_t year,
    uint8_t month,
    uint8_t day,
    uint8_t hour,
    uint8_t minute,
    uint8_t second,
    uint32_t fsecond,
    int8_t tz_hour,
    int8_t tz_minute,
    int32_t with_tz,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_define_as_str(
    uint64_t stmt,
    uint32_t col_pos,
    uint32_t max_bytes,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_define_as_bytes(
    uint64_t stmt,
    uint32_t col_pos,
    uint32_t max_bytes,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_bind_interval_ds(
    uint64_t stmt,
    uint32_t pos,
    int32_t days,
    int32_t hours,
    int32_t minutes,
    int32_t seconds,
    int32_t fseconds,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_bind_interval_ds_by_name(
    uint64_t stmt,
    const uint8_t *name,
    size_t name_len,
    int32_t days,
    int32_t hours,
    int32_t minutes,
    int32_t seconds,
    int32_t fseconds,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_get_interval_ds(
    uint64_t stmt,
    uint32_t col_pos,
    int32_t *out_is_null,
    int32_t *out_days,
    int32_t *out_hours,
    int32_t *out_minutes,
    int32_t *out_seconds,
    int32_t *out_fseconds,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_last_rowid(
    uint64_t stmt,
    int32_t *out_has_rowid,
    uint8_t *val_buf,
    size_t val_buf_len,
    uint64_t *out_len,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_col_info(
    uint64_t stmt,
    uint32_t col_pos,
    uint8_t *name_buf,
    size_t name_buf_len,
    uint64_t *out_name_len,
    uint32_t *out_oracle_type,
    uint32_t *out_size_in_chars,
    int16_t *out_precision,
    int8_t *out_scale,
    int32_t *out_null_ok,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_execute(
    uint64_t stmt,
    uint32_t *out_num_cols,
    uint64_t *out_rows_affected,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_execute_mode(
    uint64_t stmt,
    uint32_t mode_flags,
    uint32_t *out_num_cols,
    uint64_t *out_rows_affected,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_fetch(
    uint64_t stmt,
    int32_t *out_found,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

/* Fetch counters accumulated since the last blood_ora_stmt_begin_execution:
 * calls, rows read, and time summed over dpiStmt_fetch. *out_failed is 1 when a
 * fetch failed, with its ORA code (0 for a client-side error) in *out_ora_code.
 * *out_has_label is 1 when begin_execution set the label, even to an empty one;
 * a cursor opened by PL/SQL has none. */
void blood_ora_stmt_fetch_stats(
    uint64_t stmt,
    uint64_t *out_calls,
    uint64_t *out_rows,
    uint64_t *out_duration_ns,
    uint64_t *out_started_unix_ns,
    int32_t *out_failed,
    int32_t *out_ora_code,
    int32_t *out_has_label,
    uint64_t *out_label_len
);

/* Clears the fetch counters and remembers the label of the execution they will
 * belong to. The label is dropped if it cannot be allocated: telemetry must not
 * fail a statement. */
void blood_ora_stmt_begin_execution(uint64_t stmt, const uint8_t *label, size_t label_len);

void blood_ora_stmt_execution_label(
    uint64_t stmt, uint8_t *buf, size_t buf_len, uint64_t *out_len
);

int32_t blood_ora_stmt_col_name(
    uint64_t stmt,
    uint32_t col_pos,
    uint8_t *name_buf,
    size_t name_buf_len,
    uint64_t *out_len,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_get_str(
    uint64_t stmt,
    uint32_t col_pos,
    int32_t *out_is_null,
    uint8_t *val_buf,
    size_t val_buf_len,
    uint64_t *out_len,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_get_bytes(
    uint64_t stmt,
    uint32_t col_pos,
    int32_t *out_is_null,
    uint8_t *val_buf,
    size_t val_buf_len,
    uint64_t *out_len,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_get_timestamp(
    uint64_t stmt,
    uint32_t col_pos,
    int32_t *out_is_null,
    int16_t *out_year,
    uint8_t *out_month,
    uint8_t *out_day,
    uint8_t *out_hour,
    uint8_t *out_minute,
    uint8_t *out_second,
    uint32_t *out_fsecond,
    int8_t *out_tz_hour,
    int8_t *out_tz_minute,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_get_i64(
    uint64_t stmt,
    uint32_t col_pos,
    int32_t *out_is_null,
    int64_t *out_val,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

/* Like blood_ora_stmt_get_i64, but drops any fractional part (toward zero).
 * Exact for every NUMBER, including those ODPI-C hands out as double. Values outside the int64_t range, non-finite values and non-numeric text fail. */
int32_t blood_ora_stmt_get_i64_trunc(
    uint64_t stmt,
    uint32_t col_pos,
    int32_t *out_is_null,
    int64_t *out_val,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_get_f64(
    uint64_t stmt,
    uint32_t col_pos,
    int32_t *out_is_null,
    double *out_val,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

void blood_ora_stmt_close(uint64_t stmt);

int32_t blood_ora_stmt_set_fetch_array_size(
    uint64_t stmt,
    uint32_t array_size,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_bind_i64_array(
    uint64_t stmt,
    uint32_t pos,
    const int64_t *vals,
    size_t count,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_bind_f64_array(
    uint64_t stmt,
    uint32_t pos,
    const double *vals,
    size_t count,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_bind_str_array(
    uint64_t stmt,
    uint32_t pos,
    const uint8_t *flat_bytes,
    size_t flat_len,
    const uint32_t *offsets,
    size_t offsets_len,
    const uint32_t *lengths,
    size_t lengths_len,
    uint32_t max_item_bytes,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_execute_many(
    uint64_t stmt,
    uint32_t num_iters,
    uint64_t *out_rows_affected,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_execute_many_ext(
    uint64_t stmt,
    uint32_t num_iters,
    uint32_t mode_flags,
    uint64_t *out_rows_affected,
    uint32_t *out_row_counts_len,
    uint32_t *out_error_count,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_get_batch_row_counts(
    uint64_t stmt,
    uint64_t *out_counts,
    size_t out_counts_cap,
    uint64_t *out_len,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

int32_t blood_ora_stmt_get_batch_error(
    uint64_t stmt,
    uint32_t idx,
    uint32_t *out_offset,
    int32_t *out_ora_code,
    uint8_t *msg_buf,
    size_t msg_buf_len,
    uint64_t *out_msg_len,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
);

/* ---- Variables (OUT / IN OUT / RETURNING INTO / SYS_REFCURSOR) ---- */

int32_t blood_ora_var_new_i64(
    uint64_t conn, uint64_t *out_var,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
);

int32_t blood_ora_var_new_f64(
    uint64_t conn, uint64_t *out_var,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
);

int32_t blood_ora_var_new_str(
    uint64_t conn, uint32_t max_bytes, uint64_t *out_var,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
);

int32_t blood_ora_var_new_cursor(
    uint64_t conn, uint64_t *out_var,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
);

int32_t blood_ora_var_new_bytes(
    uint64_t conn, uint32_t max_bytes, uint64_t *out_var,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
);

int32_t blood_ora_var_new_timestamp(
    uint64_t conn, int32_t with_tz, uint64_t *out_var,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
);

int32_t blood_ora_var_set_bytes(
    uint64_t var, const uint8_t *val, size_t val_len,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
);

int32_t blood_ora_var_get_bytes(
    uint64_t var, int32_t *out_is_null,
    uint8_t *val_buf, size_t val_buf_len, uint64_t *out_len,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
);

int32_t blood_ora_var_set_timestamp(
    uint64_t var,
    int16_t year, uint8_t month, uint8_t day,
    uint8_t hour, uint8_t minute, uint8_t second,
    uint32_t fsecond, int8_t tz_hour, int8_t tz_minute,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
);

int32_t blood_ora_var_get_timestamp(
    uint64_t var, int32_t *out_is_null,
    int16_t *out_year, uint8_t *out_month, uint8_t *out_day,
    uint8_t *out_hour, uint8_t *out_minute, uint8_t *out_second,
    uint32_t *out_fsecond, int8_t *out_tz_hour, int8_t *out_tz_minute,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
);

int32_t blood_ora_var_set_i64(
    uint64_t var, int64_t val,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
);

int32_t blood_ora_var_set_f64(
    uint64_t var, double val,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
);

int32_t blood_ora_var_set_str(
    uint64_t var, const uint8_t *val, size_t val_len,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
);

int32_t blood_ora_var_set_null(
    uint64_t var,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
);

int32_t blood_ora_stmt_bind_var(
    uint64_t stmt, uint32_t pos, uint64_t var,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
);

int32_t blood_ora_stmt_bind_var_by_name(
    uint64_t stmt, const uint8_t *name, size_t name_len, uint64_t var,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
);

int32_t blood_ora_var_get_i64(
    uint64_t var, int32_t *out_is_null, int64_t *out_val,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
);

int32_t blood_ora_var_get_f64(
    uint64_t var, int32_t *out_is_null, double *out_val,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
);

int32_t blood_ora_var_get_str(
    uint64_t var, int32_t *out_is_null,
    uint8_t *val_buf, size_t val_buf_len, uint64_t *out_len,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
);

int32_t blood_ora_var_get_cursor(
    uint64_t var, int32_t *out_is_null, uint64_t *out_stmt,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
);

void blood_ora_var_close(uint64_t var);

/* ---- Oracle Collection Object Binds (e.g. SYS.ODCINUMBERLIST) ---- */

int32_t blood_ora_stmt_bind_i64_collection(
    uint64_t stmt, uint32_t pos,
    const uint8_t *type_name, size_t type_name_len,
    const int64_t *vals, size_t count,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
);

int32_t blood_ora_stmt_bind_i64_collection_by_name(
    uint64_t stmt, const uint8_t *name, size_t name_len,
    const uint8_t *type_name, size_t type_name_len,
    const int64_t *vals, size_t count,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
);

int32_t blood_ora_stmt_bind_str_collection(
    uint64_t stmt, uint32_t pos,
    const uint8_t *type_name, size_t type_name_len,
    const uint8_t *flat_bytes, size_t flat_len,
    const uint32_t *offsets, size_t offsets_len,
    const uint32_t *lengths, size_t lengths_len,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
);

int32_t blood_ora_stmt_bind_str_collection_by_name(
    uint64_t stmt, const uint8_t *name, size_t name_len,
    const uint8_t *type_name, size_t type_name_len,
    const uint8_t *flat_bytes, size_t flat_len,
    const uint32_t *offsets, size_t offsets_len,
    const uint32_t *lengths, size_t lengths_len,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
);

uint64_t blood_ora_now_ns(void);

/* Wall clock, nanoseconds since the Unix epoch. */
uint64_t blood_ora_unix_now_ns(void);

#ifdef __cplusplus
}
#endif

#endif /* BLOOD_ORACLE_H */

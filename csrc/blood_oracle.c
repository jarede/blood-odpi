#define _POSIX_C_SOURCE 200809L
#include "blood_oracle.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "dpi.h"

typedef struct {
    dpiContext *dpi_ctx;
} blood_ora_ctx_t;

typedef struct {
    blood_ora_ctx_t *ctx;
    dpiPool *dpi_pool;
} blood_ora_pool_t;

typedef struct {
    blood_ora_ctx_t *ctx;
    dpiConn *dpi_conn;
} blood_ora_conn_t;

typedef struct {
    blood_ora_conn_t *conn;
    dpiStmt *dpi_stmt;
} blood_ora_stmt_t;

static _Thread_local int32_t g_last_ora_code = 0;
static _Thread_local int32_t g_last_is_recoverable = 0;

int32_t blood_ora_last_err_code(void) {
    return g_last_ora_code;
}

int32_t blood_ora_last_err_recoverable(void) {
    return g_last_is_recoverable;
}

static void write_bytes_out(
    const char *src,
    size_t src_len,
    uint8_t *dst,
    size_t dst_len,
    uint64_t *out_len
) {
    size_t to_copy = src_len;
    if (dst && dst_len > 0) {
        if (to_copy > dst_len) {
            to_copy = dst_len;
        }
        if (to_copy > 0 && src) {
            memcpy(dst, src, to_copy);
        }
    } else {
        to_copy = 0;
    }
    if (out_len) {
        *out_len = (uint64_t)to_copy;
    }
}

static void write_err_msg(
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len,
    const char *msg
) {
    g_last_ora_code = 0;
    g_last_is_recoverable = 0;
    if (!msg) {
        write_bytes_out("", 0, err_buf, err_buf_len, out_err_len);
        return;
    }
    write_bytes_out(msg, strlen(msg), err_buf, err_buf_len, out_err_len);
}

static void write_dpi_error(
    dpiContext *dpi_ctx,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (!dpi_ctx) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "ODPI-C error (no context)");
        return;
    }
    dpiErrorInfo info;
    dpiContext_getError(dpi_ctx, &info);
    g_last_ora_code = info.code;
    g_last_is_recoverable = info.isRecoverable ? 1 : 0;
    if (info.message && info.messageLength > 0) {
        write_bytes_out(info.message, info.messageLength, err_buf, err_buf_len, out_err_len);
    } else {
        char tmp[256];
        int n = snprintf(tmp, sizeof(tmp), "ORA-%05d (fn=%s, action=%s)",
                         info.code,
                         info.fnName ? info.fnName : "?",
                         info.action ? info.action : "?");
        write_bytes_out(tmp, n > 0 ? (size_t)n : 0, err_buf, err_buf_len, out_err_len);
    }
}

static char *dup_cstr(const uint8_t *ptr, size_t len) {
    char *s = (char *)malloc(len + 1);
    if (!s) {
        return NULL;
    }
    if (len > 0 && ptr) {
        memcpy(s, ptr, len);
    }
    s[len] = '\0';
    return s;
}

int32_t blood_ora_context_create(
    const uint8_t *lib_dir,
    size_t lib_dir_len,
    uint64_t *out_ctx,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (!out_ctx) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "out_ctx is NULL");
        return -1;
    }
    *out_ctx = 0;

    blood_ora_ctx_t *wrap = (blood_ora_ctx_t *)calloc(1, sizeof(blood_ora_ctx_t));
    if (!wrap) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "out of memory allocating context");
        return -1;
    }

    char *lib_dir_c = NULL;
    if (lib_dir && lib_dir_len > 0) {
        lib_dir_c = dup_cstr(lib_dir, lib_dir_len);
        if (!lib_dir_c) {
            free(wrap);
            write_err_msg(err_buf, err_buf_len, out_err_len, "out of memory allocating lib_dir");
            return -1;
        }
    }

    dpiContextCreateParams params;
    memset(&params, 0, sizeof(params));
    params.defaultDriverName = "oracle-client-blood : 0.2.0";
    if (lib_dir_c) {
        params.oracleClientLibDir = lib_dir_c;
    }

    dpiErrorInfo info;
    memset(&info, 0, sizeof(info));
    int rc = dpiContext_createWithParams(DPI_MAJOR_VERSION, DPI_MINOR_VERSION, &params,
                                         &wrap->dpi_ctx, &info);
    free(lib_dir_c);

    if (rc < 0) {
        g_last_ora_code = info.code;
        g_last_is_recoverable = info.isRecoverable ? 1 : 0;
        if (info.message && info.messageLength > 0) {
            write_bytes_out(info.message, info.messageLength, err_buf, err_buf_len, out_err_len);
        } else {
            write_err_msg(err_buf, err_buf_len, out_err_len, "dpiContext_createWithParams failed");
            g_last_ora_code = info.code;
            g_last_is_recoverable = info.isRecoverable ? 1 : 0;
        }
        free(wrap);
        return -1;
    }

    *out_ctx = (uint64_t)(uintptr_t)wrap;
    if (out_err_len) {
        *out_err_len = 0;
    }
    return 0;
}

void blood_ora_context_destroy(uint64_t ctx) {
    if (ctx == 0) {
        return;
    }
    blood_ora_ctx_t *wrap = (blood_ora_ctx_t *)(uintptr_t)ctx;
    if (wrap->dpi_ctx) {
        dpiContext_destroy(wrap->dpi_ctx);
        wrap->dpi_ctx = NULL;
    }
    free(wrap);
}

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
    uint32_t get_mode,
    uint64_t *out_pool,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (ctx == 0 || !out_pool) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid NULL argument to pool_create");
        return -1;
    }
    *out_pool = 0;

    blood_ora_ctx_t *cwrap = (blood_ora_ctx_t *)(uintptr_t)ctx;
    dpiCommonCreateParams common_params;
    if (dpiContext_initCommonCreateParams(cwrap->dpi_ctx, &common_params) < 0) {
        write_dpi_error(cwrap->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    common_params.encoding = "UTF-8";
    common_params.nencoding = "UTF-8";

    dpiPoolCreateParams pool_params;
    if (dpiContext_initPoolCreateParams(cwrap->dpi_ctx, &pool_params) < 0) {
        write_dpi_error(cwrap->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    pool_params.minSessions = min_sessions;
    pool_params.maxSessions = max_sessions;
    pool_params.sessionIncrement = session_increment;
    pool_params.timeout = timeout_secs;
    pool_params.waitTimeout = wait_timeout_ms;
    pool_params.pingInterval = ping_interval_secs;
    switch (get_mode) {
        case 0: pool_params.getMode = DPI_MODE_POOL_GET_WAIT; break;
        case 1: pool_params.getMode = DPI_MODE_POOL_GET_NOWAIT; break;
        case 2: pool_params.getMode = DPI_MODE_POOL_GET_FORCEGET; break;
        case 3: pool_params.getMode = DPI_MODE_POOL_GET_TIMEDWAIT; break;
        default: pool_params.getMode = DPI_MODE_POOL_GET_TIMEDWAIT; break;
    }

    dpiPool *dpi_pool = NULL;
    if (dpiPool_create(cwrap->dpi_ctx,
                       (const char *)(user ? user : (const uint8_t *)""), (uint32_t)user_len,
                       (const char *)(pass ? pass : (const uint8_t *)""), (uint32_t)pass_len,
                       (const char *)(conn_str ? conn_str : (const uint8_t *)""), (uint32_t)conn_str_len,
                       &common_params, &pool_params, &dpi_pool) < 0) {
        write_dpi_error(cwrap->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }

    blood_ora_pool_t *wrap = (blood_ora_pool_t *)calloc(1, sizeof(blood_ora_pool_t));
    if (!wrap) {
        dpiPool_close(dpi_pool, DPI_MODE_POOL_CLOSE_FORCE);
        dpiPool_release(dpi_pool);
        write_err_msg(err_buf, err_buf_len, out_err_len, "out of memory allocating pool");
        return -1;
    }
    wrap->ctx = cwrap;
    wrap->dpi_pool = dpi_pool;
    *out_pool = (uint64_t)(uintptr_t)wrap;
    if (out_err_len) {
        *out_err_len = 0;
    }
    return 0;
}

int32_t blood_ora_pool_acquire(
    uint64_t pool,
    uint64_t *out_conn,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (pool == 0 || !out_conn) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid NULL argument to pool_acquire");
        return -1;
    }
    *out_conn = 0;

    blood_ora_pool_t *pwrap = (blood_ora_pool_t *)(uintptr_t)pool;
    dpiConn *dpi_conn = NULL;
    if (dpiPool_acquireConnection(pwrap->dpi_pool, NULL, 0, NULL, 0, NULL, &dpi_conn) < 0) {
        write_dpi_error(pwrap->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }

    blood_ora_conn_t *wrap = (blood_ora_conn_t *)calloc(1, sizeof(blood_ora_conn_t));
    if (!wrap) {
        dpiConn_release(dpi_conn);
        write_err_msg(err_buf, err_buf_len, out_err_len, "out of memory allocating pooled connection");
        return -1;
    }
    wrap->ctx = pwrap->ctx;
    wrap->dpi_conn = dpi_conn;
    *out_conn = (uint64_t)(uintptr_t)wrap;
    if (out_err_len) {
        *out_err_len = 0;
    }
    return 0;
}

int32_t blood_ora_pool_open_count(
    uint64_t pool,
    uint32_t *out_count,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (pool == 0 || !out_count) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid NULL argument to pool_open_count");
        return -1;
    }
    blood_ora_pool_t *pwrap = (blood_ora_pool_t *)(uintptr_t)pool;
    if (dpiPool_getOpenCount(pwrap->dpi_pool, out_count) < 0) {
        write_dpi_error(pwrap->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (out_err_len) {
        *out_err_len = 0;
    }
    return 0;
}

int32_t blood_ora_pool_busy_count(
    uint64_t pool,
    uint32_t *out_count,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (pool == 0 || !out_count) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid NULL argument to pool_busy_count");
        return -1;
    }
    blood_ora_pool_t *pwrap = (blood_ora_pool_t *)(uintptr_t)pool;
    if (dpiPool_getBusyCount(pwrap->dpi_pool, out_count) < 0) {
        write_dpi_error(pwrap->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (out_err_len) {
        *out_err_len = 0;
    }
    return 0;
}

void blood_ora_pool_close(uint64_t pool) {
    if (pool == 0) {
        return;
    }
    blood_ora_pool_t *wrap = (blood_ora_pool_t *)(uintptr_t)pool;
    if (wrap->dpi_pool) {
        dpiPool_close(wrap->dpi_pool, DPI_MODE_POOL_CLOSE_FORCE);
        dpiPool_release(wrap->dpi_pool);
        wrap->dpi_pool = NULL;
    }
    free(wrap);
}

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
) {
    if (ctx == 0 || !out_conn) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid NULL argument to conn_create");
        return -1;
    }
    *out_conn = 0;

    blood_ora_ctx_t *cwrap = (blood_ora_ctx_t *)(uintptr_t)ctx;
    dpiCommonCreateParams common_params;
    if (dpiContext_initCommonCreateParams(cwrap->dpi_ctx, &common_params) < 0) {
        write_dpi_error(cwrap->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    common_params.encoding = "UTF-8";
    common_params.nencoding = "UTF-8";

    dpiConnCreateParams conn_params;
    if (dpiContext_initConnCreateParams(cwrap->dpi_ctx, &conn_params) < 0) {
        write_dpi_error(cwrap->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }

    dpiConn *dpi_conn = NULL;
    if (dpiConn_create(cwrap->dpi_ctx,
                       (const char *)(user ? user : (const uint8_t *)""), (uint32_t)user_len,
                       (const char *)(pass ? pass : (const uint8_t *)""), (uint32_t)pass_len,
                       (const char *)(conn_str ? conn_str : (const uint8_t *)""), (uint32_t)conn_str_len,
                       &common_params, &conn_params, &dpi_conn) < 0) {
        write_dpi_error(cwrap->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }

    blood_ora_conn_t *wrap = (blood_ora_conn_t *)calloc(1, sizeof(blood_ora_conn_t));
    if (!wrap) {
        dpiConn_release(dpi_conn);
        write_err_msg(err_buf, err_buf_len, out_err_len, "out of memory allocating connection");
        return -1;
    }
    wrap->ctx = cwrap;
    wrap->dpi_conn = dpi_conn;
    *out_conn = (uint64_t)(uintptr_t)wrap;
    if (out_err_len) {
        *out_err_len = 0;
    }
    return 0;
}

int32_t blood_ora_conn_ping(
    uint64_t conn,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (conn == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "conn is NULL");
        return -1;
    }
    blood_ora_conn_t *wrap = (blood_ora_conn_t *)(uintptr_t)conn;
    if (dpiConn_ping(wrap->dpi_conn) < 0) {
        write_dpi_error(wrap->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (out_err_len) {
        *out_err_len = 0;
    }
    return 0;
}

int32_t blood_ora_conn_commit(
    uint64_t conn,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (conn == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "conn is NULL");
        return -1;
    }
    blood_ora_conn_t *wrap = (blood_ora_conn_t *)(uintptr_t)conn;
    if (dpiConn_commit(wrap->dpi_conn) < 0) {
        write_dpi_error(wrap->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (out_err_len) {
        *out_err_len = 0;
    }
    return 0;
}

int32_t blood_ora_conn_rollback(
    uint64_t conn,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (conn == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "conn is NULL");
        return -1;
    }
    blood_ora_conn_t *wrap = (blood_ora_conn_t *)(uintptr_t)conn;
    if (dpiConn_rollback(wrap->dpi_conn) < 0) {
        write_dpi_error(wrap->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (out_err_len) {
        *out_err_len = 0;
    }
    return 0;
}

int32_t blood_ora_conn_set_call_timeout(
    uint64_t conn,
    uint32_t timeout_ms,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (conn == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "conn is NULL");
        return -1;
    }
    blood_ora_conn_t *wrap = (blood_ora_conn_t *)(uintptr_t)conn;
    if (dpiConn_setCallTimeout(wrap->dpi_conn, timeout_ms) < 0) {
        write_dpi_error(wrap->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (out_err_len) {
        *out_err_len = 0;
    }
    return 0;
}

int32_t blood_ora_conn_set_stmt_cache_size(
    uint64_t conn,
    uint32_t cache_size,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (conn == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "conn is NULL");
        return -1;
    }
    blood_ora_conn_t *wrap = (blood_ora_conn_t *)(uintptr_t)conn;
    if (dpiConn_setStmtCacheSize(wrap->dpi_conn, cache_size) < 0) {
        write_dpi_error(wrap->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (out_err_len) {
        *out_err_len = 0;
    }
    return 0;
}

int32_t blood_ora_conn_break_execution(
    uint64_t conn,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (conn == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "conn is NULL");
        return -1;
    }
    blood_ora_conn_t *wrap = (blood_ora_conn_t *)(uintptr_t)conn;
    if (dpiConn_breakExecution(wrap->dpi_conn) < 0) {
        write_dpi_error(wrap->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (out_err_len) {
        *out_err_len = 0;
    }
    return 0;
}

void blood_ora_conn_close(uint64_t conn) {
    if (conn == 0) {
        return;
    }
    blood_ora_conn_t *wrap = (blood_ora_conn_t *)(uintptr_t)conn;
    if (wrap->dpi_conn) {
        dpiConn_release(wrap->dpi_conn);
        wrap->dpi_conn = NULL;
    }
    free(wrap);
}

int32_t blood_ora_stmt_prepare(
    uint64_t conn,
    const uint8_t *sql,
    size_t sql_len,
    uint64_t *out_stmt,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (conn == 0 || !out_stmt) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid NULL argument to stmt_prepare");
        return -1;
    }
    *out_stmt = 0;

    blood_ora_conn_t *cwrap = (blood_ora_conn_t *)(uintptr_t)conn;
    dpiStmt *dpi_stmt = NULL;
    if (dpiConn_prepareStmt(cwrap->dpi_conn, 0,
                            (const char *)(sql ? sql : (const uint8_t *)""), (uint32_t)sql_len,
                            NULL, 0, &dpi_stmt) < 0) {
        write_dpi_error(cwrap->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }

    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)calloc(1, sizeof(blood_ora_stmt_t));
    if (!wrap) {
        dpiStmt_release(dpi_stmt);
        write_err_msg(err_buf, err_buf_len, out_err_len, "out of memory allocating statement");
        return -1;
    }
    wrap->conn = cwrap;
    wrap->dpi_stmt = dpi_stmt;
    *out_stmt = (uint64_t)(uintptr_t)wrap;
    if (out_err_len) {
        *out_err_len = 0;
    }
    return 0;
}

int32_t blood_ora_stmt_bind_i64(
    uint64_t stmt,
    uint32_t pos,
    int64_t val,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (stmt == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "stmt is NULL");
        return -1;
    }
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    dpiData data;
    data.isNull = 0;
    data.value.asInt64 = val;
    if (dpiStmt_bindValueByPos(wrap->dpi_stmt, pos, DPI_NATIVE_TYPE_INT64, &data) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (out_err_len) {
        *out_err_len = 0;
    }
    return 0;
}

int32_t blood_ora_stmt_bind_f64(
    uint64_t stmt,
    uint32_t pos,
    double val,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (stmt == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "stmt is NULL");
        return -1;
    }
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    dpiData data;
    data.isNull = 0;
    data.value.asDouble = val;
    if (dpiStmt_bindValueByPos(wrap->dpi_stmt, pos, DPI_NATIVE_TYPE_DOUBLE, &data) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (out_err_len) {
        *out_err_len = 0;
    }
    return 0;
}

int32_t blood_ora_stmt_bind_str(
    uint64_t stmt,
    uint32_t pos,
    const uint8_t *val,
    size_t val_len,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (stmt == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "stmt is NULL");
        return -1;
    }
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    dpiData data;
    data.isNull = 0;
    data.value.asBytes.ptr = (char *)(val ? val : (const uint8_t *)"");
    data.value.asBytes.length = (uint32_t)val_len;
    data.value.asBytes.encoding = "UTF-8";
    if (dpiStmt_bindValueByPos(wrap->dpi_stmt, pos, DPI_NATIVE_TYPE_BYTES, &data) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (out_err_len) {
        *out_err_len = 0;
    }
    return 0;
}

int32_t blood_ora_stmt_bind_null(
    uint64_t stmt,
    uint32_t pos,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (stmt == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "stmt is NULL");
        return -1;
    }
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    dpiData data;
    data.isNull = 1;
    data.value.asBytes.ptr = NULL;
    data.value.asBytes.length = 0;
    data.value.asBytes.encoding = "UTF-8";
    if (dpiStmt_bindValueByPos(wrap->dpi_stmt, pos, DPI_NATIVE_TYPE_BYTES, &data) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (out_err_len) {
        *out_err_len = 0;
    }
    return 0;
}

int32_t blood_ora_stmt_execute(
    uint64_t stmt,
    uint32_t *out_num_cols,
    uint64_t *out_rows_affected,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    return blood_ora_stmt_execute_mode(stmt, DPI_MODE_EXEC_DEFAULT, out_num_cols,
                                       out_rows_affected, err_buf, err_buf_len, out_err_len);
}

int32_t blood_ora_stmt_execute_mode(
    uint64_t stmt,
    uint32_t mode_flags,
    uint32_t *out_num_cols,
    uint64_t *out_rows_affected,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (stmt == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "stmt is NULL");
        return -1;
    }
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    uint32_t num_cols = 0;
    if (dpiStmt_execute(wrap->dpi_stmt, mode_flags, &num_cols) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (out_num_cols) {
        *out_num_cols = num_cols;
    }
    if (out_rows_affected) {
        uint64_t row_count = 0;
        if (dpiStmt_getRowCount(wrap->dpi_stmt, &row_count) < 0) {
            write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
            return -1;
        }
        *out_rows_affected = row_count;
    }
    if (out_err_len) {
        *out_err_len = 0;
    }
    return 0;
}

int32_t blood_ora_stmt_fetch(
    uint64_t stmt,
    int32_t *out_found,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (stmt == 0 || !out_found) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid NULL argument to stmt_fetch");
        return -1;
    }
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    int found = 0;
    uint32_t buf_row_index = 0;
    if (dpiStmt_fetch(wrap->dpi_stmt, &found, &buf_row_index) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    *out_found = found ? 1 : 0;
    if (out_err_len) {
        *out_err_len = 0;
    }
    return 0;
}

int32_t blood_ora_stmt_col_name(
    uint64_t stmt,
    uint32_t col_pos,
    uint8_t *name_buf,
    size_t name_buf_len,
    uint64_t *out_len,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (stmt == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "stmt is NULL");
        return -1;
    }
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    dpiQueryInfo info;
    if (dpiStmt_getQueryInfo(wrap->dpi_stmt, col_pos, &info) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    write_bytes_out(info.name, info.nameLength, name_buf, name_buf_len, out_len);
    if (out_err_len) {
        *out_err_len = 0;
    }
    return 0;
}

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
) {
    if (stmt == 0 || !out_is_null) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid NULL argument to stmt_get_str");
        return -1;
    }
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    dpiNativeTypeNum native_type;
    dpiData *data = NULL;
    if (dpiStmt_getQueryValue(wrap->dpi_stmt, col_pos, &native_type, &data) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (data->isNull) {
        *out_is_null = 1;
        write_bytes_out("", 0, val_buf, val_buf_len, out_len);
        if (out_err_len) {
            *out_err_len = 0;
        }
        return 0;
    }
    *out_is_null = 0;

    char tmp[128];
    switch (native_type) {
        case DPI_NATIVE_TYPE_BYTES:
            write_bytes_out(data->value.asBytes.ptr, data->value.asBytes.length,
                            val_buf, val_buf_len, out_len);
            break;
        case DPI_NATIVE_TYPE_INT64: {
            int n = snprintf(tmp, sizeof(tmp), "%lld", (long long)data->value.asInt64);
            write_bytes_out(tmp, n > 0 ? (size_t)n : 0, val_buf, val_buf_len, out_len);
            break;
        }
        case DPI_NATIVE_TYPE_UINT64: {
            int n = snprintf(tmp, sizeof(tmp), "%llu", (unsigned long long)data->value.asUint64);
            write_bytes_out(tmp, n > 0 ? (size_t)n : 0, val_buf, val_buf_len, out_len);
            break;
        }
        case DPI_NATIVE_TYPE_DOUBLE: {
            int n = snprintf(tmp, sizeof(tmp), "%.15g", data->value.asDouble);
            write_bytes_out(tmp, n > 0 ? (size_t)n : 0, val_buf, val_buf_len, out_len);
            break;
        }
        case DPI_NATIVE_TYPE_FLOAT: {
            int n = snprintf(tmp, sizeof(tmp), "%.7g", data->value.asFloat);
            write_bytes_out(tmp, n > 0 ? (size_t)n : 0, val_buf, val_buf_len, out_len);
            break;
        }
        case DPI_NATIVE_TYPE_BOOLEAN: {
            const char *s = data->value.asBoolean ? "true" : "false";
            write_bytes_out(s, strlen(s), val_buf, val_buf_len, out_len);
            break;
        }
        default: {
            int n = snprintf(tmp, sizeof(tmp), "<native_type:%u>", (unsigned)native_type);
            write_bytes_out(tmp, n > 0 ? (size_t)n : 0, val_buf, val_buf_len, out_len);
            break;
        }
    }
    if (out_err_len) {
        *out_err_len = 0;
    }
    return 0;
}

int32_t blood_ora_stmt_get_i64(
    uint64_t stmt,
    uint32_t col_pos,
    int32_t *out_is_null,
    int64_t *out_val,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (stmt == 0 || !out_is_null || !out_val) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid NULL argument to stmt_get_i64");
        return -1;
    }
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    dpiNativeTypeNum native_type;
    dpiData *data = NULL;
    if (dpiStmt_getQueryValue(wrap->dpi_stmt, col_pos, &native_type, &data) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (data->isNull) {
        *out_is_null = 1;
        *out_val = 0;
        if (out_err_len) {
            *out_err_len = 0;
        }
        return 0;
    }
    *out_is_null = 0;
    if (native_type == DPI_NATIVE_TYPE_INT64) {
        *out_val = data->value.asInt64;
    } else if (native_type == DPI_NATIVE_TYPE_UINT64) {
        *out_val = (int64_t)data->value.asUint64;
    } else if (native_type == DPI_NATIVE_TYPE_DOUBLE) {
        *out_val = (int64_t)data->value.asDouble;
    } else if (native_type == DPI_NATIVE_TYPE_BYTES && data->value.asBytes.ptr) {
        char buf[64];
        size_t n = data->value.asBytes.length;
        if (n >= sizeof(buf)) {
            n = sizeof(buf) - 1;
        }
        memcpy(buf, data->value.asBytes.ptr, n);
        buf[n] = '\0';
        *out_val = strtoll(buf, NULL, 10);
    } else {
        write_err_msg(err_buf, err_buf_len, out_err_len, "column value cannot be converted to i64");
        return -1;
    }
    if (out_err_len) {
        *out_err_len = 0;
    }
    return 0;
}

int32_t blood_ora_stmt_get_f64(
    uint64_t stmt,
    uint32_t col_pos,
    int32_t *out_is_null,
    double *out_val,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (stmt == 0 || !out_is_null || !out_val) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid NULL argument to stmt_get_f64");
        return -1;
    }
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    dpiNativeTypeNum native_type;
    dpiData *data = NULL;
    if (dpiStmt_getQueryValue(wrap->dpi_stmt, col_pos, &native_type, &data) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (data->isNull) {
        *out_is_null = 1;
        *out_val = 0.0;
        if (out_err_len) {
            *out_err_len = 0;
        }
        return 0;
    }
    *out_is_null = 0;
    if (native_type == DPI_NATIVE_TYPE_DOUBLE) {
        *out_val = data->value.asDouble;
    } else if (native_type == DPI_NATIVE_TYPE_FLOAT) {
        *out_val = (double)data->value.asFloat;
    } else if (native_type == DPI_NATIVE_TYPE_INT64) {
        *out_val = (double)data->value.asInt64;
    } else if (native_type == DPI_NATIVE_TYPE_UINT64) {
        *out_val = (double)data->value.asUint64;
    } else if (native_type == DPI_NATIVE_TYPE_BYTES && data->value.asBytes.ptr) {
        char buf[64];
        size_t n = data->value.asBytes.length;
        if (n >= sizeof(buf)) {
            n = sizeof(buf) - 1;
        }
        memcpy(buf, data->value.asBytes.ptr, n);
        buf[n] = '\0';
        *out_val = strtod(buf, NULL);
    } else {
        write_err_msg(err_buf, err_buf_len, out_err_len, "column value cannot be converted to f64");
        return -1;
    }
    if (out_err_len) {
        *out_err_len = 0;
    }
    return 0;
}

void blood_ora_stmt_close(uint64_t stmt) {
    if (stmt == 0) {
        return;
    }
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    if (wrap->dpi_stmt) {
        dpiStmt_release(wrap->dpi_stmt);
        wrap->dpi_stmt = NULL;
    }
    free(wrap);
}

int32_t blood_ora_stmt_set_fetch_array_size(
    uint64_t stmt,
    uint32_t array_size,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (stmt == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "stmt is NULL");
        return -1;
    }
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    if (dpiStmt_setFetchArraySize(wrap->dpi_stmt, array_size) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (out_err_len) {
        *out_err_len = 0;
    }
    return 0;
}

int32_t blood_ora_stmt_bind_i64_array(
    uint64_t stmt,
    uint32_t pos,
    const int64_t *vals,
    size_t count,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (stmt == 0 || (count > 0 && !vals)) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid argument to stmt_bind_i64_array");
        return -1;
    }
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    dpiVar *var = NULL;
    dpiData *data = NULL;
    if (dpiConn_newVar(wrap->conn->dpi_conn, DPI_ORACLE_TYPE_NUMBER,
                       DPI_NATIVE_TYPE_INT64, (uint32_t)count, 0, 0, 0,
                       NULL, &var, &data) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    for (size_t i = 0; i < count; i++) {
        data[i].isNull = 0;
        data[i].value.asInt64 = vals[i];
    }
    int rc = dpiStmt_bindByPos(wrap->dpi_stmt, pos, var);
    if (rc < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
    } else if (out_err_len) {
        *out_err_len = 0;
    }
    dpiVar_release(var);
    return rc < 0 ? -1 : 0;
}

int32_t blood_ora_stmt_bind_f64_array(
    uint64_t stmt,
    uint32_t pos,
    const double *vals,
    size_t count,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (stmt == 0 || (count > 0 && !vals)) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid argument to stmt_bind_f64_array");
        return -1;
    }
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    dpiVar *var = NULL;
    dpiData *data = NULL;
    if (dpiConn_newVar(wrap->conn->dpi_conn, DPI_ORACLE_TYPE_NUMBER,
                       DPI_NATIVE_TYPE_DOUBLE, (uint32_t)count, 0, 0, 0,
                       NULL, &var, &data) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    for (size_t i = 0; i < count; i++) {
        data[i].isNull = 0;
        data[i].value.asDouble = vals[i];
    }
    int rc = dpiStmt_bindByPos(wrap->dpi_stmt, pos, var);
    if (rc < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
    } else if (out_err_len) {
        *out_err_len = 0;
    }
    dpiVar_release(var);
    return rc < 0 ? -1 : 0;
}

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
) {
    if (stmt == 0 || offsets_len != lengths_len) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid argument to stmt_bind_str_array");
        return -1;
    }
    size_t count = offsets_len;
    if (count > 0 && (!offsets || !lengths)) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "offsets or lengths is NULL");
        return -1;
    }
    uint32_t alloc_size = max_item_bytes > 0 ? max_item_bytes : 1;
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    dpiVar *var = NULL;
    dpiData *data = NULL;
    if (dpiConn_newVar(wrap->conn->dpi_conn, DPI_ORACLE_TYPE_VARCHAR,
                       DPI_NATIVE_TYPE_BYTES, (uint32_t)count, alloc_size, 1, 0,
                       NULL, &var, &data) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    for (size_t i = 0; i < count; i++) {
        uint32_t off = offsets[i];
        uint32_t len = lengths[i];
        if ((size_t)off + (size_t)len > flat_len) {
            dpiVar_release(var);
            write_err_msg(err_buf, err_buf_len, out_err_len, "str_array slice out of bounds");
            return -1;
        }
        const char *ptr = (len > 0 && flat_bytes) ? (const char *)(flat_bytes + off) : "";
        if (dpiVar_setFromBytes(var, (uint32_t)i, ptr, len) < 0) {
            write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
            dpiVar_release(var);
            return -1;
        }
    }
    int rc = dpiStmt_bindByPos(wrap->dpi_stmt, pos, var);
    if (rc < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
    } else if (out_err_len) {
        *out_err_len = 0;
    }
    dpiVar_release(var);
    return rc < 0 ? -1 : 0;
}

int32_t blood_ora_stmt_execute_many(
    uint64_t stmt,
    uint32_t num_iters,
    uint64_t *out_rows_affected,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (stmt == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "stmt is NULL");
        return -1;
    }
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    if (dpiStmt_executeMany(wrap->dpi_stmt, DPI_MODE_EXEC_DEFAULT, num_iters) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (out_rows_affected) {
        uint64_t row_count = 0;
        if (dpiStmt_getRowCount(wrap->dpi_stmt, &row_count) < 0) {
            write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
            return -1;
        }
        *out_rows_affected = row_count;
    }
    if (out_err_len) {
        *out_err_len = 0;
    }
    return 0;
}

uint64_t blood_ora_now_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

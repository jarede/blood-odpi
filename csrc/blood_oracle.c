#define _POSIX_C_SOURCE 200809L
#include "blood_oracle.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "dpi.h"
#include "odpi_number.h"

typedef struct {
    dpiContext *dpi_ctx;
} blood_ora_ctx_t;

typedef struct {
    blood_ora_ctx_t *ctx;
    dpiPool *dpi_pool;
} blood_ora_pool_t;

typedef struct {
    char *name;
    size_t name_len;
    dpiObjectType *obj_type;
} blood_ora_obj_type_entry_t;

typedef struct {
    blood_ora_ctx_t *ctx;
    dpiConn *dpi_conn;
    blood_ora_obj_type_entry_t *obj_types;
    size_t obj_types_len;
    size_t obj_types_cap;
} blood_ora_conn_t;

typedef struct {
    blood_ora_conn_t *conn;
    dpiStmt *dpi_stmt;
    int32_t has_exec_label;
    char *exec_label;
    size_t exec_label_len;
    uint64_t fetch_calls;
    uint64_t fetch_rows;
    uint64_t fetch_ns;
    uint64_t fetch_started_unix_ns;
    int32_t fetch_failed;
    int32_t fetch_ora_code;
} blood_ora_stmt_t;

static _Thread_local int32_t g_last_ora_code = 0;
static _Thread_local int32_t g_last_is_recoverable = 0;
static _Thread_local uint32_t g_last_err_offset = 0;

int32_t blood_ora_last_err_code(void) {
    return g_last_ora_code;
}

int32_t blood_ora_last_err_recoverable(void) {
    return g_last_is_recoverable;
}

uint32_t blood_ora_last_err_offset(void) {
    return g_last_err_offset;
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
    g_last_err_offset = 0;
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
    g_last_err_offset = info.offset;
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
    params.defaultDriverName = "blood-odpi : 0.10.0";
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
        g_last_err_offset = info.offset;
        if (info.message && info.messageLength > 0) {
            write_bytes_out(info.message, info.messageLength, err_buf, err_buf_len, out_err_len);
        } else {
            write_err_msg(err_buf, err_buf_len, out_err_len, "dpiContext_createWithParams failed");
            g_last_ora_code = info.code;
            g_last_is_recoverable = info.isRecoverable ? 1 : 0;
            g_last_err_offset = info.offset;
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

int32_t blood_ora_context_client_version(
    uint64_t ctx,
    uint8_t *ver_buf,
    size_t ver_buf_len,
    uint64_t *out_len,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (ctx == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "ctx is NULL");
        return -1;
    }
    blood_ora_ctx_t *wrap = (blood_ora_ctx_t *)(uintptr_t)ctx;
    dpiVersionInfo vi;
    if (dpiContext_getClientVersion(wrap->dpi_ctx, &vi) < 0) {
        write_dpi_error(wrap->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    char tmp[64];
    int n = snprintf(tmp, sizeof(tmp), "%d.%d.%d.%d.%d",
                     vi.versionNum, vi.releaseNum, vi.updateNum,
                     vi.portReleaseNum, vi.portUpdateNum);
    write_bytes_out(tmp, n > 0 ? (size_t)n : 0, ver_buf, ver_buf_len, out_len);
    if (out_err_len) *out_err_len = 0;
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
    int32_t ping_timeout_ms,
    uint32_t max_lifetime_session_secs,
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
    pool_params.pingTimeout = ping_timeout_ms;
    pool_params.maxLifetimeSession = max_lifetime_session_secs;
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

int32_t blood_ora_conn_server_version(
    uint64_t conn,
    uint8_t *ver_buf,
    size_t ver_buf_len,
    uint64_t *out_len,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (conn == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "conn is NULL");
        return -1;
    }
    blood_ora_conn_t *wrap = (blood_ora_conn_t *)(uintptr_t)conn;
    const char *rel = NULL;
    uint32_t rel_len = 0;
    dpiVersionInfo vi;
    if (dpiConn_getServerVersion(wrap->dpi_conn, &rel, &rel_len, &vi) < 0) {
        write_dpi_error(wrap->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    write_bytes_out(rel, rel_len, ver_buf, ver_buf_len, out_len);
    if (out_err_len) *out_err_len = 0;
    return 0;
}

int32_t blood_ora_conn_set_module(
    uint64_t conn,
    const uint8_t *val,
    size_t val_len,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (conn == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "conn is NULL");
        return -1;
    }
    blood_ora_conn_t *wrap = (blood_ora_conn_t *)(uintptr_t)conn;
    const char *ptr = (val_len > 0 && val) ? (const char *)val : "";
    if (dpiConn_setModule(wrap->dpi_conn, ptr, (uint32_t)val_len) < 0) {
        write_dpi_error(wrap->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (out_err_len) *out_err_len = 0;
    return 0;
}

int32_t blood_ora_conn_set_action(
    uint64_t conn,
    const uint8_t *val,
    size_t val_len,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (conn == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "conn is NULL");
        return -1;
    }
    blood_ora_conn_t *wrap = (blood_ora_conn_t *)(uintptr_t)conn;
    const char *ptr = (val_len > 0 && val) ? (const char *)val : "";
    if (dpiConn_setAction(wrap->dpi_conn, ptr, (uint32_t)val_len) < 0) {
        write_dpi_error(wrap->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (out_err_len) *out_err_len = 0;
    return 0;
}

int32_t blood_ora_conn_set_client_identifier(
    uint64_t conn,
    const uint8_t *val,
    size_t val_len,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (conn == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "conn is NULL");
        return -1;
    }
    blood_ora_conn_t *wrap = (blood_ora_conn_t *)(uintptr_t)conn;
    const char *ptr = (val_len > 0 && val) ? (const char *)val : "";
    if (dpiConn_setClientIdentifier(wrap->dpi_conn, ptr, (uint32_t)val_len) < 0) {
        write_dpi_error(wrap->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (out_err_len) *out_err_len = 0;
    return 0;
}

int32_t blood_ora_conn_set_client_info(
    uint64_t conn,
    const uint8_t *val,
    size_t val_len,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (conn == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "conn is NULL");
        return -1;
    }
    blood_ora_conn_t *wrap = (blood_ora_conn_t *)(uintptr_t)conn;
    const char *ptr = (val_len > 0 && val) ? (const char *)val : "";
    if (dpiConn_setClientInfo(wrap->dpi_conn, ptr, (uint32_t)val_len) < 0) {
        write_dpi_error(wrap->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (out_err_len) *out_err_len = 0;
    return 0;
}

int32_t blood_ora_conn_set_current_schema(
    uint64_t conn,
    const uint8_t *val,
    size_t val_len,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (conn == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "conn is NULL");
        return -1;
    }
    blood_ora_conn_t *wrap = (blood_ora_conn_t *)(uintptr_t)conn;
    const char *ptr = (val_len > 0 && val) ? (const char *)val : "";
    if (dpiConn_setCurrentSchema(wrap->dpi_conn, ptr, (uint32_t)val_len) < 0) {
        write_dpi_error(wrap->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (out_err_len) *out_err_len = 0;
    return 0;
}

void blood_ora_conn_close(uint64_t conn) {
    if (conn == 0) {
        return;
    }
    blood_ora_conn_t *wrap = (blood_ora_conn_t *)(uintptr_t)conn;
    if (wrap->obj_types) {
        for (size_t i = 0; i < wrap->obj_types_len; i++) {
            if (wrap->obj_types[i].obj_type) {
                dpiObjectType_release(wrap->obj_types[i].obj_type);
            }
            free(wrap->obj_types[i].name);
        }
        free(wrap->obj_types);
        wrap->obj_types = NULL;
        wrap->obj_types_len = 0;
        wrap->obj_types_cap = 0;
    }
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

static void normalize_bind_name(const uint8_t **name, size_t *name_len) {
    if (*name && *name_len > 0 && (*name)[0] == ':') {
        (*name)++;
        (*name_len)--;
    }
}

static int format_timestamp_iso(const dpiTimestamp *ts, char *buf, size_t buf_cap) {
    if (!ts || !buf || buf_cap == 0) {
        return 0;
    }
    int n = 0;
    if (ts->fsecond > 0) {
        n = snprintf(buf, buf_cap, "%04d-%02u-%02uT%02u:%02u:%02u.%06u",
                     (int)ts->year, (unsigned)ts->month, (unsigned)ts->day,
                     (unsigned)ts->hour, (unsigned)ts->minute, (unsigned)ts->second,
                     (unsigned)(ts->fsecond / 1000u));
    } else {
        n = snprintf(buf, buf_cap, "%04d-%02u-%02uT%02u:%02u:%02u",
                     (int)ts->year, (unsigned)ts->month, (unsigned)ts->day,
                     (unsigned)ts->hour, (unsigned)ts->minute, (unsigned)ts->second);
    }
    if (n < 0 || (size_t)n >= buf_cap) {
        return n > 0 ? n : 0;
    }
    if (ts->tzHourOffset != 0 || ts->tzMinuteOffset != 0) {
        char sign = (ts->tzHourOffset < 0 || ts->tzMinuteOffset < 0) ? '-' : '+';
        int th = ts->tzHourOffset < 0 ? -ts->tzHourOffset : ts->tzHourOffset;
        int tm = ts->tzMinuteOffset < 0 ? -ts->tzMinuteOffset : ts->tzMinuteOffset;
        int m = snprintf(buf + n, buf_cap - (size_t)n, "%c%02d:%02d", sign, th, tm);
        if (m > 0) {
            n += m;
        }
    }
    return n;
}

static int32_t write_bytes_exact_or_resize(
    const char *src,
    size_t src_len,
    uint8_t *dst,
    size_t dst_len,
    uint64_t *out_len
) {
    if (out_len) {
        *out_len = (uint64_t)src_len;
    }
    if (src_len > dst_len) {
        return 1;
    }
    if (src_len > 0 && dst && src) {
        memcpy(dst, src, src_len);
    }
    return 0;
}

static int32_t read_lob_to_buf(
    blood_ora_stmt_t *wrap,
    dpiLob *lob,
    int is_bytes,
    uint8_t *val_buf,
    size_t val_buf_len,
    uint64_t *out_len,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    uint64_t size = 0;
    if (dpiLob_getSize(lob, &size) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (size == 0) {
        if (out_len) {
            *out_len = 0;
        }
        if (out_err_len) {
            *out_err_len = 0;
        }
        return 0;
    }
    uint64_t byte_size = size;
    if (!is_bytes) {
        if (dpiLob_getBufferSize(lob, size, &byte_size) < 0) {
            write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
            return -1;
        }
    }
    if (byte_size > (uint64_t)val_buf_len) {
        if (out_len) {
            *out_len = byte_size;
        }
        if (out_err_len) {
            *out_err_len = 0;
        }
        return 1;
    }
    uint64_t buf_len = (uint64_t)val_buf_len;
    if (dpiLob_readBytes(lob, 1, size, (char *)val_buf, &buf_len) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (out_len) {
        *out_len = buf_len;
    }
    if (out_err_len) {
        *out_err_len = 0;
    }
    return 0;
}

static int32_t bind_bytes_impl(
    blood_ora_stmt_t *wrap,
    uint32_t pos,
    const uint8_t *name,
    size_t name_len,
    const uint8_t *val,
    size_t val_len,
    int force_clob,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    int use_name = (name != NULL);
    if (use_name) {
        normalize_bind_name(&name, &name_len);
    }

    const uint64_t max_inline_len = 1024ULL * 1024ULL * 1024ULL;
    if (force_clob && (uint64_t)val_len <= max_inline_len) {
        dpiVar *var = NULL;
        dpiData *data = NULL;
        uint32_t alloc = val_len > 0 ? (uint32_t)val_len : 1u;
        if (dpiConn_newVar(wrap->conn->dpi_conn, DPI_ORACLE_TYPE_LONG_VARCHAR,
                           DPI_NATIVE_TYPE_BYTES, 1, alloc, 1, 0, NULL, &var, &data) < 0) {
            write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
            return -1;
        }
        const char *ptr = (val_len > 0 && val) ? (const char *)val : "";
        if (dpiVar_setFromBytes(var, 0, ptr, (uint32_t)val_len) < 0) {
            write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
            dpiVar_release(var);
            return -1;
        }
        int rc = use_name
            ? dpiStmt_bindByName(wrap->dpi_stmt, (const char *)name, (uint32_t)name_len, var)
            : dpiStmt_bindByPos(wrap->dpi_stmt, pos, var);
        if (rc < 0) {
            write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        } else if (out_err_len) {
            *out_err_len = 0;
        }
        dpiVar_release(var);
        return rc < 0 ? -1 : 0;
    }

    if (!force_clob && (uint64_t)val_len <= max_inline_len) {
        dpiOracleTypeNum ora_type = (val_len <= 32767)
            ? DPI_ORACLE_TYPE_RAW
            : DPI_ORACLE_TYPE_LONG_RAW;
        dpiVar *var = NULL;
        dpiData *data = NULL;
        uint32_t alloc = val_len > 0 ? (uint32_t)val_len : 1u;
        if (dpiConn_newVar(wrap->conn->dpi_conn, ora_type,
                           DPI_NATIVE_TYPE_BYTES, 1, alloc, 1, 0, NULL, &var, &data) < 0) {
            write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
            return -1;
        }
        const char *ptr = (val_len > 0 && val) ? (const char *)val : "";
        if (dpiVar_setFromBytes(var, 0, ptr, (uint32_t)val_len) < 0) {
            write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
            dpiVar_release(var);
            return -1;
        }
        int rc = use_name
            ? dpiStmt_bindByName(wrap->dpi_stmt, (const char *)name, (uint32_t)name_len, var)
            : dpiStmt_bindByPos(wrap->dpi_stmt, pos, var);
        if (rc < 0) {
            write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        } else if (out_err_len) {
            *out_err_len = 0;
        }
        dpiVar_release(var);
        return rc < 0 ? -1 : 0;
    }

    dpiOracleTypeNum lob_type = force_clob ? DPI_ORACLE_TYPE_CLOB : DPI_ORACLE_TYPE_BLOB;
    dpiLob *lob = NULL;
    if (dpiConn_newTempLob(wrap->conn->dpi_conn, lob_type, &lob) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    const char *ptr = (val_len > 0 && val) ? (const char *)val : "";
    if (val_len > 0 && dpiLob_setFromBytes(lob, ptr, (uint64_t)val_len) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        dpiLob_release(lob);
        return -1;
    }
    dpiVar *var = NULL;
    dpiData *data = NULL;
    if (dpiConn_newVar(wrap->conn->dpi_conn, lob_type, DPI_NATIVE_TYPE_LOB,
                       1, 0, 0, 0, NULL, &var, &data) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        dpiLob_release(lob);
        return -1;
    }
    if (dpiVar_setFromLob(var, 0, lob) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        dpiVar_release(var);
        dpiLob_release(lob);
        return -1;
    }
    int rc = use_name
        ? dpiStmt_bindByName(wrap->dpi_stmt, (const char *)name, (uint32_t)name_len, var)
        : dpiStmt_bindByPos(wrap->dpi_stmt, pos, var);
    if (rc < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
    } else if (out_err_len) {
        *out_err_len = 0;
    }
    dpiVar_release(var);
    dpiLob_release(lob);
    return rc < 0 ? -1 : 0;
}

int32_t blood_ora_stmt_bind_bytes(
    uint64_t stmt, uint32_t pos, const uint8_t *val, size_t val_len,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (stmt == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "stmt is NULL");
        return -1;
    }
    return bind_bytes_impl((blood_ora_stmt_t *)(uintptr_t)stmt, pos, NULL, 0, val, val_len,
                           0, err_buf, err_buf_len, out_err_len);
}

int32_t blood_ora_stmt_bind_clob(
    uint64_t stmt, uint32_t pos, const uint8_t *val, size_t val_len,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (stmt == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "stmt is NULL");
        return -1;
    }
    return bind_bytes_impl((blood_ora_stmt_t *)(uintptr_t)stmt, pos, NULL, 0, val, val_len,
                           1, err_buf, err_buf_len, out_err_len);
}

int32_t blood_ora_stmt_bind_timestamp(
    uint64_t stmt, uint32_t pos,
    int16_t year, uint8_t month, uint8_t day,
    uint8_t hour, uint8_t minute, uint8_t second,
    uint32_t fsecond, int8_t tz_hour, int8_t tz_minute, int32_t with_tz,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (stmt == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "stmt is NULL");
        return -1;
    }
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    dpiOracleTypeNum ora_type = with_tz ? DPI_ORACLE_TYPE_TIMESTAMP_TZ : DPI_ORACLE_TYPE_TIMESTAMP;
    dpiVar *var = NULL;
    dpiData *data = NULL;
    if (dpiConn_newVar(wrap->conn->dpi_conn, ora_type, DPI_NATIVE_TYPE_TIMESTAMP,
                       1, 0, 0, 0, NULL, &var, &data) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    data[0].isNull = 0;
    data[0].value.asTimestamp.year = year;
    data[0].value.asTimestamp.month = month;
    data[0].value.asTimestamp.day = day;
    data[0].value.asTimestamp.hour = hour;
    data[0].value.asTimestamp.minute = minute;
    data[0].value.asTimestamp.second = second;
    data[0].value.asTimestamp.fsecond = fsecond;
    data[0].value.asTimestamp.tzHourOffset = tz_hour;
    data[0].value.asTimestamp.tzMinuteOffset = tz_minute;
    int rc = dpiStmt_bindByPos(wrap->dpi_stmt, pos, var);
    if (rc < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
    } else if (out_err_len) {
        *out_err_len = 0;
    }
    dpiVar_release(var);
    return rc < 0 ? -1 : 0;
}

/* Binds by position when name is NULL. A NULL value binds SQL NULL of the given type;
 * otherwise the type must be a date or timestamp. */
static int32_t bind_typed_impl(
    blood_ora_stmt_t *wrap, uint32_t pos, const uint8_t *name, size_t name_len,
    dpiOracleTypeNum oracle_type, const dpiTimestamp *value,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    dpiNativeTypeNum native_type;
    switch (oracle_type) {
        case DPI_ORACLE_TYPE_NUMBER:
            native_type = DPI_NATIVE_TYPE_INT64;
            break;
        case DPI_ORACLE_TYPE_RAW:
            native_type = DPI_NATIVE_TYPE_BYTES;
            break;
        case DPI_ORACLE_TYPE_INTERVAL_DS:
            native_type = DPI_NATIVE_TYPE_INTERVAL_DS;
            break;
        default:
            native_type = DPI_NATIVE_TYPE_TIMESTAMP;
            break;
    }
    dpiVar *var = NULL;
    dpiData *data = NULL;
    if (dpiConn_newVar(wrap->conn->dpi_conn, oracle_type, native_type,
                       1, 1, 1, 0, NULL, &var, &data) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    data[0].isNull = value == NULL;
    if (value) {
        data[0].value.asTimestamp = *value;
    }
    int rc = name ? dpiStmt_bindByName(wrap->dpi_stmt, (const char *)name, (uint32_t)name_len, var)
                  : dpiStmt_bindByPos(wrap->dpi_stmt, pos, var);
    if (rc < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
    } else if (out_err_len) {
        *out_err_len = 0;
    }
    dpiVar_release(var);
    return rc < 0 ? -1 : 0;
}

int32_t blood_ora_stmt_bind_date(
    uint64_t stmt, uint32_t pos,
    int16_t year, uint8_t month, uint8_t day,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (stmt == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "stmt is NULL");
        return -1;
    }
    dpiTimestamp midnight = {.year = year, .month = month, .day = day};
    return bind_typed_impl((blood_ora_stmt_t *)(uintptr_t)stmt, pos, NULL, 0,
                              DPI_ORACLE_TYPE_DATE, &midnight, err_buf, err_buf_len, out_err_len);
}

int32_t blood_ora_stmt_bind_date_by_name(
    uint64_t stmt, const uint8_t *name, size_t name_len,
    int16_t year, uint8_t month, uint8_t day,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (stmt == 0 || !name) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid argument to bind_date_by_name");
        return -1;
    }
    normalize_bind_name(&name, &name_len);
    dpiTimestamp midnight = {.year = year, .month = month, .day = day};
    return bind_typed_impl((blood_ora_stmt_t *)(uintptr_t)stmt, 0, name, name_len,
                              DPI_ORACLE_TYPE_DATE, &midnight, err_buf, err_buf_len, out_err_len);
}

int32_t blood_ora_stmt_bind_null_as(
    uint64_t stmt, uint32_t pos, uint32_t oracle_type,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (stmt == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "stmt is NULL");
        return -1;
    }
    return bind_typed_impl((blood_ora_stmt_t *)(uintptr_t)stmt, pos, NULL, 0,
                              (dpiOracleTypeNum)oracle_type, NULL, err_buf, err_buf_len, out_err_len);
}

int32_t blood_ora_stmt_bind_null_as_by_name(
    uint64_t stmt, const uint8_t *name, size_t name_len, uint32_t oracle_type,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (stmt == 0 || !name) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid argument to bind_null_as_by_name");
        return -1;
    }
    normalize_bind_name(&name, &name_len);
    return bind_typed_impl((blood_ora_stmt_t *)(uintptr_t)stmt, 0, name, name_len,
                              (dpiOracleTypeNum)oracle_type, NULL, err_buf, err_buf_len, out_err_len);
}

int32_t blood_ora_stmt_bind_i64_by_name(
    uint64_t stmt, const uint8_t *name, size_t name_len, int64_t val,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (stmt == 0 || !name) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid argument to bind_i64_by_name");
        return -1;
    }
    normalize_bind_name(&name, &name_len);
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    dpiData data;
    data.isNull = 0;
    data.value.asInt64 = val;
    if (dpiStmt_bindValueByName(wrap->dpi_stmt, (const char *)name, (uint32_t)name_len,
                                DPI_NATIVE_TYPE_INT64, &data) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (out_err_len) *out_err_len = 0;
    return 0;
}

int32_t blood_ora_stmt_bind_f64_by_name(
    uint64_t stmt, const uint8_t *name, size_t name_len, double val,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (stmt == 0 || !name) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid argument to bind_f64_by_name");
        return -1;
    }
    normalize_bind_name(&name, &name_len);
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    dpiData data;
    data.isNull = 0;
    data.value.asDouble = val;
    if (dpiStmt_bindValueByName(wrap->dpi_stmt, (const char *)name, (uint32_t)name_len,
                                DPI_NATIVE_TYPE_DOUBLE, &data) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (out_err_len) *out_err_len = 0;
    return 0;
}

int32_t blood_ora_stmt_bind_str_by_name(
    uint64_t stmt, const uint8_t *name, size_t name_len,
    const uint8_t *val, size_t val_len,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (stmt == 0 || !name) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid argument to bind_str_by_name");
        return -1;
    }
    normalize_bind_name(&name, &name_len);
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    dpiData data;
    data.isNull = 0;
    data.value.asBytes.ptr = (char *)(val ? val : (const uint8_t *)"");
    data.value.asBytes.length = (uint32_t)val_len;
    data.value.asBytes.encoding = "UTF-8";
    if (dpiStmt_bindValueByName(wrap->dpi_stmt, (const char *)name, (uint32_t)name_len,
                                DPI_NATIVE_TYPE_BYTES, &data) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (out_err_len) *out_err_len = 0;
    return 0;
}

int32_t blood_ora_stmt_bind_null_by_name(
    uint64_t stmt, const uint8_t *name, size_t name_len,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (stmt == 0 || !name) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid argument to bind_null_by_name");
        return -1;
    }
    normalize_bind_name(&name, &name_len);
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    dpiData data;
    data.isNull = 1;
    data.value.asBytes.ptr = NULL;
    data.value.asBytes.length = 0;
    data.value.asBytes.encoding = "UTF-8";
    if (dpiStmt_bindValueByName(wrap->dpi_stmt, (const char *)name, (uint32_t)name_len,
                                DPI_NATIVE_TYPE_BYTES, &data) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (out_err_len) *out_err_len = 0;
    return 0;
}

int32_t blood_ora_stmt_bind_bytes_by_name(
    uint64_t stmt, const uint8_t *name, size_t name_len,
    const uint8_t *val, size_t val_len,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (stmt == 0 || !name) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid argument to bind_bytes_by_name");
        return -1;
    }
    return bind_bytes_impl((blood_ora_stmt_t *)(uintptr_t)stmt, 0, name, name_len, val, val_len,
                           0, err_buf, err_buf_len, out_err_len);
}

int32_t blood_ora_stmt_bind_clob_by_name(
    uint64_t stmt, const uint8_t *name, size_t name_len,
    const uint8_t *val, size_t val_len,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (stmt == 0 || !name) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid argument to bind_clob_by_name");
        return -1;
    }
    return bind_bytes_impl((blood_ora_stmt_t *)(uintptr_t)stmt, 0, name, name_len, val, val_len,
                           1, err_buf, err_buf_len, out_err_len);
}

int32_t blood_ora_stmt_bind_timestamp_by_name(
    uint64_t stmt, const uint8_t *name, size_t name_len,
    int16_t year, uint8_t month, uint8_t day,
    uint8_t hour, uint8_t minute, uint8_t second,
    uint32_t fsecond, int8_t tz_hour, int8_t tz_minute, int32_t with_tz,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (stmt == 0 || !name) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid argument to bind_timestamp_by_name");
        return -1;
    }
    normalize_bind_name(&name, &name_len);
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    dpiOracleTypeNum ora_type = with_tz ? DPI_ORACLE_TYPE_TIMESTAMP_TZ : DPI_ORACLE_TYPE_TIMESTAMP;
    dpiVar *var = NULL;
    dpiData *data = NULL;
    if (dpiConn_newVar(wrap->conn->dpi_conn, ora_type, DPI_NATIVE_TYPE_TIMESTAMP,
                       1, 0, 0, 0, NULL, &var, &data) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    data[0].isNull = 0;
    data[0].value.asTimestamp.year = year;
    data[0].value.asTimestamp.month = month;
    data[0].value.asTimestamp.day = day;
    data[0].value.asTimestamp.hour = hour;
    data[0].value.asTimestamp.minute = minute;
    data[0].value.asTimestamp.second = second;
    data[0].value.asTimestamp.fsecond = fsecond;
    data[0].value.asTimestamp.tzHourOffset = tz_hour;
    data[0].value.asTimestamp.tzMinuteOffset = tz_minute;
    int rc = dpiStmt_bindByName(wrap->dpi_stmt, (const char *)name, (uint32_t)name_len, var);
    if (rc < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
    } else if (out_err_len) {
        *out_err_len = 0;
    }
    dpiVar_release(var);
    return rc < 0 ? -1 : 0;
}

static int format_interval_ds(const dpiIntervalDS *iv, char *buf, size_t buf_cap) {
    if (!iv || !buf || buf_cap == 0) {
        return 0;
    }
    int neg = (iv->days < 0 || iv->hours < 0 || iv->minutes < 0 ||
               iv->seconds < 0 || iv->fseconds < 0);
    int d = iv->days < 0 ? -iv->days : iv->days;
    int h = iv->hours < 0 ? -iv->hours : iv->hours;
    int m = iv->minutes < 0 ? -iv->minutes : iv->minutes;
    int s = iv->seconds < 0 ? -iv->seconds : iv->seconds;
    int f = iv->fseconds < 0 ? -iv->fseconds : iv->fseconds;
    if (f > 0) {
        return snprintf(buf, buf_cap, "%s%d %02d:%02d:%02d.%06d",
                        neg ? "-" : "", d, h, m, s, f / 1000);
    }
    return snprintf(buf, buf_cap, "%s%d %02d:%02d:%02d",
                    neg ? "-" : "", d, h, m, s);
}

int32_t blood_ora_stmt_define_as_str(
    uint64_t stmt, uint32_t col_pos, uint32_t max_bytes,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (stmt == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "stmt is NULL");
        return -1;
    }
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    uint32_t sz = max_bytes > 0 ? max_bytes : 128u;
    if (dpiStmt_defineValue(wrap->dpi_stmt, col_pos, DPI_ORACLE_TYPE_VARCHAR,
                            DPI_NATIVE_TYPE_BYTES, sz, 1, NULL) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (out_err_len) *out_err_len = 0;
    return 0;
}

int32_t blood_ora_stmt_define_as_bytes(
    uint64_t stmt, uint32_t col_pos, uint32_t max_bytes,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (stmt == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "stmt is NULL");
        return -1;
    }
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    uint32_t sz = max_bytes > 0 ? max_bytes : 2000u;
    if (dpiStmt_defineValue(wrap->dpi_stmt, col_pos, DPI_ORACLE_TYPE_RAW,
                            DPI_NATIVE_TYPE_BYTES, sz, 1, NULL) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (out_err_len) *out_err_len = 0;
    return 0;
}

int32_t blood_ora_stmt_bind_interval_ds(
    uint64_t stmt, uint32_t pos,
    int32_t days, int32_t hours, int32_t minutes, int32_t seconds, int32_t fseconds,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (stmt == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "stmt is NULL");
        return -1;
    }
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    dpiData data;
    data.isNull = 0;
    data.value.asIntervalDS.days = days;
    data.value.asIntervalDS.hours = hours;
    data.value.asIntervalDS.minutes = minutes;
    data.value.asIntervalDS.seconds = seconds;
    data.value.asIntervalDS.fseconds = fseconds;
    if (dpiStmt_bindValueByPos(wrap->dpi_stmt, pos, DPI_NATIVE_TYPE_INTERVAL_DS, &data) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (out_err_len) *out_err_len = 0;
    return 0;
}

int32_t blood_ora_stmt_bind_interval_ds_by_name(
    uint64_t stmt, const uint8_t *name, size_t name_len,
    int32_t days, int32_t hours, int32_t minutes, int32_t seconds, int32_t fseconds,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (stmt == 0 || !name) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid argument to bind_interval_ds_by_name");
        return -1;
    }
    normalize_bind_name(&name, &name_len);
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    dpiData data;
    data.isNull = 0;
    data.value.asIntervalDS.days = days;
    data.value.asIntervalDS.hours = hours;
    data.value.asIntervalDS.minutes = minutes;
    data.value.asIntervalDS.seconds = seconds;
    data.value.asIntervalDS.fseconds = fseconds;
    if (dpiStmt_bindValueByName(wrap->dpi_stmt, (const char *)name, (uint32_t)name_len,
                                DPI_NATIVE_TYPE_INTERVAL_DS, &data) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (out_err_len) *out_err_len = 0;
    return 0;
}

int32_t blood_ora_stmt_get_interval_ds(
    uint64_t stmt, uint32_t col_pos,
    int32_t *out_is_null,
    int32_t *out_days, int32_t *out_hours, int32_t *out_minutes,
    int32_t *out_seconds, int32_t *out_fseconds,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (stmt == 0 || !out_is_null) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid argument to get_interval_ds");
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
        if (out_err_len) *out_err_len = 0;
        return 0;
    }
    if (native_type != DPI_NATIVE_TYPE_INTERVAL_DS) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "column value is not an interval ds");
        return -1;
    }
    *out_is_null = 0;
    const dpiIntervalDS *iv = &data->value.asIntervalDS;
    if (out_days) *out_days = iv->days;
    if (out_hours) *out_hours = iv->hours;
    if (out_minutes) *out_minutes = iv->minutes;
    if (out_seconds) *out_seconds = iv->seconds;
    if (out_fseconds) *out_fseconds = iv->fseconds;
    if (out_err_len) *out_err_len = 0;
    return 0;
}

int32_t blood_ora_stmt_last_rowid(
    uint64_t stmt, int32_t *out_has_rowid,
    uint8_t *val_buf, size_t val_buf_len, uint64_t *out_len,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (stmt == 0 || !out_has_rowid) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid argument to stmt_last_rowid");
        return -1;
    }
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    dpiRowid *rowid = NULL;
    if (dpiStmt_getLastRowid(wrap->dpi_stmt, &rowid) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (!rowid) {
        *out_has_rowid = 0;
        if (out_len) *out_len = 0;
        if (out_err_len) *out_err_len = 0;
        return 0;
    }
    const char *rid_str = NULL;
    uint32_t rid_len = 0;
    if (dpiRowid_getStringValue(rowid, &rid_str, &rid_len) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    *out_has_rowid = 1;
    write_bytes_out(rid_str, rid_len, val_buf, val_buf_len, out_len);
    if (out_err_len) *out_err_len = 0;
    return 0;
}

int32_t blood_ora_stmt_col_info(
    uint64_t stmt, uint32_t col_pos,
    uint8_t *name_buf, size_t name_buf_len, uint64_t *out_name_len,
    uint32_t *out_oracle_type, uint32_t *out_size_in_chars,
    int16_t *out_precision, int8_t *out_scale, int32_t *out_null_ok,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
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
    write_bytes_out(info.name, info.nameLength, name_buf, name_buf_len, out_name_len);
    if (out_oracle_type) *out_oracle_type = (uint32_t)info.typeInfo.oracleTypeNum;
    if (out_size_in_chars) *out_size_in_chars = info.typeInfo.sizeInChars;
    if (out_precision) *out_precision = info.typeInfo.precision;
    if (out_scale) *out_scale = info.typeInfo.scale;
    if (out_null_ok) *out_null_ok = info.nullOk ? 1 : 0;
    if (out_err_len) *out_err_len = 0;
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
    int parse_or_describe = (mode_flags & (DPI_MODE_EXEC_PARSE_ONLY | DPI_MODE_EXEC_DESCRIBE_ONLY)) != 0;
    if (!parse_or_describe) {
        for (uint32_t col = 1; col <= num_cols; col++) {
            dpiQueryInfo qinfo;
            if (dpiStmt_getQueryInfo(wrap->dpi_stmt, col, &qinfo) < 0) {
                write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
                return -1;
            }
            dpiOracleTypeNum t = qinfo.typeInfo.oracleTypeNum;
            if (t == DPI_ORACLE_TYPE_CLOB) {
                if (dpiStmt_defineValue(wrap->dpi_stmt, col, DPI_ORACLE_TYPE_LONG_VARCHAR,
                                        DPI_NATIVE_TYPE_BYTES, 0, 0, NULL) < 0) {
                    write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
                    return -1;
                }
            } else if (t == DPI_ORACLE_TYPE_NCLOB) {
                if (dpiStmt_defineValue(wrap->dpi_stmt, col, DPI_ORACLE_TYPE_LONG_NVARCHAR,
                                        DPI_NATIVE_TYPE_BYTES, 0, 0, NULL) < 0) {
                    write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
                    return -1;
                }
            } else if (t == DPI_ORACLE_TYPE_BLOB) {
                if (dpiStmt_defineValue(wrap->dpi_stmt, col, DPI_ORACLE_TYPE_LONG_RAW,
                                        DPI_NATIVE_TYPE_BYTES, 0, 0, NULL) < 0) {
                    write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
                    return -1;
                }
            }
        }
    }
    if (out_num_cols) {
        *out_num_cols = num_cols;
    }
    if (out_rows_affected) {
        if (parse_or_describe) {
            *out_rows_affected = 0;
        } else {
            uint64_t row_count = 0;
            if (dpiStmt_getRowCount(wrap->dpi_stmt, &row_count) < 0) {
                write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
                return -1;
            }
            *out_rows_affected = row_count;
        }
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
    if (wrap->fetch_calls++ == 0) {
        wrap->fetch_started_unix_ns = blood_ora_unix_now_ns();
    }
    uint64_t t0 = blood_ora_now_ns();
    int rc = dpiStmt_fetch(wrap->dpi_stmt, &found, &buf_row_index);
    wrap->fetch_ns += blood_ora_now_ns() - t0;
    if (rc < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        wrap->fetch_failed = 1;
        wrap->fetch_ora_code = g_last_ora_code;
        return -1;
    }
    if (found) {
        wrap->fetch_rows++;
    }
    *out_found = found ? 1 : 0;
    if (out_err_len) {
        *out_err_len = 0;
    }
    return 0;
}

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
) {
    if (stmt == 0) {
        *out_calls = 0;
        return;
    }
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    *out_calls = wrap->fetch_calls;
    *out_rows = wrap->fetch_rows;
    *out_duration_ns = wrap->fetch_ns;
    *out_started_unix_ns = wrap->fetch_started_unix_ns;
    *out_failed = wrap->fetch_failed;
    *out_ora_code = wrap->fetch_ora_code;
    *out_has_label = wrap->has_exec_label;
    *out_label_len = (uint64_t)wrap->exec_label_len;
}

void blood_ora_stmt_begin_execution(uint64_t stmt, const uint8_t *label, size_t label_len) {
    if (stmt == 0) {
        return;
    }
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    wrap->fetch_calls = 0;
    wrap->fetch_rows = 0;
    wrap->fetch_ns = 0;
    wrap->fetch_started_unix_ns = 0;
    wrap->fetch_failed = 0;
    wrap->fetch_ora_code = 0;
    free(wrap->exec_label);
    wrap->exec_label = label_len > 0 ? dup_cstr(label, label_len) : NULL;
    wrap->exec_label_len = wrap->exec_label ? label_len : 0;
    wrap->has_exec_label = 1;
}

void blood_ora_stmt_execution_label(
    uint64_t stmt, uint8_t *buf, size_t buf_len, uint64_t *out_len
) {
    if (stmt == 0) {
        *out_len = 0;
        return;
    }
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    write_bytes_out(wrap->exec_label, wrap->exec_label_len, buf, buf_len, out_len);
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
        if (out_len) *out_len = 0;
        if (out_err_len) *out_err_len = 0;
        return 0;
    }
    *out_is_null = 0;

    char tmp[128];
    int32_t status = 0;
    switch (native_type) {
        case DPI_NATIVE_TYPE_BYTES:
            status = write_bytes_exact_or_resize(data->value.asBytes.ptr,
                                                 data->value.asBytes.length,
                                                 val_buf, val_buf_len, out_len);
            break;
        case DPI_NATIVE_TYPE_INT64: {
            int n = snprintf(tmp, sizeof(tmp), "%lld", (long long)data->value.asInt64);
            status = write_bytes_exact_or_resize(tmp, n > 0 ? (size_t)n : 0,
                                                 val_buf, val_buf_len, out_len);
            break;
        }
        case DPI_NATIVE_TYPE_UINT64: {
            int n = snprintf(tmp, sizeof(tmp), "%llu", (unsigned long long)data->value.asUint64);
            status = write_bytes_exact_or_resize(tmp, n > 0 ? (size_t)n : 0,
                                                 val_buf, val_buf_len, out_len);
            break;
        }
        case DPI_NATIVE_TYPE_DOUBLE: {
            int n = snprintf(tmp, sizeof(tmp), "%.15g", data->value.asDouble);
            status = write_bytes_exact_or_resize(tmp, n > 0 ? (size_t)n : 0,
                                                 val_buf, val_buf_len, out_len);
            break;
        }
        case DPI_NATIVE_TYPE_FLOAT: {
            int n = snprintf(tmp, sizeof(tmp), "%.7g", data->value.asFloat);
            status = write_bytes_exact_or_resize(tmp, n > 0 ? (size_t)n : 0,
                                                 val_buf, val_buf_len, out_len);
            break;
        }
        case DPI_NATIVE_TYPE_BOOLEAN: {
            const char *s = data->value.asBoolean ? "true" : "false";
            status = write_bytes_exact_or_resize(s, strlen(s), val_buf, val_buf_len, out_len);
            break;
        }
        case DPI_NATIVE_TYPE_TIMESTAMP: {
            int n = format_timestamp_iso(&data->value.asTimestamp, tmp, sizeof(tmp));
            status = write_bytes_exact_or_resize(tmp, n > 0 ? (size_t)n : 0,
                                                 val_buf, val_buf_len, out_len);
            break;
        }
        case DPI_NATIVE_TYPE_INTERVAL_DS: {
            int n = format_interval_ds(&data->value.asIntervalDS, tmp, sizeof(tmp));
            status = write_bytes_exact_or_resize(tmp, n > 0 ? (size_t)n : 0,
                                                 val_buf, val_buf_len, out_len);
            break;
        }
        case DPI_NATIVE_TYPE_ROWID: {
            const char *rid_str = NULL;
            uint32_t rid_len = 0;
            if (dpiRowid_getStringValue(data->value.asRowid, &rid_str, &rid_len) < 0) {
                write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
                return -1;
            }
            status = write_bytes_exact_or_resize(rid_str, rid_len, val_buf, val_buf_len, out_len);
            break;
        }
        case DPI_NATIVE_TYPE_LOB:
            return read_lob_to_buf(wrap, data->value.asLOB, 0, val_buf, val_buf_len,
                                   out_len, err_buf, err_buf_len, out_err_len);
        default: {
            int n = snprintf(tmp, sizeof(tmp), "<native_type:%u>", (unsigned)native_type);
            status = write_bytes_exact_or_resize(tmp, n > 0 ? (size_t)n : 0,
                                                 val_buf, val_buf_len, out_len);
            break;
        }
    }
    if (out_err_len) {
        *out_err_len = 0;
    }
    return status;
}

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
) {
    if (stmt == 0 || !out_is_null) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid NULL argument to stmt_get_bytes");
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
        if (out_len) *out_len = 0;
        if (out_err_len) *out_err_len = 0;
        return 0;
    }
    *out_is_null = 0;
    if (native_type == DPI_NATIVE_TYPE_BYTES) {
        int32_t st = write_bytes_exact_or_resize(data->value.asBytes.ptr,
                                                 data->value.asBytes.length,
                                                 val_buf, val_buf_len, out_len);
        if (out_err_len) *out_err_len = 0;
        return st;
    }
    if (native_type == DPI_NATIVE_TYPE_LOB) {
        return read_lob_to_buf(wrap, data->value.asLOB, 1, val_buf, val_buf_len,
                               out_len, err_buf, err_buf_len, out_err_len);
    }
    write_err_msg(err_buf, err_buf_len, out_err_len, "column value cannot be converted to bytes");
    return -1;
}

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
) {
    if (stmt == 0 || !out_is_null) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid NULL argument to stmt_get_timestamp");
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
        if (out_err_len) *out_err_len = 0;
        return 0;
    }
    if (native_type != DPI_NATIVE_TYPE_TIMESTAMP) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "column value is not a timestamp");
        return -1;
    }
    *out_is_null = 0;
    const dpiTimestamp *ts = &data->value.asTimestamp;
    if (out_year) *out_year = ts->year;
    if (out_month) *out_month = ts->month;
    if (out_day) *out_day = ts->day;
    if (out_hour) *out_hour = ts->hour;
    if (out_minute) *out_minute = ts->minute;
    if (out_second) *out_second = ts->second;
    if (out_fsecond) *out_fsecond = ts->fsecond;
    if (out_tz_hour) *out_tz_hour = ts->tzHourOffset;
    if (out_tz_minute) *out_tz_minute = ts->tzMinuteOffset;
    if (out_err_len) *out_err_len = 0;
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
        if (data->value.asUint64 > (uint64_t)INT64_MAX) {
            write_err_msg(err_buf, err_buf_len, out_err_len, "integer overflow converting u64 to i64");
            return -1;
        }
        *out_val = (int64_t)data->value.asUint64;
    } else if (native_type == DPI_NATIVE_TYPE_DOUBLE) {
        double d = data->value.asDouble;
        if (!isfinite(d)) {
            write_err_msg(err_buf, err_buf_len, out_err_len, "column value is not a finite integer");
            return -1;
        }
        if (trunc(d) != d) {
            write_err_msg(err_buf, err_buf_len, out_err_len, "column value has fractional part and cannot be converted to i64");
            return -1;
        }
        if (d < -9223372036854775808.0 || d >= 9223372036854775808.0) {
            write_err_msg(err_buf, err_buf_len, out_err_len, "column value overflows i64");
            return -1;
        }
        *out_val = (int64_t)d;
    } else if (native_type == DPI_NATIVE_TYPE_BYTES && data->value.asBytes.ptr) {
        char buf[64];
        size_t n = data->value.asBytes.length;
        if (n >= sizeof(buf)) {
            write_err_msg(err_buf, err_buf_len, out_err_len, "column value too long for i64");
            return -1;
        }
        memcpy(buf, data->value.asBytes.ptr, n);
        buf[n] = '\0';
        const char *p = buf;
        while (*p && isspace((unsigned char)*p)) p++;
        errno = 0;
        char *end = NULL;
        long long v = strtoll(p, &end, 10);
        while (*end && isspace((unsigned char)*end)) end++;
        if (end == p || *end != '\0' || errno == ERANGE) {
            write_err_msg(err_buf, err_buf_len, out_err_len, "column value cannot be converted to i64");
            return -1;
        }
        *out_val = (int64_t)v;
    } else {
        write_err_msg(err_buf, err_buf_len, out_err_len, "column value cannot be converted to i64");
        return -1;
    }
    if (out_err_len) {
        *out_err_len = 0;
    }
    return 0;
}

typedef enum { I64_OK, I64_NOT_A_NUMBER, I64_OVERFLOW } i64_parse_t;

/* Parses "[-+]digits[.digits]" and keeps the integer part. */
static i64_parse_t parse_i64_trunc(const char *p, size_t len, int64_t *out) {
    const char *end = p + len;
    while (p < end && isspace((unsigned char)*p)) p++;
    while (end > p && isspace((unsigned char)end[-1])) end--;
    int negative = 0;
    if (p < end && (*p == '-' || *p == '+')) {
        negative = *p++ == '-';
    }
    uint64_t limit = negative ? (uint64_t)INT64_MAX + 1 : (uint64_t)INT64_MAX;
    uint64_t magnitude = 0;
    int digits = 0;
    int overflow = 0;
    for (; p < end && isdigit((unsigned char)*p); p++, digits++) {
        uint64_t digit = (uint64_t)(*p - '0');
        if (magnitude > (limit - digit) / 10) {
            overflow = 1;
        } else {
            magnitude = magnitude * 10 + digit;
        }
    }
    if (p < end && *p == '.') {
        for (p++; p < end && isdigit((unsigned char)*p); p++) digits++;
    }
    if (p != end || digits == 0) return I64_NOT_A_NUMBER;
    if (overflow) return I64_OVERFLOW;
    if (!negative) {
        *out = (int64_t)magnitude;
    } else {
        *out = magnitude == limit ? INT64_MIN : -(int64_t)magnitude;
    }
    return I64_OK;
}

int32_t blood_ora_stmt_get_i64_trunc(
    uint64_t stmt,
    uint32_t col_pos,
    int32_t *out_is_null,
    int64_t *out_val,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    if (stmt == 0 || !out_is_null || !out_val) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid NULL argument to stmt_get_i64_trunc");
        return -1;
    }
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    dpiNativeTypeNum native_type;
    dpiData *data = NULL;
    if (dpiStmt_getQueryValue(wrap->dpi_stmt, col_pos, &native_type, &data) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    /* A fractional NUMBER was already rounded to double, so read the original. */
    const void *number = !data->isNull && native_type == DPI_NATIVE_TYPE_DOUBLE
                             ? blood_ora_odpi_raw_number(wrap->dpi_stmt, col_pos)
                             : NULL;
    if (number || (!data->isNull && native_type == DPI_NATIVE_TYPE_BYTES && data->value.asBytes.ptr)) {
        char number_text[BLOOD_ORA_NUMBER_TEXT_CAP];
        const char *text = number ? number_text : data->value.asBytes.ptr;
        size_t len = number ? blood_ora_odpi_number_text(number, number_text) : data->value.asBytes.length;
        i64_parse_t parsed = parse_i64_trunc(text, len, out_val);
        if (parsed != I64_OK) {
            write_err_msg(err_buf, err_buf_len, out_err_len,
                          parsed == I64_OVERFLOW ? "column value overflows i64"
                                                 : "column value cannot be converted to i64");
            return -1;
        }
        *out_is_null = 0;
    } else if (!data->isNull && (native_type == DPI_NATIVE_TYPE_DOUBLE || native_type == DPI_NATIVE_TYPE_FLOAT)) {
        double d = native_type == DPI_NATIVE_TYPE_DOUBLE ? data->value.asDouble
                                                         : (double)data->value.asFloat;
        if (!isfinite(d)) {
            write_err_msg(err_buf, err_buf_len, out_err_len, "column value is not a finite number");
            return -1;
        }
        d = trunc(d);
        if (d < -9223372036854775808.0 || d >= 9223372036854775808.0) {
            write_err_msg(err_buf, err_buf_len, out_err_len, "column value overflows i64");
            return -1;
        }
        *out_is_null = 0;
        *out_val = (int64_t)d;
    } else {
        /* NULL and integers have no fraction to drop. */
        return blood_ora_stmt_get_i64(stmt, col_pos, out_is_null, out_val,
                                      err_buf, err_buf_len, out_err_len);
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
    free(wrap->exec_label);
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

uint64_t blood_ora_unix_now_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) {
        return 0;
    }
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

/* ---- Variables (OUT / IN OUT / RETURNING INTO / SYS_REFCURSOR) ---- */

typedef struct {
    blood_ora_conn_t *conn;
    dpiVar *dpi_var;
    dpiData *dpi_data;
    dpiOracleTypeNum oracle_type;
    dpiNativeTypeNum native_type;
} blood_ora_var_t;

static dpiData *var_active_data(blood_ora_var_t *v) {
    uint32_t num_ret = 0;
    dpiData *ret_data = NULL;
    if (dpiVar_getReturnedData(v->dpi_var, 0, &num_ret, &ret_data) == 0 &&
        num_ret > 0 && ret_data != NULL) {
        return &ret_data[0];
    }
    return &v->dpi_data[0];
}

static int32_t var_create_impl(
    uint64_t conn, dpiOracleTypeNum ora_type, dpiNativeTypeNum native_type,
    uint32_t size, int size_is_bytes, uint64_t *out_var,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (conn == 0 || !out_var) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid NULL argument to var_new");
        return -1;
    }
    *out_var = 0;
    blood_ora_conn_t *cwrap = (blood_ora_conn_t *)(uintptr_t)conn;
    dpiVar *dpi_var = NULL;
    dpiData *dpi_data = NULL;
    if (dpiConn_newVar(cwrap->dpi_conn, ora_type, native_type, 1, size,
                       size_is_bytes, 0, NULL, &dpi_var, &dpi_data) < 0) {
        write_dpi_error(cwrap->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    blood_ora_var_t *wrap = (blood_ora_var_t *)calloc(1, sizeof(blood_ora_var_t));
    if (!wrap) {
        dpiVar_release(dpi_var);
        write_err_msg(err_buf, err_buf_len, out_err_len, "out of memory allocating var");
        return -1;
    }
    wrap->conn = cwrap;
    wrap->dpi_var = dpi_var;
    wrap->dpi_data = dpi_data;
    wrap->oracle_type = ora_type;
    wrap->native_type = native_type;
    *out_var = (uint64_t)(uintptr_t)wrap;
    if (out_err_len) *out_err_len = 0;
    return 0;
}

int32_t blood_ora_var_new_i64(
    uint64_t conn, uint64_t *out_var,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    return var_create_impl(conn, DPI_ORACLE_TYPE_NUMBER, DPI_NATIVE_TYPE_INT64,
                           0, 0, out_var, err_buf, err_buf_len, out_err_len);
}

int32_t blood_ora_var_new_f64(
    uint64_t conn, uint64_t *out_var,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    return var_create_impl(conn, DPI_ORACLE_TYPE_NUMBER, DPI_NATIVE_TYPE_DOUBLE,
                           0, 0, out_var, err_buf, err_buf_len, out_err_len);
}

int32_t blood_ora_var_new_str(
    uint64_t conn, uint32_t max_bytes, uint64_t *out_var,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    uint32_t sz = max_bytes > 0 ? max_bytes : 256u;
    return var_create_impl(conn, DPI_ORACLE_TYPE_VARCHAR, DPI_NATIVE_TYPE_BYTES,
                           sz, 1, out_var, err_buf, err_buf_len, out_err_len);
}

int32_t blood_ora_var_new_cursor(
    uint64_t conn, uint64_t *out_var,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    return var_create_impl(conn, DPI_ORACLE_TYPE_STMT, DPI_NATIVE_TYPE_STMT,
                           0, 0, out_var, err_buf, err_buf_len, out_err_len);
}

int32_t blood_ora_var_new_bytes(
    uint64_t conn, uint32_t max_bytes, uint64_t *out_var,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    uint32_t sz = max_bytes > 0 ? max_bytes : 256u;
    return var_create_impl(conn, DPI_ORACLE_TYPE_RAW, DPI_NATIVE_TYPE_BYTES,
                           sz, 1, out_var, err_buf, err_buf_len, out_err_len);
}

int32_t blood_ora_var_new_timestamp(
    uint64_t conn, int32_t with_tz, uint64_t *out_var,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    dpiOracleTypeNum ora_type = with_tz ? DPI_ORACLE_TYPE_TIMESTAMP_TZ : DPI_ORACLE_TYPE_TIMESTAMP;
    return var_create_impl(conn, ora_type, DPI_NATIVE_TYPE_TIMESTAMP,
                           0, 0, out_var, err_buf, err_buf_len, out_err_len);
}

int32_t blood_ora_var_set_bytes(
    uint64_t var, const uint8_t *val, size_t val_len,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    return blood_ora_var_set_str(var, val, val_len, err_buf, err_buf_len, out_err_len);
}

int32_t blood_ora_var_get_bytes(
    uint64_t var, int32_t *out_is_null,
    uint8_t *val_buf, size_t val_buf_len, uint64_t *out_len,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    return blood_ora_var_get_str(var, out_is_null, val_buf, val_buf_len, out_len,
                                 err_buf, err_buf_len, out_err_len);
}

int32_t blood_ora_var_set_timestamp(
    uint64_t var,
    int16_t year, uint8_t month, uint8_t day,
    uint8_t hour, uint8_t minute, uint8_t second,
    uint32_t fsecond, int8_t tz_hour, int8_t tz_minute,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (var == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "var is NULL");
        return -1;
    }
    blood_ora_var_t *wrap = (blood_ora_var_t *)(uintptr_t)var;
    dpiData *d = &wrap->dpi_data[0];
    d->isNull = 0;
    d->value.asTimestamp.year = year;
    d->value.asTimestamp.month = month;
    d->value.asTimestamp.day = day;
    d->value.asTimestamp.hour = hour;
    d->value.asTimestamp.minute = minute;
    d->value.asTimestamp.second = second;
    d->value.asTimestamp.fsecond = fsecond;
    d->value.asTimestamp.tzHourOffset = tz_hour;
    d->value.asTimestamp.tzMinuteOffset = tz_minute;
    if (out_err_len) *out_err_len = 0;
    return 0;
}

int32_t blood_ora_var_get_timestamp(
    uint64_t var, int32_t *out_is_null,
    int16_t *out_year, uint8_t *out_month, uint8_t *out_day,
    uint8_t *out_hour, uint8_t *out_minute, uint8_t *out_second,
    uint32_t *out_fsecond, int8_t *out_tz_hour, int8_t *out_tz_minute,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (var == 0 || !out_is_null) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid argument to var_get_timestamp");
        return -1;
    }
    blood_ora_var_t *wrap = (blood_ora_var_t *)(uintptr_t)var;
    dpiData *d = var_active_data(wrap);
    if (d->isNull) {
        *out_is_null = 1;
        if (out_err_len) *out_err_len = 0;
        return 0;
    }
    *out_is_null = 0;
    const dpiTimestamp *ts = &d->value.asTimestamp;
    if (out_year) *out_year = ts->year;
    if (out_month) *out_month = ts->month;
    if (out_day) *out_day = ts->day;
    if (out_hour) *out_hour = ts->hour;
    if (out_minute) *out_minute = ts->minute;
    if (out_second) *out_second = ts->second;
    if (out_fsecond) *out_fsecond = ts->fsecond;
    if (out_tz_hour) *out_tz_hour = ts->tzHourOffset;
    if (out_tz_minute) *out_tz_minute = ts->tzMinuteOffset;
    if (out_err_len) *out_err_len = 0;
    return 0;
}

int32_t blood_ora_var_set_i64(
    uint64_t var, int64_t val,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (var == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "var is NULL");
        return -1;
    }
    blood_ora_var_t *wrap = (blood_ora_var_t *)(uintptr_t)var;
    wrap->dpi_data[0].isNull = 0;
    wrap->dpi_data[0].value.asInt64 = val;
    if (out_err_len) *out_err_len = 0;
    return 0;
}

int32_t blood_ora_var_set_f64(
    uint64_t var, double val,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (var == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "var is NULL");
        return -1;
    }
    blood_ora_var_t *wrap = (blood_ora_var_t *)(uintptr_t)var;
    wrap->dpi_data[0].isNull = 0;
    wrap->dpi_data[0].value.asDouble = val;
    if (out_err_len) *out_err_len = 0;
    return 0;
}

int32_t blood_ora_var_set_str(
    uint64_t var, const uint8_t *val, size_t val_len,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (var == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "var is NULL");
        return -1;
    }
    blood_ora_var_t *wrap = (blood_ora_var_t *)(uintptr_t)var;
    const char *ptr = (val_len > 0 && val) ? (const char *)val : "";
    if (dpiVar_setFromBytes(wrap->dpi_var, 0, ptr, (uint32_t)val_len) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (out_err_len) *out_err_len = 0;
    return 0;
}

int32_t blood_ora_var_set_null(
    uint64_t var,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (var == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "var is NULL");
        return -1;
    }
    blood_ora_var_t *wrap = (blood_ora_var_t *)(uintptr_t)var;
    wrap->dpi_data[0].isNull = 1;
    if (out_err_len) *out_err_len = 0;
    return 0;
}

int32_t blood_ora_stmt_bind_var(
    uint64_t stmt, uint32_t pos, uint64_t var,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (stmt == 0 || var == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "stmt or var is NULL");
        return -1;
    }
    blood_ora_stmt_t *swrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    blood_ora_var_t *vwrap = (blood_ora_var_t *)(uintptr_t)var;
    if (dpiStmt_bindByPos(swrap->dpi_stmt, pos, vwrap->dpi_var) < 0) {
        write_dpi_error(swrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (out_err_len) *out_err_len = 0;
    return 0;
}

int32_t blood_ora_stmt_bind_var_by_name(
    uint64_t stmt, const uint8_t *name, size_t name_len, uint64_t var,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (stmt == 0 || var == 0 || !name) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid argument to bind_var_by_name");
        return -1;
    }
    normalize_bind_name(&name, &name_len);
    blood_ora_stmt_t *swrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    blood_ora_var_t *vwrap = (blood_ora_var_t *)(uintptr_t)var;
    if (dpiStmt_bindByName(swrap->dpi_stmt, (const char *)name, (uint32_t)name_len, vwrap->dpi_var) < 0) {
        write_dpi_error(swrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (out_err_len) *out_err_len = 0;
    return 0;
}

int32_t blood_ora_var_get_i64(
    uint64_t var, int32_t *out_is_null, int64_t *out_val,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (var == 0 || !out_is_null || !out_val) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid argument to var_get_i64");
        return -1;
    }
    blood_ora_var_t *wrap = (blood_ora_var_t *)(uintptr_t)var;
    dpiData *d = var_active_data(wrap);
    if (d->isNull) {
        *out_is_null = 1;
        *out_val = 0;
    } else {
        *out_is_null = 0;
        *out_val = d->value.asInt64;
    }
    if (out_err_len) *out_err_len = 0;
    return 0;
}

int32_t blood_ora_var_get_f64(
    uint64_t var, int32_t *out_is_null, double *out_val,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (var == 0 || !out_is_null || !out_val) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid argument to var_get_f64");
        return -1;
    }
    blood_ora_var_t *wrap = (blood_ora_var_t *)(uintptr_t)var;
    dpiData *d = var_active_data(wrap);
    if (d->isNull) {
        *out_is_null = 1;
        *out_val = 0.0;
    } else {
        *out_is_null = 0;
        *out_val = d->value.asDouble;
    }
    if (out_err_len) *out_err_len = 0;
    return 0;
}

int32_t blood_ora_var_get_str(
    uint64_t var, int32_t *out_is_null,
    uint8_t *val_buf, size_t val_buf_len, uint64_t *out_len,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (var == 0 || !out_is_null) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid argument to var_get_str");
        return -1;
    }
    blood_ora_var_t *wrap = (blood_ora_var_t *)(uintptr_t)var;
    dpiData *d = var_active_data(wrap);
    if (d->isNull) {
        *out_is_null = 1;
        if (out_len) *out_len = 0;
        if (out_err_len) *out_err_len = 0;
        return 0;
    }
    *out_is_null = 0;
    int32_t st = write_bytes_exact_or_resize(d->value.asBytes.ptr, d->value.asBytes.length,
                                             val_buf, val_buf_len, out_len);
    if (out_err_len) *out_err_len = 0;
    return st;
}

int32_t blood_ora_var_get_cursor(
    uint64_t var, int32_t *out_is_null, uint64_t *out_stmt,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (var == 0 || !out_is_null || !out_stmt) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid argument to var_get_cursor");
        return -1;
    }
    *out_stmt = 0;
    blood_ora_var_t *wrap = (blood_ora_var_t *)(uintptr_t)var;
    dpiData *d = var_active_data(wrap);
    if (d->isNull || !d->value.asStmt) {
        *out_is_null = 1;
        if (out_err_len) *out_err_len = 0;
        return 0;
    }
    if (dpiStmt_addRef(d->value.asStmt) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    blood_ora_stmt_t *swrap = (blood_ora_stmt_t *)calloc(1, sizeof(blood_ora_stmt_t));
    if (!swrap) {
        dpiStmt_release(d->value.asStmt);
        write_err_msg(err_buf, err_buf_len, out_err_len, "out of memory allocating cursor stmt");
        return -1;
    }
    swrap->conn = wrap->conn;
    swrap->dpi_stmt = d->value.asStmt;
    *out_is_null = 0;
    *out_stmt = (uint64_t)(uintptr_t)swrap;
    if (out_err_len) *out_err_len = 0;
    return 0;
}

void blood_ora_var_close(uint64_t var) {
    if (var == 0) {
        return;
    }
    blood_ora_var_t *wrap = (blood_ora_var_t *)(uintptr_t)var;
    if (wrap->dpi_var) {
        dpiVar_release(wrap->dpi_var);
        wrap->dpi_var = NULL;
    }
    free(wrap);
}

/* ---- Advanced executeMany (batch errors + row counts) ---- */

int32_t blood_ora_stmt_execute_many_ext(
    uint64_t stmt, uint32_t num_iters, uint32_t mode_flags,
    uint64_t *out_rows_affected, uint32_t *out_row_counts_len, uint32_t *out_error_count,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (stmt == 0) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "stmt is NULL");
        return -1;
    }
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    if (dpiStmt_executeMany(wrap->dpi_stmt, mode_flags, num_iters) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (out_rows_affected) {
        uint64_t rc = 0;
        if (dpiStmt_getRowCount(wrap->dpi_stmt, &rc) < 0) {
            write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
            return -1;
        }
        *out_rows_affected = rc;
    }
    if (out_row_counts_len) {
        uint32_t n = 0;
        uint64_t *ptr = NULL;
        if ((mode_flags & DPI_MODE_EXEC_ARRAY_DML_ROWCOUNTS) != 0) {
            if (dpiStmt_getRowCounts(wrap->dpi_stmt, &n, &ptr) < 0) {
                write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
                return -1;
            }
        }
        *out_row_counts_len = n;
    }
    if (out_error_count) {
        uint32_t ec = 0;
        if ((mode_flags & DPI_MODE_EXEC_BATCH_ERRORS) != 0) {
            if (dpiStmt_getBatchErrorCount(wrap->dpi_stmt, &ec) < 0) {
                write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
                return -1;
            }
        }
        *out_error_count = ec;
    }
    if (out_err_len) *out_err_len = 0;
    return 0;
}

int32_t blood_ora_stmt_get_batch_row_counts(
    uint64_t stmt, uint64_t *out_counts, size_t out_counts_cap, uint64_t *out_len,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (stmt == 0 || !out_len) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid argument to get_batch_row_counts");
        return -1;
    }
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    uint32_t n = 0;
    uint64_t *counts = NULL;
    if (dpiStmt_getRowCounts(wrap->dpi_stmt, &n, &counts) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    size_t to_copy = (size_t)n < out_counts_cap ? (size_t)n : out_counts_cap;
    if (to_copy > 0 && out_counts && counts) {
        memcpy(out_counts, counts, to_copy * sizeof(uint64_t));
    }
    *out_len = (uint64_t)to_copy;
    if (out_err_len) *out_err_len = 0;
    return 0;
}

int32_t blood_ora_stmt_get_batch_error(
    uint64_t stmt, uint32_t idx, uint32_t *out_offset, int32_t *out_ora_code,
    uint8_t *msg_buf, size_t msg_buf_len, uint64_t *out_msg_len,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (stmt == 0 || !out_offset || !out_ora_code) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid argument to get_batch_error");
        return -1;
    }
    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    uint32_t count = 0;
    if (dpiStmt_getBatchErrorCount(wrap->dpi_stmt, &count) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (idx >= count) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "batch error index out of range");
        return -1;
    }
    dpiErrorInfo *errs = (dpiErrorInfo *)calloc(count, sizeof(dpiErrorInfo));
    if (!errs) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "out of memory allocating batch errors");
        return -1;
    }
    if (dpiStmt_getBatchErrors(wrap->dpi_stmt, count, errs) < 0) {
        free(errs);
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    *out_offset = errs[idx].offset;
    *out_ora_code = errs[idx].code;
    write_bytes_out(errs[idx].message, errs[idx].messageLength, msg_buf, msg_buf_len, out_msg_len);
    free(errs);
    if (out_err_len) *out_err_len = 0;
    return 0;
}

/* ---- Oracle Collection Object Binds ---- */

static int32_t conn_get_cached_object_type(
    blood_ora_conn_t *conn,
    const uint8_t *name,
    size_t name_len,
    dpiObjectType **out_type,
    uint8_t *err_buf,
    size_t err_buf_len,
    uint64_t *out_err_len
) {
    for (size_t i = 0; i < conn->obj_types_len; i++) {
        if (conn->obj_types[i].name_len == name_len &&
            memcmp(conn->obj_types[i].name, name, name_len) == 0) {
            *out_type = conn->obj_types[i].obj_type;
            return 0;
        }
    }
    dpiObjectType *obj_type = NULL;
    if (dpiConn_getObjectType(conn->dpi_conn, (const char *)name,
                              (uint32_t)name_len, &obj_type) < 0) {
        write_dpi_error(conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    if (conn->obj_types_len == conn->obj_types_cap) {
        size_t new_cap = conn->obj_types_cap == 0 ? 8 : conn->obj_types_cap * 2;
        blood_ora_obj_type_entry_t *grown = (blood_ora_obj_type_entry_t *)realloc(
            conn->obj_types, new_cap * sizeof(blood_ora_obj_type_entry_t));
        if (!grown) {
            dpiObjectType_release(obj_type);
            write_err_msg(err_buf, err_buf_len, out_err_len, "out of memory growing object type cache");
            return -1;
        }
        conn->obj_types = grown;
        conn->obj_types_cap = new_cap;
    }
    char *name_copy = dup_cstr(name, name_len);
    if (!name_copy) {
        dpiObjectType_release(obj_type);
        write_err_msg(err_buf, err_buf_len, out_err_len, "out of memory copying object type name");
        return -1;
    }
    conn->obj_types[conn->obj_types_len].name = name_copy;
    conn->obj_types[conn->obj_types_len].name_len = name_len;
    conn->obj_types[conn->obj_types_len].obj_type = obj_type;
    conn->obj_types_len++;
    *out_type = obj_type;
    return 0;
}

static int32_t bind_i64_collection_impl(
    uint64_t stmt, uint32_t pos, const uint8_t *name, size_t name_len,
    const uint8_t *type_name, size_t type_name_len,
    const int64_t *vals, size_t count,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (stmt == 0 || !type_name || (count > 0 && !vals)) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid argument to bind_i64_collection");
        return -1;
    }
    int use_name = (name != NULL);
    if (use_name) normalize_bind_name(&name, &name_len);

    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    dpiObjectType *obj_type = NULL;
    if (conn_get_cached_object_type(wrap->conn, type_name, type_name_len,
                                    &obj_type, err_buf, err_buf_len, out_err_len) < 0) {
        return -1;
    }
    dpiObject *obj = NULL;
    if (dpiObjectType_createObject(obj_type, &obj) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    for (size_t i = 0; i < count; i++) {
        dpiData d;
        d.isNull = 0;
        d.value.asInt64 = vals[i];
        if (dpiObject_appendElement(obj, DPI_NATIVE_TYPE_INT64, &d) < 0) {
            write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
            dpiObject_release(obj);
            return -1;
        }
    }
    dpiVar *var = NULL;
    dpiData *vdata = NULL;
    if (dpiConn_newVar(wrap->conn->dpi_conn, DPI_ORACLE_TYPE_OBJECT, DPI_NATIVE_TYPE_OBJECT,
                       1, 0, 0, 0, obj_type, &var, &vdata) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        dpiObject_release(obj);
        return -1;
    }
    int rc = dpiVar_setFromObject(var, 0, obj);
    if (rc == 0) {
        rc = use_name
            ? dpiStmt_bindByName(wrap->dpi_stmt, (const char *)name, (uint32_t)name_len, var)
            : dpiStmt_bindByPos(wrap->dpi_stmt, pos, var);
    }
    if (rc < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
    } else if (out_err_len) {
        *out_err_len = 0;
    }
    dpiVar_release(var);
    dpiObject_release(obj);
    return rc < 0 ? -1 : 0;
}

int32_t blood_ora_stmt_bind_i64_collection(
    uint64_t stmt, uint32_t pos,
    const uint8_t *type_name, size_t type_name_len,
    const int64_t *vals, size_t count,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    return bind_i64_collection_impl(stmt, pos, NULL, 0, type_name, type_name_len,
                                    vals, count, err_buf, err_buf_len, out_err_len);
}

int32_t blood_ora_stmt_bind_i64_collection_by_name(
    uint64_t stmt, const uint8_t *name, size_t name_len,
    const uint8_t *type_name, size_t type_name_len,
    const int64_t *vals, size_t count,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (!name) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "name is NULL");
        return -1;
    }
    return bind_i64_collection_impl(stmt, 0, name, name_len, type_name, type_name_len,
                                    vals, count, err_buf, err_buf_len, out_err_len);
}

static int32_t bind_str_collection_impl(
    uint64_t stmt, uint32_t pos, const uint8_t *name, size_t name_len,
    const uint8_t *type_name, size_t type_name_len,
    const uint8_t *flat_bytes, size_t flat_len,
    const uint32_t *offsets, size_t offsets_len,
    const uint32_t *lengths, size_t lengths_len,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (stmt == 0 || !type_name || offsets_len != lengths_len) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "invalid argument to bind_str_collection");
        return -1;
    }
    size_t count = offsets_len;
    if (count > 0 && (!offsets || !lengths)) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "offsets or lengths is NULL");
        return -1;
    }
    int use_name = (name != NULL);
    if (use_name) normalize_bind_name(&name, &name_len);

    blood_ora_stmt_t *wrap = (blood_ora_stmt_t *)(uintptr_t)stmt;
    dpiObjectType *obj_type = NULL;
    if (conn_get_cached_object_type(wrap->conn, type_name, type_name_len,
                                    &obj_type, err_buf, err_buf_len, out_err_len) < 0) {
        return -1;
    }
    dpiObject *obj = NULL;
    if (dpiObjectType_createObject(obj_type, &obj) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        return -1;
    }
    for (size_t i = 0; i < count; i++) {
        uint32_t off = offsets[i];
        uint32_t len = lengths[i];
        if ((size_t)off + (size_t)len > flat_len) {
            dpiObject_release(obj);
            write_err_msg(err_buf, err_buf_len, out_err_len, "str_collection slice out of bounds");
            return -1;
        }
        dpiData d;
        d.isNull = 0;
        d.value.asBytes.ptr = (char *)((len > 0 && flat_bytes) ? (flat_bytes + off) : (const uint8_t *)"");
        d.value.asBytes.length = len;
        d.value.asBytes.encoding = "UTF-8";
        if (dpiObject_appendElement(obj, DPI_NATIVE_TYPE_BYTES, &d) < 0) {
            write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
            dpiObject_release(obj);
            return -1;
        }
    }
    dpiVar *var = NULL;
    dpiData *vdata = NULL;
    if (dpiConn_newVar(wrap->conn->dpi_conn, DPI_ORACLE_TYPE_OBJECT, DPI_NATIVE_TYPE_OBJECT,
                       1, 0, 0, 0, obj_type, &var, &vdata) < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
        dpiObject_release(obj);
        return -1;
    }
    int rc = dpiVar_setFromObject(var, 0, obj);
    if (rc == 0) {
        rc = use_name
            ? dpiStmt_bindByName(wrap->dpi_stmt, (const char *)name, (uint32_t)name_len, var)
            : dpiStmt_bindByPos(wrap->dpi_stmt, pos, var);
    }
    if (rc < 0) {
        write_dpi_error(wrap->conn->ctx->dpi_ctx, err_buf, err_buf_len, out_err_len);
    } else if (out_err_len) {
        *out_err_len = 0;
    }
    dpiVar_release(var);
    dpiObject_release(obj);
    return rc < 0 ? -1 : 0;
}

int32_t blood_ora_stmt_bind_str_collection(
    uint64_t stmt, uint32_t pos,
    const uint8_t *type_name, size_t type_name_len,
    const uint8_t *flat_bytes, size_t flat_len,
    const uint32_t *offsets, size_t offsets_len,
    const uint32_t *lengths, size_t lengths_len,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    return bind_str_collection_impl(stmt, pos, NULL, 0, type_name, type_name_len,
                                    flat_bytes, flat_len, offsets, offsets_len,
                                    lengths, lengths_len, err_buf, err_buf_len, out_err_len);
}

int32_t blood_ora_stmt_bind_str_collection_by_name(
    uint64_t stmt, const uint8_t *name, size_t name_len,
    const uint8_t *type_name, size_t type_name_len,
    const uint8_t *flat_bytes, size_t flat_len,
    const uint32_t *offsets, size_t offsets_len,
    const uint32_t *lengths, size_t lengths_len,
    uint8_t *err_buf, size_t err_buf_len, uint64_t *out_err_len
) {
    if (!name) {
        write_err_msg(err_buf, err_buf_len, out_err_len, "name is NULL");
        return -1;
    }
    return bind_str_collection_impl(stmt, 0, name, name_len, type_name, type_name_len,
                                    flat_bytes, flat_len, offsets, offsets_len,
                                    lengths, lengths_len, err_buf, err_buf_len, out_err_len);
}

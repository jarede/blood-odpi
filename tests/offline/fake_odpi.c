/* Offline build of the shim: csrc/blood_oracle.c compiled unmodified, with the
 * ODPI-C calls the tests reach redirected to the fakes below. Everything else
 * links against the vendored ODPI-C.
 *
 * Connecting as user "bad" fails with ORA-01017. Users "lost" and "dpi" connect,
 * then fail to commit or roll back: with ORA-03113, and with a client-side DPI
 * error that has no ORA code.
 *
 * The SQL text scripts the statement:
 *   DML n          n rows affected
 *   ERR code       execute fails with code
 *   ROWS n [code]  n rows of 1..n, then end of cursor (or a failed fetch)
 *   INT v | U64 v | DBL v | FLT v | TXT v | NIL    one row
 *   BIND           one row describing the last DATE/TIMESTAMP bind
 * Every fetch takes at least 0.2 ms. */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "dpi.h"

typedef struct {
    int32_t end_tx_code;
    int end_tx_fails;
} fake_conn_t;

typedef struct {
    char sql[256];
    uint64_t rows;
    uint64_t pos;
    int32_t fetch_code;
    char text[256];
    dpiData data;
} fake_stmt_t;

typedef struct {
    dpiOracleTypeNum type;
    dpiData data;
} fake_var_t;

static int32_t f_code;
static char f_msg[64];
static fake_var_t f_last_bind;
static int f_ctx;

static int f_fail(int32_t code) {
    f_code = code;
    snprintf(f_msg, sizeof(f_msg), code ? "ORA-%05d: fake" : "DPI-1010: fake", code);
    return DPI_FAILURE;
}

static int f_ctx_create(unsigned int major, unsigned int minor, dpiContextCreateParams *p,
                        dpiContext **ctx, dpiErrorInfo *info) {
    (void)major; (void)minor; (void)p; (void)info;
    *ctx = (dpiContext *)&f_ctx;
    return DPI_SUCCESS;
}
static int f_ctx_destroy(dpiContext *c) { (void)c; return DPI_SUCCESS; }
static int f_ctx_common(const dpiContext *c, dpiCommonCreateParams *p) {
    (void)c; memset(p, 0, sizeof(*p)); return DPI_SUCCESS;
}
static int f_ctx_connparams(const dpiContext *c, dpiConnCreateParams *p) {
    (void)c; memset(p, 0, sizeof(*p)); return DPI_SUCCESS;
}
static void f_get_error(const dpiContext *c, dpiErrorInfo *info) {
    (void)c;
    memset(info, 0, sizeof(*info));
    info->code = f_code;
    info->message = f_msg;
    info->messageLength = (uint32_t)strlen(f_msg);
}

static int f_conn_create(const dpiContext *c, const char *user, uint32_t user_len,
                         const char *pw, uint32_t pw_len, const char *cs, uint32_t cs_len,
                         const dpiCommonCreateParams *cp, dpiConnCreateParams *p, dpiConn **out) {
    (void)c; (void)pw; (void)pw_len; (void)cs; (void)cs_len; (void)cp; (void)p;
    if (user_len == 3 && memcmp(user, "bad", 3) == 0) return f_fail(1017);
    fake_conn_t *conn = calloc(1, sizeof(*conn));
    if (user_len == 4 && memcmp(user, "lost", 4) == 0) {
        conn->end_tx_fails = 1;
        conn->end_tx_code = 3113;
    } else if (user_len == 3 && memcmp(user, "dpi", 3) == 0) {
        conn->end_tx_fails = 1;
    }
    *out = (dpiConn *)conn;
    return DPI_SUCCESS;
}
static int f_conn_release(dpiConn *c) { free(c); return DPI_SUCCESS; }
static int f_end_tx(dpiConn *c) {
    fake_conn_t *conn = (fake_conn_t *)c;
    return conn->end_tx_fails ? f_fail(conn->end_tx_code) : DPI_SUCCESS;
}

static int f_prepare(dpiConn *c, int scroll, const char *sql, uint32_t len,
                     const char *tag, uint32_t tag_len, dpiStmt **out) {
    (void)c; (void)scroll; (void)tag; (void)tag_len;
    fake_stmt_t *s = calloc(1, sizeof(*s));
    snprintf(s->sql, sizeof(s->sql), "%.*s", (int)len, sql);
    *out = (dpiStmt *)s;
    return DPI_SUCCESS;
}
static int f_stmt_release(dpiStmt *s) { free(s); return DPI_SUCCESS; }

static int f_execute(dpiStmt *st, dpiExecMode mode, uint32_t *cols) {
    (void)mode;
    fake_stmt_t *s = (fake_stmt_t *)st;
    int code = 0;
    s->pos = 0;
    s->fetch_code = 0;
    *cols = 1;
    if (sscanf(s->sql, "ERR %d", &code) == 1) return f_fail(code);
    if (strncmp(s->sql, "DML ", 4) == 0) {
        s->rows = strtoull(s->sql + 4, NULL, 10);
        *cols = 0;
    } else if (strncmp(s->sql, "ROWS ", 5) == 0) {
        unsigned long long rows = 0;
        sscanf(s->sql, "ROWS %llu %d", &rows, &s->fetch_code);
        s->rows = rows;
    } else {
        s->rows = 1;
    }
    return DPI_SUCCESS;
}
static int f_execute_many(dpiStmt *st, dpiExecMode mode, uint32_t iters) {
    (void)iters;
    uint32_t cols;
    return f_execute(st, mode, &cols);
}
static int f_batch_error_count(dpiStmt *s, uint32_t *n) { (void)s; *n = 0; return DPI_SUCCESS; }
static int f_row_count(dpiStmt *st, uint64_t *n) {
    fake_stmt_t *s = (fake_stmt_t *)st;
    *n = strncmp(s->sql, "DML ", 4) == 0 ? s->rows : s->pos;
    return DPI_SUCCESS;
}
static int f_query_info(dpiStmt *s, uint32_t pos, dpiQueryInfo *info) {
    (void)s; (void)pos;
    memset(info, 0, sizeof(*info));
    info->name = "C1";
    info->nameLength = 2;
    info->typeInfo.oracleTypeNum = DPI_ORACLE_TYPE_NUMBER;
    return DPI_SUCCESS;
}
static int f_fetch(dpiStmt *st, int *found, uint32_t *idx) {
    fake_stmt_t *s = (fake_stmt_t *)st;
    struct timespec pause = {0, 200000};
    nanosleep(&pause, NULL);
    *idx = 0;
    if (s->pos < s->rows) {
        s->pos++;
        *found = 1;
        return DPI_SUCCESS;
    }
    *found = 0;
    return s->fetch_code ? f_fail(s->fetch_code) : DPI_SUCCESS;
}
static int f_query_value(dpiStmt *st, uint32_t col, dpiNativeTypeNum *type, dpiData **out) {
    (void)col;
    fake_stmt_t *s = (fake_stmt_t *)st;
    const char *arg = strlen(s->sql) > 4 ? s->sql + 4 : "";
    *out = &s->data;
    s->data.isNull = 0;
    *type = DPI_NATIVE_TYPE_INT64;
    if (strncmp(s->sql, "ROWS", 4) == 0) {
        s->data.value.asInt64 = (int64_t)s->pos;
    } else if (strncmp(s->sql, "INT ", 4) == 0) {
        s->data.value.asInt64 = strtoll(arg, NULL, 10);
    } else if (strncmp(s->sql, "U64 ", 4) == 0) {
        *type = DPI_NATIVE_TYPE_UINT64;
        s->data.value.asUint64 = strtoull(arg, NULL, 10);
    } else if (strncmp(s->sql, "DBL ", 4) == 0) {
        *type = DPI_NATIVE_TYPE_DOUBLE;
        s->data.value.asDouble = strtod(arg, NULL);
    } else if (strncmp(s->sql, "FLT ", 4) == 0) {
        *type = DPI_NATIVE_TYPE_FLOAT;
        s->data.value.asFloat = strtof(arg, NULL);
    } else if (strncmp(s->sql, "NIL", 3) == 0) {
        s->data.isNull = 1;
    } else {
        *type = DPI_NATIVE_TYPE_BYTES;
        if (strncmp(s->sql, "BIND", 4) == 0) {
            dpiTimestamp *t = &f_last_bind.data.value.asTimestamp;
            snprintf(s->text, sizeof(s->text), "%s %d-%d-%d %d:%d:%d.%u %d:%d",
                     f_last_bind.type == DPI_ORACLE_TYPE_DATE ? "DATE" : "OTHER",
                     t->year, t->month, t->day, t->hour, t->minute, t->second,
                     t->fsecond, t->tzHourOffset, t->tzMinuteOffset);
        } else {
            snprintf(s->text, sizeof(s->text), "%s", arg);
        }
        s->data.value.asBytes.ptr = s->text;
        s->data.value.asBytes.length = (uint32_t)strlen(s->text);
    }
    return DPI_SUCCESS;
}

static int f_new_var(dpiConn *c, dpiOracleTypeNum type, dpiNativeTypeNum native, uint32_t n,
                     uint32_t size, int bytes, int arr, dpiObjectType *obj,
                     dpiVar **out, dpiData **data) {
    (void)c; (void)native; (void)n; (void)size; (void)bytes; (void)arr; (void)obj;
    fake_var_t *v = calloc(1, sizeof(*v));
    v->type = type;
    memset(&v->data, 0xff, sizeof(v->data));
    *out = (dpiVar *)v;
    *data = &v->data;
    return DPI_SUCCESS;
}
static int f_var_release(dpiVar *v) { free(v); return DPI_SUCCESS; }
static int f_bind_pos(dpiStmt *s, uint32_t pos, dpiVar *v) {
    (void)s; (void)pos;
    f_last_bind = *(fake_var_t *)v;
    return DPI_SUCCESS;
}
static int f_bind_name(dpiStmt *s, const char *name, uint32_t len, dpiVar *v) {
    (void)name; (void)len;
    return f_bind_pos(s, 0, v);
}
static int f_bind_value_pos(dpiStmt *s, uint32_t pos, dpiNativeTypeNum t, dpiData *d) {
    (void)s; (void)pos; (void)t; (void)d;
    return DPI_SUCCESS;
}

#define dpiContext_createWithParams f_ctx_create
#define dpiContext_destroy f_ctx_destroy
#define dpiContext_initCommonCreateParams f_ctx_common
#define dpiContext_initConnCreateParams f_ctx_connparams
#define dpiContext_getError f_get_error
#define dpiConn_create f_conn_create
#define dpiConn_release f_conn_release
#define dpiConn_commit f_end_tx
#define dpiConn_rollback f_end_tx
#define dpiConn_prepareStmt f_prepare
#define dpiConn_newVar f_new_var
#define dpiStmt_release f_stmt_release
#define dpiStmt_execute f_execute
#define dpiStmt_executeMany f_execute_many
#define dpiStmt_getBatchErrorCount f_batch_error_count
#define dpiStmt_getRowCount f_row_count
#define dpiStmt_getQueryInfo f_query_info
#define dpiStmt_fetch f_fetch
#define dpiStmt_getQueryValue f_query_value
#define dpiStmt_bindByPos f_bind_pos
#define dpiStmt_bindByName f_bind_name
#define dpiStmt_bindValueByPos f_bind_value_pos
#define dpiVar_release f_var_release

#include "blood_oracle.c"

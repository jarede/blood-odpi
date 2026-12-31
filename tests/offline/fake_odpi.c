/* Offline build of the shim: csrc/blood_oracle.c compiled unmodified, with the
 * ODPI-C calls the tests reach redirected to the fakes below. Everything else
 * links against the vendored ODPI-C.
 *
 * Time is virtual, so tests can assert exact durations. It only advances here:
 * connect 10 ms, commit 2 ms, rollback 3 ms, execute 5 ms, execute_many 7 ms,
 * fetch 1 ms, and reading a column 20 ms (which stands for time in the caller).
 *
 * Connecting as user "bad" fails with ORA-01017. Users "lost" and "dpi" connect,
 * then fail to commit (ORA-03113) and roll back (ORA-03114); for "dpi" both are
 * client-side DPI errors without an ORA code.
 *
 * The SQL text scripts the statement:
 *   DML n          n rows affected
 *   ERR code       execute fails with code
 *   BATCH n e      n rows affected, e batch errors
 *   BADBATCH       executes, then fails to return its batch errors
 *   ROWS n [code]  n rows of 1..n, then end of cursor (or a failed fetch)
 *   INT v | U64 v | DBL v | FLT v | TXT v | NIL    one row
 *   NUM hex...     one row: a NUMBER with these bytes, as DUMP(n, 16) lists them
 *   BIND           one row describing the last bind
 *   ENDED          one row counting the commits and rollbacks of the connection
 *   LIVE           one row counting the shim's live allocations */
#define _POSIX_C_SOURCE 200809L
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "blood_oracle.h"
#include "odpi_number.h"

typedef struct {
    int32_t commit_code;
    int32_t rollback_code;
    int end_tx_fails;
    int commits;
    int rollbacks;
} fake_conn_t;

typedef struct {
    fake_conn_t *conn;
    char sql[256];
    uint64_t rows;
    uint64_t pos;
    uint32_t batch_errors;
    int32_t fetch_code;
    char text[256];
    uint8_t number[22];
    dpiData data;
} fake_stmt_t;

typedef struct {
    dpiOracleTypeNum type;
    dpiNativeTypeNum native;
    dpiData data;
} fake_var_t;

static _Thread_local int32_t f_code;
static _Thread_local char f_msg[64];
static _Thread_local char f_last_bind[128];
static _Thread_local uint64_t f_now_ns;
static _Thread_local int f_live;
static int f_ctx;

static void f_advance_ms(uint64_t ms) { f_now_ns += ms * 1000000u; }

static int f_clock_gettime(clockid_t id, struct timespec *ts) {
    ts->tv_sec = (time_t)((id == CLOCK_REALTIME ? 1700000000u : 1u) + f_now_ns / 1000000000u);
    ts->tv_nsec = (long)(f_now_ns % 1000000000u);
    return 0;
}

static void *f_calloc(size_t n, size_t size) { f_live++; return calloc(n, size); }
static void *f_malloc(size_t size) { f_live++; return malloc(size); }
static void f_free(void *p) {
    if (p) f_live--;
    free(p);
}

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
    f_advance_ms(10);
    if (user_len == 3 && memcmp(user, "bad", 3) == 0) return f_fail(1017);
    fake_conn_t *conn = calloc(1, sizeof(*conn));
    if (user_len == 4 && memcmp(user, "lost", 4) == 0) {
        conn->end_tx_fails = 1;
        conn->commit_code = 3113;
        conn->rollback_code = 3114;
    } else if (user_len == 3 && memcmp(user, "dpi", 3) == 0) {
        conn->end_tx_fails = 1;
    }
    *out = (dpiConn *)conn;
    return DPI_SUCCESS;
}
static int f_conn_release(dpiConn *c) { free(c); return DPI_SUCCESS; }
static int f_commit(dpiConn *c) {
    fake_conn_t *conn = (fake_conn_t *)c;
    f_advance_ms(2);
    conn->commits++;
    return conn->end_tx_fails ? f_fail(conn->commit_code) : DPI_SUCCESS;
}
static int f_rollback(dpiConn *c) {
    fake_conn_t *conn = (fake_conn_t *)c;
    f_advance_ms(3);
    conn->rollbacks++;
    return conn->end_tx_fails ? f_fail(conn->rollback_code) : DPI_SUCCESS;
}

static int f_prepare(dpiConn *c, int scroll, const char *sql, uint32_t len,
                     const char *tag, uint32_t tag_len, dpiStmt **out) {
    (void)scroll; (void)tag; (void)tag_len;
    fake_stmt_t *s = calloc(1, sizeof(*s));
    s->conn = (fake_conn_t *)c;
    snprintf(s->sql, sizeof(s->sql), "%.*s", (int)len, sql);
    *out = (dpiStmt *)s;
    return DPI_SUCCESS;
}
static int f_stmt_release(dpiStmt *s) { free(s); return DPI_SUCCESS; }

static int f_is(const fake_stmt_t *s, const char *verb) {
    return strncmp(s->sql, verb, strlen(verb)) == 0;
}

static int f_run(fake_stmt_t *s, uint32_t *cols) {
    int code = 0;
    unsigned long long rows = 1;
    s->pos = 0;
    s->fetch_code = 0;
    s->batch_errors = 0;
    *cols = 1;
    if (sscanf(s->sql, "ERR %d", &code) == 1) return f_fail(code);
    if (f_is(s, "DML ") || f_is(s, "BATCH ")) {
        *cols = 0;
        sscanf(s->sql, "%*s %llu %u", &rows, &s->batch_errors);
    } else if (f_is(s, "BADBATCH")) {
        *cols = 0;
        s->batch_errors = 1;
    } else if (f_is(s, "ROWS ")) {
        sscanf(s->sql, "ROWS %llu %d", &rows, &s->fetch_code);
    }
    s->rows = rows;
    return DPI_SUCCESS;
}
static int f_execute(dpiStmt *st, dpiExecMode mode, uint32_t *cols) {
    fake_stmt_t *s = (fake_stmt_t *)st;
    f_advance_ms(5);
    int rc = f_run(s, cols);
    if (rc == DPI_SUCCESS && (mode & DPI_MODE_EXEC_COMMIT_ON_SUCCESS)) s->conn->commits++;
    return rc;
}
static int f_execute_many(dpiStmt *st, dpiExecMode mode, uint32_t iters) {
    (void)mode; (void)iters;
    uint32_t cols;
    f_advance_ms(7);
    return f_run((fake_stmt_t *)st, &cols);
}
static int f_batch_error_count(dpiStmt *st, uint32_t *n) {
    *n = ((fake_stmt_t *)st)->batch_errors;
    return DPI_SUCCESS;
}
static int f_batch_errors(dpiStmt *st, uint32_t n, dpiErrorInfo *errs) {
    if (f_is((fake_stmt_t *)st, "BADBATCH")) return f_fail(24381);
    for (uint32_t i = 0; i < n; i++) {
        errs[i].code = 1;
        errs[i].offset = i;
        errs[i].message = "ORA-00001: fake";
        errs[i].messageLength = 15;
    }
    return DPI_SUCCESS;
}
static int f_row_count(dpiStmt *st, uint64_t *n) {
    fake_stmt_t *s = (fake_stmt_t *)st;
    *n = f_is(s, "DML ") || f_is(s, "BATCH ") ? s->rows : s->pos;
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
    f_advance_ms(1);
    *idx = 0;
    if (s->pos < s->rows) {
        s->pos++;
        *found = 1;
        return DPI_SUCCESS;
    }
    *found = 0;
    return s->fetch_code ? f_fail(s->fetch_code) : DPI_SUCCESS;
}

static const void *f_raw_number(dpiStmt *st, uint32_t col) {
    (void)col;
    fake_stmt_t *s = (fake_stmt_t *)st;
    if (!f_is(s, "NUM ")) return NULL;
    char *p = s->sql + 4;
    uint8_t len = 0;
    while (*p && len < sizeof(s->number) - 1) {
        s->number[++len] = (uint8_t)strtoul(p, &p, 16);
        while (*p == ',') p++;
    }
    s->number[0] = len;
    return s->number;
}

static int f_query_value(dpiStmt *st, uint32_t col, dpiNativeTypeNum *type, dpiData **out) {
    (void)col;
    fake_stmt_t *s = (fake_stmt_t *)st;
    const char *arg = strlen(s->sql) > 4 ? s->sql + 4 : "";
    f_advance_ms(20);
    *out = &s->data;
    s->data.isNull = 0;
    *type = DPI_NATIVE_TYPE_INT64;
    if (f_is(s, "ROWS")) {
        s->data.value.asInt64 = (int64_t)s->pos;
    } else if (f_is(s, "INT ")) {
        s->data.value.asInt64 = strtoll(arg, NULL, 10);
    } else if (f_is(s, "LIVE")) {
        s->data.value.asInt64 = f_live;
    } else if (f_is(s, "U64 ")) {
        *type = DPI_NATIVE_TYPE_UINT64;
        s->data.value.asUint64 = strtoull(arg, NULL, 10);
    } else if (f_is(s, "NUM ")) {
        /* The double is unusable on purpose: the bytes must be read. */
        *type = DPI_NATIVE_TYPE_DOUBLE;
        s->data.value.asDouble = NAN;
    } else if (f_is(s, "DBL ")) {
        *type = DPI_NATIVE_TYPE_DOUBLE;
        s->data.value.asDouble = strtod(arg, NULL);
    } else if (f_is(s, "FLT ")) {
        *type = DPI_NATIVE_TYPE_FLOAT;
        s->data.value.asFloat = strtof(arg, NULL);
    } else if (f_is(s, "NIL")) {
        s->data.isNull = 1;
    } else {
        *type = DPI_NATIVE_TYPE_BYTES;
        if (f_is(s, "BIND")) {
            snprintf(s->text, sizeof(s->text), "%s", f_last_bind);
        } else if (f_is(s, "ENDED")) {
            snprintf(s->text, sizeof(s->text), "commits=%d rollbacks=%d",
                     s->conn->commits, s->conn->rollbacks);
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
    (void)c; (void)n; (void)size; (void)bytes; (void)arr; (void)obj;
    fake_var_t *v = calloc(1, sizeof(*v));
    v->type = type;
    v->native = native;
    memset(&v->data, 0xff, sizeof(v->data));
    *out = (dpiVar *)v;
    *data = &v->data;
    return DPI_SUCCESS;
}
static int f_var_release(dpiVar *v) { free(v); return DPI_SUCCESS; }

static int f_bind(const char *target, const dpiVar *var) {
    const fake_var_t *v = (const fake_var_t *)var;
    const char *type = v->type == DPI_ORACLE_TYPE_DATE ? "DATE"
                     : v->type == DPI_ORACLE_TYPE_TIMESTAMP ? "TIMESTAMP"
                     : v->type == DPI_ORACLE_TYPE_TIMESTAMP_TZ ? "TIMESTAMP_TZ"
                     : v->type == DPI_ORACLE_TYPE_NUMBER ? "NUMBER"
                     : v->type == DPI_ORACLE_TYPE_RAW ? "RAW"
                     : v->type == DPI_ORACLE_TYPE_INTERVAL_DS ? "INTERVAL_DS" : "OTHER";
    dpiNativeTypeNum want = v->type == DPI_ORACLE_TYPE_NUMBER ? DPI_NATIVE_TYPE_INT64
                          : v->type == DPI_ORACLE_TYPE_RAW ? DPI_NATIVE_TYPE_BYTES
                          : v->type == DPI_ORACLE_TYPE_INTERVAL_DS ? DPI_NATIVE_TYPE_INTERVAL_DS
                          : DPI_NATIVE_TYPE_TIMESTAMP;
    const char *native = v->native == want ? "" : " (wrong native type)";
    const dpiTimestamp *t = &v->data.value.asTimestamp;
    if (v->data.isNull) {
        snprintf(f_last_bind, sizeof(f_last_bind), "%s %s%s NULL", target, type, native);
    } else {
        snprintf(f_last_bind, sizeof(f_last_bind), "%s %s%s %d-%d-%d %d:%d:%d.%u %d:%d",
                 target, type, native, t->year, t->month, t->day, t->hour, t->minute, t->second,
                 t->fsecond, t->tzHourOffset, t->tzMinuteOffset);
    }
    return DPI_SUCCESS;
}
static int f_bind_pos(dpiStmt *s, uint32_t pos, dpiVar *v) {
    (void)s;
    char target[16];
    snprintf(target, sizeof(target), "#%u", pos);
    return f_bind(target, v);
}
static int f_bind_name(dpiStmt *s, const char *name, uint32_t len, dpiVar *v) {
    (void)s;
    char target[32];
    snprintf(target, sizeof(target), "%.*s", (int)len, name);
    return f_bind(target, v);
}
static int f_bind_value_pos(dpiStmt *s, uint32_t pos, dpiNativeTypeNum t, dpiData *d) {
    (void)s; (void)t;
    snprintf(f_last_bind, sizeof(f_last_bind), "#%u untyped%s", pos, d->isNull ? " NULL" : "");
    return DPI_SUCCESS;
}
static int f_bind_value_name(dpiStmt *s, const char *name, uint32_t len, dpiNativeTypeNum t,
                             dpiData *d) {
    (void)s; (void)t;
    snprintf(f_last_bind, sizeof(f_last_bind), "%.*s untyped%s", (int)len, name,
             d->isNull ? " NULL" : "");
    return DPI_SUCCESS;
}

#define calloc f_calloc
#define malloc f_malloc
#define free f_free
#define clock_gettime f_clock_gettime
#define blood_ora_odpi_raw_number f_raw_number
#define dpiContext_createWithParams f_ctx_create
#define dpiContext_destroy f_ctx_destroy
#define dpiContext_initCommonCreateParams f_ctx_common
#define dpiContext_initConnCreateParams f_ctx_connparams
#define dpiContext_getError f_get_error
#define dpiConn_create f_conn_create
#define dpiConn_release f_conn_release
#define dpiConn_commit f_commit
#define dpiConn_rollback f_rollback
#define dpiConn_prepareStmt f_prepare
#define dpiConn_newVar f_new_var
#define dpiStmt_release f_stmt_release
#define dpiStmt_execute f_execute
#define dpiStmt_executeMany f_execute_many
#define dpiStmt_getBatchErrorCount f_batch_error_count
#define dpiStmt_getBatchErrors f_batch_errors
#define dpiStmt_getRowCount f_row_count
#define dpiStmt_getQueryInfo f_query_info
#define dpiStmt_fetch f_fetch
#define dpiStmt_getQueryValue f_query_value
#define dpiStmt_bindByPos f_bind_pos
#define dpiStmt_bindByName f_bind_name
#define dpiStmt_bindValueByPos f_bind_value_pos
#define dpiStmt_bindValueByName f_bind_value_name
#define dpiVar_release f_var_release

#include "blood_oracle.c"

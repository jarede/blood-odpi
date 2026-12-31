/* The only file that depends on ODPI-C internals (dpiImpl.h). Recheck it when
 * vendor/odpi is updated. */
#include "dpiImpl.h"
#include "odpi_number.h"

const void *blood_ora_odpi_raw_number(dpiStmt *stmt, uint32_t col_pos) {
    const dpiVar *var = stmt->queryVars[col_pos - 1];
    if (var->type->oracleTypeNum != DPI_ORACLE_TYPE_NUMBER) {
        return NULL;
    }
    return &var->buffer.data.asNumber[stmt->bufferRowIndex - 1];
}

size_t blood_ora_odpi_number_text(const void *number, char buf[BLOOD_ORA_NUMBER_TEXT_CAP]) {
    dpiEnv env;
    dpiErrorBuffer error_buffer;
    dpiError error;
    dpiDataBuffer text;
    memset(&env, 0, sizeof(env));
    memset(&error, 0, sizeof(error));
    env.charsetId = DPI_CHARSET_ID_UTF8;
    error_buffer.fnName = __func__;
    error.buffer = &error_buffer;
    text.asBytes.ptr = buf;
    text.asBytes.length = BLOOD_ORA_NUMBER_TEXT_CAP - 1; /* ODPI-C appends a NUL */
    if (dpiDataBuffer__fromOracleNumberAsText(&text, &env, &error, (void *)(uintptr_t)number) < 0) {
        return 0;
    }
    return text.asBytes.length;
}

#ifndef BLOOD_ODPI_NUMBER_H
#define BLOOD_ODPI_NUMBER_H

#include <stddef.h>
#include <stdint.h>

#include "dpi.h"

/* Longest text of a NUMBER: sign, "0.", 130 digits of scale and 40 of precision. */
#define BLOOD_ORA_NUMBER_TEXT_CAP 176

/* The OCI NUMBER behind a column of the current row, or NULL if the column was
 * not fetched as NUMBER. ODPI-C converts fractional NUMBERs to double, which
 * rounds; its public API does not expose the original. Call this only after
 * dpiStmt_getQueryValue succeeded for the same column. */
const void *blood_ora_odpi_raw_number(dpiStmt *stmt, uint32_t col_pos);

/* Writes the exact decimal text of an OCI NUMBER, always with '.' as separator.
 * Returns its length, or 0 if the value is corrupt. */
size_t blood_ora_odpi_number_text(const void *number, char buf[BLOOD_ORA_NUMBER_TEXT_CAP]);

#endif

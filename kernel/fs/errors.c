// kernel/fs/errors.c : pourquoi une opération a échoué
#include "fs/errors.h"

const char *error_text(int error)
{
#define ERROR_CASE(name, value, text) case value: return text;
    switch (error) {
        ERROR_LIST(ERROR_CASE)
    default: return "unknown error";
    }
}

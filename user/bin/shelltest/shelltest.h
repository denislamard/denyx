// shelltest.h : les essais
#ifndef SHELLTEST_H
#define SHELLTEST_H

struct test_case {
    const char *script, *output;
    int code;
};

extern const struct test_case shell_cases[], tool_cases[];      // jusqu'à un script 0

#endif

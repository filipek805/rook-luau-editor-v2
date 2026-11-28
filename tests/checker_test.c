#include "checker.h"

#include <stdio.h>
#include <stdlib.h>

static int failures;

static void expect_count(const char *name, const char *source, size_t expected)
{
    RookCheckResult result = {0};
    rook_check_structure(source, &result);

    if (result.count != expected) {
        fprintf(stderr, "FAIL %-24s expected %zu issue(s), got %zu\n",
                name, expected, result.count);
        for (size_t i = 0; i < result.count; ++i)
            fprintf(stderr, "  %zu:%zu %s\n", result.items[i].line,
                    result.items[i].column, result.items[i].message);
        ++failures;
    } else {
        printf("ok   %s\n", name);
    }

    rook_check_result_clear(&result);
}

int main(void)
{
    expect_count("balanced source", "local t = { value = (1 + 2) }\nprint(t.value)", 0);
    expect_count("ignores quoted brackets", "local s = '([{}])'\nlocal t = \"abc\"", 0);
    expect_count("ignores line comments", "-- } ] )\nlocal x = 1", 0);
    expect_count("long comment", "--[=[\n } ) ]\n]=]\nlocal x = 3", 0);
    expect_count("long string", "local text = [==[\n { [ (\n]==]", 0);
    expect_count("unmatched opener", "local x = {\n  value = 2", 1);
    expect_count("unmatched closer", "local x = 2)\n", 1);
    expect_count("mismatched pair", "local x = ([)]", 2);
    expect_count("unclosed string", "local x = 'hello", 1);
    expect_count("unclosed long comment", "--[[ unfinished", 1);
    expect_count("escaped quote", "local x = \"a \\\" b\"", 0);

    if (failures != 0) {
        fprintf(stderr, "\n%u test(s) failed\n", (unsigned)failures);
        return EXIT_FAILURE;
    }

    puts("\nAll checker tests passed.");
    return EXIT_SUCCESS;
}

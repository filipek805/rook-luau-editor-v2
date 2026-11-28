#include "checker.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char token;
    size_t line;
    size_t column;
} Delimiter;

typedef enum {
    MODE_NORMAL,
    MODE_SINGLE_STRING,
    MODE_DOUBLE_STRING,
    MODE_BACKTICK_STRING,
    MODE_LONG_STRING,
    MODE_LONG_COMMENT
} ScanMode;

static void add_issue(RookCheckResult *result, size_t line, size_t column,
                      const char *message)
{
    if (result->count == result->capacity) {
        size_t next = result->capacity == 0 ? 8 : result->capacity * 2;
        RookIssue *items = realloc(result->items, next * sizeof(*items));
        if (items == NULL)
            return;
        result->items = items;
        result->capacity = next;
    }

    RookIssue *issue = &result->items[result->count++];
    issue->line = line;
    issue->column = column;
    snprintf(issue->message, sizeof(issue->message), "%s", message);
}

static int long_bracket_open(const char *s, size_t *equals, size_t *length)
{
    if (s[0] != '[')
        return 0;

    size_t i = 1;
    while (s[i] == '=')
        ++i;

    if (s[i] != '[')
        return 0;

    *equals = i - 1;
    *length = i + 1;
    return 1;
}

static size_t long_bracket_close(const char *s, size_t equals)
{
    if (s[0] != ']')
        return 0;

    size_t i = 1;
    while (i <= equals && s[i] == '=')
        ++i;

    if (i == equals + 1 && s[i] == ']')
        return i + 1;

    return 0;
}

void rook_check_result_clear(RookCheckResult *result)
{
    if (result == NULL)
        return;

    free(result->items);
    result->items = NULL;
    result->count = 0;
    result->capacity = 0;
}

void rook_check_structure(const char *source, RookCheckResult *result)
{
    if (result == NULL)
        return;

    result->count = 0;
    if (source == NULL)
        source = "";

    size_t length = strlen(source);
    Delimiter *stack = malloc((length + 1) * sizeof(*stack));
    if (stack == NULL) {
        add_issue(result, 1, 1, "Not enough memory to inspect this file");
        return;
    }

    size_t depth = 0;
    size_t line = 1;
    size_t column = 1;
    size_t mode_line = 1;
    size_t mode_column = 1;
    size_t long_equals = 0;
    ScanMode mode = MODE_NORMAL;
    int escaped = 0;

    for (size_t i = 0; i < length;) {
        char c = source[i];
        char next = i + 1 < length ? source[i + 1] : '\0';
        size_t consumed = 1;

        if (mode == MODE_SINGLE_STRING || mode == MODE_DOUBLE_STRING ||
            mode == MODE_BACKTICK_STRING) {
            char terminator = mode == MODE_SINGLE_STRING ? '\'' :
                              mode == MODE_DOUBLE_STRING ? '"' : '`';

            if (c == '\n' && !escaped) {
                add_issue(result, mode_line, mode_column,
                          "String is not closed before the end of the line");
                mode = MODE_NORMAL;
            } else if (escaped) {
                escaped = 0;
            } else if (c == '\\') {
                escaped = 1;
            } else if (c == terminator) {
                mode = MODE_NORMAL;
            }
        } else if (mode == MODE_LONG_STRING || mode == MODE_LONG_COMMENT) {
            size_t close_length = long_bracket_close(source + i, long_equals);
            if (close_length != 0) {
                consumed = close_length;
                mode = MODE_NORMAL;
            }
        } else {
            size_t equals = 0;
            size_t opener_length = 0;

            if (c == '-' && next == '-') {
                if (long_bracket_open(source + i + 2, &equals, &opener_length)) {
                    mode = MODE_LONG_COMMENT;
                    long_equals = equals;
                    mode_line = line;
                    mode_column = column;
                    consumed = 2 + opener_length;
                } else {
                    while (i + consumed < length && source[i + consumed] != '\n')
                        ++consumed;
                }
            } else if (c == '[' && long_bracket_open(source + i, &equals, &opener_length)) {
                mode = MODE_LONG_STRING;
                long_equals = equals;
                mode_line = line;
                mode_column = column;
                consumed = opener_length;
            } else if (c == '\'') {
                mode = MODE_SINGLE_STRING;
                mode_line = line;
                mode_column = column;
                escaped = 0;
            } else if (c == '"') {
                mode = MODE_DOUBLE_STRING;
                mode_line = line;
                mode_column = column;
                escaped = 0;
            } else if (c == '`') {
                mode = MODE_BACKTICK_STRING;
                mode_line = line;
                mode_column = column;
                escaped = 0;
            } else if (c == '(' || c == '{' || c == '[') {
                stack[depth++] = (Delimiter){ c, line, column };
            } else if (c == ')' || c == '}' || c == ']') {
                char expected = c == ')' ? '(' : c == '}' ? '{' : '[';
                if (depth == 0) {
                    add_issue(result, line, column, "Closing delimiter has no matching opener");
                } else if (stack[depth - 1].token != expected) {
                    add_issue(result, line, column, "Closing delimiter does not match the latest opener");
                    --depth;
                } else {
                    --depth;
                }
            }
        }

        for (size_t j = 0; j < consumed; ++j) {
            if (source[i + j] == '\n') {
                ++line;
                column = 1;
            } else {
                ++column;
            }
        }
        i += consumed;
    }

    if (mode == MODE_SINGLE_STRING || mode == MODE_DOUBLE_STRING ||
        mode == MODE_BACKTICK_STRING) {
        add_issue(result, mode_line, mode_column, "String is not closed");
    } else if (mode == MODE_LONG_STRING) {
        add_issue(result, mode_line, mode_column, "Long string is not closed");
    } else if (mode == MODE_LONG_COMMENT) {
        add_issue(result, mode_line, mode_column, "Long comment is not closed");
    }

    while (depth > 0) {
        Delimiter item = stack[--depth];
        char message[128];
        snprintf(message, sizeof(message), "Opening '%c' is not closed", item.token);
        add_issue(result, item.line, item.column, message);
    }

    free(stack);
}

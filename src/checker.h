#ifndef ROOK_CHECKER_H
#define ROOK_CHECKER_H

#include <stddef.h>

typedef struct {
    size_t line;
    size_t column;
    char message[128];
} RookIssue;

typedef struct {
    RookIssue *items;
    size_t count;
    size_t capacity;
} RookCheckResult;

void rook_check_structure(const char *source, RookCheckResult *result);
void rook_check_result_clear(RookCheckResult *result);

#endif

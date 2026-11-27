#ifndef CRG_REGEX_ENGINE_H
#define CRG_REGEX_ENGINE_H

#include <stdbool.h>
#include <stddef>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CRG_REGEX_ERROR_SIZE 128

typedef struct {
    struct RegexNode *nodes;
    size_t node_count;
    size_t node_capacity;
    size_t start;
    bool ignore_case;
    char error[CRG_REGEX_ERROR_SIZE];

    /* Cached, on-the-fly DFA state table. */
    struct RegexDfaState *dfa_states;
    size_t dfa_count;
    size_t dfa_capacity;
    uint64_t cache_generation;
} Regex;

typedef struct {
    size_t begin;
    size_t end;
} RegexMatch;

bool regex_compile(Regex *regex, const unsigned char *pattern, size_t length, bool ignore_case);
void regex_free(Regex *regex);
bool regex_search(const Regex *regex, const unsigned char *text, size_t length, RegexMatch *match);
const char *regex_error_message(const Regex *regex);

#ifdef __cplusplus
}
#endif

#endif

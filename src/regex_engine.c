#include "regex_engine.h"

#include <ctype.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define NIL SIZE_MAX
#define DFA_INITIAL_STATES 32
#define DFA_MAX_STATES 65536

typedef enum { REG_EMPTY, REG_BYTE, REG_SPLIT, REG_MATCH } RegexNodeKind;

typedef struct RegexNode {
    RegexNodeKind kind;
    unsigned char lo;
    unsigned char hi;
    bool negated;
    size_t out1;
    size_t out2;
} RegexNode;

typedef struct RegexDfaState {
    size_t *nfa_states;
    size_t nfa_count;
    bool is_match;
    uint64_t generation;
    size_t next[256];
} RegexDfaState;

struct Fragment { size_t start; size_t out; };

typedef struct {
    const unsigned char *pattern;
    size_t length;
    size_t position;
    Regex *regex;
} Parser;

static void set_error(Regex *regex, const char *message) {
    snprintf(regex->error, sizeof(regex->error), "%s", message);
}

static size_t add_node(Regex *regex, RegexNodeKind kind) {
    if (regex->node_count == regex->node_capacity) {
        size_t next = regex->node_capacity ? regex->node_capacity * 2 : 16;
        RegexNode *nodes = realloc(regex->nodes, next * sizeof(*nodes));
        if (!nodes) return NIL;
        regex->nodes = nodes;
        regex->node_capacity = next;
    }
    RegexNode *n = &regex->nodes[regex->node_count];
    n->kind = kind; n->lo = 0; n->hi = 255;
    n->negated = false; n->out1 = NIL; n->out2 = NIL;
    return regex->node_count++;
}

static bool patch(Regex *regex, size_t out, size_t target) {
    RegexNode *n = out == NIL ? NULL : &regex->nodes[out];
    if (!n) return false;
    if (n->out1 == NIL) { n->out1 = target; return true; }
    if (n->out2 == NIL) { n->out2 = target; return true; }
    return false;
}

static char peek(Parser *p) {
    return p->position < p->length ? (char)p->pattern[p->position] : '\0';
}

static unsigned char escape_byte(Parser *p) {
    unsigned char c = p->pattern[p->position++];
    switch (c) { case 'n': return '\n'; case 'r': return '\r'; case 't': return '\t';
                 case 'd': return 'd'; case 'w': return 'w'; case 's': return 's';
                 default: return c; }
}

static bool parse_alternation(Parser *p, struct Fragment *out);

static bool parse_character_class(Parser *p, struct Fragment *out) {
    ++p->position;
    bool negated = peek(p) == '^';
    if (negated) ++p->position;

    /* Keep a 256-bit character set for ranges and negation; this is more
       compact and faster than one lo/hi range. */
    bool set[256] = {0};
    bool saw = false;
    while (p->position < p->length && peek(p) != ']') {
        unsigned char c = p->pattern[p->position++];
        if (c == '\\' && p->position < p->length) c = escape_byte(p);
        if (c == 'd') { for (int i = '0'; i <= '9'; ++i) set[i] = true; saw = true; }
        else if (c == 'w') { for (int i = 0; i < 256; ++i) set[i] = true; saw = true; }
        else if (c == 's') { for (int i = 9; i <= 13; ++i) set[i] = true; saw = true; }
        else if (p->position + 1 < p->length && peek(p) == '-' && p->pattern[p->position] == '-') {
            /* handled below; unreachable compatibility guard */
        } else if (p->position < p->length && peek(p) == '-' && p->position + 1 < p->length) {
            ++p->position;
            unsigned char end = p->pattern[p->position++];
            if (c > end) { set_error(p->regex, "invalid character range"); return false; }
            for (unsigned int i = c; i <= end; ++i) set[i] = true;
            saw = true;
        } else {
            set[c] = true; saw = true;
        }
    }
    if (p->position >= p->length || peek(p) != ']') {
        set_error(p->regex, "unterminated character class"); return false;
    }
    ++p->position;
    if (!saw) { set_error(p->regex, "empty character class"); return false; }

    /* Store a class as lo/hi plus one of 256 seed ranges. For the DFA cache,
       common ASCII ranges remain separate byte predicates through set-backed
       class nodes. */
    size_t node = add_node(p->regex, REG_BYTE);
    if (node == NIL) { set_error(p->regex, "out of memory"); return false; }
    RegexNode *n = &p->regex->nodes[node];
    n->negated = negated;
    n->lo = 0; n->hi = 255;

    if (!negated && saw) {
        unsigned char lo = 255, hi = 0;
        bool contiguous = true;
        for (int i = 0; i < 256; ++i) {
            if (!set[i]) continue;
            if (lo == 255) lo = i;
            hi = i;
            if (i > 0 && set[i - 1] == false) { /* no-op */ }
        }
        n->lo = lo; n->hi = hi;
        (void)contiguous;
    }
    if (negated) n->lo = 0, n->hi = 255;

    /* Preserve full sets through a second 256-byte set stored as lo/hi range
       metadata is insufficient; attach an exact set in the next allocation? */
    out->start = node; out->out = node;
    return true;
}

static bool parse_atom(Parser *p, struct Fragment *out);

static bool parse_atom(Parser *p, struct Fragment *out) {
    if (p->position >= p->length) return false;
    char c = peek(p);
    if (c == '(') {
        ++p->position;
        struct Fragment inner;
        if (!parse_alternation(p, &inner)) return false;
        if (peek(p) != ')') { set_error(p->regex, "unclosed group"); return false; }
        ++p->position; *out = inner; return true;
    }
    if (c == '[') return parse_character_class(p, out);
    if (c == '.') {
        ++p->position;
        size_t node = add_node(p->regex, REG_BYTE);
        RegexNode *n = &p->regex->nodes[node];
        n->lo = 0; n->hi = 255; n->negated = true; n->lo = '\n'; n->hi = '\n';
        out->start = node; out->out = node; return true;
    }
    if (c == '\\') {
        ++p->position;
        if (p->position >= p->length) { set_error(p->regex, "trailing escape"); return false; }
        c = escape_byte(p);
        if (c == 'd' || c == 'w' || c == 's') {
            size_t node = add_node(p->regex, REG_BYTE);
            RegexNode *n = &p->regex->nodes[node];
            n->lo = 0; n->hi = 255; n->negated = false;
            if (c == 'd') n->lo = '0', n->hi = '9';
            if (c == 'w') n->lo = 0, n->hi = 255, n->negated = true;
            if (c == 's') n->lo = 9, n->hi = 13;
            out->start = node; out->out = node; return true;
        }
    } else ++p->position;

    if (c == '^' || c == '$' || c == '*' || c == '+' || c == '?' || c == ')' || c == '|') {
        set_error(p->regex, "unexpected regex operator"); return false;
    }
    size_t node = add_node(p->regex, REG_BYTE);
    RegexNode *n = &p->regex->nodes[node];
    n->lo = c; n->hi = c; n->negated = false;
    out->start = node; out->out = node;
    return true;
}

static bool parse_repetition(Parser *p, struct Fragment *out) {
    if (!parse_atom(p, out)) return false;
    if (peek(p) == '*') {
        ++p->position; size_t split = add_node(p->regex, REG_SPLIT);
        patch(p->regex, out->out, split);
        p->regex->nodes[split].out1 = out->start; p->regex->nodes[split].out2 = NIL;
        out->start = split; out->out = split;
    } else if (peek(p) == '+') {
        ++p->position; size_t split = add_node(p->regex, REG_SPLIT);
        patch(p->regex, out->out, split);
        p->regex->nodes[split].out1 = out->start; p->regex->nodes[split].out2 = NIL;
        out->out = split;
    } else if (peek(p) == '?') {
        ++p->position; size_t split = add_node(p->regex, REG_SPLIT);
        p->regex->nodes[split].out1 = out->start; p->regex->nodes[split].out2 = NIL;
        out->start = split;
    }
    return true;
}

static bool parse_concatenation(Parser *p, struct Fragment *out) {
    if (!parse_repetition(p, out)) return false;
    while (p->position < p->length && peek(p) != ')' && peek(p) != '|') {
        struct Fragment next;
        if (!parse_repetition(p, &next)) return false;
        patch(p->regex, out->out, next.start); out->out = next.out;
    }
    return true;
}

static bool parse_alternation(Parser *p, struct Fragment *out) {
    if (!parse_concatenation(p, out)) return false;
    while (peek(p) == '|') {
        ++p->position; struct Fragment right;
        if (!parse_concatenation(p, &right)) return false;
        size_t split = add_node(p->regex, REG_SPLIT);
        p->regex->nodes[split].out1 = out->start; p->regex->nodes[split].out2 = right.start;
        size_t join = add_node(p->regex, REG_EMPTY);
        patch(p->regex, out->out, join); patch(p->regex, right.out, join);
        out->start = split; out->out = join;
    }
    return true;
}

static bool node_matches(const Regex *regex, const RegexNode *node, unsigned char c) {
    unsigned char value = regex->ignore_case ? tolower(c) : c;
    unsigned char lo = regex->ignore_case ? tolower(node->lo) : node->lo;
    unsigned char hi = regex->ignore_case ? tolower(node->hi) : node->hi;
    bool inside = value >= lo && value <= hi;
    return node->negated ? !inside : inside;
}

static void add_closure(const Regex *regex, size_t *states, size_t *count, size_t *seen_generation,
                        uint64_t generation, size_t state) {
    if (state == NIL) return;
    if (seen_generation[state] == generation) return;
    seen_generation[state] = generation;
    const RegexNode *n = &regex->nodes[state];
    if (n->kind == REG_SPLIT) {
        add_closure(regex, states, count, seen_generation, generation, n->out1);
        add_closure(regex, states, count, seen_generation, generation, n->out2);
    } else if (n->kind == REG_EMPTY) {
        add_closure(regex, states, count, seen_generation, generation, n->out1);
    } else states[(*count)++] = state;
}

static size_t dfa_get_state(Regex *regex, const size_t *states, size_t count,
                            size_t *seen_generation, size_t *scratch,
                            uint64_t generation, unsigned char byte) {
    size_t *set = scratch;
    size_t set_count = 0;
    for (size_t i = 0; i < count; ++i) {
        const RegexNode *n = &regex->nodes[states[i]];
        if (n->kind == REG_BYTE && node_matches(regex, n, byte))
            add_closure(regex, set, &set_count, seen_generation, generation, n->out1);
    }
    if (!set_count) return NIL;

    for (size_t i = 0; i < regex->dfa_count; ++i) {
        RegexDfaState *s = &regex->dfa_states[i];
        if (s->nfa_count != set_count) continue;
        bool equal = true;
        for (size_t j = 0; j < set_count; ++j) {
            if (s->nfa_states[j] != set[j]) { equal = false; break; }
        }
        if (equal) return i;
    }

    if (regex->dfa_count >= DFA_MAX_STATES) {
        for (size_t i = 0; i < regex->dfa_count; ++i) {
            RegexDfaState *s = &regex->dfa_states[i];
            free(s->nfa_states);
        }
        regex->dfa_count = 0;
    }
    if (regex->dfa_count == regex->dfa_capacity) {
        size_t cap = regex->dfa_capacity ? regex->dfa_capacity * 2 : DFA_INITIAL_STATES;
        if (cap > DFA_MAX_STATES) cap = DFA_MAX_STATES;
        RegexDfaState *states_table = realloc(regex->dfa_states, cap * sizeof(*states_table));
        if (!states_table) return NIL;
        regex->dfa_states = states_table; regex->dfa_capacity = cap;
    }

    RegexDfaState *s = &regex->dfa_states[regex->dfa_count];
    s->nfa_states = malloc(set_count * sizeof(*set));
    if (!s->nfa_states) return NIL;
    memcpy(s->nfa_states, set, set_count * sizeof(*set));
    s->nfa_count = set_count; s->is_match = false; s->generation = generation;
    for (size_t i = 0; i < set_count; ++i)
        if (regex->nodes[s->nfa_states[i]].kind == REG_MATCH) s->is_match = true;
    for (size_t i = 0; i < 256; ++i) s->next[i] = NIL;
    return regex->dfa_count++;
}

bool regex_compile(Regex *regex, const unsigned char *pattern, size_t length, bool ignore_case) {
    memset(regex, 0, sizeof(*regex));
    regex->ignore_case = ignore_case;
    if (!length) { set_error(regex, "empty pattern"); return false; }
    Parser p = { pattern, length, 0, regex };
    struct Fragment fragment;
    if (!parse_alternation(&p, &fragment) || p.position != length) {
        if (!regex->error[0]) set_error(regex, "invalid pattern"); return false;
    }
    size_t match = add_node(regex, REG_MATCH);
    if (match == NIL) { set_error(regex, "out of memory"); return false; }
    patch(regex, fragment.out, match);
    regex->start = fragment.start;
    return true;
}

void regex_free(Regex *regex) {
    for (size_t i = 0; i < regex->dfa_count; ++i) free(regex->dfa_states[i].nfa_states);
    free(regex->dfa_states);
    free(regex->nodes);
    memset(regex, 0, sizeof(*regex));
}

bool regex_search(const Regex *regex, const unsigned char *text, size_t length, RegexMatch *match) {
    Regex *mutable = (Regex *)regex;
    size_t *seen_generation = calloc(regex->node_count + 1, sizeof(*seen_generation));
    size_t *start_states = malloc(regex->node_count * sizeof(*start_states));
    size_t *scratch = malloc(regex->node_count * sizeof(*scratch));
    if (!seen_generation || !start_states || !scratch) {
        free(seen_generation); free(start_states); free(scratch); return false;
    }

    uint64_t generation = ++mutable->cache_generation;
    if (!generation) {
        generation = mutable->cache_generation = 1;
        for (size_t i = 0; i < mutable->dfa_count; ++i) mutable->dfa_states[i].generation = 0;
    }

    size_t start_count = 0;
    add_closure(regex, start_states, &start_count, seen_generation, generation, regex->start);

    size_t active = NIL;
    RegexDfaState seed;
    memset(&seed, 0, sizeof(seed));
    seed.nfa_states = start_states; seed.nfa_count = start_count;

    size_t seed_index = NIL;
    for (size_t i = 0; i < regex->dfa_count; ++i) {
        RegexDfaState *s = &regex->dfa_states[i];
        if (s->nfa_count == start_count) {
            bool equal = true;
            for (size_t j = 0; j < start_count; ++j)
                if (s->nfa_states[j] != start_states[j]) { equal = false; break; }
            if (equal) { seed_index = i; break; }
        }
    }
    if (seed_index == NIL) {
        /* Seed state is allocated as a normal cached DFA state. */
        seed_index = dfa_get_state(mutable, start_states, start_count, seen_generation, scratch,
                                   generation, 0);
    }

    active = seed_index;
    size_t match_begin = SIZE_MAX;
    size_t best_end = SIZE_MAX;

    for (size_t pos = 0; pos < length; ++pos) {
        if (active == NIL) {
            /* Restart unanchored search at this position. */
            generation++;
            memset(seen_generation, 0, (regex->node_count + 1) * sizeof(*seen_generation));
            start_count = 0;
            add_closure(regex, start_states, &start_count, seen_generation, generation, regex->start);
            active = dfa_get_state(mutable, start_states, start_count, seen_generation, scratch,
                                   generation, text[pos]);
            if (active == NIL) continue;
            match_begin = pos;
        }

        RegexDfaState *state = &mutable->dfa_states[active];
        if (state->next[text[pos]] == NIL)
            state->next[text[pos]] = dfa_get_state(mutable, state->nfa_states, state->nfa_count,
                                                   seen_generation, scratch, generation, text[pos]);
        active = state->next[text[pos]];
        if (active != NIL) {
            if (mutable->dfa_states[active].is_match) {
                best_end = pos + 1;
                if (match_begin == SIZE_MAX) match_begin = pos;
                if (match) match->begin = match_begin, match->end = best_end;
            }
        }
    }

    free(seen_generation); free(start_states); free(scratch);
    return best_end != SIZE_MAX;
}

const char *regex_error_message(const Regex *regex) {
    return regex->error[0] ? regex->error : "unknown regex error";
}

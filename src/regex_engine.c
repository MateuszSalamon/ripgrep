#include "regex_engine.h"

#include <ctype.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

#define NIL SIZE_MAX

typedef enum { REG_EMPTY, REG_CHAR, REG_CLASS, REG_ANY, REG_SPLIT, REG_MATCH } RegexNodeKind;
typedef enum { CLASS_RANGES, CLASS_DIGIT, CLASS_WORD, CLASS_SPACE } ClassKind;

typedef struct RegexNode {
    RegexNodeKind kind;
    uint32_t ch;
    size_t range_start;
    size_t range_count;
    ClassKind class_kind;
    bool negated;
    size_t out1;
    size_t out2;
} RegexNode;

struct Fragment { size_t start; size_t out; };

typedef struct {
    const unsigned char *pattern;
    size_t length;
    size_t position;
    Regex *regex;
} Parser;

/* Decode one UTF-8 scalar. Invalid sequences consume one byte and map to
   U+FFFD, so malformed input cannot stall the search loop. */
static uint32_t utf8_next(const unsigned char *s, size_t n, size_t *used) {
    unsigned char a = s[0];
    *used = 1;
    if (a < 0x80) return a;
    if (a >= 0xC2 && a <= 0xDF && n >= 2 && (s[1] & 0xC0) == 0x80) {
        *used = 2; return ((uint32_t)(a & 0x1F) << 6) | (s[1] & 0x3F);
    }
    if (a >= 0xE0 && a <= 0xEF && n >= 3 && (s[1] & 0xC0) == 0x80 &&
        (s[2] & 0xC0) == 0x80 && !(a == 0xE0 && s[1] < 0xA0) &&
        !(a == 0xED && s[1] >= 0xA0)) {
        *used = 3;
        return ((uint32_t)(a & 0x0F) << 12) | ((uint32_t)(s[1] & 0x3F) << 6) | (s[2] & 0x3F);
    }
    if (a >= 0xF0 && a <= 0xF4 && n >= 4 && (s[1] & 0xC0) == 0x80 &&
        (s[2] & 0xC0) == 0x80 && (s[3] & 0xC0) == 0x80 &&
        !(a == 0xF0 && s[1] < 0x90) && !(a == 0xF4 && s[1] >= 0x90)) {
        *used = 4;
        return ((uint32_t)(a & 7) << 18) | ((uint32_t)(s[1] & 0x3F) << 12) |
               ((uint32_t)(s[2] & 0x3F) << 6) | (s[3] & 0x3F);
    }
    return 0xFFFD;
}

static void set_error(Regex *r, const char *message) {
    snprintf(r->error, sizeof(r->error), "%s", message);
}

static size_t add_node(Regex *r, RegexNodeKind kind) {
    if (r->node_count == r->node_capacity) {
        size_t cap = r->node_capacity ? r->node_capacity * 2 : 32;
        if (cap < r->node_capacity || cap > SIZE_MAX / sizeof(*r->nodes)) return NIL;
        RegexNode *nodes = realloc(r->nodes, cap * sizeof(*nodes));
        if (!nodes) return NIL;
        r->nodes = nodes;
        r->node_capacity = cap;
    }
    size_t id = r->node_count++;
    RegexNode *n = &r->nodes[id];
    memset(n, 0, sizeof(*n));
    n->kind = kind;
    n->out1 = n->out2 = NIL;
    return id;
}

static bool add_range(Regex *r, uint32_t lo, uint32_t hi) {
    if (r->range_count == r->range_capacity) {
        size_t cap = r->range_capacity ? r->range_capacity * 2 : 16;
        if (cap < r->range_capacity || cap > SIZE_MAX / sizeof(*r->ranges)) return false;
        RegexRange *ranges = realloc(r->ranges, cap * sizeof(*ranges));
        if (!ranges) return false;
        r->ranges = ranges;
        r->range_capacity = cap;
    }
    r->ranges[r->range_count++] = (RegexRange){lo, hi};
    return true;
}

static bool patch(Regex *r, size_t out, size_t target) {
    if (out == NIL || out >= r->node_count) return false;
    RegexNode *n = &r->nodes[out];
    if (n->out1 == NIL) { n->out1 = target; return true; }
    if (n->out2 == NIL) { n->out2 = target; return true; }
    return false;
}

static uint32_t pattern_scalar(Parser *p) {
    size_t used;
    uint32_t cp = utf8_next(p->pattern + p->position, p->length - p->position, &used);
    p->position += used;
    return cp;
}

static uint32_t escaped_scalar(Parser *p, bool *special) {
    uint32_t cp = pattern_scalar(p);
    *special = true;
    switch (cp) {
        case 'n': return '\n'; case 'r': return '\r'; case 't': return '\t';
        case 'd': case 'w': case 's': return cp;
        default: *special = false; return cp;
    }
}

static char peek(Parser *p) {
    return p->position < p->length ? (char)p->pattern[p->position] : '\0';
}

static bool parse_alternation(Parser *p, struct Fragment *out);
static bool parse_atom(Parser *p, struct Fragment *out);

static bool parse_class_item(Parser *p, uint32_t *cp, ClassKind *special, bool *is_special) {
    *is_special = false;
    if (peek(p) == '\\') {
        ++p->position;
        if (p->position >= p->length) { set_error(p->regex, "trailing escape in character class"); return false; }
        bool escaped_special;
        *cp = escaped_scalar(p, &escaped_special);
        if (escaped_special && (*cp == 'd' || *cp == 'w' || *cp == 's')) {
            *special = *cp == 'd' ? CLASS_DIGIT : (*cp == 'w' ? CLASS_WORD : CLASS_SPACE);
            *is_special = true;
        }
        return true;
    }
    *cp = pattern_scalar(p);
    return true;
}

static bool parse_character_class(Parser *p, struct Fragment *out) {
    ++p->position;
    bool negated = peek(p) == '^';
    if (negated) ++p->position;
    size_t first = p->regex->range_count;
    size_t node = add_node(p->regex, REG_CLASS);
    if (node == NIL) { set_error(p->regex, "out of memory"); return false; }
    bool saw = false;
    ClassKind combined_special = CLASS_RANGES;
    bool has_special = false;

    while (p->position < p->length && peek(p) != ']') {
        uint32_t lo;
        ClassKind special = CLASS_RANGES;
        bool is_special;
        if (!parse_class_item(p, &lo, &special, &is_special)) return false;
        saw = true;
        if (is_special) {
            if (!add_range(p->regex, lo, lo)) { set_error(p->regex, "out of memory"); return false; }
            combined_special = special;
            has_special = true;
            continue;
        }
        if (peek(p) == '-' && p->position + 1 < p->length && p->pattern[p->position + 1] != ']') {
            ++p->position;
            uint32_t hi;
            bool end_special;
            ClassKind unused;
            if (!parse_class_item(p, &hi, &unused, &end_special) || end_special || lo > hi) {
                set_error(p->regex, "invalid character range"); return false;
            }
            if (!add_range(p->regex, lo, hi)) { set_error(p->regex, "out of memory"); return false; }
        } else if (!add_range(p->regex, lo, lo)) {
            set_error(p->regex, "out of memory"); return false;
        }
    }
    if (p->position >= p->length || peek(p) != ']') {
        set_error(p->regex, "unterminated character class"); return false;
    }
    ++p->position;
    if (!saw) { set_error(p->regex, "empty character class"); return false; }
    RegexNode *n = &p->regex->nodes[node];
    n->negated = negated;
    n->range_start = first;
    n->range_count = p->regex->range_count - first;
    n->class_kind = has_special ? combined_special : CLASS_RANGES;
    out->start = node; out->out = node;
    return true;
}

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
        size_t id = add_node(p->regex, REG_ANY);
        if (id == NIL) { set_error(p->regex, "out of memory"); return false; }
        out->start = out->out = id; return true;
    }

    bool special = false;
    uint32_t cp;
    if (c == '\\') {
        ++p->position;
        if (p->position >= p->length) { set_error(p->regex, "trailing escape"); return false; }
        cp = escaped_scalar(p, &special);
        if (special && (cp == 'd' || cp == 'w' || cp == 's')) {
            size_t id = add_node(p->regex, REG_CLASS);
            if (id == NIL) { set_error(p->regex, "out of memory"); return false; }
            p->regex->nodes[id].class_kind = cp == 'd' ? CLASS_DIGIT : (cp == 'w' ? CLASS_WORD : CLASS_SPACE);
            out->start = out->out = id; return true;
        }
    } else cp = pattern_scalar(p);

    if (cp == '^' || cp == '$' || cp == '*' || cp == '+' || cp == '?' || cp == ')' || cp == '|') {
        set_error(p->regex, "unexpected regex operator"); return false;
    }
    size_t id = add_node(p->regex, REG_CHAR);
    if (id == NIL) { set_error(p->regex, "out of memory"); return false; }
    p->regex->nodes[id].ch = cp;
    out->start = out->out = id;
    return true;
}

static bool parse_repetition(Parser *p, struct Fragment *out) {
    if (!parse_atom(p, out)) return false;
    if (peek(p) == '*' || peek(p) == '+' || peek(p) == '?') {
        char quantifier = peek(p++);
        size_t split = add_node(p->regex, REG_SPLIT);
        if (split == NIL) { set_error(p->regex, "out of memory"); return false; }
        RegexNode *n = &p->regex->nodes[split];
        n->out1 = out->start;
        if (quantifier == '*') {
            if (!patch(p->regex, out->out, split)) return false;
            out->start = split; out->out = split;
        } else if (quantifier == '+') {
            if (!patch(p->regex, out->out, split)) return false;
            out->out = split;
        } else {
            n->out2 = NIL;
            out->start = split;
            out->out = split;
        }
    }
    return true;
}

static bool parse_concatenation(Parser *p, struct Fragment *out) {
    if (!parse_repetition(p, out)) return false;
    while (p->position < p->length && peek(p) != ')' && peek(p) != '|') {
        struct Fragment next;
        if (!parse_repetition(p, &next)) return false;
        if (!patch(p->regex, out->out, next.start)) return false;
        out->out = next.out;
    }
    return true;
}

static bool parse_alternation(Parser *p, struct Fragment *out) {
    if (!parse_concatenation(p, out)) return false;
    while (peek(p) == '|') {
        ++p->position;
        struct Fragment right;
        if (!parse_concatenation(p, &right)) return false;
        size_t split = add_node(p->regex, REG_SPLIT);
        size_t join = add_node(p->regex, REG_EMPTY);
        if (split == NIL || join == NIL) { set_error(p->regex, "out of memory"); return false; }
        p->regex->nodes[split].out1 = out->start;
        p->regex->nodes[split].out2 = right.start;
        if (!patch(p->regex, out->out, join) || !patch(p->regex, right.out, join)) return false;
        out->start = split; out->out = join;
    }
    return true;
}

static wint_t fold_scalar(uint32_t cp) {
    if (cp > (uint32_t)WCHAR_MAX) return (wint_t)cp;
    return towlower((wint_t)cp);
}

static bool in_class(const Regex *r, const RegexNode *n, uint32_t cp) {
    bool found = false;
    if (n->class_kind == CLASS_DIGIT) {
        found = cp <= (uint32_t)WCHAR_MAX && iswdigit((wint_t)cp) != 0;
    } else if (n->class_kind == CLASS_WORD) {
        found = cp == '_' || (cp <= (uint32_t)WCHAR_MAX && iswalnum((wint_t)cp) != 0);
    } else if (n->class_kind == CLASS_SPACE) {
        found = cp <= (uint32_t)WCHAR_MAX && iswspace((wint_t)cp) != 0;
    }
    for (size_t i = 0; i < n->range_count; ++i) {
        RegexRange range = r->ranges[n->range_start + i];
        if (cp >= range.lo && cp <= range.hi) found = true;
        if (r->ignore_case) {
            uint32_t lower = (uint32_t)fold_scalar(cp);
            if (lower >= range.lo && lower <= range.hi) found = true;
            if (cp <= (uint32_t)WCHAR_MAX) {
                uint32_t upper = (uint32_t)towupper((wint_t)cp);
                if (upper >= range.lo && upper <= range.hi) found = true;
            }
        }
    }
    return n->negated ? !found : found;
}

static bool node_matches(const Regex *r, const RegexNode *n, uint32_t cp) {
    if (n->kind == REG_ANY) return cp != '\n';
    if (n->kind == REG_CLASS) return in_class(r, n, cp);
    if (n->kind == REG_CHAR) {
        if (cp == n->ch) return true;
        return r->ignore_case && fold_scalar(cp) == fold_scalar(n->ch);
    }
    return false;
}

/* Epsilon closure stores the earliest start byte offset for each NFA node.
   Revisit a node only if a better (earlier) start reaches it. */
static void add_closure(const Regex *r, size_t state, size_t start, size_t *starts) {
    if (state == NIL || state >= r->node_count || start >= starts[state]) return;
    starts[state] = start;
    const RegexNode *n = &r->nodes[state];
    if (n->kind == REG_SPLIT) {
        add_closure(r, n->out1, start, starts);
        add_closure(r, n->out2, start, starts);
    } else if (n->kind == REG_EMPTY) {
        add_closure(r, n->out1, start, starts);
    }
}

bool regex_compile(Regex *r, const unsigned char *pattern, size_t length, bool ignore_case) {
    memset(r, 0, sizeof(*r));
    r->ignore_case = ignore_case;
    if (!length) { set_error(r, "empty pattern"); return false; }
    Parser p = {pattern, length, 0, r};
    struct Fragment f;
    if (!parse_alternation(&p, &f) || p.position != length) {
        if (!r->error[0]) set_error(r, "invalid pattern");
        regex_free(r);
        return false;
    }
    size_t match_id = add_node(r, REG_MATCH);
    if (match_id == NIL || !patch(r, f.out, match_id)) {
        set_error(r, "out of memory");
        regex_free(r);
        return false;
    }
    r->start = f.start;
    return true;
}

void regex_free(Regex *r) {
    free(r->nodes);
    free(r->ranges);
    r->nodes = NULL; r->ranges = NULL;
    r->node_count = r->node_capacity = r->range_count = r->range_capacity = 0;
}

bool regex_search(const Regex *r, const unsigned char *text, size_t length, RegexMatch *match) {
    if (!r->node_count) return false;
    size_t *current = malloc(r->node_count * sizeof(*current));
    size_t *next = malloc(r->node_count * sizeof(*next));
    if (!current || !next) { free(current); free(next); return false; }
    for (size_t i = 0; i < r->node_count; ++i) current[i] = next[i] = SIZE_MAX;

    size_t pos = 0;
    for (;;) {
        add_closure(r, r->start, pos, current);
        for (size_t i = 0; i < r->node_count; ++i) {
            if (r->nodes[i].kind == REG_MATCH && current[i] != SIZE_MAX) {
                if (match) { match->begin = current[i]; match->end = pos; }
                free(current); free(next); return true;
            }
        }
        if (pos >= length) break;
        size_t used;
        uint32_t cp = utf8_next(text + pos, length - pos, &used);
        for (size_t i = 0; i < r->node_count; ++i) {
            if (current[i] != SIZE_MAX && node_matches(r, &r->nodes[i], cp))
                add_closure(r, r->nodes[i].out1, current[i], next);
        }
        size_t *tmp = current; current = next; next = tmp;
        for (size_t i = 0; i < r->node_count; ++i) next[i] = SIZE_MAX;
        pos += used;
    }
    free(current); free(next);
    return false;
}

const char *regex_error_message(const Regex *r) {
    return r->error[0] ? r->error : "unknown regex error";
}

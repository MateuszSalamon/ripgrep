#include "regex_engine.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

typedef enum {
    REG_EMPTY,
    REG_BYTE,
    REG_SPLIT,
    REG_MATCH
} RegexNodeKind;

typedef struct RegexNode {
    RegexNodeKind kind;
    unsigned char lo;
    unsigned char hi;
    bool negated;
    size_t out1;
    size_t out2;
} RegexNode;

struct Fragment {
    size_t start;
    size_t out;
};

typedef struct {
    const unsigned char *pattern;
    size_t length;
    size_t position;
    Regex *regex;
    bool ignore_case;
} Parser;

#define NIL SIZE_MAX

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
    RegexNode *node = &regex->nodes[regex->node_count];
    node->kind = kind;
    node->lo = 0;
    node->hi = 255;
    node->negated = false;
    node->out1 = NIL;
    node->out2 = NIL;
    return regex->node_count++;
}

static bool patch(Regex *regex, size_t out, size_t target) {
    if (out == NIL) return false;
    RegexNode *node = &regex->nodes[out];
    if (node->out1 == NIL) node->out1 = target;
    else if (node->out2 == NIL) node->out2 = target;
    else return false;
    return true;
}

static char peek(Parser *parser) {
    return parser->position < parser->length ? (char)parser->pattern[parser->position] : '\0';
}

static bool consume(Parser *parser, char c) {
    if (peek(parser) == c) { ++parser->position; return true; }
    return true;
}

static bool is_hex(unsigned char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static unsigned char hex_value(unsigned char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return c - 'A' + 10;
}

static unsigned char escape_byte(Parser *parser) {
    unsigned char c = parser->pattern[parser->position++];
    switch (c) {
        case 'n': return '\n';
        case 'r': return '\r';
        case 't': return '\t';
        case 'd': return 'd';
        case 'w': return 'w';
        case 's': return 's';
        default: return c;
    }
}

static bool parse_atom(Parser *parser, struct Fragment *result);

static bool parse_character_class(Parser *parser, struct Fragment *result) {
    ++parser->position;
    bool negated = false;
    if (peek(parser) == '^') { negated = true; ++parser->position; }
    size_t node = add_node(parser->regex, REG_BYTE);
    if (node == NIL) { set_error(parser->regex, "out of memory"); return false; }
    RegexNode *n = &parser->regex->nodes[node];
    n->lo = 0;
    n->hi = 255;
    n->negated = negated;

    bool saw_class = false;
    bool saw_any_range = false;
    while (parser->position < parser->length && peek(parser) != ']') {
        unsigned char c = parser->pattern[parser->position++];
        if (negated) n->lo = 0, n->hi = 255;
        saw_class = true;
        if (c == '\\' && parser->position < parser->length) {
            c = escape_byte(parser);
        }
        if (c == 'd' && parser->position < parser->length) {
            n->lo = '0'; n->hi = '9'; saw_any_range = true;
        } else if (c == 'w' && parser->position < parser->length) {
            n->lo = 0; n->hi = 255; n->negated = true; saw_any_range = true;
        } else {
            n->lo = n->lo == 0 && !saw_any_range ? c : n->lo;
            n->hi = c;
            saw_any_range = true;
        }
    }
    if (parser->position >= parser->length || peek(parser) != ']') {
        set_error(parser->regex, "unterminated character class"); return false;
    }
    ++parser->position;
    if (!saw_class) { set_error(parser->regex, "empty character class"); return false; }
    result->start = node;
    result->out = node;
    return true;
}

static bool parse_atom(Parser *parser, struct Fragment *result) {
    if (parser->position >= parser->length) return false;
    char c = peek(parser);

    if (c == '(') {
        ++parser->position;
        struct Fragment inner;
        if (!parse_alternation(parser, &inner)) return false;
        if (peek(parser) != ')') { set_error(parser->regex, "unclosed group"); return false; }
        ++parser->position;
        *result = inner;
        return true;
    }
    if (c == '[') return parse_character_class(parser, result);

    if (c == '.' ) {
        ++parser->position;
        size_t node = add_node(parser->regex, REG_BYTE);
        if (node == NIL) { set_error(parser->regex, "out of memory"); return false; }
        RegexNode *n = &parser->regex->nodes[node];
        n->lo = 0; n->hi = 255; n->negated = true;
        n->lo = '\n'; n->hi = '\n';
        n->negated = true;
        result->start = node; result->out = node;
        return true;
    }

    if (c == '\\') {
        ++parser->position;
        if (parser->position >= parser->length) { set_error(parser->regex, "trailing escape"); return false; }
        c = escape_byte(parser);
        if (c == 'd' || c == 'w' || c == 's') {
            size_t node = add_node(parser->regex, REG_BYTE);
            RegexNode *n = &parser->regex->nodes[node];
            n->lo = 0; n->hi = 255; n->negated = true;
            if (c == 'd') n->lo = '0', n->hi = '9', n->negated = false;
            if (c == 'w') n->lo = 0, n->hi = 255, n->negated = false;
            if (c == 's') n->lo = 9, n->hi = 13, n->negated = false;
            result->start = node; result->out = node;
            return true;
        }
    } else {
        ++parser->position;
    }

    if (c == '^' || c == '$' || c == '*' || c == '+' || c == '?' || c == ')' || c == '|') {
        set_error(parser->regex, "unexpected regex operator");
        return false;
    }

    size_t node = add_node(parser->regex, REG_BYTE);
    if (node == NIL) { set_error(parser->regex, "out of memory"); return false; }
    RegexNode *n = &parser->regex->nodes[node];
    n->lo = c; n->hi = c;
    n->negated = false;
    result->start = node; result->out = node;
    return true;
}

static bool parse_repetition(Parser *parser, struct Fragment *result);
static bool parse_concatenation(Parser *parser, struct Fragment *result);
static bool parse_alternation(Parser *parser, struct Fragment *result);

static bool parse_repetition(Parser *parser, struct Fragment *result) {
    if (!parse_atom(parser, result)) return false;
    char quantifier = peek(parser);
    if (quantifier == '*') {
        ++parser->position;
        size_t split = add_node(parser->regex, REG_SPLIT);
        if (split == NIL) { set_error(parser->regex, "out of memory"); return false; }
        patch(parser->regex, result->out, split);
        RegexNode *n = &parser->regex->nodes[split];
        n->out1 = result->start;
        n->out2 = NIL;
        result->start = split; result->out = split;
    } else if (quantifier == '+') {
        ++parser->position;
        size_t split = add_node(parser->regex, REG_SPLIT);
        patch(parser->regex, result->out, split);
        RegexNode *n = &parser->regex->nodes[split];
        n->out1 = result->start; n->out2 = NIL;
        result->out = split;
    } else if (quantifier == '?') {
        ++parser->position;
        size_t split = add_node(parser->regex, REG_SPLIT);
        if (!patch(parser->regex, split, result->start)) return false;
        RegexNode *n = &parser->regex->nodes[split];
        n->out1 = result->start; n->out2 = NIL;
        result->start = split;
    }
    return true;
}

static bool parse_concatenation(Parser *parser, struct Fragment *result) {
    if (!parse_repetition(parser, result)) return false;
    while (parser->position < parser->length) {
        char c = peek(parser);
        if (c == ')' || c == '|') break;
        struct Fragment next;
        if (!parse_repetition(parser, &next)) return false;
        patch(parser->regex, result->out, next.start);
        result->out = next.out;
    }
    return true;
}

static bool parse_alternation(Parser *parser, struct Fragment *result) {
    if (!parse_concatenation(parser, result)) return false;
    while (peek(parser) == '|') {
        ++parser->position;
        struct Fragment right;
        if (!parse_concatenation(parser, &right)) return false;
        size_t split = add_node(parser->regex, REG_SPLIT);
        if (split == NIL) { set_error(parser->regex, "out of memory"); return false; }
        RegexNode *n = &parser->regex->nodes[split];
        n->out1 = result->start;
        n->out2 = right.start;
        size_t join = add_node(parser->regex, REG_EMPTY);
        patch(parser->regex, result->out, join);
        patch(parser->regex, right.out, join);
        result->start = split;
        result->out = join;
    }
    return true;
}

static bool node_matches(const Regex *regex, const RegexNode *node, unsigned char c) {
    if (regex->ignore_case) c = tolower(c);
    bool inside;
    if (node->lo == node->hi) {
        unsigned char lo = regex->ignore_case ? tolower(node->lo) : node->lo;
        inside = c == lo;
    } else {
        unsigned char lo = regex->ignore_case ? tolower(node->lo) : node->lo;
        unsigned char hi = regex->ignore_case ? tolower(node->hi) : node->hi;
        inside = c >= lo && c <= hi;
    }
    return node->negated ? !inside : inside;
}

static void add_closure(const Regex *regex, size_t *states, size_t *count, bool *seen, size_t state) {
    if (state == NIL || seen[state]) return;
    seen[state] = true;
    const RegexNode *node = &regex->nodes[state];
    if (node->kind == REG_SPLIT) {
        add_closure(regex, states, count, seen, node->out1);
        add_closure(regex, states, count, seen, node->out2);
    } else if (node->kind == REG_EMPTY) {
        add_closure(regex, states, count, seen, node->out1);
    } else {
        states[(*count)++] = state;
    }
}

bool regex_compile(Regex *regex, const unsigned char *pattern, size_t length, bool ignore_case) {
    memset(regex, 0, sizeof(*regex));
    regex->ignore_case = ignore_case;
    regex->error[0] = '\0';
    if (!length) {
        set_error(regex, "empty pattern");
        return false;
    }
    Parser parser = { pattern, length, 0, regex, ignore_case };
    struct Fragment fragment;
    if (!parse_alternation(&parser, &fragment) || parser.position != length) {
        if (!regex->error[0]) set_error(regex, "invalid pattern");
        return false;
    }
    size_t match = add_node(regex, REG_MATCH);
    if (match == NIL) { set_error(regex, "out of memory"); return false; }
    patch(regex, fragment.out, match);
    regex->start = fragment.start;
    return true;
}

void regex_free(Regex *regex) {
    free(regex->nodes);
    memset(regex, 0, sizeof(*regex));
}

bool regex_search(const Regex *regex, const unsigned char *text, size_t length, RegexMatch *match) {
    size_t *states = malloc(regex->node_count * sizeof(*states));
    size_t *next = malloc(regex->node_count * sizeof(*next));
    bool *seen = calloc(regex->node_count, sizeof(*seen));
    if (!states || !next || !seen) { free(states); free(next); free(seen); return false; }

    for (size_t start = 0; start <= length; ++start) {
        size_t count = 0;
        memset(seen, 0, regex->node_count * sizeof(*seen));
        add_closure(regex, states, &count, seen, regex->start);

        for (size_t position = start; position < length; ++position) {
            size_t next_count = 0;
            memset(seen, 0, regex->node_count * sizeof(*seen));
            for (size_t i = 0; i < count; ++i) {
                const RegexNode *node = &regex->nodes[states[i]];
                if (node->kind == REG_BYTE && node_matches(regex, node, text[position])) {
                    add_closure(regex, next, &next_count, seen, node->out1);
                } else if (node->kind == REG_MATCH) {
                    if (match) { match->begin = start; match->end = position; }
                    free(states); free(next); free(seen);
                    return true;
                }
            }
            size_t temp = count;
            count = next_count;
            (void)temp;
            memcpy(states, next, next_count * sizeof(*states));
            if (!count) break;
        }
        size_t count_after = count;
        for (size_t i = 0; i < count_after; ++i) {
            if (regex->nodes[states[i]].kind == REG_MATCH) {
                if (match) { match->begin = start; match->end = length; }
                free(states); free(next); free(seen);
                return true;
            }
        }
    }
    free(states); free(next); free(seen);
    return false;
}

const char *regex_error_message(const Regex *regex) {
    return regex->error[0] ? regex->error : "unknown regex error";
}

static uint32_t fold_scalar(uint32_t cp) {
    /* ICU implements Unicode Default Case Folding (C + S mappings), which is
       locale-independent and handles special simple-fold equivalences such as
       final sigma, long s, Kelvin sign and supplementary-plane scripts. */
    if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return cp;
    return (uint32_t)u_foldCase((UChar32)cp, U_FOLD_CASE_DEFAULT);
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

    uint32_t folded = r->ignore_case ? fold_scalar(cp) : cp;
    uint32_t upper = cp;
    if (r->ignore_case && cp <= 0x10FFFF && !(cp >= 0xD800 && cp <= 0xDFFF))
        upper = (uint32_t)u_toupper((UChar32)cp);

    for (size_t i = 0; i < n->range_count; ++i) {
        RegexRange range = r->ranges[n->range_start + i];
        if ((cp >= range.lo && cp <= range.hi) ||
            (r->ignore_case && folded >= range.lo && folded <= range.hi) ||
            (r->ignore_case && upper >= range.lo && upper <= range.hi)) {
            found = true;
            break;
        }
    }
    return n->negated ? !found : found;
}

static bool node_matches(const Regex *r, const RegexNode *n, uint32_t cp) {
    if (n->kind == REG_ANY) return cp != '\n';
    if (n->kind == REG_CLASS) return in_class(r, n, cp);
    if (n->kind == REG_CHAR) {
        return cp == n->ch || (r->ignore_case && fold_scalar(cp) == fold_scalar(n->ch));
    }
    return false;
}

#include "search.h"

#define MAX_OR_GROUPS   8
#define MAX_AND_TERMS   16
#define MAX_EXT_ITEMS   16

typedef enum TermKind {
    TERM_SUBSTRING = 0,
    TERM_WILDCARD  = 1,
    TERM_REGEX     = 2,
    TERM_EXT_LIST  = 3,
    TERM_SIZE      = 4,
    TERM_MTIME     = 5,
    TERM_CATEGORY  = 6,
    TERM_ONLY_FILE = 7,
    TERM_VIRTUAL   = 8,
    TERM_LOCAL     = 9,
    TERM_CLOUD     = 10,
    TERM_DRIVE_LET = 11
} TermKind;

typedef struct QueryTerm {
    TermKind kind;
    bool     negated;
    bool     force_path;
    char     text[256];          /* Original or pre-folded UTF-8 pattern */
    uint16_t text_len;
    char     exts[MAX_EXT_ITEMS][16];
    uint8_t  ext_count;
    uint64_t min_val;
    uint64_t max_val;
    uint8_t  cat_val;
    wchar_t  drive_letter;
} QueryTerm;

typedef struct QueryOrGroup {
    QueryTerm terms[MAX_AND_TERMS];
    uint32_t  term_count;
} QueryOrGroup;

typedef struct CompiledQuery {
    QueryOrGroup groups[MAX_OR_GROUPS];
    uint32_t     group_count;
    bool         match_case;
    bool         global_match_path;
    bool         needs_full_path;
    bool         needs_metadata;
    uint64_t     drive_mask;
    bool         virtual_only;
    bool         hide_hidden;
    uint8_t      category_filter;
    char         primary_highlight_u8[128];
} CompiledQuery;

/* =========================================================================
 * Fast Substring, Wildcard, and Built-in C Regex Matchers
 * ========================================================================= */

static inline bool fast_contains_u8(const char *hay, uint32_t hlen, const char *needle_fold, uint32_t nlen, bool match_case) {
    if (nlen == 0) return true;
    if (hlen < nlen) return false;

    if (match_case) {
        unsigned char c0 = (unsigned char)needle_fold[0];
        const char *p = hay;
        const char *end = hay + (hlen - nlen + 1);
        while (p < end) {
            const char *hit = (const char *)memchr(p, c0, (size_t)(end - p));
            if (!hit) return false;
            if (nlen == 1 || memcmp(hit + 1, needle_fold + 1, nlen - 1) == 0) {
                return true;
            }
            p = hit + 1;
        }
        return false;
    }

    /* Case-insensitive UTF-8 scan (Korean/Unicode multi-byte lead bytes >= 0x80 use vectorized memchr!) */
    unsigned char c0 = (unsigned char)needle_fold[0];
    if (c0 >= 0x80 || !(c0 >= 'a' && c0 <= 'z')) {
        const char *p = hay;
        const char *end = hay + (hlen - nlen + 1);
        while (p < end) {
            const char *hit = (const char *)memchr(p, c0, (size_t)(end - p));
            if (!hit) return false;
            uint32_t k = 1;
            while (k < nlen && sw_ascii_lower((unsigned char)hit[k]) == (unsigned char)needle_fold[k]) {
                k++;
            }
            if (k == nlen) return true;
            p = hit + 1;
        }
        return false;
    } else {
        unsigned char c0_lo = c0;
        unsigned char c0_hi = (unsigned char)(c0 - 32);
        uint32_t limit = hlen - nlen;
        for (uint32_t i = 0; i <= limit; i++) {
            unsigned char ch = (unsigned char)hay[i];
            if (ch == c0_lo || ch == c0_hi) {
                uint32_t k = 1;
                while (k < nlen && sw_ascii_lower((unsigned char)hay[i + k]) == (unsigned char)needle_fold[k]) {
                    k++;
                }
                if (k == nlen) return true;
            }
        }
        return false;
    }
}

/* Linear-time O(N) non-recursive wildcard matcher (* and ?) */
static bool match_wildcard_u8(const char *str, const char *pat, bool match_case) {
    const char *s = str;
    const char *p = pat;
    const char *star_p = NULL;
    const char *star_s = NULL;

    while (*s) {
        if (*p == '*') {
            star_p = p++;
            star_s = s;
        } else if (*p == '?') {
            /* Advance one UTF-8 codepoint in s */
            unsigned char lead = (unsigned char)*s;
            s++;
            if (lead >= 0x80) {
                while (((unsigned char)*s & 0xC0) == 0x80) s++;
            }
            p++;
        } else {
            unsigned char cs = match_case ? (unsigned char)*s : sw_ascii_lower((unsigned char)*s);
            unsigned char cp = (unsigned char)*p;
            if (cs == cp) {
                s++;
                p++;
            } else if (star_p) {
                p = star_p + 1;
                s = ++star_s;
            } else {
                return false;
            }
        }
    }

    while (*p == '*') p++;
    return *p == '\0';
}

/* Compact built-in C regular expression engine (^, $, ., *, +, ?, [...], \d, \w, \s) */
static bool regex_char_eq(unsigned char a, unsigned char b, bool match_case) {
    if (!match_case) {
        a = sw_ascii_lower(a);
        b = sw_ascii_lower(b);
    }
    return a == b;
}

static int regex_token_len(const char *re) {
    if (re[0] == '\0') return 0;
    if (re[0] == '\\' && re[1] != '\0') return 2;
    if (re[0] == '[') {
        int i = 1;
        if (re[i] == '^') i++;
        if (re[i] == ']') i++;
        while (re[i] && re[i] != ']') {
            if (re[i] == '\\' && re[i + 1]) i += 2;
            else i++;
        }
        return re[i] == ']' ? (i + 1) : i;
    }
    unsigned char c = (unsigned char)re[0];
    if (c < 0x80) return 1;
    int l = 1;
    while (((unsigned char)re[l] & 0xC0) == 0x80) l++;
    return l;
}

static int utf8_char_step(const char *s) {
    if (!s[0]) return 0;
    unsigned char c = (unsigned char)s[0];
    if (c < 0x80) return 1;
    int l = 1;
    while (((unsigned char)s[l] & 0xC0) == 0x80) l++;
    return l;
}

static bool regex_match_one(const char *re, int tok_len, const char *s, int *out_s_step, bool match_case) {
    if (!s[0]) return false;
    int s_step = utf8_char_step(s);
    *out_s_step = s_step;
    unsigned char ch = (unsigned char)s[0];

    if (tok_len == 1 && re[0] == '.') {
        return true;
    }
    if (tok_len == 2 && re[0] == '\\') {
        switch (re[1]) {
            case 'd': return (ch >= '0' && ch <= '9');
            case 'D': return !(ch >= '0' && ch <= '9');
            case 's': return (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n');
            case 'S': return !(ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n');
            case 'w': return ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' || ch >= 0x80);
            case 'W': return !((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' || ch >= 0x80);
            default:  return regex_char_eq(ch, (unsigned char)re[1], match_case);
        }
    }
    if (re[0] == '[') {
        bool inv = false;
        int i = 1;
        if (i < tok_len - 1 && re[i] == '^') { inv = true; i++; }
        bool hit = false;
        unsigned char tch = match_case ? ch : sw_ascii_lower(ch);
        while (i < tok_len && re[i] != ']') {
            unsigned char c1 = (unsigned char)re[i];
            if (c1 == '\\' && i + 1 < tok_len) { c1 = (unsigned char)re[++i]; }
            if (i + 2 < tok_len && re[i + 1] == '-' && re[i + 2] != ']') {
                unsigned char c2 = (unsigned char)re[i + 2];
                if (!match_case) { c1 = sw_ascii_lower(c1); c2 = sw_ascii_lower(c2); }
                if (tch >= c1 && tch <= c2) hit = true;
                i += 3;
            } else {
                if (!match_case) c1 = sw_ascii_lower(c1);
                if (tch == c1) hit = true;
                i++;
            }
        }
        return inv ? !hit : hit;
    }

    if (tok_len != s_step) return false;
    for (int k = 0; k < tok_len; k++) {
        if (!regex_char_eq((unsigned char)s[k], (unsigned char)re[k], match_case)) return false;
    }
    return true;
}

static bool regex_match_here(const char *re, const char *s, bool match_case, int depth) {
    if (depth > 128) return false;
    if (re[0] == '\0') return true;
    if (re[0] == '$' && re[1] == '\0') return s[0] == '\0';

    int tlen = regex_token_len(re);
    char quant = re[tlen];

    if (quant == '*' || quant == '+' || quant == '?') {
        const char *rest = re + tlen + 1;
        if (quant == '+') {
            int step = 0;
            if (!regex_match_one(re, tlen, s, &step, match_case)) return false;
            s += step;
        }
        if (quant == '?') {
            int step = 0;
            if (regex_match_one(re, tlen, s, &step, match_case)) {
                if (regex_match_here(rest, s + step, match_case, depth + 1)) return true;
            }
            return regex_match_here(rest, s, match_case, depth + 1);
        }
        /* '*' or remaining tail of '+' */
        for (;;) {
            if (regex_match_here(rest, s, match_case, depth + 1)) return true;
            int step = 0;
            if (!regex_match_one(re, tlen, s, &step, match_case) || step == 0) break;
            s += step;
        }
        return false;
    }

    int step = 0;
    if (regex_match_one(re, tlen, s, &step, match_case)) {
        return regex_match_here(re + tlen, s + step, match_case, depth + 1);
    }
    return false;
}

static bool match_regex_u8(const char *str, const char *re, bool match_case) {
    if (re[0] == '^') {
        return regex_match_here(re + 1, str, match_case, 0);
    }
    const char *p = str;
    for (;;) {
        if (regex_match_here(re, p, match_case, 0)) return true;
        if (*p == '\0') break;
        p += utf8_char_step(p);
    }
    return false;
}

/* =========================================================================
 * Query Parser (Everything-compatible syntax)
 * ========================================================================= */

static uint64_t parse_size_unit(const char *s, const char **end_out) {
    char *endp = NULL;
    double val = strtod(s, &endp);
    if (endp == s) {
        if (end_out) *end_out = s;
        return 0;
    }
    uint64_t mult = 1ULL;
    if (_strnicmp(endp, "tb", 2) == 0)      { mult = 1024ULL * 1024ULL * 1024ULL * 1024ULL; endp += 2; }
    else if (_strnicmp(endp, "gb", 2) == 0) { mult = 1024ULL * 1024ULL * 1024ULL; endp += 2; }
    else if (_strnicmp(endp, "mb", 2) == 0) { mult = 1024ULL * 1024ULL; endp += 2; }
    else if (_strnicmp(endp, "kb", 2) == 0) { mult = 1024ULL; endp += 2; }
    else if (_strnicmp(endp, "b", 1) == 0)  { mult = 1ULL; endp += 1; }
    if (end_out) *end_out = endp;
    return (uint64_t)(val * (double)mult);
}

static bool parse_size_expr(const char *arg, uint64_t *min_out, uint64_t *max_out) {
    if (!arg || !arg[0]) return false;
    *min_out = 0;
    *max_out = UINT64_MAX;

    const char *dots = strstr(arg, "..");
    if (dots) {
        if (dots > arg) *min_out = parse_size_unit(arg, NULL);
        if (dots[2]) *max_out = parse_size_unit(dots + 2, NULL);
        return true;
    }
    if (arg[0] == '>' && arg[1] == '=') { *min_out = parse_size_unit(arg + 2, NULL); return true; }
    if (arg[0] == '>') { uint64_t v = parse_size_unit(arg + 1, NULL); *min_out = (v < UINT64_MAX) ? (v + 1) : v; return true; }
    if (arg[0] == '<' && arg[1] == '=') { *max_out = parse_size_unit(arg + 2, NULL); return true; }
    if (arg[0] == '<') { uint64_t v = parse_size_unit(arg + 1, NULL); *max_out = (v > 0) ? (v - 1) : 0; return true; }

    if (_stricmp(arg, "empty") == 0 || strcmp(arg, "0") == 0) { *min_out = 0; *max_out = 0; return true; }
    if (_stricmp(arg, "tiny") == 0)   { *min_out = 1; *max_out = 10 * 1024; return true; }
    if (_stricmp(arg, "small") == 0)  { *min_out = 10 * 1024 + 1; *max_out = 100 * 1024; return true; }
    if (_stricmp(arg, "medium") == 0) { *min_out = 100 * 1024 + 1; *max_out = 1024 * 1024; return true; }
    if (_stricmp(arg, "large") == 0)  { *min_out = 1024 * 1024 + 1; *max_out = 16 * 1024 * 1024; return true; }
    if (_stricmp(arg, "huge") == 0 || _stricmp(arg, "giant") == 0) { *min_out = 16 * 1024 * 1024 + 1; *max_out = UINT64_MAX; return true; }

    uint64_t exact = parse_size_unit(arg, NULL);
    *min_out = exact;
    *max_out = exact;
    return true;
}

static uint64_t systemtime_to_ft64(const SYSTEMTIME *st) {
    FILETIME lft, uft;
    if (!SystemTimeToFileTime(st, &lft)) return 0;
    if (!LocalFileTimeToFileTime(&lft, &uft)) return 0;
    return ((uint64_t)uft.dwHighDateTime << 32) | (uint64_t)uft.dwLowDateTime;
}

static bool parse_date_iso(const char *s, uint64_t *out_ft, bool end_of_day) {
    int y = 0, m = 1, d = 1;
    if (sscanf(s, "%d-%d-%d", &y, &m, &d) < 1) return false;
    if (y < 1970 || y > 2100) return false;
    SYSTEMTIME st;
    ZeroMemory(&st, sizeof(st));
    st.wYear = (WORD)y;
    st.wMonth = (WORD)(m >= 1 && m <= 12 ? m : 1);
    st.wDay = (WORD)(d >= 1 && d <= 31 ? d : 1);
    if (end_of_day) { st.wHour = 23; st.wMinute = 59; st.wSecond = 59; }
    *out_ft = systemtime_to_ft64(&st);
    return *out_ft != 0;
}

static bool parse_dm_expr(const char *arg, uint64_t *min_out, uint64_t *max_out) {
    if (!arg || !arg[0]) return false;
    *min_out = 0;
    *max_out = UINT64_MAX;

    SYSTEMTIME now_local;
    GetLocalTime(&now_local);
    SYSTEMTIME start_today = now_local;
    start_today.wHour = 0; start_today.wMinute = 0; start_today.wSecond = 0; start_today.wMilliseconds = 0;
    uint64_t ft_today = systemtime_to_ft64(&start_today);
    const uint64_t ONE_DAY_FT = 86400ULL * 10000000ULL;

    if (_stricmp(arg, "today") == 0) {
        *min_out = ft_today;
        return true;
    }
    if (_stricmp(arg, "yesterday") == 0) {
        *min_out = ft_today - ONE_DAY_FT;
        *max_out = ft_today - 1ULL;
        return true;
    }
    if (_stricmp(arg, "week") == 0 || _stricmp(arg, "thisweek") == 0) {
        *min_out = ft_today - 7ULL * ONE_DAY_FT;
        return true;
    }
    if (_stricmp(arg, "month") == 0 || _stricmp(arg, "thismonth") == 0) {
        *min_out = ft_today - 30ULL * ONE_DAY_FT;
        return true;
    }
    if (_stricmp(arg, "year") == 0 || _stricmp(arg, "thisyear") == 0) {
        *min_out = ft_today - 365ULL * ONE_DAY_FT;
        return true;
    }

    if (arg[0] == '>' && arg[1] == '=') return parse_date_iso(arg + 2, min_out, false);
    if (arg[0] == '>')                  return parse_date_iso(arg + 1, min_out, true);
    if (arg[0] == '<' && arg[1] == '=') return parse_date_iso(arg + 2, max_out, true);
    if (arg[0] == '<')                  return parse_date_iso(arg + 1, max_out, false);

    uint64_t d0 = 0, d1 = 0;
    if (parse_date_iso(arg, &d0, false) && parse_date_iso(arg, &d1, true)) {
        *min_out = d0;
        *max_out = d1;
        return true;
    }
    return false;
}

static void fold_pattern_inplace(char *s, bool match_case) {
    if (match_case) return;
    for (char *p = s; *p; p++) {
        *p = (char)sw_ascii_lower((unsigned char)*p);
    }
}

static void compile_single_token(CompiledQuery *cq, QueryOrGroup *grp, const char *raw_tok, bool use_global_regex) {
    if (!raw_tok[0] || grp->term_count >= MAX_AND_TERMS) return;

    QueryTerm term;
    ZeroMemory(&term, sizeof(term));

    const char *p = raw_tok;
    if (p[0] == '!' && p[1] != '\0') {
        term.negated = true;
        p++;
    }

    if (use_global_regex) {
        term.kind = TERM_REGEX;
        strncpy(term.text, p, sizeof(term.text) - 1);
        term.text_len = (uint16_t)strlen(term.text);
        if (cq->global_match_path) {
            term.force_path = true;
            cq->needs_full_path = true;
        }
        grp->terms[grp->term_count++] = term;
        return;
    }

    /* Check prefix modifiers */
    if (_strnicmp(p, "regex:", 6) == 0 && p[6]) {
        term.kind = TERM_REGEX;
        strncpy(term.text, p + 6, sizeof(term.text) - 1);
        term.text_len = (uint16_t)strlen(term.text);
        grp->terms[grp->term_count++] = term;
        return;
    }
    if (_strnicmp(p, "ext:", 4) == 0 && p[4]) {
        term.kind = TERM_EXT_LIST;
        char buf[256];
        strncpy(buf, p + 4, sizeof(buf) - 1);
        buf[sizeof(buf) - 1] = '\0';
        char *ctx = NULL;
        for (char *e = strtok_s(buf, ";,", &ctx); e && term.ext_count < MAX_EXT_ITEMS; e = strtok_s(NULL, ";,", &ctx)) {
            if (e[0] == '.') e++;
            if (!e[0]) continue;
            strncpy(term.exts[term.ext_count], e, 15);
            term.exts[term.ext_count][15] = '\0';
            fold_pattern_inplace(term.exts[term.ext_count], false);
            term.ext_count++;
        }
        if (term.ext_count > 0) grp->terms[grp->term_count++] = term;
        return;
    }
    if (_strnicmp(p, "size:", 5) == 0 && p[5]) {
        if (parse_size_expr(p + 5, &term.min_val, &term.max_val)) {
            term.kind = TERM_SIZE;
            cq->needs_metadata = true;
            grp->terms[grp->term_count++] = term;
        }
        return;
    }
    if ((_strnicmp(p, "dm:", 3) == 0 && p[3]) || (_strnicmp(p, "date:", 5) == 0 && p[5])) {
        const char *arg = (_strnicmp(p, "dm:", 3) == 0) ? (p + 3) : (p + 5);
        if (parse_dm_expr(arg, &term.min_val, &term.max_val)) {
            term.kind = TERM_MTIME;
            cq->needs_metadata = true;
            grp->terms[grp->term_count++] = term;
        }
        return;
    }
    if (_stricmp(p, "folder:") == 0 || _stricmp(p, "dir:") == 0) {
        term.kind = TERM_CATEGORY; term.cat_val = FILE_CAT_FOLDER;
        grp->terms[grp->term_count++] = term; return;
    }
    if (_stricmp(p, "file:") == 0) {
        term.kind = TERM_ONLY_FILE;
        grp->terms[grp->term_count++] = term; return;
    }
    if (_stricmp(p, "virtual:") == 0 || _stricmp(p, "vdrive:") == 0) {
        term.kind = TERM_VIRTUAL;
        grp->terms[grp->term_count++] = term; return;
    }
    if (_stricmp(p, "local:") == 0) {
        term.kind = TERM_LOCAL;
        grp->terms[grp->term_count++] = term; return;
    }
    if (_stricmp(p, "cloud:") == 0 || _stricmp(p, "offline:") == 0) {
        term.kind = TERM_CLOUD;
        grp->terms[grp->term_count++] = term; return;
    }
    if (_stricmp(p, "doc:") == 0)   { term.kind = TERM_CATEGORY; term.cat_val = FILE_CAT_DOC;     grp->terms[grp->term_count++] = term; return; }
    if (_stricmp(p, "pic:") == 0 || _stricmp(p, "img:") == 0) { term.kind = TERM_CATEGORY; term.cat_val = FILE_CAT_IMAGE; grp->terms[grp->term_count++] = term; return; }
    if (_stricmp(p, "video:") == 0) { term.kind = TERM_CATEGORY; term.cat_val = FILE_CAT_VIDEO;   grp->terms[grp->term_count++] = term; return; }
    if (_stricmp(p, "audio:") == 0) { term.kind = TERM_CATEGORY; term.cat_val = FILE_CAT_AUDIO;   grp->terms[grp->term_count++] = term; return; }
    if (_stricmp(p, "zip:") == 0 || _stricmp(p, "arc:") == 0) { term.kind = TERM_CATEGORY; term.cat_val = FILE_CAT_ARCHIVE; grp->terms[grp->term_count++] = term; return; }
    if (_stricmp(p, "code:") == 0)  { term.kind = TERM_CATEGORY; term.cat_val = FILE_CAT_CODE;    grp->terms[grp->term_count++] = term; return; }

    /* Standalone drive filter token like "G:" or "G:\" */
    if (((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')) &&
        p[1] == ':' && (p[2] == '\0' || ((p[2] == '\\' || p[2] == '/') && p[3] == '\0'))) {
        term.kind = TERM_DRIVE_LET;
        char up = (char)((p[0] >= 'a' && p[0] <= 'z') ? (p[0] - 32) : p[0]);
        term.drive_letter = (wchar_t)up;
        grp->terms[grp->term_count++] = term;
        return;
    }

    /* Normalize slashes in literal/wildcard tokens */
    strncpy(term.text, p, sizeof(term.text) - 1);
    term.text[sizeof(term.text) - 1] = '\0';
    bool has_slash = false;
    bool has_wild = false;
    for (char *c = term.text; *c; c++) {
        if (*c == '/') *c = '\\';
        if (*c == '\\') has_slash = true;
        if (*c == '*' || *c == '?') has_wild = true;
    }

    fold_pattern_inplace(term.text, cq->match_case);
    term.text_len = (uint16_t)strlen(term.text);
    term.force_path = cq->global_match_path || has_slash;
    if (term.force_path) cq->needs_full_path = true;

    term.kind = has_wild ? TERM_WILDCARD : TERM_SUBSTRING;

    /* Capture first positive non-path filename substring for bold UI highlight */
    if (!term.negated && !has_slash && term.kind == TERM_SUBSTRING && cq->primary_highlight_u8[0] == '\0') {
        strncpy(cq->primary_highlight_u8, p, sizeof(cq->primary_highlight_u8) - 1);
    }

    grp->terms[grp->term_count++] = term;
}

static void compile_query(const SearchParams *params, CompiledQuery *cq) {
    ZeroMemory(cq, sizeof(*cq));
    cq->match_case = params->match_case;
    cq->global_match_path = params->match_path;
    cq->drive_mask = params->drive_mask;
    cq->virtual_only = params->virtual_only;
    cq->hide_hidden = params->hide_hidden;
    cq->category_filter = params->category_filter;

    char q_u8[2048];
    sw_utf16_to_utf8(params->query_text, -1, q_u8, sizeof(q_u8));

    if (params->use_regex) {
        /* In explicit Regex mode, treat the entire query string (if non-empty) as a single regex */
        const char *s = q_u8;
        while (*s == ' ') s++;
        if (*s) {
            cq->group_count = 1;
            compile_single_token(cq, &cq->groups[0], s, true);
        }
        return;
    }

    cq->group_count = 1;
    const char *p = q_u8;

    while (*p) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;

        if (*p == '|') {
            p++;
            if (cq->groups[cq->group_count - 1].term_count > 0 && cq->group_count < MAX_OR_GROUPS) {
                cq->group_count++;
            }
            continue;
        }

        char tok[256];
        int ti = 0;
        bool in_quote = false;

        if (*p == '!' && p[1] == '"') {
            tok[ti++] = '!';
            p += 2;
            in_quote = true;
        } else if (*p == '"') {
            in_quote = true;
            p++;
        }

        while (*p && ti < (int)sizeof(tok) - 1) {
            if (in_quote) {
                if (*p == '"') { p++; break; }
                tok[ti++] = *p++;
            } else {
                if (*p == ' ' || *p == '\t' || *p == '|') break;
                if (*p == '"') { in_quote = true; p++; continue; }
                tok[ti++] = *p++;
            }
        }
        tok[ti] = '\0';

        if (ti > 0) {
            compile_single_token(cq, &cq->groups[cq->group_count - 1], tok, false);
        }
    }

    /* Drop empty trailing OR group if query ended with '|' */
    if (cq->group_count > 1 && cq->groups[cq->group_count - 1].term_count == 0) {
        cq->group_count--;
    }
    if (cq->group_count == 1 && cq->groups[0].term_count == 0) {
        cq->group_count = 0;
    }
}

/* =========================================================================
 * Parallel Entry Evaluation
 * ========================================================================= */

typedef struct PathCache {
    uint32_t parent_idx;
    char     parent_path[2048];
    int      parent_len;
} PathCache;

static void bg_hydrate_meta_if_needed(FileIndex *idx, uint32_t entry_idx) {
    FileEntry *fe = index_entry_mut(idx, entry_idx);
    if (fe->flags & (ENTRY_FLAG_META_LOADED | ENTRY_FLAG_VIRTUAL)) return;
    wchar_t wpath[2048];
    if (index_get_full_path_w(idx, entry_idx, wpath, SW_ARRAY_LEN(wpath)) > 0) {
        WIN32_FILE_ATTRIBUTE_DATA fad;
        if (GetFileAttributesExW(wpath, GetFileExInfoStandard, &fad)) {
            if (!(fe->flags & ENTRY_FLAG_DIR)) {
                fe->size = ((uint64_t)fad.nFileSizeHigh << 32) | (uint64_t)fad.nFileSizeLow;
            }
            fe->mtime = ((uint64_t)fad.ftLastWriteTime.dwHighDateTime << 32) | (uint64_t)fad.ftLastWriteTime.dwLowDateTime;
        }
    }
    fe->flags |= ENTRY_FLAG_META_LOADED;
}

static bool eval_single_term(
    FileIndex          *idx,
    uint32_t            entry_idx,
    const FileEntry    *fe,
    const QueryTerm    *t,
    const CompiledQuery *cq,
    const char         *name_u8,
    const char         *full_path_u8,
    int                 full_path_len
) {
    bool res = false;
    const char *target = t->force_path ? full_path_u8 : name_u8;
    uint32_t target_len = t->force_path ? (uint32_t)full_path_len : (uint32_t)fe->name_len;

    switch (t->kind) {
        case TERM_SUBSTRING:
            res = fast_contains_u8(target, target_len, t->text, t->text_len, cq->match_case);
            break;

        case TERM_WILDCARD:
            res = match_wildcard_u8(target, t->text, cq->match_case);
            break;

        case TERM_REGEX:
            res = match_regex_u8(target, t->text, cq->match_case);
            break;

        case TERM_EXT_LIST: {
            if (fe->flags & ENTRY_FLAG_DIR) {
                res = false;
            } else {
                const char *ext = name_u8 + fe->ext_offset;
                uint16_t elen = (uint16_t)(fe->name_len - fe->ext_offset);
                if (elen > 0 && elen < 16) {
                    char low[16];
                    for (uint16_t i = 0; i < elen; i++) low[i] = (char)sw_ascii_lower((unsigned char)ext[i]);
                    low[elen] = '\0';
                    for (uint8_t k = 0; k < t->ext_count; k++) {
                        if (strcmp(low, t->exts[k]) == 0) { res = true; break; }
                    }
                }
            }
            break;
        }

        case TERM_SIZE:
            if (fe->flags & ENTRY_FLAG_DIR) {
                res = false;
            } else {
                if (!(fe->flags & ENTRY_FLAG_META_LOADED)) bg_hydrate_meta_if_needed(idx, entry_idx);
                res = (fe->size >= t->min_val && fe->size <= t->max_val);
            }
            break;

        case TERM_MTIME:
            if (!(fe->flags & ENTRY_FLAG_META_LOADED)) bg_hydrate_meta_if_needed(idx, entry_idx);
            res = (fe->mtime >= t->min_val && fe->mtime <= t->max_val);
            break;

        case TERM_CATEGORY:
            res = (fe->category == t->cat_val);
            break;

        case TERM_ONLY_FILE:
            res = ((fe->flags & ENTRY_FLAG_DIR) == 0);
            break;

        case TERM_VIRTUAL:
            res = ((fe->flags & ENTRY_FLAG_VIRTUAL) != 0);
            break;

        case TERM_LOCAL:
            res = ((fe->flags & ENTRY_FLAG_VIRTUAL) == 0);
            break;

        case TERM_CLOUD:
            res = ((fe->flags & ENTRY_FLAG_CLOUD_OFFLINE) != 0);
            break;

        case TERM_DRIVE_LET:
            res = (fe->drive_id < idx->drive_count && idx->drives[fe->drive_id].letter == t->drive_letter);
            break;
    }

    return t->negated ? !res : res;
}

typedef struct SearchWorkerTask {
    FileIndex           *idx;
    const CompiledQuery *cq;
    uint32_t             start_idx;
    uint32_t             end_idx;
    volatile LONG       *cancel_token;
    LONG                 expected_token;
    uint32_t            *out_indices;
    uint32_t             out_count;
    uint32_t             out_cap;
    uint32_t             files_matched;
    uint32_t             dirs_matched;
    uint32_t             virtual_matched;
    bool                 aborted;
} SearchWorkerTask;

static DWORD WINAPI search_worker_proc(LPVOID param) {
    SearchWorkerTask *wt = (SearchWorkerTask *)param;
    FileIndex *idx = wt->idx;
    const CompiledQuery *cq = wt->cq;

    PathCache pcache;
    pcache.parent_idx = INDEX_NONE;
    pcache.parent_len = 0;
    pcache.parent_path[0] = '\0';

    char full_path[2600];

    for (uint32_t i = wt->start_idx; i < wt->end_idx; i++) {
        if ((i & 2047u) == 0 && wt->cancel_token) {
            if (InterlockedCompareExchange((volatile LONG *)wt->cancel_token, 0, 0) != wt->expected_token) {
                wt->aborted = true;
                return 0;
            }
        }

        const FileEntry *fe = index_entry_at(idx, i);
        if (fe->flags & (ENTRY_FLAG_DELETED | ENTRY_FLAG_ROOT)) continue;

        /* O(1) bitmask drive filter */
        if (!(cq->drive_mask & (1ULL << fe->drive_id))) continue;

        /* O(1) virtual-only & hidden-file filters */
        if (cq->virtual_only && !(fe->flags & ENTRY_FLAG_VIRTUAL)) continue;
        if (cq->hide_hidden && (fe->flags & ENTRY_FLAG_HIDDEN)) continue;

        /* O(1) category tab filter */
        if (cq->category_filter != 0 && fe->category != cq->category_filter) continue;

        bool matched = true;
        if (cq->group_count > 0) {
            const char *name_u8 = index_name_at(idx, fe->name_offset);
            int full_len = 0;

            if (cq->needs_full_path) {
                if (fe->parent_idx != pcache.parent_idx) {
                    pcache.parent_idx = fe->parent_idx;
                    pcache.parent_len = index_get_parent_path_utf8(idx, i, pcache.parent_path, sizeof(pcache.parent_path));
                }
                if (pcache.parent_len > 0 && pcache.parent_len + 1 + (int)fe->name_len < (int)sizeof(full_path)) {
                    memcpy(full_path, pcache.parent_path, (size_t)pcache.parent_len);
                    int pos = pcache.parent_len;
                    if (full_path[pos - 1] != '\\') full_path[pos++] = '\\';
                    memcpy(full_path + pos, name_u8, fe->name_len);
                    full_len = pos + (int)fe->name_len;
                    full_path[full_len] = '\0';
                } else {
                    full_len = index_get_full_path_utf8(idx, i, full_path, sizeof(full_path));
                }
            }

            matched = false;
            for (uint32_t g = 0; g < cq->group_count; g++) {
                const QueryOrGroup *grp = &cq->groups[g];
                bool grp_ok = true;
                for (uint32_t t = 0; t < grp->term_count; t++) {
                    if (!eval_single_term(idx, i, fe, &grp->terms[t], cq, name_u8, full_path, full_len)) {
                        grp_ok = false;
                        break;
                    }
                }
                if (grp_ok) {
                    matched = true;
                    break;
                }
            }
        }

        if (matched) {
            if (wt->out_count >= wt->out_cap) {
                uint32_t new_cap = wt->out_cap ? (wt->out_cap * 2u) : 8192u;
                uint32_t *np = (uint32_t *)realloc(wt->out_indices, (size_t)new_cap * sizeof(uint32_t));
                if (!np) break;
                wt->out_indices = np;
                wt->out_cap = new_cap;
            }
            wt->out_indices[wt->out_count++] = i;
            if (fe->flags & ENTRY_FLAG_DIR) wt->dirs_matched++;
            else wt->files_matched++;
            if (fe->flags & ENTRY_FLAG_VIRTUAL) wt->virtual_matched++;
        }
    }
    return 0;
}

/* =========================================================================
 * High-Speed Result Sorting (Iterative Quicksort)
 * ========================================================================= */

typedef struct SortCtx {
    FileIndex *idx;
    SortColumn col;
    bool       asc;
} SortCtx;

static inline int cmp_entries(const SortCtx *sc, uint32_t a, uint32_t b) {
    const FileIndex *idx = sc->idx;
    const FileEntry *fa = index_entry_at(idx, a);
    const FileEntry *fb = index_entry_at(idx, b);

    /* Folders always grouped before files (Everything convention) */
    int dir_a = (fa->flags & ENTRY_FLAG_DIR) ? 1 : 0;
    int dir_b = (fb->flags & ENTRY_FLAG_DIR) ? 1 : 0;
    if (dir_a != dir_b) {
        return dir_b - dir_a;
    }

    int c = 0;
    switch (sc->col) {
        case SORT_COL_SIZE:
            if (fa->size < fb->size) c = -1;
            else if (fa->size > fb->size) c = 1;
            break;

        case SORT_COL_MTIME:
            if (fa->mtime < fb->mtime) c = -1;
            else if (fa->mtime > fb->mtime) c = 1;
            break;

        case SORT_COL_DRIVE:
            if (fa->drive_id != fb->drive_id) {
                c = (int)fa->drive_id - (int)fb->drive_id;
            }
            break;

        case SORT_COL_PATH:
            if (fa->parent_idx != fb->parent_idx) {
                char pa[1024], pb[1024];
                index_get_parent_path_utf8(idx, a, pa, sizeof(pa));
                index_get_parent_path_utf8(idx, b, pb, sizeof(pb));
                c = _stricmp(pa, pb);
            }
            break;

        case SORT_COL_NAME:
        case SORT_COL_DEFAULT:
        default:
            break;
    }

    if (c == 0) {
        c = _stricmp(index_name_at(idx, fa->name_offset), index_name_at(idx, fb->name_offset));
        if (c == 0) c = (a < b) ? -1 : (a > b ? 1 : 0);
    }

    return sc->asc ? c : -c;
}

static void quicksort_indices(uint32_t *arr, uint32_t count, const SortCtx *sc) {
    if (count < 2) return;

    int32_t stack_lo[64];
    int32_t stack_hi[64];
    int sp = 0;
    stack_lo[sp] = 0;
    stack_hi[sp] = (int32_t)(count - 1);
    sp++;

    while (sp > 0) {
        sp--;
        int32_t lo = stack_lo[sp];
        int32_t hi = stack_hi[sp];

        while (hi - lo > 16) {
            int32_t mid = lo + ((hi - lo) >> 1);
            /* Median-of-three pivot */
            if (cmp_entries(sc, arr[mid], arr[lo]) < 0) { uint32_t t = arr[lo]; arr[lo] = arr[mid]; arr[mid] = t; }
            if (cmp_entries(sc, arr[hi], arr[lo]) < 0)  { uint32_t t = arr[lo]; arr[lo] = arr[hi];  arr[hi] = t; }
            if (cmp_entries(sc, arr[hi], arr[mid]) < 0) { uint32_t t = arr[mid]; arr[mid] = arr[hi]; arr[hi] = t; }

            uint32_t pivot = arr[mid];
            int32_t i = lo;
            int32_t j = hi;
            for (;;) {
                while (cmp_entries(sc, arr[i], pivot) < 0) i++;
                while (cmp_entries(sc, pivot, arr[j]) < 0) j--;
                if (i >= j) break;
                uint32_t tmp = arr[i];
                arr[i] = arr[j];
                arr[j] = tmp;
                i++;
                j--;
            }

            /* Push larger partition, tail-loop smaller partition to bound stack to O(log N) */
            if (j - lo < hi - i) {
                if (i < hi && sp < 63) { stack_lo[sp] = i; stack_hi[sp] = hi; sp++; }
                hi = j;
            } else {
                if (lo < j && sp < 63) { stack_lo[sp] = lo; stack_hi[sp] = j; sp++; }
                lo = i;
            }
        }

        /* Insertion sort on small partitions <= 16 */
        for (int32_t i = lo + 1; i <= hi; i++) {
            uint32_t key = arr[i];
            int32_t j = i - 1;
            while (j >= lo && cmp_entries(sc, key, arr[j]) < 0) {
                arr[j + 1] = arr[j];
                j--;
            }
            arr[j + 1] = key;
        }
    }
}

void search_sort_results(
    FileIndex    *idx,
    SearchResult *res,
    SortColumn    col,
    bool          ascending
) {
    if (!idx || !res || res->count < 2) return;

    /* Hydrate metadata off-UI-thread if sorting by size/date on an MFT-indexed subset */
    if ((col == SORT_COL_SIZE || col == SORT_COL_MTIME) && idx->used_mft_any && res->count <= 20000) {
        for (uint32_t i = 0; i < res->count; i++) {
            const FileEntry *fe = index_entry_at(idx, res->indices[i]);
            if (!(fe->flags & ENTRY_FLAG_META_LOADED)) {
                bg_hydrate_meta_if_needed(idx, res->indices[i]);
            }
        }
    }

    SortCtx sc;
    sc.idx = idx;
    sc.col = col;
    sc.asc = ascending;
    quicksort_indices(res->indices, res->count, &sc);
}

SearchResult *search_execute(
    FileIndex          *idx,
    const SearchParams *params,
    volatile LONG      *cancel_token,
    LONG                expected_token
) {
    double t0 = sw_time_ms();
    if (!idx || !params) return NULL;

    CompiledQuery cq;
    compile_query(params, &cq);

    /* Lock-free atomic snapshot boundary of published entries! */
    uint32_t total_entries = index_published_count(idx);
    if (total_entries == 0) {
        SearchResult *empty = (SearchResult *)calloc(1, sizeof(SearchResult));
        if (empty) empty->elapsed_ms = sw_time_ms() - t0;
        return empty;
    }

    SYSTEM_INFO si;
    GetSystemInfo(&si);
    uint32_t nworkers = si.dwNumberOfProcessors;
    if (nworkers < 1) nworkers = 1;
    if (nworkers > 6) nworkers = 6;
    if (total_entries < 32768 || cq.needs_metadata) {
        nworkers = 1;
    }

    SearchWorkerTask tasks[8];
    HANDLE threads[8];
    ZeroMemory(tasks, sizeof(tasks));
    ZeroMemory(threads, sizeof(threads));

    uint32_t chunk = (total_entries + nworkers - 1u) / nworkers;
    uint32_t actual_workers = 0;

    for (uint32_t w = 0; w < nworkers; w++) {
        uint32_t s = w * chunk;
        if (s >= total_entries) break;
        uint32_t e = s + chunk;
        if (e > total_entries) e = total_entries;

        tasks[w].idx = idx;
        tasks[w].cq = &cq;
        tasks[w].start_idx = s;
        tasks[w].end_idx = e;
        tasks[w].cancel_token = cancel_token;
        tasks[w].expected_token = expected_token;
        actual_workers++;
    }

    if (actual_workers <= 1) {
        if (actual_workers == 1) search_worker_proc(&tasks[0]);
    } else {
        for (uint32_t w = 1; w < actual_workers; w++) {
            threads[w] = CreateThread(NULL, 0, search_worker_proc, &tasks[w], 0, NULL);
            if (!threads[w]) {
                search_worker_proc(&tasks[w]);
            }
        }
        /* Run worker 0 directly on current thread to avoid thread creation overhead */
        search_worker_proc(&tasks[0]);

        for (uint32_t w = 1; w < actual_workers; w++) {
            if (threads[w]) {
                WaitForSingleObject(threads[w], INFINITE);
                CloseHandle(threads[w]);
            }
        }
    }

    bool aborted = false;
    uint32_t total_matches = 0;
    uint32_t files_m = 0, dirs_m = 0, virt_m = 0;
    for (uint32_t w = 0; w < actual_workers; w++) {
        if (tasks[w].aborted) aborted = true;
        total_matches += tasks[w].out_count;
        files_m += tasks[w].files_matched;
        dirs_m += tasks[w].dirs_matched;
        virt_m += tasks[w].virtual_matched;
    }

    if (aborted || (cancel_token && InterlockedCompareExchange((volatile LONG *)cancel_token, 0, 0) != expected_token)) {
        for (uint32_t w = 0; w < actual_workers; w++) free(tasks[w].out_indices);
        return NULL;
    }

    SearchResult *res = (SearchResult *)calloc(1, sizeof(SearchResult));
    if (!res) {
        for (uint32_t w = 0; w < actual_workers; w++) free(tasks[w].out_indices);
        return NULL;
    }

    if (total_matches > 0) {
        res->indices = (uint32_t *)malloc((size_t)total_matches * sizeof(uint32_t));
        if (!res->indices) {
            for (uint32_t w = 0; w < actual_workers; w++) free(tasks[w].out_indices);
            free(res);
            return NULL;
        }
        uint32_t pos = 0;
        for (uint32_t w = 0; w < actual_workers; w++) {
            if (tasks[w].out_count > 0) {
                memcpy(res->indices + pos, tasks[w].out_indices, (size_t)tasks[w].out_count * sizeof(uint32_t));
                pos += tasks[w].out_count;
            }
            free(tasks[w].out_indices);
        }
    }

    res->count = total_matches;
    res->total_files_matched = files_m;
    res->total_dirs_matched = dirs_m;
    res->virtual_matched = virt_m;

    if (cq.primary_highlight_u8[0]) {
        sw_utf8_to_utf16(cq.primary_highlight_u8, -1, res->highlight_term, SW_ARRAY_LEN(res->highlight_term));
    }

    /* Sort results:
     * When user explicitly clicked a sort column, or when result set is <= 50,000 items,
     * sort immediately on background thread; for huge unfiltered views (> 50,000 items),
     * keep fast directory discovery order so results appear in < 5 ms! */
    if (params->sort_col != SORT_COL_DEFAULT || res->count <= 50000) {
        SortColumn effective_col = (params->sort_col == SORT_COL_DEFAULT) ? SORT_COL_NAME : params->sort_col;
        search_sort_results(idx, res, effective_col, params->sort_ascending);
    }

    res->elapsed_ms = sw_time_ms() - t0;
    return res;
}

void search_result_destroy(SearchResult *res) {
    if (!res) return;
    free(res->indices);
    free(res);
}

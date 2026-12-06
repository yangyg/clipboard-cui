#include "text_view.h"

#include <stdlib.h>
#include <string.h>

void cv_tv_init(cv_text_view *v) {
    memset(v, 0, sizeof *v);
    v->font = -1;
    v->width = -1;
    v->last_click = -1e9;
}

static void layout_free(cv_tv_layout *l) {
    free(l->src);
    free(l->disp);
    free(l->map);
    free(l->chars);
    free(l->lines);
    memset(l, 0, sizeof *l);
}

void cv_tv_free(cv_text_view *v) {
    layout_free(&v->lay);
    v->built = false;
    v->item = 0;
}

static float measure(const cv_text_view *v, const char *text, int len) {
    if (!v->measure || len <= 0) return 0;
    return v->measure(v->measure_user, text, len);
}

/* --- building --------------------------------------------------------- */

/* The text as it is drawn: a tab is four spaces and CRLF is one break, so the
 * layout never depends on how the renderer treats either. */
static bool build_display(cv_tv_layout *l) {
    size_t cap = (size_t)l->src_len * 4 + 1;
    l->disp = malloc(cap);
    l->map = malloc(cap * sizeof *l->map);
    l->chars = malloc((cap + 1) * sizeof *l->chars);
    if (!l->disp || !l->map || !l->chars) return false;

    int d = 0;
    for (int i = 0; i < l->src_len; i++) {
        unsigned char c = (unsigned char)l->src[i];
        if (c == '\r') {
            if (i + 1 < l->src_len && l->src[i + 1] == '\n') continue;
            l->disp[d] = '\n';
            l->map[d++] = i;
        } else if (c == '\t') {
            for (int k = 0; k < 4; k++) {
                l->disp[d] = ' ';
                l->map[d++] = i;
            }
        } else {
            l->disp[d] = (char)c;
            l->map[d++] = i;
        }
    }
    l->disp[d] = 0;
    l->map[d] = l->src_len;
    l->disp_len = d;

    int n = 0;
    for (int i = 0; i < d; i++)
        if (((unsigned char)l->disp[i] & 0xC0) != 0x80) l->chars[n++] = i;
    l->chars[n] = d;
    l->nchars = n;
    return true;
}

static bool push_line(cv_tv_layout *l, int c0, int c1, float width) {
    if (l->nlines == l->cap) {
        int cap = l->cap ? l->cap * 2 : 64;
        cv_tv_line *next = realloc(l->lines, (size_t)cap * sizeof *next);
        if (!next) return false;
        l->lines = next;
        l->cap = cap;
    }
    l->lines[l->nlines].c0 = c0;
    l->lines[l->nlines].c1 = c1;
    l->lines[l->nlines].width = width;
    l->nlines++;
    return true;
}

/* Breaks the display text into lines no wider than `width`. A line ends at a
 * newline, at the last space that still fits, or between two characters when
 * a single word is wider than the view (CJK, long URLs). */
static bool wrap(cv_text_view *v, float width) {
    cv_tv_layout *l = &v->lay;
    int n = l->nchars;
    l->nlines = 0;
    if (n == 0) return push_line(l, 0, 0, 0);

    int c = 0;
    while (c < n) {
        if (l->disp[l->chars[c]] == '\n') {
            if (!push_line(l, c, c, 0)) return false;
            c++;
            continue;
        }
        int nl = c;
        while (nl < n && l->disp[l->chars[nl]] != '\n') nl++;

        int end = nl;
        int skip = 0; /* the space a break lands on is dropped, not carried over */
        float full = measure(v, l->disp + l->chars[c], l->chars[nl] - l->chars[c]);
        if (full > width + 0.5f) {
            /* the longest run that fits: binary search over characters */
            int lo = c + 1, hi = nl, best = c + 1;
            while (lo <= hi) {
                int mid = (lo + hi) / 2;
                float w = measure(v, l->disp + l->chars[c], l->chars[mid] - l->chars[c]);
                if (w <= width + 0.5f) {
                    best = mid;
                    lo = mid + 1;
                } else {
                    hi = mid - 1;
                }
            }
            end = best;
            if (end < nl && l->disp[l->chars[end]] == ' ') {
                skip = 1; /* the space that would not fit starts the next line otherwise */
            } else {
                /* back up to the last space, unless the run is one long word */
                for (int k = end - 1; k > c; k--) {
                    if (l->disp[l->chars[k]] == ' ') {
                        end = k;
                        skip = 1;
                        break;
                    }
                }
            }
        }
        float w = measure(v, l->disp + l->chars[c], l->chars[end] - l->chars[c]);
        if (!push_line(l, c, end, w)) return false;
        c = end;
        if (skip) c++;
        if (c == nl && c < n) c++; /* the break itself is not part of a line */
    }
    return true;
}

bool cv_tv_layout_for(cv_text_view *v, unsigned long long item, const char *text, size_t len,
                      float width, int font, float size, float line_height,
                      void *measure_user, cv_measure_fn measure_fn) {
    if (!text) len = 0;
    int slen = (int)len;

    v->measure = measure_fn;
    v->measure_user = measure_user;

    bool same = v->built && v->item == item && v->width == width && v->font == font &&
                v->size == size && v->line_h == line_height && v->lay.src_len == slen &&
                (slen <= 0 || memcmp(v->lay.src, text, (size_t)slen) == 0);
    if (same) return v->lay.nlines > 0;

    layout_free(&v->lay);
    v->built = false;
    v->item = item;
    v->width = width;
    v->font = font;
    v->size = size;
    v->line_h = line_height;

    v->lay.src = malloc((size_t)slen + 1);
    if (!v->lay.src) return false;
    if (slen > 0) memcpy(v->lay.src, text, (size_t)slen);
    v->lay.src[slen] = 0;
    v->lay.src_len = slen;

    if (!build_display(&v->lay) || !wrap(v, width)) {
        layout_free(&v->lay);
        return false;
    }
    v->built = true;
    return v->lay.nlines > 0;
}

float cv_tv_height(const cv_text_view *v) {
    return (float)v->lay.nlines * v->line_h;
}

/* --- pointing at characters ------------------------------------------- */

int cv_tv_hit(const cv_text_view *v, float x, float y) {
    const cv_tv_layout *l = &v->lay;
    if (l->nlines <= 0) return 0;
    int line = (int)(y / (v->line_h > 0 ? v->line_h : 1));
    if (line < 0) line = 0;
    if (line >= l->nlines) line = l->nlines - 1;
    const cv_tv_line *ln = &l->lines[line];
    if (x <= 0) return ln->c0;

    float at = 0;
    for (int k = ln->c0; k < ln->c1; k++) {
        float w = measure(v, l->disp + l->chars[k], l->chars[k + 1] - l->chars[k]);
        if (x < at + w * 0.5f) return k;
        at += w;
    }
    return ln->c1;
}

float cv_tv_x_of(const cv_text_view *v, int line, int ci) {
    const cv_tv_layout *l = &v->lay;
    if (line < 0 || line >= l->nlines) return 0;
    const cv_tv_line *ln = &l->lines[line];
    if (ci <= ln->c0) return 0;
    if (ci >= ln->c1) return ln->width;
    return measure(v, l->disp + l->chars[ln->c0], l->chars[ci] - l->chars[ln->c0]);
}

static bool is_word_char(char c) {
    unsigned char u = (unsigned char)c;
    if (u >= 0x80) return true; /* a CJK character is a word of its own */
    return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || u == '_' ||
           u == '\'';
}

static bool is_space_char(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

/* words, spaces and punctuation: a double click takes the run it landed in */
static int char_class(char c) {
    if (is_space_char(c)) return 0;
    return is_word_char(c) ? 1 : 2;
}

void cv_tv_word_at(const cv_text_view *v, int ci, int *start, int *end) {
    const cv_tv_layout *l = &v->lay;
    int n = l->nchars;
    if (ci >= n) ci = n - 1;
    if (ci < 0) ci = 0;

    int s = ci, e = ci + 1;
    if (n > 0) {
        int want = char_class(l->disp[l->chars[ci]]);
        while (s > 0 && char_class(l->disp[l->chars[s - 1]]) == want) s--;
        while (e < n && char_class(l->disp[l->chars[e]]) == want) e++;
    }
    *start = s;
    *end = e;
}

/* --- selection -------------------------------------------------------- */

void cv_tv_clear_selection(cv_text_view *v) {
    v->has_selection = false;
    v->dragging = false;
    v->anchor = v->cursor = 0;
}

void cv_tv_select_all(cv_text_view *v) {
    v->anchor = 0;
    v->cursor = v->lay.nchars;
    v->has_selection = v->cursor > v->anchor;
}

static void sel_range(const cv_text_view *v, int *a, int *b) {
    *a = v->anchor < v->cursor ? v->anchor : v->cursor;
    *b = v->anchor < v->cursor ? v->cursor : v->anchor;
}

int cv_tv_selection_chars(const cv_text_view *v) {
    if (!v->has_selection) return 0;
    int a, b;
    sel_range(v, &a, &b);
    return b - a;
}

static void sel_bytes(const cv_text_view *v, int *s0, int *s1) {
    const cv_tv_layout *l = &v->lay;
    int a, b;
    sel_range(v, &a, &b);
    if (a < 0) a = 0;
    if (b > l->nchars) b = l->nchars;
    if (b <= a) {
        *s0 = *s1 = 0;
        return;
    }
    *s0 = l->map[l->chars[a]];
    *s1 = b >= l->nchars ? l->src_len : l->map[l->chars[b]];
}

int cv_tv_selection_len(const cv_text_view *v) {
    if (!v->has_selection) return 0;
    int s0, s1;
    sel_bytes(v, &s0, &s1);
    return s1 > s0 ? s1 - s0 : 0;
}

int cv_tv_selection_text(const cv_text_view *v, char *out, size_t cap) {
    int n = cv_tv_selection_len(v);
    if (n <= 0 || !out || cap == 0) return 0;
    int s0, s1;
    sel_bytes(v, &s0, &s1);
    if ((size_t)n > cap - 1) n = (int)cap - 1;
    memcpy(out, v->lay.src + s0, (size_t)n);
    out[n] = 0;
    return n;
}

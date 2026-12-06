#ifndef CLIPVAULT_TEXT_VIEW_H
#define CLIPVAULT_TEXT_VIEW_H

/* Selectable text for the preview pane.
 *
 * CUI draws text without selection, so the preview lays its body out here:
 * the text is wrapped into display lines, and a byte range can be turned back
 * into a rectangle and the other way round. Drawing stays with the caller
 * (it needs a cui_ctx); this file is plain C and is tested without a window.
 *
 * Everything is indexed by *characters* of the display text, so a click never
 * lands inside a UTF-8 sequence and a CJK character counts as one. Tabs are
 * shown as four spaces and CRLF as a single break; `map` takes a display index
 * back to the byte it came from, so copying returns the original bytes. */

#include <stdbool.h>
#include <stddef.h>

typedef struct cv_tv_line {
    int c0, c1;  /* characters [c0, c1) of the display text */
    float width; /* its measured width */
} cv_tv_line;

typedef struct cv_tv_layout {
    char *src;   /* the text as the caller gave it */
    int src_len;
    char *disp;  /* tabs expanded, CRLF folded, NUL terminated */
    int disp_len;
    int *map;    /* display byte -> source byte, disp_len + 1 entries */
    int *chars;  /* byte offset of each display character, nchars + 1 entries */
    int nchars;
    cv_tv_line *lines;
    int nlines, cap;
} cv_tv_layout;

/* Measured width of a UTF-8 run, in points. `user` is the owner's own. */
typedef float (*cv_measure_fn)(void *user, const char *text, int len);

typedef struct cv_text_view {
    cv_tv_layout lay;

    bool built;
    unsigned long long item; /* the clip the layout belongs to, 0 when none */
    float width, size, line_h;
    int font;
    cv_measure_fn measure;
    void *measure_user;

    int anchor, cursor; /* character indices; anchor is where the drag began */
    bool has_selection, dragging;
    bool hovered;
    double last_click; /* for double click, seconds on the app clock */
    int last_click_at;
} cv_text_view;

void cv_tv_init(cv_text_view *v);
void cv_tv_free(cv_text_view *v);

/* Lays the text out for a width, reusing the last layout when nothing that
 * matters changed. Returns false when the view has no lines to show. */
bool cv_tv_layout_for(cv_text_view *v, unsigned long long item, const char *text, size_t len,
                      float width, int font, float size, float line_height,
                      void *measure_user, cv_measure_fn measure);

float cv_tv_height(const cv_text_view *v);

/* A point in the text's own coordinates: x from the left edge of the text,
 * y from its top. Returns the nearest character boundary. */
int cv_tv_hit(const cv_text_view *v, float x, float y);

/* x of a character inside a line, measured from the left edge of the text. */
float cv_tv_x_of(const cv_text_view *v, int line, int ci);

/* The characters of a word, or of the run of spaces or punctuation, around ci. */
void cv_tv_word_at(const cv_text_view *v, int ci, int *start, int *end);

void cv_tv_clear_selection(cv_text_view *v);
void cv_tv_select_all(cv_text_view *v);

/* Bytes of source text the selection covers, and a copy of them (at most cap,
 * always NUL terminated). Both are 0 when nothing is selected. */
int cv_tv_selection_len(const cv_text_view *v);
int cv_tv_selection_text(const cv_text_view *v, char *out, size_t cap);

/* The characters the selection covers, for the "12 characters" note. */
int cv_tv_selection_chars(const cv_text_view *v);

#endif /* CLIPVAULT_TEXT_VIEW_H */

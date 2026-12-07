/* ClipVault: shared types.
 *
 * A clipboard vault keeps what you copy: text, links, code, colours,
 * images and file lists. The store is a small binary log on disk; the
 * capture layer is Windows specific; the UI is built with CUI.
 */
#ifndef CLIPVAULT_H
#define CLIPVAULT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CV_APP_NAME "ClipVault"
#define CV_VERSION "2.0.0"

/* What a clip is. The kind decides the icon, the badge and how the
 * preview draws the content. */
typedef enum cv_kind {
    CV_TEXT = 0,
    CV_CODE,
    CV_LINK,
    CV_COLOR,
    CV_IMAGE,
    CV_FILE,
    CV_KIND_COUNT
} cv_kind;

typedef struct cv_item {
    uint64_t id;          /* stable identity, used for widget ids */
    int64_t ts;           /* unix seconds, when it was copied */
    uint32_t seq;         /* recency counter: the highest is the newest */
    cv_kind kind;
    bool pinned;
    uint32_t hash;        /* FNV-1a of the content, for de-duplication */

    char *text;           /* UTF-8, NUL terminated; NULL for images */
    uint32_t text_len;

    char source[64];      /* the app it came from, e.g. "Chrome" */

    int32_t img_w, img_h; /* size of the copied picture */
    int32_t thumb_w, thumb_h; /* size of the stored thumbnail */
    uint8_t *rgba;        /* thumbnail, thumb_w × thumb_h */
    uint32_t rgba_len;

    uintptr_t thumb;      /* UI texture cache, never persisted */
} cv_item;

typedef struct cv_store {
    cv_item *items;       /* oldest first */
    int count, cap;
    uint64_t next_id;
    uint32_t next_seq;
    char path[768];
    int max_items;        /* clips kept, oldest unpinned dropped */
    int max_images;       /* pictures kept, separately from text */
    bool has_file;
} cv_store;

/* --- store ---------------------------------------------------------- */

bool cv_store_open(cv_store *s, const char *path, int max_items);
void cv_store_close(cv_store *s);
void cv_item_free(cv_item *it);
bool cv_item_clone(cv_item *dst, const cv_item *src);

/* Adds a text clip. Identical content moves the existing clip to the top
 * instead of adding a duplicate. *is_new tells which happened. */
cv_item *cv_store_push_text(cv_store *s, const char *text, uint32_t len, const char *source,
                            cv_kind kind, bool *is_new);
cv_item *cv_store_push_image(cv_store *s, const uint8_t *rgba, int32_t w, int32_t h, uint32_t len,
                             const char *source, int32_t src_w, int32_t src_h);

/* Puts a deleted clip back, keeping its id and time. */
bool cv_store_restore(cv_store *s, const cv_item *it);

void cv_store_remove_at(cv_store *s, int index);
void cv_store_toggle_pin(cv_store *s, int index);
void cv_store_clear(cv_store *s, bool keep_pinned);
void cv_store_move_to_top(cv_store *s, int index);
bool cv_store_append(cv_store *s, const cv_item *it); /* append one record */
bool cv_store_save(const cv_store *s);                /* atomic full rewrite */
void cv_store_trim(cv_store *s);

/* --- helpers -------------------------------------------------------- */

uint32_t cv_hash(const void *data, size_t len);
cv_kind cv_classify(const char *text, size_t len);
void cv_relative_short(int64_t ts, char *out, size_t cap);  /* "now", "4 min", "Nov 12" */
void cv_relative_long(int64_t ts, char *out, size_t cap);   /* "4 minutes ago" */
bool cv_start_of_today(int64_t ts);
void cv_format_size(uint64_t bytes, char *out, size_t cap);
void cv_single_line(const char *text, char *out, size_t cap); /* first line, spaces collapsed */
int cv_line_count(const char *text, uint32_t len);
int cv_count_words(const char *text, uint32_t len);
/* true when the text holds a character the bundled Latin fonts cannot draw
 * (CJK, kana, Hangul, fullwidth forms) — that is when the system font is worth
 * loading. Stops at the first one, so a whole vault can be checked cheaply. */
bool cv_text_has_cjk(const char *text, uint32_t len);

/* --- capture (Windows) ---------------------------------------------- */

typedef struct cv_capture {
    uint32_t last_seq;
    bool skip_once;    /* the next change is our own copy */
} cv_capture;

void cv_capture_force(cv_capture *c);
void cv_capture_sync(cv_capture *c); /* forget what is on the clipboard now */
/* Reads the clipboard when it changed since the last call. Returns how
 * many clips were added. */
int cv_capture_poll(cv_capture *c, cv_store *s, bool want_images);
/* Puts text on the clipboard without capturing it as a new clip. */
void cv_capture_copy(const char *text);

/* --- platform ------------------------------------------------------- */

const char *cv_data_dir(bool demo);   /* created on first call */
void cv_open_path(const char *path);  /* file, folder or URL in its default app */
void cv_ensure_dir(const char *path);
int cv_system_lang(void);             /* 1 when the system UI is Chinese, else 0 */
/* Gives this process's windows the icon at their own size: the class icon in
 * the resource is one frame, so Windows would scale it down for the taskbar. */
void cv_set_window_icon(void);

/* --- entry point (app.c) --------------------------------------------- */

typedef struct clipvault_options {
    bool demo;     /* a second vault, with sample clips, kept apart from yours */
    bool seed;     /* fill an empty vault with sample clips */
    bool settings; /* open the settings dialog on the first frame */
    int lang;      /* 0 English, 1 Chinese, -1 to use the saved setting */
} clipvault_options;

int clipvault_run(const clipvault_options *opts);

#endif /* CLIPVAULT_H */

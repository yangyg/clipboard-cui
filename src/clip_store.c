/* The vault: an append-only record log on disk and the array behind it.
 *
 * File layout (little endian; the only target is a desktop machine):
 *   header  "CVLTVLT1", u32 format, u32 count, u64 next_id
 *   record  u32 payload length, then cv_rec, then text, source and thumbnail
 * New clips are appended; deleting, pinning and clearing rewrite the whole
 * file through a temporary one, so a crash never leaves half a record.
 * Loading ignores the header count and reads to the end, so an appended
 * record is picked up even when the header was not rewritten.
 */
#include "clipvault.h"
#include "i18n.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CV_MAX_TEXT_BYTES (512u * 1024u)
#define CV_MAX_RGBA_BYTES (4u * 1024u * 1024u)
#define CV_MAGIC "CVLTVLT1"
#define CV_FORMAT 1
#define CV_FLAG_PINNED 1u

#pragma pack(push, 1)
typedef struct cv_file_head {
    char magic[8];
    uint32_t format;
    uint32_t count;
    uint64_t next_id;
} cv_file_head;

typedef struct cv_rec {
    uint32_t payload;   /* bytes after this field */
    uint64_t id;
    int64_t ts;
    uint32_t seq;
    uint32_t hash;
    uint32_t text_len;
    uint32_t rgba_len;
    int32_t img_w, img_h;
    int32_t thumb_w, thumb_h;
    uint16_t src_len;
    uint8_t kind;
    uint8_t flags;
} cv_rec;
#pragma pack(pop)

/* --- content helpers ------------------------------------------------ */

uint32_t cv_hash(const void *data, size_t len) {
    const unsigned char *p = data;
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; i++) {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

void cv_item_free(cv_item *it) {
    free(it->text);
    free(it->rgba);
    memset(it, 0, sizeof *it);
}

bool cv_item_clone(cv_item *dst, const cv_item *src) {
    *dst = *src;
    dst->thumb = 0;
    dst->text = NULL;
    dst->rgba = NULL;
    if (src->text && src->text_len) {
        dst->text = malloc((size_t)src->text_len + 1);
        if (!dst->text) return false;
        memcpy(dst->text, src->text, (size_t)src->text_len + 1);
    }
    if (src->rgba && src->rgba_len) {
        dst->rgba = malloc(src->rgba_len);
        if (!dst->rgba) {
            free(dst->text);
            dst->text = NULL;
            return false;
        }
        memcpy(dst->rgba, src->rgba, src->rgba_len);
    }
    return true;
}

static bool grow(cv_store *s, int need) {
    if (s->count + need <= s->cap) return true;
    int cap = s->cap ? s->cap : 64;
    while (cap < s->count + need) cap *= 2;
    cv_item *items = realloc(s->items, (size_t)cap * sizeof *items);
    if (!items) return false;
    s->items = items;
    s->cap = cap;
    return true;
}

static cv_item *append_slot(cv_store *s) {
    if (!grow(s, 1)) return NULL;
    cv_item *it = &s->items[s->count++];
    memset(it, 0, sizeof *it);
    return it;
}

/* --- order ---------------------------------------------------------- */

static int cmp_time(const void *pa, const void *pb) {
    const cv_item *a = pa, *b = pb;
    if (a->seq != b->seq) return a->seq < b->seq ? -1 : 1;
    if (a->id != b->id) return a->id < b->id ? -1 : 1;
    return 0;
}

void cv_store_move_to_top(cv_store *s, int index) {
    if (index < 0 || index >= s->count - 1) return;
    cv_item it = s->items[index];
    memmove(&s->items[index], &s->items[index + 1],
            sizeof(cv_item) * (size_t)(s->count - index - 1));
    s->items[s->count - 1] = it;
}

void cv_store_remove_at(cv_store *s, int index) {
    if (index < 0 || index >= s->count) return;
    cv_item_free(&s->items[index]);
    memmove(&s->items[index], &s->items[index + 1],
            sizeof(cv_item) * (size_t)(s->count - index - 1));
    s->count--;
}

void cv_store_toggle_pin(cv_store *s, int index) {
    if (index < 0 || index >= s->count) return;
    s->items[index].pinned = !s->items[index].pinned;
}

void cv_store_clear(cv_store *s, bool keep_pinned) {
    int w = 0;
    for (int i = 0; i < s->count; i++) {
        if (keep_pinned && s->items[i].pinned) {
            if (w != i) s->items[w] = s->items[i];
            w++;
        } else {
            cv_item_free(&s->items[i]);
        }
    }
    s->count = w;
}

/* --- persistence ---------------------------------------------------- */

static bool write_record(FILE *f, const cv_item *it) {
    uint16_t src_len = (uint16_t)strlen(it->source);
    cv_rec r;
    memset(&r, 0, sizeof r);
    r.payload = it->text_len + src_len + it->rgba_len;
    r.id = it->id;
    r.ts = it->ts;
    r.seq = it->seq;
    r.hash = it->hash;
    r.text_len = it->text_len;
    r.rgba_len = it->rgba_len;
    r.img_w = it->img_w;
    r.img_h = it->img_h;
    r.thumb_w = it->thumb_w;
    r.thumb_h = it->thumb_h;
    r.src_len = src_len;
    r.kind = (uint8_t)it->kind;
    r.flags = it->pinned ? CV_FLAG_PINNED : 0;

    if (fwrite(&r, sizeof r, 1, f) != 1) return false;
    if (it->text_len && fwrite(it->text, 1, it->text_len, f) != it->text_len) return false;
    if (src_len && fwrite(it->source, 1, src_len, f) != src_len) return false;
    if (it->rgba_len && fwrite(it->rgba, 1, it->rgba_len, f) != it->rgba_len) return false;
    return true;
}

bool cv_store_save(const cv_store *s) {
    char tmp[800];
    snprintf(tmp, sizeof tmp, "%s.tmp", s->path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return false;

    cv_file_head head;
    memcpy(head.magic, CV_MAGIC, 8);
    head.format = CV_FORMAT;
    head.count = (uint32_t)s->count;
    head.next_id = s->next_id;
    bool ok = fwrite(&head, sizeof head, 1, f) == 1;

    for (int i = 0; ok && i < s->count; i++) ok = write_record(f, &s->items[i]);
    if (ok) ok = fflush(f) == 0;
    if (fclose(f) != 0) ok = false;
    if (!ok) {
        remove(tmp);
        return false;
    }
    remove(s->path); /* rename() does not replace an existing file here */
    if (rename(tmp, s->path) != 0) {
        remove(tmp);
        return false;
    }
    return true;
}

bool cv_store_append(cv_store *s, const cv_item *it) {
    if (!s->has_file) return cv_store_save(s);
    FILE *f = fopen(s->path, "ab");
    if (!f) return false;
    bool ok = write_record(f, it);
    if (fclose(f) != 0) ok = false;
    return ok;
}

static void load_file(cv_store *s) {
    FILE *f = fopen(s->path, "rb");
    if (!f) return;
    s->has_file = true;

    cv_file_head head;
    if (fread(&head, sizeof head, 1, f) != 1 || memcmp(head.magic, CV_MAGIC, 8) != 0 ||
        head.format > CV_FORMAT) {
        fclose(f);
        return;
    }
    s->next_id = head.next_id > 1 ? head.next_id : 1;

    for (;;) {
        cv_rec r;
        if (fread(&r, sizeof r, 1, f) != 1) break;
        if (r.text_len > CV_MAX_TEXT_BYTES || r.rgba_len > CV_MAX_RGBA_BYTES) break;
        if (r.src_len > sizeof s->items[0].source - 1) break;

        cv_item *it = append_slot(s);
        if (!it) break;
        it->id = r.id;
        it->ts = r.ts;
        it->seq = r.seq;
        it->kind = (cv_kind)(r.kind < CV_KIND_COUNT ? r.kind : CV_TEXT);
        it->pinned = (r.flags & CV_FLAG_PINNED) != 0;
        it->hash = r.hash;
        it->img_w = r.img_w;
        it->img_h = r.img_h;
        it->thumb_w = r.thumb_w;
        it->thumb_h = r.thumb_h;

        if (r.text_len) {
            it->text = malloc((size_t)r.text_len + 1);
            if (!it->text || fread(it->text, 1, r.text_len, f) != r.text_len) {
                s->count--;
                cv_item_free(it);
                break;
            }
            it->text[r.text_len] = 0;
            it->text_len = r.text_len;
        }
        if (r.src_len && fread(it->source, 1, r.src_len, f) == r.src_len) it->source[r.src_len] = 0;
        if (r.rgba_len) {
            it->rgba = malloc(r.rgba_len);
            if (!it->rgba || fread(it->rgba, 1, r.rgba_len, f) != r.rgba_len) {
                s->count--;
                cv_item_free(it);
                break;
            }
            it->rgba_len = r.rgba_len;
        }
        if (it->id >= s->next_id) s->next_id = it->id + 1;
        if (it->seq > s->next_seq) s->next_seq = it->seq;
    }
    fclose(f);

    if (s->count > 1) qsort(s->items, (size_t)s->count, sizeof *s->items, cmp_time);
}

bool cv_store_open(cv_store *s, const char *path, int max_items) {
    memset(s, 0, sizeof *s);
    snprintf(s->path, sizeof s->path, "%s", path);
    s->max_items = max_items > 0 ? max_items : 500;
    s->max_images = 80;
    s->next_id = 1;
    load_file(s);
    return true;
}

void cv_store_close(cv_store *s) {
    for (int i = 0; i < s->count; i++) cv_item_free(&s->items[i]);
    free(s->items);
    memset(s, 0, sizeof *s);
}

/* --- adding --------------------------------------------------------- */

cv_item *cv_store_push_text(cv_store *s, const char *text, uint32_t len, const char *source,
                            cv_kind kind, bool *is_new) {
    if (is_new) *is_new = false;
    if (!text || !len) return NULL;
    if (len > CV_MAX_TEXT_BYTES) len = CV_MAX_TEXT_BYTES;
    uint32_t hash = cv_hash(text, len);

    /* the same text again is a re-copy: it moves to the top, no second row */
    for (int i = 0; i < s->count; i++) {
        cv_item *it = &s->items[i];
        if (it->hash != hash || it->kind != kind || it->text_len != len || !it->text) continue;
        if (memcmp(it->text, text, len) != 0) continue;
        it->ts = (int64_t)time(NULL);
        it->seq = ++s->next_seq;
        if (source && source[0]) snprintf(it->source, sizeof it->source, "%s", source);
        cv_store_move_to_top(s, i);
        return &s->items[s->count - 1];
    }

    cv_item *it = append_slot(s);
    if (!it) return NULL;
    it->text = malloc((size_t)len + 1);
    if (!it->text) {
        s->count--;
        return NULL;
    }
    memcpy(it->text, text, len);
    it->text[len] = 0;
    it->text_len = len;
    it->id = s->next_id++;
    it->ts = (int64_t)time(NULL);
    it->seq = ++s->next_seq;
    it->kind = kind;
    it->hash = hash;
    if (source) snprintf(it->source, sizeof it->source, "%s", source);
    if (is_new) *is_new = true;
    cv_store_append(s, it);
    cv_store_trim(s);
    return it;
}

cv_item *cv_store_push_image(cv_store *s, const uint8_t *rgba, int32_t w, int32_t h, uint32_t len,
                             const char *source, int32_t src_w, int32_t src_h) {
    if (!rgba || len == 0) return NULL;
    uint32_t hash = cv_hash(rgba, len);

    for (int i = 0; i < s->count; i++) {
        cv_item *it = &s->items[i];
        if (it->kind != CV_IMAGE || it->hash != hash || it->rgba_len != len) continue;
        if (memcmp(it->rgba, rgba, len) != 0) continue;
        it->ts = (int64_t)time(NULL);
        it->seq = ++s->next_seq;
        cv_store_move_to_top(s, i);
        return &s->items[s->count - 1];
    }

    cv_item *it = append_slot(s);
    if (!it) return NULL;
    it->rgba = malloc(len);
    if (!it->rgba) {
        s->count--;
        return NULL;
    }
    memcpy(it->rgba, rgba, len);
    it->rgba_len = len;
    it->img_w = src_w > 0 ? src_w : w;
    it->img_h = src_h > 0 ? src_h : h;
    it->thumb_w = w;
    it->thumb_h = h;
    it->id = s->next_id++;
    it->ts = (int64_t)time(NULL);
    it->seq = ++s->next_seq;
    it->kind = CV_IMAGE;
    it->hash = hash;
    if (source) snprintf(it->source, sizeof it->source, "%s", source);
    cv_store_append(s, it);
    cv_store_trim(s);
    return it;
}

bool cv_store_restore(cv_store *s, const cv_item *it) {
    if (!it) return false;
    cv_item *slot = append_slot(s);
    if (!slot) return false;
    if (!cv_item_clone(slot, it)) {
        s->count--;
        return false;
    }
    slot->thumb = 0;
    if (it->id >= s->next_id) s->next_id = it->id + 1;
    if (it->seq > s->next_seq) s->next_seq = it->seq;
    if (s->count > 1) qsort(s->items, (size_t)s->count, sizeof *s->items, cmp_time);
    cv_store_append(s, slot);
    cv_store_trim(s);
    return true;
}

void cv_store_trim(cv_store *s) {
    while (s->count > s->max_items) {
        int victim = -1;
        for (int i = 0; i < s->count; i++)
            if (!s->items[i].pinned) {
                victim = i;
                break;
            }
        if (victim < 0) break;
        cv_store_remove_at(s, victim);
    }

    int images = 0;
    for (int i = 0; i < s->count; i++) images += s->items[i].kind == CV_IMAGE;
    while (images > s->max_images) {
        int victim = -1;
        for (int i = 0; i < s->count; i++)
            if (s->items[i].kind == CV_IMAGE && !s->items[i].pinned) {
                victim = i;
                break;
            }
        if (victim < 0) break;
        cv_store_remove_at(s, victim);
        images--;
    }
}

/* --- classification -------------------------------------------------- */

static bool starts_with(const char *s, const char *prefix) {
    return strncmp(s, prefix, strlen(prefix)) == 0;
}

static bool contains_ci(const char *hay, const char *needle) {
    size_t n = strlen(needle);
    if (!n) return true;
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < n && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == n) return true;
    }
    return false;
}

static bool looks_hex_colour(const char *t) {
    if (t[0] != '#') return false;
    int n = 0;
    while (isxdigit((unsigned char)t[1 + n])) n++;
    if (t[1 + n] != 0) return false;
    return n == 3 || n == 6 || n == 8;
}

/* "C:\Users\me\file.pdf", "\\server\share\x" or "/usr/local/bin": one line,
 * no spaces in the middle, and a separator after the first character. */
static bool looks_like_path(const char *t) {
    if (strchr(t, '\n')) return false;
    bool drive = isalpha((unsigned char)t[0]) && t[1] == ':' && (t[2] == '\\' || t[2] == '/');
    bool unc = t[0] == '\\' && t[1] == '\\';
    bool posix = t[0] == '/' && strchr(t + 1, '/');
    if (!drive && !unc && !posix) return false;
    size_t len = strlen(t);
    if (len < 4 || len > 512) return false;
    int spaces = 0;
    for (size_t i = 0; i < len; i++)
        if (t[i] == ' ') {
            if (++spaces > 2) return false;
        }
    return true;
}

cv_kind cv_classify(const char *text, size_t len) {
    if (!text) return CV_TEXT;
    const char *t = text;
    while (*t == ' ' || *t == '\n' || *t == '\r' || *t == '\t') t++;
    size_t rest = len - (size_t)(t - text);

    if (looks_hex_colour(t) && rest <= 9) return CV_COLOR;
    if (starts_with(t, "http://") || starts_with(t, "https://") || starts_with(t, "ftp://") ||
        starts_with(t, "file://") || starts_with(t, "www."))
        return CV_LINK;
    if (looks_like_path(t)) return CV_FILE;

    if (rest < 24) return CV_TEXT;

    int score = 0;
    if (starts_with(t, "#!")) score += 5;
    if (starts_with(t, "#include") || starts_with(t, "#define")) score += 5;
    if (strstr(t, "```")) score += 4;
    if (strstr(t, "</") && strstr(t, ">")) score += 3;
    if (strstr(t, "();") || strstr(t, ");\n")) score += 2;
    if (strstr(t, "=>") || strstr(t, "->") || strstr(t, "::")) score += 1;
    if (strstr(t, "function ") || strstr(t, "def ") || strstr(t, "class ") || strstr(t, "const ") ||
        strstr(t, "import ") || strstr(t, "return "))
        score += 2;
    if (strstr(t, "{\n") || strstr(t, "}\n")) score += 1;
    /* queries and stylesheets read as code too, without a single brace */
    if (contains_ci(t, "select ") && contains_ci(t, "from ")) score += 4;
    if (strstr(t, "px;") || strstr(t, "rem;") || strstr(t, "px }") || contains_ci(t, "font-size:"))
        score += 3;
    /* a shell command is a snippet people keep around */
    if (starts_with(t, "npm ") || starts_with(t, "git ") || starts_with(t, "cd ") ||
        starts_with(t, "sudo ") || starts_with(t, "docker ") || starts_with(t, "curl ") ||
        starts_with(t, "pip ") || starts_with(t, "$ "))
        score += 3;

    /* indented lines: a block of layout or code rather than prose */
    int lines = 0, indented = 0;
    for (const char *p = t; *p; p++) {
        if (p == t || p[-1] == '\n') {
            if (p[0] == '\n') continue;
            lines++;
            if (p[0] == '\t' || (p[0] == ' ' && p[1] == ' ')) indented++;
        }
    }
    if (lines >= 3 && indented * 2 >= lines) score += 2;

    return score >= 3 ? CV_CODE : CV_TEXT;
}

/* --- formatting ------------------------------------------------------ */

static void local_time(time_t t, struct tm *out) {
#ifdef _WIN32
    localtime_s(out, &t);
#else
    localtime_r(&t, out);
#endif
}

void cv_relative_short(int64_t ts, char *out, size_t cap) {
    const cv_i18n *t = cv_tr();
    time_t now = time(NULL);
    double d = difftime(now, (time_t)ts);
    if (d < 60) snprintf(out, cap, "%s", t->time_now);
    else if (d < 3600) snprintf(out, cap, t->fmt_time_min, (int)(d / 60));
    else if (d < 86400) snprintf(out, cap, t->fmt_time_hr, (int)(d / 3600));
    else if (d < 86400 * 7) snprintf(out, cap, t->fmt_time_day, (int)(d / 86400));
    else {
        struct tm tmv;
        time_t tv = (time_t)ts;
        local_time(tv, &tmv);
        int m = tmv.tm_mon >= 0 && tmv.tm_mon < 12 ? tmv.tm_mon : 0;
        snprintf(out, cap, t->fmt_date_short, t->months[m], tmv.tm_mday);
    }
}

void cv_relative_long(int64_t ts, char *out, size_t cap) {
    const cv_i18n *t = cv_tr();
    time_t now = time(NULL);
    double d = difftime(now, (time_t)ts);
    struct tm tmv;
    time_t tv = (time_t)ts;
    local_time(tv, &tmv);
    char clock[16];
    strftime(clock, sizeof clock, "%H:%M", &tmv);
    int m = tmv.tm_mon >= 0 && tmv.tm_mon < 12 ? tmv.tm_mon : 0;
    if (d < 45) snprintf(out, cap, "%s", t->time_just_now);
    else if (d < 90) snprintf(out, cap, "%s", t->time_min_ago_one);
    else if (d < 3600) snprintf(out, cap, t->fmt_time_min_ago, (int)(d / 60));
    else if (d < 5400) snprintf(out, cap, "%s", t->time_hr_ago_one);
    else if (d < 86400) snprintf(out, cap, t->fmt_time_hr_ago, (int)(d / 3600));
    else if (d < 86400 * 2) snprintf(out, cap, t->fmt_time_yesterday, clock);
    else snprintf(out, cap, t->fmt_date_long, t->months[m], tmv.tm_mday, clock);
}

bool cv_start_of_today(int64_t ts) {
    time_t now = time(NULL), t = (time_t)ts;
    struct tm a, b;
    local_time(now, &a);
    local_time(t, &b);
    return a.tm_year == b.tm_year && a.tm_yday == b.tm_yday;
}

void cv_format_size(uint64_t bytes, char *out, size_t cap) {
    if (bytes < 1024) snprintf(out, cap, "%llu B", (unsigned long long)bytes);
    else if (bytes < 1024 * 1024) snprintf(out, cap, "%.1f KB", (double)bytes / 1024.0);
    else snprintf(out, cap, "%.1f MB", (double)bytes / (1024.0 * 1024.0));
}

void cv_single_line(const char *text, char *out, size_t cap) {
    if (!cap) return;
    size_t w = 0;
    bool space = false;
    const char *p = text ? text : "";
    out[0] = 0;
    while (*p) {
        unsigned char c = (unsigned char)*p;
        if (c == '\n' || c == '\r' || c == '\t' || c == ' ') {
            if (w > 0) space = true;
            p++;
            continue;
        }
        /* copy whole characters only: a preview must not end mid-sequence */
        int n = 1;
        if (c >= 0xF0) n = 4;
        else if (c >= 0xE0) n = 3;
        else if (c >= 0xC0) n = 2;
        if (w + (size_t)n + (space ? 1u : 0u) + 1u > cap) break;
        int k = 0;
        for (; k < n; k++)
            if (!p[k]) break;
        if (k < n) break;
        if (space) {
            out[w++] = ' ';
            space = false;
        }
        for (int i = 0; i < n; i++) out[w++] = p[i];
        p += n;
    }
    out[w] = 0;
}

int cv_line_count(const char *text, uint32_t len) {
    if (!text || !len) return 0;
    int lines = 1;
    for (uint32_t i = 0; i < len; i++)
        if (text[i] == '\n') lines++;
    return lines;
}

int cv_count_words(const char *text, uint32_t len) {
    int words = 0;
    bool in_word = false;
    for (uint32_t i = 0; i < len; i++) {
        char c = text[i];
        bool word = !(c == ' ' || c == '\n' || c == '\r' || c == '\t');
        if (!word) {
            in_word = false;
        } else if (!in_word) {
            in_word = true;
            words++;
        }
    }
    return words;
}

/* The bundled faces cover Latin, Greek and Cyrillic. Everything above U+2E80 is
 * someone else's script: CJK, kana, Hangul, fullwidth punctuation. Malformed
 * bytes are skipped one at a time rather than rejected, so a damaged clip still
 * gets a fair answer for the rest of its text. */
bool cv_text_has_cjk(const char *text, uint32_t len) {
    if (!text) return false;
    uint32_t i = 0;
    while (i < len) {
        unsigned char c = (unsigned char)text[i];
        uint32_t cp, extra;
        if (c < 0x80) { i++; continue; }
        else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; extra = 1; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; extra = 2; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; extra = 3; }
        else { i++; continue; }
        if (i + extra >= len) return false;
        bool ok = true;
        for (uint32_t k = 1; k <= extra; k++) {
            unsigned char cc = (unsigned char)text[i + k];
            if ((cc & 0xC0) != 0x80) { ok = false; break; }
            cp = (cp << 6) | (cc & 0x3F);
        }
        if (ok && (cp >= 0x2E80 && cp <= 0xD7AF)) return true;   /* CJK, kana, Hangul */
        if (ok && ((cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0xFF00 && cp <= 0xFFEF))) return true;
        i += ok ? extra + 1 : 1;
    }
    return false;
}

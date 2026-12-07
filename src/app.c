/* ClipVault: the app itself, built with CUI.
 *
 * Three columns: the views on the left, the clips in the middle, the open
 * clip on the right. The list is virtualised, so a vault with thousands of
 * clips builds only the rows you can see. Everything is redrawn from state
 * every frame; there are no widgets to keep in sync.
 */
#include <cui/cui.h>
#include <cui/cui_app.h>

#include "clipvault.h"
#include "i18n.h"
#include "text_view.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define ROW_H 56.0f
#define PREVIEW_CHARS 6000
#define SIDEBAR_W 228.0f

/* The active string table; every visible string comes from here. */
#define T cv_tr()

enum {
    V_ALL = 0,
    V_PINNED,
    V_TODAY,
    V_TEXT,
    V_CODE,
    V_LINK,
    V_IMAGE,
    V_FILE,
    V_COLOR,
    V_COUNT
};

typedef struct cv_tex {
    uint64_t id;
    uintptr_t tex;
    int w, h;
} cv_tex;

typedef struct cv_app {
    cv_store store;
    cv_capture cap;

    char query[96];
    int view;
    int selected; /* index into store.items, -1 for none */
    int *order;   /* store indices, pinned first, then newest first */
    int order_n, order_cap;

    float split;
    bool settings_open, confirm_open, palette_open;
    int theme_mode; /* 0 light, 1 dark, 2 system */
    int accent;
    int lang; /* cv_lang */
    bool capture_on, capture_images;
    float max_items_f;
    bool theme_dirty, accent_dirty, settings_dirty;
    int frames_since_save;

    int undo_toast;
    cv_item undo_item;
    bool undo_valid;

    cv_tex tex[128];
    int tex_n;
    int last_count; /* textures are swept when the vault loses a clip */

    int reveal; /* row index in order to bring into view, -1 for none */
    bool focus_search;
    int cjk_state;         /* 0 not loaded, 1 loaded, -1 no system face found */
    int cjk_scanned;       /* store count the scan below last looked at */
    bool cjk_in_store;     /* ... and whether it found a CJK character */
    bool confirm_keep_pinned;
    bool icon_set;         /* the window's icons, done on the first frame */

    /* the open clip's body, laid out so the mouse can select it */
    cv_text_view tv;
    cui_ctx *ui;
    float body_w;      /* the body canvas width of the last frame */
    bool mouse_edge;   /* the left button went down this frame */
    bool mouse_down;   /* ... and was down last frame */

    char dir[768];
    bool demo;
} cv_app;

/* --- settings -------------------------------------------------------- */

static void settings_path(const cv_app *a, char *out, size_t cap) {
    snprintf(out, cap, "%s\\settings.ini", a->dir);
}

static void settings_load(cv_app *a) {
    a->capture_on = true;
    a->capture_images = true;
    a->max_items_f = 500;
    a->theme_mode = 2;
    a->accent = CUI_ACCENT_BLUE;
    a->lang = cv_system_lang();
    a->split = 0.44f;

    char path[800];
    settings_path(a, path, sizeof path);
    FILE *f = fopen(path, "rb");
    if (!f) {
        cv_i18n_set((cv_lang)a->lang);
        return;
    }
    char line[256];
    while (fgets(line, sizeof line, f)) {
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        const char *key = line;
        int value = atoi(eq + 1);
        if (strcmp(key, "capture") == 0) a->capture_on = value != 0;
        else if (strcmp(key, "images") == 0) a->capture_images = value != 0;
        else if (strcmp(key, "max") == 0 && value >= 50 && value <= 5000) a->max_items_f = (float)value;
        else if (strcmp(key, "theme") == 0 && value >= 0 && value <= 2) a->theme_mode = value;
        else if (strcmp(key, "accent") == 0 && value >= 0 && value < CUI_ACCENT_COUNT) a->accent = value;
        else if (strcmp(key, "lang") == 0 && value >= 0 && value < CV_LANG_COUNT) a->lang = value;
        else if (strcmp(key, "split") == 0 && value >= 25 && value <= 75) a->split = (float)value / 100.0f;
    }
    fclose(f);
    cv_i18n_set((cv_lang)a->lang);
    a->store.max_items = (int)a->max_items_f;
}

static void settings_save(cv_app *a) {
    char path[800];
    settings_path(a, path, sizeof path);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "capture=%d\nimages=%d\nmax=%d\ntheme=%d\naccent=%d\nlang=%d\nsplit=%d\n",
            a->capture_on ? 1 : 0, a->capture_images ? 1 : 0, (int)a->max_items_f, a->theme_mode,
            a->accent, a->lang, (int)(a->split * 100));
    fclose(f);
    a->settings_dirty = false;
}

/* --- kinds ----------------------------------------------------------- */

static const char *kind_name(cv_kind k) {
    int i = (int)k;
    if (i < 0 || i > 5) i = 0;
    return T->kind_name[i];
}

static const char *kind_icon(cv_kind k) {
    switch (k) {
    case CV_CODE: return CUI_ICON_CODE;
    case CV_LINK: return CUI_ICON_LINK;
    case CV_COLOR: return CUI_ICON_PALETTE;
    case CV_IMAGE: return CUI_ICON_IMAGE;
    case CV_FILE: return CUI_ICON_FILE;
    default: return CUI_ICON_TYPE;
    }
}

static cui_tone kind_tone(cv_kind k) {
    switch (k) {
    case CV_CODE: return CUI_TONE_VIOLET;
    case CV_LINK: return CUI_TONE_INFO;
    case CV_COLOR: return CUI_TONE_TEAL;
    case CV_IMAGE: return CUI_TONE_ROSE;
    case CV_FILE: return CUI_TONE_WARNING;
    default: return CUI_TONE_NEUTRAL;
    }
}

static const char *view_name(int v) {
    switch (v) {
    case V_PINNED: return T->view_pinned;
    case V_TODAY: return T->view_today;
    case V_TEXT: return T->view_text;
    case V_CODE: return T->view_code;
    case V_LINK: return T->view_links;
    case V_IMAGE: return T->view_images;
    case V_FILE: return T->view_files;
    case V_COLOR: return T->view_colours;
    default: return T->view_all;
    }
}

static const char *view_empty(int v) {
    switch (v) {
    case V_PINNED: return T->empty_pinned;
    case V_TODAY: return T->empty_today;
    case V_TEXT: return T->empty_text;
    case V_CODE: return T->empty_code;
    case V_LINK: return T->empty_link;
    case V_IMAGE: return T->empty_image;
    case V_FILE: return T->empty_file;
    case V_COLOR: return T->empty_colour;
    default: return T->empty_all;
    }
}

/* --- textures -------------------------------------------------------- */

static uintptr_t thumb_for(cui_ctx *ui, cv_app *a, const cv_item *it) {
    if (it->kind != CV_IMAGE || !it->rgba) return 0;
    for (int i = 0; i < a->tex_n; i++)
        if (a->tex[i].id == it->id) return a->tex[i].tex;
    if (a->tex_n >= (int)(sizeof a->tex / sizeof a->tex[0])) return 0;
    int w = it->thumb_w, h = it->thumb_h;
    if (w <= 0 || h <= 0) return 0;
    if ((size_t)w * (size_t)h * 4u != it->rgba_len) return 0;
    cui_texture tex = cui_image_create(ui, w, h, it->rgba);
    if (!tex) return 0;
    a->tex[a->tex_n].id = it->id;
    a->tex[a->tex_n].tex = tex;
    a->tex[a->tex_n].w = w;
    a->tex[a->tex_n].h = h;
    a->tex_n++;
    return tex;
}

static const cv_tex *thumb_size(const cv_app *a, uint64_t id) {
    for (int i = 0; i < a->tex_n; i++)
        if (a->tex[i].id == id) return &a->tex[i];
    return NULL;
}

static bool store_has(const cv_app *a, uint64_t id) {
    for (int i = 0; i < a->store.count; i++)
        if (a->store.items[i].id == id) return true;
    return false;
}

static void purge_textures(cui_ctx *ui, cv_app *a) {
    for (int i = a->tex_n - 1; i >= 0; i--) {
        if (store_has(a, a->tex[i].id)) continue;
        cui_image_destroy(ui, a->tex[i].tex);
        a->tex[i] = a->tex[a->tex_n - 1];
        a->tex_n--;
    }
}

/* --- view model ------------------------------------------------------ */

static bool item_matches(const cv_app *a, const cv_item *it) {
    if (a->view == V_PINNED && !it->pinned) return false;
    if (a->view == V_TODAY && !cv_start_of_today(it->ts)) return false;
    if (a->view == V_TEXT && it->kind != CV_TEXT) return false;
    if (a->view == V_CODE && it->kind != CV_CODE) return false;
    if (a->view == V_LINK && it->kind != CV_LINK) return false;
    if (a->view == V_IMAGE && it->kind != CV_IMAGE) return false;
    if (a->view == V_FILE && it->kind != CV_FILE) return false;
    if (a->view == V_COLOR && it->kind != CV_COLOR) return false;
    if (!a->query[0]) return true;

    char needle[96];
    snprintf(needle, sizeof needle, "%s", a->query);
    for (char *p = needle; *p; p++) *p = (char)tolower((unsigned char)*p);
    if (it->source[0]) {
        /* the kind is searchable under either language's name */
        char hay[192];
        int k = (int)it->kind;
        if (k < 0 || k > 5) k = 0;
        snprintf(hay, sizeof hay, "%s %s %s", it->source, cv_table(CV_LANG_EN)->kind_name[k],
                 cv_table(CV_LANG_ZH)->kind_name[k]);
        for (char *p = hay; *p; p++) *p = (char)tolower((unsigned char)*p);
        if (strstr(hay, needle)) return true;
    }
    if (!it->text) return false;
    size_t nl = strlen(needle);
    for (uint32_t i = 0; i + nl <= it->text_len; i++) {
        uint32_t k = 0;
        while (k < nl && tolower((unsigned char)it->text[i + k]) == (unsigned char)needle[k]) k++;
        if (k == nl) return true;
    }
    return false;
}

static void build_order(cv_app *a) {
    if (a->order_cap < a->store.cap + 1) {
        int cap = a->store.cap + 8;
        int *order = realloc(a->order, (size_t)cap * sizeof *order);
        if (!order) return;
        a->order = order;
        a->order_cap = cap;
    }
    a->order_n = 0;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = a->store.count - 1; i >= 0; i--) {
            cv_item *it = &a->store.items[i];
            if (it->pinned != (pass == 0)) continue;
            if (!item_matches(a, it)) continue;
            a->order[a->order_n++] = i;
        }
    }
}

static int order_position(const cv_app *a, int store_index) {
    for (int i = 0; i < a->order_n; i++)
        if (a->order[i] == store_index) return i;
    return -1;
}

static cv_item *current_item(cv_app *a) {
    if (a->selected < 0 || a->selected >= a->store.count) return NULL;
    return &a->store.items[a->selected];
}

static void clamp_selection(cv_app *a) {
    if (a->store.count == 0 || a->order_n == 0) {
        a->selected = -1;
        return;
    }
    if (a->selected < 0 || a->selected >= a->store.count || order_position(a, a->selected) < 0)
        a->selected = a->order[0];
}

static void select_step(cv_app *a, int delta) {
    if (a->order_n == 0) return;
    int pos = order_position(a, a->selected);
    if (pos < 0) {
        a->selected = a->order[delta > 0 ? 0 : a->order_n - 1];
        a->reveal = a->selected >= 0 ? order_position(a, a->selected) : -1;
        return;
    }
    pos += delta;
    if (pos < 0) pos = 0;
    if (pos >= a->order_n) pos = a->order_n - 1;
    a->selected = a->order[pos];
    a->reveal = pos;
}

/* --- actions --------------------------------------------------------- */

static void copy_selected(cui_ctx *ui, cv_app *a) {
    cv_item *it = current_item(a);
    if (!it || !it->text) {
        if (it) cui_toast(ui, T->toast_picture_blocked, .tone = CUI_TONE_WARNING);
        return;
    }
    cv_capture_copy(it->text);
    a->cap.skip_once = true;
    char preview[96];
    cv_single_line(it->text, preview, sizeof preview);
    cui_toast(ui, T->toast_copied, .description = preview, .tone = CUI_TONE_SUCCESS);
}

/* The part of the open clip the mouse picked, copied on its own. */
static void copy_view_selection(cui_ctx *ui, cv_app *a) {
    int bytes = cv_tv_selection_len(&a->tv);
    if (bytes <= 0) return;
    char *buf = cui_frame_alloc(ui, (size_t)bytes + 1);
    if (!buf) return;
    if (!cv_tv_selection_text(&a->tv, buf, (size_t)bytes + 1)) return;

    int chars = cv_tv_selection_chars(&a->tv);
    cv_capture_copy(buf);
    a->cap.skip_once = true;
    char note[96];
    snprintf(note, sizeof note, T->toast_selection_copied, chars,
             cv_unit(chars, T->unit_char_one, T->unit_char_many));
    cui_toast(ui, note, .tone = CUI_TONE_SUCCESS);
}

static void delete_selected(cv_app *a) {
    if (a->selected < 0 || a->selected >= a->store.count) return;
    int pos = order_position(a, a->selected);
    cv_item *it = &a->store.items[a->selected];
    if (a->undo_valid) cv_item_free(&a->undo_item);
    a->undo_valid = cv_item_clone(&a->undo_item, it);
    cv_store_remove_at(&a->store, a->selected);
    cv_store_save(&a->store);
    build_order(a);
    if (a->order_n == 0) a->selected = -1;
    else a->selected = a->order[pos < a->order_n ? pos : a->order_n - 1];
}

static void toggle_pin(cv_app *a) {
    cv_item *it = current_item(a);
    if (!it) return;
    cv_store_toggle_pin(&a->store, a->selected);
    cv_store_save(&a->store);
}

static void clear_history(cv_app *a, bool keep_pinned) {
    cv_store_clear(&a->store, keep_pinned);
    cv_store_save(&a->store);
    a->undo_valid = false;
    build_order(a);
    a->selected = a->order_n ? a->order[0] : -1;
}

/* --- small pieces ---------------------------------------------------- */

static void storage_text(const cv_app *a, char *out, size_t cap) {
    uint64_t bytes = 0;
    for (int i = 0; i < a->store.count; i++) bytes += a->store.items[i].text_len + a->store.items[i].rgba_len;
    char size[32];
    cv_format_size(bytes, size, sizeof size);
    snprintf(out, cap, T->fmt_storage, a->store.count,
             cv_unit(a->store.count, T->unit_clip_one, T->unit_clip_many), size);
}

static void kind_detail(const cv_item *it, char *out, size_t cap) {
    switch (it->kind) {
    case CV_CODE: {
        int n = cv_line_count(it->text, it->text_len);
        snprintf(out, cap, "%d %s", n, cv_unit(n, T->unit_line_one, T->unit_line_many));
        break;
    }
    case CV_IMAGE: snprintf(out, cap, "%d × %d", it->img_w, it->img_h); break;
    case CV_FILE: {
        int files = 1;
        for (uint32_t i = 0; it->text && i < it->text_len; i++)
            if (it->text[i] == '\n') files++;
        snprintf(out, cap, "%d %s", files, cv_unit(files, T->unit_file_one, T->unit_file_many));
        break;
    }
    case CV_COLOR: snprintf(out, cap, "%s", it->text ? it->text : ""); break;
    case CV_LINK: {
        const char *host = it->text ? it->text : "";
        const char *sep = strstr(host, "://");
        host = sep ? sep + 3 : host;
        if (strncmp(host, "www.", 4) == 0) host += 4;
        size_t n = strcspn(host, "/?#");
        snprintf(out, cap, "%.*s", (int)(n < 40 ? n : 40), host);
        break;
    }
    default: {
        if (!it->text_len) {
            snprintf(out, cap, "%s", T->value_empty);
            break;
        }
        char size[32];
        cv_format_size(it->text_len, size, sizeof size);
        snprintf(out, cap, "%s", size);
        break;
    }
    }
}

/* --- rows ------------------------------------------------------------ */

typedef struct {
    bool hovered, selected;
} cv_row_bg;

static void paint_row(cui_ctx *ui, cui_rect r, void *user) {
    cv_row_bg *b = user;
    if (b->selected) {
        cui_draw_rect(ui, r, CUI_CORNERS(10), cui_token_color(ui, CUI_TOKEN_ACTIVE));
        cui_rect mark = { r.x + 3, r.y + r.h * 0.5f - 9, 2.5f, 18 };
        cui_draw_rect(ui, mark, CUI_CORNERS(2), cui_token_color(ui, CUI_TOKEN_ACCENT));
    } else if (b->hovered) {
        cui_draw_rect(ui, r, CUI_CORNERS(10), cui_token_color(ui, CUI_TOKEN_HOVER));
    }
}

static void clip_row(cui_ctx *ui, cv_app *a, int order_index) {
    int index = a->order[order_index];
    cv_item *it = &a->store.items[index];

    char preview[220];
    if (it->kind == CV_IMAGE) {
        /* the thumbnail says what it is; the row only adds its size */
        snprintf(preview, sizeof preview, "%d × %d", it->img_w, it->img_h);
    } else if (it->text && it->text_len) {
        cv_single_line(it->text, preview, sizeof preview);
        if (!preview[0]) snprintf(preview, sizeof preview, "%s", T->value_blank);
    } else {
        snprintf(preview, sizeof preview, "%s", T->value_empty);
    }

    char detail[64], meta[160], when[32];
    kind_detail(it, detail, sizeof detail);
    if (it->kind == CV_IMAGE && it->source[0])
        snprintf(meta, sizeof meta, "%s  ·  %s", kind_name(it->kind), it->source);
    else if (it->source[0])
        snprintf(meta, sizeof meta, "%s  ·  %s  ·  %s", kind_name(it->kind), detail, it->source);
    else snprintf(meta, sizeof meta, "%s  ·  %s", kind_name(it->kind), detail);
    cv_relative_short(it->ts, when, sizeof when);

    cui_push_id_int(ui, (int)(it->id & 0x7fffffff));
    cui_box(ui, .dir = CUI_STACK, .width = CUI_FILL, .height = CUI_PX(ROW_H)) {
        bool *hover = cui_state(ui, cui_make_id(ui, "hover"), sizeof(bool));
        cv_row_bg bg = { *hover, a->selected == index };
        cui_canvas_result res = cui_canvas(ui, "bg", CUI_FILL, CUI_PX(ROW_H), paint_row, &bg, sizeof bg);
        *hover = res.hovered;
        if (res.clicked) a->selected = index;

        cui_row(ui, .width = CUI_FILL, .height = CUI_PX(ROW_H), .pad_left = 8, .pad_right = 12, .gap = 10,
                .align = CUI_ALIGN_CENTER) {
            uintptr_t tex = it->kind == CV_IMAGE ? thumb_for(ui, a, it) : 0;
            if (tex) {
                const cv_tex *t = thumb_size(a, it->id);
                float ar = (t && t->h) ? (float)t->w / (float)t->h : 1.0f;
                cui_size w = CUI_PX(38), h = CUI_PX(38);
                if (ar > 1.05f) h = CUI_PX(38 / ar);
                else if (ar < 0.95f) w = CUI_PX(38 * ar);
                cui_image(ui, tex, .width = w, .height = h, .radius = 6);
            } else {
                cui_box(ui, .width = CUI_PX(20), .height = CUI_PX(38), .align = CUI_ALIGN_CENTER) {
                    cui_icon(ui, kind_icon(it->kind), 15, CUI_COLOR_TEXT_MUTED);
                }
            }
            cui_column(ui, .gap = 3, .width = CUI_FILL, .justify = CUI_JUSTIFY_CENTER) {
                cui_text(ui, preview, .font = CUI_FONT_MEDIUM, .size = 13, .nowrap = true, .width = CUI_FILL);
                cui_row(ui, .gap = 6, .width = CUI_FILL) {
                    cui_text(ui, meta, .size = 11.5f, .color = CUI_COLOR_TEXT_SECONDARY, .nowrap = true,
                             .width = CUI_FILL);
                }
            }
            cui_column(ui, .gap = 3, .align = CUI_ALIGN_END, .width = CUI_PX(46), .justify = CUI_JUSTIFY_CENTER) {
                cui_text(ui, when, .size = 11, .color = CUI_COLOR_TEXT_MUTED, .nowrap = true, .tabular = true,
                         .align = CUI_TEXT_END, .width = CUI_FILL);
                if (it->pinned) cui_icon(ui, CUI_ICON_BOOKMARK, 11, CUI_COLOR_ACCENT);
                else cui_box(ui, .width = CUI_PX(11), .height = CUI_PX(11)) {}
            }
        }

        cui_context_menu(ui, "clip-menu") {
            if (cui_menu_item(ui, T->act_copy, .icon = CUI_ICON_COPY, .shortcut = "Enter")) {
                a->selected = index;
                copy_selected(ui, a);
            }
            if (cui_menu_item(ui, it->pinned ? T->act_unpin : T->act_pin, .icon = CUI_ICON_BOOKMARK,
                              .shortcut = "Ctrl P")) {
                a->selected = index;
                toggle_pin(a);
            }
            cui_menu_separator(ui);
            if (cui_menu_item(ui, T->act_delete, .icon = CUI_ICON_TRASH_2, .danger = true,
                              .shortcut = "Del")) {
                a->selected = index;
                delete_selected(a);
                int handle = cui_toast(ui, T->toast_deleted, .action = T->act_undo, .show_timer = true);
                a->undo_toast = handle;
            }
        }
    }
    cui_pop_id(ui);
}

/* --- panes ------------------------------------------------------------ */

static void sidebar(cui_ctx *ui, cv_app *a) {
    const struct {
        const char *label, *icon;
        int view;
    } lib[] = {
        { T->view_all, CUI_ICON_CLIPBOARD, V_ALL },
        { T->view_pinned, CUI_ICON_BOOKMARK, V_PINNED },
        { T->view_today, CUI_ICON_CLOCK, V_TODAY },
    };
    const struct {
        const char *label, *icon;
        int view;
    } kinds[] = {
        { T->view_text, CUI_ICON_TYPE, V_TEXT },      { T->view_code, CUI_ICON_CODE, V_CODE },
        { T->view_links, CUI_ICON_LINK, V_LINK },     { T->view_images, CUI_ICON_IMAGE, V_IMAGE },
        { T->view_files, CUI_ICON_FILE, V_FILE },     { T->view_colours, CUI_ICON_PALETTE, V_COLOR },
    };

    int pinned = 0, today = 0;
    for (int i = 0; i < a->store.count; i++) {
        pinned += a->store.items[i].pinned;
        today += cv_start_of_today(a->store.items[i].ts);
    }

    cui_column(ui, .width = CUI_PX(SIDEBAR_W), .height = CUI_FILL, .bg = CUI_COLOR_SURFACE_MUTED) {
        cui_title_bar(ui, "side", .icon = CUI_ICON_CLIPBOARD, .title = a->demo ? T->app_demo : CV_APP_NAME,
                      .no_window_buttons = true, .no_border = true) {
            cui_spacer(ui);
            if (!a->capture_on) cui_badge(ui, T->badge_paused, .tone = CUI_TONE_WARNING, .size = CUI_SIZE_SM);
        }
        cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .pad_x = 10, .pad_y = 10, .gap = 2) {
            for (int i = 0; i < 3; i++) {
                char badge[16];
                int n = lib[i].view == V_PINNED ? pinned : lib[i].view == V_TODAY ? today : a->store.count;
                snprintf(badge, sizeof badge, "%d", n);
                if (cui_nav_item(ui, lib[i].label, .icon = lib[i].icon, .selected = a->view == lib[i].view,
                                 .badge = n ? badge : NULL)) {
                    a->view = lib[i].view;
                    a->selected = -1;
                }
            }
            cui_gap(ui, 12);
            cui_nav_section(ui, T->section_kinds);
            for (int i = 0; i < (int)(sizeof kinds / sizeof kinds[0]); i++) {
                if (cui_nav_item(ui, kinds[i].label, .icon = kinds[i].icon,
                                 .selected = a->view == kinds[i].view)) {
                    a->view = kinds[i].view;
                    a->selected = -1;
                }
            }
            cui_spacer(ui);
            char storage[96];
            storage_text(a, storage, sizeof storage);
            cui_row(ui, .width = CUI_FILL, .pad_x = 10, .pad_y = 6, .gap = 6) {
                cui_text(ui, storage, .size = 11, .color = CUI_COLOR_TEXT_MUTED, .nowrap = true, .width = CUI_FILL);
            }
        }
    }
}

static void title_bar(cui_ctx *ui, cv_app *a) {
    cui_title_bar(ui, "title", .no_border = false) {
        int search = cui_search(ui, "search", a->query, sizeof a->query, .placeholder = T->search_hint,
                                .size = CUI_SIZE_SM, .width = CUI_PX(300), .clearable = true,
                                .autofocus = a->focus_search);
        if (search & CUI_SUBMITTED) copy_selected(ui, a);
        cui_gap(ui, 6);
        if (cui_icon_button(ui, a->capture_on ? CUI_ICON_EYE : CUI_ICON_EYE_OFF, .size = CUI_SIZE_SM,
                            .tooltip = a->capture_on ? T->tip_pause : T->tip_resume,
                            .selected = !a->capture_on)) {
            a->capture_on = !a->capture_on;
            if (a->capture_on) cv_capture_sync(&a->cap);
            a->settings_dirty = true;
            cui_toast(ui, a->capture_on ? T->toast_capture_resumed : T->toast_capture_paused,
                      .description = a->capture_on ? NULL : T->toast_capture_paused_desc);
        }
        cui_spacer(ui);
        if (cui_icon_button(ui, CUI_ICON_GLOBE, .size = CUI_SIZE_SM, .tooltip = T->tip_language)) {
            a->lang = a->lang == CV_LANG_EN ? CV_LANG_ZH : CV_LANG_EN;
            cv_i18n_set((cv_lang)a->lang);
            a->settings_dirty = true;
        }
        bool dark = cui_get_theme_mode(ui) == CUI_THEME_DARK;
        if (cui_icon_button(ui, dark ? CUI_ICON_SUN : CUI_ICON_MOON, .size = CUI_SIZE_SM,
                            .tooltip = T->tip_theme)) {
            a->theme_mode = dark ? 0 : 1;
            a->theme_dirty = true;
            a->settings_dirty = true;
        }
        if (cui_icon_button(ui, CUI_ICON_SETTINGS, .size = CUI_SIZE_SM, .tooltip = T->tip_settings,
                            .shortcut = "Ctrl ,"))
            a->settings_open = true;
    }
}

static void list_pane(cui_ctx *ui, cv_app *a) {
    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .pad_x = 8, .pad_y = 10) {
        cui_row(ui, .width = CUI_FILL, .pad_x = 8, .pad_bottom = 8, .gap = 10, .align = CUI_ALIGN_CENTER) {
            cui_column(ui, .gap = 1, .width = CUI_FILL) {
                cui_heading(ui, view_name(a->view), 4);
                char sub[64];
                if (a->query[0]) snprintf(sub, sizeof sub, T->fmt_of_total, a->order_n, a->store.count);
                else snprintf(sub, sizeof sub, T->fmt_list_sub, a->order_n,
                              cv_unit(a->order_n, T->unit_clip_one, T->unit_clip_many));
                cui_text(ui, sub, .size = 11.5f, .color = CUI_COLOR_TEXT_MUTED, .nowrap = true);
            }
            if (a->query[0] && cui_icon_button(ui, CUI_ICON_X, .size = CUI_SIZE_SM, .tooltip = T->tip_clear_search)) {
                a->query[0] = 0;
                a->selected = -1;
            }
        }
        if (a->order_n == 0) {
            cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .justify = CUI_JUSTIFY_CENTER) {
                bool act = cui_empty_state(ui, a->query[0] ? T->empty_no_match : view_empty(a->view),
                                           .icon = a->query[0] ? CUI_ICON_SEARCH : CUI_ICON_CLIPBOARD,
                                           .description = a->query[0] ? T->empty_no_match_desc
                                                                     : T->empty_copy_hint,
                                           .action = a->query[0] ? T->empty_clear_search : T->empty_paste);
                if (act) {
                    if (a->query[0]) a->query[0] = 0;
                    else cv_capture_force(&a->cap);
                }
            }
        } else {
            int first = 0, last = 0;
            cui_virtual_list(ui, "list", a->order_n, ROW_H, CUI_FILL, &first, &last) {
                for (int i = first; i < last; i++) clip_row(ui, a, i);
            }
            if (a->reveal >= 0) {
                if (a->reveal < first || a->reveal >= last)
                    cui_scroll_to(ui, "list", (float)a->reveal * ROW_H - 2.0f * ROW_H);
                a->reveal = -1;
            }
        }
    }
}

static void preview_header(cui_ctx *ui, cv_app *a, cv_item *it) {
    cui_row(ui, .width = CUI_FILL, .pad_x = 16, .pad_y = 10, .gap = 8, .align = CUI_ALIGN_CENTER) {
        cui_badge(ui, kind_name(it->kind), .tone = kind_tone(it->kind), .icon = kind_icon(it->kind),
                  .size = CUI_SIZE_SM);
        cui_column(ui, .gap = 1, .width = CUI_FILL) {
            cui_text(ui, it->source[0] ? it->source : T->unknown_source, .size = 12,
                     .color = CUI_COLOR_TEXT_SECONDARY, .nowrap = true);
        }
        if (cui_icon_button(ui, CUI_ICON_BOOKMARK, .size = CUI_SIZE_SM,
                            .tooltip = it->pinned ? T->act_unpin : T->act_pin, .shortcut = "Ctrl P",
                            .selected = it->pinned, .color = it->pinned ? CUI_COLOR_ACCENT : CUI_TRANSPARENT))
            toggle_pin(a);
        if (cui_button(ui, T->act_copy, .variant = CUI_BUTTON_PRIMARY, .size = CUI_SIZE_SM,
                       .icon = CUI_ICON_COPY, .shortcut = "Enter", .disabled = !it->text))
            copy_selected(ui, a);
        cui_menu(ui, T->act_actions, .icon_only = true, .icon = CUI_ICON_ELLIPSIS,
                 .placement = CUI_PLACE_BOTTOM_END) {
            if (cui_menu_item(ui, T->act_copy, .icon = CUI_ICON_COPY, .shortcut = "Enter", .disabled = !it->text))
                copy_selected(ui, a);
            if (cui_menu_item(ui, it->pinned ? T->act_unpin : T->act_pin, .icon = CUI_ICON_BOOKMARK,
                              .shortcut = "Ctrl P"))
                toggle_pin(a);
            if (it->text && (it->kind == CV_LINK || it->kind == CV_FILE)) {
                if (cui_menu_item(ui, it->kind == CV_LINK ? T->act_open_link : T->act_open_first_file,
                                  .icon = CUI_ICON_EXTERNAL_LINK)) {
                    char first_line[1024];
                    snprintf(first_line, sizeof first_line, "%s", it->text);
                    char *nl = strchr(first_line, '\n');
                    if (nl) *nl = 0;
                    cv_open_path(first_line);
                }
            }
            cui_menu_separator(ui);
            if (cui_menu_item(ui, T->act_delete, .icon = CUI_ICON_TRASH_2, .danger = true, .shortcut = "Del")) {
                delete_selected(a);
                a->undo_toast = cui_toast(ui, T->toast_deleted, .action = T->act_undo, .show_timer = true);
            }
        }
    }
    cui_separator(ui);
}

/* a big swatch for colour clips, read back from the text itself */
static void preview_colour(cui_ctx *ui, cv_item *it) {
    unsigned r = 0, g = 0, b = 0;
    const char *h = it->text ? it->text : "";
    while (*h == ' ' || *h == '#') h++;
    size_t digits = strspn(h, "0123456789abcdefABCDEF");
    unsigned value = (unsigned)strtoul(h, NULL, 16);
    if (digits == 3) {
        r = ((value >> 8) & 0xF) * 17;
        g = ((value >> 4) & 0xF) * 17;
        b = (value & 0xF) * 17;
    } else {
        r = (value >> 16) & 0xFF;
        g = (value >> 8) & 0xFF;
        b = value & 0xFF;
    }

    cui_color swatch;
    swatch.r = (uint8_t)r;
    swatch.g = (uint8_t)g;
    swatch.b = (uint8_t)b;
    swatch.a = 255;
    cui_box(ui, .width = CUI_FILL, .height = CUI_PX(140), .radius = 12, .bg = swatch, .border = 1,
            .border_color = CUI_COLOR_BORDER_STRONG) {}
    cui_gap(ui, 4);
    cui_text(ui, it->text ? it->text : "", .font = CUI_FONT_MONO, .size = 18);
    cui_textf(ui, "rgb(%u, %u, %u)", r, g, b);
    cui_gap(ui, 2);
    cui_row(ui, .width = CUI_FILL, .gap = 6) {
        for (int i = 0; i < 5; i++) {
            float t = 0.15f + 0.17f * (float)i;
            float l = 1.0f - t * 0.55f;
            cui_color step;
            step.r = (uint8_t)(r * l + 255 * (1.0f - l));
            step.g = (uint8_t)(g * l + 255 * (1.0f - l));
            step.b = (uint8_t)(b * l + 255 * (1.0f - l));
            step.a = 255;
            cui_box(ui, .width = CUI_FILL, .height = CUI_PX(28), .radius = 6, .bg = step, .border = 1,
                    .border_color = CUI_COLOR_BORDER) {}
        }
    }
}

/* --- the body, laid out by hand so the mouse can select it ------------- */

/* Measured with the view's own font, which changes with the clip's kind. */
static float body_measure(void *user, const char *text, int len) {
    cv_app *a = user;
    if (!a->ui) return 0;
    return cui_measure_text(a->ui, (cui_font)a->tv.font, a->tv.size, text, len).width;
}

typedef struct cv_body_paint {
    const cv_text_view *v;
    cui_font font;
    float size, line_h, font_box, inset;
    bool code;
} cv_body_paint;

static void paint_body(cui_ctx *ui, cui_rect r, void *user) {
    const cv_body_paint *p = user;
    const cv_text_view *v = p->v;
    if (!v->built) return;

    if (p->code)
        cui_draw_rect_border(ui, r, CUI_CORNERS(10), cui_token_color(ui, CUI_TOKEN_SURFACE_MUTED),
                             cui_token_color(ui, CUI_TOKEN_BORDER), 1);

    float x0 = r.x + p->inset;
    float y0 = r.y + p->inset;

    if (v->has_selection && v->anchor != v->cursor) {
        int a = v->anchor < v->cursor ? v->anchor : v->cursor;
        int b = v->anchor < v->cursor ? v->cursor : v->anchor;
        cui_color band = cui_token_color(ui, CUI_TOKEN_ACCENT_SUBTLE);
        for (int i = 0; i < v->lay.nlines; i++) {
            const cv_tv_line *ln = &v->lay.lines[i];
            if (b <= ln->c0 || a >= ln->c1) {
                /* a break inside the selection still shows where it runs */
                if (ln->c0 == ln->c1 && a <= ln->c0 && b > ln->c0)
                    cui_draw_rect(ui, (cui_rect){ x0, y0 + (float)i * v->line_h, 4, v->line_h },
                                  CUI_CORNERS(1), band);
                continue;
            }
            float xs = a <= ln->c0 ? 0 : cv_tv_x_of(v, i, a);
            float xe = b >= ln->c1 ? ln->width : cv_tv_x_of(v, i, b);
            if (xe <= xs) continue;
            cui_draw_rect(ui, (cui_rect){ x0 + xs, y0 + (float)i * v->line_h, xe - xs, v->line_h },
                          CUI_CORNERS(2), band);
        }
    }

    cui_color ink = cui_token_color(ui, CUI_TOKEN_FOREGROUND);
    float top = (v->line_h - p->font_box) * 0.5f;
    for (int i = 0; i < v->lay.nlines; i++) {
        const cv_tv_line *ln = &v->lay.lines[i];
        if (ln->c1 <= ln->c0) continue;
        int start = v->lay.chars[ln->c0], end = v->lay.chars[ln->c1];
        cui_draw_text(ui, p->font, p->size, (cui_vec2){ x0, y0 + (float)i * v->line_h + top }, ink,
                      v->lay.disp + start, end - start);
    }
}

/* A byte cut can land inside a UTF-8 character; give the layout whole ones. */
static size_t utf8_prefix(const char *s, size_t len) {
    size_t i = len;
    while (i > 0 && ((unsigned char)s[i - 1] & 0xC0) == 0x80) i--;
    if (i == 0) return len;
    unsigned char lead = (unsigned char)s[i - 1];
    size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
    return (i - 1 + need > len) ? i - 1 : len;
}

static void preview_body(cui_ctx *ui, cv_app *a, cv_item *it) {
    cui_scroll(ui, .id = "detail", .pad = 16, .gap = 12, .fade_edges = true) {
        if (it->kind == CV_IMAGE) {
            uintptr_t tex = thumb_for(ui, a, it);
            const cv_tex *t = thumb_size(a, it->id);
            if (tex && t) {
                float pane = (cui_viewport_size(ui).x - SIDEBAR_W) * (1.0f - a->split) - 44.0f;
                if (pane < 160) pane = 160;
                float w = (float)t->w, h = (float)t->h;
                if (w > pane) {
                    h *= pane / w;
                    w = pane;
                }
                cui_image(ui, tex, .width = CUI_PX(w), .height = CUI_PX(h), .radius = 10);
                cui_textf(ui, T->fmt_thumb_caption, it->img_w, it->img_h, t->w, t->h);
            } else {
                cui_text(ui, T->picture_unreadable, .color = CUI_COLOR_TEXT_SECONDARY);
            }
            return;
        }
        if (it->kind == CV_COLOR) {
            preview_colour(ui, it);
            return;
        }
        if (!it->text) return;

        if (it->kind == CV_LINK) {
            if (cui_link(ui, it->text)) cv_open_path(it->text);
            cui_separator(ui);
        }

        size_t len = it->text_len;
        const char *body = it->text;
        char *trimmed = NULL;
        if (len > PREVIEW_CHARS) {
            trimmed = cui_frame_alloc(ui, PREVIEW_CHARS + 4);
            if (trimmed) {
                size_t cut = utf8_prefix(body, PREVIEW_CHARS);
                memcpy(trimmed, body, cut);
                trimmed[cut] = 0;
                len = cut;
                body = trimmed;
            }
        }
        /* The canvas is as wide as the pane; the width it had last frame is what
         * the text is wrapped for, so the wrap and the rectangle always agree. */
        float canvas_w = a->body_w;
        if (canvas_w < 1) {
            canvas_w = (cui_viewport_size(ui).x - SIDEBAR_W) * (1.0f - a->split) - 34.0f;
            if (canvas_w < 120) canvas_w = 120;
        }

        bool mono = it->kind == CV_CODE || it->kind == CV_FILE;
        cui_font font = mono ? CUI_FONT_MONO : CUI_FONT_BODY;
        float size = mono ? 12.5f : cui_theme_get(ui)->text_body;
        float line_h = size * (mono ? 1.55f : 1.62f);
        float inset = mono ? 13.0f : 0.0f; /* the code box keeps its padding */
        float text_w = canvas_w - inset * 2;
        if (text_w < 40) text_w = 40;

        if (a->tv.item != it->id) cv_tv_clear_selection(&a->tv);
        cv_tv_layout_for(&a->tv, it->id, body, len, text_w, (int)font, size, line_h, a, body_measure);

        cui_text_metrics fm = cui_measure_text(ui, font, size, "Hg", 2);
        cv_body_paint paint = { &a->tv, font, size, line_h, fm.ascent + fm.descent, inset, mono };
        cui_canvas_result res = cui_canvas(ui, "body", CUI_FILL, CUI_PX(cv_tv_height(&a->tv) + inset * 2),
                                           paint_body, &paint, sizeof paint);
        if (res.rect.w > 1) a->body_w = res.rect.w;

        /* drag to select, double click for a word */
        a->tv.hovered = res.hovered;
        bool down = cui_mouse_down(ui, CUI_MOUSE_LEFT);
        if (a->tv.dragging || (res.hovered && a->mouse_edge)) cui_set_cursor(ui, CUI_CURSOR_TEXT);
        if (a->tv.built && res.rect.w > 1) {
            if (res.hovered && a->mouse_edge) {
                int ci = cv_tv_hit(&a->tv, res.mouse.x - inset, res.mouse.y - inset);
                double now = cui_time(ui);
                if ((cui_key_mods(ui) & CUI_MOD_SHIFT) && (a->tv.has_selection || a->tv.anchor != 0)) {
                    /* shift extends what is already selected instead of starting over */
                    a->tv.cursor = ci;
                    a->tv.has_selection = a->tv.cursor != a->tv.anchor;
                    a->tv.dragging = true;
                } else if (now - a->tv.last_click < 0.45 && abs(ci - a->tv.last_click_at) <= 2) {
                    int w0, w1;
                    cv_tv_word_at(&a->tv, ci, &w0, &w1);
                    a->tv.anchor = w0;
                    a->tv.cursor = w1;
                    a->tv.has_selection = w1 > w0;
                    a->tv.dragging = false;
                } else {
                    a->tv.anchor = a->tv.cursor = ci;
                    a->tv.has_selection = false;
                    a->tv.dragging = true;
                }
                a->tv.last_click = now;
                a->tv.last_click_at = ci;
            } else if (a->tv.dragging) {
                if (down) {
                    a->tv.cursor = cv_tv_hit(&a->tv, res.mouse.x - inset, res.mouse.y - inset);
                    a->tv.has_selection = a->tv.cursor != a->tv.anchor;
                } else {
                    a->tv.dragging = false;
                }
            }
        }
        if (it->text_len > PREVIEW_CHARS)
            cui_textf(ui, T->fmt_trimmed, PREVIEW_CHARS, (int)it->text_len);
    }
}

static void preview_footer(cui_ctx *ui, cv_item *it) {
    char left[160], right[96], detail[64];
    kind_detail(it, detail, sizeof detail);
    cv_relative_long(it->ts, right, sizeof right);
    if (it->kind == CV_IMAGE) {
        snprintf(left, sizeof left, T->fmt_footer_image, detail, it->source[0] ? it->source : T->unknown_app);
    } else if (it->text) {
        char size[32];
        int lines = cv_line_count(it->text, it->text_len);
        cv_format_size(it->text_len, size, sizeof size);
        snprintf(left, sizeof left, T->fmt_footer_text, (int)it->text_len,
                 cv_unit((int)it->text_len, T->unit_char_one, T->unit_char_many), lines,
                 cv_unit(lines, T->unit_line_one, T->unit_line_many), size);
    } else {
        snprintf(left, sizeof left, "%s", detail);
    }
    cui_separator(ui);
    cui_row(ui, .width = CUI_FILL, .pad_x = 16, .pad_y = 8, .gap = 8) {
        cui_text(ui, left, .size = 11, .color = CUI_COLOR_TEXT_MUTED, .nowrap = true, .width = CUI_FILL,
                 .tabular = true);
        cui_text(ui, right, .size = 11, .color = CUI_COLOR_TEXT_MUTED, .nowrap = true, .tabular = true);
    }
}

static void preview_pane(cui_ctx *ui, cv_app *a) {
    cv_item *it = current_item(a);
    cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .bg = CUI_COLOR_SURFACE) {
        if (!it) {
            cui_column(ui, .width = CUI_FILL, .height = CUI_FILL, .justify = CUI_JUSTIFY_CENTER) {
                cui_empty_state(ui, a->store.count ? T->nothing_open : T->vault_empty,
                                .icon = CUI_ICON_CLIPBOARD,
                                .description = a->store.count ? T->nothing_open_desc : T->vault_empty_desc);
            }
            return;
        }
        preview_header(ui, a, it);
        preview_body(ui, a, it);
        preview_footer(ui, it);
    }
}

/* --- settings --------------------------------------------------------- */

static const char *accent_name(int i) {
    const cv_i18n *t = T;
    static const char *slots[8];
    slots[0] = t->accent_neutral;
    slots[1] = t->accent_violet;
    slots[2] = t->accent_blue;
    slots[3] = t->accent_green;
    slots[4] = t->accent_amber;
    slots[5] = t->accent_orange;
    slots[6] = t->accent_coral;
    slots[7] = t->accent_rose;
    return (i >= 0 && i < 8) ? slots[i] : t->accent_neutral;
}

static void settings_dialog(cui_ctx *ui, cv_app *a) {
    if (!a->settings_open) return;
    char path[800];
    snprintf(path, sizeof path, "%s", a->dir);
    char desc[96];
    snprintf(desc, sizeof desc, T->settings_desc, CV_APP_NAME, CV_VERSION);
    const char *themes[3] = { T->theme_light, T->theme_dark, T->theme_system };
    /* each language names itself, so the switch reads the same either way */
    const char *langs[CV_LANG_COUNT] = { "English", "简体中文" };

    /* the dialog keeps its body inside the window: on a short window it
     * shrinks and scrolls rather than pushing the footer off the screen */
    float body_h = cui_viewport_size(ui).y - 240.0f;
    if (body_h < 300.0f) body_h = 300.0f;
    if (body_h > 520.0f) body_h = 520.0f;

    cui_dialog(ui, T->settings_title, &a->settings_open, .description = desc, .width = 520) {
        cui_scroll(ui, .id = "settings-body", .height = CUI_PX(body_h), .gap = 8) {
            cui_label(ui, T->section_capture);
            if (cui_switch(ui, T->watch_clipboard, &a->capture_on, .description = T->watch_clipboard_desc))
                a->settings_dirty = true;
            if (cui_switch(ui, T->keep_pictures, &a->capture_images, .description = T->keep_pictures_desc))
                a->settings_dirty = true;
            if (cui_slider(ui, T->clips_kept, &a->max_items_f, 100, 3000, .step = 100, .show_value = true,
                           .format = "%.0f"))
                a->settings_dirty = true;
            a->store.max_items = (int)a->max_items_f;
            cui_muted(ui, T->full_hint);

            cui_separator(ui);

            cui_label(ui, T->section_appearance);
            if (cui_segmented(ui, "theme", themes, 3, &a->theme_mode, .full_width = true)) {
                a->theme_dirty = true;
                a->settings_dirty = true;
            }
            cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
                cui_text(ui, T->accent_label, .size = 13, .width = CUI_FILL);
                cui_menu(ui, accent_name(a->accent), .placement = CUI_PLACE_BOTTOM_END, .width = 160) {
                    for (int i = 0; i < CUI_ACCENT_COUNT; i++)
                        if (cui_menu_item(ui, accent_name(i), .checked = a->accent == i)) {
                            a->accent = i;
                            a->accent_dirty = true;
                            a->settings_dirty = true;
                        }
                }
            }

            cui_separator(ui);

            cui_label(ui, T->section_language);
            if (cui_segmented(ui, "lang", langs, CV_LANG_COUNT, &a->lang, .full_width = true)) {
                cv_i18n_set((cv_lang)a->lang);
                a->settings_dirty = true;
            }

            cui_separator(ui);

            cui_label(ui, T->section_data);
            cui_box(ui, .width = CUI_FILL, .bg = CUI_COLOR_SURFACE_MUTED, .radius = 8, .pad = 10) {
                cui_text(ui, path, .font = CUI_FONT_MONO, .size = 11, .color = CUI_COLOR_TEXT_SECONDARY,
                         .nowrap = true);
            }
            cui_row(ui, .width = CUI_FILL, .gap = 8) {
                if (cui_button(ui, T->open_folder, .size = CUI_SIZE_SM, .icon = CUI_ICON_FOLDER))
                    cv_open_path(path);
                cui_spacer(ui);
                if (cui_button(ui, T->clear_history, .size = CUI_SIZE_SM, .variant = CUI_BUTTON_GHOST,
                               .color = CUI_COLOR_DANGER, .icon = CUI_ICON_TRASH_2))
                    a->confirm_open = true;
            }
        }

        cui_dialog_footer(ui) {
            if (cui_button(ui, T->act_close, .variant = CUI_BUTTON_PRIMARY)) a->settings_open = false;
        }
    }
}

/* --- frame ------------------------------------------------------------ */

/* The bundled faces have no CJK glyphs; a system face covers them so copied
 * Chinese, Japanese and Korean text is readable. It is 16 MB read into memory,
 * so it waits until there is actually something to draw with it: a Chinese
 * interface, or a clip in one of those scripts. Most vaults never ask. */
static void load_cjk_font(cui_ctx *ui, cv_app *a) {
    if (a->cjk_state) return;
    a->cjk_state = -1; /* tried; a missing face must not be looked for every frame */
    static const char *candidates[] = {
        "C:\\Windows\\Fonts\\Deng.ttf", "C:\\Windows\\Fonts\\simhei.ttf", "C:\\Windows\\Fonts\\msyh.ttc",
        "C:\\Windows\\Fonts\\simsun.ttc",
    };
    for (size_t i = 0; i < sizeof candidates / sizeof candidates[0]; i++) {
        cui_font f = cui_font_load_file(ui, candidates[i]);
        if (f <= 0) continue;
        cui_font_add_fallback(ui, CUI_FONT_BODY, f);
        cui_font_add_fallback(ui, CUI_FONT_MEDIUM, f);
        cui_font_add_fallback(ui, CUI_FONT_MONO, f);
        cui_font_add_fallback(ui, CUI_FONT_DISPLAY, f);
        a->cjk_state = 1;
        return;
    }
}

/* Cheap to call every frame: it only walks the vault when the vault changed,
 * and the search box holds at most a line of typing. */
static void ensure_cjk_font(cui_ctx *ui, cv_app *a) {
    if (a->cjk_state) return;
    bool need = a->lang == CV_LANG_ZH;
    if (!need && a->store.count != a->cjk_scanned) {
        a->cjk_scanned = a->store.count;
        a->cjk_in_store = false;
        for (int i = 0; i < a->store.count && !a->cjk_in_store; i++) {
            const cv_item *it = &a->store.items[i];
            a->cjk_in_store = cv_text_has_cjk(it->text, it->text_len) ||
                              (it->source && cv_text_has_cjk(it->source, (uint32_t)strlen(it->source)));
        }
    }
    if (!need && a->cjk_in_store) need = true;
    if (!need && a->query[0] && cv_text_has_cjk(a->query, (uint32_t)strlen(a->query))) need = true;
    if (need) load_cjk_font(ui, a);
}

static void handle_keys(cui_ctx *ui, cv_app *a) {
    bool typing = cui_wants_keyboard(ui);

    if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_K)) a->palette_open = true;
    if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_F)) a->focus_search = true;
    if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_COMMA)) a->settings_open = true;
    if (typing) return;

    /* a selection in the preview takes the usual editing keys */
    if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_C)) {
        if (a->tv.has_selection) copy_view_selection(ui, a);
        else copy_selected(ui, a);
    }
    if (a->tv.hovered && cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_A)) cv_tv_select_all(&a->tv);
    if (cui_key_pressed(ui, CUI_KEY_ESCAPE) && a->tv.has_selection) {
        cv_tv_clear_selection(&a->tv);
        return;
    }

    if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_P)) toggle_pin(a);
    if (cui_key_pressed(ui, CUI_KEY_DOWN)) select_step(a, 1);
    if (cui_key_pressed(ui, CUI_KEY_UP)) select_step(a, -1);
    if (cui_key_pressed(ui, CUI_KEY_ENTER)) copy_selected(ui, a);
    if (cui_key_pressed(ui, CUI_KEY_DELETE)) {
        if (current_item(a)) {
            delete_selected(a);
            a->undo_toast = cui_toast(ui, T->toast_deleted, .action = T->act_undo, .show_timer = true);
        }
    }
    if (cui_key_pressed(ui, CUI_KEY_ESCAPE) && a->query[0]) {
        a->query[0] = 0;
        a->selected = -1;
    }
}

static void command_palette(cui_ctx *ui, cv_app *a) {
    const cui_command cmds[] = {
        { T->cmd_copy, CUI_ICON_COPY, T->cat_clips, "Enter" },
        { T->cmd_pin, CUI_ICON_BOOKMARK, T->cat_clips, "Ctrl P" },
        { T->cmd_delete, CUI_ICON_TRASH_2, T->cat_clips, "Del" },
        { T->cmd_paste, CUI_ICON_DOWNLOAD, T->cat_clips, NULL },
        { T->cmd_clear, CUI_ICON_TRASH_2, T->cat_vault, NULL },
        { T->cmd_pause, CUI_ICON_EYE_OFF, T->cat_vault, NULL },
        { T->cmd_settings, CUI_ICON_SETTINGS, T->cat_app, "Ctrl ," },
        { T->cmd_theme, CUI_ICON_MOON, T->cat_app, NULL },
        { T->cmd_language, CUI_ICON_GLOBE, T->cat_app, NULL },
    };
    switch (cui_command_palette(ui, &a->palette_open, cmds, (int)(sizeof cmds / sizeof cmds[0]))) {
    case 0: copy_selected(ui, a); break;
    case 1: toggle_pin(a); break;
    case 2:
        if (current_item(a)) {
            delete_selected(a);
            a->undo_toast = cui_toast(ui, T->toast_deleted, .action = T->act_undo, .show_timer = true);
        }
        break;
    case 3: cv_capture_force(&a->cap); break;
    case 4: a->confirm_open = true; break;
    case 5:
        a->capture_on = !a->capture_on;
        if (a->capture_on) cv_capture_sync(&a->cap);
        a->settings_dirty = true;
        break;
    case 6: a->settings_open = true; break;
    case 7:
        a->theme_mode = cui_get_theme_mode(ui) == CUI_THEME_DARK ? 0 : 1;
        a->theme_dirty = true;
        a->settings_dirty = true;
        break;
    case 8:
        a->lang = a->lang == CV_LANG_EN ? CV_LANG_ZH : CV_LANG_EN;
        cv_i18n_set((cv_lang)a->lang);
        a->settings_dirty = true;
        break;
    default: break;
    }
}

void cv_app_frame(cui_ctx *ui, void *user) {
    cv_app *a = user;
    a->ui = ui;
    bool down = cui_mouse_down(ui, CUI_MOUSE_LEFT);
    a->mouse_edge = down && !a->mouse_down;
    a->mouse_down = down;
    a->tv.hovered = false; /* the preview sets it again when it draws the body */
    ensure_cjk_font(ui, a);
    if (!a->icon_set) {    /* the window exists by the first frame, not before */
        a->icon_set = true;
        cv_set_window_icon();
    }

    /* When the newest clip is the open one, a fresh copy takes its place:
     * what you just copied is what you are looking at. */
    bool following_top = a->order_n > 0 && a->selected >= 0 && order_position(a, a->selected) == 0;
    if (a->capture_on) cv_capture_poll(&a->cap, &a->store, a->capture_images);
    else cv_capture_sync(&a->cap);

    if (a->store.count != a->last_count) {
        a->last_count = a->store.count;
        purge_textures(ui, a);
    }
    build_order(a);
    if (following_top && a->order_n > 0 && a->order[0] != a->selected) {
        a->selected = a->order[0];
        a->reveal = 0;
    }
    clamp_selection(a);
    handle_keys(ui, a);

    bool narrow = cui_viewport_size(ui).x < 900;

    cui_row(ui, .width = CUI_FILL, .height = CUI_FILL, .bg = CUI_COLOR_BACKGROUND) {
        sidebar(ui, a);
        cui_column(ui, .width = CUI_FILL, .height = CUI_FILL) {
            title_bar(ui, a);
            if (narrow) {
                list_pane(ui, a);
            } else {
                cui_split(ui, "split", &a->split, .min_first = 320, .min_second = 340) {
                    list_pane(ui, a);
                    cui_split_next(ui);
                    preview_pane(ui, a);
                }
            }
        }
    }

    if (a->focus_search) a->focus_search = false;

    command_palette(ui, a);
    settings_dialog(ui, a);

    if (a->confirm_open) {
        cui_dialog(ui, T->confirm_title, &a->confirm_open, .description = T->confirm_desc, .width = 420) {
            cui_checkbox(ui, T->confirm_keep_pinned, &a->confirm_keep_pinned);
            cui_dialog_footer(ui) {
                if (cui_button(ui, T->act_cancel)) a->confirm_open = false;
                if (cui_button(ui, T->act_clear, .variant = CUI_BUTTON_DANGER)) {
                    clear_history(a, a->confirm_keep_pinned);
                    a->confirm_open = false;
                    cui_toast(ui, T->toast_history_cleared, .tone = CUI_TONE_SUCCESS);
                }
            }
        }
    }

    if (a->undo_valid && cui_toast_action_clicked(ui, a->undo_toast)) {
        cv_store_restore(&a->store, &a->undo_item);
        cv_item_free(&a->undo_item);
        a->undo_valid = false;
        cv_store_save(&a->store);
        build_order(a);
        cui_toast(ui, T->toast_clip_restored, .tone = CUI_TONE_SUCCESS);
    }

    if (a->theme_dirty) {
        a->theme_dirty = false;
        if (a->theme_mode == 2) {
            cui_app_follow_system_theme(NULL, true);
        } else {
            cui_app_follow_system_theme(NULL, false);
            cui_set_theme(ui, a->theme_mode == 1 ? CUI_THEME_DARK : CUI_THEME_LIGHT);
        }
    }
    if (a->accent_dirty) {
        a->accent_dirty = false;
        cui_set_accent(ui, (cui_accent)a->accent);
    }

    if (a->settings_dirty && ++a->frames_since_save > 25) {
        a->frames_since_save = 0;
        settings_save(a);
    }

    /* the clipboard is polled on a timer; the frame loop sleeps in between */
    cui_request_wakeup(ui, 0.4f);
}

/* --- lifetime --------------------------------------------------------- */

void cv_app_init(cv_app *a, const clipvault_options *opts) {
    memset(a, 0, sizeof *a);
    cv_tv_init(&a->tv);
    a->demo = opts->demo;
    snprintf(a->dir, sizeof a->dir, "%s", cv_data_dir(opts->demo));
    settings_load(a);
    if (opts->lang >= 0 && opts->lang < CV_LANG_COUNT) {
        a->lang = opts->lang;
        cv_i18n_set((cv_lang)a->lang);
        a->settings_dirty = true;
    }
    a->settings_open = opts->settings;

    char db[800];
    snprintf(db, sizeof db, "%s\\clips.db", a->dir);
    cv_store_open(&a->store, db, (int)a->max_items_f);
    a->store.max_items = (int)a->max_items_f;
    a->selected = -1;
    a->reveal = -1;
    a->view = V_ALL;


    if (opts->seed && a->store.count == 0) {
        struct {
            const char *text, *source;
            int age; /* minutes ago */
            bool pinned;
        } samples[] = {
            { "把剪贴板变成第二个大脑：复制过的每一段文字，都能在这里找到。", "WorkBuddy", 2, true },
            { "https://github.com/yappologistic/CUI", "Edge", 6, false },
            { "#0EA5E9", "Figma", 14, false },
            { "static void paint_row(cui_ctx *ui, cui_rect r, void *user) {\n"
              "    cv_row_bg *b = user;\n"
              "    if (b->selected)\n"
              "        cui_draw_rect(ui, r, CUI_CORNERS(10), cui_token_color(ui, CUI_TOKEN_ACTIVE));\n"
              "}",
              "VS Code", 26, false },
            { "SELECT kind, count(*) AS clips\nFROM clippings\nWHERE ts > strftime('%s','now','-7 day')\nGROUP BY kind\n"
              "ORDER BY clips DESC;",
              "Terminal", 48, false },
            { "The vault keeps what you copy. Paste it back into any app, or find it weeks later.", "Notes", 95,
              false },
            { "C:\\Users\\33225\\Documents\\Q4-roadmap.pdf", "Explorer", 130, false },
            { "npm run build && npm test", "Terminal", 190, false },
            { "font-size: 13px; line-height: 1.6; letter-spacing: -0.01em;", "Chrome", 260, false },
            { "Maya Okafor, Jonas Berg, Priya Nair, Aiko Tanaka", "Slack", 400, true },
        };
        int64_t now = (int64_t)time(NULL);
        size_t total = sizeof samples / sizeof samples[0];
        /* oldest first, so the recency order matches the times shown */
        for (size_t k = 0; k < total; k++) {
            size_t i = total - 1 - k;
            cv_item *it = cv_store_push_text(&a->store, samples[i].text, (uint32_t)strlen(samples[i].text),
                                             samples[i].source, cv_classify(samples[i].text, strlen(samples[i].text)),
                                             NULL);
            if (!it) continue;
            it->ts = now - (int64_t)samples[i].age * 60;
            it->pinned = samples[i].pinned;
        }
        cv_store_save(&a->store);
    }

    build_order(a);
    a->selected = a->order_n ? a->order[0] : -1;
}

void cv_app_shutdown(cv_app *a) {
    settings_save(a);
    cv_store_save(&a->store);
    if (a->undo_valid) cv_item_free(&a->undo_item);
    cv_store_close(&a->store);
    cv_tv_free(&a->tv);
    free(a->order);
    a->order = NULL;
}

int clipvault_run(const clipvault_options *opts) {
    static cv_app app;
    cv_app_init(&app, opts);

    cui_app_desc desc;
    memset(&desc, 0, sizeof desc);
    desc.title = CV_APP_NAME;
    desc.width = 1180;
    desc.height = 760;
    desc.min_width = 880;
    desc.min_height = 560;
    desc.custom_title_bar = true;
    desc.accent = (cui_accent)app.accent;
    desc.app_id = "app.ClipVault.ClipVault";
    if (app.theme_mode == 1) desc.theme = CUI_THEME_DARK;
    else if (app.theme_mode == 0) desc.theme = CUI_THEME_LIGHT;
    else desc.follow_system_theme = true;

    /* Draw with the CPU. The OpenGL path drags in the vendor's driver and its
     * shader compiler — on this machine that is ~30 MB more private memory and
     * ~85 MB more working set, which is a lot for a window that mostly sits
     * still. Only what changed is redrawn, so it keeps up either way.
     * CLIPVAULT_RENDERER=opengl puts the GPU path back. */
    const char *renderer = getenv("CLIPVAULT_RENDERER");
    desc.renderer = renderer && !strcmp(renderer, "opengl") ? CUI_RENDERER_OPENGL : CUI_RENDERER_SOFTWARE;

    int rc = cui_app_run(&desc, cv_app_frame, &app);
    cv_app_shutdown(&app);
    return rc;
}

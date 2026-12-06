/* ClipVault: the two languages, English and Simplified Chinese.
 *
 * Every user-visible string lives in one table, so the UI never carries a
 * literal. Two tables (cv_en, cv_zh) share the cv_i18n shape; cv_tr() picks
 * one. Format strings keep the printf verbs and are filled in at the call
 * site, which keeps the word order of each language in its own table.
 */
#ifndef CV_I18N_H
#define CV_I18N_H

#include <stddef.h>

typedef enum cv_lang {
    CV_LANG_EN = 0,
    CV_LANG_ZH = 1,
    CV_LANG_COUNT
} cv_lang;

typedef struct cv_i18n {
    const char *months[12];

    /* shell */
    const char *app_demo; /* the demo vault says so in its title */
    const char *section_kinds;
    const char *badge_paused;
    const char *search_hint;
    const char *tip_pause, *tip_resume, *tip_theme, *tip_settings, *tip_clear_search, *tip_pin, *tip_unpin,
        *tip_language;

    /* kinds, indexed by cv_kind: text, code, link, colour, picture, files */
    const char *kind_name[6];

    /* views */
    const char *view_all, *view_pinned, *view_today, *view_text, *view_code, *view_links, *view_images,
        *view_files, *view_colours;

    /* one empty state per view, plus the search variant */
    const char *empty_all, *empty_pinned, *empty_today, *empty_text, *empty_code, *empty_link,
        *empty_image, *empty_file, *empty_colour;
    const char *empty_no_match, *empty_no_match_desc, *empty_clear_search, *empty_paste,
        *empty_copy_hint;

    /* units, so a count can be written in either language */
    const char *unit_clip_one, *unit_clip_many;
    const char *unit_line_one, *unit_line_many;
    const char *unit_file_one, *unit_file_many;
    const char *unit_char_one, *unit_char_many;

    /* list and preview */
    const char *fmt_storage;     /* "%d %s  ·  %s" */
    const char *fmt_of_total;    /* "%d of %d" */
    const char *fmt_list_sub;    /* "%d %s" */
    const char *value_blank, *value_empty;
    const char *unknown_source, *unknown_app;
    const char *fmt_thumb_caption;
    const char *picture_unreadable;
    const char *fmt_trimmed;
    const char *fmt_footer_text;  /* "%d %s  ·  %d %s  ·  %s" */
    const char *fmt_footer_image; /* "%s  ·  %s" */
    const char *nothing_open, *nothing_open_desc, *vault_empty, *vault_empty_desc;

    /* actions */
    const char *act_copy, *act_pin, *act_unpin, *act_delete, *act_undo, *act_actions, *act_open_link,
        *act_open_first_file, *act_clear, *act_cancel, *act_close;

    /* toasts */
    const char *toast_copied, *toast_picture_blocked, *toast_deleted, *toast_history_cleared,
        *toast_clip_restored, *toast_capture_resumed, *toast_capture_paused,
        *toast_capture_paused_desc;
    const char *toast_selection_copied; /* "%d %s": the characters selected */

    /* settings */
    const char *settings_title, *settings_desc; /* one %s: the version */
    const char *section_capture, *watch_clipboard, *watch_clipboard_desc, *keep_pictures,
        *keep_pictures_desc, *clips_kept, *full_hint;
    const char *section_appearance;
    const char *theme_light, *theme_dark, *theme_system;
    const char *accent_label;
    const char *accent_neutral, *accent_violet, *accent_blue, *accent_green, *accent_amber,
        *accent_orange, *accent_coral, *accent_rose;
    const char *section_data, *open_folder, *clear_history;
    const char *section_language;

    /* confirm dialog */
    const char *confirm_title, *confirm_desc, *confirm_keep_pinned;

    /* command palette */
    const char *cmd_copy, *cmd_pin, *cmd_delete, *cmd_paste, *cmd_clear, *cmd_pause, *cmd_settings,
        *cmd_theme, *cmd_language;
    const char *cat_clips, *cat_vault, *cat_app;

    /* relative time */
    const char *time_now, *time_just_now;
    const char *fmt_time_min, *fmt_time_hr, *fmt_time_day;
    const char *fmt_time_min_ago, *fmt_time_hr_ago, *time_min_ago_one, *time_hr_ago_one;
    const char *fmt_time_yesterday, *fmt_date_short, *fmt_date_long;
} cv_i18n;

/* Switches the language and makes cv_tr() return the matching table. */
void cv_i18n_set(cv_lang lang);
cv_lang cv_i18n_get(void);
const cv_i18n *cv_tr(void);
/* The table for a specific language, for text that has to read the same
 * whichever one is active (search matches either name). */
const cv_i18n *cv_table(cv_lang lang);

/* The name of a language in that language, for the settings switch:
 * "English", "简体中文". */
const char *cv_i18n_name(cv_lang lang);

/* "1 clip" / "3 clips", with the unit taken from the table. */
static inline const char *cv_unit(int n, const char *one, const char *many) {
    return n == 1 ? one : many;
}

#endif /* CV_I18N_H */

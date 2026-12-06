/* Tests for the vault itself: no window, no clipboard, just the record log.
 * Build and run with ctest, or straight from the build folder. */
#include "clipvault.h"
#include "i18n.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <direct.h>
#define make_dir(d) _mkdir(d)
#else
#include <sys/stat.h>
#define make_dir(d) mkdir((d), 0755)
#endif

static int failures;
static int checks;

#define CHECK(cond)                                                        \
    do {                                                                   \
        checks++;                                                          \
        if (!(cond)) {                                                     \
            printf("  FAIL line %d: %s\n", __LINE__, #cond);               \
            failures++;                                                    \
        }                                                                  \
    } while (0)

static int find_text(cv_store *s, const char *text) {
    for (int i = 0; i < s->count; i++)
        if (s->items[i].text && strcmp(s->items[i].text, text) == 0) return i;
    return -1;
}

static void test_classify(void) {
    CHECK(cv_classify("#0EA5E9", 7) == CV_COLOR);
    CHECK(cv_classify("#fff", 4) == CV_COLOR);
    CHECK(cv_classify("https://github.com/yappologistic/CUI", 36) == CV_LINK);
    CHECK(cv_classify("www.example.com", 15) == CV_LINK);
    CHECK(cv_classify("int main(void) {\n  return 0;\n}\n", 32) == CV_CODE);
    CHECK(cv_classify("#include <stdio.h>\nint main(void) { return 0; }\n", 47) == CV_CODE);
    CHECK(cv_classify("Just a sentence about the weather today.", 42) == CV_TEXT);
    CHECK(cv_classify("short", 5) == CV_TEXT);
}

static void test_format(void) {
    char buf[64];
    cv_format_size(512, buf, sizeof buf);
    CHECK(strcmp(buf, "512 B") == 0);
    cv_format_size(2048, buf, sizeof buf);
    CHECK(strcmp(buf, "2.0 KB") == 0);

    cv_single_line("first line\n  second\tline", buf, sizeof buf);
    CHECK(strcmp(buf, "first line second line") == 0);

    /* a preview never ends in the middle of a UTF-8 character */
    char small[8];
    cv_single_line("把剪贴板", small, sizeof small);
    CHECK(strcmp(small, "把剪") == 0);

    CHECK(cv_line_count("a\nb\nc", 5) == 3);
    CHECK(cv_count_words("one two  three", 13) == 3);

    cv_relative_short((int64_t)time(NULL) - 120, buf, sizeof buf);
    CHECK(strcmp(buf, "2 min") == 0);
    cv_relative_long((int64_t)time(NULL) - 120, buf, sizeof buf);
    CHECK(strcmp(buf, "2 minutes ago") == 0);

    /* the same moment reads in Chinese once the table changes, and the
     * language comes back with a table lookup rather than a rebuild */
    cv_i18n_set(CV_LANG_ZH);
    CHECK(cv_i18n_get() == CV_LANG_ZH);
    cv_relative_short((int64_t)time(NULL) - 120, buf, sizeof buf);
    CHECK(strcmp(buf, "2 分") == 0);
    cv_relative_long((int64_t)time(NULL) - 120, buf, sizeof buf);
    CHECK(strcmp(buf, "2 分钟前") == 0);
    CHECK(strcmp(cv_tr()->act_copy, "复制") == 0);
    CHECK(strcmp(cv_table(CV_LANG_EN)->act_copy, "Copy") == 0);
    CHECK(strcmp(cv_tr()->kind_name[CV_CODE], "代码") == 0);
    cv_i18n_set(CV_LANG_EN);
    CHECK(strcmp(cv_tr()->act_copy, "Copy") == 0);
}

static void test_store(void) {
    const char *path = "cv_test/clips.db";
    remove(path);
    remove("cv_test/clips.db.tmp");
    make_dir("cv_test");

    cv_store s;
    cv_store_open(&s, path, 100);
    CHECK(s.count == 0);

    bool is_new = false;
    cv_store_push_text(&s, "alpha", 5, "Test", CV_TEXT, &is_new);
    CHECK(is_new && s.count == 1);
    cv_store_push_text(&s, "beta", 4, "Test", CV_TEXT, &is_new);
    CHECK(is_new && s.count == 2);

    /* the same text again is a touch, not a second row */
    cv_store_push_text(&s, "alpha", 5, "Test", CV_TEXT, &is_new);
    CHECK(!is_new && s.count == 2);
    CHECK(strcmp(s.items[s.count - 1].text, "alpha") == 0);

    int beta = find_text(&s, "beta");
    CHECK(beta >= 0);
    cv_store_toggle_pin(&s, beta);
    CHECK(s.items[beta].pinned);

    /* what survives a round trip through the file */
    CHECK(cv_store_save(&s));
    cv_store_close(&s);
    cv_store_open(&s, path, 100);
    CHECK(s.count == 2);
    beta = find_text(&s, "beta");
    CHECK(beta >= 0);
    CHECK(s.items[beta].pinned);
    CHECK(strcmp(s.items[s.count - 1].text, "alpha") == 0);
    CHECK(s.next_seq >= 3);

    /* delete, then put it back the way undo does */
    cv_item keep;
    CHECK(cv_item_clone(&keep, &s.items[beta]));
    cv_store_remove_at(&s, beta);
    CHECK(s.count == 1);
    CHECK(find_text(&s, "beta") < 0);
    CHECK(cv_store_restore(&s, &keep));
    CHECK(s.count == 2 && find_text(&s, "beta") >= 0);
    cv_item_free(&keep);

    /* pictures keep both sizes */
    uint8_t rgba[4 * 4 * 4];
    memset(rgba, 200, sizeof rgba);
    cv_item *pic = cv_store_push_image(&s, rgba, 4, 4, (uint32_t)sizeof rgba, "Test", 1000, 500);
    CHECK(pic != NULL);
    CHECK(pic && pic->thumb_w == 4 && pic->thumb_h == 4 && pic->img_w == 1000 && pic->img_h == 500);
    CHECK(cv_store_save(&s));
    cv_store_close(&s);
    cv_store_open(&s, path, 100);
    CHECK(s.count == 3);
    CHECK(s.items[s.count - 1].kind == CV_IMAGE);
    CHECK(s.items[s.count - 1].rgba_len == sizeof rgba);
    CHECK(s.items[s.count - 1].thumb_w == 4 && s.items[s.count - 1].img_h == 500);

    /* the cap drops the oldest unpinned clip, never a pinned one */
    s.max_items = 3;
    CHECK(s.count == 3);
    for (int i = 0; i < 4; i++) {
        char name[32];
        snprintf(name, sizeof name, "filler %d", i);
        cv_store_push_text(&s, name, (uint32_t)strlen(name), "Test", CV_TEXT, NULL);
    }
    CHECK(s.count == 3);
    CHECK(find_text(&s, "beta") >= 0); /* pinned, so it outlived the cap */

    /* clearing can keep what is pinned */
    for (int i = 0; i < s.count; i++) s.items[i].pinned = false;
    cv_store_clear(&s, false);
    CHECK(s.count == 0);

    cv_store_push_text(&s, "pinned one", 10, "Test", CV_TEXT, NULL);
    cv_store_push_text(&s, "loose one", 9, "Test", CV_TEXT, NULL);
    int p = find_text(&s, "pinned one");
    CHECK(p >= 0);
    cv_store_toggle_pin(&s, p);
    cv_store_clear(&s, true);
    CHECK(s.count == 1 && s.items[0].pinned);
    CHECK(strcmp(s.items[0].text, "pinned one") == 0);

    cv_store_clear(&s, false);
    CHECK(s.count == 0);
    cv_store_close(&s);
}

int main(void) {
    printf("ClipVault store tests\n");
    test_classify();
    test_format();
    test_store();
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}

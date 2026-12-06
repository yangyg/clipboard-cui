/* Tests for the vault itself: no window, no clipboard, just the record log.
 * Build and run with ctest, or straight from the build folder. */
#include "clipvault.h"
#include "i18n.h"
#include "text_view.h"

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

/* --- the preview's text layout ---------------------------------------- */

/* ten points a byte, so a wrap point is easy to read off the numbers */
static float fake_measure(void *user, const char *text, int len) {
    (void)user;
    (void)text;
    return (float)len * 10.0f;
}

static void line_text(const cv_text_view *v, int i, char *out, size_t cap) {
    int a = v->lay.chars[v->lay.lines[i].c0];
    int b = v->lay.chars[v->lay.lines[i].c1];
    size_t n = (size_t)(b - a);
    if (n >= cap) n = cap - 1;
    memcpy(out, v->lay.disp + a, n);
    out[n] = 0;
}

static void build(cv_text_view *v, const char *text, float width) {
    cv_tv_init(v);
    cv_tv_layout_for(v, 7, text, strlen(text), width, 0, 13.0f, 21.0f, NULL, fake_measure);
}

static void test_text_view(void) {
    cv_text_view v;
    char buf[128];

    /* words break at spaces, and the space itself is dropped, not moved */
    build(&v, "one two three", 70.0f);
    CHECK(v.lay.nlines == 2);
    line_text(&v, 0, buf, sizeof buf);
    CHECK(strcmp(buf, "one two") == 0);
    line_text(&v, 1, buf, sizeof buf);
    CHECK(strcmp(buf, "three") == 0);

    /* a break that lands in the middle of a word backs up to the space */
    build(&v, "one two three", 60.0f);
    CHECK(v.lay.nlines == 3);
    line_text(&v, 0, buf, sizeof buf);
    CHECK(strcmp(buf, "one") == 0);

    /* a word wider than the view is broken between characters */
    build(&v, "abcdefghij", 30.0f);
    CHECK(v.lay.nlines == 4);
    line_text(&v, 0, buf, sizeof buf);
    CHECK(strcmp(buf, "abc") == 0);

    /* newlines, including the empty line between two of them */
    build(&v, "a\n\nb", 200.0f);
    CHECK(v.lay.nlines == 3);
    line_text(&v, 1, buf, sizeof buf);
    CHECK(buf[0] == 0);

    /* a tab is four spaces on screen but one tab byte in the clipboard */
    build(&v, "a\tb", 200.0f);
    CHECK(strcmp(v.lay.disp, "a    b") == 0);
    CHECK(v.lay.nchars == 6);
    cv_tv_select_all(&v);
    CHECK(cv_tv_selection_text(&v, buf, sizeof buf) == 3);
    CHECK(strcmp(buf, "a\tb") == 0);

    /* CRLF is one break, and copying keeps the CRLF as it was */
    build(&v, "a\r\nb", 200.0f);
    CHECK(v.lay.nlines == 2);
    CHECK(strchr(v.lay.disp, '\r') == NULL);
    cv_tv_select_all(&v);
    CHECK(cv_tv_selection_text(&v, buf, sizeof buf) == 4);
    CHECK(strcmp(buf, "a\r\nb") == 0);

    /* a point picks the nearer character boundary on its line */
    build(&v, "abcdef", 200.0f);
    CHECK(cv_tv_hit(&v, -5.0f, 0) == 0);
    CHECK(cv_tv_hit(&v, 4.0f, 0) == 0);
    CHECK(cv_tv_hit(&v, 6.0f, 0) == 1);
    CHECK(cv_tv_hit(&v, 500.0f, 0) == 6);
    CHECK(cv_tv_hit(&v, 15.0f, 1000.0f) == 2); /* past the last line, nearest boundary */
    CHECK(cv_tv_x_of(&v, 0, 3) == 30.0f);

    /* a double click takes the word it landed in */
    build(&v, "hello world", 200.0f);
    int w0 = -1, w1 = -1;
    cv_tv_word_at(&v, 8, &w0, &w1);
    CHECK(w0 == 6 && w1 == 11);
    cv_tv_word_at(&v, 2, &w0, &w1);
    CHECK(w0 == 0 && w1 == 5);

    /* a CJK character is one character, whatever bytes it takes */
    build(&v, "\xe4\xb8\xad\xe6\x96\x87", 200.0f);
    CHECK(v.lay.nchars == 2);
    v.anchor = 1;
    v.cursor = 2;
    v.has_selection = true;
    CHECK(cv_tv_selection_chars(&v) == 1);
    CHECK(cv_tv_selection_text(&v, buf, sizeof buf) == 3);
    CHECK(strcmp(buf, "\xe6\x96\x87") == 0);

    /* a selection that only covers part of a tab keeps the tab out */
    build(&v, "a\tb", 200.0f);
    v.anchor = 1;
    v.cursor = 2;
    v.has_selection = true;
    CHECK(cv_tv_selection_text(&v, buf, sizeof buf) == 0);

    cv_tv_free(&v);
}

static void test_cjk() {
    /* the trigger for loading the 16 MB system font */
    CHECK(cv_text_has_cjk("把剪贴板变成第二个大脑", (uint32_t)strlen("把剪贴板变成第二个大脑")));
    CHECK(cv_text_has_cjk("plain ascii only", (uint32_t)strlen("plain ascii only")) == false);
    CHECK(cv_text_has_cjk("", 0) == false);
    CHECK(cv_text_has_cjk(NULL, 5) == false);
    CHECK(cv_text_has_cjk("caf\xc3\xa9 na\xc3\xafve", (uint32_t)strlen("caf\xc3\xa9 na\xc3\xafve")) == false);
    CHECK(cv_text_has_cjk("\xe3\x81\x82", 3));              /* hiragana */
    CHECK(cv_text_has_cjk("\xea\xb0\x80", 3));              /* Hangul */
    CHECK(cv_text_has_cjk("\xef\xbc\x81", 3));              /* fullwidth ! */
    CHECK(cv_text_has_cjk("\xf0\x9f\x93\x8b clip", (uint32_t)strlen("\xf0\x9f\x93\x8b clip")) == false);
    CHECK(cv_text_has_cjk("ok \xe4\xb8\xad", 6));           /* one CJK char is enough */
    CHECK(cv_text_has_cjk("\xe4\xb8", 2) == false);         /* truncated sequence is skipped */
    CHECK(cv_text_has_cjk("bad \xff\xfe \xe4\xb8\xad", (uint32_t)strlen("bad \xff\xfe \xe4\xb8\xad")));
}

int main(void) {
    printf("ClipVault store tests\n");
    test_classify();
    test_format();
    test_store();
    test_text_view();
    test_cjk();
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}

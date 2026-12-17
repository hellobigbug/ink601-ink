/* Host regression tests for book2's real HTML/CSS parser. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include "html_text.h"
#include "rtthread.h"
/* Include the EPUB implementation so its real private stylesheet selection logic can be tested. */
#include "../../src/book2/book_epub.c"

struct rt_memheap epub_psram_memheap = {64u * 1024u * 1024u};
int rt_kprintf(const char *fmt, ...) { (void)fmt; return 0; }
void *epub_mem_malloc(size_t n) { return malloc(n); }
void *epub_mem_calloc(size_t n, size_t size) { return calloc(n, size); }
void *epub_mem_realloc(void *p, size_t n) { return realloc(p, n); }
void epub_mem_free(void *p) { free(p); }

/* Bounded fake ZIP entries allow chapter_css and face preloading to execute unchanged. */
struct zip_reader { int unused; };
static const char *const entries[] = {"OPS/styles/main.css", "OPS/fonts/body.ttf"};
static const char stylesheet[] = "p { margin: 1em 0 2em; text-align: center; font-family: Body; }";
static int extracted_css, extracted_font;
int zip_find(const zip_reader_t *r, const char *name) {
    (void)r;
    for (unsigned i = 0; i < sizeof(entries) / sizeof(entries[0]); ++i)
        if (!strcmp(entries[i], name)) return (int)i;
    return -1;
}
const char *zip_entry_name(const zip_reader_t *r, int index) {
    (void)r;
    return index >= 0 && index < 2 ? entries[index] : NULL;
}
size_t zip_entry_count(const zip_reader_t *r) { (void)r; return 2; }
size_t zip_entry_size(const zip_reader_t *r, int index) {
    (void)r;
    return index == 0 ? sizeof(stylesheet) - 1 : index == 1 ? 128 : 0;
}
esp_err_t zip_extract(zip_reader_t *r, int index, void *dst, size_t cap) {
    (void)r;
    size_t n = zip_entry_size(r, index);
    if (!n || cap < n) return ESP_ERR_INVALID_SIZE;
    if (index == 0) { memcpy(dst, stylesheet, n); ++extracted_css; }
    else { memset(dst, 0, n); ++extracted_font; }
    return ESP_OK;
}
int ttf_font_open_mem(uint8_t *data, size_t len, const char *label) {
    (void)len; (void)label; free(data); return 1;
}
void ttf_font_close_embedded(void) {}
esp_err_t zip_open(const char *p, zip_reader_t **out) { (void)p; *out = NULL; return ESP_FAIL; }
void zip_close(zip_reader_t *r) { (void)r; }
esp_err_t zip_extract_prefix(zip_reader_t *r, int i, void *dst, size_t cap) {
    return zip_extract(r, i, dst, cap);
}
esp_err_t zip_stream_open(zip_reader_t *r, int i, zip_stream_t **out) {
    (void)r; (void)i; *out = NULL; return ESP_FAIL;
}
void zip_stream_close(zip_stream_t *s) { (void)s; }
bool book_webp_is(const uint8_t *p, size_t n) { (void)p; (void)n; return false; }
bool book_gif_is(const uint8_t *p, size_t n) { (void)p; (void)n; return false; }
bool book_image_dimensions(const uint8_t *p, size_t n, bool png, unsigned *w, unsigned *h) {
    (void)p; (void)n; (void)png; (void)w; (void)h; return false;
}
bool book_index_cache_prepare(const char *s, const char *t, uint32_t v, char *p, size_t c,
                              book_index_cache_header_t *h) {
    (void)s; (void)t; (void)v; (void)p; (void)c; (void)h; return false;
}
bool book_index_cache_prepare_file(const char *s, const char *t, uint32_t v, uint64_t z,
                                   int64_t m, char *p, size_t c, book_index_cache_header_t *h) {
    (void)s; (void)t; (void)v; (void)z; (void)m; (void)p; (void)c; (void)h; return false;
}
FILE *book_index_cache_open_read(const char *p, const book_index_cache_header_t *h) {
    (void)p; (void)h; return NULL;
}
FILE *book_index_cache_open_write(const char *p, const book_index_cache_header_t *h,
                                  char *t, size_t c) {
    (void)p; (void)h; (void)t; (void)c; return NULL;
}
bool book_index_cache_finish_write(FILE *f, const char *t, const char *p, bool ok) {
    (void)f; (void)t; (void)p; (void)ok; return false;
}

static int failures;
#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr); ++failures; } } while (0)

static void run_case(const char *name, const char *css, const char *html,
                     unsigned top, unsigned bottom, unsigned align) {
    html_text_t out = {0};
    esp_err_t err = html_to_blocks_with_css(html, strlen(html), css, strlen(css), &out);
    CHECK(err == ESP_OK);
    if (err == ESP_OK) {
        CHECK(out.count == 1);
        if (out.count == 1) {
            CHECK(out.blocks[0].margin_before_percent == top);
            CHECK(out.blocks[0].margin_after_percent == bottom);
            CHECK(out.blocks[0].align == align);
            CHECK(out.blocks[0].len == 1);
            CHECK(out.utf8[out.blocks[0].offset] == 'X');
        }
    }
    html_text_free(&out);
    printf("%s\n", name);
}

static void test_external_css(void) {
    zip_reader_t zip = {0};
    book_epub_t book = {0};
    book.zip = &zip;
    book.fonts_scanned = true;
    book.fonts_enabled = true;
    const char *html = "<html><head><link rel=\"stylesheet\" href=\"../styles/main.css\"/></head>"
                       "<body><p>X</p></body></html>";
    size_t len = 0;
    char *css = chapter_css(&book, "OPS/text/chapter.xhtml", html, strlen(html), &len);
    CHECK(css != NULL && len == sizeof(stylesheet));
    CHECK(extracted_css == 1);
    if (css) {
        html_text_t parsed = {0};
        CHECK(html_to_blocks_with_css(html, strlen(html), css, len, &parsed) == ESP_OK);
        CHECK(parsed.count == 1);
        if (parsed.count == 1) {
            CHECK(parsed.blocks[0].align == 1);
            CHECK(parsed.blocks[0].margin_before_percent == 100);
            CHECK(parsed.blocks[0].margin_after_percent == 200);
        }
        html_text_free(&parsed);
        epub_mem_free(css);
    }
    const char *remote = "<link rel=\"stylesheet\" href=\"https://example.invalid/main.css\"/>";
    css = chapter_css(&book, "OPS/text/chapter.xhtml", remote, strlen(remote), &len);
    CHECK(css == NULL && len == 0 && extracted_css == 1);
    const char *wrong_type = "<link rel=\"stylesheet\" type=\"application/xml\" href=\"../styles/main.css\"/>";
    css = chapter_css(&book, "OPS/text/chapter.xhtml", wrong_type, strlen(wrong_type), &len);
    CHECK(css == NULL && len == 0 && extracted_css == 1);
    const char *typed = "<link rel=\"stylesheet\" type=\"text/css\" href=\"../styles/main.css\"/>";
    css = chapter_css(&book, "OPS/text/chapter.xhtml", typed, strlen(typed), &len);
    CHECK(css != NULL && len == sizeof(stylesheet) && extracted_css == 2);
    epub_mem_free(css);
    const char *traversal = "<link rel=\"stylesheet\" href=\"../../../styles/main.css\"/>";
    css = chapter_css(&book, "OPS/text/chapter.xhtml", traversal, strlen(traversal), &len);
    CHECK(css == NULL && len == 0 && extracted_css == 2);
}

static void test_preload_faces(void) {
    zip_reader_t zip = {0};
    epub_face_t face = {0};
    strcpy(face.family, "Body");
    face.zip_index = 1;
    book_epub_t book = {0};
    book.zip = &zip; book.fonts_enabled = true; book.faces = &face; book.face_count = 1;
    const char *decl_only = "@font-face{font-family: Body;src:url(../fonts/body.ttf)}";
    epub_preload_faces(&book, decl_only, strlen(decl_only));
    CHECK(extracted_font == 0 && face.slot == 0);
    const char *css = "@font-face{font-family: Body;src:url(../fonts/body.ttf)}"
                      "p {font-family: Body, serif;}";
    epub_preload_faces(&book, css, strlen(css));
    CHECK(extracted_font == 1);
    CHECK(face.slot == 1 && !face.failed);
    epub_preload_faces(&book, css, strlen(css));
    CHECK(extracted_font == 1);
}

int main(void) {
    test_external_css();
    test_preload_faces();
    const char *p = "<html><body><p class=\"s\">X</p></body></html>";
    run_case("one", ".s{margin:1em}", p, 100, 100, 0);
    run_case("two", ".s{margin:1em 2em}", p, 100, 100, 0);
    run_case("three", ".s{margin:0.5em 0 1.5em}", p, 50, 150, 0);
    run_case("four units", ".s{margin:16px 1em 6pt 10%}", p, 100, 50, 0);
    run_case("shorthand overrides longhand", ".s{margin-top:2em;margin:1em}", p, 100, 100, 0);
    run_case("longhand overrides shorthand", ".s{margin:1em;margin-bottom:2em}", p, 100, 200, 0);
    run_case("invalid shorthand ignored", ".s{margin-top:1em;margin:auto;margin-bottom:2em}", p, 100, 200, 0);
    run_case("negative shorthand ignored", ".s{margin-top:1em;margin:-1em 0}", p, 100, 0, 0);
    run_case("unrecognized unit ignored", ".s{margin:1rem}", p, 0, 0, 0);
    run_case("nonzero unitless ignored", ".s{margin:2 0}", p, 0, 0, 0);
    run_case("five tokens ignored", ".s{margin:1em 2em 3em 4em 5em}", p, 0, 0, 0);
    run_case("cap", ".s{margin:4em 0}", p, 250, 250, 0);
    run_case("center", ".s{margin:1em;text-align:center}", p, 100, 100, 1);
    run_case("inline overrides stylesheet", ".s{margin:1em}",
             "<html><body><p class=\"s\" style=\"margin:0 0 2em\">X</p></body></html>", 0, 200, 0);
    run_case("invalid suffix ignored", ".s{margin:1em!important}", p, 0, 0, 0);
    run_case("later invalid keeps previous", ".s{margin:1em;margin:2em auto}", p, 100, 100, 0);
    run_case("uppercase units", ".s{margin:0.5EM 0 12PT 0}", p, 50, 100, 0);
    run_case("zero", ".s{margin:0}", p, 0, 0, 0);
    printf("failures: %d\n", failures);
    return failures ? 1 : 0;
}

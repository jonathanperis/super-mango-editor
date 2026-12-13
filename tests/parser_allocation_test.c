/* White-box boundary probe: reject the huge allocation in the allocator hook,
 * so the file-buffer growth limit is verified without reserving gigabytes, and
 * directly test internal UTF-8/UCS boundary guards. */
#include "../vendor/tomlc17/tomlc17.c"
#include "check.h"

static size_t requested_size;

static void *bounded_realloc(void *pointer, size_t size)
{
    requested_size = size;
    return size > 2048 ? NULL : realloc(pointer, size);
}

static int cell_growth_rejects_int_max_overflow(void)
{
    int failed = 0;
    toml_option_t options = toml_default_option();
    char *cell = NULL;
    char *grown = NULL;

    requested_size = 0;
    options.mem_realloc = bounded_realloc;
    toml_set_option(options);

    cell = cell_realloc(NULL, 1);
    CHECK(cell != NULL);
    cell[0] = 'x';
    grown = cell_realloc(cell, INT_MAX);
    CHECK(!grown);
    CHECK(requested_size >= (size_t)INT_MAX);
    CHECK(cell[0] == 'x');

done:
    cell_free(grown ? grown : cell);
    toml_set_option(toml_default_option());
    return failed;
}

static int utf8_ucs_boundary_guards(void)
{
    int failed = 0;
    uint32_t cp = 0;
    char ubuf[4];

    /* len < 1 must return -1 before reading buf (including NULL/0-len) */
    CHECK(utf8_to_ucs("", 0, &cp) == -1);
    CHECK(utf8_to_ucs("a", -1, &cp) == -1);
    CHECK(utf8_to_ucs(NULL, 0, &cp) == -1);
    CHECK(utf8_to_ucs(NULL, -5, &cp) == -1);

    /* Reject overlong encodings, UTF-16 surrogates, and > U+10FFFF */
    CHECK(utf8_to_ucs("\xC0\xAF", 2, &cp) == -1);
    CHECK(utf8_to_ucs("\xE0\x80\xAF", 3, &cp) == -1);
    CHECK(utf8_to_ucs("\xF0\x80\x80\xAF", 4, &cp) == -1);
    CHECK(utf8_to_ucs("\xED\xA0\x80", 3, &cp) == -1);
    CHECK(utf8_to_ucs("\xED\xBF\xBF", 3, &cp) == -1);
    CHECK(utf8_to_ucs("\xF4\x90\x80\x80", 4, &cp) == -1);

    /* Accept max valid scalar U+10FFFF and cap ucs_to_utf8 at 0x10FFFF */
    CHECK(utf8_to_ucs("\xF4\x8F\xBF\xBF", 4, &cp) == 4 && cp == 0x10FFFFu);
    CHECK(ucs_to_utf8(0x10FFFFu, ubuf) == 4);
    CHECK(ucs_to_utf8(0x110000u, ubuf) == -1);
    CHECK(ucs_to_utf8(0xFFFFFFFFu, ubuf) == -1);

done:
    return failed;
}

int main(int argc, char **argv)
{
    static const TestCase cases[] = {
        TEST_CASE(cell_growth_rejects_int_max_overflow),
        TEST_CASE(utf8_ucs_boundary_guards),
    };
    return test_run_cases("parser_allocation_test", cases,
                          sizeof(cases) / sizeof(cases[0]),
                          (TestHooks){0}, argc, argv);
}

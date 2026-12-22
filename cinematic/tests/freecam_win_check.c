// cinematic/runtime/fc_win.h without Windows: the wheel's notches from WM_MOUSEWHEEL deltas, and WM_CHAR's UTF-16
// units to UTF-8 for the panels' text fields. Run by cinematic/tests/freecam_win_test.py.
#include <stdio.h>
#include <string.h>

#include "fc_win.h"

static int fails;
#define TRUE(x) do { if (!(x)) { printf("  FAIL line %d: %s\n", __LINE__, #x); fails++; } } while (0)

static void test_wheel(void) {
    puts("test_wheel");
    int32_t rest = 0;
    TRUE(fc_win_wheel(&rest, 120) == 100);   // one notch: 100 hundredths
    int sum = 0;
    for (int i = 0; i < 3; i++) sum += fc_win_wheel(&rest, 40);   // a fine-grained wheel: a third of a notch each
    TRUE(sum == 100);
    TRUE(fc_win_wheel(&rest, -120) == -100);
    rest = 0;
    sum = 0;
    for (int i = 0; i < 120; i++) sum += fc_win_wheel(&rest, 1);   // the remainder carries, nothing is lost
    TRUE(sum == 100);
}

static void test_text(void) {
    puts("test_text");
    uint32_t high = 0;
    char out[5];
    TRUE(fc_win_text(&high, 0x00e9, out) == 2 && !memcmp(out, "\xc3\xa9", 3));   // é
    TRUE(fc_win_text(&high, 'a', out) == 1 && !strcmp(out, "a"));
    TRUE(fc_win_text(&high, 0xd83d, out) == 0);   // the first half of a pair: nothing yet
    TRUE(fc_win_text(&high, 0xde00, out) == 4 && !memcmp(out, "\xf0\x9f\x98\x80", 5));   // U+1F600
    TRUE(fc_win_text(&high, 0xde00, out) == 0);   // a second half alone
    TRUE(fc_win_text(&high, 8, out) == 0);        // Backspace: a key, not text
    TRUE(fc_win_text(&high, 27, out) == 0);       // Esc
    TRUE(fc_win_text(&high, 0xd83d, out) == 0);
    TRUE(fc_win_text(&high, 'b', out) == 1 && !strcmp(out, "b"));   // a first half not followed by its pair is dropped
    TRUE(fc_win_text(&high, 0x65e5, out) == 3 && !memcmp(out, "\xe6\x97\xa5", 4));   // 日
}

int main(void) {
    test_wheel();
    test_text();
    printf("%s (%d failures)\n", fails ? "FAILED" : "passed", fails);
    return fails != 0;
}

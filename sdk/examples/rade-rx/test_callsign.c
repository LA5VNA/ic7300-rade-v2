/* Which call signs RADERX accepts. It doesn't transmit with any other. On a PC, from the top folder, after build.py
 * (which makes callsign_code.h):
 *
 *     gcc -Isdk/examples/rade-rx/build -o /tmp/test_callsign sdk/examples/rade-rx/test_callsign.c sdk/examples/rade-rx/callsign.c -lm && /tmp/test_callsign
 */
#include <stdio.h>
#include <string.h>
#include "callsign.h"

static const struct { const char *file, *call; } t[] = {        /* call 0: refused */
    { "CALL=LA1ABC", "LA1ABC" }, { "# mine\r\ncall = la1abc/p \r\n", "LA1ABC/P" }, { "CALL=2E0ABC", "2E0ABC" }, { "CALL=OH/LA1ABC", "OH/LA1ABC" },
    { "CALL=N0CAL", "N0CAL" },
    { "", 0 }, { "hello", 0 }, { "CALL=", 0 }, { "CALL=N0CALL", 0 }, { "CALL = n0call/7", 0 }, { "CALL=N0CALL/P", 0 }, { "CALL=LA/N0CALL", 0 },
    { "CALL=NOCALL", 0 }, { "CALL=NOCALL/7", 0 }, { "CALL=YOURCALL", 0 }, { "CALL=12345", 0 }, { "CALL=///", 0 }, { "CALL=A1", 0 },
    { "CALL=LA1ABCDEFGH", 0 }, { "CALL=LA1-ABC", 0 }, { "CALL=N0CALL\nCALL=LA1ABC", 0 },
};

int main(void)
{
    int bad = 0;
    for (unsigned i = 0; i < sizeof t / sizeof *t; i++) {
        struct call_tx c;
        const char *why = call_settings(&c, t[i].file, (int)strlen(t[i].file));
        int ok = t[i].call ? !why && !strcmp(c.call, t[i].call) : why && !c.call[0];
        bad += !ok;
        printf("%s \"%.20s\": %s\n", ok ? "PASS" : "FAIL", t[i].file, why ? why : c.call);
    }
    printf("%d failed\n", bad);
    return bad != 0;
}

#include <math.h>
#include <string.h>
#include "lpcnet.h"
#include "lpcnet_private.h"
#include "rade_tx_v2.h"
#include "rade_v2_constants.h"
#include "transmit.h"
#include "treble.h"

#define SCALE   16384.0f        /* rade_api.h: RADE_INT16_SCALE */
/* The end-of-over is one symbol again and again, and weaker than speech. Sent as strong as speech's peaks
 * allow, 90 ms of it are found in noise about as often as rade_c's 120 ms, and the radio stops sooner. */
#define EOO_SCALE   (1.17f * SCALE)
#define EOO_SENT    720

/* All of this, like every variable in this file, is in the memory the weights share: rtx_init() sets it up
 * anew after they have been read, and nothing of it is there while receiving. */
static LPCNetEncState g_speech;
static struct treble g_treble;
static rade_tx_v2_state g_tx;
static float g_feat[RADE_V2_FRAMES_PER_STEP][RADE_V2_NB_TOTAL_FEATURES];
static int g_have;

static void to_int16(int16_t *out, const RADE_COMP *x, int n, float scale)
{
    for (int i = 0; i < n; i++) {
        float v = x[i].real * scale;
        out[i] = (int16_t)floorf(.5f + (v > 32767 ? 32767 : v < -32767 ? -32767 : v));
    }
}

int rtx_init(void)
{
    g_have = 0;
    treble_init(&g_treble);
    memset(g_feat, 0, sizeof g_feat);
    return lpcnet_encoder_init(&g_speech) || rade_tx_v2_init(&g_tx, 1);
}

int rtx_audio(const int16_t *pcm, int16_t *out, struct call_tx *call)
{
    static RADE_COMP iq[RTX_FRAME];
    float f[NB_TOTAL_FEATURES];
    lpcnet_compute_single_frame_features(&g_speech, pcm, f, 0);
    if (!treble_frame(&g_treble, f, g_feat[g_have]) || ++g_have < RADE_V2_FRAMES_PER_STEP)
        return 0;
    g_have = 0;
    rade_tx_v2_set_data_symbol(&g_tx, call_next(call));
    int n = rade_tx_v2_process(&g_tx, iq, &g_feat[0][0]);
    to_int16(out, iq, n, SCALE);
    return n;
}

int rtx_eoo(int16_t *out)
{
    static RADE_COMP iq[RTX_EOO];
    rade_tx_v2_eoo(&g_tx, iq);
    to_int16(out, iq, EOO_SENT, EOO_SCALE);
    return EOO_SENT;
}

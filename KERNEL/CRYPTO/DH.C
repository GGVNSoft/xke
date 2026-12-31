#include "DH.H"
#include "PIT.H"
#include "RTC.H"
#include "STDLIB.H"

static const char GROUP14_P[] =
    "ffffffffffffffffc90fdaa22168c234c4c6628b80dc1cd129024e088a67cc74"
    "020bbea63b139b22514a08798e3404ddef9519b3cd3a431b302b0a6df25f1437"
    "4fe1356d6d51c245e485b576625e7ec6f44c42e9a637ed6b0bff5cb6f406b7ed"
    "ee386bfb5a899fa5ae9f24117c4b1fe649286651ece45b3dc2007cb8a163bf05"
    "98da48361c55d39a69163fa8fd24cf5f83655d23dca3ad961c62f356208552bb"
    "9ed529077096966d670c354e4abc9804f1746c08ca18217c32905e462e36ce3b"
    "e39e772c180e86039b2783a2ec07a28fb5c55df06f4c52c9de2bcbf695581718"
    "3995497cea956ae515d2261898fa051015728e5a8aacaa68ffffffffffffffff";

static bn_t g_p;
static int  g_p_ready;

const bn_t *dh_group14_p(void) {
    if (!g_p_ready) {
        bn_from_hex(&g_p, GROUP14_P);
        g_p_ready = 1;
    }
    return &g_p;
}

void dh_seed(void) {
    rtc_time_t tm;
    u32 seed = 0x5EED5EED;
    if (rtc_read(&tm) == 0)
        seed = (u32)tm.hour * 3600u + (u32)tm.minute * 60u +
               (u32)tm.second + (u32)tm.day * 86400u;
    seed ^= (u32)pit_ticks();
    srand(seed);
}

/* a full width exponent: four 64-bit draws, no reduction mod (p-1) needed
 * because both f and K use the same y (RFC 3526 group) */
void dh_secret(bn_t *v) {
    bn_t limb;
    bn_zero(v);
    for (int i = 0; i < 4; i++) {
        bn_shl(v, v, 64);
        bn_from_u64(&limb, ((u64)rand() << 32) | (u64)rand());
        bn_add(v, v, &limb);
    }
}

void dh_public(const bn_t *priv, bn_t *pub) {
    const bn_t *p = dh_group14_p();
    bn_t g;
    bn_from_u64(&g, 2);
    bn_modexp(pub, &g, priv, p);
}

int dh_shared(const bn_t *priv, const bn_t *peer, bn_t *k) {
    const bn_t *p = dh_group14_p();
    bn_t one;

    bn_from_u64(&one, 1);
    if (bn_cmp(peer, &one) <= 0 || bn_cmp(peer, p) >= 0) return 0;

    bn_modexp(k, peer, priv, p);
    return !bn_is_zero(k);
}

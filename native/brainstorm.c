/*
 * Brainstorm native seed searcher
 * Fast C implementation of Balatro's pseudorandom functions for seed searching.
 * Derived from Balatro's own Lua source (game.lua, functions/misc_functions.lua, etc.)
 *
 * MIT License
 *
 * Copyright (c) 2025 Joe Lafiosca
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

/* --------------------------------------------------------------------------
 * Lua 5.4 PRNG (4-state xor-shift, matches math.randomseed / math.random)
 * -------------------------------------------------------------------------- */

typedef struct {
    uint64_t state[4];
    union { uint64_t ul; double d; } out;
} LRandom;

static void _randint(LRandom *lr) {
    uint64_t z, r = 0;
    z = lr->state[0];
    z = (((z<<31)^z)>>45) ^ ((z & ((uint64_t)(int64_t)-1<<1)) << 18);
    r ^= z; lr->state[0] = z;

    z = lr->state[1];
    z = (((z<<19)^z)>>30) ^ ((z & ((uint64_t)(int64_t)-1<<6)) << 28);
    r ^= z; lr->state[1] = z;

    z = lr->state[2];
    z = (((z<<24)^z)>>48) ^ ((z & ((uint64_t)(int64_t)-1<<9)) << 7);
    r ^= z; lr->state[2] = z;

    z = lr->state[3];
    z = (((z<<21)^z)>>39) ^ ((z & ((uint64_t)(int64_t)-1<<17)) << 8);
    r ^= z; lr->state[3] = z;

    lr->out.ul = r;
}

static LRandom randomseed(double d) {
    LRandom lr;
    uint32_t r = 0x11090601;
    for (int i = 0; i < 4; i++) {
        uint32_t m = 1u << (r & 255);
        r >>= 8;
        d = d * 3.14159265358979323846;
        d = d + 2.7182818284590452354;
        lr.out.d = d;
        uint64_t u = lr.out.ul;
        if (u < m) u += m;
        lr.state[i] = u;
    }
    for (int i = 0; i < 10; i++) _randint(&lr);
    return lr;
}

static double l_random(LRandom *lr) {
    _randint(lr);
    lr->out.ul = (lr->out.ul & 0x000FFFFFFFFFFFFFULL) | 0x3FF0000000000000ULL;
    lr->out.d -= 1.0;
    return lr->out.d;
}

static uint64_t l_randint(LRandom *lr, uint64_t min, uint64_t max) {
    double d = l_random(lr);
    uint64_t range = max - min + 1;
    uint64_t idx = (uint64_t)(d * (double)range);
    if (idx >= range) idx = range - 1; /* clamp rounding edge case */
    return idx + min;
}

/* --------------------------------------------------------------------------
 * pseudohash -- matches Balatro's pseudohash(str)
 * -------------------------------------------------------------------------- */

static double pseudohash(const char *s, int len) {
    double num = 1.0;
    for (int i = len - 1; i >= 0; i--) {
        double c = (double)(unsigned char)s[i];
        /* Reproduce the Lua floating-point computation exactly:
         * num = ((1.1239285023/num)*c*pi + pi*(i+1)) % 1
         * Immolate splits into int/fract parts for precision; we do the same. */
        double term1 = (1.1239285023 / num) * c * M_PI;
        double term2 = M_PI * (i + 1);
        double val = term1 + term2;
        /* fract */
        num = val - floor(val);
    }
    return num;
}

/* --------------------------------------------------------------------------
 * pseudoseed -- matches Brainstorm.pseudoseed(key, predict_seed) predict path
 * i.e. Balatro's pseudoseed(key, predict_seed)
 * -------------------------------------------------------------------------- */

static double bs_pseudoseed(const char *key, int klen, const char *seed, int slen) {
    /* key .. seed */
    char buf[512];
    memcpy(buf, key, klen);
    memcpy(buf + klen, seed, slen);
    double _pseed = pseudohash(buf, klen + slen);
    /* advance */
    _pseed = fabs(fmod(2.134453429141 + _pseed * 1.72431234, 1.0));
    /* round to 13 decimal places (matches string.format("%.13f")) */
    _pseed = round(_pseed * 1e13) / 1e13;
    double hashed = pseudohash(seed, slen);
    return (_pseed + hashed) / 2.0;
}

/* Advance the pseudoseed state N times (for multi-ante voucher prediction).
 * Each call to pseudoseed for the same key in the live game advances the state. */
static double bs_pseudoseed_advance(const char *key, int klen, const char *seed, int slen, int advances) {
    char buf[512];
    memcpy(buf, key, klen);
    memcpy(buf + klen, seed, slen);
    double state = pseudohash(buf, klen + slen);
    for (int i = 0; i < advances; i++) {
        state = fabs(fmod(2.134453429141 + state * 1.72431234, 1.0));
        state = round(state * 1e13) / 1e13;
    }
    double hashed = pseudohash(seed, slen);
    return (state + hashed) / 2.0;
}

/* --------------------------------------------------------------------------
 * Pool definitions -- mirrors Balatro's G.P_CENTER_POOLS ordering
 * All pools are sorted by 'order' field as Balatro does at startup.
 *
 * Pool key construction (from get_current_pool):
 *   _pool_key = _type .. (_append or '') .. ante
 * So for Tarot with key_append='ar1' at ante 1: "Tarot" + "ar1" + "1" = "Tarotar11"
 * For Spectral with key_append='spe' at ante 1: "Spectral" + "spe" + "1" = "Spectralspe1"
 *
 * Soul slots do NOT advance the card pool state (forced_key bypasses pseudorandom_element).
 * -------------------------------------------------------------------------- */

/* Tags (order-sorted, all 24 from game.lua).
 * Some are marked UNAVAILABLE at ante 1:
 *   - tag_rare requires j_blueprint (not discovered on fresh profile)
 *   - min_ante=2 tags: negative, standard, meteor, buffoon, handy,
 *                      garbage, ethereal, top_up, orbital */
typedef struct { const char *key; bool ante1_available; } TagDef;
static const TagDef TAG_POOL[] = {
    { "tag_uncommon",   true  }, /* order 1  */
    { "tag_rare",       false }, /* order 2  - requires j_blueprint */
    { "tag_negative",   false }, /* order 3  - min_ante 2 */
    { "tag_foil",       true  }, /* order 4  */
    { "tag_holo",       true  }, /* order 5  */
    { "tag_polychrome", true  }, /* order 6  */
    { "tag_investment", true  }, /* order 7  */
    { "tag_voucher",    true  }, /* order 8  */
    { "tag_boss",       true  }, /* order 9  */
    { "tag_standard",   false }, /* order 10 - min_ante 2 */
    { "tag_charm",      true  }, /* order 11 */
    { "tag_meteor",     false }, /* order 12 - min_ante 2 */
    { "tag_buffoon",    false }, /* order 13 - min_ante 2 */
    { "tag_handy",      false }, /* order 14 - min_ante 2 */
    { "tag_garbage",    false }, /* order 15 - min_ante 2 */
    { "tag_ethereal",   false }, /* order 16 - min_ante 2 */
    { "tag_coupon",     true  }, /* order 17 */
    { "tag_double",     true  }, /* order 18 */
    { "tag_juggle",     true  }, /* order 19 */
    { "tag_d_six",      true  }, /* order 20 */
    { "tag_top_up",     false }, /* order 21 - min_ante 2 */
    { "tag_skip",       true  }, /* order 22 */
    { "tag_orbital",    false }, /* order 23 - min_ante 2 */
    { "tag_economy",    true  }, /* order 24 */
};
#define TAG_POOL_SIZE 24

/* Vouchers (order-sorted). Even-index entries (0-based) are base tier,
 * odd-index are upgrades. Upgrade vouchers require their base to be used. */
typedef struct { const char *key; const char *requires; } VoucherDef;
static const VoucherDef VOUCHER_DEFS[] = {
    { "v_overstock_norm",  NULL },               /* order 1  */
    { "v_overstock_plus",  "v_overstock_norm" }, /* order 2  */
    { "v_clearance_sale",  NULL },               /* order 3  */
    { "v_liquidation",     "v_clearance_sale" }, /* order 4  */
    { "v_hone",            NULL },               /* order 5  */
    { "v_glow_up",         "v_hone" },           /* order 6  */
    { "v_reroll_surplus",  NULL },               /* order 7  */
    { "v_reroll_glut",     "v_reroll_surplus" }, /* order 8  */
    { "v_crystal_ball",    NULL },               /* order 9  */
    { "v_omen_globe",      "v_crystal_ball" },   /* order 10 */
    { "v_telescope",       NULL },               /* order 11 */
    { "v_observatory",     "v_telescope" },      /* order 12 */
    { "v_grabber",         NULL },               /* order 13 */
    { "v_nacho_tong",      "v_grabber" },        /* order 14 */
    { "v_wasteful",        NULL },               /* order 15 */
    { "v_recyclomancy",    "v_wasteful" },       /* order 16 */
    { "v_tarot_merchant",  NULL },               /* order 17 */
    { "v_tarot_tycoon",    "v_tarot_merchant" }, /* order 18 */
    { "v_planet_merchant", NULL },               /* order 19 */
    { "v_planet_tycoon",   "v_planet_merchant"},  /* order 20 */
    { "v_seed_money",      NULL },               /* order 21 */
    { "v_money_tree",      "v_seed_money" },     /* order 22 */
    { "v_blank",           NULL },               /* order 23 */
    { "v_antimatter",      "v_blank" },          /* order 24 */
    { "v_magic_trick",     NULL },               /* order 25 */
    { "v_illusion",        "v_magic_trick" },    /* order 26 */
    { "v_hieroglyph",      NULL },               /* order 27 */
    { "v_petroglyph",      "v_hieroglyph" },     /* order 28 */
    { "v_directors_cut",   NULL },               /* order 29 */
    { "v_retcon",          "v_directors_cut" },  /* order 30 */
    { "v_paint_brush",     NULL },               /* order 31 */
    { "v_palette",         "v_paint_brush" },    /* order 32 */
};
#define VOUCHER_DEFS_SIZE 32

/* Legendary jokers in order */
static const char *LEGENDARY_POOL[] = {
    "j_caino",
    "j_triboulet",
    "j_yorick",
    "j_chicot",
    "j_perkeo",
};
#define LEGENDARY_POOL_SIZE 5

/* Tarot cards (order-sorted, 22 cards from game.lua) */
static const char *TAROT_POOL[] = {
    "c_fool",            /* order 1  */
    "c_magician",        /* order 2  */
    "c_high_priestess",  /* order 3  */
    "c_empress",         /* order 4  */
    "c_emperor",         /* order 5  */
    "c_heirophant",      /* order 6  */
    "c_lovers",          /* order 7  */
    "c_chariot",         /* order 8  */
    "c_justice",         /* order 9  */
    "c_hermit",          /* order 10 */
    "c_wheel",           /* order 11 */
    "c_strength",        /* order 12 */
    "c_hanged_man",      /* order 13 */
    "c_death",           /* order 14 */
    "c_temperance",      /* order 15 */
    "c_devil",           /* order 16 */
    "c_tower",           /* order 17 */
    "c_star",            /* order 18 */
    "c_moon",            /* order 19 */
    "c_sun",             /* order 20 */
    "c_judgement",       /* order 21 */
    "c_world",           /* order 22 */
};
#define TAROT_POOL_SIZE 22

/* Spectral cards (order-sorted, 18 entries total).
 * c_soul and c_black_hole are forced to UNAVAILABLE by get_current_pool (add=false),
 * but they still occupy pool slots 17 and 18. math.random(#pool) uses pool size 18,
 * so we must also use 18 and treat the last two slots as UNAVAILABLE. */
static const char *SPECTRAL_POOL[] = {
    "c_familiar",    /* order 1  */
    "c_grim",        /* order 2  */
    "c_incantation", /* order 3  */
    "c_talisman",    /* order 4  */
    "c_aura",        /* order 5  */
    "c_wraith",      /* order 6  */
    "c_sigil",       /* order 7  */
    "c_ouija",       /* order 8  */
    "c_ectoplasm",   /* order 9  */
    "c_immolate",    /* order 10 */
    "c_ankh",        /* order 11 */
    "c_deja_vu",     /* order 12 */
    "c_hex",         /* order 13 */
    "c_trance",      /* order 14 */
    "c_medium",      /* order 15 */
    "c_cryptid",     /* order 16 */
    NULL,            /* order 17: c_soul    -- UNAVAILABLE (add=false) */
    NULL,            /* order 18: c_black_hole -- UNAVAILABLE (add=false) */
};
#define SPECTRAL_POOL_SIZE 18
#define SPECTRAL_CARDS_AVAILABLE 16  /* only indices 0..15 are real cards */

/* Booster packs with weights (matches Balatro's G.P_CENTER_POOLS['Booster']) */
typedef struct { const char *key; double weight; } PackDef;
static const PackDef PACK_DEFS[] = {
    { "p_arcana_normal_1",    4.00 },
    { "p_arcana_normal_2",    4.00 },
    { "p_arcana_normal_3",    4.00 },
    { "p_arcana_normal_4",    4.00 },
    { "p_arcana_jumbo_1",     2.00 },
    { "p_arcana_jumbo_2",     2.00 },
    { "p_arcana_mega_1",      0.50 },
    { "p_arcana_mega_2",      0.50 },
    { "p_celestial_normal_1", 4.00 },
    { "p_celestial_normal_2", 4.00 },
    { "p_celestial_normal_3", 4.00 },
    { "p_celestial_normal_4", 4.00 },
    { "p_celestial_jumbo_1",  2.00 },
    { "p_celestial_jumbo_2",  2.00 },
    { "p_celestial_mega_1",   0.50 },
    { "p_celestial_mega_2",   0.50 },
    { "p_standard_normal_1",  4.00 },
    { "p_standard_normal_2",  4.00 },
    { "p_standard_normal_3",  4.00 },
    { "p_standard_normal_4",  4.00 },
    { "p_standard_jumbo_1",   2.00 },
    { "p_standard_jumbo_2",   2.00 },
    { "p_standard_mega_1",    0.50 },
    { "p_standard_mega_2",    0.50 },
    { "p_buffoon_normal_1",   1.20 },
    { "p_buffoon_normal_2",   1.20 },
    { "p_buffoon_jumbo_1",    0.60 },
    { "p_buffoon_mega_1",     0.15 },
    { "p_spectral_normal_1",  0.60 },
    { "p_spectral_normal_2",  0.60 },
    { "p_spectral_jumbo_1",   0.30 },
    { "p_spectral_mega_1",    0.07 },
};
#define PACK_DEFS_SIZE 32

/* --------------------------------------------------------------------------
 * Prediction functions
 * -------------------------------------------------------------------------- */

/* Build voucher pool given used_vouchers bitmask (bit i = VOUCHER_DEFS[i] used).
 * Returns count of available slots; pool_out[] filled with indices into VOUCHER_DEFS
 * or -1 for UNAVAILABLE, length VOUCHER_DEFS_SIZE. */
static void build_voucher_pool(uint32_t used_mask, int pool_out[VOUCHER_DEFS_SIZE]) {
    for (int i = 0; i < VOUCHER_DEFS_SIZE; i++) {
        const VoucherDef *v = &VOUCHER_DEFS[i];
        bool available = true;
        /* already used */
        if (used_mask & (1u << i)) { available = false; }
        /* requires not yet used */
        if (available && v->requires) {
            bool req_found = false;
            for (int j = 0; j < VOUCHER_DEFS_SIZE; j++) {
                if (strcmp(VOUCHER_DEFS[j].key, v->requires) == 0) {
                    if (used_mask & (1u << j)) req_found = true;
                    break;
                }
            }
            if (!req_found) available = false;
        }
        pool_out[i] = available ? i : -1;
    }
}

static int voucher_index_by_key(const char *key) {
    for (int i = 0; i < VOUCHER_DEFS_SIZE; i++) {
        if (strcmp(VOUCHER_DEFS[i].key, key) == 0) return i;
    }
    return -1;
}

/* Predict voucher for a given seed and ante (1-based), with used_mask.
 * Returns the voucher key string, or NULL on error. */
static const char *predict_voucher(const char *seed, int slen, int ante, uint32_t used_mask) {
    /* Key is "Voucher" + ante + seed, but we simulate state advancement for ante > 1.
     * First call: pseudohash("Voucher" + seed), then advance state (ante-1) times. */
    int pool[VOUCHER_DEFS_SIZE];
    build_voucher_pool(used_mask, pool);

    double pseed = bs_pseudoseed_advance("Voucher", 7, seed, slen, ante - 1);

    LRandom rng = randomseed(pseed);
    uint64_t idx = l_randint(&rng, 1, (uint64_t)VOUCHER_DEFS_SIZE);
    int chosen = pool[idx - 1];

    int resample = 1;
    while (chosen == -1 && resample < 100) {
        /* resample key: "Voucher" + ante + "_resample" + (resample+1) + seed */
        char reskey[64];
        int rklen = snprintf(reskey, sizeof(reskey), "Voucher%d_resample%d", ante, resample + 1);
        double rpseed = bs_pseudoseed(reskey, rklen, seed, slen);
        rng = randomseed(rpseed);
        idx = l_randint(&rng, 1, (uint64_t)VOUCHER_DEFS_SIZE);
        chosen = pool[idx - 1];
        resample++;
    }
    if (chosen == -1) return VOUCHER_DEFS[0].key; /* safety fallback */
    return VOUCHER_DEFS[chosen].key;
}

/* Predict which legendary joker appears for a given seed.
 * Key: "Joker4" + seed (Balatro >= 1.0.1, no source/ante component). */
static const char *predict_legendary(const char *seed, int slen) {
    double pseed = bs_pseudoseed("Joker4", 6, seed, slen);
    LRandom rng = randomseed(pseed);
    uint64_t idx = l_randint(&rng, 1, (uint64_t)LEGENDARY_POOL_SIZE);
    return LEGENDARY_POOL[idx - 1];
}

/* Predict the first shop tag for ante 1.
 * Pool key: "Tag1" (matches Brainstorm's stateless predict convention).
 * Pool is all 24 tags; unavailable slots resample with "Tag_resample<N>". */
static const char *predict_tag(const char *seed, int slen) {
    double pseed = bs_pseudoseed("Tag1", 4, seed, slen);
    LRandom rng = randomseed(pseed);
    uint64_t idx = l_randint(&rng, 1, (uint64_t)TAG_POOL_SIZE);

    int it = 1;
    while (!TAG_POOL[idx - 1].ante1_available && it < 100) {
        it++;
        char reskey[32];
        int rklen = snprintf(reskey, sizeof(reskey), "Tag_resample%d", it);
        double rpseed = bs_pseudoseed(reskey, rklen, seed, slen);
        rng = randomseed(rpseed);
        idx = l_randint(&rng, 1, (uint64_t)TAG_POOL_SIZE);
    }
    return TAG_POOL[idx - 1].key;
}

/* Predict shop pack slot N (1 or 2) for ante 1.
 * Key: "shop_pack" + ante + seed.
 * Note: the very first pack in a new run is always Buffoon (handled separately). */
static const char *predict_pack(const char *seed, int slen, int slot) {
    /* First pack of any run is always buffoon_normal */
    if (slot == 1) return "p_buffoon_normal_1";

    char key[32];
    int klen = snprintf(key, sizeof(key), "shop_pack1");
    double pseed = bs_pseudoseed(key, klen, seed, slen);

    /* Weighted selection */
    double total_weight = 0.0;
    for (int i = 0; i < PACK_DEFS_SIZE; i++) total_weight += PACK_DEFS[i].weight;

    LRandom rng = randomseed(pseed);
    double poll = l_random(&rng) * total_weight;
    double cumulative = 0.0;
    for (int i = 0; i < PACK_DEFS_SIZE; i++) {
        cumulative += PACK_DEFS[i].weight;
        if (cumulative >= poll) return PACK_DEFS[i].key;
    }
    return PACK_DEFS[PACK_DEFS_SIZE - 1].key;
}

/* Check if a Tarot or Spectral pack of `pack_size` cards contains a soul card.
 * Balatro calls pseudorandom("soul_<type><ante>") once per card slot.
 * soul_type: "Tarot" or "Spectral"
 * For Spectral: both soul_Tarot and soul_Spectral checks happen per slot
 *   (c_soul fires on soul_Tarot check, c_black_hole fires on soul_Spectral check).
 * Returns true if any slot produces a soul roll > 0.997. */
static bool check_soul(const char *seed, int slen, const char *soul_type, int ante, int pack_size) {
    char key[64];
    int klen = snprintf(key, sizeof(key), "soul_%s%d", soul_type, ante);
    for (int i = 1; i <= pack_size; i++) {
        double pseed = bs_pseudoseed_advance(key, klen, seed, slen, i);
        LRandom rng = randomseed(pseed);
        if (l_random(&rng) > 0.997) return true;
    }
    return false;
}

/* Predict the cards in an arcana (Tarot) pack.
 * pack_size: number of card slots (5 for normal/jumbo, 5 for mega; choose varies).
 * key_append: e.g. "ar1" for the first arcana pack.
 * ante: current ante (1-indexed).
 * out_cards: array of at least pack_size const char* pointers to fill.
 *   Each entry is either a card key or "c_soul".
 * Soul slots do NOT advance the card pool state (forced_key path skips pseudorandom_element). */
__attribute__((unused))
static void predict_tarot_cards(const char *seed, int slen, const char *key_append, int ante,
                                 int pack_size, const char **out_cards) {
    /* Soul pool key: "soul_Tarot" + ante */
    char soul_key[64];
    int soul_klen = snprintf(soul_key, sizeof(soul_key), "soul_Tarot%d", ante);

    /* Card pool key: "Tarot" + key_append + ante */
    char card_key[64];
    int card_klen = snprintf(card_key, sizeof(card_key), "Tarot%s%d", key_append, ante);

    int card_advance = 0;
    for (int slot = 1; slot <= pack_size; slot++) {
        /* Check soul first */
        double soul_pseed = bs_pseudoseed_advance(soul_key, soul_klen, seed, slen, slot);
        LRandom soul_rng = randomseed(soul_pseed);
        double soul_roll = l_random(&soul_rng);
        if (soul_roll > 0.997) {
            out_cards[slot - 1] = "c_soul";
            /* Soul fires: card pool state NOT advanced */
        } else {
            card_advance++;
            double pseed = bs_pseudoseed_advance(card_key, card_klen, seed, slen, card_advance);
            LRandom rng = randomseed(pseed);
            uint64_t idx = l_randint(&rng, 1, TAROT_POOL_SIZE);
            out_cards[slot - 1] = TAROT_POOL[idx - 1];
        }
    }
}

/* Predict the cards in a spectral pack.
 * Spectral: soul check uses "soul_Tarot<ante>" for c_soul,
 *           and "soul_Spectral<ante>" for c_black_hole -- both checked per slot.
 * key_append: e.g. "spe" for spectral packs.
 * pack_size: number of card slots (2 for normal, 4 for jumbo/mega).
 * extra_excluded: extra card keys to exclude (e.g. from Ghost Deck starting consumable).
 *   Pass NULL or "" to disable.
 * out_cards: array of at least pack_size const char* pointers.
 *
 * Within a pack, each card picked is added to the excluded set for subsequent slots
 * (set_ability sets used_jokers for every card keyed in P_CENTERS, preventing duplicates). */
static void predict_spectral_cards(const char *seed, int slen, const char *key_append, int ante,
                                    int pack_size, const char *extra_excluded,
                                    const char **out_cards) {
    char tarot_soul_key[64];
    int tarot_soul_klen = snprintf(tarot_soul_key, sizeof(tarot_soul_key), "soul_Tarot%d", ante);
    char spectral_soul_key[64];
    int spectral_soul_klen = snprintf(spectral_soul_key, sizeof(spectral_soul_key), "soul_Spectral%d", ante);

    char card_key[64];
    int card_klen = snprintf(card_key, sizeof(card_key), "Spectral%s%d", key_append, ante);

    /* Track which pool slots are unavailable (UNAVAILABLE-by-default slots 17/18, extra_excluded, already picked).
     * Pool size is 18 (slots 17,18 = c_soul/c_black_hole forced to UNAVAILABLE). */
    bool unavailable[SPECTRAL_POOL_SIZE];
    for (int i = 0; i < SPECTRAL_POOL_SIZE; i++)
        unavailable[i] = (SPECTRAL_POOL[i] == NULL); /* slots 17,18 always unavailable */

    /* Mark extra excluded card (e.g. "c_hex" from Ghost Deck) */
    if (extra_excluded && extra_excluded[0]) {
        for (int i = 0; i < SPECTRAL_CARDS_AVAILABLE; i++) {
            if (strcmp(SPECTRAL_POOL[i], extra_excluded) == 0) {
                unavailable[i] = true;
                break;
            }
        }
    }

    int card_advance = 0;
    for (int slot = 1; slot <= pack_size; slot++) {
        /* c_soul check */
        double soul_pseed = bs_pseudoseed_advance(tarot_soul_key, tarot_soul_klen, seed, slen, slot);
        LRandom soul_rng = randomseed(soul_pseed);
        if (l_random(&soul_rng) > 0.997) {
            out_cards[slot - 1] = "c_soul";
            continue;
        }
        /* c_black_hole check */
        double bh_pseed = bs_pseudoseed_advance(spectral_soul_key, spectral_soul_klen, seed, slen, slot);
        LRandom bh_rng = randomseed(bh_pseed);
        if (l_random(&bh_rng) > 0.997) {
            out_cards[slot - 1] = "c_black_hole";
            continue;
        }
        /* Normal spectral card -- pick from pool of 18, resample if unavailable */
        card_advance++;
        double pseed = bs_pseudoseed_advance(card_key, card_klen, seed, slen, card_advance);
        LRandom rng = randomseed(pseed);
        uint64_t idx = l_randint(&rng, 1, SPECTRAL_POOL_SIZE);

        int resample = 1;
        while (unavailable[idx - 1] && resample < 100) {
            resample++;
            char reskey[64];
            int rklen = snprintf(reskey, sizeof(reskey), "Spectral%s%d_resample%d", key_append, ante, resample);
            double rpseed = bs_pseudoseed(reskey, rklen, seed, slen);
            LRandom rrng = randomseed(rpseed);
            idx = l_randint(&rrng, 1, SPECTRAL_POOL_SIZE);
        }

        out_cards[slot - 1] = SPECTRAL_POOL[idx - 1];
        /* Mark this card as used for subsequent slots in this pack */
        unavailable[idx - 1] = true;
    }
}

/* --------------------------------------------------------------------------
 * Public API -- called from Lua via FFI
 * -------------------------------------------------------------------------- */

/*
 * Search for a seed matching the given filters starting from `start_seed`.
 * Searches up to `max_seeds` candidates.
 *
 * Filters (pass NULL/"" to disable):
 *   tag           - required ante-1 tag key (e.g. "tag_charm"), or ""
 *   pack_list     - required ante-1 shop pack key(s), comma-separated, or ""
 *   souls         - number of soul checks required in arcana pack (0 = disabled)
 *   voucher       - required ante-1 voucher key (e.g. "v_telescope"), or ""
 *   legendary     - required legendary joker key (e.g. "j_perkeo"), or ""
 *   inst_observatory - require Telescope ante-1 + Observatory ante-2
 *   spectral_card - required card in first mega spectral pack (e.g. "c_ankh"), or ""
 *                   ("c_soul" and "c_black_hole" are also valid)
 *
 * Returns a newly-allocated string with the found seed, or "" if not found.
 * The caller must NOT free this string (it's a static buffer).
 */
const char *brainstorm_search(
    const char *start_seed,
    int         max_seeds,
    const char *tag,
    const char *pack_list,
    int         souls,
    const char *voucher,
    const char *legendary,
    bool        inst_observatory,
    const char *spectral_card
) {
    static char result[16];
    result[0] = '\0';

    /* Parse pack_list into individual keys */
    char pack_keys[32][64];
    int  pack_count = 0;
    if (pack_list && pack_list[0]) {
        char buf[512];
        strncpy(buf, pack_list, sizeof(buf) - 1);
        buf[sizeof(buf)-1] = '\0';
        char *tok = strtok(buf, ",");
        while (tok && pack_count < 32) {
            strncpy(pack_keys[pack_count++], tok, 63);
            tok = strtok(NULL, ",");
        }
    }

    /* Hard cap to prevent runaway loops */
    if (max_seeds <= 0 || max_seeds > 100000) max_seeds = 1000;

    bool want_tag         = tag && tag[0];
    bool want_pack        = pack_count > 0;
    bool want_soul        = souls > 0;
    bool want_voucher     = voucher && voucher[0];
    bool want_legendary   = legendary && legendary[0];
    bool want_spectral    = spectral_card && spectral_card[0];

    static const char ALPHA[] = "123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    #define ALPHA_LEN 35
    #define SEED_LEN  8

    /* Decode start_seed to a uint64 */
    uint64_t offset = 0;
    int start_len = start_seed ? (int)strlen(start_seed) : 0;
    for (int i = 0; i < start_len && i < SEED_LEN; i++) {
        char c = start_seed[i];
        int v = -1;
        for (int j = 0; j < ALPHA_LEN; j++) {
            if (ALPHA[j] == c) { v = j; break; }
        }
        if (v < 0) v = 0;
        offset = offset * ALPHA_LEN + v;
    }

    char seed[SEED_LEN + 1];
    seed[SEED_LEN] = '\0';

    for (int n = 0; n < max_seeds; n++) {
        /* Encode current offset as 8-char seed */
        uint64_t tmp = offset + n;
        for (int i = SEED_LEN - 1; i >= 0; i--) {
            seed[i] = ALPHA[tmp % ALPHA_LEN];
            tmp /= ALPHA_LEN;
        }
        int slen = SEED_LEN;

        bool ok = true;

        /* Tag filter */
        if (ok && want_tag) {
            const char *t = predict_tag(seed, slen);
            if (strcmp(t, tag) != 0) ok = false;
        }

        /* Pack filter */
        if (ok && want_pack) {
            const char *p = predict_pack(seed, slen, 2);
            bool found = false;
            for (int i = 0; i < pack_count && !found; i++) {
                if (strcmp(p, pack_keys[i]) == 0) found = true;
            }
            if (!found) ok = false;
        }

        /* Soul filter (arcana pack, 5 slots) */
        if (ok && want_soul) {
            if (!check_soul(seed, slen, "Tarot", 1, 5)) ok = false;
        }

        /* Voucher filter */
        if (ok && want_voucher) {
            const char *v = predict_voucher(seed, slen, 1, 0);
            if (strcmp(v, voucher) != 0) ok = false;
        }

        /* Legendary filter */
        if (ok && want_legendary) {
            const char *l = predict_legendary(seed, slen);
            if (strcmp(l, legendary) != 0) ok = false;
        }

        /* Instant Observatory filter */
        if (ok && inst_observatory) {
            const char *v1 = predict_voucher(seed, slen, 1, 0);
            if (strcmp(v1, "v_telescope") != 0) {
                ok = false;
            } else {
                int tidx = voucher_index_by_key("v_telescope");
                uint32_t used = (tidx >= 0) ? (1u << tidx) : 0;
                const char *v2 = predict_voucher(seed, slen, 2, used);
                if (strcmp(v2, "v_observatory") != 0) ok = false;
            }
        }

        /* Spectral card filter (first mega spectral pack = 4 slots, key_append="spe") */
        if (ok && want_spectral) {
            const char *cards[4];
            predict_spectral_cards(seed, slen, "spe", 1, 4, NULL, cards);
            bool found = false;
            for (int i = 0; i < 4 && !found; i++) {
                if (strcmp(cards[i], spectral_card) == 0) found = true;
            }
            if (!found) ok = false;
        }

        if (ok) {
            strncpy(result, seed, SEED_LEN);
            result[SEED_LEN] = '\0';
            return result;
        }
    }

    return result; /* empty string = not found */
}

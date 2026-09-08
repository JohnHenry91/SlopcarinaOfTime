#ifndef GFX_CC_H
#define GFX_CC_H

#include <stdint.h>
#include <stdbool.h>

enum {
    CC_0,
    CC_TEXEL0,
    CC_TEXEL1,
    CC_PRIM,
    CC_SHADE,
    CC_ENV,
    CC_TEXEL0A,
    CC_LOD
};

enum {
    SHADER_0,
    SHADER_INPUT_1,
    SHADER_INPUT_2,
    SHADER_INPUT_3,
    SHADER_INPUT_4,
    SHADER_TEXEL0,
    SHADER_TEXEL0A,
    SHADER_TEXEL1
};

#define SHADER_OPT_ALPHA (1 << 24)
#define SHADER_OPT_FOG (1 << 25)
#define SHADER_OPT_TEXTURE_EDGE (1 << 26)
#define SHADER_OPT_NOISE (1 << 27)
/* Alphatest mit Schwelle NULL statt der harten Kante bei 0x55.
 *
 * Die N64-Materialien kennen zwei verschiedene Absichten, und dieser Port
 * kannte bis 2026-09-08 nur eine:
 *
 *   CVG_X_ALPHA  -> SHADER_OPT_TEXTURE_EDGE: harte Kante, mittelgrauer Schnitt.
 *                   Fuer Laub, Gitter, Zaeune.
 *   G_AC_THRESHOLD -> DIESES Bit: nur echte Nulltexel sind Loecher, alles
 *                   darueber bleibt und darf weich auslaufen.
 *
 * Beide Referenzen haben beide Faelle: reference/oot-psp-z2442
 * (gfx_scegu.c:1289-1300) und reference/libultraship
 * (fast/interpreter.cpp:1826-1860). Und libultraship entscheidet zusaetzlich,
 * dass ein TEXTURE_EDGE-Material, das AUCH Alpha mischt, auf die Schwelle 0
 * wechselt -- sonst frisst der 0x55-Schnitt die weichen Raender weg. Genau das
 * liess Baumkronen ausgefranst und blass aussehen.
 *
 * Passt auch zu dem, was dieser Port frueher schon gemessen hat (siehe
 * gDebugAlphaTest in gfx_scegu.c): ein pauschaler 0x55-Test warf die
 * Waldfeen-Partikel weg, deren Alpha zwischen 0 und 100 pendelt. Mit
 * Schwelle 0 ueberleben sie. */
#define SHADER_OPT_ALPHA_THRESHOLD (1 << 28)

struct CCFeatures {
    uint8_t c[2][4];
    bool opt_alpha;
    bool opt_fog;
    bool opt_texture_edge;
    bool opt_noise;
    bool used_textures[2];
    int num_inputs;
    bool do_single[2];
    bool do_multiply[2];
    bool do_mix[2];
    bool color_alpha_same;
};

#ifdef __cplusplus
extern "C" {
#endif

void gfx_cc_get_features(uint32_t shader_id, struct CCFeatures *cc_features);

#ifdef __cplusplus
}
#endif

#endif

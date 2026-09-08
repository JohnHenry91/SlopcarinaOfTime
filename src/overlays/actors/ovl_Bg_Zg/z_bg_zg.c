/*
 * File: z_bg_zg.c
 * Overlay: ovl_Bg_Zg
 * Description: Metal bars (Ganon's Castle)
 */

#include "z_bg_zg.h"

#include "gfx.h"
#include "gfx_setupdl.h"
#include "ichain.h"
#include "printf.h"
#include "regs.h"
#include "sfx.h"
#include "sys_matrix.h"
#include "terminal.h"
#include "translation.h"
#include "play_state.h"

#include "assets/objects/object_zg/object_zg.h"

#define FLAGS ACTOR_FLAG_UPDATE_CULLING_DISABLED

void BgZg_Init(Actor* thisx, PlayState* play);
void BgZg_Destroy(Actor* thisx, PlayState* play);
void BgZg_Update(Actor* thisx, PlayState* play);
void BgZg_Draw(Actor* thisx, PlayState* play);

void func_808C0C50(BgZg* this);
s32 func_808C0C98(BgZg* this, PlayState* play);
s32 func_808C0CC8(BgZg* this);
void func_808C0CD4(BgZg* this, PlayState* play);
void func_808C0D08(BgZg* this, PlayState* play);
void func_808C0EEC(BgZg* this, PlayState* play);

static BgZgActionFunc sActionFuncs[] = {
    func_808C0CD4,
    func_808C0D08,
};

static InitChainEntry sInitChain[] = {
    ICHAIN_VEC3F_DIV1000(scale, 1000, ICHAIN_STOP),
};

static BgZgDrawFunc sDrawFuncs[] = {
    func_808C0EEC,
};

ActorProfile Bg_Zg_Profile = {
    /**/ ACTOR_BG_ZG,
    /**/ ACTORCAT_NPC,
    /**/ FLAGS,
    /**/ OBJECT_ZG,
    /**/ sizeof(BgZg),
    /**/ BgZg_Init,
    /**/ BgZg_Destroy,
    /**/ BgZg_Update,
    /**/ BgZg_Draw,
};

void BgZg_Destroy(Actor* thisx, PlayState* play) {
    BgZg* this = (BgZg*)thisx;

    DynaPoly_DeleteBgActor(play, &play->colCtx.dyna, this->dyna.bgId);
}

void func_808C0C50(BgZg* this) {
    SFX_PLAY_AT_POS(&this->dyna.actor.projectedPos, NA_SE_EV_METALDOOR_OPEN);
}

s32 func_808C0C98(BgZg* this, PlayState* play) {
    s32 flag = PARAMS_GET_U(this->dyna.actor.params, 8, 8);

    return Flags_GetSwitch(play, flag);
}

s32 func_808C0CC8(BgZg* this) {
    s32 flag = PARAMS_GET_U(this->dyna.actor.params, 0, 8);

    return flag;
}

void func_808C0CD4(BgZg* this, PlayState* play) {
#if PLATFORM_N64 && !TARGET_PSP
    /* `&& !TARGET_PSP` NACHGETRAGEN 2026-09-08 -- Absturz beim Wechsel von
     * Ganons Bossraum in den Turmeinsturz, mit voller Aufrufkette:
     *
     *     Invalid Memory Access, Read Word at 0x200002E8 (sz 4)
     *     PC func_808C0CD4+0x4 <- Actor_UpdateAll <- Play_Update <- Graph_Update
     *
     * IO_READ(0x2E8) ist `*(vu32*)(0x2E8 | 0xA0000000)`, also N64-RDRAM ueber
     * KSEG1 -- Speicher, den es auf der PSP nicht gibt; PPSSPP meldet die
     * Adresse maskiert als 0x200002E8, was bitgenau passt.
     *
     * Der Block haengt an PLATFORM_N64, und Makefile.psp setzt PLATFORM_N64=1
     * ABSICHTLICH (es haelt portierte src/-Dateien auf denselben #if-Zweigen,
     * die ein echter N64-Bau nimmt). Diese Stelle ist die Ausnahme: sie greift
     * auf HARDWARE zu statt auf Spiellogik.
     *
     * Geprueft, dass es die EINZIGE solche Stelle im Spielcode ist: von den 182
     * IO_READ/IO_WRITE im Baum liegen alle uebrigen in libleo (64DD, nicht
     * gebaut), in src/boot/cic6105.c und driverominit.c (beide nicht im Bau)
     * oder im N64-Zweig von src/audio/internal/os.c, dessen osAiSetNextBuffer
     * laengst einen eigenen TARGET_PSP-Pfad hat.
     *
     * Ersatzlos streichen ist auch spielerisch richtig: waere die Pruefung
     * fehlgeschlagen, haette sie `return` gemacht und die Gitterstaebe haetten
     * sich nie geoeffnet -- ein Steckenbleiben in Ganons Turm. */
    // Anti-piracy check, bars will not open if the check fails.
    // The address 0x000002E8 is near the start of RDRAM, and is written when IPL3 copies itself to
    // RDRAM after RDRAM has been initialized. Specifically, this is an instruction from some
    // embedded RSP code at offset 0x7F8 into IPL3 (0xC86E2000 disassembles to `lqv $v14[0], ($3)`).
    if (IO_READ(0x000002E8) != 0xC86E2000) {
        return;
    }
#endif

    if (func_808C0C98(this, play) != 0) {
        this->action = 1;
        func_808C0C50(this);
    }
}

void func_808C0D08(BgZg* this, PlayState* play) {
    this->dyna.actor.world.pos.y += (kREG(16) + 20.0f) * 1.2f;
    if ((((kREG(17) + 200.0f) * 1.2f) + this->dyna.actor.home.pos.y) <= this->dyna.actor.world.pos.y) {
        Actor_Kill(&this->dyna.actor);
    }
}

void BgZg_Update(Actor* thisx, PlayState* play) {
    BgZg* this = (BgZg*)thisx;
    s32 action = this->action;

    if (((action < 0) || (1 < action)) || (sActionFuncs[action] == NULL)) {
        PRINTF(VT_FGCOL(RED) T("メインモードがおかしい!!!!!!!!!!!!!!!!!!!!!!!!!\n",
                               "The main mode is wrong!!!!!!!!!!!!!!!!!!!!!!!!!\n") VT_RST);
    } else {
        sActionFuncs[action](this, play);
    }
}

void BgZg_Init(Actor* thisx, PlayState* play) {
    s32 pad[2];
    BgZg* this = (BgZg*)thisx;
    CollisionHeader* colHeader;

    Actor_ProcessInitChain(&this->dyna.actor, sInitChain);
    DynaPolyActor_Init(&this->dyna, 0);
    colHeader = NULL;
    CollisionHeader_GetVirtual(&gTowerCollapseBarsCol, &colHeader);
    this->dyna.bgId = DynaPoly_SetBgActor(play, &play->colCtx.dyna, &this->dyna.actor, colHeader);
    if ((func_808C0CC8(this) == 8) || (func_808C0CC8(this) == 9)) {
        this->dyna.actor.scale.x *= 1.3f;
        this->dyna.actor.scale.z *= 1.3f;
        this->dyna.actor.scale.y *= 1.2f;
    }

    this->action = 0;
    this->drawConfig = 0;
    if (func_808C0C98(this, play)) {
        Actor_Kill(&this->dyna.actor);
    }
}

void func_808C0EEC(BgZg* this, PlayState* play) {
    GraphicsContext* localGfxCtx = play->state.gfxCtx;

    OPEN_DISPS(localGfxCtx, "../z_bg_zg.c", 311);

    Gfx_SetupDL_25Opa(localGfxCtx);
    MATRIX_FINALIZE_AND_LOAD(POLY_OPA_DISP++, localGfxCtx, "../z_bg_zg.c", 315);
    gSPDisplayList(POLY_OPA_DISP++, gTowerCollapseBarsDL);

    CLOSE_DISPS(localGfxCtx, "../z_bg_zg.c", 320);
}

void BgZg_Draw(Actor* thisx, PlayState* play) {
    BgZg* this = (BgZg*)thisx;
    s32 drawConfig = this->drawConfig;

    if (((drawConfig < 0) || (drawConfig > 0)) || sDrawFuncs[drawConfig] == NULL) {
        PRINTF(VT_FGCOL(RED) T("描画モードがおかしい!!!!!!!!!!!!!!!!!!!!!!!!!\n",
                               "The drawing mode is wrong!!!!!!!!!!!!!!!!!!!!!!!!!\n") VT_RST);
    } else {
        sDrawFuncs[drawConfig](this, play);
    }
}

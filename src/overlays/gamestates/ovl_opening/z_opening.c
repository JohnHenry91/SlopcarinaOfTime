/*
 * File: z_opening.c
 * Overlay: ovl_opening
 * Description: Initializes the game into the title screen
 */

#include "gfx.h"
#include "regs.h"
#include "sys_matrix.h"
#include "title_setup_state.h"
#include "file_select_state.h"
#include "game.h"
#include "play_state.h"
#include "save.h"
#include "sram.h"
#include "view.h"

void TitleSetup_SetupTitleScreen(TitleSetupState* this) {
    gSaveContext.gameMode = GAMEMODE_TITLE_SCREEN;
    this->state.running = false;

    /* Wieder der Weg des Originals, ohne PSP-Sonderfall.
     *
     * Hier stand seit Phase 2 ein Umweg: erst direkt in Links Haus, spaeter
     * direkt in die Dateiauswahl. Beide Male war der Grund, dass die
     * Cutscene-Wiedergabe fehlte -- CS_INDEX_3 ist das Titeldemo, und ohne
     * Interpreter lief es ins Leere. src/code/z_demo.c ist jetzt im Build,
     * also faellt der Sonderfall weg.
     *
     * Der Weg ist damit wieder: ConsoleLogo -> TitleSetup -> Play mit dem
     * Titeldemo -> En_Mag setzt bei Start/A/B GAMEMODE_FILE_SELECT ->
     * z_play.c schickt in die Dateiauswahl.
     *
     * Der alte Kommentar warnte, der Cutscene-Zweig habe
     * Scene_CommandAlternateHeaderList mit einem Muell-sceneLayer in die
     * Rekursion geschickt. Das lag daran, dass gameMode auf TITLE_SCREEN
     * stand, WAEHREND cutsceneIndex nie gesetzt wurde -- Play_Init rechnete
     * den Layer dann aus einer uninitialisierten Zahl. Beides wird jetzt
     * zusammen gesetzt, womit die Voraussetzung des Fehlers entfaellt. */
    gSaveContext.save.linkAge = LINK_AGE_ADULT;
    Sram_InitDebugSave();
    gSaveContext.save.cutsceneIndex = CS_INDEX_3;
    // assigning scene layer here is redundant, as Play_Init sets it right away
    gSaveContext.sceneLayer = GET_CUTSCENE_LAYER(CS_INDEX_3);

    SET_NEXT_GAMESTATE(&this->state, Play_Init, PlayState);
}

void func_80803C5C(TitleSetupState* this) {
}

void TitleSetup_Main(GameState* thisx) {
    TitleSetupState* this = (TitleSetupState*)thisx;

    Gfx_SetupFrame(this->state.gfxCtx, 0, 0, 0);
    TitleSetup_SetupTitleScreen(this);
    func_80803C5C(this);
}

void TitleSetup_Destroy(GameState* thisx) {
}

void TitleSetup_Init(GameState* thisx) {
    TitleSetupState* this = (TitleSetupState*)thisx;

    R_UPDATE_RATE = 1;
    Matrix_Init(&this->state);
    View_Init(&this->view, this->state.gfxCtx);
    this->state.main = TitleSetup_Main;
    this->state.destroy = TitleSetup_Destroy;
}

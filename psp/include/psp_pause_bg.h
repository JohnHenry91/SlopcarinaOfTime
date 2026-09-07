#ifndef PSP_PAUSE_BG_H
#define PSP_PAUSE_BG_H

/**
 * Standbild hinter dem Pausenmenue.
 *
 * Auf dem N64 friert PreRender.c das Bild ein: es kopiert den Framebuffer per
 * RDP in einen Sicherungspuffer, laesst die Software-AA- und Divot-Filter
 * darueber laufen und blittet ihn zurueck. Dieser Port hat kein
 * Render-to-Texture -- `G_SETCIMG` merkt sich hier nur die Adresse (genau wie
 * in reference/oot-psp-z2442), die Kopier-Rechtecke aus PreRender.c gingen also
 * auf den Bildschirm statt in den Sicherungspuffer. PreRender.c mitzubauen
 * ergaebe sichtbaren Muell, kein Standbild.
 *
 * Deshalb macht es der Renderer selbst, wie im Referenzport: einmal das fertige
 * Bild wegsichern (`Request`), und solange `SetActive(1)` gilt, jeden Frame
 * zurueckkopieren statt den Farbpuffer zu loeschen. Die Umsetzung steht in
 * psp/src/gfx/gfx_scegu.c.
 */
void gfx_scegu_request_pause_background(void);
void gfx_scegu_set_pause_background_active(int active);

/**
 * Framebuffer-Ziel: den fertigen Frame als N64-Textur ablegen.
 *
 * Der Bildschirm wird auf `width` x `height` verkleinert und im
 * RGBA5551-Format des N64 (big-endian) nach `dst` geschrieben -- also so, dass
 * der ganz normale Texturpfad in gfx_pc.c ihn per gDPLoadTextureTile wieder
 * einlesen kann. Genau das braucht TransitionTile (src/code/z_fbdemo.c), das
 * verzerrte Gitternetz beim Szenenwechsel: es legt den Frame in gZBuffer ab
 * und zieht ihn im naechsten Frame Kachel fuer Kachel als Textur wieder heraus.
 *
 * Der Auftrag wird am Ende DIESES Frames ausgefuehrt (GE-Kopie in den
 * Hauptspeicher) und unmittelbar nach sceGuSync gewandelt; ab dem naechsten
 * Frame steht das Bild. Rueckmeldung geben gPspFbCaptures / gPspFbCaptureBusy
 * (Zwischenpuffer war vom Pausenmenue belegt) / gPspFbCaptureFails.
 *
 * Die Umsetzung steht in psp/src/gfx/gfx_scegu.c.
 */
void gfx_scegu_request_framebuffer_capture(void *dst, int width, int height);

#endif

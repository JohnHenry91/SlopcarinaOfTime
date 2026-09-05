#ifndef PSP_MESSAGE_ENTRIES_H
#define PSP_MESSAGE_ENTRIES_H

#include "ultra64.h"

/**
 * Eine Nachricht des Spiels als Versatz/Laenge im jeweiligen
 * `*_message_data_static`-Segment der .z64.
 *
 * Auf dem N64 steht dieselbe Auskunft als Zeigerdifferenz zwischen zwei
 * Eintraegen von `sNesMessageEntryTable` -- eine Tabelle, die der Linker aus
 * einem eigenen Segment fuellt. Hier wird sie beim Bauen aus dem
 * `code`-Segment des Baseroms gelesen (psp/tools/gen_message_entries.py), weil
 * es kein Linkerskript gibt, das die Reihenfolge der 2117 Textblöcke
 * garantieren wuerde, und weil der Text so in der .z64 bleibt statt ins EBOOT
 * zu wandern.
 *
 * `typePos` ist das gepackte Feld aus dem Original: obere 4 Bit Textbox-Typ,
 * untere 4 Bit Position. Es landet unveraendert in `font->charTexBuf[0]`.
 */
typedef struct PspMessageEntry {
    /* 0x00 */ u16 textId;
    /* 0x02 */ u8 typePos;
    /* 0x04 */ u32 offset; // Versatz im Segment
    /* 0x08 */ u32 length;
} PspMessageEntry; // size = 0xC

extern const PspMessageEntry gPspMessageEntries_nes[];
extern const u32 gPspMessageEntryCount_nes;
extern const PspMessageEntry gPspMessageEntries_ger[];
extern const u32 gPspMessageEntryCount_ger;
extern const PspMessageEntry gPspMessageEntries_fra[];
extern const u32 gPspMessageEntryCount_fra;
extern const PspMessageEntry gPspMessageEntries_staff[];
extern const u32 gPspMessageEntryCount_staff;

const PspMessageEntry* PspMessage_Find(const PspMessageEntry* entries, u32 count, u16 textId);

#endif

/**
 * Nachschlagen in den generierten Nachrichtentabellen
 * (psp/build/psp_message_entries_gen.c).
 *
 * Die Tabellen sind nach textId sortiert und dublettenfrei -- der Generator
 * prueft beides, und die Reihenfolge stammt ohnehin aus dem `code`-Segment des
 * Baseroms. Deshalb binaere statt linearer Suche wie im Original: die
 * englische Tabelle hat 2116 Eintraege, und Message_StartTextbox sucht bei
 * jeder Textbox.
 */
#include "psp_message_entries.h"
#include "printf.h"

const PspMessageEntry* PspMessage_Find(const PspMessageEntry* entries, u32 count, u16 textId) {
    s32 lo = 0;
    s32 hi = (s32)count - 1;

    while (lo <= hi) {
        s32 mid = (lo + hi) / 2;

        if (entries[mid].textId == textId) {
            return &entries[mid];
        }
        if (entries[mid].textId < textId) {
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }

    return NULL;
}

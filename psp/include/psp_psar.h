#ifndef PSP_PSAR_H
#define PSP_PSAR_H

#include <stddef.h>
#include <stdint.h>

/* Alle Assets in EINER Datei: der DATA.PSAR-Sektion unserer eigenen EBOOT.
 *
 * Eine PBP ist ein Container mit acht Sektionen. DATA.PSP -- das Programm --
 * wird beim Start VOLLSTAENDIG in den Arbeitsspeicher geladen; DATA.PSAR wird
 * gar nicht geladen, sie liegt nur in der Datei. Genau deshalb tragen PS1-
 * Spiele dort ihr komplettes Disc-Abbild, und genau deshalb passen dort
 * unsere 88 MB Assets hinein, die im Programm niemals Platz haetten.
 *
 * Gebaut von psp/tools/pack_psar.py, das den Kopf und die Stichproben nach
 * dem Schreiben zurueckliest und den Bau abbricht, wenn etwas nicht stimmt.
 *
 * KANAELE: die Datei wird mehrfach geoeffnet, einmal je Kanal. Das ist kein
 * Luxus, sondern der Ersatz fuer eine Sperre. Ein Lesevorgang ist hier
 * sceIoLseek gefolgt von sceIoRead, also zwei Schritte -- greifen zwei
 * Threads auf denselben Deskriptor zu, liest einer an der Stelle des anderen.
 * Der Audio-Thread liest mehrmals pro Frame Sample-Fenster, waehrend der
 * Hauptthread ganze Szenen laedt; ein gemeinsames Schloss haette den
 * Audio-Thread hinter einem megabyte-grossen Szenenlesevorgang warten lassen.
 * Getrennte Deskriptoren kosten nichts und koennen nicht kollidieren. */
typedef enum {
    PSP_PSAR_CH_MAIN = 0,  /* Hauptthread: ganze Blobs, Szenenladen  */
    PSP_PSAR_CH_AUDIO,     /* Audio-Thread: Sample-/Sequenzfenster   */
    PSP_PSAR_CH_ROM,       /* roher .z64-Zugriff, ERSTER Thread       */
    PSP_PSAR_CH_ROM_ALT,   /* roher .z64-Zugriff, ZWEITER Thread      */
    PSP_PSAR_CH_COUNT
} PspPsarChannel;

/* WARUM ES ZWEI ROH-KANAELE GIBT (2026-09-07).
 *
 * PspRom_Read wird von ZWEI Threads aufgerufen: vom DmaMgr (z_std_dma.c) und
 * vom Audio-Thread ueber osPiStartDma (os_pi.c), wenn ein Audio-Lesevorgang
 * keinen Audio-Blob trifft und auf die rohe .z64 durchfaellt. Beide benutzten
 * denselben Deskriptor, und ein Lesevorgang ist hier lseek PLUS read -- genau
 * die Verschraenkung, vor der der Absatz oben warnt.
 *
 * Folgenlos war das, solange roh nur beim Szenenladen gelesen wurde. Seit
 * link_animetion nicht mehr mitgelinkt ist (3d9f95b20) liest der DmaMgr JEDEN
 * FRAME Links Animationsbild roh aus dem ROM -- der mit Abstand haeufigste
 * Rohzugriff im Spiel. Trifft ihn eine Audio-Durchfall-Leseoperation, bekommt
 * Link Sample-Bytes als Gelenkwinkel: das Modell wird zusammengeknuellt und die
 * Wurzel-Translation wirft ihn quer durchs Bild -- beide Haelften des
 * beobachteten Fehlers auf einmal, unregelmaessig, und NUR bei Link, weil
 * niemand sonst pro Frame roh liest.
 *
 * Ein gemeinsames Schloss waere die falsche Antwort: es liesse den Audio-Thread
 * hinter einem megabyte-grossen Szenenlesevorgang warten. Ein Deskriptor je
 * Thread kostet nichts und kann nicht kollidieren -- dieselbe Begruendung, aus
 * der es CH_MAIN und CH_AUDIO schon gibt. */

/* Einmal beim Start, mit dem VOLLEN argv[0] (nicht nur dem Verzeichnis). */
void PspPsar_Init(const char* ebootPath);

/* 1 = Archiv gefunden und Inhaltsverzeichnis gelesen. */
int PspPsar_Available(void);

/* Groesse eines Eintrags, 0 wenn unbekannt. */
uint32_t PspPsar_EntrySize(const char* name);

/* Liest `size` Byte ab `offset` INNERHALB des Eintrags.
 * Rueckgabe: gelesene Byte, 0 bei unbekanntem Namen oder Fehler.
 * Liest nie ueber das Ende des Eintrags hinaus -- ein Aufrufer, der ein
 * Fenster ueber das Ende hinaus anfordert (Audio tut das regelmaessig, siehe
 * PspBlob_Read), bekommt weniger zurueck und muss den Rest selbst nullen. */
uint32_t PspPsar_ReadAt(PspPsarChannel ch, const char* name, uint32_t offset, void* dst, uint32_t size);

/* Nach dem Aufwachen aus dem Standby sind alle Deskriptoren tot. */
void PspPsar_NotifyResume(void);

#endif /* PSP_PSAR_H */

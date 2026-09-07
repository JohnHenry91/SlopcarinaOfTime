/**
 * @file TwoHeadGfxArena.c
 *
 * This file implements a particular use of the double-ended stack allocator from TwoHeadArena.c for graphics data.
 *
 * Display list commands are allocated from the head while other graphics data such as matrices and vertices are
 * allocated from the tail end.
 *
 * @see TwoHeadArena.c
 */
#include "thga.h"

void THGA_Init(TwoHeadGfxArena* thga, void* start, size_t size) {
    THA_Init(&thga->tha, start, size);
}

void THGA_Destroy(TwoHeadGfxArena* thga) {
    THA_Destroy(&thga->tha);
}

u32 THGA_IsCrash(TwoHeadGfxArena* thga) {
    return THA_IsCrash(&thga->tha);
}

void THGA_Reset(TwoHeadGfxArena* thga) {
    THA_Reset(&thga->tha);
}

s32 THGA_GetRemaining(TwoHeadGfxArena* thga) {
    return THA_GetRemaining(&thga->tha);
}

Gfx* THGA_GetHead(TwoHeadGfxArena* thga) {
    return THA_GetHead(&thga->tha);
}

void THGA_SetHead(TwoHeadGfxArena* thga, Gfx* newHead) {
    THA_SetHead(&thga->tha, newHead);
}

void* THGA_GetTail(TwoHeadGfxArena* thga) {
    return THA_GetTail(&thga->tha);
}

/**
 * Allocates a display list of `num` Gfx commands to the head of the Two Head Gfx Arena.
 */
Gfx* THGA_AllocDisplayList(TwoHeadGfxArena* thga, size_t num) {
    return THA_AllocHead(&thga->tha, num * sizeof(Gfx));
}

/**
 * Allocates a single Gfx command to the head of the Two Head Gfx Arena.
 */
Gfx* THGA_AllocGfx(TwoHeadGfxArena* thga) {
    return THGA_AllocDisplayList(thga, 1);
}

/**
 * Identical to `THGA_AllocGfx`
 *
 * @see THGA_AllocGfx
 */
Gfx* THGA_AllocGfx2(TwoHeadGfxArena* thga) {
    return THGA_AllocGfx(thga);
}

/**
 * Allocates to the end of the Two Head Gfx Arena. Intended for data complementary to the display lists such as
 * matrices and vertices that are only needed for a single graphics task.
 */
#if TARGET_PSP
/* Die Sonde gehoert HIER ans Blatt, nicht an die Aufrufer.
 *
 * Zwei Versuche davor sassen an Graph_Alloc und am GRAPH_ALLOC-Makro, und
 * BEIDE zaehlten null, waehrend gPspPoolOpaTailUsed gleichzeitig 15-27 KB
 * belegten Schwanz meldete. Genau dieser Widerspruch ist der Grund, warum
 * das hier steht: eine der beiden Messungen luegt, und solange die Sonde an
 * einem der moeglichen Wege sitzt statt an dem einen, durch den alle muessen,
 * ist nicht zu entscheiden welche. THGA_AllocTail ist dieser eine Weg --
 * dieselbe Ueberlegung wie bei PspRom_Read, wo der Wächter deshalb am Blatt
 * sitzt und nicht bei DmaMgr.
 *
 * Bleibt der Zaehler auch hier null, ist nicht die Allokation schuld, sondern
 * der Tail-Zeiger wird von etwas ANDEREM verschoben -- dann ist die
 * Schlussfolgerung "der Pool laeuft ueber" falsch und muss zurueckgenommen
 * werden. */
u32 gPspThgaTailCalls;
u32 gPspThgaTailBytes;
u32 gPspThgaTailBiggest;
u32 gPspThgaTailBiggestRa;
u32 gPspThgaTailCallsMax;
u32 gPspThgaTailBytesMax;
u32 gPspThgaTailBiggestRaMax;
#endif

__attribute__((noinline)) void* THGA_AllocTail(TwoHeadGfxArena* thga, size_t size) {
#if TARGET_PSP
    ++gPspThgaTailCalls;
    gPspThgaTailBytes += (u32)size;
    if ((u32)size > gPspThgaTailBiggest) {
        gPspThgaTailBiggest = (u32)size;
        gPspThgaTailBiggestRa = (u32)(uintptr_t)__builtin_return_address(0);
    }
    if (gPspThgaTailCalls > gPspThgaTailCallsMax) {
        gPspThgaTailCallsMax = gPspThgaTailCalls;
    }
    if (gPspThgaTailBytes > gPspThgaTailBytesMax) {
        gPspThgaTailBytesMax = gPspThgaTailBytes;
        gPspThgaTailBiggestRaMax = gPspThgaTailBiggestRa;
    }
#endif
    return THA_AllocTail(&thga->tha, size);
}

/**
 * Allocates `num` matrices to the tail end of the Two Head Gfx Arena.
 */
Mtx* THGA_AllocMtxArray(TwoHeadGfxArena* thga, size_t num) {
    return THGA_AllocTail(thga, num * sizeof(Mtx));
}

/**
 * Allocates a matrix to the tail end of the Two Head Gfx Arena.
 */
Mtx* THGA_AllocMtx(TwoHeadGfxArena* thga) {
    return THGA_AllocTail(thga, sizeof(Mtx));
}

/**
 * Allocates `num` vertices to the tail end of the Two Head Gfx Arena.
 */
Vtx* THGA_AllocVtxArray(TwoHeadGfxArena* thga, size_t num) {
    return THGA_AllocTail(thga, num * sizeof(Vtx));
}

/**
 * Allocates a vertex to the tail end of the Two Head Gfx Arena.
 */
Vtx* THGA_AllocVtx(TwoHeadGfxArena* thga) {
    return THGA_AllocTail(thga, sizeof(Vtx));
}

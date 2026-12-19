// SPDX-License-Identifier: BSD-2-Clause-Patent
#ifndef PLR_GPI_SERVICE_H
#define PLR_GPI_SERVICE_H

/* A single owner supplies already configured, dedicated QUP1 GPII0 rings.
 * All callbacks are bounded. They return 0 for success, including check(). */
typedef __UINT32_TYPE__ PlrGpiU32;
typedef __UINT64_TYPE__ PlrGpiU64;

enum PlrGpiQueue { PLR_GPI_TX = 0, PLR_GPI_RX = 1, PLR_GPI_EVENTS = 2 };
enum PlrGpiState {
    PLR_GPI_NEW, PLR_GPI_BUSY, PLR_GPI_READY, PLR_GPI_DRAINED, PLR_GPI_HELD
};
enum PlrGpiError {
    PLR_GPI_OK = 0, PLR_GPI_ARG = -1, PLR_GPI_UNAVAILABLE = -2,
    PLR_GPI_REVOKED = -3, PLR_GPI_IO = -4, PLR_GPI_POINTER = -5,
    PLR_GPI_STALE = -6, PLR_GPI_FORMAT = -7, PLR_GPI_EVENT = -8,
    PLR_GPI_LENGTH = -9, PLR_GPI_TIMEOUT = -10, PLR_GPI_STOP = -11
};
typedef struct PlrGpiMemory {
    PlrGpiU64 iova;
    PlrGpiU32 bytes;
} PlrGpiMemory;
typedef struct PlrGpiRing {
    volatile PlrGpiU32 *words;
    PlrGpiMemory map;
} PlrGpiRing;
typedef struct PlrGpiSnapshot {
    PlrGpiU64 rp[3]; /* Hardware TX, RX, event read pointers. */
} PlrGpiSnapshot;
typedef struct PlrGpiOps {
    int (*check)(void *owner); /* Same exclusive owner and live mapping. */
    int (*sample)(void *owner, PlrGpiSnapshot *snapshot); /* Includes error check. */
    int (*sync)(void *owner, unsigned ring, unsigned slot); /* One 16-byte slot. */
    int (*doorbell)(void *owner, unsigned ring, PlrGpiU32 low, PlrGpiU32 high);
    int (*clearIeob)(void *owner);
    int (*pause)(void *owner); /* Delay a poll or fail on deadline. */
    int (*stop)(void *owner); /* 0 only after both channels and event DMA are idle. */
} PlrGpiOps;
typedef struct PlrGpiConfig {
    void *owner;
    PlrGpiOps ops;
    PlrGpiRing ring[3];
    PlrGpiMemory buffer[2]; /* Dedicated TX, RX payload IOVAs. */
    PlrGpiU32 config0[3]; /* Expected SPI CONFIG0 words 0..2. */
    unsigned chipSelect;
    unsigned pollLimit;
} PlrGpiConfig;
typedef struct PlrGpiService {
    PlrGpiConfig cfg;
    unsigned state;
    unsigned next[3]; /* Channel producer and event consumer indices. */
    unsigned done; /* Bit 0 TX, bit 1 RX. */
    unsigned lastType, lastChannel, lastCode, lastStatus, lastLength;
    int fault; /* Initial error, preserved even if stopping fails. */
} PlrGpiService;

#ifdef __cplusplus
extern "C" {
#endif
int plr_gpi_valid(const PlrGpiConfig *config);
/* Use a distinct zero-initialized service per fresh hardware allocation. */
int plr_gpi_open(PlrGpiService *s, const PlrGpiConfig *config);
int plr_gpi_exchange(void *ctx, const PlrGpiU32 *txWords, unsigned txTreCount,
                     const PlrGpiU32 *rxWords, unsigned rxTreCount, unsigned bytes);
int plr_gpi_close(PlrGpiService *s);
unsigned plr_gpi_state(const PlrGpiService *s);
#ifdef __cplusplus
}
#endif
#endif

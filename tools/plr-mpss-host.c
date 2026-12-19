// SPDX-License-Identifier: BSD-2-Clause-Patent
// Local-only C11 OTA and transport compatibility checks. No kernel or device API.
// Invoked by check-plr-mpss.py, which supplies a validated board.h and OTA file.
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include "board.h"
#include "FatVolume.h"
#include "QcomMdt.h"
#include "Adsp/QcomGlink.h"
#include "Adsp/QcomSmp2p.h"
#include "QcomQrtr.h"
#include "coachz_bb_qmux.h"

#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "MPSS check line %d: %s\n", __LINE__, #cond); exit(1); } } while (0)

// Second copy of the public MDT parser from the PLR110 tree, namespaced at
// compile time. Nuwa also has a split reader, which this board tree lacks.
int ace_qcom_mdt_parse(QcomMdtImage *, uint64_t, QcomMdtRead, void *);
int ace_qcom_mdt_place(const QcomMdtImage *, unsigned, uint64_t, uint64_t, uint64_t *);
uint64_t ace_qcom_mdt_span(const QcomMdtImage *);

typedef struct {
    FatVolume *vol;
    FatFile files[QCOM_MDT_MAX_SEGMENTS];
    QcomMdtSplit table;
} Split;

static int disk_read(void *ctx, uint64_t off, void *dst, size_t len) {
    FILE *f = ctx;
    return fseek(f, (long)off, SEEK_SET) || fread(dst, 1, len, f) != len;
}

static int piece(void *ctx, unsigned idx, uint64_t off, void *dst, size_t len) {
    Split *s = ctx;
    CHECK(idx < s->table.count);
    return fat_read(s->vol, &s->files[idx], off, dst, len);
}

static int joined(void *ctx, uint64_t off, void *dst, size_t len) {
    Split *s = ctx;
    return qcom_mdt_split_read(&s->table, piece, s, off, dst, len);
}

static void firmware(FatVolume *v, const char *name, uint64_t base, uint64_t size) {
    char path[80];
    FatFile meta;
    Split s = {.vol = v};
    snprintf(path, sizeof path, "image/%s.mdt", name);
    CHECK(fat_open(v, path, &meta) == FatOk);
    uint8_t metadata[16384], rebuilt[16384];
    CHECK(meta.size <= sizeof metadata);
    CHECK(!fat_read(v, &meta, 0, metadata, meta.size));
    CHECK(!qcom_mdt_split(&s.table, metadata, meta.size));
    unsigned pieces = 0, zero = 0, loads = 0;
    uint64_t total = 0;
    for (unsigned i = 0; i < s.table.count; ++i) {
        if (!s.table.piece[i].size) continue;
        snprintf(path, sizeof path, "image/%s.b%02u", name, i);
        FatFile *part = &s.files[i];
        CHECK(fat_open(v, path, part) == FatOk);
        CHECK(!part->directory && part->size == s.table.piece[i].size);
        uint8_t byte;
        CHECK(!piece(&s, i, part->size - 1, &byte, 1)); // walk each FAT chain to its end
        total += part->size;
        ++pieces;
    }
    QcomMdtImage n, a;
    CHECK(!qcom_mdt_parse(&n, s.table.size, joined, &s));
    CHECK(!ace_qcom_mdt_parse(&a, s.table.size, joined, &s));
    CHECK(n.count == a.count && n.count == s.table.count);
    CHECK(n.min_address == a.min_address && n.max_address == a.max_address);
    CHECK(n.relocatable && a.relocatable);
    CHECK(qcom_mdt_metadata_size(&n) == meta.size);
    CHECK(!qcom_mdt_metadata(&n, joined, &s, rebuilt, sizeof rebuilt));
    CHECK(!memcmp(rebuilt, metadata, meta.size));
    CHECK(qcom_mdt_span(&n) <= size);
    for (unsigned i = 0; i < n.count; ++i) {
        if (!n.segment[i].load) continue;
        ++loads;
        if (!n.segment[i].file_size) ++zero;
        uint64_t off_n, off_a;
        CHECK(!qcom_mdt_place(&n, i, base, size, &off_n));
        CHECK(!ace_qcom_mdt_place(&a, i, base, size, &off_a));
        CHECK(off_n == off_a && off_n + n.segment[i].memory_size <= size);
        // A buffer one byte shorter than this segment's end must be rejected.
        CHECK(qcom_mdt_place(&n, i, base, off_n + n.segment[i].memory_size - 1,
                             &off_n) == QcomMdtOutside);
    }
    printf("\"%s\":{\"headers\":%u,\"pieces\":%u,\"file_bytes\":%llu,"
           "\"loadable\":%u,\"zero_fill_only\":%u,\"metadata_matches\":true,"
           "\"ace_span\":%llu,\"nuwa_page_span\":%llu,\"region_bytes\":%llu}",
           name, n.count, pieces, (unsigned long long)total, loads, zero,
           (unsigned long long)ace_qcom_mdt_span(&a), (unsigned long long)qcom_mdt_span(&n),
           (unsigned long long)size);
}

static void ota(const char *path) {
    FILE *f = fopen(path, "rb");
    CHECK(f && !fseek(f, 0, SEEK_END));
    CHECK(ftell(f) == MODEM_BYTES);
    FatVolume vol;
    CHECK(fat_mount(&vol, MODEM_BYTES, disk_read, f) == FatOk);
    FatFile gsi;
    CHECK(fat_open(&vol, "image/fw_ipa_gsi_5.5_p.elf", &gsi) == FatOk && gsi.size);
    printf(",\"stock_ota\":{\"fat_bits\":%u,\"sector_bytes\":%u,\"ipa_gsi_5_5_elf_bytes\":%u,",
           vol.fat32 ? 32 : 16, vol.sector_bytes, gsi.size);
    firmware(&vol, "modem", MODEM_BASE, MODEM_SIZE);
    printf(",");
    firmware(&vol, "modem_dtb", DTB_BASE, DTB_SIZE);
    printf(",");
    firmware(&vol, "ipa_fws", IPA_BASE, IPA_SIZE);
    printf("}");
    CHECK(!fclose(f));
}

// Both peers here are ordinary process memory. Never map MMIO or run modem code.
static void smp_model(void) {
    uint32_t tx[QCOM_SMP2P_ITEM_BYTES / 4], rx[QCOM_SMP2P_ITEM_BYTES / 4];
    QcomSmp2p ap, peer;
    qcom_smp2p_init_out(&ap, tx, LOCAL_PID, REMOTE_PID);
    qcom_smp2p_init_out(&peer, rx, REMOTE_PID, LOCAL_PID);
    ap.in = rx;
    CHECK(!qcom_smp2p_check_in(rx, LOCAL_PID, REMOTE_PID));
    CHECK(qcom_smp2p_check_in(rx, LOCAL_PID, 2) != 0); // ADSP must not match
    CHECK(qcom_smp2p_add_entry(&ap, "master-kernel") == 0);
    CHECK(qcom_smp2p_add_entry(&peer, "slave-kernel") == 0);
    CHECK(qcom_smp2p_update(&peer, 0, 1u << READY_BIT, 1u << READY_BIT));
    uint32_t state, changed;
    qcom_smp2p_service(&ap, "slave-kernel", &state, &changed);
    CHECK(state == (1u << READY_BIT) && changed == state && ap.negotiated);
    qcom_smp2p_service(&ap, "slave-kernel", &state, &changed);
    CHECK(!changed);
    CHECK(qcom_smp2p_update(&peer, 0, 1u << FATAL_BIT, 1u << FATAL_BIT));
    qcom_smp2p_service(&ap, "slave-kernel", &state, &changed);
    CHECK(changed == (1u << FATAL_BIT));
}

static void glink_model(void) {
    static uint8_t buf_a[FIFO_SIZE], buf_b[FIFO_SIZE], storage_a[INTENT_MAX], storage_b[INTENT_MAX];
    uint32_t head_a = 0, head_b = 0, tail_a = 0, tail_b = 0;
    QcomGlinkFifo a = {&head_a, &tail_a, buf_a, sizeof buf_a};
    QcomGlinkFifo b = {&head_b, &tail_b, buf_b, sizeof buf_b};
    QcomGlink left, right;
    qcom_glink_init(&left, a, b, NULL, NULL);
    qcom_glink_init(&right, b, a, NULL, NULL);
    const QcomGlinkClient client = {0};
    QcomGlinkChannel *l = qcom_glink_channel(&left, "IPCRTR", INTENT_MAX, 1, storage_a, &client, NULL, 1);
    QcomGlinkChannel *r = qcom_glink_channel(&right, "IPCRTR", INTENT_MAX, 1, storage_b, &client, NULL, 0);
    CHECK(l && r);
    for (unsigned i = 0; i < 16; ++i) {
        CHECK(qcom_glink_poll(&left) >= 0 && qcom_glink_poll(&right) >= 0);
    }
    CHECK(left.version_agreed && right.version_agreed && l->up && r->up);
    unsigned limit = FIFO_SIZE / 2 - 16;
    CHECK(limit < INTENT_MAX);
    CHECK(qcom_glink_send(&left, l, storage_a, limit + 1) == QcomGlinkTooBig);
    CHECK(qcom_glink_send(&left, l, storage_a, limit) == QcomGlinkOk);
    CHECK(qcom_glink_poll(&right) > 0 && right.rx_data == 1 && !right.dropped);
    printf("\"glink_single_chunk_limit\":%u,", limit);
}

static int count_only(void *ctx, const uint8_t *data, uint32_t len) {
    (void)data;
    *(uint32_t *)ctx = len;
    return 0;
}

static void qrtr_model(void) {
    QcomQrtr q;
    struct cbq_bridge bridge;
    uint32_t emitted = 0;
    cbq_init(&bridge);
    qcom_qrtr_init(&q, 5, count_only, &emitted);
    // Synthetic name service records only. The node ID is arbitrary, independent of SMEM PID.
    const uint32_t ctrl = QCOM_QRTR_PORT_CTRL;
    uint32_t packet[] = {1, 4, 7, ctrl, 0, 20, 5, ctrl, 4, 0, 1, 7, 0};
    for (unsigned i = 0; i < 32; ++i) {
        packet[9] = 0x40u + i;
        packet[12] = 0x100u + i;
        CHECK(!qcom_qrtr_receive(&q, (uint8_t *)packet, sizeof packet));
        CHECK(cbq_server_new(&bridge, packet[9], 1, 7, packet[12]));
    }
    // The 33rd service falls off the end of Nuwa's original 32-slot table.
    packet[9] = UIM_SERVICE;
    packet[12] = 0x200;
    CHECK(!qcom_qrtr_receive(&q, (uint8_t *)packet, sizeof packet));
    int retained = qcom_qrtr_find_remote(&q, UIM_SERVICE) >= 0;
    CHECK(retained == (QCOM_QRTR_MAX_REMOTE > 32));
    CHECK(cbq_server_new(&bridge, UIM_SERVICE, 1, 7, packet[12]));
    CHECK(cbq_server_find(&bridge, UIM_SERVICE) != NULL);
    packet[1] = packet[8] = QCOM_QRTR_BYE;
    CHECK(!qcom_qrtr_receive(&q, (uint8_t *)packet, sizeof packet) && !q.remote_count);
    packet[1] = packet[8] = QCOM_QRTR_NEW_SERVER;
    CHECK(!qcom_qrtr_receive(&q, (uint8_t *)packet, sizeof packet));
    CHECK(qcom_qrtr_find_remote(&q, UIM_SERVICE) == 0);
    packet[1] = packet[8] = QCOM_QRTR_DEL_SERVER;
    CHECK(!qcom_qrtr_receive(&q, (uint8_t *)packet, sizeof packet));
    CHECK(qcom_qrtr_find_remote(&q, UIM_SERVICE) == -1);
    uint8_t padding[481] = {0};
    unsigned bytes = QRTR_LIMIT - QCOM_QRTR_HEADER;
    CHECK(bytes < sizeof padding);
    CHECK(!qcom_qrtr_send_data(&q, 123, 7, 234, padding, bytes) && emitted == QRTR_LIMIT);
    CHECK(qcom_qrtr_send_data(&q, 123, 7, 234, padding, bytes + 1) != 0);
    // Error-only QMI fixture with no card data. A decoded frame need not be a successful operation.
    const uint8_t failure[] = {2, 1, 0, UIM_STATUS, 0, 7, 0, 2, 4, 0, 1, 0, 1, 0};
    QcomQmiMessage msg;
    CHECK(qcom_qmi_parse(failure, sizeof failure - 1, &msg) != 0);
    CHECK(!qcom_qmi_parse(failure, sizeof failure, &msg) && msg.message == UIM_STATUS);
    uint32_t size = 0;
    const uint8_t *result = qcom_qmi_tlv(&msg, 2, &size);
    CHECK(result && size == 4 && result[0] != 0 && !qcom_qmi_tlv(&msg, 0x10, &size));
    printf("\"qrtr_slots\":%u,\"coachz_qmux_slots\":%u,\"qrtr_payload_limit\":%u,"
           "\"uim_as_33rd_service_retained\":%s,\"uim_failure_frame_checked\":true",
           QCOM_QRTR_MAX_REMOTE, CBQ_MAX_SERVERS, bytes, retained ? "true" : "false");
}

int main(int argc, char **argv) {
    CHECK(argc == 1 || argc == 2);
    CHECK(*(const uint8_t *)&(uint32_t){1} == 1); // QRTR fixtures use little-endian words
    printf("{\"memory_only_models\":{");
    smp_model();
    glink_model();
    qrtr_model();
    printf("}");
    if (argc == 2) ota(argv[1]);
    puts("}");
    return 0;
}

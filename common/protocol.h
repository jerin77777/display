#ifndef WHDMI_PROTOCOL_H
#define WHDMI_PROTOCOL_H

#include <stdint.h>
#include <stddef.h>
#include <arpa/inet.h>

#define WHDMI_MAGIC        0x5748u  /* "WH" */
#define WHDMI_DEFAULT_PORT 5004
#define WHDMI_MAX_PAYLOAD  1380u    /* Safe under 1500B MTU (no IP fragmentation) */
#define WHDMI_MAX_CHUNKS   1024u    /* Max ~1.4 MB per compressed frame */
#define WHDMI_FLAG_KEY     (1u << 0)
#define WHDMI_FLAG_HELLO   (1u << 1)
#define WHDMI_FLAG_TOUCH   (1u << 2)

#define WHDMI_TOUCH_UP     0u
#define WHDMI_TOUCH_DOWN   1u
#define WHDMI_TOUCH_MOVE   2u

/* 6-byte touch payload following whdmi_pkt_hdr_t when WHDMI_FLAG_TOUCH is set */
typedef struct __attribute__((packed)) {
    uint8_t  action;
    uint8_t  slot;
    uint16_t x; /* Normalized 0..65535 (network byte order) */
    uint16_t y; /* Normalized 0..65535 (network byte order) */
} whdmi_touch_evt_t;

/* 16-byte network header (all multi-byte fields in network byte order) */
typedef struct __attribute__((packed)) {
    uint16_t magic;
    uint16_t flags;
    uint32_t frame_id;
    uint16_t chunk_idx;
    uint16_t total_chunks;
    uint16_t payload_len;
    uint16_t reserved;
} whdmi_pkt_hdr_t;

static inline void whdmi_hdr_pack(whdmi_pkt_hdr_t *out,
                                  uint32_t frame_id,
                                  uint16_t chunk_idx,
                                  uint16_t total_chunks,
                                  uint16_t payload_len,
                                  uint16_t flags)
{
    out->magic        = htons(WHDMI_MAGIC);
    out->flags        = htons(flags);
    out->frame_id     = htonl(frame_id);
    out->chunk_idx    = htons(chunk_idx);
    out->total_chunks = htons(total_chunks);
    out->payload_len  = htons(payload_len);
    out->reserved     = 0;
}

static inline int whdmi_hdr_unpack(const whdmi_pkt_hdr_t *in,
                                   uint32_t *frame_id,
                                   uint16_t *chunk_idx,
                                   uint16_t *total_chunks,
                                   uint16_t *payload_len,
                                   uint16_t *flags)
{
    if (ntohs(in->magic) != WHDMI_MAGIC) {
        return -1;
    }
    *flags        = ntohs(in->flags);
    *frame_id     = ntohl(in->frame_id);
    *chunk_idx    = ntohs(in->chunk_idx);
    *total_chunks = ntohs(in->total_chunks);
    *payload_len  = ntohs(in->payload_len);

    if (*total_chunks == 0 || *total_chunks > WHDMI_MAX_CHUNKS ||
        *chunk_idx >= *total_chunks || *payload_len > WHDMI_MAX_PAYLOAD) {
        return -1;
    }
    return 0;
}

#endif /* WHDMI_PROTOCOL_H */

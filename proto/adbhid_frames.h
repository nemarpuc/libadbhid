// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/*
 * The frames the host library and the device agent exchange over the shell stream
 * (docs/PROTOCOL.md, "Frames"). This one header is compiled into both sides, so they
 * cannot disagree. Plain C11; every multi-byte value is little-endian and read and
 * written byte by byte, so nothing depends on alignment or host byte order.
 */
#ifndef ADBHID_FRAMES_H
#define ADBHID_FRAMES_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ADBHID_FRAME_VERSION 1U

/* A frame is: length u16 | type u8 | node u8 | payload. The length counts everything after
 * itself (type, node and payload). */
#define ADBHID_FRAME_HEADER_BYTES 4U
#define ADBHID_FRAME_LENGTH_FIELD_BYTES 2U
#define ADBHID_FRAME_MAX_DATA 4096U /* a report, a descriptor, or a feature answer */
#define ADBHID_FRAME_MAX_LENGTH 8192U
#define ADBHID_AGENT_MAX_NODES 64U

#define ADBHID_NAME_BYTES 128U /* struct uhid_create2_req name */
#define ADBHID_PHYS_BYTES 64U
#define ADBHID_UNIQ_BYTES 64U

enum adbhid_frame_type {
    ADBHID_FRAME_HELLO = 1,   /* agent to host, first frame */
    ADBHID_FRAME_CREATE = 2,  /* host to agent */
    ADBHID_FRAME_FEATURE = 3, /* host to agent, before CREATE */
    ADBHID_FRAME_INPUT = 4,   /* host to agent, no reply */
    ADBHID_FRAME_DESTROY = 5, /* host to agent */
    ADBHID_FRAME_STATUS = 6,  /* agent to host, the answer to CREATE or DESTROY */
    ADBHID_FRAME_OUTPUT = 7,  /* agent to host, an event of the uhid device */
    ADBHID_FRAME_ERROR = 8    /* agent to host, a write to the uhid device failed */
};

enum adbhid_frame_output_kind {
    ADBHID_FRAME_OUT_REPORT = 0, /* UHID_OUTPUT: LEDs, rumble */
    ADBHID_FRAME_OUT_SET_REPORT = 1,
    ADBHID_FRAME_OUT_OPEN = 2, /* a reader opened the input device */
    ADBHID_FRAME_OUT_CLOSE = 3 /* the last reader closed it */
};

/* One parsed frame; data points into the caller's buffer. */
typedef struct adbhid_frame {
    uint8_t type;
    uint8_t node;
    const uint8_t* data;
    size_t data_length;
} adbhid_frame;

typedef enum adbhid_frame_status {
    ADBHID_FRAME_COMPLETE = 0,
    ADBHID_FRAME_INCOMPLETE = 1, /* more bytes are needed */
    ADBHID_FRAME_INVALID = 2     /* the length is out of range: the stream is lost */
} adbhid_frame_status;

static inline void adbhid_put_u16(uint8_t* out, uint16_t value) {
    out[0] = (uint8_t)(value & 0xFFU);
    out[1] = (uint8_t)(value >> 8);
}

static inline void adbhid_put_u32(uint8_t* out, uint32_t value) {
    out[0] = (uint8_t)(value & 0xFFU);
    out[1] = (uint8_t)((value >> 8) & 0xFFU);
    out[2] = (uint8_t)((value >> 16) & 0xFFU);
    out[3] = (uint8_t)((value >> 24) & 0xFFU);
}

static inline uint16_t adbhid_get_u16(const uint8_t* in) {
    return (uint16_t)((uint16_t)in[0] | (uint16_t)((uint16_t)in[1] << 8));
}

static inline uint32_t adbhid_get_u32(const uint8_t* in) {
    return (uint32_t)in[0] | ((uint32_t)in[1] << 8) | ((uint32_t)in[2] << 16) |
           ((uint32_t)in[3] << 24);
}

/* Writes the 4-byte header for a frame with data_length bytes of payload. Returns the
 * number of header bytes (always 4), or 0 when the frame would exceed the limits. */
static inline size_t adbhid_frame_write_header(uint8_t* out, uint8_t type, uint8_t node,
                                               size_t data_length) {
    if (data_length > ADBHID_FRAME_MAX_DATA + 64U) {
        return 0U;
    }
    adbhid_put_u16(out, (uint16_t)(data_length + 2U));
    out[2] = type;
    out[3] = node;
    return ADBHID_FRAME_HEADER_BYTES;
}

/* Splits the first frame off buffer[0..length). On COMPLETE, *consumed is the number of
 * bytes the frame occupies. The length field is checked before anything is trusted. */
static inline adbhid_frame_status adbhid_frame_split(const uint8_t* buffer, size_t length,
                                                     adbhid_frame* frame, size_t* consumed) {
    if (length < ADBHID_FRAME_LENGTH_FIELD_BYTES) {
        return ADBHID_FRAME_INCOMPLETE;
    }
    const size_t counted = adbhid_get_u16(buffer);
    if (counted < 2U || counted > ADBHID_FRAME_MAX_LENGTH) {
        return ADBHID_FRAME_INVALID;
    }
    const size_t total = ADBHID_FRAME_LENGTH_FIELD_BYTES + counted;
    if (length < total) {
        return ADBHID_FRAME_INCOMPLETE;
    }
    frame->type = buffer[2];
    frame->node = buffer[3];
    frame->data = buffer + ADBHID_FRAME_HEADER_BYTES;
    frame->data_length = counted - 2U;
    *consumed = total;
    return ADBHID_FRAME_COMPLETE;
}

/* Payload layouts (offsets into adbhid_frame.data), little-endian:
 *
 * HELLO   (agent to host):  version u8 | sdk u8 | max_nodes u8 | reserved u8 | uid u32 | uhid_errno
 * u32 CREATE  (host to agent):  bus u16 | reserved u16 | vendor u32 | product u32 | version u32 |
 *                           country u32 | name[128] | phys[64] | uniq[64] | descriptor_length u16 |
 *                           descriptor[descriptor_length]
 * FEATURE (host to agent):  report_id u8 | reserved u8 | length u16 | bytes[length]
 * INPUT   (host to agent):  the report, its first byte being the Report ID when there is one
 * DESTROY (host to agent):  empty
 * STATUS  (agent to host):  request_type u8 | reserved u8 | reserved u16 | errno u32
 * OUTPUT  (agent to host):  kind u8 | report_type u8 (uhid.h: 0 Feature, 1 Output, 2 Input) |
 *                           report_id u8 | reserved u8 | bytes. For an Output report report_id is
 *                           the first byte, which is an ID only when the descriptor has Report IDs;
 *                           the host decides.
 * ERROR   (agent to host):  request_type u8 | reserved u8 | reserved u16 | errno u32
 */
#define ADBHID_HELLO_BYTES 12U
#define ADBHID_CREATE_FIXED_BYTES                                                                  \
    (20U + ADBHID_NAME_BYTES + ADBHID_PHYS_BYTES + ADBHID_UNIQ_BYTES + 2U)
#define ADBHID_FEATURE_FIXED_BYTES 4U
#define ADBHID_STATUS_BYTES 8U
#define ADBHID_OUTPUT_FIXED_BYTES 4U
#define ADBHID_ERROR_BYTES 8U

#ifdef __cplusplus
}
#endif

#endif /* ADBHID_FRAMES_H */

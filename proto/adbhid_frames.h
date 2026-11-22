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

#define ADBHID_FRAME_VERSION 2U

/* A frame is: length u16 | type u8 | node u8 | payload. The length counts everything after
 * itself (type, node and payload). */
#define ADBHID_FRAME_HEADER_BYTES 4U
#define ADBHID_FRAME_LENGTH_FIELD_BYTES 2U
#define ADBHID_FRAME_MAX_DATA 4096U /* a report, a descriptor, or the bytes of a rule or reply */
#define ADBHID_FRAME_MAX_LENGTH 8192U
#define ADBHID_AGENT_MAX_NODES 64U

#define ADBHID_NAME_BYTES 128U /* struct uhid_create2_req name */
#define ADBHID_PHYS_BYTES 64U
#define ADBHID_UNIQ_BYTES 64U

enum adbhid_frame_type {
    ADBHID_FRAME_HELLO = 1,   /* agent to host, first frame */
    ADBHID_FRAME_CREATE = 2,  /* host to agent */
    ADBHID_FRAME_RULE = 3,    /* host to agent: one control rule, before or after CREATE */
    ADBHID_FRAME_INPUT = 4,   /* host to agent, no reply */
    ADBHID_FRAME_DESTROY = 5, /* host to agent */
    ADBHID_FRAME_STATUS = 6,  /* agent to host, the answer to CREATE or DESTROY */
    ADBHID_FRAME_OUTPUT = 7,  /* agent to host, an event of the uhid device */
    ADBHID_FRAME_ERROR = 8,   /* agent to host, a write to the uhid device failed */
    ADBHID_FRAME_REPLY = 9    /* host to agent: the answer to a held request, no reply */
};

/* What a rule matches: GET_REPORT (the phone reads a report) or SET_REPORT (it writes one). */
enum adbhid_frame_direction { ADBHID_FRAME_DIR_GET = 0, ADBHID_FRAME_DIR_SET = 1 };

/* What a rule does with the request it matches. ANSWER is for GET_REPORT only and ACCEPT for
 * SET_REPORT only; the host library checks that, the agent only trusts it. */
enum adbhid_frame_rule_action {
    ADBHID_FRAME_RULE_ANSWER = 1, /* reply with the rule's bytes */
    ADBHID_FRAME_RULE_ACCEPT = 2, /* reply success, tell the host the data (kind SET_REPORT) */
    ADBHID_FRAME_RULE_ASK = 3,    /* hold the request and ask the host (a token in the event) */
    ADBHID_FRAME_RULE_STALL = 4   /* reply with an error */
};

/* What an ASK does when the host did not reply in time, and what a REPLY can say. */
enum adbhid_frame_late_action { ADBHID_FRAME_LATE_STALL = 1, ADBHID_FRAME_LATE_DROP = 2 };
enum adbhid_frame_reply_action {
    ADBHID_FRAME_REPLY_ANSWER = 1, /* GET_REPORT: the bytes; SET_REPORT: success */
    ADBHID_FRAME_REPLY_STALL = 2,
    ADBHID_FRAME_REPLY_DROP = 3 /* no reply: the kernel gives up by itself after 5 seconds */
};

enum adbhid_frame_output_kind {
    ADBHID_FRAME_OUT_REPORT = 0,     /* UHID_OUTPUT: LEDs, rumble */
    ADBHID_FRAME_OUT_SET_REPORT = 1, /* a SET_REPORT; token 0 when a rule accepted it, else held */
    ADBHID_FRAME_OUT_OPEN = 2,       /* a reader opened the input device */
    ADBHID_FRAME_OUT_CLOSE = 3,      /* the last reader closed it */
    ADBHID_FRAME_OUT_GET_REPORT = 4, /* a held GET_REPORT: the host replies with the token */
    ADBHID_FRAME_OUT_START = 5,      /* UHID_START: the device is bound to a driver */
    ADBHID_FRAME_OUT_STOP = 6        /* UHID_STOP */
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
 * RULE    (host to agent):  index u8 | direction u8 | report_type u8 (0 Feature, 1 Output,
 *                           2 Input, 255 any) | match_report_id u8 | report_id u8 | action u8 |
 *                           when_late u8 | reserved u8 | timeout_ms u16 | length u16 |
 * bytes[length] A rule is put at table index index (at most the number of rules held, so a rule is
 * appended or replaced); the first rule whose direction, type and Report ID match decides, and a
 * request no rule matches is answered with an error. The table holds 16 rules for each uhid device.
 * REPLY   (host to agent):  token u8 | action u8 | length u16 | bytes[length]
 * INPUT   (host to agent):  the report, its first byte being the Report ID when there is one
 * DESTROY (host to agent):  empty
 * STATUS  (agent to host):  request_type u8 | reserved u8 | reserved u16 | errno u32
 * OUTPUT  (agent to host):  kind u8 | report_type u8 (uhid.h: 0 Feature, 1 Output, 2 Input) |
 *                           report_id u8 | token u8 | bytes. For an Output report report_id is
 *                           the first byte, which is an ID only when the descriptor has Report IDs;
 *                           the host decides. token is nonzero for a held GET_REPORT or SET_REPORT
 *                           (REPLY answers it) and zero otherwise. START carries the uhid device
 *                           flags in report_type.
 * ERROR   (agent to host):  request_type u8 | reserved u8 | reserved u16 | errno u32
 */
#define ADBHID_HELLO_BYTES 12U
#define ADBHID_CREATE_FIXED_BYTES                                                                  \
    (20U + ADBHID_NAME_BYTES + ADBHID_PHYS_BYTES + ADBHID_UNIQ_BYTES + 2U)
#define ADBHID_RULE_FIXED_BYTES 12U
#define ADBHID_REPLY_FIXED_BYTES 4U
#define ADBHID_AGENT_MAX_RULES 16U
#define ADBHID_AGENT_MAX_HELD 16U /* requests held at once for each uhid device */
#define ADBHID_RULE_ANY_TYPE 255U
#define ADBHID_STATUS_BYTES 8U
#define ADBHID_OUTPUT_FIXED_BYTES 4U
#define ADBHID_ERROR_BYTES 8U

#ifdef __cplusplus
}
#endif

#endif /* ADBHID_FRAMES_H */

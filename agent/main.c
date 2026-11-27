// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/*
 * adbhid_agent: runs on the Android device, started by the host library over adb. It reads
 * frames from stdin (proto/adbhid_frames.h) and does one write() to /dev/uhid per report.
 * It does not look inside reports. The phone's GET_REPORT and SET_REPORT are decided by the
 * rules the host gave (ANSWER, ACCEPT, ASK, STALL); an ASK is held until the host replies or its
 * timeout passes. When stdin ends it destroys every device it made and exits; nothing stays
 * behind.
 *
 * Usage: adbhid_agent [--uhid PATH]   (PATH defaults to /dev/uhid; "unix:PATH" connects a
 *                                      SOCK_SEQPACKET socket instead, for tests only)
 */

#define _GNU_SOURCE
#include "../proto/adbhid_frames.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <linux/uhid.h>

#ifdef __ANDROID__
#include <sys/system_properties.h>
#define ADBHID_AGENT_HAS_PROPERTIES 1
#endif

#define STDIN_BUFFER_BYTES (4U * (ADBHID_FRAME_MAX_LENGTH + 2U))

struct rule {
    uint8_t direction; /* ADBHID_FRAME_DIR_* */
    uint8_t report_type;
    uint8_t match_report_id;
    uint8_t report_id;
    uint8_t action;
    uint8_t when_late;
    uint16_t timeout_ms;
    uint16_t length;
    uint8_t* bytes;
};

/* A request the kernel is waiting on while the host decides. */
struct held {
    bool used;
    bool is_get;
    uint8_t token;
    uint8_t when_late;
    uint32_t uhid_id;
    int64_t deadline_ms;
};

struct node {
    int fd; /* -1 when the slot is free or only holds rules */
    bool created;
    uint8_t rule_count;
    uint8_t next_token;
    struct rule rules[ADBHID_AGENT_MAX_RULES];
    struct held held[ADBHID_AGENT_MAX_HELD];
};

static struct node g_nodes[ADBHID_AGENT_MAX_NODES];
static const char* g_uhid_path = "/dev/uhid";
static uint8_t g_stdin_buffer[STDIN_BUFFER_BYTES];
static size_t g_stdin_used;
/* One uhid event is built here; only the bytes a request needs are written. */
static struct uhid_event g_event;

static int64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static bool write_all(int fd, const uint8_t* data, size_t length) {
    while (length > 0U) {
        const ssize_t written = write(fd, data, length);
        if (written < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        data += (size_t)written;
        length -= (size_t)written;
    }
    return true;
}

/* One frame to the host: header and payload in one write so frames never interleave. */
static bool send_frame(uint8_t type, uint8_t node, const uint8_t* data, size_t length) {
    static uint8_t out[ADBHID_FRAME_HEADER_BYTES + ADBHID_FRAME_MAX_DATA + 64U];
    if (adbhid_frame_write_header(out, type, node, length) == 0U ||
        length > sizeof(out) - ADBHID_FRAME_HEADER_BYTES) {
        return false;
    }
    if (length > 0U) {
        memcpy(out + ADBHID_FRAME_HEADER_BYTES, data, length);
    }
    return write_all(STDOUT_FILENO, out, ADBHID_FRAME_HEADER_BYTES + length);
}

static bool send_status(uint8_t type, uint8_t request, uint8_t node, uint32_t error) {
    uint8_t body[ADBHID_STATUS_BYTES] = {0};
    body[0] = request;
    adbhid_put_u32(body + 4, error);
    return send_frame(type, node, body, sizeof(body));
}

static int open_uhid(void) {
    if (strncmp(g_uhid_path, "unix:", 5) == 0) {
        const int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
        if (fd < 0) {
            return -1;
        }
        struct sockaddr_un address;
        memset(&address, 0, sizeof(address));
        address.sun_family = AF_UNIX;
        if (strlen(g_uhid_path + 5) >= sizeof(address.sun_path)) {
            close(fd);
            errno = ENAMETOOLONG;
            return -1;
        }
        strcpy(address.sun_path, g_uhid_path + 5);
        if (connect(fd, (const struct sockaddr*)&address, sizeof(address)) != 0) {
            const int saved = errno;
            close(fd);
            errno = saved;
            return -1;
        }
        return fd;
    }
    return open(g_uhid_path, O_RDWR | O_CLOEXEC);
}

static void clear_rules(struct node* node) {
    for (uint8_t i = 0U; i < node->rule_count; ++i) {
        free(node->rules[i].bytes);
        node->rules[i].bytes = NULL;
    }
    node->rule_count = 0U;
    memset(node->held, 0, sizeof(node->held));
}

static void destroy_node(struct node* node) {
    if (node->fd >= 0) {
        if (node->created) {
            g_event.type = UHID_DESTROY;
            (void)!write(node->fd, &g_event, sizeof(g_event.type));
        }
        close(node->fd);
        node->fd = -1;
    }
    node->created = false;
    clear_rules(node);
}

static void handle_hello_probe(uint32_t* probe_errno) {
    const int fd = open_uhid();
    if (fd < 0) {
        *probe_errno = (uint32_t)errno;
        return;
    }
    close(fd);
    *probe_errno = 0U;
}

static void send_hello(void) {
    uint8_t body[ADBHID_HELLO_BYTES] = {0};
    uint32_t probe = 0U;
    handle_hello_probe(&probe);
    body[0] = (uint8_t)ADBHID_FRAME_VERSION;
    int sdk = 0;
#ifdef ADBHID_AGENT_HAS_PROPERTIES
    char value[PROP_VALUE_MAX] = {0};
    if (__system_property_get("ro.build.version.sdk", value) > 0) {
        sdk = atoi(value);
    }
#endif
    body[1] = (uint8_t)(sdk > 255 ? 255 : (sdk < 0 ? 0 : sdk));
    body[2] = (uint8_t)ADBHID_AGENT_MAX_NODES;
    adbhid_put_u32(body + 4, (uint32_t)getuid());
    adbhid_put_u32(body + 8, probe);
    (void)send_frame(ADBHID_FRAME_HELLO, 0U, body, sizeof(body));
}

static uint32_t handle_create(struct node* node, const adbhid_frame* frame) {
    if (node->created || node->fd >= 0 || frame->data_length < ADBHID_CREATE_FIXED_BYTES) {
        return (uint32_t)(node->created ? EEXIST : EPROTO);
    }
    const uint8_t* body = frame->data;
    const size_t descriptor_at = ADBHID_CREATE_FIXED_BYTES;
    const size_t descriptor_length = adbhid_get_u16(body + descriptor_at - 2U);
    if (descriptor_length > HID_MAX_DESCRIPTOR_SIZE ||
        frame->data_length != descriptor_at + descriptor_length) {
        return (uint32_t)EPROTO;
    }
    const int fd = open_uhid();
    if (fd < 0) {
        return (uint32_t)errno;
    }
    struct uhid_event* event = &g_event;
    memset(event, 0, offsetof(struct uhid_event, u.create2.rd_data));
    event->type = UHID_CREATE2;
    struct uhid_create2_req* create = &event->u.create2;
    create->bus = adbhid_get_u16(body);
    create->vendor = adbhid_get_u32(body + 4);
    create->product = adbhid_get_u32(body + 8);
    create->version = adbhid_get_u32(body + 12);
    create->country = adbhid_get_u32(body + 16);
    memcpy(create->name, body + 20, ADBHID_NAME_BYTES);
    memcpy(create->phys, body + 20 + ADBHID_NAME_BYTES, ADBHID_PHYS_BYTES);
    memcpy(create->uniq, body + 20 + ADBHID_NAME_BYTES + ADBHID_PHYS_BYTES, ADBHID_UNIQ_BYTES);
    create->name[ADBHID_NAME_BYTES - 1U] = 0;
    create->phys[ADBHID_PHYS_BYTES - 1U] = 0;
    create->uniq[ADBHID_UNIQ_BYTES - 1U] = 0;
    create->rd_size = (uint16_t)descriptor_length;
    memcpy(create->rd_data, body + descriptor_at, descriptor_length);
    const size_t event_bytes = offsetof(struct uhid_event, u.create2.rd_data) + descriptor_length;
    if (write(fd, event, event_bytes) != (ssize_t)event_bytes) {
        const int saved = errno;
        close(fd);
        return (uint32_t)(saved != 0 ? saved : EIO);
    }
    node->fd = fd;
    node->created = true;
    return 0U;
}

/* A rule may be put or replaced at any time, before or after CREATE. */
static uint32_t handle_rule(struct node* node, const adbhid_frame* frame) {
    if (frame->data_length < ADBHID_RULE_FIXED_BYTES) {
        return (uint32_t)EPROTO;
    }
    const uint8_t* body = frame->data;
    const uint16_t length = adbhid_get_u16(body + 10);
    if (frame->data_length != ADBHID_RULE_FIXED_BYTES + (size_t)length) {
        return (uint32_t)EPROTO;
    }
    const uint8_t index = body[0];
    if (index > node->rule_count || index >= ADBHID_AGENT_MAX_RULES) {
        return (uint32_t)(index > node->rule_count ? EINVAL : ENOSPC);
    }
    uint8_t* bytes = (uint8_t*)malloc(length == 0U ? 1U : length);
    if (bytes == NULL) {
        return (uint32_t)ENOMEM;
    }
    memcpy(bytes, body + ADBHID_RULE_FIXED_BYTES, length);
    struct rule* slot = &node->rules[index];
    if (index == node->rule_count) {
        ++node->rule_count;
    } else {
        free(slot->bytes);
    }
    slot->direction = body[1];
    slot->report_type = body[2];
    slot->match_report_id = body[3];
    slot->report_id = body[4];
    slot->action = body[5];
    slot->when_late = body[6];
    slot->timeout_ms = adbhid_get_u16(body + 8);
    slot->length = length;
    slot->bytes = bytes;
    return 0U;
}

/* The hot path: one write per report. */
static void handle_input(struct node* node, uint8_t index, const adbhid_frame* frame) {
    if (!node->created || frame->data_length == 0U || frame->data_length > UHID_DATA_MAX) {
        (void)send_status(ADBHID_FRAME_ERROR, ADBHID_FRAME_INPUT, index, (uint32_t)EINVAL);
        return;
    }
    g_event.type = UHID_INPUT2;
    g_event.u.input2.size = (uint16_t)frame->data_length;
    memcpy(g_event.u.input2.data, frame->data, frame->data_length);
    const size_t bytes = offsetof(struct uhid_event, u.input2.data) + frame->data_length;
    if (write(node->fd, &g_event, bytes) != (ssize_t)bytes) {
        (void)send_status(ADBHID_FRAME_ERROR, ADBHID_FRAME_INPUT, index,
                          (uint32_t)(errno != 0 ? errno : EIO));
    }
}

static void handle_reply(struct node* node, const adbhid_frame* frame);

static bool handle_frame(const adbhid_frame* frame) {
    if (frame->node >= ADBHID_AGENT_MAX_NODES) {
        return false; /* a node number outside the table: the stream is wrong */
    }
    struct node* node = &g_nodes[frame->node];
    switch (frame->type) {
    case ADBHID_FRAME_INPUT:
        handle_input(node, frame->node, frame);
        return true;
    case ADBHID_FRAME_CREATE:
        return send_status(ADBHID_FRAME_STATUS, ADBHID_FRAME_CREATE, frame->node,
                           handle_create(node, frame));
    case ADBHID_FRAME_RULE:
        return send_status(ADBHID_FRAME_STATUS, ADBHID_FRAME_RULE, frame->node,
                           handle_rule(node, frame));
    case ADBHID_FRAME_REPLY:
        handle_reply(node, frame);
        return true;
    case ADBHID_FRAME_DESTROY: {
        const uint32_t error = node->created ? 0U : (uint32_t)ENOENT;
        destroy_node(node);
        return send_status(ADBHID_FRAME_STATUS, ADBHID_FRAME_DESTROY, frame->node, error);
    }
    default:
        return false;
    }
}

static const struct rule* find_rule(const struct node* node, uint8_t direction, uint8_t type,
                                    uint8_t report_id) {
    for (uint8_t i = 0U; i < node->rule_count; ++i) {
        const struct rule* rule = &node->rules[i];
        if (rule->direction == direction &&
            (rule->report_type == ADBHID_RULE_ANY_TYPE || rule->report_type == type) &&
            (rule->match_report_id == 0U || rule->report_id == report_id)) {
            return rule;
        }
    }
    return NULL;
}

/* The kernel waits 5 seconds for each of these (UHID_GET_REPORT, UHID_SET_REPORT). */
static void reply_get(struct node* node, uint32_t id, bool ok, const uint8_t* data, size_t size) {
    struct uhid_event reply;
    memset(&reply, 0, sizeof(reply));
    reply.type = UHID_GET_REPORT_REPLY;
    reply.u.get_report_reply.id = id;
    if (!ok) {
        reply.u.get_report_reply.err = EIO;
    } else {
        if (size > UHID_DATA_MAX) {
            size = UHID_DATA_MAX;
        }
        reply.u.get_report_reply.size = (uint16_t)size;
        memcpy(reply.u.get_report_reply.data, data, size);
    }
    (void)!write(node->fd, &reply, sizeof(reply));
}

static void reply_set(struct node* node, uint32_t id, bool ok) {
    struct uhid_event reply;
    memset(&reply, 0, sizeof(reply));
    reply.type = UHID_SET_REPORT_REPLY;
    reply.u.set_report_reply.id = id;
    reply.u.set_report_reply.err = ok ? 0U : EIO;
    (void)!write(node->fd, &reply, sizeof(reply));
}

/* Holds a request until the host replies or the rule's timeout passes. Returns its token, or 0
 * when nothing could be held (the caller then stalls the request). */
static uint8_t hold_request(struct node* node, bool is_get, uint32_t uhid_id,
                            const struct rule* rule) {
    for (uint8_t i = 0U; i < ADBHID_AGENT_MAX_HELD; ++i) {
        struct held* slot = &node->held[i];
        if (slot->used) {
            continue;
        }
        uint8_t token = 0U;
        for (unsigned attempt = 0U; attempt < 255U && token == 0U; ++attempt) {
            node->next_token = (uint8_t)(node->next_token == 255U ? 1U : node->next_token + 1U);
            bool free_token = true;
            for (uint8_t j = 0U; j < ADBHID_AGENT_MAX_HELD; ++j) {
                free_token =
                    free_token && !(node->held[j].used && node->held[j].token == node->next_token);
            }
            token = free_token ? node->next_token : 0U;
        }
        if (token == 0U) {
            return 0U;
        }
        slot->used = true;
        slot->is_get = is_get;
        slot->token = token;
        slot->uhid_id = uhid_id;
        slot->when_late = rule->when_late;
        slot->deadline_ms = now_ms() + (int64_t)rule->timeout_ms;
        return token;
    }
    return 0U;
}

/* The GET_REPORT of the phone, decided by the first rule that matches. */
static void handle_get_report(uint8_t index, struct node* node, const struct uhid_event* event) {
    const uint8_t type = event->u.get_report.rtype;
    const uint8_t number = event->u.get_report.rnum;
    const uint32_t id = event->u.get_report.id;
    const struct rule* rule = find_rule(node, ADBHID_FRAME_DIR_GET, type, number);
    uint8_t token = 0U;
    if (rule != NULL && rule->action == ADBHID_FRAME_RULE_ANSWER) {
        reply_get(node, id, true, rule->bytes, rule->length);
        return;
    }
    if (rule != NULL && rule->action == ADBHID_FRAME_RULE_ASK) {
        token = hold_request(node, true, id, rule);
    }
    if (token == 0U) {
        reply_get(node, id, false, NULL, 0U);
        return;
    }
    const uint8_t body[ADBHID_OUTPUT_FIXED_BYTES] = {ADBHID_FRAME_OUT_GET_REPORT, type, number,
                                                     token};
    (void)send_frame(ADBHID_FRAME_OUTPUT, index, body, sizeof(body));
}

static void handle_set_report(uint8_t index, struct node* node, const struct uhid_event* event) {
    const uint8_t type = event->u.set_report.rtype;
    const uint8_t number = event->u.set_report.rnum;
    const uint32_t id = event->u.set_report.id;
    const size_t size =
        event->u.set_report.size > UHID_DATA_MAX ? UHID_DATA_MAX : event->u.set_report.size;
    const struct rule* rule = find_rule(node, ADBHID_FRAME_DIR_SET, type, number);
    uint8_t token = 0U;
    if (rule != NULL && rule->action == ADBHID_FRAME_RULE_ACCEPT) {
        reply_set(node, id, true);
    } else {
        if (rule != NULL && rule->action == ADBHID_FRAME_RULE_ASK) {
            token = hold_request(node, false, id, rule);
        }
        if (token == 0U) {
            reply_set(node, id, false);
            return; /* stalled: the host is not told of data it refused */
        }
    }
    uint8_t body[ADBHID_OUTPUT_FIXED_BYTES + UHID_DATA_MAX];
    body[0] = ADBHID_FRAME_OUT_SET_REPORT;
    body[1] = type;
    body[2] = number;
    body[3] = token;
    memcpy(body + ADBHID_OUTPUT_FIXED_BYTES, event->u.set_report.data, size);
    (void)send_frame(ADBHID_FRAME_OUTPUT, index, body, ADBHID_OUTPUT_FIXED_BYTES + size);
}

/* The host's answer to a held request. A token that is not held (late, or wrong) is ignored. */
static void handle_reply(struct node* node, const adbhid_frame* frame) {
    if (frame->data_length < ADBHID_REPLY_FIXED_BYTES) {
        return;
    }
    const uint8_t token = frame->data[0];
    const uint8_t action = frame->data[1];
    const size_t length = adbhid_get_u16(frame->data + 2);
    if (frame->data_length != ADBHID_REPLY_FIXED_BYTES + length || !node->created) {
        return;
    }
    for (uint8_t i = 0U; i < ADBHID_AGENT_MAX_HELD; ++i) {
        struct held* slot = &node->held[i];
        if (!slot->used || slot->token != token) {
            continue;
        }
        slot->used = false;
        const bool ok = action == ADBHID_FRAME_REPLY_ANSWER;
        if (action == ADBHID_FRAME_REPLY_DROP) {
            return;
        }
        if (slot->is_get) {
            reply_get(node, slot->uhid_id, ok, frame->data + ADBHID_REPLY_FIXED_BYTES, length);
        } else {
            reply_set(node, slot->uhid_id, ok);
        }
        return;
    }
}

/* The ASK requests whose time has passed get what their rule said to do when late. */
static void expire_held(struct node* node, int64_t now) {
    for (uint8_t i = 0U; i < ADBHID_AGENT_MAX_HELD; ++i) {
        struct held* slot = &node->held[i];
        if (slot->used && slot->deadline_ms <= now) {
            slot->used = false;
            if (slot->when_late == ADBHID_FRAME_LATE_DROP) {
                continue;
            }
            if (slot->is_get) {
                reply_get(node, slot->uhid_id, false, NULL, 0U);
            } else {
                reply_set(node, slot->uhid_id, false);
            }
        }
    }
}

/* Milliseconds until the first held request is late, or -1 when none is held. */
static int next_deadline_ms(int64_t now) {
    bool any = false;
    int64_t soonest = 0;
    for (size_t n = 0U; n < ADBHID_AGENT_MAX_NODES; ++n) {
        if (g_nodes[n].fd < 0) {
            continue;
        }
        for (uint8_t i = 0U; i < ADBHID_AGENT_MAX_HELD; ++i) {
            const struct held* slot = &g_nodes[n].held[i];
            if (slot->used && (!any || slot->deadline_ms < soonest)) {
                any = true;
                soonest = slot->deadline_ms;
            }
        }
    }
    if (!any) {
        return -1;
    }
    /* A deadline that has passed since the last expire_held() must not read as "none held". */
    return soonest <= now ? 0 : (int)(soonest - now);
}

/* Events of one uhid device: answered or forwarded. */
static void handle_uhid_event(uint8_t index, struct node* node) {
    struct uhid_event event;
    const ssize_t got = read(node->fd, &event, sizeof(event));
    if (got < (ssize_t)sizeof(event.type)) {
        if (got < 0 && (errno == EAGAIN || errno == EINTR)) {
            return;
        }
        (void)send_status(ADBHID_FRAME_ERROR, 0U, index, (uint32_t)(got < 0 ? errno : EPIPE));
        destroy_node(node);
        return;
    }
    uint8_t body[ADBHID_OUTPUT_FIXED_BYTES + UHID_DATA_MAX];
    switch (event.type) {
    case UHID_OUTPUT: {
        const size_t size =
            event.u.output.size > UHID_DATA_MAX ? UHID_DATA_MAX : event.u.output.size;
        body[0] = ADBHID_FRAME_OUT_REPORT;
        body[1] = event.u.output.rtype;
        body[2] = size > 0U ? event.u.output.data[0] : 0U;
        body[3] = 0U;
        memcpy(body + ADBHID_OUTPUT_FIXED_BYTES, event.u.output.data, size);
        (void)send_frame(ADBHID_FRAME_OUTPUT, index, body, ADBHID_OUTPUT_FIXED_BYTES + size);
        break;
    }
    case UHID_OPEN:
    case UHID_CLOSE:
    case UHID_START:
    case UHID_STOP:
        body[0] = event.type == UHID_OPEN    ? ADBHID_FRAME_OUT_OPEN
                  : event.type == UHID_CLOSE ? ADBHID_FRAME_OUT_CLOSE
                  : event.type == UHID_START ? ADBHID_FRAME_OUT_START
                                             : ADBHID_FRAME_OUT_STOP;
        body[1] = event.type == UHID_START ? (uint8_t)event.u.start.dev_flags : 0U;
        body[2] = body[3] = 0U;
        (void)send_frame(ADBHID_FRAME_OUTPUT, index, body, ADBHID_OUTPUT_FIXED_BYTES);
        break;
    case UHID_GET_REPORT:
        handle_get_report(index, node, &event);
        break;
    case UHID_SET_REPORT:
        handle_set_report(index, node, &event);
        break;
    default:
        break;
    }
}

static void shutdown_all(void) {
    for (size_t i = 0U; i < ADBHID_AGENT_MAX_NODES; ++i) {
        destroy_node(&g_nodes[i]);
    }
}

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--uhid") == 0 && i + 1 < argc) {
            g_uhid_path = argv[++i];
        } else {
            fprintf(stderr, "usage: adbhid_agent [--uhid PATH]\n");
            return 2;
        }
    }
    for (size_t i = 0U; i < ADBHID_AGENT_MAX_NODES; ++i) {
        g_nodes[i].fd = -1;
    }
    send_hello();

    struct pollfd fds[1U + ADBHID_AGENT_MAX_NODES];
    uint8_t owners[1U + ADBHID_AGENT_MAX_NODES];
    int status = 0;
    for (;;) {
        size_t count = 0U;
        fds[count].fd = STDIN_FILENO;
        fds[count].events = POLLIN;
        fds[count].revents = 0;
        owners[count++] = 0U;
        for (uint8_t i = 0U; i < ADBHID_AGENT_MAX_NODES; ++i) {
            if (g_nodes[i].fd >= 0) {
                fds[count].fd = g_nodes[i].fd;
                fds[count].events = POLLIN;
                fds[count].revents = 0;
                owners[count++] = i;
            }
        }
        if (poll(fds, (nfds_t)count, next_deadline_ms(now_ms())) < 0) {
            if (errno == EINTR) {
                continue;
            }
            status = 1;
            break;
        }
        for (size_t i = 1U; i < count; ++i) {
            if ((fds[i].revents & (POLLIN | POLLHUP | POLLERR)) != 0 &&
                g_nodes[owners[i]].fd >= 0) {
                handle_uhid_event(owners[i], &g_nodes[owners[i]]);
            }
        }
        const int64_t now = now_ms();
        for (size_t i = 0U; i < ADBHID_AGENT_MAX_NODES; ++i) {
            if (g_nodes[i].fd >= 0) {
                expire_held(&g_nodes[i], now);
            }
        }
        if ((fds[0].revents & (POLLIN | POLLHUP | POLLERR)) == 0) {
            continue;
        }
        const ssize_t got = read(STDIN_FILENO, g_stdin_buffer + g_stdin_used,
                                 sizeof(g_stdin_buffer) - g_stdin_used);
        if (got < 0) {
            if (errno == EINTR || errno == EAGAIN) {
                continue;
            }
            status = 1;
            break;
        }
        if (got == 0) {
            break; /* the host closed the stream: normal end */
        }
        g_stdin_used += (size_t)got;
        size_t offset = 0U;
        bool lost = false;
        for (;;) {
            adbhid_frame frame;
            size_t consumed = 0U;
            const adbhid_frame_status split = adbhid_frame_split(
                g_stdin_buffer + offset, g_stdin_used - offset, &frame, &consumed);
            if (split == ADBHID_FRAME_INCOMPLETE) {
                break;
            }
            if (split == ADBHID_FRAME_INVALID || !handle_frame(&frame)) {
                lost = true;
                break;
            }
            offset += consumed;
        }
        if (lost) {
            fprintf(stderr, "adbhid_agent: malformed frame, ending\n");
            status = 3;
            break;
        }
        if (offset > 0U) {
            memmove(g_stdin_buffer, g_stdin_buffer + offset, g_stdin_used - offset);
            g_stdin_used -= offset;
        }
    }
    shutdown_all();
    return status;
}

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/*
 * adbhid_agent: runs on the Android device, started by the host library over adb. It reads
 * frames from stdin (proto/adbhid_frames.h) and does one write() to /dev/uhid per report.
 * It does not look inside reports and does not time anything. When stdin ends it destroys
 * every device it made and exits; nothing stays behind.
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
#include <unistd.h>

#include <linux/uhid.h>

#ifdef __ANDROID__
#include <sys/system_properties.h>
#define ADBHID_AGENT_HAS_PROPERTIES 1
#endif

#define STDIN_BUFFER_BYTES (4U * (ADBHID_FRAME_MAX_LENGTH + 2U))
#define MAX_FEATURES 16U

struct feature {
    uint8_t report_id;
    uint16_t length;
    uint8_t* bytes;
};

struct node {
    int fd; /* -1 when the slot is free or only holds feature answers */
    bool created;
    uint8_t feature_count;
    struct feature features[MAX_FEATURES];
};

static struct node g_nodes[ADBHID_AGENT_MAX_NODES];
static const char* g_uhid_path = "/dev/uhid";
static uint8_t g_stdin_buffer[STDIN_BUFFER_BYTES];
static size_t g_stdin_used;
/* One uhid event is built here; only the bytes a request needs are written. */
static struct uhid_event g_event;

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

static void clear_features(struct node* node) {
    for (uint8_t i = 0U; i < node->feature_count; ++i) {
        free(node->features[i].bytes);
        node->features[i].bytes = NULL;
    }
    node->feature_count = 0U;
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
    clear_features(node);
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

/* The answers may be replaced at any time, before or after CREATE. */
static uint32_t handle_feature(struct node* node, const adbhid_frame* frame) {
    if (frame->data_length < ADBHID_FEATURE_FIXED_BYTES) {
        return (uint32_t)EPROTO;
    }
    const uint16_t length = adbhid_get_u16(frame->data + 2);
    if (frame->data_length != ADBHID_FEATURE_FIXED_BYTES + (size_t)length) {
        return (uint32_t)EPROTO;
    }
    const uint8_t report_id = frame->data[0];
    struct feature* slot = NULL;
    for (uint8_t i = 0U; i < node->feature_count; ++i) {
        if (node->features[i].report_id == report_id) {
            slot = &node->features[i];
            free(slot->bytes);
            slot->bytes = NULL;
        }
    }
    if (slot == NULL) {
        if (node->feature_count >= MAX_FEATURES) {
            return (uint32_t)ENOSPC;
        }
        slot = &node->features[node->feature_count++];
    }
    slot->report_id = report_id;
    slot->length = length;
    slot->bytes = (uint8_t*)malloc(length == 0U ? 1U : length);
    if (slot->bytes == NULL) {
        --node->feature_count;
        return (uint32_t)ENOMEM;
    }
    memcpy(slot->bytes, frame->data + ADBHID_FEATURE_FIXED_BYTES, length);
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
    case ADBHID_FRAME_FEATURE:
        return send_status(ADBHID_FRAME_STATUS, ADBHID_FRAME_FEATURE, frame->node,
                           handle_feature(node, frame));
    case ADBHID_FRAME_DESTROY: {
        const uint32_t error = node->created ? 0U : (uint32_t)ENOENT;
        destroy_node(node);
        return send_status(ADBHID_FRAME_STATUS, ADBHID_FRAME_DESTROY, frame->node, error);
    }
    default:
        return false;
    }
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
        body[0] = event.type == UHID_OPEN ? ADBHID_FRAME_OUT_OPEN : ADBHID_FRAME_OUT_CLOSE;
        body[1] = body[2] = body[3] = 0U;
        (void)send_frame(ADBHID_FRAME_OUTPUT, index, body, ADBHID_OUTPUT_FIXED_BYTES);
        break;
    case UHID_GET_REPORT: {
        struct uhid_event reply;
        memset(&reply, 0, sizeof(reply));
        reply.type = UHID_GET_REPORT_REPLY;
        reply.u.get_report_reply.id = event.u.get_report.id;
        reply.u.get_report_reply.err = ENOENT; /* no answer declared for this report */
        for (uint8_t i = 0U; i < node->feature_count; ++i) {
            if (node->features[i].report_id == event.u.get_report.rnum) {
                reply.u.get_report_reply.err = 0U;
                reply.u.get_report_reply.size = node->features[i].length;
                memcpy(reply.u.get_report_reply.data, node->features[i].bytes,
                       node->features[i].length);
            }
        }
        (void)!write(node->fd, &reply, sizeof(reply));
        break;
    }
    case UHID_SET_REPORT: {
        struct uhid_event reply;
        memset(&reply, 0, sizeof(reply));
        reply.type = UHID_SET_REPORT_REPLY;
        reply.u.set_report_reply.id = event.u.set_report.id;
        reply.u.set_report_reply.err = 0U;
        (void)!write(node->fd, &reply, sizeof(reply));
        const size_t size =
            event.u.set_report.size > UHID_DATA_MAX ? UHID_DATA_MAX : event.u.set_report.size;
        body[0] = ADBHID_FRAME_OUT_SET_REPORT;
        body[1] = event.u.set_report.rtype;
        body[2] = event.u.set_report.rnum;
        body[3] = 0U;
        memcpy(body + ADBHID_OUTPUT_FIXED_BYTES, event.u.set_report.data, size);
        (void)send_frame(ADBHID_FRAME_OUTPUT, index, body, ADBHID_OUTPUT_FIXED_BYTES + size);
        break;
    }
    default:
        break; /* START and STOP carry nothing the host needs */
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
        if (poll(fds, (nfds_t)count, -1) < 0) {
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

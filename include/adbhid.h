// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
#ifndef ADBHID_H
#define ADBHID_H

/*
 * libadbhid: HID input to an Android device over adb, as uhid devices the device's own kernel
 * creates. This header is the whole stable C ABI. It exposes no C++ type.
 *
 * Objects
 *   Context   the connection settings for the adb server and, in ADBHID_EVENT_INTERNAL_THREAD
 *             mode, one event thread.
 *   Device    one Android device reached through the adb server, with the small agent program
 *             this library runs on it.
 *   Spec      an immutable HID report descriptor and report layout, built by a factory
 *             (adbhid_spec_create_*). It needs no device and is reference counted.
 *   Node      a Spec created on a Device as one uhid device (or, with other Nodes of the same
 *             registration, one joined device), with the state its input calls change
 *             (adbhid_keyboard_key, adbhid_touchscreen_contact, ...). A Node sends a report when
 *             it is submitted.
 *
 * Rules every function follows
 *   Comments   A function comment starts with a summary and lists Ownership, Blocking and
 *              Synchronization only where they differ from the defaults: nothing is kept or handed
 *              over, the call does not block, and it belongs to the domain of its Context. (Spec
 *              functions, adbhid_version and adbhid_result_name may be called from any thread.)
 *              Returns lists the results particular to the function.
 *   Results    Every call records the details of its result for the calling thread, read with
 *              adbhid_last_error(). Results that come from the adb connection or the device (the
 *              "transport errors") are ADBHID_ERR_NO_SERVER, _UNAUTHORIZED, _UNSUPPORTED,
 *              _NO_DEVICE, _NO_UHID, _AGENT_EXEC, _AGENT_VERSION, _PROTOCOL, _STALL, _TIMEOUT,
 *              _IO and _OVERFLOW; error_detail.transport_status holds the system error number.
 *              A report is accepted when its bytes have been written to the adb connection; a
 *              later failure on the device comes back from a later call on the same Node, Device
 *              or Context. Any call can also return ADBHID_ERR_INTERNAL (an allocation failed or
 *              an internal invariant broke).
 *   Outputs    A function that creates an object returns it through an out_* pointer, which is
 *              set to null first and stays null when the call fails.
 *   Closing    The *_close and *_destroy functions follow one rule:
 *                ADBHID_ERR_PARAM or ADBHID_ERR_UNSET_FIELD  nothing was done; the handle is still
 *                                                           the caller's.
 *                ADBHID_CLOSE_PENDING                       the object is still busy; the handle
 *                                                           is still the caller's: call again
 *                                                           later.
 *                any other result                           the object is gone and its handle must
 *                                                           not be used again. An error says what
 *                                                           failed on the way out.
 *   Threads    A Context and every Device and Node on it form one domain: the caller makes sure no
 *              two calls in a domain run at the same time, unless a function says otherwise. Specs
 *              and Discovery snapshots are outside any domain. The event and log sinks run on the
 *              thread that reads the connection (the event thread, or the calling thread) or on the
 *              calling thread; they must not call back into the library, except
 *              adbhid_device_control_reply from the event sink. A sink that blocks delays every
 *              Device of its Context.
 *   Timeouts   The library keeps no timeout: every call that can wait takes its timeouts in
 *              milliseconds as arguments. A control, send or drain timeout of zero is refused with
 *              ADBHID_ERR_UNSET_FIELD before anything is done. ADBHID_CONTROL_TIMEOUT_MS and the
 *              constants next to it are values that work.
 *   Structures Each options structure starts with struct_size (its sizeof) and reserved (zero).
 *              Its *_init function sets both and fills in working values. A required field that
 *              is zero is refused, and every enumeration starts at 1, so a field left zero never
 *              selects something by accident. A flag (enable_*, down, ...) is exactly 0 or 1.
 *
 * Specifications cited: HID 1.11 and HID Usage Tables 1.7 (HUT) from usb.org; the Linux uhid
 * interface (linux/uhid.h, Documentation/hid/uhid.rst); the adb protocol (AOSP
 * packages/modules/adb, docs/dev/services.md). docs/API.md is the guide to this header.
 */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#if defined(_WIN32)
#if defined(ADBHID_BUILDING_LIBRARY)
#define ADBHID_API __declspec(dllexport)
#elif defined(ADBHID_SHARED)
#define ADBHID_API __declspec(dllimport)
#else
#define ADBHID_API
#endif
#define ADBHID_CALL __cdecl
#else
#define ADBHID_API __attribute__((visibility("default")))
#define ADBHID_CALL
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define ADBHID_VERSION_MAJOR 0
#define ADBHID_VERSION_MINOR 1
#define ADBHID_VERSION_PATCH 1

typedef struct adbhid_context adbhid_context;
typedef struct adbhid_discovery adbhid_discovery;
typedef struct adbhid_device adbhid_device;
typedef struct adbhid_spec adbhid_spec;
typedef struct adbhid_node adbhid_node;

/* ---- Constants --------------------------------------------------------------------------
 * Every enumeration is an int32_t typedef with anonymous constants, so structure layout does not
 * depend on how a compiler sizes an enum. */

/* A result libaoahid or libmimusb also has keeps the same number there. 5, 11 and 12 are not
 * used. */
typedef int32_t adbhid_result;
enum {
    ADBHID_OK = 0,
    ADBHID_ERR_PARAM = 1,        /* a null pointer, a bad value or a handle in the wrong state */
    ADBHID_ERR_UNSET_FIELD = 2,  /* a required field or timeout is zero */
    ADBHID_ERR_UNSUPPORTED = 3,  /* not possible with these arguments or this device */
    ADBHID_ERR_PROTOCOL = 4,     /* the adb server or the agent sent something invalid */
    ADBHID_ERR_UNAUTHORIZED = 6, /* the device has not accepted this computer's adb key */
    ADBHID_ERR_BUSY = 7,         /* in use: a report in flight, a staged registration, ... */
    ADBHID_ERR_NO_DEVICE = 8,    /* the device is gone; this stays until it is closed */
    ADBHID_ERR_STALL = 9,        /* the agent or the device refused the request */
    ADBHID_ERR_TIMEOUT = 10,
    ADBHID_ERR_IO = 13,
    ADBHID_ERR_OVERFLOW = 14,  /* a size, count or limit was exceeded */
    ADBHID_CLOSE_PENDING = 15, /* see "Closing" above */
    ADBHID_ERR_INTERNAL = 16,
    ADBHID_ERR_NO_UHID = 17,       /* the agent cannot open /dev/uhid (transport_status is errno) */
    ADBHID_ERR_AGENT_EXEC = 18,    /* the agent could not be pushed or started on the device */
    ADBHID_ERR_AGENT_VERSION = 19, /* the agent speaks another frame version */
    ADBHID_ERR_NO_SERVER = 20      /* the adb server is not running or not reachable */
};

typedef int32_t adbhid_event_mode;
enum {
    /* The caller drives the connections with adbhid_context_poll. No library thread; the caller
     * serializes every call on the Context. */
    ADBHID_EVENT_CALLER_POLL = 1,
    /* One library thread reads from the connections. What it shares with the caller is under
     * locks, which it can contend for; caller-poll mode has no second thread. */
    ADBHID_EVENT_INTERNAL_THREAD = 2
};

typedef int32_t adbhid_log_level;
enum { ADBHID_LOG_DISABLED = 1, ADBHID_LOG_ERROR = 2, ADBHID_LOG_INFO = 3, ADBHID_LOG_TRACE = 4 };

/* The Application Collection of each profile is in docs/PROFILES.md. */
typedef int32_t adbhid_profile_kind;
enum {
    ADBHID_PROFILE_KEYBOARD = 1,
    ADBHID_PROFILE_MOUSE = 2,
    ADBHID_PROFILE_TOUCHSCREEN = 3,
    ADBHID_PROFILE_TOUCHPAD = 4,
    ADBHID_PROFILE_PEN = 5,
    ADBHID_PROFILE_DIGITIZER = 6,
    ADBHID_PROFILE_GAMEPAD = 7,
    ADBHID_PROFILE_TOGGLE = 8,
    ADBHID_PROFILE_RAW = 9
};

/* A static classification of a descriptor's form against documented Android input behavior; see
 * docs/PROFILES.md. It is not a test result. */
typedef int32_t adbhid_android_status;
enum {
    ADBHID_ANDROID_PORTABLE_CANDIDATE = 1, /* follows documented Android behavior */
    ADBHID_ANDROID_CONDITIONAL = 2,        /* depends on the Android release, kernel or OEM */
    ADBHID_ANDROID_CUSTOM_SYSTEM_ONLY = 3,
    ADBHID_ANDROID_UNSUPPORTED = 4,
    ADBHID_ANDROID_UNKNOWN = 5 /* a Raw descriptor, which the library does not classify */
};

typedef int32_t adbhid_axis_role;
enum {
    ADBHID_AXIS_X = 1,
    ADBHID_AXIS_Y = 2,
    ADBHID_AXIS_Z = 3,
    ADBHID_AXIS_RX = 4,
    ADBHID_AXIS_RY = 5,
    ADBHID_AXIS_RZ = 6,
    ADBHID_AXIS_SLIDER = 7,
    ADBHID_AXIS_SIMULATION_ACCELERATOR = 8,
    ADBHID_AXIS_SIMULATION_BRAKE = 9,
    ADBHID_AXIS_SIMULATION_STEERING = 10,
    ADBHID_AXIS_DIAL = 11,
    ADBHID_AXIS_WHEEL = 12,
    ADBHID_AXIS_SIMULATION_RUDDER = 13,
    ADBHID_AXIS_SIMULATION_THROTTLE = 14
};

typedef int32_t adbhid_dpad_representation;
enum {
    ADBHID_DPAD_NONE = 1,
    ADBHID_DPAD_HAT = 2,    /* one eight-way Hat Switch */
    ADBHID_DPAD_BUTTONS = 3 /* four D-pad Up/Down/Right/Left bits */
};

/* The HUT control type of one Toggle Usage (HUT 1.7 section 3.4); it selects the Input item flags.
 * ON_OFF_PAIR, LINEAR, DYNAMIC_VALUE and NAMED_ARRAY carry a value or a direction that press and
 * release cannot express, so adbhid_spec_create_toggle refuses them with ADBHID_ERR_UNSUPPORTED. */
typedef int32_t adbhid_usage_semantic;
enum {
    ADBHID_USAGE_SELECTOR_BITMAP = 1,
    ADBHID_USAGE_ON_OFF_TOGGLE = 2,
    ADBHID_USAGE_ON_OFF_MAINTAINED = 3,
    ADBHID_USAGE_MOMENTARY = 4,
    ADBHID_USAGE_ONE_SHOT = 5,
    ADBHID_USAGE_RETRIGGER = 6,
    ADBHID_USAGE_ON_OFF_PAIR = 7,
    ADBHID_USAGE_LINEAR = 8,
    ADBHID_USAGE_DYNAMIC_VALUE = 9,
    ADBHID_USAGE_NAMED_ARRAY = 10
};

/* ---- Diagnostics ------------------------------------------------------------------------ */

/* Called with one formatted line per event, on the thread that caused it. */
typedef void(ADBHID_CALL* adbhid_log_sink)(void* user, adbhid_log_level level, const char* message);

/* The details of the calling thread's last result. Fields that do not apply are zero or null. */
typedef struct adbhid_error_detail {
    adbhid_result code;
    const char* field;        /* the argument, option or step concerned, e.g. "node.close" */
    const char* reason;       /* one English sentence */
    int32_t transport_status; /* the system error number of a connection or device failure */
    int32_t request;          /* the frame type involved (docs/PROTOCOL.md), or 0 */
    uint16_t node_id;         /* the library's number of the Node involved (adbhid_node_id) */
    uint16_t report_id;
    uint16_t hid_id;     /* the library's number of the uhid device involved, or 0 */
    uint16_t reserved16; /* zero */
    uint32_t offset;
    uint32_t length;
} adbhid_error_detail;

/* ---- Events -----------------------------------------------------------------------------
 * What the phone's side of a uhid device reports. With adbhid_device_options.event_sink set,
 * each event goes to the sink as it is read (see "Threads" above) and data is valid only during
 * the call, so copy what you keep. Without a sink the events wait in a queue of 64 per
 * registration until adbhid_node_poll_event takes them. */

/* The report types of <linux/uhid.h> (enum uhid_report_type). */
typedef int32_t adbhid_report_type;
enum {
    ADBHID_REPORT_TYPE_FEATURE = 0,
    ADBHID_REPORT_TYPE_OUTPUT = 1,
    ADBHID_REPORT_TYPE_INPUT = 2
};

typedef int32_t adbhid_event_kind;
enum {
    ADBHID_EVENT_OUTPUT_REPORT = 1, /* an Output report: LEDs, rumble (uhid UHID_OUTPUT) */
    /* a SET_REPORT; held (control_token nonzero) when an ASK rule took it */
    ADBHID_EVENT_SET_REPORT = 2,
    ADBHID_EVENT_OPEN = 3,  /* an app or the system opened the input device */
    ADBHID_EVENT_CLOSE = 4, /* the last reader closed it */
    /* a GET_REPORT held by an ASK rule; no data, control_token nonzero */
    ADBHID_EVENT_GET_REPORT = 5,
    ADBHID_EVENT_START = 6, /* the device was bound to a driver (UHID_START) */
    ADBHID_EVENT_STOP = 7   /* it was unbound (UHID_STOP) */
};

/* One event. report_type is the one the kernel gives for an Output report, a SET_REPORT or a
 * GET_REPORT (zero otherwise). report_id is the Report ID, or zero when the descriptor has none;
 * data starts with it when it has one. */
typedef struct adbhid_event {
    uint32_t struct_size;
    uint32_t reserved;
    adbhid_event_kind kind;
    uint32_t registration; /* the registration number of the uhid device (adbhid_node_placement) */
    adbhid_report_type report_type;
    uint32_t report_id;
    uint32_t value;         /* START: the kernel's device flags; otherwise 0 */
    uint32_t control_token; /* nonzero for a request an ASK rule holds; what a reply takes */
    const uint8_t* data;    /* null when length is 0 */
    size_t length;
} adbhid_event;

typedef void(ADBHID_CALL* adbhid_event_sink)(void* user, const adbhid_event* event);

/* ---- Context, discovery and Device options ---------------------------------------------- */

/* server_host and server_port are the adb server's address (the server listens on 127.0.0.1:5037
 * unless told otherwise). The library does not start the server and does not read
 * ADB_SERVER_SOCKET: the caller passes what it wants. */
typedef struct adbhid_context_options {
    uint32_t struct_size;
    uint32_t reserved;
    adbhid_event_mode event_mode;
    adbhid_log_level log_level; /* anything but ADBHID_LOG_DISABLED needs log_sink */
    adbhid_log_sink log_sink;
    void* log_user;
    const char* server_host; /* required, NUL-terminated */
    uint16_t server_port;    /* required, nonzero */
    uint16_t reserved16;     /* zero */
    uint32_t reserved32;     /* zero */
} adbhid_context_options;

/* A device as adbhid_discover found it. A caller may also fill one in itself to open a known
 * device; only serial then identifies it. Strings are NUL-terminated and may be empty. */
typedef struct adbhid_device_info {
    const char* serial; /* the adb serial, e.g. "R58M12345AB" or "192.168.1.5:5555" */
    const char* state;  /* "device", "unauthorized", "offline", ... as the server says */
    const char* product;
    const char* model;
    const char* device;
    const char* transport_id;
} adbhid_device_info;

/* Limits of the target's Linux HID parser for the kernel it runs; docs/LIMITS.md names the kernel
 * constant behind each and lists them for one revision. adbhid_node_open refuses a Spec that
 * exceeds one with ADBHID_ERR_OVERFLOW. All are required. */
typedef struct adbhid_linux_hid_policy {
    uint32_t descriptor_bytes;   /* largest report descriptor */
    uint32_t fields_per_report;  /* fields in one report */
    uint32_t global_stack_depth; /* Push items in effect at once */
    uint32_t report_size_bits;   /* largest Report Size item */
    uint64_t usages;             /* Usages in one descriptor */
    uint64_t report_data_bits;   /* largest report, in bits */
} adbhid_linux_hid_policy;

/* agent_directory is where the agent is put on the device (a directory the shell user can write
 * and execute from, such as /data/local/tmp); the file name carries the agent's hash. Every field
 * but validate_reports, event_sink and event_user is required. */
typedef struct adbhid_device_options {
    uint32_t struct_size;
    uint32_t reserved;
    const char* agent_directory;   /* NUL-terminated, absolute, no trailing slash */
    uint32_t connect_timeout_ms;   /* each step of opening: server, push, start, first frame */
    uint32_t maximum_report_bytes; /* largest report a Node may send (at most 4096) */
    adbhid_linux_hid_policy linux_hid;
    uint32_t validate_reports;    /* 1 decodes every generated report again before sending it */
    uint32_t reserved32;          /* zero */
    adbhid_event_sink event_sink; /* may be null: events then wait for adbhid_node_poll_event */
    void* event_user;
} adbhid_device_options;

/* What the uhid device calls itself (struct uhid_create2_req). name is required. bus is the Linux
 * bus type (linux/input.h BUS_*): Android treats a device as external when the bus is BUS_USB (3)
 * or BUS_BLUETOOTH (5) and as built-in for any other (docs/PROTOCOL.md, "Built-in or external").
 * Zero vendor, product, version and country are valid values. phys and uniq may be null. */
typedef struct adbhid_identity {
    const char* name; /* required, at most 127 bytes */
    const char* phys; /* at most 63 bytes, or null */
    const char* uniq; /* at most 63 bytes, or null */
    uint32_t bus;     /* required, nonzero, at most 65535 */
    uint32_t vendor;
    uint32_t product;
    uint32_t version;
    uint32_t country;
    uint32_t reserved; /* zero */
} adbhid_identity;

/* What a control rule matches: the phone reading a report (HID GET_REPORT) or writing one
 * (HID SET_REPORT). */
typedef int32_t adbhid_control_direction;
enum { ADBHID_CONTROL_GET_REPORT = 1, ADBHID_CONTROL_SET_REPORT = 2 };

/* What a reply says (adbhid_device_control_reply) and what an ASK rule does when no reply came in
 * time (STALL or DROP). The numbers are those of libmimusb's mimusb_control_action; 1 (its LEAVE)
 * is not used. */
typedef int32_t adbhid_control_action;
enum {
    /* GET_REPORT: the data is the report; SET_REPORT: success, no data */
    ADBHID_CONTROL_ACTION_ANSWER = 2,
    ADBHID_CONTROL_ACTION_STALL = 3, /* reply with an error (the phone sees EIO) */
    ADBHID_CONTROL_ACTION_DROP = 4   /* reply with nothing: the kernel gives up by itself */
};

/* The longest timeout_ms of an ASK rule: the kernel waits no longer for a reply. */
#define ADBHID_CONTROL_MAX_TIMEOUT_MS 5000U

/* What a rule does with the request it matches. The numbers are those of libmimusb's
 * mimusb_control_rule_action; 2 (its ANSWER_LAST_SENT) is not used. */
typedef int32_t adbhid_control_rule_action;
enum {
    /* GET_REPORT only: the agent replies with the rule's data, without a round trip.
     * adbhid_node_set_rule_data changes the data later. */
    ADBHID_CONTROL_ANSWER = 1,
    /* SET_REPORT only: the agent replies with success at once and the data comes to the program as
     * an ADBHID_EVENT_SET_REPORT event (control_token 0). */
    ADBHID_CONTROL_ACCEPT = 3,
    /* The agent holds the request and the program decides: an ADBHID_EVENT_GET_REPORT or
     * ADBHID_EVENT_SET_REPORT event carries a control_token, and adbhid_device_control_reply
     * answers it within timeout_ms; after that the agent does when_late. The kernel itself gives
     * up after 5 seconds (linux/drivers/hid/uhid.c, UHID_TIMEOUT). */
    ADBHID_CONTROL_ASK = 4,
    /* The agent replies with an error (the phone sees EIO). */
    ADBHID_CONTROL_STALL = 5
};

/* A request matches a rule when its direction is the rule's, its report type is the rule's (when
 * match_report_type is 1) and its Report ID is the rule's (when match_report_id is 1). Rules are
 * tried in order, those of the Nodes of a registration in the order the Nodes were opened, and the
 * first match decides. A request no rule matches is answered with an error: nothing is guessed.
 *
 * report_type is the one the kernel gives; report_id is the Report ID the kernel gives (0 when the
 * descriptor has none). data is read for ANSWER only: it is copied, at most 4096 bytes, and starts
 * with the Report ID when the descriptor has them. A Node has at most 16 rules. */
typedef struct adbhid_control_rule {
    adbhid_control_direction direction; /* required */
    uint32_t match_report_type;         /* 0 or 1 */
    adbhid_report_type report_type;     /* with match_report_type 1 */
    uint32_t match_report_id;           /* 0 or 1 */
    uint32_t report_id;                 /* with match_report_id 1; at most 255 */
    adbhid_control_rule_action action;  /* required */
    const uint8_t* data;                /* ANSWER; otherwise null */
    size_t length;                      /* ANSWER; otherwise 0 */
    uint32_t timeout_ms;                /* ASK: 1 to ADBHID_CONTROL_MAX_TIMEOUT_MS; otherwise 0 */
    adbhid_control_action when_late;    /* ASK: ADBHID_CONTROL_ACTION_STALL or _DROP; otherwise 0 */
} adbhid_control_rule;

/* Where a Node goes (adbhid_node_open).
 *
 * registration is the caller's number for one uhid device on the Device. Nodes with the same
 * number share one registration: the phone has one HID device for them, whose report descriptor is
 * theirs joined in the order they were opened, and their identities must be equal. Nodes with
 * different numbers are separate HID devices. The number is not the library's uhid device number
 * (adbhid_error_detail.hid_id). Nodes that share a registration must all have Report IDs,
 * different from each other, and at most one of them a battery report.
 *
 * identity is copied; the strings need only live for the call. rules, when rule_count is nonzero,
 * points at rule_count control rules (adbhid_control_rule) that are copied too. */
typedef struct adbhid_node_placement {
    uint32_t struct_size;
    uint32_t reserved;
    uint32_t registration; /* required, nonzero */
    uint32_t reserved32;   /* zero */
    adbhid_identity identity;
    const adbhid_control_rule* rules; /* null with rule_count 0 */
    size_t rule_count;
} adbhid_node_placement;

/* How long a change of registrations may wait. control_timeout_ms is for each create or destroy
 * the agent answers. drain_timeout_ms is for the neutral reports of the Nodes involved, together.
 * Both are required. */
typedef struct adbhid_commit_timeouts {
    uint32_t struct_size;
    uint32_t reserved;
    uint32_t control_timeout_ms;
    uint32_t drain_timeout_ms;
} adbhid_commit_timeouts;

/* ---- Profile options --------------------------------------------------------------------
 * docs/PROFILES.md describes each profile's descriptor and the limits of every field. A value
 * that may be zero (a logical minimum, a neutral value, a count of optional parts) is never
 * taken for "unset": what is optional has its own enable_* flag or count. */

/* The four HID 1.11 physical Global items for one field. They are emitted only when enabled is 1
 * and are reset right after the field, so they never apply to the next one. */
typedef struct adbhid_physical_properties {
    uint32_t enabled;
    int32_t minimum;
    int32_t maximum;
    int32_t unit_exponent;
    uint32_t unit;
} adbhid_physical_properties;

/* One report field. The logical range must fit bit_width (1 to 32 bits); a bit_width of zero is
 * an unset field. */
typedef struct adbhid_integer_field {
    int32_t logical_minimum;
    int32_t logical_maximum;
    uint32_t bit_width;
    adbhid_physical_properties physical;
} adbhid_integer_field;

/* With enabled 1, every report starts with value (1 to 255). */
typedef struct adbhid_report_id_option {
    uint32_t enabled;
    uint8_t value;
    uint8_t reserved8[3];
} adbhid_report_id_option;

/* Battery Strength (Generic Device Controls 0x06/0x20) as a second Input report in the profile's
 * Application Collection. Both this report_id and the profile's must be enabled and differ.
 * Start the range at 1: some Linux releases ignore a value of 0 (docs/PROFILES.md). */
typedef struct adbhid_battery_report {
    adbhid_report_id_option report_id;
    adbhid_integer_field strength;
} adbhid_battery_report;

/* Full N-key rollover: one bit per Usage from usage_minimum (at least 0x04) to usage_maximum, plus
 * the eight modifiers 0xE0 to 0xE7, which the range must not include. */
typedef struct adbhid_keyboard_options {
    uint32_t struct_size;
    uint32_t reserved;
    adbhid_report_id_option report_id;
    uint16_t usage_minimum;
    uint16_t usage_maximum;
    uint32_t enable_battery;
    adbhid_battery_report battery;
} adbhid_keyboard_options;

/* X, Y, wheel and pan are relative; their ranges must hold negative and positive values. */
typedef struct adbhid_mouse_options {
    uint32_t struct_size;
    uint32_t reserved;
    adbhid_report_id_option report_id;
    uint32_t button_count; /* 1 to 65535 */
    adbhid_integer_field x;
    adbhid_integer_field y;
    uint32_t enable_wheel;
    adbhid_integer_field wheel;
    uint32_t enable_pan;
    adbhid_integer_field pan;
    uint32_t enable_battery;
    adbhid_battery_report battery;
} adbhid_mouse_options;

/* One-bit controls on any HUT page: Consumer, System Control, Camera Control, Telephony, ...
 * allowed_usages, usage_semantics, expected_linux_event_types and expected_linux_codes are
 * parallel arrays of allowed_usage_count entries, all required. The expected Linux strings (such
 * as "EV_KEY" and "KEY_PLAYPAUSE") are kept with the Spec as a record; the library does not read
 * them. On the Camera Control page (0x90) only Auto-focus (0x20) and Shutter (0x21) exist, each
 * as ADBHID_USAGE_ONE_SHOT. */
typedef struct adbhid_toggle_options {
    uint32_t struct_size;
    uint32_t reserved;
    adbhid_report_id_option report_id;
    uint16_t application_page; /* the Application Collection, e.g. 0x0C/0x01 Consumer Control */
    uint16_t application_usage;
    uint16_t field_page; /* the Usage Page of every allowed Usage */
    uint16_t reserved16;
    const uint16_t* allowed_usages;
    size_t allowed_usage_count;
    const adbhid_usage_semantic* usage_semantics;
    const char* const* expected_linux_event_types;
    const char* const* expected_linux_codes;
    uint32_t enable_battery;
    adbhid_battery_report battery;
} adbhid_toggle_options;

/* One axis. usage_page and usage must be the ones of role (docs/PROFILES.md); neutral_value is the
 * value sent at rest and on close, and may be any value in the range, zero included. The two
 * expected strings (such as "ABS_X" and "AXIS_X") are required and kept with the Spec as a record;
 * the library does not read them. */
typedef struct adbhid_gamepad_axis_option {
    adbhid_axis_role role;
    uint16_t usage_page;
    uint16_t usage;
    adbhid_integer_field value;
    int32_t neutral_value;
    const char* expected_linux_code;
    const char* expected_android_axis;
} adbhid_gamepad_axis_option;

/* At least two axes, one of them ADBHID_AXIS_X and one ADBHID_AXIS_Y, each role once. A Hat must
 * be logical 0 to 7 in 4 bits; outside ADBHID_DPAD_HAT the three hat_* fields are zero. */
typedef struct adbhid_gamepad_options {
    uint32_t struct_size;
    uint32_t reserved;
    adbhid_report_id_option report_id;
    const adbhid_gamepad_axis_option* axes;
    size_t axis_count;
    uint32_t button_count;         /* at least 1 */
    uint16_t button_usage_minimum; /* the Button page Usage of the first button, nonzero */
    adbhid_dpad_representation dpad_representation;
    int32_t hat_logical_minimum;
    int32_t hat_logical_maximum;
    uint32_t hat_bit_width;
    uint32_t enable_battery;
    adbhid_battery_report battery;
} adbhid_gamepad_options;

/* Fixed-slot Multi-Touch under the Digitizers / Touch Screen Application Collection. */
typedef struct adbhid_touchscreen_options {
    uint32_t struct_size;
    uint32_t reserved;
    adbhid_report_id_option report_id;
    uint32_t maximum_contacts;          /* 1 to 16 */
    uint32_t contacts_per_report;       /* maximum_contacts, or fewer with multi-packet frames */
    adbhid_integer_field contact_id;    /* holds 0 and at least maximum_contacts values */
    adbhid_integer_field x;             /* holds 0 */
    adbhid_integer_field y;             /* holds 0 */
    adbhid_integer_field contact_count; /* holds 0 to maximum_contacts */
    uint32_t enable_pressure;
    adbhid_integer_field pressure;
    uint32_t enable_width;
    adbhid_integer_field width;
    uint32_t enable_height;
    adbhid_integer_field height;
    uint32_t enable_azimuth;
    adbhid_integer_field azimuth; /* counter-clockwise, minimum 0 (docs/LIMITS.md) */
    uint32_t enable_scan_time;
    adbhid_integer_field scan_time;
    uint32_t scan_time_unit_100us; /* must be 1 with enable_scan_time */
    /* 1 adds Contact Count Maximum as a Constant Feature item (no Feature transport). */
    uint32_t enable_contact_count_maximum_feature_declaration;
    uint32_t enable_multi_packet_frames;
    uint32_t enable_battery;
    adbhid_battery_report battery;
} adbhid_touchscreen_options;

/* The touchscreen report under the Digitizers / Touch Pad Application Collection, plus
 * button_count click buttons (0 for a buttonless clickpad). */
typedef struct adbhid_touchpad_options {
    uint32_t struct_size;
    uint32_t reserved;
    adbhid_report_id_option report_id;
    uint32_t maximum_contacts;
    uint32_t contacts_per_report;
    adbhid_integer_field contact_id;
    adbhid_integer_field x;
    adbhid_integer_field y;
    adbhid_integer_field contact_count;
    uint32_t enable_pressure;
    adbhid_integer_field pressure;
    uint32_t enable_width;
    adbhid_integer_field width;
    uint32_t enable_height;
    adbhid_integer_field height;
    uint32_t enable_azimuth;
    adbhid_integer_field azimuth;
    uint32_t enable_scan_time;
    adbhid_integer_field scan_time;
    uint32_t scan_time_unit_100us;
    uint32_t enable_contact_count_maximum_feature_declaration;
    uint32_t enable_multi_packet_frames;
    uint32_t button_count;
    uint32_t enable_battery;
    adbhid_battery_report battery;
} adbhid_touchpad_options;

/* A stylus under the Digitizers / Pen Application Collection (a direct, on-screen pen). */
typedef struct adbhid_pen_options {
    uint32_t struct_size;
    uint32_t reserved;
    adbhid_report_id_option report_id;
    adbhid_integer_field x;
    adbhid_integer_field y;
    uint32_t enable_pressure;
    adbhid_integer_field pressure;
    uint32_t enable_tilt; /* X Tilt and Y Tilt together */
    adbhid_integer_field tilt_x;
    adbhid_integer_field tilt_y;
    uint32_t enable_twist_target_specific; /* how a target uses Twist varies */
    adbhid_integer_field twist;
    /* Up to 32 unique Digitizers-page Usages, each Barrel Switch (0x44) or Secondary Barrel
     * Switch (0x5A); bit i of a sample's barrel_buttons is barrel_usages[i]. A count of 0 means
     * no barrel button. */
    const uint16_t* barrel_usages;
    size_t barrel_usage_count;
    /* 1 adds HUT Invert (0x3C), which selects the eraser end; not the Eraser Usage (0x45). */
    uint32_t enable_eraser;
    uint32_t enable_hover; /* 1 lets a sample be in range without touching */
    uint32_t enable_battery;
    adbhid_battery_report battery;
} adbhid_pen_options;

/* The pen report under the Digitizers / Digitizer Application Collection (an indirect tablet). */
typedef struct adbhid_digitizer_options {
    uint32_t struct_size;
    uint32_t reserved;
    adbhid_report_id_option report_id;
    adbhid_integer_field x;
    adbhid_integer_field y;
    uint32_t enable_pressure;
    adbhid_integer_field pressure;
    uint32_t enable_tilt;
    adbhid_integer_field tilt_x;
    adbhid_integer_field tilt_y;
    uint32_t enable_twist_target_specific;
    adbhid_integer_field twist;
    const uint16_t* barrel_usages;
    size_t barrel_usage_count;
    uint32_t enable_eraser;
    uint32_t enable_hover;
    uint32_t enable_battery;
    adbhid_battery_report battery;
} adbhid_digitizer_options;

/* An Input report a Raw Node may send: its Report ID and its exact length on the wire. */
typedef struct adbhid_raw_report {
    adbhid_report_id_option report_id;
    uint32_t wire_length;
} adbhid_raw_report;

/* A descriptor of the caller's own. Android support is unknown, so it must be acknowledged. A
 * descriptor with Output items needs requires_output 1 (the reports come back through
 * an ADBHID_EVENT_OUTPUT_REPORT event); one with Feature items needs requires_feature_response 1
 * (the phone's GET_REPORT and SET_REPORT are decided by the Node's control rules,
 * adbhid_control_rule). A flag the descriptor does not use is refused, so each one says what the
 * device needs. Only Input reports are described by the accepted-report table; a descriptor with no
 * Input report takes an empty one (report_count 0, reports may be null). */
typedef struct adbhid_raw_options {
    uint32_t struct_size;
    uint32_t reserved;
    const uint8_t* descriptor;
    size_t descriptor_length;
    const adbhid_raw_report* reports;
    size_t report_count;
    uint32_t acknowledges_no_android_support; /* must be 1 */
    uint32_t requires_output;                 /* 0 or 1 */
    uint32_t requires_feature_response;       /* 0 or 1 */
} adbhid_raw_options;

typedef struct adbhid_report_capability {
    adbhid_report_id_option report_id;
    uint32_t wire_length;
} adbhid_report_capability;

/* What a Spec sends. Filled in by adbhid_spec_manifest and adbhid_node_manifest. */
typedef struct adbhid_capability_manifest {
    uint32_t struct_size;
    uint32_t reserved;
    uint32_t input_supported;
    uint32_t output_supported; /* always 1: Output reports come back as events */
    uint32_t
        feature_transport_supported; /* 1: GET_REPORT and SET_REPORT follow the placement's rules */
    adbhid_android_status android_status;
    adbhid_profile_kind profile_kind;
    const adbhid_report_capability* reports; /* valid while the Spec is */
    size_t report_count;
    size_t descriptor_length;
} adbhid_capability_manifest;

/* ---- Input samples ---------------------------------------------------------------------- */

/* Optional values of one touch contact. A field the Spec did not enable must be 0. */
typedef struct adbhid_touchscreen_extra {
    int32_t pressure;
    int32_t width;
    int32_t height;
    int32_t azimuth;
} adbhid_touchscreen_extra;

typedef struct adbhid_touchpad_extra {
    int32_t pressure;
    int32_t width;
    int32_t height;
    int32_t azimuth;
} adbhid_touchpad_extra;

/* One pen state. tip 1 needs in_range 1; without enable_hover, in_range must equal tip. A field the
 * Spec did not enable must be 0. */
typedef struct adbhid_pen_sample {
    uint32_t in_range;
    uint32_t tip;
    uint32_t eraser;         /* 1 for the eraser end; tip may be 1 too */
    uint32_t barrel_buttons; /* bit i is barrel_usages[i] */
    int32_t x;
    int32_t y;
    int32_t pressure;
    int32_t tilt_x;
    int32_t tilt_y;
    int32_t twist;
} adbhid_pen_sample;

typedef struct adbhid_digitizer_sample {
    uint32_t in_range;
    uint32_t tip;
    uint32_t eraser;
    uint32_t barrel_buttons;
    int32_t x;
    int32_t y;
    int32_t pressure;
    int32_t tilt_x;
    int32_t tilt_y;
    int32_t twist;
} adbhid_digitizer_sample;

/* ---- Initializers -----------------------------------------------------------------------
 * Each *_init function zeroes a structure, sets struct_size, and fills in values that work with a
 * current Android phone, so a caller changes only what it needs. Fields that only the caller can
 * know (a Raw descriptor, the keys a Toggle Node may press) stay zero and are still required.
 * A value the caller sets afterwards is used as given, zero included where zero is valid.
 *
 * The timeouts are values that work for the same targets; the library never uses them itself. */
#define ADBHID_CONNECT_TIMEOUT_MS 10000U /* each step of adbhid_device_open */
#define ADBHID_CONTROL_TIMEOUT_MS 2000U  /* each create or destroy the agent answers */
#define ADBHID_SEND_TIMEOUT_MS 500U      /* writing one report to the adb connection */
#define ADBHID_DRAIN_TIMEOUT_MS 1000U    /* a close: the neutral reports */

static inline void adbhid_struct_init(void* value, size_t size) {
    if (value != NULL) {
        const uint32_t struct_size = (uint32_t)size;
        memset(value, 0, size);
        memcpy(value, &struct_size, sizeof(struct_size));
    }
}

static inline adbhid_integer_field
adbhid_integer_field_make(int32_t logical_minimum, // NOLINT(bugprone-easily-swappable-parameters)
                          int32_t logical_maximum, uint32_t bit_width) {
    adbhid_integer_field field;
    memset(&field, 0, sizeof(field));
    field.logical_minimum = logical_minimum;
    field.logical_maximum = logical_maximum;
    field.bit_width = bit_width;
    return field;
}

/* An internal event thread (no adbhid_context_poll needed) and no logging. The adb server's
 * address is the caller's. */
static inline void adbhid_context_options_init(adbhid_context_options* options) {
    adbhid_struct_init(options, sizeof(*options));
    if (options != NULL) {
        options->event_mode = ADBHID_EVENT_INTERNAL_THREAD;
        options->log_level = ADBHID_LOG_DISABLED;
    }
}

/* Reports of up to 1024 bytes, the connect timeout above, and the Linux HID parser limits of the
 * kernel revision in docs/LIMITS.md. The agent directory is the caller's. */
static inline void adbhid_device_options_init(adbhid_device_options* options) {
    adbhid_struct_init(options, sizeof(*options));
    if (options != NULL) {
        options->connect_timeout_ms = ADBHID_CONNECT_TIMEOUT_MS;
        options->maximum_report_bytes = 1024U;
        options->linux_hid.descriptor_bytes = 4096U;
        options->linux_hid.fields_per_report = 256U;
        options->linux_hid.global_stack_depth = 4U;
        options->linux_hid.report_size_bits = 256U;
        options->linux_hid.usages = 12288U;
        options->linux_hid.report_data_bits = 65528U;
    }
}

/* Sets struct_size only: the caller fills registration and identity (both required). */
static inline void adbhid_node_placement_init(adbhid_node_placement* placement) {
    adbhid_struct_init(placement, sizeof(*placement));
}

/* Sets struct_size only: both waits are the caller's. */
static inline void adbhid_commit_timeouts_init(adbhid_commit_timeouts* timeouts) {
    adbhid_struct_init(timeouts, sizeof(*timeouts));
}

/* Every key from Keyboard a (0x04) to Keypad Hexadecimal (0xDD). The eight modifiers (0xE0 to
 * 0xE7) are always part of the report. */
static inline void adbhid_keyboard_options_init(adbhid_keyboard_options* options) {
    adbhid_struct_init(options, sizeof(*options));
    if (options != NULL) {
        options->usage_minimum = 0x04U;
        options->usage_maximum = 0xDDU;
    }
}

/* Five buttons, 16-bit X and Y, and an 8-bit wheel and pan. */
static inline void adbhid_mouse_options_init(adbhid_mouse_options* options) {
    adbhid_struct_init(options, sizeof(*options));
    if (options != NULL) {
        options->button_count = 5U;
        options->x = adbhid_integer_field_make(-32767, 32767, 16U);
        options->y = options->x;
        options->enable_wheel = 1U;
        options->wheel = adbhid_integer_field_make(-127, 127, 8U);
        options->enable_pan = 1U;
        options->pan = options->wheel;
    }
}

/* A Consumer Control (0x0C/0x01) collection of Consumer page keys. The keys themselves
 * (allowed_usages and the three arrays next to it) are the caller's to list. */
static inline void adbhid_toggle_options_init(adbhid_toggle_options* options) {
    adbhid_struct_init(options, sizeof(*options));
    if (options != NULL) {
        options->application_page = 0x0CU;
        options->application_usage = 0x01U;
        options->field_page = 0x0CU;
    }
}

/* Two sticks (X/Y and Z/Rz, 8 bits, at rest at 0), twelve buttons from Button 1, and an eight-way
 * Hat: the layout Android maps to AXIS_X, AXIS_Y, AXIS_Z, AXIS_RZ and the D-pad. */
static inline void adbhid_gamepad_options_init(adbhid_gamepad_options* options) {
    static const adbhid_gamepad_axis_option axes[4] = {
        {ADBHID_AXIS_X, 0x01U, 0x30U, {-127, 127, 8U, {0U, 0, 0, 0, 0U}}, 0, "ABS_X", "AXIS_X"},
        {ADBHID_AXIS_Y, 0x01U, 0x31U, {-127, 127, 8U, {0U, 0, 0, 0, 0U}}, 0, "ABS_Y", "AXIS_Y"},
        {ADBHID_AXIS_Z, 0x01U, 0x32U, {-127, 127, 8U, {0U, 0, 0, 0, 0U}}, 0, "ABS_Z", "AXIS_Z"},
        {ADBHID_AXIS_RZ, 0x01U, 0x35U, {-127, 127, 8U, {0U, 0, 0, 0, 0U}}, 0, "ABS_RZ", "AXIS_RZ"}};
    adbhid_struct_init(options, sizeof(*options));
    if (options != NULL) {
        options->axes = axes;
        options->axis_count = 4U;
        options->button_count = 12U;
        options->button_usage_minimum = 1U;
        options->dpad_representation = ADBHID_DPAD_HAT;
        options->hat_logical_minimum = 0;
        options->hat_logical_maximum = 7;
        options->hat_bit_width = 4U;
    }
}

/* Ten contacts in one report, X and Y from 0 to 32767, and no optional field. */
static inline void adbhid_touchscreen_options_init(adbhid_touchscreen_options* options) {
    adbhid_struct_init(options, sizeof(*options));
    if (options != NULL) {
        options->maximum_contacts = 10U;
        options->contacts_per_report = 10U;
        options->contact_id = adbhid_integer_field_make(0, 15, 4U);
        options->x = adbhid_integer_field_make(0, 32767, 16U);
        options->y = options->x;
        options->contact_count = adbhid_integer_field_make(0, 10, 4U);
    }
}

/* Five contacts in one report, X and Y from 0 to 32767, no optional field, and one click button. */
static inline void adbhid_touchpad_options_init(adbhid_touchpad_options* options) {
    adbhid_struct_init(options, sizeof(*options));
    if (options != NULL) {
        options->maximum_contacts = 5U;
        options->contacts_per_report = 5U;
        options->contact_id = adbhid_integer_field_make(0, 15, 4U);
        options->x = adbhid_integer_field_make(0, 32767, 16U);
        options->y = options->x;
        options->contact_count = adbhid_integer_field_make(0, 5, 4U);
        options->button_count = 1U;
    }
}

/* X and Y from 0 to 32767, 12-bit pressure, one Barrel Switch, and hover. */
static inline void adbhid_pen_options_init(adbhid_pen_options* options) {
    static const uint16_t barrel_usages[1] = {0x44U};
    adbhid_struct_init(options, sizeof(*options));
    if (options != NULL) {
        options->x = adbhid_integer_field_make(0, 32767, 16U);
        options->y = options->x;
        options->enable_pressure = 1U;
        options->pressure = adbhid_integer_field_make(0, 4095, 12U);
        options->barrel_usages = barrel_usages;
        options->barrel_usage_count = 1U;
        options->enable_hover = 1U;
    }
}

/* The same values as adbhid_pen_options_init. */
static inline void adbhid_digitizer_options_init(adbhid_digitizer_options* options) {
    static const uint16_t barrel_usages[1] = {0x44U};
    adbhid_struct_init(options, sizeof(*options));
    if (options != NULL) {
        options->x = adbhid_integer_field_make(0, 32767, 16U);
        options->y = options->x;
        options->enable_pressure = 1U;
        options->pressure = adbhid_integer_field_make(0, 4095, 12U);
        options->barrel_usages = barrel_usages;
        options->barrel_usage_count = 1U;
        options->enable_hover = 1U;
    }
}

/* Only struct_size: the descriptor and its report table are the caller's. */
static inline void adbhid_raw_options_init(adbhid_raw_options* options) {
    adbhid_struct_init(options, sizeof(*options));
}

static inline void adbhid_capability_manifest_init(adbhid_capability_manifest* manifest) {
    adbhid_struct_init(manifest, sizeof(*manifest));
}

/* ---- Diagnostics ------------------------------------------------------------------------ */

/* adbhid_last_error
 * The details of the calling thread's last result.
 * Ownership: Returns the calling thread's record, valid until that thread's next call.
 * Synchronization: The record belongs to the calling thread; do not pass it to another.
 * Returns: Never null. What the event thread reads (an error from the agent, a lost connection) is
 * not recorded here; it comes back from a later call (see "Results" above). */
ADBHID_API const adbhid_error_detail* ADBHID_CALL adbhid_last_error(void);

/* adbhid_result_name
 * The name of a result constant.
 * Ownership: Returns a string that lives as long as the process.
 * Returns: The constant's name, such as "ADBHID_OK" or "ADBHID_ERR_STALL", or
 * "ADBHID_RESULT_UNKNOWN" (with ADBHID_ERR_PARAM recorded) for a value that is not a result. */
ADBHID_API const char* ADBHID_CALL adbhid_result_name(adbhid_result result);

/* adbhid_version
 * The version of the library that is running.
 * Returns: (major << 24) | (minor << 16) | patch of the loaded library; ADBHID_OK and the
 * ADBHID_ERR_* codes do not apply. */
ADBHID_API uint32_t ADBHID_CALL adbhid_version(void);

/* ---- Context ---------------------------------------------------------------------------- */

/* adbhid_context_create
 * Creates a Context.
 * Ownership: Keeps log_sink and log_user until the Context is destroyed; copies server_host.
 * Blocking: In ADBHID_EVENT_INTERNAL_THREAD mode starts the event thread. Connects to nothing.
 * Synchronization: Any thread; the new Context is a domain of its own.
 * Returns: ADBHID_OK; ADBHID_ERR_PARAM for a null pointer or a wrong struct_size;
 * ADBHID_ERR_UNSET_FIELD for an unknown event mode or log level, a log level without a sink, a
 * missing server_host or a zero server_port; ADBHID_ERR_OVERFLOW for a host name over 255 bytes;
 * ADBHID_ERR_INTERNAL when the event thread or its wake-up socket cannot start. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_context_create(const adbhid_context_options* options,
                                                           adbhid_context** out_context);

/* adbhid_context_poll
 * Reads from the Devices' connections in ADBHID_EVENT_CALLER_POLL mode.
 * Blocking: Waits up to timeout_ms (zero only handles what is ready) for data from any Device,
 * handles every frame that has arrived (events, errors, a closed connection) and returns.
 * Synchronization: Context domain; ADBHID_EVENT_CALLER_POLL only.
 * Returns: ADBHID_OK; ADBHID_ERR_PARAM for a null Context; ADBHID_ERR_UNSUPPORTED in
 * ADBHID_EVENT_INTERNAL_THREAD mode; an earlier failure the Context kept, such as one of a Device
 * teardown it finished. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_context_poll(adbhid_context* context,
                                                         uint32_t timeout_ms);

/* adbhid_context_destroy
 * Closes every Device and frees the Context.
 * Ownership: Closes every open Device as adbhid_device_close does, then frees the Context.
 * Blocking: control_timeout_ms for each create or destroy and drain_timeout_ms for each Device's
 * neutral reports, then joins the event thread.
 * Synchronization: Context domain; not from the log sink.
 * Returns: ADBHID_OK; ADBHID_ERR_PARAM for a null Context; ADBHID_ERR_UNSET_FIELD for a zero
 * timeout; ADBHID_CLOSE_PENDING (the Context is still the caller's); otherwise the first error of
 * the teardown, and the Context is gone. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_context_destroy(adbhid_context* context,
                                                            uint32_t control_timeout_ms,
                                                            uint32_t drain_timeout_ms);

/* adbhid_context_destroy_blocking
 * Retries adbhid_context_destroy until the Context is gone or the time is up.
 * Blocking: Up to timeout_ms, reading from the connections itself when no thread does.
 * Synchronization: Context domain; not from the event thread or the log sink.
 * Returns: ADBHID_OK; ADBHID_ERR_PARAM for a null Context; ADBHID_ERR_UNSET_FIELD for a zero
 * timeout; ADBHID_CLOSE_PENDING when timeout_ms passed first (the Context is still the caller's);
 * otherwise as adbhid_context_destroy. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_context_destroy_blocking(adbhid_context* context,
                                                                     uint32_t control_timeout_ms,
                                                                     uint32_t drain_timeout_ms,
                                                                     uint32_t timeout_ms);

/* ---- Discovery -------------------------------------------------------------------------- */

/* adbhid_discover
 * Lists the devices the adb server knows (`host:devices-l`).
 * Ownership: Returns a snapshot that owns every entry and string in it; free it with
 * adbhid_discovery_destroy.
 * Blocking: One request to the adb server, up to timeout_ms.
 * Synchronization: Context domain. The snapshot is outside it.
 * Returns: ADBHID_OK, with every device in any state (check state before opening);
 * ADBHID_ERR_PARAM for a null argument; ADBHID_ERR_UNSET_FIELD for a zero timeout;
 * ADBHID_ERR_NO_SERVER when the server cannot be reached; ADBHID_ERR_TIMEOUT;
 * ADBHID_ERR_PROTOCOL for an answer that is not adb's. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_discover(adbhid_context* context, uint32_t timeout_ms,
                                                     adbhid_discovery** out_discovery);

/* adbhid_discovery_count
 * The number of entries in a snapshot.
 * Synchronization: Any thread, but not during adbhid_discovery_destroy.
 * Returns: The number of entries. Zero is also returned for a null snapshot, with
 * ADBHID_ERR_PARAM recorded; ADBHID_OK is recorded otherwise. */
ADBHID_API size_t ADBHID_CALL adbhid_discovery_count(const adbhid_discovery* discovery);

/* adbhid_discovery_get
 * One entry of a snapshot.
 * Ownership: The entry and its strings belong to the snapshot.
 * Synchronization: Any thread, but not during adbhid_discovery_destroy.
 * Returns: The entry with ADBHID_OK recorded, or null with ADBHID_ERR_PARAM recorded for a null
 * snapshot or an index out of range. */
ADBHID_API const adbhid_device_info* ADBHID_CALL
adbhid_discovery_get(const adbhid_discovery* discovery, size_t index);

/* adbhid_discovery_destroy
 * Frees a snapshot.
 * Ownership: Frees the snapshot and every entry it returned.
 * Synchronization: Not during any other call on the snapshot.
 * Returns: Nothing. ADBHID_OK is recorded, or ADBHID_ERR_PARAM for null (nothing is done). */
ADBHID_API void ADBHID_CALL adbhid_discovery_destroy(adbhid_discovery* discovery);

/* ---- Device ----------------------------------------------------------------------------- */

/* adbhid_device_open
 * Starts the agent on a device and connects to it.
 * Ownership: Copies selected and options. The Device belongs to the caller and to the Context,
 * which closes it if it is still open when the Context is destroyed.
 * Blocking: Asks the adb server for the device's CPU ABI list, puts the agent for that ABI in
 * agent_directory when a file of that name and size is not there (sync service, mode 0755), runs
 * it through the shell protocol and waits for its first frame; each step up to
 * options->connect_timeout_ms. Nothing is created on the device yet.
 * Returns: ADBHID_OK; ADBHID_ERR_PARAM for a null argument, a wrong struct_size or an invalid
 * value; ADBHID_ERR_UNSET_FIELD for a zero required field; ADBHID_ERR_NO_SERVER;
 * ADBHID_ERR_UNAUTHORIZED; ADBHID_ERR_NO_DEVICE for a serial the server does not list or a
 * device that is offline; ADBHID_ERR_UNSUPPORTED when the device is older than Android 7 (API 24,
 * the shell protocol) or this build has no agent for its ABI; ADBHID_ERR_AGENT_EXEC;
 * ADBHID_ERR_NO_UHID; ADBHID_ERR_AGENT_VERSION; ADBHID_ERR_PROTOCOL; ADBHID_ERR_TIMEOUT. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_device_open(adbhid_context* context,
                                                        const adbhid_device_info* selected,
                                                        const adbhid_device_options* options,
                                                        adbhid_device** out_device);

/* adbhid_device_close
 * Closes a Device with its Nodes.
 * Ownership: Closes every Node (as adbhid_node_close does), ends the agent (which removes the
 * uhid devices) and closes the connection. It never returns ADBHID_CLOSE_PENDING.
 * Blocking: drain_timeout_ms for all neutral reports together, control_timeout_ms for each
 * destroy.
 * Synchronization: Context domain; not from the log sink.
 * Returns: ADBHID_OK; ADBHID_ERR_PARAM for a null Device or one already closed;
 * ADBHID_ERR_UNSET_FIELD for a zero timeout; otherwise the first error of the teardown. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_device_close(adbhid_device* device,
                                                         uint32_t control_timeout_ms,
                                                         uint32_t drain_timeout_ms);

/* adbhid_device_batch_begin
 * Starts gathering changes. Until adbhid_device_batch_end, adbhid_node_open and adbhid_node_close
 * check everything they can without I/O and stage the change; a Node opened in the batch, or in a
 * registration the batch changes, refuses reports with ADBHID_ERR_BUSY.
 * Blocking: None; nothing is sent.
 * Returns: ADBHID_OK; ADBHID_ERR_PARAM for an invalid Device; ADBHID_ERR_BUSY inside a batch. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_device_batch_begin(adbhid_device* device);

/* adbhid_device_batch_end
 * Applies the staged changes: each changed registration once, in the order of its first change.
 * Blocking: As adbhid_device_commit.
 * Returns: ADBHID_OK; ADBHID_ERR_PARAM for an invalid Device, a null timeouts or a wrong
 * struct_size; ADBHID_ERR_UNSET_FIELD for a zero timeout; ADBHID_ERR_BUSY outside a batch; the
 * results of adbhid_device_commit. */
ADBHID_API adbhid_result ADBHID_CALL
adbhid_device_batch_end(adbhid_device* device, const adbhid_commit_timeouts* timeouts);

/* adbhid_device_commit
 * Creates again every uhid device whose registration differs from what the phone has, as after a
 * failed open, close or batch. Inside a batch it applies the batch and ends it.
 * Blocking: For each such registration: its Nodes' neutral reports within drain_timeout_ms, a
 * destroy of the old uhid device and a create of the new one, each waiting up to
 * control_timeout_ms. A step that fails does not stop the next registration.
 * Synchronization: Context domain; not from the log sink.
 * Returns: ADBHID_OK, also when nothing differs; ADBHID_ERR_PARAM for an invalid Device, a null
 * timeouts or a wrong struct_size; ADBHID_ERR_UNSET_FIELD for a zero timeout; ADBHID_ERR_TIMEOUT;
 * otherwise the first transport error. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_device_commit(adbhid_device* device,
                                                          const adbhid_commit_timeouts* timeouts);

/* adbhid_device_latched_error
 * Reads the error a report or an event left on the Device.
 * Ownership: Clears the error it returns, except ADBHID_ERR_NO_DEVICE, which stays. A Device
 * lost to another error (e.g. ADBHID_ERR_PROTOCOL) returns that one first, then NO_DEVICE.
 * Synchronization: Context domain. The event thread may record an error at the same time.
 * Returns: ADBHID_OK when no error is waiting; ADBHID_ERR_PARAM for an invalid Device; otherwise
 * the error a write, an agent report or the connection left on the Device or its Context. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_device_latched_error(adbhid_device* device);

/* ---- Spec -------------------------------------------------------------------------------
 * The factories copy their options and every array and string the options point to. The Spec
 * holds one reference for the caller. All factories return:
 *   ADBHID_OK; ADBHID_ERR_PARAM for a null pointer, a wrong struct_size or a value out of range;
 *   ADBHID_ERR_UNSET_FIELD for a required field left zero; ADBHID_ERR_OVERFLOW when the descriptor
 *   or report would be too large; the factory's own results listed with it. */

/* adbhid_spec_create_keyboard
 * Makes a keyboard Spec.
 * Returns: As every factory, ADBHID_OK through ADBHID_ERR_OVERFLOW; ADBHID_ERR_PARAM also for a
 * range that includes 0x00 to 0x03 or the modifiers. */
ADBHID_API adbhid_result ADBHID_CALL
adbhid_spec_create_keyboard(const adbhid_keyboard_options* options, adbhid_spec** out_spec);

/* adbhid_spec_create_mouse
 * Makes a mouse Spec.
 * Returns: As every factory, ADBHID_OK through ADBHID_ERR_OVERFLOW. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_spec_create_mouse(const adbhid_mouse_options* options,
                                                              adbhid_spec** out_spec);

/* adbhid_spec_create_toggle
 * Makes a Spec of one-bit controls on a HUT page.
 * Returns: As every factory, ADBHID_OK through ADBHID_ERR_OVERFLOW; ADBHID_ERR_UNSUPPORTED for a
 * semantic that press and release cannot express, or a Camera Control Usage that is not
 * ADBHID_USAGE_ONE_SHOT. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_spec_create_toggle(const adbhid_toggle_options* options,
                                                               adbhid_spec** out_spec);

/* adbhid_spec_create_gamepad
 * Makes a gamepad Spec.
 * Returns: As every factory, ADBHID_OK through ADBHID_ERR_OVERFLOW. */
ADBHID_API adbhid_result ADBHID_CALL
adbhid_spec_create_gamepad(const adbhid_gamepad_options* options, adbhid_spec** out_spec);

/* adbhid_spec_create_touchscreen
 * Makes a touchscreen Spec.
 * Returns: As every factory, ADBHID_OK through ADBHID_ERR_OVERFLOW. */
ADBHID_API adbhid_result ADBHID_CALL
adbhid_spec_create_touchscreen(const adbhid_touchscreen_options* options, adbhid_spec** out_spec);

/* adbhid_spec_create_touchpad
 * Makes a touchpad Spec.
 * Returns: As every factory, ADBHID_OK through ADBHID_ERR_OVERFLOW. */
ADBHID_API adbhid_result ADBHID_CALL
adbhid_spec_create_touchpad(const adbhid_touchpad_options* options, adbhid_spec** out_spec);

/* adbhid_spec_create_pen
 * Makes a pen Spec.
 * Returns: As every factory, ADBHID_OK through ADBHID_ERR_OVERFLOW. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_spec_create_pen(const adbhid_pen_options* options,
                                                            adbhid_spec** out_spec);

/* adbhid_spec_create_digitizer
 * Makes a digitizer Spec.
 * Returns: As every factory, ADBHID_OK through ADBHID_ERR_OVERFLOW. */
ADBHID_API adbhid_result ADBHID_CALL
adbhid_spec_create_digitizer(const adbhid_digitizer_options* options, adbhid_spec** out_spec);

/* adbhid_spec_create_raw
 * Makes a Spec from the caller's own HID report descriptor.
 * Returns: As every factory, ADBHID_OK through ADBHID_ERR_OVERFLOW; ADBHID_ERR_PARAM also for a
 * descriptor with an item that runs past its end, a Report ID the table cannot name, or one that
 * does not match the report table; ADBHID_ERR_UNSUPPORTED without the acknowledgement, or when
 * the descriptor has Output or Feature items and requires_output or requires_feature_response
 * is not set. Nothing else about the descriptor is judged. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_spec_create_raw(const adbhid_raw_options* options,
                                                            adbhid_spec** out_spec);

/* adbhid_spec_retain
 * Adds a reference to a Spec.
 * Ownership: Adds a reference for the caller, who must already hold one.
 * Returns: Nothing. ADBHID_OK is recorded; ADBHID_ERR_PARAM for null, or ADBHID_ERR_OVERFLOW when
 * the count is full (no reference is added). */
ADBHID_API void ADBHID_CALL adbhid_spec_retain(adbhid_spec* spec);

/* adbhid_spec_release
 * Gives up a reference to a Spec.
 * Ownership: Gives up one of the caller's references; the last one frees the Spec. A Node keeps
 * its own reference until it closes.
 * Synchronization: Any thread, as long as the last release does not race any other use.
 * Returns: Nothing. ADBHID_OK is recorded, or ADBHID_ERR_PARAM for null (nothing is done). */
ADBHID_API void ADBHID_CALL adbhid_spec_release(adbhid_spec* spec);

/* adbhid_spec_descriptor
 * The report descriptor of a Spec.
 * Ownership: The bytes belong to the Spec.
 * Returns: ADBHID_OK; ADBHID_ERR_PARAM for a null pointer. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_spec_descriptor(const adbhid_spec* spec,
                                                            const uint8_t** bytes, size_t* length);

/* adbhid_spec_manifest
 * What a Spec sends.
 * Ownership: Fills the caller's manifest; manifest->reports belongs to the Spec.
 * Returns: ADBHID_OK; ADBHID_ERR_PARAM for a null pointer, a wrong struct_size or a nonzero
 * reserved. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_spec_manifest(const adbhid_spec* spec,
                                                          adbhid_capability_manifest* manifest);

/* ---- Node -------------------------------------------------------------------------------- */

/* adbhid_node_open
 * Opens a Node of spec at placement.
 * Ownership: Copies placement; retains spec until the Node closes.
 * Blocking: A registration with no other Node: the control rules, then a create of the uhid
 * device, each waiting up to control_timeout_ms. One that has Nodes already: their neutral reports
 * within drain_timeout_ms, a destroy of its uhid device, then a create of the joined descriptor
 * under a new device number. Inside a batch nothing is sent and the Node is only staged.
 * Android's input system sees the device when the kernel creates it, which is before this call
 * returns (docs/API.md).
 * Synchronization: Context domain; not from the log sink.
 * Returns: ADBHID_OK; ADBHID_ERR_PARAM for a null argument, a wrong struct_size, a closing Device,
 * an identity that differs from the registration's, or Nodes sharing a registration against the
 * rules of adbhid_node_placement; ADBHID_ERR_UNSET_FIELD for a zero registration, bus or timeout,
 * a missing name, or a nonzero reserved; ADBHID_ERR_UNSUPPORTED for a Spec that cannot be
 * followed by another in a registration (docs/API.md "Shared registrations");
 * ADBHID_ERR_OVERFLOW when the Spec, the joined descriptor, a name, or the control rules exceed a
 * limit, or no device or Node number is left; ADBHID_ERR_TIMEOUT when the agent did not answer or
 * a report of another Node of the registration was still being written at the drain deadline;
 * ADBHID_ERR_STALL when the agent refused (transport_status is its errno; EINVAL is a descriptor
 * the kernel rejected); ADBHID_ERR_NO_DEVICE once the device is gone. On any error there is no
 * Node, and the registration is put back as it was. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_node_open(adbhid_device* device, adbhid_spec* spec,
                                                      const adbhid_node_placement* placement,
                                                      const adbhid_commit_timeouts* timeouts,
                                                      adbhid_node** out_node);

/* adbhid_node_close
 * Closes a Node.
 * Ownership: Follows the "Closing" rule.
 * Blocking: Finishes a touch frame that has started and sends the neutral report (keys and buttons
 * up, contacts lifted, axes at rest) within drain_timeout_ms. Then the last Node of a registration
 * destroys its uhid device; with other Nodes left, their neutral reports, the destroy, and a
 * create of the remaining descriptors joined under a new device number. Inside a batch the removal
 * is only staged. A failed step does not stop the next one.
 * Synchronization: Context domain; not from the log sink.
 * Returns: ADBHID_OK; ADBHID_ERR_PARAM for a null or closed Node, a closing Device or a wrong
 * struct_size; ADBHID_ERR_UNSET_FIELD for a zero timeout; ADBHID_CLOSE_PENDING; otherwise the
 * first error on the way out, such as a report that failed earlier or a refused destroy. Every
 * result but the first three consumed the Node; after an error the phone may still see it until
 * adbhid_device_commit succeeds. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_node_close(adbhid_node* node,
                                                       const adbhid_commit_timeouts* timeouts);

/* adbhid_node_id
 * The library's number for a Node: from 1, unique on its Device, never reused while the Device is
 * open. It is not the number of its uhid device, which adbhid_error_detail.hid_id reports.
 * Returns: The number (nonzero) with ADBHID_OK recorded, or 0 with ADBHID_ERR_PARAM recorded for a
 * null or closed Node. */
ADBHID_API uint16_t ADBHID_CALL adbhid_node_id(const adbhid_node* node);

/* adbhid_node_poll_event
 * Takes the oldest waiting event of the Node's uhid device, on a Device opened without an event
 * sink. Nodes of one registration share the uhid device and so its queue.
 * Ownership: Copies the event's data to buffer; event->data then points at buffer (null when
 * event->length is 0). event->struct_size must be set.
 * Blocking: None. In ADBHID_EVENT_CALLER_POLL mode events arrive during adbhid_context_poll.
 * Synchronization: Context domain.
 * Returns: ADBHID_OK with the event in *event; ADBHID_ERR_TIMEOUT when no event is waiting;
 * ADBHID_ERR_PARAM for a null argument or an invalid Node; ADBHID_ERR_UNSUPPORTED on a Device with
 * an event sink; ADBHID_ERR_OVERFLOW when capacity is too small, with the event left queued and
 * event->length set to the size needed. The queue holds 64 events; older ones are dropped, and the
 * call after a drop returns ADBHID_ERR_OVERFLOW once with event->length 0. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_node_poll_event(adbhid_node* node, adbhid_event* event,
                                                            uint8_t* buffer, size_t capacity);

/* adbhid_node_set_rule_data
 * Changes the data of ANSWER rule number rule_index of the Node's rules (the order of its
 * placement), to at most 4096 bytes. The agent answers from what it holds, without a round trip,
 * and the registration the Node belongs to is rebuilt with the new data. It may be called at any
 * time while the Node is open.
 * Ownership: Copies data. It starts with the Report ID when the descriptor has them; length may
 * be zero.
 * Blocking: Up to control_timeout_ms for the agent's reply.
 * Synchronization: Context domain.
 * Returns: ADBHID_OK; ADBHID_ERR_PARAM for a null or closed Node, a rule_index that is not a rule
 * of the Node, a rule that is not an ANSWER rule, or null data with a nonzero length;
 * ADBHID_ERR_UNSET_FIELD for a zero control_timeout_ms; ADBHID_ERR_OVERFLOW for a length above
 * 4096; ADBHID_ERR_BUSY when the Node's registration is not on the phone; ADBHID_ERR_STALL when
 * the agent refuses it; ADBHID_ERR_TIMEOUT, ADBHID_ERR_NO_DEVICE or ADBHID_ERR_IO as for any call
 * that waits for the agent. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_node_set_rule_data(adbhid_node* node, size_t rule_index,
                                                               const uint8_t* data, size_t length,
                                                               uint32_t control_timeout_ms);

/* adbhid_device_control_reply
 * Answers the request an ASK rule holds, the one whose event carried token (control_token), with
 * action: ADBHID_CONTROL_ACTION_ANSWER (data is the report of a GET_REPORT, starting with the
 * Report ID when the descriptor has them; empty for a SET_REPORT, which it accepts), _STALL or
 * _DROP (data empty). A reply to a request that is no longer held (the timeout passed, it was
 * answered, or its uhid device is gone) is dropped without an error.
 * Ownership: Copies data.
 * Blocking: Writes one frame, for up to send_timeout_ms; it does not wait for the agent.
 * Synchronization: Context domain, and also from the event sink, which is the way to answer in
 * time.
 * Returns: ADBHID_OK once the frame is written, or dropped as above; ADBHID_ERR_PARAM for a null
 * Device, a token no event can carry, an unknown action, or data with an action other than
 * ANSWER; ADBHID_ERR_UNSET_FIELD for a zero send_timeout_ms; ADBHID_ERR_OVERFLOW for a length
 * above 4096; a transport error. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_device_control_reply(adbhid_device* device,
                                                                 uint32_t token,
                                                                 adbhid_control_action action,
                                                                 const uint8_t* data, size_t length,
                                                                 uint32_t send_timeout_ms);

/* adbhid_node_manifest
 * What a Node sends.
 * Ownership: As adbhid_spec_manifest; manifest->reports is valid while the Node is open.
 * Returns: ADBHID_OK; ADBHID_ERR_PARAM for a null pointer, a wrong struct_size or a nonzero
 * reserved. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_node_manifest(const adbhid_node* node,
                                                          adbhid_capability_manifest* manifest);

/* adbhid_node_submit
 * Queues the Node's current state as a report.
 * Ownership: The report is built in the library's own send buffer.
 * Blocking: Writes one report of the Node's current state, if it changed, to the adb connection
 * and returns. It does not wait for the device. send_timeout_ms is how long the write may wait for
 * room in the connection; a failure on the device comes back from a later call.
 * Returns: ADBHID_OK, also when there was nothing to send; ADBHID_ERR_PARAM for an invalid Node;
 * ADBHID_ERR_UNSET_FIELD for a zero timeout; ADBHID_ERR_UNSUPPORTED for a Raw Node (use
 * adbhid_raw_submit); ADBHID_ERR_BUSY when the Node's registration is staged; ADBHID_ERR_TIMEOUT
 * when the connection stayed full; a transport error of this or an earlier report. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_node_submit(adbhid_node* node,
                                                        uint32_t send_timeout_ms);

/* adbhid_node_submit_blocking
 * Sends reports until the Node's state has been delivered.
 * Ownership: As adbhid_node_submit.
 * Blocking: Sends reports until the Node's state has been delivered, a mouse's pending movement
 * included, or timeout_ms has passed. Each report's deadline is what is left of timeout_ms. In
 * ADBHID_EVENT_CALLER_POLL mode this call also reads from the connections.
 * Returns: ADBHID_OK; ADBHID_ERR_PARAM for an invalid Node; ADBHID_ERR_UNSET_FIELD for a zero
 * timeout; ADBHID_ERR_BUSY when the Node's registration is staged; ADBHID_ERR_TIMEOUT when
 * timeout_ms passed first; a transport error of a report. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_node_submit_blocking(adbhid_node* node,
                                                                 uint32_t timeout_ms);

/* ---- Input ------------------------------------------------------------------------------
 * These calls change a Node's state; adbhid_node_submit sends it. None of them blocks, allocates
 * or does I/O. Each belongs to the Context domain and works only on a Node of its own profile.
 * A press and the release after it are never merged: until the report carrying the press has
 * completed, the release is refused with ADBHID_ERR_BUSY, so a quick tap is not lost. Every input
 * call returns:
 *   ADBHID_OK; ADBHID_ERR_PARAM for a Node of another profile or a value out of range;
 *   ADBHID_ERR_BUSY while the Node's report is in flight or an opposite edge is unsent;
 *   ADBHID_ERR_NO_DEVICE once the device is gone; the call's own results listed with it. */

/* adbhid_keyboard_key
 * Presses (down 1) or releases (down 0) one Keyboard page Usage, a modifier or a key of the Spec's
 * range. Closing the Node releases every key still down.
 * Returns: As every input call, ADBHID_OK through ADBHID_ERR_NO_DEVICE. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_keyboard_key(adbhid_node* node, uint16_t usage,
                                                         uint32_t down);

/* adbhid_mouse_move
 * Adds to the pending X and Y movement. A report carries as much as the fields hold and keeps the
 * rest for the next one.
 * Returns: As every input call, ADBHID_OK through ADBHID_ERR_NO_DEVICE; ADBHID_ERR_OVERFLOW when
 * the 64-bit pending total overflows. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_mouse_move(adbhid_node* node, int32_t dx, int32_t dy);

/* adbhid_mouse_scroll
 * Adds to the pending wheel and pan movement, as adbhid_mouse_move does.
 * Returns: As every input call, ADBHID_OK through ADBHID_ERR_NO_DEVICE; ADBHID_ERR_UNSUPPORTED
 * for a nonzero value on a field the Spec lacks; ADBHID_ERR_OVERFLOW when the 64-bit pending total
 * overflows. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_mouse_scroll(adbhid_node* node, int32_t wheel,
                                                         int32_t pan);

/* adbhid_mouse_button
 * Presses (down 1) or releases (down 0) button 1 to button_count.
 * Returns: As every input call, ADBHID_OK through ADBHID_ERR_NO_DEVICE. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_mouse_button(adbhid_node* node, uint32_t button,
                                                         uint32_t down);

/* adbhid_toggle_usage
 * Presses (down 1) or releases (down 0) one Usage of the Spec's allow-list; any number may be
 * pressed at once. Closing the Node releases every Usage still down.
 * Returns: As every input call, ADBHID_OK through ADBHID_ERR_NO_DEVICE. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_toggle_usage(adbhid_node* node, uint16_t usage,
                                                         uint32_t down);

/* adbhid_gamepad_button
 * Presses (down 1) or releases (down 0) button 1 to button_count.
 * Returns: As every input call, ADBHID_OK through ADBHID_ERR_NO_DEVICE. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_gamepad_button(adbhid_node* node, uint32_t button,
                                                           uint32_t down);

/* adbhid_gamepad_axis
 * Sets axes[axis_index] of the Spec to value, which must be in its logical range.
 * Returns: As every input call, ADBHID_OK through ADBHID_ERR_NO_DEVICE. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_gamepad_axis(adbhid_node* node, size_t axis_index,
                                                         int32_t value);

/* adbhid_gamepad_dpad
 * Sets the D-pad from four 0/1 directions. With a Hat, up and down (or left and right) together
 * are refused and no direction sends the Null state; with four buttons the bits go out as given.
 * Returns: As every input call, ADBHID_OK through ADBHID_ERR_NO_DEVICE; ADBHID_ERR_PARAM also
 * when the Spec has no D-pad. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_gamepad_dpad(adbhid_node* node, uint32_t up,
                                                         uint32_t down, uint32_t right,
                                                         uint32_t left);

/* adbhid_touchscreen_contact
 * down 1 places contact_id in a free slot, or moves it if it is already down; down 0 lifts it at
 * x, y. A lifted contact_id can be placed again once its lift has been sent. While a frame split
 * over several reports is being sent, every call is refused with ADBHID_ERR_BUSY.
 * Ownership: Copies extra, which may be null (every optional field 0).
 * Synchronization: Context domain.
 * Returns: As every input call, ADBHID_OK through ADBHID_ERR_NO_DEVICE; ADBHID_ERR_PARAM also for
 * lifting a contact_id that is not down; ADBHID_ERR_BUSY also for placing one whose lift is
 * unsent; ADBHID_ERR_OVERFLOW when every slot is taken. */
ADBHID_API adbhid_result ADBHID_CALL
adbhid_touchscreen_contact(adbhid_node* node, uint32_t contact_id, uint32_t down, int32_t x,
                           int32_t y, const adbhid_touchscreen_extra* extra);

/* adbhid_touchpad_contact
 * As adbhid_touchscreen_contact, for a Touchpad Node.
 * Ownership: Copies extra, which may be null.
 * Synchronization: Context domain.
 * Returns: As adbhid_touchscreen_contact, ADBHID_OK through ADBHID_ERR_OVERFLOW. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_touchpad_contact(adbhid_node* node, uint32_t contact_id,
                                                             uint32_t down, int32_t x, int32_t y,
                                                             const adbhid_touchpad_extra* extra);

/* adbhid_touchpad_button
 * Presses (down 1) or releases (down 0) click button 1 to button_count.
 * Synchronization: Context domain.
 * Returns: As every input call, ADBHID_OK through ADBHID_ERR_NO_DEVICE. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_touchpad_button(adbhid_node* node, uint32_t button,
                                                            uint32_t down);

/* adbhid_pen_update
 * Sets the whole pen state. in_range 0 takes the pen away: In Range, Tip, pressure, Invert and the
 * barrel bits go out as 0 with the sample's own X, Y, tilt and twist, so repeat the last position
 * to leave the pointer where it was. Switching between tip and eraser while in range first sends
 * an out-of-range report.
 * Ownership: Copies sample.
 * Returns: As every input call, ADBHID_OK through ADBHID_ERR_NO_DEVICE. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_pen_update(adbhid_node* node,
                                                       const adbhid_pen_sample* sample);

/* adbhid_digitizer_update
 * As adbhid_pen_update, for a Digitizer Node.
 * Ownership: Copies sample.
 * Returns: As every input call, ADBHID_OK through ADBHID_ERR_NO_DEVICE. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_digitizer_update(adbhid_node* node,
                                                             const adbhid_digitizer_sample* sample);

/* adbhid_battery_update
 * Sets the battery level of a Node whose Spec has enable_battery. It goes out with the next
 * adbhid_node_submit that has no input report to send, and only when it changed. A level not yet
 * sent is dropped on close.
 * Returns: As every input call, ADBHID_OK through ADBHID_ERR_NO_DEVICE; ADBHID_ERR_PARAM also for
 * a Node without a battery report. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_battery_update(adbhid_node* node, int32_t strength);

/* adbhid_raw_submit
 * Sends one report of a Raw Spec's Node.
 * Ownership: Copies report.
 * Blocking: Writes the report to the adb connection and returns. It does not wait for the device.
 * send_timeout_ms is how long the write may wait for room in the connection.
 * Returns: ADBHID_OK; ADBHID_ERR_PARAM for a Node that is not Raw, a null report, a Report ID or
 * length the Spec does not accept, or nonzero padding bits; ADBHID_ERR_UNSET_FIELD for a zero
 * timeout; ADBHID_ERR_BUSY when the Node's registration is staged; ADBHID_ERR_TIMEOUT when the
 * connection stayed full; a transport error of this or an earlier report. */
ADBHID_API adbhid_result ADBHID_CALL adbhid_raw_submit(adbhid_node* node, const uint8_t* report,
                                                       size_t length, uint32_t send_timeout_ms);

#ifdef __cplusplus
}
#endif

#endif

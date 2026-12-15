#ifndef FOGRESCUE_C_API_FOGRESCUE_ALGORITHM_H
#define FOGRESCUE_C_API_FOGRESCUE_ALGORITHM_H

/*
 * FogRescue Simulator algorithm C ABI (version 1, draft in-process ABI).
 *
 * Algorithms implemented in C or C++ receive only compliant observations
 * (frame pixels and timing metadata), simulation time and a debug output sink.
 * The scene definition and world ground truth are never passed through this ABI.
 * All pointers passed to a callback are valid only for the duration of that call.
 */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FOGRE_ALGORITHM_ABI_VERSION 1u

#if defined(_WIN32) && defined(FOGRE_ALGORITHM_BUILDING_DLL)
#define FOGRE_ALGORITHM_API __declspec(dllexport)
#elif defined(FOGRE_ALGORITHM_BUILDING_DLL)
#define FOGRE_ALGORITHM_API __attribute__((visibility("default")))
#else
#define FOGRE_ALGORITHM_API
#endif

#define FOGRE_ALGORITHM_ENTRY_NAME "fogre_algorithm_get_ops_v1"

typedef enum fogre_status { FOGRE_ALG_OK = 0, FOGRE_ALG_ERROR = 1 } fogre_status_t;

typedef enum fogre_steering_kind {
    FOGRE_STEERING_FRONT_WHEEL_RAD = 1,
    FOGRE_STEERING_YAW_RATE_RAD_S = 2,
    FOGRE_STEERING_SERVO_SHAFT_RAD = 3
} fogre_steering_kind_t;

typedef enum fogre_pixel_format {
    FOGRE_PIXEL_RGB8 = 1,
    FOGRE_PIXEL_BGR8 = 2,
    FOGRE_PIXEL_GRAY8 = 3
} fogre_pixel_format_t;

typedef enum fogre_observation_source {
    FOGRE_SOURCE_VIRTUAL_CAMERA = 1,
    FOGRE_SOURCE_SCREEN_CAPTURE = 2
} fogre_observation_source_t;

typedef struct fogre_frame_view
{
    uint32_t schema_version;
    uint64_t frame_id;
    uint64_t session_generation;
    int64_t capture_time_ns;
    int64_t delivery_time_ns;
    int32_t source;       /* fogre_observation_source_t */
    int32_t pixel_format; /* fogre_pixel_format_t */
    int32_t width;
    int32_t height;
    uint32_t channels;
    uint32_t stride; /* bytes per row */
    const uint8_t* data;
    size_t byte_size;
} fogre_frame_view_t;

typedef struct fogre_observation_view
{
    uint64_t session_generation;
    int32_t has_frame; /* 0 or 1; when 0 the frame fields are zeroed */
    fogre_frame_view_t frame;
} fogre_observation_view_t;

typedef struct fogre_command
{
    int32_t has_command; /* 0 or 1 */
    double speed_mps;
    int32_t steering_kind; /* fogre_steering_kind_t */
    double steering_value;
} fogre_command_t;

/* Adapter-owned debug output sink; callbacks copy data immediately.
 * Strings must be null-terminated UTF-8. The adapter bounds each copied string
 * to 1024 bytes and accepts at most 256 texts / 1024 detections per step. */
typedef struct fogre_debug_sink
{
    void* user_data;
    void (*emit_text)(void* user_data, const char* text_utf8);
    void (*emit_detection)(void* user_data, const char* label_utf8, double confidence, double x_px,
                           double y_px, double width_px, double height_px);
} fogre_debug_sink_t;

typedef struct fogre_algorithm_ops
{
    size_t struct_size;   /* must equal sizeof(fogre_algorithm_ops_t) */
    uint32_t abi_version; /* must equal FOGRE_ALGORITHM_ABI_VERSION */
    void* user_data;
    fogre_status_t (*on_init)(void* user_data);
    fogre_status_t (*on_step)(void* user_data, const fogre_observation_view_t* observation,
                              int64_t sim_time_ns, fogre_command_t* out_command,
                              fogre_debug_sink_t* debug_sink);
    /* Optional lifecycle callbacks; may be NULL. */
    void (*on_reset)(void* user_data);
    void (*on_shutdown)(void* user_data);
} fogre_algorithm_ops_t;

/* Shared-library entry symbol signature. The plugin exports:
 *   FOGRE_ALGORITHM_API fogre_status_t fogre_algorithm_get_ops_v1(fogre_algorithm_ops_t* out_ops);
 * which fills out_ops (including struct_size and abi_version) and returns FOGRE_ALG_OK.
 */
typedef fogre_status_t (*fogre_algorithm_get_ops_v1_fn)(fogre_algorithm_ops_t* out_ops);

/*
 * FogRescue Simulator algorithm C ABI (version 2, multi-sensor extension).
 *
 * v2 keeps the v1 entry point available for compatibility and adds a
 * sensor-aware entry point. Plugins may export only v1 or only v2; the loader
 * prefers v2 when present. Sensor observations are still compliant measurements
 * (never ground-truth labels or map topology) and may be delivered without a
 * camera frame when sensor-triggered scheduling is enabled.
 */

#define FOGRE_ALGORITHM_ABI_VERSION_V2 2u
#define FOGRE_ALGORITHM_ENTRY_NAME_V2 "fogre_algorithm_get_ops_v2"

typedef enum fogre_range_sensor_kind {
    FOGRE_RANGE_SENSOR_RADAR = 1,
    FOGRE_RANGE_SENSOR_TOF = 2
} fogre_range_sensor_kind_t;

typedef struct fogre_imu_sample
{
    int32_t valid; /* 0 or 1 */
    int64_t sample_time_ns;
    int64_t delivery_time_ns;
    double accel_forward_mps2;
    double accel_left_mps2;
    double accel_up_mps2;
    double gyro_yaw_radps;
} fogre_imu_sample_t;

typedef struct fogre_encoder_sample
{
    int32_t valid; /* 0 or 1 */
    int64_t sample_time_ns;
    int64_t delivery_time_ns;
    double left_distance_m;
    double right_distance_m;
    double left_speed_mps;
    double right_speed_mps;
    int64_t left_ticks;
    int64_t right_ticks;
} fogre_encoder_sample_t;

typedef struct fogre_range_detection
{
    double range_m;
    double bearing_rad;
} fogre_range_detection_t;

typedef struct fogre_range_sensor_sample
{
    int32_t kind;  /* fogre_range_sensor_kind_t */
    int32_t valid; /* 0 or 1 */
    int64_t sample_time_ns;
    int64_t delivery_time_ns;
    const char* sensor_id;                     /* null-terminated UTF-8, valid for this callback */
    const fogre_range_detection_t* detections; /* valid for this callback */
    size_t detection_count;
} fogre_range_sensor_sample_t;

typedef struct fogre_observation_view_v2
{
    uint64_t session_generation;
    int32_t has_frame; /* 0 or 1; frame fields zeroed when 0 */
    fogre_frame_view_t frame;
    int32_t has_imu;
    fogre_imu_sample_t imu;
    int32_t has_encoder;
    fogre_encoder_sample_t encoder;
    size_t range_sensor_count;
    const fogre_range_sensor_sample_t* range_sensors; /* may be NULL when count is 0 */
} fogre_observation_view_v2_t;

typedef struct fogre_algorithm_ops_v2
{
    size_t struct_size;   /* must equal sizeof(fogre_algorithm_ops_v2_t) */
    uint32_t abi_version; /* must equal FOGRE_ALGORITHM_ABI_VERSION_V2 */
    void* user_data;
    fogre_status_t (*on_init)(void* user_data);
    fogre_status_t (*on_step)(void* user_data, const fogre_observation_view_v2_t* observation,
                              int64_t sim_time_ns, fogre_command_t* out_command,
                              fogre_debug_sink_t* debug_sink);
    void (*on_reset)(void* user_data);
    void (*on_shutdown)(void* user_data);
} fogre_algorithm_ops_v2_t;

/* Optional v2 shared-library entry symbol:
 *   FOGRE_ALGORITHM_API fogre_status_t fogre_algorithm_get_ops_v2(
 *       fogre_algorithm_ops_v2_t* out_ops);
 */
typedef fogre_status_t (*fogre_algorithm_get_ops_v2_fn)(fogre_algorithm_ops_v2_t* out_ops);

/*
 * FogRescue Simulator algorithm C ABI (version 3, multi-rate task-kind extension).
 *
 * v3 keeps the v1/v2 entry points available and adds a task-aware entry point.
 * The host prefers v3 when exported, then v2, then v1. Plugins that do not
 * export v3 retain observation-only semantics (v1/v2 task kinds are never
 * delivered for decision/control/emergency tasks).
 *
 * A v3 plugin advertises accepted task kinds via the bitmask
 * `accepted_task_kinds`. The mask must include FOGRE_TASK_KIND_BIT_OBSERVATION
 * (so camera/sensor-triggered observation calls keep their legacy meaning) and
 * may include any of DECISION/CONTROL/EMERGENCY. Unknown bits or reserved
 * fields must be zero. Sensor fields follow the v2 contract; task kinds other
 * than OBSERVATION are delivered without a camera frame and carry the latest
 * compliant sensor bundle.
 */

#define FOGRE_ALGORITHM_ABI_VERSION_V3 3u
#define FOGRE_ALGORITHM_ENTRY_NAME_V3 "fogre_algorithm_get_ops_v3"

typedef enum fogre_task_kind {
    FOGRE_TASK_OBSERVATION = 1,
    FOGRE_TASK_DECISION = 2,
    FOGRE_TASK_CONTROL = 3,
    FOGRE_TASK_EMERGENCY = 4
} fogre_task_kind_t;

#define FOGRE_TASK_KIND_BIT_OBSERVATION (1u << 0)
#define FOGRE_TASK_KIND_BIT_DECISION (1u << 1)
#define FOGRE_TASK_KIND_BIT_CONTROL (1u << 2)
#define FOGRE_TASK_KIND_BIT_EMERGENCY (1u << 3)
#define FOGRE_TASK_KIND_BIT_ALL                                       \
    (FOGRE_TASK_KIND_BIT_OBSERVATION | FOGRE_TASK_KIND_BIT_DECISION | \
     FOGRE_TASK_KIND_BIT_CONTROL | FOGRE_TASK_KIND_BIT_EMERGENCY)

typedef struct fogre_observation_view_v3
{
    uint64_t session_generation;
    int32_t has_frame; /* 0 or 1; frame fields zeroed when 0 */
    fogre_frame_view_t frame;
    int32_t has_imu;
    fogre_imu_sample_t imu;
    int32_t has_encoder;
    fogre_encoder_sample_t encoder;
    size_t range_sensor_count;
    const fogre_range_sensor_sample_t* range_sensors; /* may be NULL when count is 0 */
    int32_t task_kind;                                /* fogre_task_kind_t */
    int32_t reserved;                                 /* always 0 */
} fogre_observation_view_v3_t;

typedef struct fogre_algorithm_ops_v3
{
    size_t struct_size;   /* must equal sizeof(fogre_algorithm_ops_v3_t) */
    uint32_t abi_version; /* must equal FOGRE_ALGORITHM_ABI_VERSION_V3 */
    void* user_data;
    uint32_t accepted_task_kinds; /* bitmask of FOGRE_TASK_KIND_BIT_*; must include OBSERVATION */
    uint32_t reserved;            /* must be 0 */
    fogre_status_t (*on_init)(void* user_data);
    fogre_status_t (*on_step)(void* user_data, const fogre_observation_view_v3_t* observation,
                              int64_t sim_time_ns, fogre_command_t* out_command,
                              fogre_debug_sink_t* debug_sink);
    void (*on_reset)(void* user_data);
    void (*on_shutdown)(void* user_data);
} fogre_algorithm_ops_v3_t;

/* Optional v3 shared-library entry symbol:
 *   FOGRE_ALGORITHM_API fogre_status_t fogre_algorithm_get_ops_v3(
 *       fogre_algorithm_ops_v3_t* out_ops);
 */
typedef fogre_status_t (*fogre_algorithm_get_ops_v3_fn)(fogre_algorithm_ops_v3_t* out_ops);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* FOGRESCUE_C_API_FOGRESCUE_ALGORITHM_H */

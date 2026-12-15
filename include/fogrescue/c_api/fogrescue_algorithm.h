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

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* FOGRESCUE_C_API_FOGRESCUE_ALGORITHM_H */

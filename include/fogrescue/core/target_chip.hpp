#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "fogrescue/core/time.hpp"

namespace fogrescue::core {

/// Vendor-published Loongson target-chip reference profile (not a cycle-accurate
/// microarchitecture model and not a substitute for official competition rules).
/// Values are transcribed from public Loongson product/datasheet information
/// (verified 2026-12-17; see ADR-051 for source links and evidence caveats).
struct TargetChipProfile
{
    std::string id;  // "loongson_2k0300" | "loongson_2k0301"
    std::string display_name;
    std::string vendor;
    std::string isa;
    std::string cpu_core;  // "LA264" single-core 64-bit dual-issue scalar core
    std::uint32_t core_count = 1;
    std::uint64_t max_frequency_hz = 0;
    std::uint32_t l1i_bytes = 0;
    std::uint32_t l1d_bytes = 0;
    std::uint32_t l2_bytes = 0;
    /// Short vendor description (bus width/rate/ECC); not parsed by the simulator.
    std::string memory_description;
    /// On-package integrated RAM (2K0301: 4Gb = 512 MiB). 0 means external RAM
    /// required (2K0300) and integrated-RAM checks are not applied.
    std::uint64_t integrated_ram_bytes = 0;
    /// Documented peripheral capacities (vendor datasheet).
    std::uint32_t pwm_channels = 0;
    std::uint32_t timer_groups = 0;
    std::uint32_t adc_channels = 0;
    std::uint32_t adc_resolution_bits = 0;
    std::uint32_t usb2_ports = 0;
    std::uint32_t lcd_interfaces = 0;
    std::uint32_t gmac_interfaces = 0;
    std::uint32_t can_fd_interfaces = 0;
    std::uint32_t spi_interfaces = 0;
    std::uint32_t i2c_interfaces = 0;
    std::uint32_t uart_interfaces = 0;
    std::uint32_t gpio_count = 0;
    bool has_npu = false;
    bool has_gpu = false;
    bool has_mipi_csi = false;
    /// Provenance / calibration marker.
    std::string evidence_status;  // "vendor_published_not_cycle_accurate"
    std::string source_document;
    std::string source_url;
    std::string data_verified_date;  // ISO date of research
};

/// Built-in vendor reference profiles. Unknown chip ids return nullopt rather
/// than silently falling back to another chip.
auto find_target_chip_profile(std::string_view id) -> std::optional<TargetChipProfile>;
auto target_chip_profiles() -> std::vector<TargetChipProfile> const&;

/// Hardware resource requirements a candidate experiment/model/board plan would
/// place on the target chip (all counts are explicit; zero means unused).
struct ChipResourceRequirements
{
    std::uint32_t pwm_channels = 0;
    std::uint32_t timer_groups = 0;
    std::uint32_t adc_channels = 0;
    std::uint32_t usb2_ports = 0;
    std::uint32_t lcd_interfaces = 0;
    std::uint32_t gmac_interfaces = 0;
    std::uint32_t can_fd_interfaces = 0;
    std::uint32_t spi_interfaces = 0;
    std::uint32_t i2c_interfaces = 0;
    std::uint32_t uart_interfaces = 0;
    std::uint32_t gpio_count = 0;
    std::uint64_t required_ram_bytes = 0;
    bool requires_npu = false;
    bool requires_gpu = false;
    bool requires_mipi_csi = false;
};

struct ChipResourceCheck
{
    bool fits = true;
    std::vector<std::string> violations;
};

/// Checks explicit requirements against a vendor profile. Integrated-RAM limits
/// are only checked for profiles with on-package RAM (2K0301); 2K0300 relies on
/// external DDR4 and therefore has no fixed on-package RAM limit here.
auto check_chip_resources(TargetChipProfile const& profile,
                          ChipResourceRequirements const& requirements) -> ChipResourceCheck;

/// Scales an explicitly supplied service duration from the frequency at which
/// it was measured/estimated to the effective target CPU frequency using
/// ceil(service_ns * reference_frequency_hz / effective_frequency_hz). This is
/// a single-core CPU frequency scaling model only (no pipeline/cache/ISA
/// microarchitecture simulation). Throws std::invalid_argument for invalid
/// inputs and std::overflow_error when the integer arithmetic would overflow.
auto scale_target_service_time(DurationNs reference_service_ns,
                               std::uint64_t reference_frequency_hz,
                               std::uint64_t effective_frequency_hz) -> DurationNs;

}  // namespace fogrescue::core

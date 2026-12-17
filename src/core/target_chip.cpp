#include "fogrescue/core/target_chip.hpp"

#include <limits>
#include <stdexcept>

namespace fogrescue::core {
namespace {

auto make_loongson_profiles() -> std::vector<TargetChipProfile>
{
    TargetChipProfile ls2k0300;
    ls2k0300.id = "loongson_2k0300";
    ls2k0300.display_name = "Loongson 2K0300 (K300)";
    ls2k0300.vendor = "Loongson Technology";
    ls2k0300.isa = "LoongArch64";
    ls2k0300.cpu_core = "LA264 single-core 64-bit dual-issue scalar core";
    ls2k0300.core_count = 1;
    ls2k0300.max_frequency_hz = 1'000'000'000ULL;
    ls2k0300.l1i_bytes = 32U * 1024U;
    ls2k0300.l1d_bytes = 32U * 1024U;
    ls2k0300.l2_bytes = 512U * 1024U;
    ls2k0300.memory_description = "16-bit DDR4-1600 controller with hardware ECC (external RAM)";
    ls2k0300.integrated_ram_bytes = 0U;
    ls2k0300.pwm_channels = 4U;
    ls2k0300.timer_groups = 3U;
    ls2k0300.adc_channels = 8U;
    ls2k0300.adc_resolution_bits = 12U;
    ls2k0300.usb2_ports = 2U;
    ls2k0300.lcd_interfaces = 1U;
    ls2k0300.gmac_interfaces = 2U;
    ls2k0300.can_fd_interfaces = 4U;
    ls2k0300.spi_interfaces = 4U;
    ls2k0300.i2c_interfaces = 4U;
    ls2k0300.uart_interfaces = 10U;
    ls2k0300.gpio_count = 106U;
    ls2k0300.has_npu = false;
    ls2k0300.has_gpu = false;
    ls2k0300.has_mipi_csi = false;
    ls2k0300.evidence_status = "vendor_published_not_cycle_accurate";
    ls2k0300.source_document =
        "Loongson 2K0300/2K0301 product page and 2K0300 datasheet (public vendor materials)";
    ls2k0300.source_url =
        "https://www.loongson.cn/product/show?id=33 ; https://loongson.cn/product/show?id=45";
    ls2k0300.data_verified_date = "2026-12-17";

    TargetChipProfile ls2k0301 = ls2k0300;
    ls2k0301.id = "loongson_2k0301";
    ls2k0301.display_name = "Loongson 2K0301 (K301)";
    ls2k0301.memory_description =
        "16-bit DDR4-1600 controller with hardware ECC; 4Gb (512 MiB) DDR4 co-packaged";
    ls2k0301.integrated_ram_bytes = 512ULL * 1024ULL * 1024ULL;
    ls2k0301.source_document =
        "Loongson 2K0301 datasheet V1.0 and 2K0300/2K0301 product page (public vendor materials)";
    ls2k0301.source_url =
        "https://loongson.cn/product/show?id=45 ; "
        "https://loongson.cn/uploads/images/2026072010343717211."
        "%e9%be%99%e8%8a%af2K0301%e5%a4%84%e7%90%86%e5%99%a8%e6%95%b0%e6%8d%ae%e6%89%8b%e5%86%8c_"
        "V1.0.pdf";
    ls2k0301.data_verified_date = "2026-12-17";
    return {ls2k0300, ls2k0301};
}

void check_capacity(std::uint32_t required, std::uint32_t available, char const* name,
                    std::vector<std::string>& violations)
{
    if (required > available) {
        violations.push_back(std::string(name) + " required " + std::to_string(required) +
                             " exceeds chip capacity " + std::to_string(available));
    }
}

}  // namespace

auto target_chip_profiles() -> std::vector<TargetChipProfile> const&
{
    static const std::vector<TargetChipProfile> profiles = make_loongson_profiles();
    return profiles;
}

auto find_target_chip_profile(std::string_view id) -> std::optional<TargetChipProfile>
{
    for (auto const& profile : target_chip_profiles()) {
        if (profile.id == id) {
            return profile;
        }
    }
    return std::nullopt;
}

auto check_chip_resources(TargetChipProfile const& profile,
                          ChipResourceRequirements const& requirements) -> ChipResourceCheck
{
    ChipResourceCheck result;
    check_capacity(requirements.pwm_channels, profile.pwm_channels, "pwm_channels",
                   result.violations);
    check_capacity(requirements.timer_groups, profile.timer_groups, "timer_groups",
                   result.violations);
    check_capacity(requirements.adc_channels, profile.adc_channels, "adc_channels",
                   result.violations);
    check_capacity(requirements.usb2_ports, profile.usb2_ports, "usb2_ports", result.violations);
    check_capacity(requirements.lcd_interfaces, profile.lcd_interfaces, "lcd_interfaces",
                   result.violations);
    check_capacity(requirements.gmac_interfaces, profile.gmac_interfaces, "gmac_interfaces",
                   result.violations);
    check_capacity(requirements.can_fd_interfaces, profile.can_fd_interfaces, "can_fd_interfaces",
                   result.violations);
    check_capacity(requirements.spi_interfaces, profile.spi_interfaces, "spi_interfaces",
                   result.violations);
    check_capacity(requirements.i2c_interfaces, profile.i2c_interfaces, "i2c_interfaces",
                   result.violations);
    check_capacity(requirements.uart_interfaces, profile.uart_interfaces, "uart_interfaces",
                   result.violations);
    check_capacity(requirements.gpio_count, profile.gpio_count, "gpio_count", result.violations);
    if (profile.integrated_ram_bytes > 0U &&
        requirements.required_ram_bytes > profile.integrated_ram_bytes) {
        result.violations.push_back(
            "required_ram_bytes " + std::to_string(requirements.required_ram_bytes) +
            " exceeds integrated RAM " + std::to_string(profile.integrated_ram_bytes));
    }
    if (requirements.requires_npu && !profile.has_npu) {
        result.violations.push_back("profile has no NPU");
    }
    if (requirements.requires_gpu && !profile.has_gpu) {
        result.violations.push_back("profile has no GPU");
    }
    if (requirements.requires_mipi_csi && !profile.has_mipi_csi) {
        result.violations.push_back("profile has no MIPI-CSI camera interface");
    }
    result.fits = result.violations.empty();
    return result;
}

auto scale_target_service_time(DurationNs reference_service_ns,
                               std::uint64_t reference_frequency_hz,
                               std::uint64_t effective_frequency_hz) -> DurationNs
{
    if (reference_service_ns < 0) {
        throw std::invalid_argument("reference service time must be non-negative");
    }
    if (reference_frequency_hz == 0U || effective_frequency_hz == 0U) {
        throw std::invalid_argument("target chip frequencies must be positive");
    }
    if (reference_service_ns == 0 || reference_frequency_hz == effective_frequency_hz) {
        return reference_service_ns;
    }
    const auto service_ns = static_cast<std::uint64_t>(reference_service_ns);
    constexpr std::uint64_t kMax = std::numeric_limits<std::uint64_t>::max();
    if (service_ns > kMax / reference_frequency_hz) {
        throw std::overflow_error("target service time frequency scaling overflow");
    }
    const std::uint64_t numerator = service_ns * reference_frequency_hz;
    const std::uint64_t scaled = numerator / effective_frequency_hz +
                                 (numerator % effective_frequency_hz != 0U ? 1ULL : 0ULL);
    if (scaled > static_cast<std::uint64_t>(std::numeric_limits<DurationNs>::max())) {
        throw std::overflow_error("target service time frequency scaling overflow");
    }
    return static_cast<DurationNs>(scaled);
}

}  // namespace fogrescue::core

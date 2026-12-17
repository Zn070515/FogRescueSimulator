// Loongson 2K0300/2K0301 vendor target-chip reference profile, resource budget
// checks and single-core CPU frequency scaling for explicit target service times.
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>

#include "check.hpp"
#include "fogrescue/core/target_chip.hpp"

using fogrescue::core::ChipResourceCheck;
using fogrescue::core::ChipResourceRequirements;
using fogrescue::core::DurationNs;
using fogrescue::core::find_target_chip_profile;
using fogrescue::core::scale_target_service_time;
using fogrescue::core::target_chip_profiles;
using fogrescue::core::TargetChipProfile;

namespace {

template <typename Exception, typename Fn>
bool throws_as(Fn&& fn)
{
    try {
        fn();
        return false;
    } catch (Exception const&) {
        return true;
    } catch (...) {
        return false;
    }
}

auto has_violation(ChipResourceCheck const& check, std::string const& needle) -> bool
{
    for (auto const& violation : check.violations) {
        if (violation.find(needle) != std::string::npos) {
            return true;
        }
    }
    return false;
}

}  // namespace

int main()
{
    // Built-in vendor reference profiles.
    {
        const auto& profiles = target_chip_profiles();
        FOGRE_CHECK(profiles.size() == 2U);
        const auto k300 = find_target_chip_profile("loongson_2k0300");
        const auto k301 = find_target_chip_profile("loongson_2k0301");
        FOGRE_CHECK(k300.has_value());
        FOGRE_CHECK(k301.has_value());
        FOGRE_CHECK(!find_target_chip_profile("loongson_2k3000").has_value());
        FOGRE_CHECK(!find_target_chip_profile("").has_value());
        if (k300.has_value() && k301.has_value()) {
            for (auto const* profile : {&*k300, &*k301}) {
                FOGRE_CHECK(profile->vendor == "Loongson Technology");
                FOGRE_CHECK(profile->isa == "LoongArch64");
                FOGRE_CHECK(profile->cpu_core.find("LA264") != std::string::npos);
                FOGRE_CHECK(profile->core_count == 1U);
                FOGRE_CHECK(profile->max_frequency_hz == 1'000'000'000ULL);
                FOGRE_CHECK(profile->l1i_bytes == 32U * 1024U);
                FOGRE_CHECK(profile->l1d_bytes == 32U * 1024U);
                FOGRE_CHECK(profile->l2_bytes == 512U * 1024U);
                FOGRE_CHECK(profile->pwm_channels == 4U);
                FOGRE_CHECK(profile->timer_groups == 3U);
                FOGRE_CHECK(profile->adc_channels == 8U);
                FOGRE_CHECK(profile->adc_resolution_bits == 12U);
                FOGRE_CHECK(profile->usb2_ports == 2U);
                FOGRE_CHECK(profile->lcd_interfaces == 1U);
                FOGRE_CHECK(profile->gmac_interfaces == 2U);
                FOGRE_CHECK(profile->can_fd_interfaces == 4U);
                FOGRE_CHECK(profile->spi_interfaces == 4U);
                FOGRE_CHECK(profile->i2c_interfaces == 4U);
                FOGRE_CHECK(profile->uart_interfaces == 10U);
                FOGRE_CHECK(profile->gpio_count == 106U);
                FOGRE_CHECK(!profile->has_npu);
                FOGRE_CHECK(!profile->has_gpu);
                FOGRE_CHECK(!profile->has_mipi_csi);
                FOGRE_CHECK(profile->evidence_status == "vendor_published_not_cycle_accurate");
                FOGRE_CHECK(!profile->source_document.empty());
                FOGRE_CHECK(!profile->source_url.empty());
                FOGRE_CHECK(profile->data_verified_date == "2026-12-17");
            }
            // 2K0300 uses external DDR4; 2K0301 co-packages 4Gb = 512 MiB.
            FOGRE_CHECK(k300->integrated_ram_bytes == 0U);
            FOGRE_CHECK(k301->integrated_ram_bytes == 512ULL * 1024ULL * 1024ULL);
            FOGRE_CHECK(k300->id == "loongson_2k0300");
            FOGRE_CHECK(k301->id == "loongson_2k0301");
        }
    }

    // Resource budget checks against documented peripheral capacities.
    {
        const auto k301 = find_target_chip_profile("loongson_2k0301");
        FOGRE_CHECK(k301.has_value());
        if (k301.has_value()) {
            ChipResourceRequirements within;
            within.pwm_channels = 4U;
            within.timer_groups = 3U;
            within.adc_channels = 8U;
            within.usb2_ports = 2U;
            within.lcd_interfaces = 1U;
            within.gmac_interfaces = 2U;
            within.can_fd_interfaces = 4U;
            within.spi_interfaces = 4U;
            within.i2c_interfaces = 4U;
            within.uart_interfaces = 10U;
            within.gpio_count = 106U;
            within.required_ram_bytes = k301->integrated_ram_bytes;
            ChipResourceCheck check = fogrescue::core::check_chip_resources(*k301, within);
            FOGRE_CHECK(check.fits);
            FOGRE_CHECK(check.violations.empty());

            ChipResourceRequirements too_much;
            too_much.pwm_channels = 5U;
            too_much.timer_groups = 4U;
            too_much.adc_channels = 9U;
            too_much.usb2_ports = 3U;
            too_much.lcd_interfaces = 2U;
            too_much.gmac_interfaces = 3U;
            too_much.can_fd_interfaces = 5U;
            too_much.spi_interfaces = 5U;
            too_much.i2c_interfaces = 5U;
            too_much.uart_interfaces = 11U;
            too_much.gpio_count = 107U;
            check = fogrescue::core::check_chip_resources(*k301, too_much);
            FOGRE_CHECK(!check.fits);
            FOGRE_CHECK(has_violation(check, "pwm_channels"));
            FOGRE_CHECK(has_violation(check, "timer_groups"));
            FOGRE_CHECK(has_violation(check, "adc_channels"));
            FOGRE_CHECK(has_violation(check, "usb2_ports"));
            FOGRE_CHECK(has_violation(check, "lcd_interfaces"));
            FOGRE_CHECK(has_violation(check, "gmac_interfaces"));
            FOGRE_CHECK(has_violation(check, "can_fd_interfaces"));
            FOGRE_CHECK(has_violation(check, "spi_interfaces"));
            FOGRE_CHECK(has_violation(check, "i2c_interfaces"));
            FOGRE_CHECK(has_violation(check, "uart_interfaces"));
            FOGRE_CHECK(has_violation(check, "gpio_count"));

            // Capability checks: no NPU/GPU/MIPI-CSI on K300/K301.
            ChipResourceRequirements accelerators;
            accelerators.requires_npu = true;
            check = fogrescue::core::check_chip_resources(*k301, accelerators);
            FOGRE_CHECK(!check.fits);
            FOGRE_CHECK(has_violation(check, "no NPU"));
            accelerators = ChipResourceRequirements{};
            accelerators.requires_gpu = true;
            check = fogrescue::core::check_chip_resources(*k301, accelerators);
            FOGRE_CHECK(!check.fits && has_violation(check, "no GPU"));
            accelerators = ChipResourceRequirements{};
            accelerators.requires_mipi_csi = true;
            check = fogrescue::core::check_chip_resources(*k301, accelerators);
            FOGRE_CHECK(!check.fits && has_violation(check, "no MIPI-CSI"));

            // Integrated RAM limit applies to 2K0301; 2K0300 relies on external DDR4.
            ChipResourceRequirements ram;
            ram.required_ram_bytes = k301->integrated_ram_bytes + 1U;
            check = fogrescue::core::check_chip_resources(*k301, ram);
            FOGRE_CHECK(!check.fits && has_violation(check, "required_ram_bytes"));
            const auto k300 = find_target_chip_profile("loongson_2k0300");
            FOGRE_CHECK(k300.has_value());
            if (k300.has_value()) {
                check = fogrescue::core::check_chip_resources(*k300, ram);
                FOGRE_CHECK(check.fits);
            }
        }
    }

    // Frequency scaling: ceil(reference_service_ns * ref / effective).
    {
        FOGRE_CHECK(scale_target_service_time(1'000'000, 1'000'000'000ULL, 1'000'000'000ULL) ==
                    1'000'000);
        FOGRE_CHECK(scale_target_service_time(1'000'000, 1'000'000'000ULL, 500'000'000ULL) ==
                    2'000'000);
        FOGRE_CHECK(scale_target_service_time(1'000'000, 500'000'000ULL, 1'000'000'000ULL) ==
                    500'000);
        // Ceiling: 1 ns at 3 GHz -> 2 MHz? Use 1 ns * 3 / 2 = 1.5 -> 2.
        FOGRE_CHECK(scale_target_service_time(1, 3U, 2U) == 2);
        FOGRE_CHECK(scale_target_service_time(2, 3U, 2U) == 3);
        FOGRE_CHECK(scale_target_service_time(0, 2U, 1U) == 0);
        FOGRE_CHECK(
            throws_as<std::invalid_argument>([] { (void)scale_target_service_time(-1, 1U, 1U); }));
        FOGRE_CHECK(
            throws_as<std::invalid_argument>([] { (void)scale_target_service_time(10, 0U, 1U); }));
        FOGRE_CHECK(
            throws_as<std::invalid_argument>([] { (void)scale_target_service_time(10, 10U, 0U); }));
        FOGRE_CHECK(throws_as<std::overflow_error>([] {
            (void)scale_target_service_time(std::numeric_limits<DurationNs>::max(), 2U, 1U);
        }));
    }

    return fogrescue::test::summary("test_target_chip");
}

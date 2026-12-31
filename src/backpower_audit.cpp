// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/backpower_audit.hpp"

#include <algorithm>
#include <map>

namespace kr::backpower {
namespace {

bool blank(const std::string& text) {
    return text.find_first_not_of(" \t\r\n\v\f") == std::string::npos;
}

bool documented(const PinVoltageLimit& limit) {
    if (blank(limit.source)) return false;
    if (limit.not_applicable) return !limit.uv;
    return limit.uv && *limit.uv > 0 && *limit.uv <= kMaxPinMicrovolts;
}

Pin bind_pin(const ShutdownPin& input, const std::string& net, const std::string& rail) {
    const auto& check = input.check;
    const auto& spec = check.spec;
    Pin pin;
    pin.name = spec.input.ref + "." + spec.input.pin;
    if (spec.state != PowerState::Shutdown || blank(spec.input.ref) || blank(spec.input.pin) ||
        check.input_net != net || check.supply_net != rail || !spec.supply ||
        std::ranges::find(check.gaps, PinVoltageGap::PartNotFitted) != check.gaps.end() ||
        !documented(spec.maximum) || !documented(spec.above_supply))
        return pin;

    // A missing relative limit does not prove that the pin has no supply clamp.
    if (spec.above_supply.uv) {
        pin.rating = Rating::supply_relative;
        pin.maximum_v = *spec.above_supply.uv / 1e6;
        pin.datasheet = spec.above_supply.source;
        pin.saturation_a = input.saturation_a;
        pin.ideality_times_thermal_v = input.ideality_times_thermal_v;
    } else if (spec.maximum.uv) {
        pin.rating = Rating::fixed_voltage;
        pin.maximum_v = *spec.maximum.uv / 1e6;
        pin.datasheet = spec.maximum.source;
    }
    return pin;
}

bool isolated(const ShutdownMode& mode, const mcu_cosim::Pin& controller, const std::string& target) {
    const auto& report = mode.isolation;
    if (!report || report->state != mode.mode || report->status != ProtectionStatus::Pass ||
        report->switches.empty())
        return false;
    const auto source = controller.device_ref + "." + controller.resolved_pin;
    const auto matches = [&](const ProtectionResult& path) {
        return path.from == source && path.to == target && path.status == ProtectionStatus::Pass;
    };
    return std::ranges::any_of(report->connections, matches) &&
           std::ranges::any_of(report->isolation, matches);
}

Result solve_mode(const Domain& domain, const ShutdownMode& mode) {
    OffState state{mode.mode, domain.rail, domain.always_on_v, domain.por_assert_v,
                   domain.off_load_ohm, domain.discharge_ohm, {}};
    Result incomplete;
    incomplete.mode = mode.mode;
    incomplete.rail = domain.rail;
    auto refuse = [&](const std::string& subject, const std::string& fix) {
        incomplete.findings.push_back({"backpower.unassessed", subject, {fix}});
    };

    std::map<mcu_cosim::Pin, const ControllerDrive*> drives;
    for (const auto& drive : mode.drives) {
        const auto& sample = drive.sample;
        if (sample.mode != mode.mode || sample.timestamp_us != mode.drives.front().sample.timestamp_us ||
            !drives.emplace(sample.pin, &drive).second)
            refuse(sample.pin.device_ref + "." + sample.pin.resolved_pin, "Supply one MCU snapshot for this mode.");
    }
    for (const auto& bus : domain.buses) {
        Line line;
        line.net = bus.net;
        line.pull = bus.pull;
        line.pull_ohm = bus.pull_ohm;
        line.vil_v = bus.vil_v;
        line.isolated = bus.gated;
        if (bus.controller) {
            if (auto entry = drives.extract(*bus.controller)) {
                const auto& drive = *entry.mapped();
                line.mcu = drive.sample;
                line.retained_pull_ohm = drive.retained_pull_ohm;
                line.drive_low_ohm = drive.drive_low_ohm;
            } else {
                refuse(bus.net, "Supply a separate MCU sample for this line.");
            }
        }
        for (const auto& input : bus.pins) {
            const auto& pin = line.pins.emplace_back(bind_pin(input, bus.net, domain.rail));
            if (pin.rating == Rating::unknown)
                refuse(pin.name, "Check the shutdown nets and both voltage limits in the data sheet.");
            if (bus.gated && (!bus.controller || !isolated(mode, *bus.controller, pin.name)))
                refuse(pin.name, "Verify the normal path and the open switch for this mode.");
        }
        state.lines.push_back(std::move(line));
    }
    if (!drives.empty()) refuse(domain.rail, "Match each MCU sample to a bus line.");
    if (!incomplete.findings.empty()) return incomplete;

    auto result = audit({&state, 1}).front();
    if (!result.assessed) return result;
    // The solver checks the relative limit on a clamped pin. A lower fixed
    // maximum can also apply when the switched rail rises.
    for (std::size_t i = 0; i < domain.buses.size(); ++i) {
        const auto& bus = domain.buses[i];
        if (bus.gated) continue;
        for (const auto& input : bus.pins) {
            const auto& spec = input.check.spec;
            const double voltage = result.lines[i].bus_v;
            if (spec.maximum.uv && spec.above_supply.uv && voltage > *spec.maximum.uv / 1e6 &&
                voltage <= result.rail_v + *spec.above_supply.uv / 1e6)
                result.findings.push_back({"backpower.abs_max_exceeded", spec.input.ref + "." + spec.input.pin,
                                           {"Reduce the pull-up voltage.", "Isolate the bus."}});
        }
    }
    return result;
}

}  // namespace

std::vector<Result> audit_shutdown(const Domain& domain, std::span<const ShutdownMode> modes) {
    if (modes.empty()) return audit({});
    std::vector<Result> results;
    for (const auto& mode : modes) results.push_back(solve_mode(domain, mode));
    return results;
}

}  // namespace kr::backpower

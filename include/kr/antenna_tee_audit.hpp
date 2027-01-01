// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <complex>
#include <string>
#include <vector>

#include "kr/kicad_pcb.hpp"
#include "kr/rf_feed_poc_audit.hpp"
#include "kr/stackup_dispersion.hpp"

namespace kr {

// Put the selector pad at the junction. DnpLink declares a zero-ohm link.
// The board must also mark the link as DNP.
struct AntennaSelector {
    std::string pad_uuid;
    RfSelector kind = RfSelector::None;
};

struct AntennaLoad {
    std::string external_pad_uuid;
    double effective_er = 0, pad_extension_um = 0, stub_loss_db = 0, low_ghz = 0, high_ghz = 0;
    // Specify the two input impedances at the tee with the cable connected.
    double reference_ohm = 50;
    std::complex<double> antenna_ohm = 50, connected_ohm = 50;
    double connected_efficiency = 1;
};

struct AntennaTee {
    std::string layer;
    Vec2 position_um;
    unsigned degree;
    double stub_um;  // Planar length. Include any via correction in pad_extension_um.
    FeedResult feed;
};

// Check one declared RF net. Return each junction that has no selector.
// Keep the topology finding if the electrical data are absent or invalid.
std::vector<AntennaTee> audit_antenna_tees(const KiCadPcb&, const std::string& net,
                                            const std::vector<AntennaLoad>& loads = {},
                                            const std::vector<AntennaSelector>& selectors = {});

// Use the pin numbers from the connector drawing. The plug must connect
// to the radio and disconnect the normally closed antenna contact.
struct CoaxSwitch {
    std::string reference, common_pin, normally_closed_pin, radio_net, antenna_net;
};
FeedResult audit_coax_switch(const KiCadPcb&, const CoaxSwitch&);

enum class RfNoiseSource { Ddr, Usb3, Inductor };
struct RfNoiseArea {
    RfNoiseSource source;
    Box area_um;  // Project the area onto the board. Include the required clearance.
};

struct CoaxJumper {
    double connector_db_sqrt_ghz = 0, cable_db_cm_sqrt_ghz = 0, min_ghz = 0, max_ghz = 0;
};

// Use the UUIDs of consecutive straight tracks on one layer. Take the
// width from each track. Use the same section and frequency for all tracks.
JumperResult audit_rf_feedline(const KiCadPcb&, const std::vector<std::string>& tracks,
                               const ImpedanceSynthesizer&, StackupTrace section, const CoaxJumper&,
                               const std::vector<RfNoiseArea>& noise = {});

}  // namespace kr

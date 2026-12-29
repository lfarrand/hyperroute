// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

// Item 670. Lengths in metres, temperatures in Celsius, resistances in K/W,
// conductivity in W/(m K), films in W/(m² K). Flow is along +X.
class EcxmlThermalHandoff {
public:
    struct Layer {
        double thickness_m{}, copper_fraction{}; // zero fill for a dielectric ply
    };
    struct Conductivity {
        double k_xy_inplane, k_z_throughplane, thickness_m;
    };
    struct FanPoint {
        double flow_m3_s{}, pressure_pa{};
    };
    struct Vent {
        double y{}, z{}, width{}, height{}, free_ratio{}, loss_coefficient{};
    };
    struct Air {
        double rho = 1.177, cp = 1005, k = 0.02624, nu = 15.89e-6;
    };
    struct Pad {
        double thickness_m{}, k{};
    };
    struct Sink {
        int fins{};
        double fin_height{}, fin_thickness{}, base_thickness{}, k{};
    };
    // Additional passive branches. 0 = junction, 1 = board, 2 = case.
    // Internal node numbers start at 3 and must be contiguous and connected.
    struct Resistor {
        int from{}, to{};
        double kelvin_per_w{};
    };
    struct Package {
        std::string ref, zone;
        double x{}, y{}, z{}, w{}, l{}, h{}; // lower corner in the enclosure
        double r_jb{}, r_jc{}, power_w{}, tj_max_c{};
        std::vector<Resistor> branches;
        std::vector<Pad> pads; // case to sink, or exposed top
        std::optional<Sink> sink;
    };
    struct Model {
        double length{}, width{}, height{}, wall{}, wall_k{}; // outside dimensions
        double inlet_c{}, wall_c{}, emissivity{}, duct_k{}; // Pa/(m³/s)²
        Air air;
        Vent inlet{}, outlet{}; // on the -X and +X walls
        std::vector<FanPoint> fan; // empty for still air
        bool vertical{};
        double pcb_x{}, pcb_y{}, pcb_z{}, pcb_length{}, pcb_width{};
        double pcb_loss_w{}; // uniform copper loss at the underside
        double k_fr4 = 0.3, k_cu = 400;
        std::vector<Layer> layers;
        std::vector<Package> packages;
    };
    enum class Format { json, csv };
    enum class Mode { reduced_order_enclosure_prescreen, imported_cfd_boundary_conditions };
    struct Device {
        std::string ref;
        double tj_c, tb_c, top_c, fluid_c, tj_margin_c;
        double air_inlet_c; // upstream of this station, before its own heat
        double h_conv_top, h_conv_bot, top_flux_w_m2, bottom_flux_w_m2;
    };
    struct Result {
        Mode mode{};
        std::vector<Device> devices;
        double flow_m3_s{}, flow_cfm{}, pressure_pa{}, velocity_m_s{};
        double air_internal_c{}, air_outlet_c{};
        double input_w{}, air_w{}, radiation_w{}, imbalance_w{}, max_residual_w{};
        int iterations{};
        bool within_limits = true;
    };

    // Bind all exchanges to the original board file bytes, including
    // line endings. Invalid or stale inputs throw std::invalid_argument.
    explicit EcxmlThermalHandoff(std::string_view board_bytes);
    const std::string& board_sha256() const { return digest_; }
    static Conductivity conductivity(const Model&);
    std::string export_ecxml(const Model&) const;
    Model parse_ecxml(std::string_view xml) const;

    // No partial result on nonconvergence (std::runtime_error). An imported
    // table must cover each package exactly once, by reference or zone.
    Result prescreen(const Model&) const;
    Result solve_imported(const Model&, Format, std::string_view table) const;

private:
    std::string digest_;
};

}  // namespace kr

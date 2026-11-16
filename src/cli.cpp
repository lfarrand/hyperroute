#include "kr/cli.hpp"

#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>

#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "kr/sexpr.hpp"

namespace fs = std::filesystem;

namespace kr {

namespace {

const char* kUsage = R"(kicad-router 0.1.0 - CPU autorouter for KiCad via Specctra DSN/SES

Usage:
  kicad-router --input board.dsn --output board.ses [options]

Options:
  --grid-um N            routing grid pitch in micrometres (default: automatic)
  --edge-clearance-um N  copper to board-edge clearance (default 500)
  --min-clearance-um N   board-wide minimum clearance floor (default 0)
  --hole-clearance-um N  via drill to other-net copper (default 250)
  --hole-to-hole-um N    via drill to drill (default 250)
  --max-iterations N     negotiation passes (default 40)
  --stall-iterations N   stop after N passes without progress (default 0 = never)
  --via-cost N           via cost in grid steps (default: automatic)
  --time-limit-s N       stop negotiating after N seconds (default: unlimited)
  --report FILE          write a JSON summary
  -v, --verbose          progress messages on stderr
  -h, --help             this text
  --version              print version

In KiCad: File > Export > Specctra DSN, run this tool, then File > Import > Specctra Session.

Exit codes: 0 all routed, 2 session written but some connections unrouted,
            1 error (nothing written), 64 bad command line.
The input file is never modified; --output must be a .ses file and differ from the input.
)";

bool to_double(const std::string& s, double& v) {
    std::size_t pos = 0;
    try {
        v = std::stod(s, &pos);
    } catch (...) {
        return false;
    }
    return pos == s.size();
}

std::string json_str(const std::string& s) {
    std::ostringstream o;
    o << '"';
    for (unsigned char c : s) {
        if (c == '"' || c == '\\')
            o << '\\' << c;
        else if (c < 0x20)
            o << "\\u" << std::hex << std::setw(4) << std::setfill('0') << int(c) << std::dec;
        else
            o << c;
    }
    o << '"';
    return o.str();
}

}  // namespace

int run_cli(const std::vector<std::string>& args, std::ostream& out, std::ostream& err) {
    std::string input, output, report;
    RouterOptions opt;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& a = args[i];
        auto need = [&](double& dst) -> bool {
            if (i + 1 >= args.size() || !to_double(args[i + 1], dst)) {
                err << "error: " << a << " needs a numeric value\n";
                return false;
            }
            ++i;
            return true;
        };
        double v = 0;
        if (a == "-h" || a == "--help") {
            out << kUsage;
            return kExitOk;
        } else if (a == "--version") {
            out << "kicad-router 0.1.0\n";
            return kExitOk;
        } else if (a == "--input" || a == "--output" || a == "--report") {
            if (i + 1 >= args.size()) {
                err << "error: " << a << " needs a path\n";
                return kExitUsage;
            }
            (a == "--input" ? input : a == "--output" ? output : report) = args[++i];
        } else if (a == "--grid-um") {
            if (!need(v) || v < 0) return kExitUsage;
            opt.grid_um = v;
        } else if (a == "--edge-clearance-um") {
            if (!need(v) || v < 0) return kExitUsage;
            opt.edge_clearance_um = v;
        } else if (a == "--min-clearance-um") {
            if (!need(v) || v < 0) return kExitUsage;
            opt.min_clearance_um = v;
        } else if (a == "--hole-clearance-um") {
            if (!need(v) || v < 0) return kExitUsage;
            opt.hole_clearance_um = v;
        } else if (a == "--hole-to-hole-um") {
            if (!need(v) || v < 0) return kExitUsage;
            opt.hole_to_hole_um = v;
        } else if (a == "--max-iterations") {
            if (!need(v) || v < 1) return kExitUsage;
            opt.max_iterations = static_cast<int>(v);
        } else if (a == "--stall-iterations") {
            if (!need(v) || v < 0) return kExitUsage;
            opt.stall_iterations = static_cast<int>(v);
        } else if (a == "--via-cost") {
            if (!need(v) || v < 0) return kExitUsage;
            opt.via_cost = v;
        } else if (a == "--time-limit-s") {
            if (!need(v) || v < 0) return kExitUsage;
            opt.time_limit_s = v;
        } else if (a == "-v" || a == "--verbose") {
            opt.verbose = true;
        } else {
            err << "error: unknown option '" << a << "'\n\n" << kUsage;
            return kExitUsage;
        }
    }
    if (input.empty() || output.empty()) {
        err << "error: --input and --output are required\n\n" << kUsage;
        return kExitUsage;
    }
    std::error_code ec;
    fs::path in_path(input), out_path(output);
    std::string ext = fs::path(output).extension().string();
    for (auto& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (ext != ".ses") {
        err << "error: --output must end in .ses (refusing to write '" << output << "')\n";
        return kExitUsage;
    }
    if (fs::exists(out_path, ec) && fs::equivalent(in_path, out_path, ec)) {
        err << "error: output would overwrite the input file\n";
        return kExitUsage;
    }
    if (in_path.extension() == ".kicad_pcb") {
        err << "error: give the Specctra DSN exported from KiCad (File > Export > Specctra DSN), not the .kicad_pcb\n";
        return kExitUsage;
    }

    Board board;
    try {
        board = read_dsn(read_file(input));
    } catch (const ParseError& e) {
        err << "error: " << input << ": " << e.what() << "\n";
        return kExitError;
    } catch (const std::exception& e) {
        err << "error: " << e.what() << "\n";
        return kExitError;
    }
    if (opt.verbose) {
        opt.log = [&err](const std::string& s) { err << s << "\n"; };
        for (const auto& w : board.warnings) err << "warning: " << w << "\n";
        err << "board: " << board.layers.size() << " layers, " << board.nets.size() << " nets, " << board.pads.size()
            << " pads\n";
    }

    RouteResult res;
    try {
        res = route_board(board, opt);
    } catch (const std::exception& e) {
        err << "error: routing failed: " << e.what() << "\n";
        return kExitError;
    }

    // Write atomically: temp file next to the target, then rename.
    fs::path tmp = out_path;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) {
            err << "error: cannot write '" << tmp.string() << "'\n";
            return kExitError;
        }
        write_ses(f, board, res, out_path.filename().string(), in_path.filename().string());
        f.flush();
        if (!f) {
            err << "error: write failed for '" << tmp.string() << "'\n";
            fs::remove(tmp, ec);
            return kExitError;
        }
    }
    fs::rename(tmp, out_path, ec);
    if (ec) {
        // Windows cannot rename over an existing file.
        fs::remove(out_path, ec);
        fs::rename(tmp, out_path, ec);
        if (ec) {
            err << "error: cannot move '" << tmp.string() << "' to '" << output << "': " << ec.message() << "\n";
            return kExitError;
        }
    }

    int unrouted = res.connections - res.connections_routed;
    out << "routed " << res.connections_routed << "/" << res.connections << " connections, " << res.nets_complete << "/"
        << res.nets_to_route << " nets complete, grid " << res.grid_um << " um, " << res.iterations << " iterations, "
        << std::fixed << std::setprecision(2) << res.seconds << " s\n";
    for (const auto& n : res.notes) err << "note: " << n << "\n";
    if (unrouted > 0) {
        err << "unrouted nets:";
        for (std::size_t i = 0; i < board.nets.size(); ++i)
            if (res.nets[i].connections > 0 && !res.nets[i].complete()) err << " " << board.nets[i].name;
        err << "\n";
    }

    if (!report.empty()) {
        std::ofstream r(report);
        if (!r) {
            err << "error: cannot write report '" << report << "'\n";
            return kExitError;
        }
        r << "{\n  \"input\": " << json_str(input) << ",\n  \"output\": " << json_str(output)
          << ",\n  \"connections\": " << res.connections << ",\n  \"connections_routed\": " << res.connections_routed
          << ",\n  \"nets_to_route\": " << res.nets_to_route << ",\n  \"nets_complete\": " << res.nets_complete
          << ",\n  \"grid_um\": " << res.grid_um << ",\n  \"iterations\": " << res.iterations
          << ",\n  \"nets_dropped_by_verifier\": " << res.nets_dropped_by_verifier << ",\n  \"seconds\": " << res.seconds
          << ",\n  \"unrouted_nets\": [";
        bool first = true;
        for (std::size_t i = 0; i < board.nets.size(); ++i)
            if (res.nets[i].connections > 0 && !res.nets[i].complete()) {
                r << (first ? "" : ", ") << json_str(board.nets[i].name);
                first = false;
            }
        r << "],\n  \"notes\": [";
        for (std::size_t i = 0; i < res.notes.size(); ++i) r << (i ? ", " : "") << json_str(res.notes[i]);
        r << "]\n}\n";
    }
    return unrouted > 0 ? kExitPartial : kExitOk;
}

}  // namespace kr

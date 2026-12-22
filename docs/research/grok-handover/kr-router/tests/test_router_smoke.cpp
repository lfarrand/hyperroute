#include <catch2/catch_test_macros.hpp>
#include "kr/router.hpp"
#include <filesystem>
#include <fstream>

TEST_CASE("Router rejects missing input", "[router]") {
    kr::RouterOptions opts;
    opts.input = "does_not_exist.kicad_pcb";
    opts.output = "out.kicad_pcb";

    kr::Router router(opts);
    auto result = router.run();
    REQUIRE_FALSE(result.success);
    REQUIRE(result.message.find("does not exist") != std::string::npos);
}

TEST_CASE("Router smoke test on dummy board", "[router]") {
    auto tmp = std::filesystem::temp_directory_path() / "kr_test_input.kicad_pcb";
    {
        std::ofstream f(tmp);
        f << "(kicad_pcb (version 20240101))\n";
    }

    kr::RouterOptions opts;
    opts.input = tmp;
    opts.output = std::filesystem::temp_directory_path() / "kr_test_output.kicad_pcb";
    opts.verbose = false;

    kr::Router router(opts);
    auto result = router.run();
    REQUIRE(result.success);
    REQUIRE(std::filesystem::exists(opts.output));
    REQUIRE(result.elapsed_seconds >= 0.0);

    std::filesystem::remove(tmp);
    std::filesystem::remove(opts.output);
}

add_executable(fuzz_dsn fuzz_dsn.cpp)
target_link_libraries(fuzz_dsn PRIVATE kr_core)
target_compile_options(fuzz_dsn PRIVATE -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined)
target_link_options(fuzz_dsn PRIVATE -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined)

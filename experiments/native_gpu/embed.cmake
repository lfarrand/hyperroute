file(READ "${INPUT}" bytes HEX)
string(REGEX REPLACE "(..)" "0x\\1," bytes "${bytes}")
file(WRITE "${OUTPUT}" "alignas(4) constexpr unsigned char prices_spirv[] = {${bytes}};\n")

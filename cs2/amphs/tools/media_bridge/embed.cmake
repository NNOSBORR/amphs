file(READ "${INPUT}" bytes HEX)
string(REGEX REPLACE "(..)" "0x\\1," bytes "${bytes}")
file(WRITE "${OUTPUT}" "#pragma once\nnamespace media { inline constexpr unsigned char bridge_binary[]{${bytes}}; }\n")

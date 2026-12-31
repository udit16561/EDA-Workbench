# v1.5 Z8b: the release signing tool (Qt-free). scripts/make_signing_key.ps1 and package.ps1 run it.
add_executable(eda_sign eda_sign.cpp)
target_link_libraries(eda_sign PRIVATE eda::eda_core eda_monocypher eda::compiler_options bcrypt)

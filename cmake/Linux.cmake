# Wheel Bridge as a native PengVIn mod: the same WheelBridge.cpp, on the
# Windows stand-ins of src/platform/linux. See docs/LINUX.md.
#
#   cmake -B build-linux && cmake --build build-linux -j && ctest --test-dir build-linux -j4
#   cmake --install build-linux --prefix <mods folder>/wheel-bridge

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(PENGVIN_SDK "$ENV{HOME}/PengVIn/crates/pengvin-mod/include" CACHE PATH "Folder of pengvin_mod.h")
if(NOT EXISTS "${PENGVIN_SDK}/pengvin_mod.h")
  message(FATAL_ERROR "pengvin_mod.h not found: set -DPENGVIN_SDK=<PengVIn>/crates/pengvin-mod/include")
endif()
find_package(Threads REQUIRED)

set(layer ${CMAKE_CURRENT_SOURCE_DIR}/src/platform/linux)
add_library(platform OBJECT ${layer}/win32.cpp ${layer}/IniFile.cpp ${layer}/devices.cpp ${layer}/VirtualPad.cpp)
target_include_directories(platform PUBLIC ${layer}/include ${CMAKE_CURRENT_SOURCE_DIR}/src ${PENGVIN_SDK})
target_compile_features(platform PUBLIC cxx_std_17)
target_compile_definitions(platform PUBLIC UNICODE _UNICODE)
target_compile_options(platform PUBLIC -fPIC -fvisibility=hidden -fvisibility-inlines-hidden -fno-gnu-unique -Wall -Wextra)
target_link_libraries(platform PUBLIC Threads::Threads)

# The gearbox function's place and first bytes stay in WheelBridge.cpp only.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS src/WheelBridge.cpp)
file(STRINGS src/WheelBridge.cpp gearbox REGEX "^(constexpr uintptr_t kGearboxUpdateRva|const uint8_t kGearboxPrologue)")
if(NOT gearbox MATCHES "kGearboxUpdateRva = (0x[0-9a-fA-F]+)")
  message(FATAL_ERROR "kGearboxUpdateRva not found in WheelBridge.cpp: update src/platform/linux/GearHook.cpp")
endif()
set(gearbox_rva ${CMAKE_MATCH_1})
if(NOT gearbox MATCHES "kGearboxPrologue\\[8\\] = {([0-9a-fA-Fx, ]+)}")
  message(FATAL_ERROR "kGearboxPrologue not found in WheelBridge.cpp: update src/platform/linux/GearHook.cpp")
endif()
set(gearbox_prologue ${CMAKE_MATCH_1})

add_library(WheelBridge MODULE src/WheelBridge.cpp ${layer}/host.cpp ${layer}/GearHook.cpp)
set_source_files_properties(${layer}/GearHook.cpp PROPERTIES COMPILE_DEFINITIONS
  "WB_GEARBOX_RVA=${gearbox_rva};WB_GEARBOX_PROLOGUE=${gearbox_prologue}")
target_link_libraries(WheelBridge PRIVATE platform)
set_source_files_properties(src/WheelBridge.cpp PROPERTIES COMPILE_OPTIONS "-Wno-narrowing;-Wno-format-truncation")
target_link_options(WheelBridge PRIVATE -Wl,-z,defs,-z,now,-z,relro -Wl,--version-script=${layer}/exports.map)
set_target_properties(WheelBridge PROPERTIES PREFIX "" LINK_DEPENDS ${layer}/exports.map)

add_executable(linux-probe tools/linux-probe/main.cpp tools/linux-probe/force.cpp tools/linux-probe/still.cpp)
target_link_libraries(linux-probe PRIVATE platform)

enable_testing()
add_executable(test_inifile tests/linux/test_inifile.cpp ${layer}/IniFile.cpp)
target_include_directories(test_inifile PRIVATE ${layer})
target_compile_features(test_inifile PRIVATE cxx_std_17)
add_test(NAME inifile COMMAND test_inifile)
add_executable(test_effects tests/linux/test_effects.cpp)
target_include_directories(test_effects PRIVATE ${layer} ${layer}/include)
target_compile_features(test_effects PRIVATE cxx_std_17)
target_compile_definitions(test_effects PRIVATE UNICODE _UNICODE)
add_test(NAME effects COMMAND test_effects)
# linux-probe's force test on a made-up wheel that turns.
add_executable(test_force tests/linux/test_force.cpp)
target_compile_features(test_force PRIVATE cxx_std_17)
target_link_libraries(test_force PRIVATE Threads::Threads)
add_test(NAME force COMMAND test_force $<TARGET_FILE:linux-probe>)
add_test(NAME force_killed COMMAND test_force $<TARGET_FILE:linux-probe> kill)
add_executable(test_still tests/linux/test_still.cpp)
target_compile_features(test_still PRIVATE cxx_std_17)
target_link_libraries(test_still PRIVATE Threads::Threads)
add_test(NAME still COMMAND test_still $<TARGET_FILE:linux-probe>)
set_tests_properties(force force_killed still PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
# Loads the built mod in a stand-in PengVIn and drives with a made-up wheel.
# Needs /dev/uinput; skipped without it.
add_executable(test_mod tests/linux/test_mod.cpp)
target_include_directories(test_mod PRIVATE ${PENGVIN_SDK})
target_compile_features(test_mod PRIVATE cxx_std_17)
target_link_libraries(test_mod PRIVATE ${CMAKE_DL_LIBS} Threads::Threads)
add_test(NAME mod COMMAND test_mod $<TARGET_FILE:WheelBridge> ${CMAKE_CURRENT_SOURCE_DIR}/config/WheelBridge.ini)
add_test(NAME mod_nohook COMMAND test_mod $<TARGET_FILE:WheelBridge> ${CMAKE_CURRENT_SOURCE_DIR}/config/WheelBridge.ini nohook)
set_tests_properties(mod mod_nohook PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60 RESOURCE_LOCK virtual_pad)

# The mod's folder. WheelBridge.ini holds the player's settings: an existing one stays.
install(TARGETS WheelBridge LIBRARY DESTINATION .)
install(FILES packaging/linux/mod.toml LICENSE NOTICE.md DESTINATION .)
install(DIRECTORY skins menu sounds DESTINATION WheelBridge PATTERN "*.md" EXCLUDE)
install(CODE "
  set(ini \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/WheelBridge.ini\")
  if(NOT EXISTS \"\${ini}\")
    file(COPY \"${CMAKE_CURRENT_SOURCE_DIR}/config/WheelBridge.ini\" DESTINATION \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}\")
  endif()")

project(Worklets)
cmake_minimum_required(VERSION 3.16)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(CMAKE_CXX_STANDARD 20)

# Consume shared libraries and headers from prefabs
find_package(fbjni REQUIRED CONFIG)
find_package(ReactAndroid REQUIRED CONFIG)
find_package(hermes-engine REQUIRED CONFIG)

# default CMAKE_CXX_FLAGS: "-g -DANDROID -fdata-sections -ffunction-sections
# -funwind-tables -fstack-protector-strong -no-canonical-prefixes
# -D_FORTIFY_SOURCE=2 -Wformat -Werror=format-security -fstack-protector-all"
include("${REACT_NATIVE_DIR}/ReactAndroid/cmake-utils/folly-flags.cmake")
add_compile_options(${folly_FLAGS})

string(APPEND CMAKE_CXX_FLAGS " -DWORKLETS_VERSION=${WORKLETS_VERSION}\
    -DWORKLETS_FEATURE_FLAGS=\"${WORKLETS_FEATURE_FLAGS}\"")

# HERMES_V1_ENABLED is centralized in react-native-flags.cmake. Reference the
# value so CMake records it as used, otherwise it warns: "Manually-specified
# variables were not used by the project: HERMES_V1_ENABLED"
set(HERMES_V1_ENABLED "${HERMES_V1_ENABLED}")

string(APPEND CMAKE_CXX_FLAGS " -fno-omit-frame-pointer -fstack-protector-all")

if(${WORKLETS_PROFILING})
  string(APPEND CMAKE_CXX_FLAGS " -DWORKLETS_PROFILING")
endif()
if(${IS_REANIMATED_EXAMPLE_APP})
  string(APPEND CMAKE_CXX_FLAGS " -DIS_REANIMATED_EXAMPLE_APP -Wpedantic\
    -Werror=deprecated-declarations")
endif()

if(NOT ${CMAKE_BUILD_TYPE} MATCHES "Debug")
  string(APPEND CMAKE_CXX_FLAGS " -DNDEBUG")
endif()

set(BUILD_DIR "${CMAKE_SOURCE_DIR}/build")
set(ANDROID_CPP_DIR "${CMAKE_SOURCE_DIR}/src/main/cpp")
set(COMMON_CPP_DIR "${CMAKE_SOURCE_DIR}/../Common/cpp")

file(GLOB_RECURSE WORKLETS_COMMON_CPP_SOURCES CONFIGURE_DEPENDS
     "${COMMON_CPP_DIR}/worklets/*.cpp")
file(GLOB_RECURSE WORKLETS_ANDROID_CPP_SOURCES CONFIGURE_DEPENDS
     "${ANDROID_CPP_DIR}/worklets/*.cpp")

add_library(worklets SHARED ${WORKLETS_COMMON_CPP_SOURCES}
                            ${WORKLETS_ANDROID_CPP_SOURCES})

include("${CMAKE_SOURCE_DIR}/cmake/pch-ccache.cmake")
pch_ccache_precompile_headers(worklets "${ANDROID_CPP_DIR}/WorkletsPCH.h")

# Stop Clang from embedding a build timestamp in the .pch. Without this the PCH
# is non-reproducible across builds, so ccache can't reuse it and translation
# units reject a restored PCH as "modified since built".
target_compile_options(
  worklets PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:-Xclang;-fno-pch-timestamp>")

include("${REACT_NATIVE_DIR}/ReactCommon/cmake-utils/react-native-flags.cmake")
target_compile_reactnative_options(worklets PUBLIC)
option(WORKLETS_CPP_O3 "Experimental Worklets-only release C++ O3" OFF)
if(WORKLETS_CPP_O3)
  target_compile_options(
    worklets
    PRIVATE
      "$<$<AND:$<COMPILE_LANGUAGE:CXX>,$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>>>:-O3>"
  )
endif()
# Acknowledge framework-tier APIs when the app opts into RN_STRICT_API.
target_compile_definitions(worklets PRIVATE RN_ALLOW_FRAMEWORKS)

# includes
target_include_directories(worklets PUBLIC "${COMMON_CPP_DIR}"
                                           "${ANDROID_CPP_DIR}")

target_include_directories(
  worklets
  PRIVATE "${REACT_NATIVE_DIR}/ReactCommon"
          "${REACT_NATIVE_DIR}/ReactCommon/yoga"
          "${REACT_NATIVE_DIR}/ReactAndroid/src/main/jni/react/turbomodule"
          "${REACT_NATIVE_DIR}/ReactCommon/react/nativemodule/core/ReactCommon"
          "${REACT_NATIVE_DIR}/ReactCommon/callinvoker"
          "${REACT_NATIVE_DIR}/ReactCommon/runtimeexecutor"
          "${REACT_NATIVE_DIR}/ReactCommon/jsiexecutor"
          "${REACT_NATIVE_DIR}/ReactCommon/react/renderer/graphics/platform/cxx"
)

# build shared lib
set_target_properties(worklets PROPERTIES LINKER_LANGUAGE CXX)

target_link_libraries(worklets android log ReactAndroid::reactnative
                      ReactAndroid::jsi fbjni::fbjni)

target_link_libraries(worklets hermes-engine::hermesvm)

option(WORKLETS_RUST_PROTOTYPE "Build the experimental Rust runtime" OFF)
if(WORKLETS_RUST_PROTOTYPE)
  find_program(WORKLETS_BASH_EXECUTABLE bash)
  if(NOT WORKLETS_BASH_EXECUTABLE)
    message(FATAL_ERROR "[Worklets Rust] bash is required for prototype builds")
  endif()
  set(WORKLETS_RUST_OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/rust-runtime")
  set(WORKLETS_RUST_ARCHIVE
      "${WORKLETS_RUST_OUTPUT_DIR}/libworklets_rust_runtime.a")
  # The legacy NDK toolchain sets CMAKE_SYSTEM_VERSION to 1. The nonlegacy
  # toolchain uses the API level there and does not set ANDROID_PLATFORM_LEVEL.
  if(ANDROID_PLATFORM_LEVEL)
    set(WORKLETS_RUST_ANDROID_API "${ANDROID_PLATFORM_LEVEL}")
  elseif(CMAKE_SYSTEM_VERSION MATCHES "^[0-9]+$")
    set(WORKLETS_RUST_ANDROID_API "${CMAKE_SYSTEM_VERSION}")
  else()
    message(
      FATAL_ERROR "[Worklets Rust] Cannot determine the Android API level")
  endif()
  # Always ask Cargo to check its inputs; its own cache handles incremental
  # builds, including edits to Rust sources without reconfiguring CMake.
  add_custom_target(
    worklets_rust_build
    COMMAND
      "${WORKLETS_BASH_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/build-rust-runtime.sh" --platform
      android --abi "${ANDROID_ABI}" --ndk "${CMAKE_ANDROID_NDK}" --api
      "${WORKLETS_RUST_ANDROID_API}" --output-dir "${WORKLETS_RUST_OUTPUT_DIR}"
    BYPRODUCTS "${WORKLETS_RUST_ARCHIVE}"
    COMMENT "Building Worklets Rust runtime (release, ${ANDROID_ABI})"
    VERBATIM)
  add_library(worklets_rust_runtime STATIC IMPORTED)
  set_target_properties(worklets_rust_runtime
                        PROPERTIES IMPORTED_LOCATION "${WORKLETS_RUST_ARCHIVE}")
  add_dependencies(worklets_rust_runtime worklets_rust_build)
  add_dependencies(worklets worklets_rust_build)
  target_compile_definitions(worklets PRIVATE WORKLETS_RUST_PROTOTYPE=1)
  target_include_directories(
    worklets PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../rust-runtime/include")
  target_link_libraries(worklets worklets_rust_runtime dl log m)
endif()

if(${HERMES_ENABLE_DEBUGGER})
  string(APPEND CMAKE_CXX_FLAGS " -DHERMES_ENABLE_DEBUGGER=1")
endif()

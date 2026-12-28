# the spark profiler as an internal Falcon plugin; everything spark needs is fetched here
cmake_minimum_required(VERSION 3.29)
project(FalconSpark VERSION 0.6.3 LANGUAGES C CXX)

if (NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "FalconSpark builds on Linux only: it links a static libunwind")
endif ()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# gcc's P1689 dependency scan through ccache emits an unusable depfile: no ccache for these
# third-party trees (the server keeps its own launcher)
set(CMAKE_CXX_COMPILER_LAUNCHER "")
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

include(FetchContent)

# before anything looks for them: the first lookup decides for the whole build
set(OPENSSL_USE_STATIC_LIBS ON)
set(ZLIB_USE_STATIC_LIBS ON)

# the same version as the one Falcon pins
set(FALCON_PLUGIN_API_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
FetchContent_Declare(falcon_plugin_api
        GIT_REPOSITORY https://github.com/Falcon-MC/PluginAPI.git
        GIT_TAG V1.1.6)
FetchContent_MakeAvailable(falcon_plugin_api)

# the four header-only/library deps spark's CMakeLists find_package()s with no conan here
FetchContent_Declare(concurrentqueue
        GIT_REPOSITORY https://github.com/cameron314/concurrentqueue.git
        GIT_TAG v1.0.4)
FetchContent_Declare(tomlplusplus
        GIT_REPOSITORY https://github.com/marzer/tomlplusplus.git
        GIT_TAG v3.4.0)
FetchContent_Declare(nlohmann_json
        GIT_REPOSITORY https://github.com/nlohmann/json.git
        GIT_TAG v3.12.0)
FetchContent_Declare(cpptrace
        GIT_REPOSITORY https://github.com/jeremy-rifkin/cpptrace.git
        GIT_TAG v1.0.4)
# gcc 16's module scanner chokes on cpptrace's optional C++20 module wrapper: cpptrace ships
# an official switch to skip it, the static library is complete without it
set(CPPTRACE_DISABLE_CXX_20_MODULES ON)
# spark's signal handler needs a signal-safe unwind: only the libunwind backend provides one
set(CPPTRACE_UNWIND_WITH_LIBUNWIND ON)
set(CPPTRACE_UNWIND_WITH_UNWIND OFF)
# cpptrace's pkg-config branch never matches (it checks libunwind_FOUND instead of
# LIBUNWIND_FOUND), so its find_library fallback always picks the shared system library,
# which crashes in-process at first unwind (function-pointer table only relocates inside
# an executable): pre-seed the cache variables the fallback consumes
set(SPARK_LIBUNWIND_DIR "${CMAKE_CURRENT_BINARY_DIR}/libunwind-static")
set(SPARK_LIBUNWIND_INSTALL "${SPARK_LIBUNWIND_DIR}/install")
set(SPARK_LIBUNWIND_STATIC "${SPARK_LIBUNWIND_INSTALL}/lib/libunwind.a")
set(LIBUNWIND "${SPARK_LIBUNWIND_STATIC}" CACHE FILEPATH "libunwind for cpptrace" FORCE)
set(LIBUNWIND_INCLUDE_DIRS "${SPARK_LIBUNWIND_INSTALL}/include" CACHE PATH "" FORCE)
# spark looks for the header while configuring, before the build has made it: the path is given instead
set(SPARK_LIBUNWIND_INCLUDE_DIR "${SPARK_LIBUNWIND_INSTALL}/include" CACHE PATH "" FORCE)
file(MAKE_DIRECTORY "${SPARK_LIBUNWIND_INSTALL}/include")

# spark formats its messages with <format>, which the gcc of Falcon's releases does not have
FetchContent_Declare(fmt
        GIT_REPOSITORY https://github.com/fmtlib/fmt.git
        GIT_TAG 11.2.0)

FetchContent_MakeAvailable(concurrentqueue tomlplusplus nlohmann_json cpptrace fmt)

# curl, OpenSSL and zlib go into the plugin: the server exports the OpenSSL and zlib it carries, and the shared ones of
# the system would be mixed with them. The curl of Ubuntu 22.04 is also too old for spark
foreach (option IN ITEMS BUILD_SHARED_LIBS BUILD_CURL_EXE BUILD_TESTING BUILD_LIBCURL_DOCS BUILD_MISC_DOCS
        ENABLE_CURL_MANUAL CURL_USE_LIBPSL CURL_USE_LIBSSH2 CURL_BROTLI CURL_ZSTD USE_NGHTTP2 USE_LIBIDN2)
    set(${option} OFF CACHE BOOL "" FORCE)
endforeach ()
foreach (option IN ITEMS BUILD_STATIC_LIBS CURL_USE_OPENSSL CURL_DISABLE_INSTALL HTTP_ONLY)
    set(${option} ON CACHE BOOL "" FORCE)
endforeach ()
FetchContent_Declare(CURL
        GIT_REPOSITORY https://github.com/curl/curl.git
        GIT_TAG curl-8_15_0
        GIT_SHALLOW TRUE
        OVERRIDE_FIND_PACKAGE)

if (NOT TARGET concurrentqueue::concurrentqueue)
    add_library(concurrentqueue::concurrentqueue ALIAS concurrentqueue)
endif ()
# spark includes "moodycamel/concurrentqueue.h": that layout only exists in the installed
# package, so mirror the repo headers under a moodycamel/ prefix for the build tree
set(CONCURRENTQUEUE_SHIM "${CMAKE_CURRENT_BINARY_DIR}/concurrentqueue-include")
file(COPY "${concurrentqueue_SOURCE_DIR}/" DESTINATION "${CONCURRENTQUEUE_SHIM}/moodycamel"
        FILES_MATCHING PATTERN "*.h")
target_include_directories(concurrentqueue INTERFACE "$<BUILD_INTERFACE:${CONCURRENTQUEUE_SHIM}>")
# toml.hpp lives at the repo root, the interface target only carries include/
if (TARGET tomlplusplus_tomlplusplus)
    target_include_directories(tomlplusplus_tomlplusplus INTERFACE "${tomlplusplus_SOURCE_DIR}")
endif ()

# spark runs find_package(<pkg> REQUIRED) for the deps above: empty config stubs route the calls
# to the targets FetchContent already created
set(SPARK_STUB_DIR "${CMAKE_CURRENT_BINARY_DIR}/spark-dep-stubs")
file(MAKE_DIRECTORY "${SPARK_STUB_DIR}")
foreach (pkg IN ITEMS concurrentqueue tomlplusplus nlohmann_json cpptrace)
    set(${pkg}_DIR "${SPARK_STUB_DIR}" CACHE STRING "" FORCE)
    file(WRITE "${SPARK_STUB_DIR}/${pkg}Config.cmake" "# targets provided by FetchContent in plugins/spark\n")
endforeach ()

# system libunwind ships shared-only and its function-pointer table fails to relocate inside a
# shared object (SIGSEGV/PLT errors at first unwind): build a static PIC copy, spark's conan
# package provides the same thing
include(ExternalProject)
set(SPARK_LIBUNWIND_SOURCE "${SPARK_LIBUNWIND_DIR}/src/spark_libunwind")
ExternalProject_Add(spark_libunwind
        URL https://github.com/libunwind/libunwind/releases/download/v1.8.1/libunwind-1.8.1.tar.gz
        URL_HASH SHA256=ddf0e32dd5fafe5283198d37e4bf9decf7ba1770b6e7e006c33e6df79e6a6157
        PREFIX "${SPARK_LIBUNWIND_DIR}"
        CONFIGURE_COMMAND "${SPARK_LIBUNWIND_SOURCE}/configure" "--prefix=${SPARK_LIBUNWIND_INSTALL}"
                "--disable-shared" "--enable-static" "--disable-tests" "--disable-documentation"
                "--disable-minidebuginfo" "--disable-zlibdebuginfo"
                "CC=${CMAKE_C_COMPILER}" "CFLAGS=-fPIC -O2 -g -fno-omit-frame-pointer"
        BUILD_COMMAND make
        INSTALL_COMMAND make install
        BUILD_BYPRODUCTS "${SPARK_LIBUNWIND_STATIC}")

# spark expects a conan-style package folder; point the imported target at the static archive
file(MAKE_DIRECTORY "${SPARK_STUB_DIR}/libunwind-config")
set(libunwind_DIR "${SPARK_STUB_DIR}/libunwind-config" CACHE STRING "" FORCE)
file(WRITE "${SPARK_STUB_DIR}/libunwind-config/libunwindConfig.cmake" "\
if(NOT TARGET libunwind::unwind)
    add_library(libunwind::unwind UNKNOWN IMPORTED)
    set_target_properties(libunwind::unwind PROPERTIES
IMPORTED_LOCATION \"${SPARK_LIBUNWIND_STATIC}\")
endif()
")

set(ENDSTONE_SPARK_BUILD_SELFTEST OFF CACHE BOOL "" FORCE)
set(ENDSTONE_SPARK_BUILD_PLUGIN OFF CACHE BOOL "" FORCE)
set(ENDSTONE_SPARK_GATEWAY_SAMPLER_TESTS OFF CACHE BOOL "" FORCE)

FetchContent_Declare(spark
        GIT_REPOSITORY https://github.com/EndstoneMC/spark.git
        GIT_TAG 2656b5315d17815fdabb420aa26c33d0eafea69f)
FetchContent_MakeAvailable(spark)

# the profile must identify its host as Falcon: upstream hardcodes Endstone/BDS
# branding in the proto writers and bytebin source tags. Rewritten on every
# configure (idempotent string swaps) so a fresh fetch lands correct too.
set(SPARK_SRC "${spark_SOURCE_DIR}/src")
foreach (pair IN ITEMS
        "proto/sampler_data.cpp|pw.string(2, \"Endstone\")|pw.string(2, \"Falcon\")"
        "proto/sampler_data.cpp|pw.string(8, \"Endstone\")|pw.string(8, \"Falcon\")"
        "proto/health_data.cpp|platform_writer.string(2, \"Endstone\")|platform_writer.string(2, \"Falcon\")"
        "proto/health_data.cpp|platform_writer.string(8, \"Endstone\")|platform_writer.string(8, \"Falcon\")"
        "core/profiler/profiler_export.cpp|endstone-spark |falcon-spark "
        "core/profiler/profiler_export.cpp|\"BDS executable SHA-256\"|\"Server executable SHA-256\""
        "application/command/command_registry.cpp|endstone-spark |falcon-spark "
        "application/health/health_command_report.cpp|endstone-spark/|falcon-spark/"
        "application/profiler/profile_exporter.cpp|endstone-spark/|falcon-spark/"
        "application/profiler/profiler_open_orchestrator.cpp|endstone-spark/|falcon-spark/")
    string(REPLACE "|" ";" parts "${pair}")
    list(GET parts 0 rel)
    list(GET parts 1 from)
    list(GET parts 2 to)
    set(path "${SPARK_SRC}/${rel}")
    if (EXISTS "${path}")
        file(READ "${path}" content)
        string(REPLACE "${from}" "${to}" content "${content}")
        file(WRITE "${path}" "${content}")
    endif ()
endforeach ()

function(spark_replace rel from to)
    file(READ "${SPARK_SRC}/${rel}" content)
    string(FIND "${content}" "${to}" done)
    if (NOT done EQUAL -1)
        return()
    endif ()
    string(FIND "${content}" "${from}" found)
    if (found EQUAL -1)
        message(FATAL_ERROR "spark's ${rel} changed: its fix in CMakeLists.txt no longer applies")
    endif ()
    string(REPLACE "${from}" "${to}" content "${content}")
    file(WRITE "${SPARK_SRC}/${rel}" "${content}")
endfunction()

# the live viewer refreshes as a one-minute window opens: that window has no full tick yet and drew
# TPS and MSPT at 0, so one shorter than a second is left out, along with its samples
spark_replace("core/stats/statistics_profile_windows.cpp"
        [[    const std::int32_t last_window = profiling_window::timeToWindow(profile_end_unix_ms - 1, adjustment_ms);
]]
        [[    std::int32_t last_window = profiling_window::timeToWindow(profile_end_unix_ms - 1, adjustment_ms);
    if (last_window > first_window &&
        profile_end_unix_ms - profiling_window::windowStartTime(last_window, adjustment_ms) < 1000) {
        --last_window;
    }
]])
spark_replace("proto/sampler_data.cpp"
        [[        for (const auto &[window, count] : thread.tree->root().times) {
            window_set.insert(window);
]]
        [[        for (const auto &[window, count] : thread.tree->root().times) {
            if (!meta.window_stats.empty() && window > meta.window_stats.rbegin()->first) {
                continue;
            }
            window_set.insert(window);
]])

# spark has no way for its host to fill the viewer's Misc tab: the world metadata carries Falcon's entries
spark_replace("core/metadata/platform_metadata.h"
        [[    std::vector<DataPackInfo> data_packs;
]]
        [[    std::vector<DataPackInfo> data_packs;
    std::map<std::string, std::string> extra_platform_metadata;
]])
spark_replace("core/profiler/profiler_export.cpp"
        [[    meta.extra_platform_metadata["Statistics history available ms"] = std::to_string(ctx.statistics.history_span_ms);
]]
        [[    meta.extra_platform_metadata["Statistics history available ms"] = std::to_string(ctx.statistics.history_span_ms);
    meta.extra_platform_metadata.merge(meta.world.extra_platform_metadata);
]])
spark_replace("application/health/health_report.cpp"
        [[        std::to_string(context.statistics.history_span_ms);
    return data;
]]
        [[        std::to_string(context.statistics.history_span_ms);
    data.extra_platform_metadata.merge(data.world.extra_platform_metadata);
    return data;
]])

spark_replace("application/command/command_sender.h" "#include <format>" "#include <fmt/format.h>")
spark_replace("application/command/command_sender.h"
        "std::vformat(fmt, std::make_format_args(args...))" "::fmt::vformat(fmt, ::fmt::make_format_args(args...))")
target_link_libraries(spark_application PUBLIC fmt::fmt-header-only)

file(GLOB SPARK_PLUGIN_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp")
falcon_add_internal_plugin(FalconSpark ${SPARK_PLUGIN_SOURCES})
target_include_directories(FalconSpark PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
# whole-archive: the archive renders before cpptrace on the link line, and a plain archive
# is only searched for symbols undefined at that point — whole loading guarantees the
# _U<arch>_* definitions are in, and --as-needed then drops the shared system libunwind.
# the generic archive alone suffices: it is built with the local-unwind symbols and the
# per-arch archive would duplicate its members
target_link_libraries(FalconSpark PRIVATE spark_application
        "-Wl,--whole-archive" "${SPARK_LIBUNWIND_STATIC}" "-Wl,--no-whole-archive")
# the libraries it carries stay its own: neither the server's nor the system's copies are used in their place
target_link_options(FalconSpark PRIVATE "-Wl,--as-needed" "-Wl,--exclude-libs,ALL")
set_target_properties(FalconSpark PROPERTIES CXX_STANDARD 20)

# whatever includes libunwind.h waits for the build that makes it
foreach (target IN ITEMS FalconSpark cpptrace-lib spark_linux_permanent_gateway spark_application)
    if (TARGET ${target})
        add_dependencies(${target} spark_libunwind)
    endif ()
endforeach ()

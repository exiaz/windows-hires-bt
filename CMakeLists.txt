cmake_minimum_required(VERSION 3.28)
project(WindowsHiResBT LANGUAGES C CXX)

include(FetchContent)
enable_testing()
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# The archive includes the reviewed AOSP codecs, MSVC shims and AVDTP simulator.
set(LDAC_ARCHIVE "https://codeload.github.com/yariktop133/ldac-a2dp-windows/zip/b616e01a514af840e99d454051175b4a50518f54"
    CACHE STRING "Pinned upstream ZIP URL or local file")
set(LDAC_ARCHIVE_URL "${LDAC_ARCHIVE}")
if(EXISTS "${LDAC_ARCHIVE}")
    file(TO_CMAKE_PATH "${LDAC_ARCHIVE}" LDAC_ARCHIVE_URL)
endif()
FetchContent_Declare(ldac_base
    URL "${LDAC_ARCHIVE_URL}"
    URL_HASH SHA256=73dcdf3c6d0d18106f32adc56fa2ba945037be280a39cae53c270efa8f80272e
    EXCLUDE_FROM_ALL)
FetchContent_MakeAvailable(ldac_base)
set_tests_properties(avdtp_tests service_tests
    DIRECTORY "${ldac_base_BINARY_DIR}"
    PROPERTIES DISABLED TRUE)

add_library(ldac_stream STATIC src/ldac_stream.cpp)
target_compile_features(ldac_stream PUBLIC cxx_std_17)
target_include_directories(ldac_stream PUBLIC src)
target_link_libraries(ldac_stream PUBLIC ldacBT_abr avdtp)

add_library(sbc_stream STATIC src/sbc_stream.cpp)
target_compile_features(sbc_stream PUBLIC cxx_std_17)
target_include_directories(sbc_stream PUBLIC src)
target_link_libraries(sbc_stream PUBLIC sbc_enc avdtp)

add_library(audio_pipeline STATIC src/audio_pipeline.cpp)
target_compile_features(audio_pipeline PUBLIC cxx_std_17)
target_include_directories(audio_pipeline PUBLIC src)

add_library(a2dp_session STATIC src/a2dp_session.cpp src/l2cap_link.cpp)
target_link_libraries(a2dp_session PUBLIC ldac_stream sbc_stream audio_pipeline)

add_library(device_binding STATIC src/device_binding.cpp)
target_compile_features(device_binding PUBLIC cxx_std_17)
target_include_directories(device_binding PUBLIC src)

set(wav_dir "${ldac_base_SOURCE_DIR}/tools/ldacenc")
add_executable(encode tests/encode.cpp "${wav_dir}/wav.c")
target_include_directories(encode PRIVATE "${wav_dir}")
target_compile_definitions(encode PRIVATE _CRT_SECURE_NO_WARNINGS)
target_link_libraries(encode PRIVATE ldac_stream audio_pipeline)

set(sim_dir "${ldac_base_SOURCE_DIR}/avdtp/tests")
add_executable(p1_protocol tests/p1_protocol.c "${sim_dir}/sim_sink.c")
target_include_directories(p1_protocol PRIVATE "${sim_dir}")
target_link_libraries(p1_protocol PRIVATE avdtp)
add_test(NAME protocol COMMAND p1_protocol)

add_executable(p1_stream_tests tests/p1_stream_tests.cpp)
target_link_libraries(p1_stream_tests PRIVATE ldac_stream sbc_stream)
add_test(NAME stream_tests COMMAND p1_stream_tests)

add_executable(p2_session_tests tests/p2_session_tests.cpp "${sim_dir}/sim_sink.c")
target_include_directories(p2_session_tests PRIVATE "${sim_dir}")
target_link_libraries(p2_session_tests PRIVATE a2dp_session)
add_test(NAME session_tests COMMAND p2_session_tests)

add_executable(p2_binding_tests tests/p2_binding_tests.cpp)
target_link_libraries(p2_binding_tests PRIVATE device_binding)
add_test(NAME binding_tests COMMAND p2_binding_tests)

if(WIN32)
    add_library(whbt_io STATIC src/driver_contract.c src/driver_lifecycle.c src/bth_channel_state.c src/offline_driver.cpp)
    target_compile_features(whbt_io PUBLIC cxx_std_17)
    target_include_directories(whbt_io PUBLIC src)
    target_compile_definitions(whbt_io PUBLIC NOMINMAX)
    add_executable(p2_ioctl_tests tests/p2_ioctl_tests.cpp "${sim_dir}/sim_sink.c")
    target_include_directories(p2_ioctl_tests PRIVATE "${sim_dir}")
    target_link_libraries(p2_ioctl_tests PRIVATE whbt_io a2dp_session)
    add_test(NAME ioctl_tests COMMAND p2_ioctl_tests)
    set_tests_properties(ioctl_tests PROPERTIES TIMEOUT 20)

    add_executable(p2_kmdf_tests tests/p2_kmdf_tests.cpp)
    target_link_libraries(p2_kmdf_tests PRIVATE whbt_io)
    add_test(NAME kmdf_lifecycle COMMAND p2_kmdf_tests)
    add_test(NAME kmdf_acl COMMAND powershell.exe -NoProfile -NonInteractive
        -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/p2_kmdf_acl.ps1")
    add_executable(p2_bth_state_tests tests/p2_bth_state_tests.cpp)
    target_link_libraries(p2_bth_state_tests PRIVATE whbt_io)
    add_test(NAME bth_state_tests COMMAND p2_bth_state_tests)
    add_test(NAME bth_acl COMMAND powershell.exe -NoProfile -NonInteractive
        -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/p2_bth_acl.ps1")
    set_tests_properties(kmdf_lifecycle kmdf_acl bth_state_tests bth_acl PROPERTIES TIMEOUT 20)

    target_sources(a2dp_session PRIVATE src/l2cap_timer_win.cpp)
    add_library(whbt_service STATIC src/service_engine.cpp)
    target_compile_features(whbt_service PUBLIC cxx_std_17)
    target_link_libraries(whbt_service PUBLIC whbt_io a2dp_session cfgmgr32)

    add_library(whbt_host STATIC
        src/audio_capture.cpp
        src/device_prefs.cpp
        src/driver_transaction.cpp
        src/service_ipc.cpp
        src/service_host.cpp
        src/pnp_probe_win.cpp
        "${sim_dir}/sim_sink.c")
    target_compile_features(whbt_host PUBLIC cxx_std_17)
    target_include_directories(whbt_host PUBLIC src PRIVATE "${sim_dir}")
    target_link_libraries(whbt_host PUBLIC whbt_service device_binding advapi32 bthprops cfgmgr32 ole32 avrt wintrust)

    add_executable(whbt_svc tools/whbt_svc.cpp)
    target_link_libraries(whbt_svc PRIVATE whbt_host)

    add_executable(whbt_ctl tools/whbt_ctl.cpp)
    target_link_libraries(whbt_ctl PRIVATE whbt_host)

    add_executable(whbt_driver_ctl tools/whbt_driver_ctl.cpp)
    target_link_libraries(whbt_driver_ctl PRIVATE whbt_host setupapi newdev)

    add_executable(p3_service_host_tests tests/p3_service_host_tests.cpp)
    target_link_libraries(p3_service_host_tests PRIVATE whbt_host)
    add_test(NAME service_host_tests COMMAND p3_service_host_tests)
    set_tests_properties(service_host_tests PROPERTIES TIMEOUT 30)

    add_executable(p3_audio_capture_tests tests/p3_audio_capture_tests.cpp)
    target_link_libraries(p3_audio_capture_tests PRIVATE whbt_host)
    add_test(NAME audio_capture_tests COMMAND p3_audio_capture_tests)
    set_tests_properties(audio_capture_tests PROPERTIES TIMEOUT 30)

    add_executable(p3_driver_ctl_tests tests/p3_driver_ctl_tests.cpp)
    target_link_libraries(p3_driver_ctl_tests PRIVATE whbt_host)
    add_test(NAME driver_ctl_tests COMMAND p3_driver_ctl_tests)
    set_tests_properties(driver_ctl_tests PROPERTIES TIMEOUT 20)
    add_executable(p2_service_tests tests/p2_service_tests.cpp "${sim_dir}/sim_sink.c")
    target_include_directories(p2_service_tests PRIVATE "${sim_dir}")
    target_link_libraries(p2_service_tests PRIVATE whbt_service)
    add_test(NAME service_engine_tests COMMAND p2_service_tests)
    set_tests_properties(service_engine_tests PROPERTIES TIMEOUT 20)

    add_executable(p2_codec_a2dp_tests tests/p2_codec_a2dp_tests.cpp "${sim_dir}/sim_sink.c")
    target_include_directories(p2_codec_a2dp_tests PRIVATE "${sim_dir}")
    target_link_libraries(p2_codec_a2dp_tests PRIVATE whbt_service)
    add_test(NAME codec_a2dp_tests COMMAND p2_codec_a2dp_tests)
    set_tests_properties(codec_a2dp_tests PROPERTIES TIMEOUT 30)

    add_executable(p2_l2cap_tests tests/p2_l2cap_tests.cpp "${sim_dir}/sim_sink.c")
    target_include_directories(p2_l2cap_tests PRIVATE "${sim_dir}")
    target_link_libraries(p2_l2cap_tests PRIVATE a2dp_session)
    add_test(NAME l2cap_tests COMMAND p2_l2cap_tests)
    set_tests_properties(l2cap_tests PROPERTIES TIMEOUT 20)

    add_executable(pnp_probe tools/pnp_probe.cpp src/pnp_probe_win.cpp)
    target_compile_features(pnp_probe PRIVATE cxx_std_17)
    target_link_libraries(pnp_probe PRIVATE device_binding bthprops cfgmgr32)

    # Manual guest-only test. Never run PnP writes as part of CTest.
    add_executable(p2_lab_binding EXCLUDE_FROM_ALL tests/p2_lab_binding.cpp)
    target_compile_features(p2_lab_binding PRIVATE cxx_std_17)
    target_link_libraries(p2_lab_binding PRIVATE swdevice setupapi newdev cfgmgr32)
    add_executable(p2_lab_kmdf EXCLUDE_FROM_ALL tests/p2_lab_kmdf.cpp "${sim_dir}/sim_sink.c")
    target_include_directories(p2_lab_kmdf PRIVATE "${sim_dir}")
    target_link_libraries(p2_lab_kmdf PRIVATE whbt_io a2dp_session cfgmgr32 advapi32)
    add_executable(p2_lab_removal EXCLUDE_FROM_ALL tests/p2_lab_removal.cpp)
    target_link_libraries(p2_lab_removal PRIVATE whbt_io swdevice setupapi newdev cfgmgr32 advapi32)
    if(MSVC)
        target_compile_options(p2_lab_kmdf PRIVATE /W4 /WX)
        target_compile_options(p2_lab_removal PRIVATE /W4 /WX)
        target_compile_options(audio_pipeline PRIVATE /W4 /WX)
        target_compile_options(whbt_io PRIVATE /W4 /WX)
        target_compile_options(whbt_service PRIVATE /W4 /WX)
        target_compile_options(whbt_host PRIVATE /W4 /WX)
        target_compile_options(whbt_svc PRIVATE /W4 /WX)
        target_compile_options(whbt_ctl PRIVATE /W4 /WX)
        target_compile_options(whbt_driver_ctl PRIVATE /W4 /WX)
        target_compile_options(p3_service_host_tests PRIVATE /W4 /WX)
        target_compile_options(p3_audio_capture_tests PRIVATE /W4 /WX)
        target_compile_options(p3_driver_ctl_tests PRIVATE /W4 /WX)
        target_compile_options(p2_kmdf_tests PRIVATE /W4 /WX)
        target_compile_options(p2_bth_state_tests PRIVATE /W4 /WX)
        target_compile_options(p2_service_tests PRIVATE /W4 /WX)
        target_compile_options(p2_codec_a2dp_tests PRIVATE /W4 /WX)
        target_compile_options(p2_ioctl_tests PRIVATE /W4)
        target_compile_options(p2_lab_binding PRIVATE /W4)
        target_compile_options(p2_l2cap_tests PRIVATE /W4)
    endif()
endif()

if(MSVC)
    foreach(proj_target IN ITEMS ldac_stream sbc_stream a2dp_session device_binding encode p1_protocol p1_stream_tests p2_session_tests p2_binding_tests pnp_probe)
        target_compile_options(${proj_target} PRIVATE /W4)
    endforeach()
endif()

find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
add_test(NAME packets COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/p1_offline.py"
    "$<TARGET_FILE:encode>" --project --strict-rtp)
set(LDAC_DECODER "" CACHE FILEPATH "Optional test-only ldacdec_wav executable")
add_test(NAME continuity COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/continuity.py"
    "$<TARGET_FILE:encode>" "${LDAC_DECODER}")

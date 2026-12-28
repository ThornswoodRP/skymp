# TODO: enable for Emscripten once stabilize
if(BUILD_UNIT_TESTS AND NOT EMSCRIPTEN)

  include(${CMAKE_SOURCE_DIR}/cmake/add_papyrus_library_ck.cmake)
  include(${CMAKE_SOURCE_DIR}/cmake/apply_default_settings.cmake)
  include(${CMAKE_SOURCE_DIR}/cmake/thornswood_unity_build.cmake)

  #
  # papyrus_test_files
  #

  add_papyrus_library_ck(
    NAME papyrus_test_files 
    DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/papyrus_test_files
    PREBUILT_DIR ${CMAKE_CURRENT_SOURCE_DIR}/papyrus_test_files/pex
    COMPILER_EXECUTABLE_PATH "${SKYRIM_DIR}/Papyrus compiler/PapyrusCompiler.exe"
    PEX_DIR_VARIABLE papyrus_test_files_pex_dir
  )

  #
  # unit executable
  #

  file(GLOB src "${CMAKE_CURRENT_SOURCE_DIR}/*")
  list(APPEND src "${CMAKE_SOURCE_DIR}/.clang-format")
  if(TARGET platform_lib)
    file(GLOB src_windows "${CMAKE_CURRENT_SOURCE_DIR}/platform_lib_tests/*")
    list(APPEND src ${src_windows})
  endif()

  add_executable(unit ${src})

  find_package(Catch2 CONFIG REQUIRED)
  target_link_libraries(unit PRIVATE Catch2::Catch2)

  target_link_libraries(unit PUBLIC server_guest_lib espm)
  if(TARGET platform_lib)
    target_link_libraries(unit PUBLIC platform_lib)
  endif()
  apply_default_settings(TARGETS unit)
  # THORNSWOOD: compiled in batches (Thornswood #7247, cmake/thornswood_unity_build.cmake says why)
  thornswood_unity_build(TARGETS unit)
  # THORNSWOOD (Thornswood #9081): its relay's socket headers have to come
  # before anything that includes windows.h, so it is not batched.
  set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/NetworkingPingTest.cpp"
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
  list(APPEND VCPKG_DEPENDENT unit)

  if(SKYRIM_SE)
    target_compile_definitions(unit PRIVATE SKYRIM_SE=1)
  endif()

  if(BUILD_FRONT)
    target_compile_definitions(unit PRIVATE WITH_UI_FRONT=1)
  endif()

  target_compile_definitions(unit PRIVATE
    TEST_PEX_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/papyrus_test_files/standard_scripts\"
    BUILT_PEX_DIR=\"${papyrus_test_files_pex_dir}\"
    SKYRIM_DIR=\"${SKYRIM_DIR}\"
    UNIT_DATA_DIR=\"${UNIT_DATA_DIR}\"
    DIST_DIR=\"${CMAKE_BINARY_DIR}/dist\"
  )

  if(WIN32)
    target_compile_options(unit PRIVATE "/bigobj")
    target_link_libraries(unit PUBLIC Dbghelp.lib)
  endif()

  add_executable(gameplay-menu-test "${CMAKE_SOURCE_DIR}/misc/tests/gameplay_menu_test.cpp")
  target_include_directories(gameplay-menu-test PRIVATE "${CMAKE_SOURCE_DIR}/skyrim-platform/src/platform_lib")
  apply_default_settings(TARGETS gameplay-menu-test)
  add_test(NAME gameplay_menu COMMAND gameplay-menu-test)

  # Thornswood #8752. Only the multi-runtime build needs the player accessor.
  foreach(runtime IN ITEMS se ae)
    set(position_test "player-position-source-${runtime}-test")
    add_executable(${position_test} "${CMAKE_SOURCE_DIR}/misc/tests/player_position_source_test.cpp")
    target_include_directories(${position_test} PRIVATE "${CMAKE_SOURCE_DIR}/skyrim-platform/src/platform_se/skyrim_platform")
    target_compile_definitions(${position_test} PRIVATE ENABLE_SKYRIM_SE=1)
    if(runtime STREQUAL "ae")
      target_compile_definitions(${position_test} PRIVATE ENABLE_SKYRIM_AE=1)
    endif()
    apply_default_settings(TARGETS ${position_test})
    add_test(NAME player_position_source_${runtime} COMMAND ${position_test})
  endforeach()

  # The angles sp.setCameraFOV takes (Thornswood #7200).
  add_executable(camera-fov-test "${CMAKE_SOURCE_DIR}/misc/tests/camera_fov_test.cpp")
  target_include_directories(camera-fov-test PRIVATE "${CMAKE_SOURCE_DIR}/skyrim-platform/src/platform_lib")
  apply_default_settings(TARGETS camera-fov-test)
  add_test(NAME camera_fov COMMAND camera-fov-test)

  # The Esc menu's portrait (Thornswood #9329): the camera that puts the
  # character in the page's hole, and the picture kept of them there.
  add_executable(portrait-frame-test "${CMAKE_SOURCE_DIR}/misc/tests/portrait_frame_test.cpp")
  target_include_directories(portrait-frame-test PRIVATE "${CMAKE_SOURCE_DIR}/skyrim-platform/src/platform_lib")
  apply_default_settings(TARGETS portrait-frame-test)
  add_test(NAME portrait_frame COMMAND portrait-frame-test)

  # Where something carried in the hands would stand (Thornswood #10727).
  add_executable(placement-aim-test "${CMAKE_SOURCE_DIR}/misc/tests/placement_aim_test.cpp")
  target_include_directories(placement-aim-test PRIVATE "${CMAKE_SOURCE_DIR}/skyrim-platform/src/platform_lib")
  apply_default_settings(TARGETS placement-aim-test)
  add_test(NAME placement_aim COMMAND placement-aim-test)

  add_executable(portrait-picture-test "${CMAKE_SOURCE_DIR}/misc/tests/portrait_picture_test.cpp")
  target_include_directories(portrait-picture-test PRIVATE "${CMAKE_SOURCE_DIR}/skyrim-platform/src/tilted/ui")
  apply_default_settings(TARGETS portrait-picture-test)
  add_test(NAME portrait_picture COMMAND portrait-picture-test)

  # The whole days sp.setCalendarDaysPassed gives the game's Calendar
  # (Thornswood #4661).
  add_executable(calendar-days-test "${CMAKE_SOURCE_DIR}/misc/tests/calendar_days_test.cpp")
  target_include_directories(calendar-days-test PRIVATE "${CMAKE_SOURCE_DIR}/skyrim-platform/src/platform_lib")
  apply_default_settings(TARGETS calendar-days-test)
  add_test(NAME calendar_days COMMAND calendar-days-test)

  # The server's game clock, the clients' calendar (Thornswood #8449).
  add_executable(game-clock-test "${CMAKE_SOURCE_DIR}/misc/tests/game_clock_test.cpp")
  target_include_directories(game-clock-test PRIVATE "${CMAKE_SOURCE_DIR}/skymp5-server/cpp/server_guest_lib")
  apply_default_settings(TARGETS game-clock-test)
  add_test(NAME game_clock COMMAND game-clock-test)

  # Which plugins SkyrimPlatform preloads in SKSE's preload phase (Thornswood
  # #7524), on the real file system.
  add_executable(preload-list-test "${CMAKE_SOURCE_DIR}/misc/tests/preload_list_test.cpp")
  target_include_directories(preload-list-test PRIVATE "${CMAKE_SOURCE_DIR}/skyrim-platform/src/platform_se/skyrim_platform_entry")
  apply_default_settings(TARGETS preload-list-test)
  add_test(NAME preload_list COMMAND preload-list-test "${CMAKE_BINARY_DIR}/preload-list-tests")

  # The furniture load cancel (Thornswood #6884), run on the game's own bytes.
  add_executable(interaction-load-patch-test "${CMAKE_SOURCE_DIR}/misc/tests/interaction_load_patch_test.cpp")
  target_include_directories(interaction-load-patch-test PRIVATE "${CMAKE_SOURCE_DIR}/skyrim-platform/src/platform_lib")
  apply_default_settings(TARGETS interaction-load-patch-test)
  add_test(NAME interaction_load_patch COMMAND interaction-load-patch-test)

  # Clearing an actor's animation sets cancels its queued furniture load
  # (Thornswood #8722), run on the game's own bytes.
  add_executable(furniture-load-clear-patch-test "${CMAKE_SOURCE_DIR}/misc/tests/furniture_load_clear_patch_test.cpp")
  target_include_directories(furniture-load-clear-patch-test PRIVATE "${CMAKE_SOURCE_DIR}/skyrim-platform/src/platform_lib")
  apply_default_settings(TARGETS furniture-load-clear-patch-test)
  add_test(NAME furniture_load_clear_patch COMMAND furniture-load-clear-patch-test)

  # A door the server answers starts no fade of its own (Thornswood #8996),
  # run on the game's own bytes.
  add_executable(door-fade-patch-test "${CMAKE_SOURCE_DIR}/misc/tests/door_fade_patch_test.cpp")
  target_include_directories(door-fade-patch-test PRIVATE "${CMAKE_SOURCE_DIR}/skyrim-platform/src/platform_lib")
  apply_default_settings(TARGETS door-fade-patch-test)
  add_test(NAME door_fade_patch COMMAND door-fade-patch-test)

  # The draw group trace's bookkeeping (Thornswood #8967).
  add_executable(draw-group-count-test "${CMAKE_SOURCE_DIR}/misc/tests/draw_group_count_test.cpp")
  target_include_directories(draw-group-count-test PRIVATE "${CMAKE_SOURCE_DIR}/skyrim-platform/src/platform_lib")
  apply_default_settings(TARGETS draw-group-count-test)
  add_test(NAME draw_group_count COMMAND draw-group-count-test)

  # The snow and rain pass runs only when snow or rain can fall (Thornswood
  # #8967), checked against the game's own sky test.
  add_executable(precipitation-occlusion-patch-test "${CMAKE_SOURCE_DIR}/misc/tests/precipitation_occlusion_patch_test.cpp")
  target_include_directories(precipitation-occlusion-patch-test PRIVATE "${CMAKE_SOURCE_DIR}/skyrim-platform/src/platform_lib")
  apply_default_settings(TARGETS precipitation-occlusion-patch-test)
  add_test(NAME precipitation_occlusion_patch COMMAND precipitation-occlusion-patch-test)

  # Only a person's character offers Pickpocket (Thornswood #8331), run on
  # the game's own bytes.
  add_executable(pickpocket-prompt-patch-test "${CMAKE_SOURCE_DIR}/misc/tests/pickpocket_prompt_patch_test.cpp")
  target_include_directories(pickpocket-prompt-patch-test PRIVATE "${CMAKE_SOURCE_DIR}/skyrim-platform/src/platform_lib")
  apply_default_settings(TARGETS pickpocket-prompt-patch-test)
  add_test(NAME pickpocket_prompt_patch COMMAND pickpocket-prompt-patch-test)

  # A person's character never starts Skyrim's own combat (Thornswood
  # #8574), run as the patched entry's machine code.
  add_executable(person-combat-patch-test "${CMAKE_SOURCE_DIR}/misc/tests/person_combat_patch_test.cpp")
  target_include_directories(person-combat-patch-test PRIVATE "${CMAKE_SOURCE_DIR}/skyrim-platform/src/platform_lib")
  apply_default_settings(TARGETS person-combat-patch-test)
  add_test(NAME person_combat_patch COMMAND person-combat-patch-test)

  # Skyrim gives nobody a bounty (Thornswood #10415), run on the game's own
  # bytes.
  add_executable(no-bounty-patch-test "${CMAKE_SOURCE_DIR}/misc/tests/no_bounty_patch_test.cpp")
  target_include_directories(no-bounty-patch-test PRIVATE "${CMAKE_SOURCE_DIR}/skyrim-platform/src/platform_lib")
  apply_default_settings(TARGETS no-bounty-patch-test)
  add_test(NAME no_bounty_patch COMMAND no-bounty-patch-test)

  # An arrow a server NPC shoots flies at whoever the server says (Thornswood
  # #10192).
  add_executable(shot-aim-test "${CMAKE_SOURCE_DIR}/misc/tests/shot_aim_test.cpp")
  target_include_directories(shot-aim-test PRIVATE "${CMAKE_SOURCE_DIR}/skyrim-platform/src/platform_lib")
  apply_default_settings(TARGETS shot-aim-test)
  add_test(NAME shot_aim COMMAND shot-aim-test)

  # Only a change of the person's own pack reaches the scripts as
  # containerChanged (Thornswood #9069, upstream skymp issue 1314).
  add_executable(person-container-changes-test "${CMAKE_SOURCE_DIR}/misc/tests/person_container_changes_test.cpp")
  target_include_directories(person-container-changes-test PRIVATE "${CMAKE_SOURCE_DIR}/skyrim-platform/src/platform_lib")
  apply_default_settings(TARGETS person-container-changes-test)
  add_test(NAME person_container_changes COMMAND person-container-changes-test)

  # A SpeedMult change moves the actor at once (Thornswood #4663), run on the
  # game's own handler bytes.
  add_executable(speed-mult-handler-patch-test "${CMAKE_SOURCE_DIR}/misc/tests/speed_mult_handler_patch_test.cpp")
  target_include_directories(speed-mult-handler-patch-test PRIVATE "${CMAKE_SOURCE_DIR}/skyrim-platform/src/platform_lib")
  apply_default_settings(TARGETS speed-mult-handler-patch-test)
  add_test(NAME speed_mult_handler_patch COMMAND speed-mult-handler-patch-test)

  # Clairvoyance points at the person's own map mark (Thornswood #10549), run
  # on the game's own bytes.
  add_executable(guide-mark-patch-test "${CMAKE_SOURCE_DIR}/misc/tests/guide_mark_patch_test.cpp")
  target_include_directories(guide-mark-patch-test PRIVATE "${CMAKE_SOURCE_DIR}/skyrim-platform/src/platform_lib")
  apply_default_settings(TARGETS guide-mark-patch-test)
  add_test(NAME guide_mark_patch COMMAND guide-mark-patch-test)

  # A body out of sight makes no footstep (Thornswood #9533).
  add_executable(footfalls-test "${CMAKE_SOURCE_DIR}/misc/tests/footfalls_test.cpp")
  target_include_directories(footfalls-test PRIVATE "${CMAKE_SOURCE_DIR}/skyrim-platform/src/platform_lib")
  apply_default_settings(TARGETS footfalls-test)
  add_test(NAME footfalls COMMAND footfalls-test)

  # The private ledger writer has no game-data dependency. Exercise the
  # actual platform file/rename barriers rather than a mocked acknowledgement.
  add_executable(private-ledger-test "${CMAKE_SOURCE_DIR}/misc/tests/private_ledger_test.cpp")
  target_include_directories(private-ledger-test PRIVATE "${CMAKE_SOURCE_DIR}/skymp5-server/cpp/server_guest_lib")
  apply_default_settings(TARGETS private-ledger-test)
  add_test(NAME private_ledger COMMAND private-ledger-test "${CMAKE_BINARY_DIR}/private-ledger-tests")

  # mp.writeFileWhole's file write (Thornswood #2740), on the real file system:
  # a reader holding the old file, one refusing the rename, nothing left over.
  add_executable(whole-file-write-test "${CMAKE_SOURCE_DIR}/misc/tests/whole_file_write_test.cpp")
  target_include_directories(whole-file-write-test PRIVATE "${CMAKE_SOURCE_DIR}/skymp5-server/cpp/addon")
  apply_default_settings(TARGETS whole-file-write-test)
  add_test(NAME whole_file_write COMMAND whole-file-write-test "${CMAKE_BINARY_DIR}/whole-file-write-tests")

  # sp.readFileInBackground's reads (Thornswood #8344), on the real file
  # system: asked on one thread, read on another, each handed back once.
  add_executable(background-file-reads-test "${CMAKE_SOURCE_DIR}/misc/tests/background_file_reads_test.cpp")
  target_include_directories(background-file-reads-test PRIVATE "${CMAKE_SOURCE_DIR}/skyrim-platform/src/platform_lib")
  find_package(Threads REQUIRED)
  target_link_libraries(background-file-reads-test PRIVATE Threads::Threads)
  apply_default_settings(TARGETS background-file-reads-test)
  add_test(NAME background_file_reads COMMAND background-file-reads-test "${CMAKE_BINARY_DIR}/background-file-reads-tests")
  set_tests_properties(background_file_reads PROPERTIES TIMEOUT 60)

  # SkyrimPlatform's HttpClient against a real server on this machine
  # (Thornswood #9073): every request calls back once, with the reason when no
  # answer came, and options.timeout ends a request in time. Not on MSVC:
  # napi.h's inline error helpers name node's own functions, which only a
  # link that drops unused sections leaves out. Built when the packages the
  # client uses are there; the configure line says when they are not.
  if(NOT MSVC)
    find_package(httplib CONFIG QUIET)
    find_package(OpenSSL QUIET)
    find_package(unofficial-node-addon-api QUIET)
    find_path(BS_THREAD_POOL_INCLUDE_DIR "BS_thread_pool.hpp")
    if(httplib_FOUND AND OPENSSL_FOUND AND unofficial-node-addon-api_FOUND AND BS_THREAD_POOL_INCLUDE_DIR)
      add_executable(http-client-test
        "${CMAKE_SOURCE_DIR}/misc/tests/http_client_test.cpp"
        "${CMAKE_SOURCE_DIR}/skyrim-platform/src/platform_lib/HttpClient.cpp")
      target_include_directories(http-client-test PRIVATE
        "${CMAKE_SOURCE_DIR}/skyrim-platform/src/platform_lib"
        "${CMAKE_SOURCE_DIR}/viet/include"
        "${BS_THREAD_POOL_INCLUDE_DIR}")
      find_package(Threads REQUIRED)
      target_link_libraries(http-client-test PRIVATE httplib::httplib
        OpenSSL::SSL OpenSSL::Crypto
        unofficial::node-addon-api::node-addon-api Threads::Threads)
      target_compile_definitions(http-client-test PRIVATE NAPI_DISABLE_CPP_EXCEPTIONS)
      target_compile_features(http-client-test PRIVATE cxx_std_20)
      target_compile_options(http-client-test PRIVATE -ffunction-sections -fdata-sections)
      target_link_options(http-client-test PRIVATE -Wl,--gc-sections)
      apply_default_settings(TARGETS http-client-test)
      add_test(NAME http_client COMMAND http-client-test)
      set_tests_properties(http_client PROPERTIES TIMEOUT 60)
    else()
      message(STATUS "http-client-test not built: httplib ${httplib_FOUND}, OpenSSL ${OPENSSL_FOUND}, node-addon-api ${unofficial-node-addon-api_FOUND}, thread pool ${BS_THREAD_POOL_INCLUDE_DIR}")
    endif()
  endif()

  # scam_native.node has Windows report a native crash of the server
  # (Thornswood #1267): two real crashes with LocalDumps armed, before and
  # after CrashReporting::Allow.
  add_executable(crash-reporting-test "${CMAKE_SOURCE_DIR}/misc/tests/crash_reporting_test.cpp" "${CMAKE_SOURCE_DIR}/skymp5-server/cpp/addon/CrashReporting.cpp")
  target_include_directories(crash-reporting-test PRIVATE "${CMAKE_SOURCE_DIR}/skymp5-server/cpp/addon")
  if(WIN32)
    target_link_libraries(crash-reporting-test PRIVATE Advapi32.lib)
  endif()
  apply_default_settings(TARGETS crash-reporting-test)
  add_test(NAME crash_reporting COMMAND crash-reporting-test "${CMAKE_BINARY_DIR}/crash-reporting-tests")
  set_tests_properties(crash_reporting PROPERTIES TIMEOUT 60)

  # Hook scripts on the game thread (Thornswood #9057): the same files the
  # game's SkyrimPlatform is built from, with QuickJS, many threads at once.
  find_package(qjs CONFIG REQUIRED)
  set(hook_dir "${CMAKE_SOURCE_DIR}/skyrim-platform/src/platform_se/skyrim_platform")
  add_executable(hook-scripts-test
    "${CMAKE_SOURCE_DIR}/misc/tests/hook_scripts_test.cpp"
    "${hook_dir}/HookCore.cpp"
    "${hook_dir}/QuickJSHookEngine.cpp"
    "${hook_dir}/HooksStorage.cpp"
    "${hook_dir}/HookFilter.cpp"
    "${hook_dir}/HookPattern.cpp"
  )
  # The folder above the sources, not the sources' own: there ConsoleApi.h
  # would stand in for the SDK's consoleapi.h that Windows.h reads (Windows
  # file names ignore case), and it pulls in Node's headers.
  target_include_directories(hook-scripts-test PRIVATE "${hook_dir}/..")
  find_package(Threads REQUIRED)
  target_link_libraries(hook-scripts-test PRIVATE qjs Threads::Threads)
  apply_default_settings(TARGETS hook-scripts-test)
  add_test(NAME hook_scripts COMMAND hook-scripts-test)
  set_tests_properties(hook_scripts PROPERTIES TIMEOUT 120)

  # The game server's goodbye runs once as the game's process ends, however it
  # ends itself (Thornswood #8957), on Windows itself: each case is this test
  # run again as a child that installs the real ExitProcess and
  # TerminateProcess hooks and ends itself one way.
  if(WIN32)
    find_library(PROCESS_END_MHOOK_LIBRARY_DEBUG mhook)
    string(REPLACE "/debug/lib/" "/lib/" PROCESS_END_MHOOK_LIBRARY_RELEASE ${PROCESS_END_MHOOK_LIBRARY_DEBUG})
    find_path(PROCESS_END_MHOOK_INCLUDE_DIR NAMES mhook.h PATH_SUFFIXES mhook-lib REQUIRED)
    add_executable(process-end-hook-test
      "${CMAKE_SOURCE_DIR}/misc/tests/process_end_hook_test.cpp"
      "${CMAKE_SOURCE_DIR}/skyrim-platform/src/platform_se/skyrim_platform/ProcessEndHook.cpp")
    # mhook's header alone, copied into a folder of the test's own where
    # <mhook-lib/mhook.h> finds it. The first build put the whole vcpkg include
    # folder on this test's path (job 151281663221) and failed in napi.h,
    # whose node_api.h is on the platform's own targets' path and not this
    # one's. None of the other tests here names a vcpkg folder.
    set(PROCESS_END_INCLUDE "${CMAKE_CURRENT_BINARY_DIR}/process-end-hook-include")
    file(COPY "${PROCESS_END_MHOOK_INCLUDE_DIR}/mhook.h" DESTINATION "${PROCESS_END_INCLUDE}/mhook-lib")
    target_include_directories(process-end-hook-test PRIVATE "${PROCESS_END_INCLUDE}")
    target_link_libraries(process-end-hook-test PRIVATE
      "$<IF:$<CONFIG:Debug>,${PROCESS_END_MHOOK_LIBRARY_DEBUG},${PROCESS_END_MHOOK_LIBRARY_RELEASE}>")
    apply_default_settings(TARGETS process-end-hook-test)
    add_test(NAME process_end_hook COMMAND process-end-hook-test "${CMAKE_BINARY_DIR}/process-end-hook-tests")
    set_tests_properties(process_end_hook PROPERTIES TIMEOUT 240)
  endif()

  # This contract runner must not use unit/main.cpp, which loads game plugins.
  add_executable(save-capability-test "${CMAKE_SOURCE_DIR}/misc/tests/save_capability_test.cpp")
  target_link_libraries(save-capability-test PRIVATE viet)
  apply_default_settings(TARGETS save-capability-test)
  add_test(NAME save_capability COMMAND save-capability-test)

  add_executable(save-settlement-test "${CMAKE_SOURCE_DIR}/misc/tests/save_settlement_test.cpp")
  target_link_libraries(save-settlement-test PRIVATE viet)
  apply_default_settings(TARGETS save-settlement-test)
  add_test(NAME save_settlement COMMAND save-settlement-test)
  set_tests_properties(save_settlement PROPERTIES TIMEOUT 20)

  add_executable(save-outcome-test "${CMAKE_SOURCE_DIR}/misc/tests/save_outcome_test.cpp")
  target_link_libraries(save-outcome-test PRIVATE viet)
  apply_default_settings(TARGETS save-outcome-test)
  add_test(NAME save_outcome COMMAND save-outcome-test)
  set_tests_properties(save_outcome PROPERTIES TIMEOUT 20)

  add_executable(save-directory-test "${CMAKE_SOURCE_DIR}/misc/tests/save_directory_test.cpp")
  target_include_directories(save-directory-test PRIVATE "${CMAKE_SOURCE_DIR}/skymp5-server/cpp/server_guest_lib")
  apply_default_settings(TARGETS save-directory-test)
  add_test(NAME save_directory COMMAND save-directory-test "${CMAKE_BINARY_DIR}/save-directory-tests")

  # Its own process isolates CWD changes from the unit runner's worker threads.
  add_executable(file-database-path-test "${CMAKE_SOURCE_DIR}/misc/tests/file_database_path_test.cpp")
  target_link_libraries(file-database-path-test PRIVATE server_guest_lib)
  apply_default_settings(TARGETS file-database-path-test)
  add_test(NAME file_database_path COMMAND file-database-path-test "${CMAKE_BINARY_DIR}/file-database-path-tests")

  #
  # ctest tests
  #

  # run without coverage but with dumps
  add_test(
    NAME test_unit
    COMMAND ${CMAKE_COMMAND}
      -DEXE_PATH=$<TARGET_FILE:unit>
      -DCOVERAGE_HTML_OUT_DIR=${CMAKE_BINARY_DIR}/__coverage
      -DCPPCOV=OFF
      -DCPPCOV_PATH=${CPPCOV_PATH}
      -DUNIT_WORKING_DIRECTORY=${CMAKE_BINARY_DIR}
      -P ${CMAKE_SOURCE_DIR}/cmake/run_test_unit.cmake
  )
  set_tests_properties(test_unit PROPERTIES
    FIXTURES_SETUP unit_passed
  )

  # run with coverage but without dumps
  if(CPPCOV_PATH)
    add_test(
      NAME test_unit_coverage
      COMMAND ${CMAKE_COMMAND}
        -DEXE_PATH=$<TARGET_FILE:unit>
        -DCOVERAGE_HTML_OUT_DIR=${CMAKE_BINARY_DIR}/__coverage
        -DCPPCOV=ON
        -DCPPCOV_PATH=${CPPCOV_PATH}
        -P ${CMAKE_SOURCE_DIR}/cmake/run_test_unit.cmake
    )
  endif()
endif()

# Only the native-image tests require a game file. Device fixtures load the
# actual module through the modloader export in an isolated data directory.
add_custom_target(performance-tests DEPENDS d3d9)
function(performance_fixture name source)
  add_executable(performance-${name}-test tests/${source}.cpp ${ARGN})
  target_include_directories(performance-${name}-test PRIVATE src)
  target_compile_options(performance-${name}-test PRIVATE /UNDEBUG /utf-8)
  add_dependencies(performance-tests performance-${name}-test)
endfunction()

performance_fixture(prefetch asset_prefetch)
foreach(test IN ITEMS input hitches effects validation batch)
  performance_fixture(${test} performance_${test})
endforeach()
foreach(test IN ITEMS prefetch input hitches effects)
  add_test(NAME performance-${test} COMMAND performance-${test}-test)
endforeach()
find_package(Python3 3.10 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
  add_test(NAME performance-history COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/frame_history_test.py")
endif()

function(performance_device name fixture enabled)
  add_dependencies(performance-${fixture}-test d3d9)
  add_test(NAME performance-${name} COMMAND "${CMAKE_COMMAND}"
    "-DFENB_DLL=$<TARGET_FILE:d3d9>" "-DFIXTURE=$<TARGET_FILE:performance-${fixture}-test>"
    "-DENABLED=${enabled}" "-DARGS=${ARGN}"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/performance_device.cmake")
  set_tests_properties(performance-${name} PROPERTIES TIMEOUT 90 RESOURCE_LOCK fenb_device)
endfunction()
performance_device(validation validation 0 0)
performance_device(validation-fx validation 1 1)
performance_device(batch batch 0)
performance_device(instancing batch 0 3 3)

if(FENB_NATIVE_TEST_IMAGE)
  performance_fixture(compatibility performance_compatibility src/fps_limiter.cpp)
  target_link_libraries(performance-compatibility-test PRIVATE winmm bcrypt)
  foreach(test IN ITEMS inspect hybrid scene)
    performance_fixture(${test} performance_${test})
  endforeach()
  target_link_libraries(performance-scene-test PRIVATE winmm bcrypt)
  foreach(test IN ITEMS compatibility inspect hybrid scene)
    add_test(NAME performance-${test} COMMAND performance-${test}-test "${FENB_NATIVE_TEST_IMAGE}")
  endforeach()
endif()

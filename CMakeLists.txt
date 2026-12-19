cmake_minimum_required(VERSION 3.24)
project(FENB VERSION 0.2.0 LANGUAGES CXX)
if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
  message(FATAL_ERROR "FENB must be built for 32-bit Windows (MSVC: -A Win32).")
endif()
set(CMAKE_CXX_STANDARD 20)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND NOT MSVC)
  add_compile_options(-fms-extensions -fasm-blocks)
  add_compile_definitions(FENB_CLANG_ASM_BLOCKS)
endif()
find_program(FENB_NODE_EXECUTABLE node REQUIRED)
file(GLOB FENB_TREE_TEXTURES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/trees/*.dds")
add_custom_command(OUTPUT "${CMAKE_CURRENT_SOURCE_DIR}/src/generated/trees.hpp"
  COMMAND "${FENB_NODE_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed-trees.mjs"
  DEPENDS tools/embed-trees.mjs tools/pack-textures.mjs tools/trees.json ${FENB_TREE_TEXTURES}
  WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
set_source_files_properties(src/runtime.cpp PROPERTIES OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/generated/trees.hpp")
set(FENB_TERRAIN_CLOUD_ART "${CMAKE_CURRENT_SOURCE_DIR}/src/generated/terrain_cloud_art.hpp")
file(GLOB FENB_TERRAIN_CLOUD_TEXTURES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/clouds/*.dds")
add_custom_command(OUTPUT "${FENB_TERRAIN_CLOUD_ART}"
  COMMAND "${FENB_NODE_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/generate-cloud-texture.mjs"
  DEPENDS tools/generate-cloud-texture.mjs tools/pack-textures.mjs ${FENB_TERRAIN_CLOUD_TEXTURES})
set_source_files_properties(src/scene_fx.cpp PROPERTIES OBJECT_DEPENDS "${FENB_TERRAIN_CLOUD_ART}")
set(FENB_MATERIAL_CATALOG "${CMAKE_CURRENT_SOURCE_DIR}/src/generated/material_catalog.hpp")
add_custom_command(OUTPUT "${FENB_MATERIAL_CATALOG}"
  COMMAND "${FENB_NODE_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/material-catalog.mjs"
  DEPENDS tools/material-catalog.mjs tools/materials.json tools/winter-materials.json
  WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
add_custom_command(OUTPUT "${CMAKE_CURRENT_SOURCE_DIR}/src/generated/ui_cursor.hpp"
  COMMAND "${FENB_NODE_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed-cursor.mjs" "${CMAKE_CURRENT_SOURCE_DIR}/src/generated/ui_cursor.hpp"
  DEPENDS tools/embed-cursor.mjs assets/cursors/fenb-pointer.svg
  WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
set_source_files_properties(src/ui.cpp PROPERTIES OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/generated/ui_cursor.hpp")
add_custom_command(OUTPUT "${CMAKE_CURRENT_SOURCE_DIR}/src/generated/presets.hpp"
  COMMAND "${FENB_NODE_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed-presets.mjs"
  DEPENDS tools/embed-presets.mjs config/FENB.ini config/builtins.json src/settings.cpp src/scene_settings.inc)
set_source_files_properties(src/settings.cpp PROPERTIES OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/generated/presets.hpp")
option(FENB_DIAGNOSTICS "Enable opt-in bounded DX9 pipeline capture" OFF)
add_custom_command(OUTPUT "${CMAKE_CURRENT_SOURCE_DIR}/src/generated/update_worker.hpp"
  COMMAND "${FENB_NODE_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed-updater.mjs"
  DEPENDS tools/embed-updater.mjs tools/update-worker.ps1)
set_source_files_properties(src/updater.cpp PROPERTIES OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/generated/update_worker.hpp")
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
set(IMGUI "${CMAKE_CURRENT_SOURCE_DIR}/vendor/imgui-1.92.9b")
add_executable(shaderc tools/shaderc.cpp)
target_link_libraries(shaderc PRIVATE d3dcompiler)
add_executable(grass-artc tools/grass-artc.cpp)
target_include_directories(grass-artc PRIVATE src)
target_link_libraries(grass-artc PRIVATE gdiplus "$<IF:$<CXX_COMPILER_ID:MSVC>,d3d9.lib,-ld3d9>")
if(NOT MSVC)
  target_link_options(grass-artc PRIVATE -municode -static)
endif()
set(FENB_GRASS_ART "${CMAKE_CURRENT_BINARY_DIR}/generated/grass_art.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/grass_model.hpp")
add_custom_command(OUTPUT ${FENB_GRASS_ART}
  COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated"
  COMMAND grass-artc "${CMAKE_CURRENT_SOURCE_DIR}/assets/grass/universe/env_grass.png" "${CMAKE_CURRENT_BINARY_DIR}/grass-card.dds"
  COMMAND grass-artc "${CMAKE_CURRENT_SOURCE_DIR}/assets/grass/universe/env_grass-et01.png" "${CMAKE_CURRENT_BINARY_DIR}/grass-winter.dds"
  COMMAND "${FENB_NODE_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed-grass.mjs" "${CMAKE_CURRENT_BINARY_DIR}/grass-card.dds" "${CMAKE_CURRENT_BINARY_DIR}/grass-winter.dds" "${CMAKE_CURRENT_BINARY_DIR}/generated/grass_art.hpp"
  COMMAND "${FENB_NODE_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/import-grass-model.mjs" "${CMAKE_CURRENT_SOURCE_DIR}/assets/grass/universe/env_grass.obj" "${CMAKE_CURRENT_BINARY_DIR}/generated/grass_model.hpp"
  DEPENDS grass-artc tools/embed-grass.mjs tools/pack-textures.mjs tools/import-grass-model.mjs assets/grass/universe/env_grass.png assets/grass/universe/env_grass-et01.png assets/grass/universe/env_grass.obj
  WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/shaders.hpp"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated"
  COMMAND shaderc "${CMAKE_CURRENT_SOURCE_DIR}/shaders/post.hlsl" "${CMAKE_CURRENT_BINARY_DIR}/generated/shaders.hpp"
  DEPENDS shaderc shaders/post.hlsl)
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/ice_ps.hpp"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated"
  COMMAND shaderc "${CMAKE_CURRENT_SOURCE_DIR}/shaders/ice_ps.hlsl" "${CMAKE_CURRENT_BINARY_DIR}/generated/ice_ps.hpp" IcePS ps_3_0
  DEPENDS shaderc shaders/ice_ps.hlsl)
add_custom_command(OUTPUT "${CMAKE_CURRENT_SOURCE_DIR}/src/generated/ice_texture.hpp"
  COMMAND "${FENB_NODE_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed-ice.mjs"
  DEPENDS tools/embed-ice.mjs tools/pack-textures.mjs assets/ice/blue-lake.dds
  WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
set_property(SOURCE src/water.cpp src/effects.cpp APPEND PROPERTY OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/generated/ice_texture.hpp")
add_custom_command(OUTPUT "${CMAKE_CURRENT_SOURCE_DIR}/src/generated/summer_catalog.hpp"
  COMMAND "${FENB_NODE_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/summer-catalog.mjs"
  DEPENDS tools/summer-catalog.mjs tools/summer-materials.json
  WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
set_property(SOURCE src/runtime.cpp APPEND PROPERTY OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/generated/summer_catalog.hpp")
foreach(stage IN ITEMS vs ps)
  string(TOUPPER "${stage}" entry_suffix)
  add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/water_${stage}.hpp"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated"
    COMMAND shaderc "${CMAKE_CURRENT_SOURCE_DIR}/shaders/water_${stage}.hlsl" "${CMAKE_CURRENT_BINARY_DIR}/generated/water_${stage}.hpp" "Water${entry_suffix}" "${stage}_3_0"
    DEPENDS shaderc "shaders/water_${stage}.hlsl")
endforeach()
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/reflection_ps.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/reflection_color_ps.hpp"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated"
  COMMAND shaderc "${CMAKE_CURRENT_SOURCE_DIR}/shaders/reflection_ps.hlsl" "${CMAKE_CURRENT_BINARY_DIR}/generated/reflection_ps.hpp" ReflectionPS ps_3_0
  COMMAND shaderc "${CMAKE_CURRENT_SOURCE_DIR}/shaders/reflection_ps.hlsl" "${CMAKE_CURRENT_BINARY_DIR}/generated/reflection_color_ps.hpp" ReflectionColorPS ps_3_0
  DEPENDS shaderc shaders/reflection_ps.hlsl shaders/water_ps.hlsl)
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/caustics.hpp"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated"
  COMMAND shaderc "${CMAKE_CURRENT_SOURCE_DIR}/shaders/caustics.hlsl" "${CMAKE_CURRENT_BINARY_DIR}/generated/caustics.hpp" CausticFieldPS ps_3_0
  DEPENDS shaderc shaders/caustics.hlsl)
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/water_v2.hpp"
  COMMAND shaderc "${CMAKE_CURRENT_SOURCE_DIR}/shaders/water_v2.hlsl" "${CMAKE_CURRENT_BINARY_DIR}/generated/water_v2.hpp" water
  DEPENDS shaderc shaders/water_v2.hlsl shaders/water_ps.hlsl)
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/scene_shaders.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/shadow_shaders.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/smaa_shaders.hpp"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated"
  COMMAND shaderc "${CMAKE_CURRENT_SOURCE_DIR}/shaders/shadow.hlsl" "${CMAKE_CURRENT_BINARY_DIR}/generated/shadow_shaders.hpp" shadow
  COMMAND shaderc "${CMAKE_CURRENT_SOURCE_DIR}/shaders/scene.hlsl" "${CMAKE_CURRENT_BINARY_DIR}/generated/scene_shaders.hpp" scene
  COMMAND shaderc "${CMAKE_CURRENT_SOURCE_DIR}/shaders/smaa.hlsl" "${CMAKE_CURRENT_BINARY_DIR}/generated/smaa_shaders.hpp" smaa
  DEPENDS shaderc shaders/shadow.hlsl shaders/scene.hlsl shaders/weather.hlsl shaders/smaa.hlsl vendor/smaa/SMAA.hlsl)
# The native adapters use x86 MSVC inline assembly and structured exceptions.
set(FENB_ENGINE_DEFAULT OFF)
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
  set(FENB_ENGINE_DEFAULT ON)
endif()
option(FENB_ENGINE_OPTIMIZATIONS "Enable x86 engine and D3D9 optimizations" ${FENB_ENGINE_DEFAULT})
if(FENB_ENGINE_OPTIMIZATIONS AND NOT CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
  message(FATAL_ERROR "FENB_ENGINE_OPTIMIZATIONS requires 32-bit MSVC.")
endif()
option(FENB_FRAME_LAB "Build the local one-shot D3D9 recorder" OFF)
set(FENB_PROXIES src/generated/proxies.cpp)
if(FENB_ENGINE_OPTIMIZATIONS)
  set(FENB_PROXIES "${CMAKE_CURRENT_BINARY_DIR}/generated/submission-proxies.cpp")
  set_source_files_properties("${FENB_PROXIES}" PROPERTIES COMPILE_OPTIONS "/Ob3")
  if(FENB_FRAME_LAB)
    add_executable(frame-replay EXCLUDE_FROM_ALL tools/frame-lab/replay.cpp)
    target_include_directories(frame-replay PRIVATE src)
    target_compile_features(frame-replay PRIVATE cxx_std_20)
    target_link_libraries(frame-replay PRIVATE d3d9 user32)
    set(FENB_PROXIES "${CMAKE_CURRENT_BINARY_DIR}/generated/frame-lab-proxies.cpp")
    set(FENB_RECORD_COMMAND COMMAND "${FENB_NODE_EXECUTABLE}" tools/frame-lab/instrument.mjs "${FENB_PROXIES}")
  endif()
  add_custom_command(OUTPUT "${FENB_PROXIES}"
    COMMAND "${FENB_NODE_EXECUTABLE}" tools/submit-proxies.mjs src/generated/proxies.cpp "${FENB_PROXIES}"
    ${FENB_RECORD_COMMAND}
    DEPENDS tools/submit-proxies.mjs tools/frame-lab/instrument.mjs src/generated/proxies.cpp
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" VERBATIM)
endif()
add_library(packed-texture STATIC src/packed_texture.cpp)
add_library(d3d9 SHARED src/exports.cpp src/proxy.cpp "${FENB_PROXIES}"
  src/settings.cpp src/runtime.cpp src/effects.cpp src/water.cpp src/scene_fx.cpp src/fps_limiter.cpp src/environment.cpp src/ui.cpp
  "${CMAKE_CURRENT_BINARY_DIR}/generated/shaders.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/reflection_ps.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/reflection_color_ps.hpp"
  "${CMAKE_CURRENT_BINARY_DIR}/generated/water_vs.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/water_ps.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/water_v2.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/ice_ps.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/caustics.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/scene_shaders.hpp"
  "${IMGUI}/imgui.cpp" "${IMGUI}/imgui_draw.cpp" "${IMGUI}/imgui_tables.cpp" "${IMGUI}/imgui_widgets.cpp"
  "${IMGUI}/backends/imgui_impl_dx9.cpp" "${IMGUI}/backends/imgui_impl_win32.cpp")
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/sfx_shaders.hpp"
  COMMAND shaderc "${CMAKE_CURRENT_SOURCE_DIR}/shaders/sfx.hlsl" "${CMAKE_CURRENT_BINARY_DIR}/generated/sfx_shaders.hpp" sfx
  DEPENDS shaderc shaders/sfx.hlsl)
if(FENB_FRAME_LAB AND FENB_ENGINE_OPTIMIZATIONS)
  target_compile_definitions(d3d9 PRIVATE FENB_FRAME_LAB)
  target_include_directories(d3d9 PRIVATE tools/frame-lab)
endif()
target_sources(d3d9 PRIVATE src/updater.cpp "${CMAKE_CURRENT_BINARY_DIR}/generated/sfx_shaders.hpp")
target_sources(d3d9 PRIVATE src/optimization.cpp)
target_sources(d3d9 PRIVATE "${FENB_MATERIAL_CATALOG}")
target_sources(d3d9 PRIVATE "${FENB_TERRAIN_CLOUD_ART}")
set(FENB_MATERIAL_SHADERS)
foreach(shader material_ps material_bark_ps material_snow_ps material_winter_ps)
  list(APPEND FENB_MATERIAL_SHADERS "${CMAKE_CURRENT_BINARY_DIR}/generated/${shader}.hpp")
endforeach()
add_custom_command(OUTPUT ${FENB_MATERIAL_SHADERS}
  COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated"
  COMMAND shaderc "${CMAKE_CURRENT_SOURCE_DIR}/shaders/material.hlsl" "${CMAKE_CURRENT_BINARY_DIR}/generated/material_ps.hpp" MaterialPS ps_2_a
  COMMAND shaderc "${CMAKE_CURRENT_SOURCE_DIR}/shaders/material.hlsl" "${CMAKE_CURRENT_BINARY_DIR}/generated/material_bark_ps.hpp" MaterialBarkPS ps_2_a
  COMMAND shaderc "${CMAKE_CURRENT_SOURCE_DIR}/shaders/material.hlsl" "${CMAKE_CURRENT_BINARY_DIR}/generated/material_snow_ps.hpp" MaterialSnowPS ps_2_a
  COMMAND shaderc "${CMAKE_CURRENT_SOURCE_DIR}/shaders/material.hlsl" "${CMAKE_CURRENT_BINARY_DIR}/generated/material_winter_ps.hpp" MaterialWinterPS ps_2_a
  DEPENDS shaderc shaders/material.hlsl)
target_sources(d3d9 PRIVATE ${FENB_MATERIAL_SHADERS})
target_include_directories(d3d9 PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" src "${IMGUI}")
target_compile_definitions(d3d9 PRIVATE IMGUI_DISABLE_DEMO_WINDOWS IMGUI_DISABLE_DEBUG_TOOLS IMGUI_IMPL_WIN32_DISABLE_GAMEPAD IMGUI_USE_BGRA_PACKED_COLOR)
target_link_libraries(d3d9 PRIVATE packed-texture dxguid comctl32 dwmapi gdi32 imm32 bcrypt winmm)
set_target_properties(d3d9 PROPERTIES PREFIX "" OUTPUT_NAME "FENB")
if(FENB_DIAGNOSTICS)
  add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/probe_depth.hpp"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated"
    COMMAND shaderc "${CMAKE_CURRENT_SOURCE_DIR}/shaders/probe_depth.hlsl" "${CMAKE_CURRENT_BINARY_DIR}/generated/probe_depth.hpp" ProbeDepth ps_3_0
    DEPENDS shaderc shaders/probe_depth.hlsl)
  target_sources(d3d9 PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated/probe_depth.hpp")
  foreach(stage IN ITEMS vs ps)
    string(TOUPPER "${stage}" entry_suffix)
    add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/probe_vertices_${stage}.hpp"
      COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated"
      COMMAND shaderc "${CMAKE_CURRENT_SOURCE_DIR}/shaders/probe_depth.hlsl" "${CMAKE_CURRENT_BINARY_DIR}/generated/probe_vertices_${stage}.hpp" "ProbeVertices${entry_suffix}" "${stage}_3_0"
      DEPENDS shaderc shaders/probe_depth.hlsl)
    target_sources(d3d9 PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated/probe_vertices_${stage}.hpp")
  endforeach()
  target_sources(d3d9 PRIVATE src/pipeline_probe.cpp)
  target_compile_definitions(d3d9 PRIVATE FENB_DIAGNOSTICS)
  target_link_libraries(d3d9 PRIVATE bcrypt)
endif()
if(FENB_ENGINE_OPTIMIZATIONS)
  set(gear_includes "#pragma once\n")
  set(gear_table "static const DWORD* const gearPrograms[]={\n")
  foreach(prefix Equipment EquipmentFog EquipmentWide EquipmentFogWide)
    set(equipment_profile ps_3_0)
    if(prefix MATCHES "^EquipmentFog")
      set(equipment_profile ps_2_0)
    endif()
    foreach(mode Modulate TextureAlpha Double DoubleAlpha Texture TextureOnly Quad QuadAlpha Add AddAlpha Factor FactorAlpha Diffuse DiffuseAlpha)
      set(entry "${prefix}${mode}")
      set(out "${CMAKE_CURRENT_BINARY_DIR}/generated/${entry}.hpp")
      add_custom_command(OUTPUT "${out}"
        COMMAND shaderc "${CMAKE_CURRENT_SOURCE_DIR}/shaders/equipment.hlsl" "${out}" "${entry}" "${equipment_profile}"
        DEPENDS shaderc shaders/equipment.hlsl VERBATIM)
      target_sources(d3d9 PRIVATE "${out}")
      string(APPEND gear_includes "#include \"${entry}.hpp\"\n")
      string(APPEND gear_table "Shader${entry},\n")
    endforeach()
  endforeach()
  file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/gear_programs.hpp" CONTENT "${gear_includes}${gear_table}};\n")
  target_sources(d3d9 PRIVATE src/performance/equipment.cpp src/performance/performance.cpp
                                src/performance/submission.cpp)
  target_compile_definitions(d3d9 PRIVATE FENB_ENGINE_OPTIMIZATIONS)
endif()
if(MSVC)
  target_sources(d3d9 PRIVATE src/fenb-msvc.def)
  target_compile_options(d3d9 PRIVATE /W4 /utf-8 /Gy /Gw)
  target_link_options(d3d9 PRIVATE /OPT:REF /OPT:ICF)
else()
  target_sources(d3d9 PRIVATE src/fenb.def)
  target_compile_options(d3d9 PRIVATE -Os -ffunction-sections -fdata-sections)
  target_link_options(d3d9 PRIVATE -static -Wl,--gc-sections,--kill-at,--exclude-all-symbols)
endif()

set(FENB_GRASS_CATALOG "${CMAKE_CURRENT_SOURCE_DIR}/src/generated/grass_catalog.hpp")
add_custom_command(OUTPUT "${FENB_GRASS_CATALOG}"
  COMMAND "${FENB_NODE_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/grass-catalog.mjs"
  DEPENDS tools/grass-catalog.mjs tools/grass-materials.json tools/trees.json tools/summer-materials.json
  WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/grass_capture_vs.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/grass_capture_ps.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/grass_blade_vs.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/grass_blade_adapted_vs.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/grass_blade_ps.hpp"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated"
  COMMAND shaderc "${CMAKE_CURRENT_SOURCE_DIR}/shaders/grass_capture.hlsl" "${CMAKE_CURRENT_BINARY_DIR}/generated/grass_capture_vs.hpp" GrassCaptureVS vs_3_0
  COMMAND shaderc "${CMAKE_CURRENT_SOURCE_DIR}/shaders/grass_capture.hlsl" "${CMAKE_CURRENT_BINARY_DIR}/generated/grass_capture_ps.hpp" GrassCapturePS ps_3_0
  COMMAND shaderc "${CMAKE_CURRENT_SOURCE_DIR}/shaders/grass_blades.hlsl" "${CMAKE_CURRENT_BINARY_DIR}/generated/grass_blade_vs.hpp" GrassBladeVS vs_3_0
  COMMAND shaderc "${CMAKE_CURRENT_SOURCE_DIR}/shaders/grass_blades.hlsl" "${CMAKE_CURRENT_BINARY_DIR}/generated/grass_blade_adapted_vs.hpp" GrassBladeAdaptedVS vs_3_0
  COMMAND shaderc "${CMAKE_CURRENT_SOURCE_DIR}/shaders/grass_blades.hlsl" "${CMAKE_CURRENT_BINARY_DIR}/generated/grass_blade_ps.hpp" GrassBladePS ps_3_0
  DEPENDS shaderc shaders/grass_capture.hlsl shaders/grass_blades.hlsl shaders/grass_ground_color.hlsli)
set(FENB_GRASS_SHADERS "${CMAKE_CURRENT_BINARY_DIR}/generated/grass_capture_vs.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/grass_capture_ps.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/grass_blade_vs.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/grass_blade_adapted_vs.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/grass_blade_ps.hpp")
list(APPEND FENB_GRASS_SHADERS "${FENB_GRASS_ART}")
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/grass_model_vs.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/grass_model_ps.hpp"
  "${CMAKE_CURRENT_BINARY_DIR}/generated/understory_vs.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/understory_ps.hpp"
  "${CMAKE_CURRENT_BINARY_DIR}/generated/snow_drift_vs.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/snow_drift_ps.hpp"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated"
  COMMAND shaderc "${CMAKE_CURRENT_SOURCE_DIR}/shaders/grass_model.hlsl" "${CMAKE_CURRENT_BINARY_DIR}/generated/grass_model_vs.hpp" GrassModelVS vs_3_0
  COMMAND shaderc "${CMAKE_CURRENT_SOURCE_DIR}/shaders/grass_model.hlsl" "${CMAKE_CURRENT_BINARY_DIR}/generated/grass_model_ps.hpp" GrassModelPS ps_3_0
  COMMAND shaderc "${CMAKE_CURRENT_SOURCE_DIR}/shaders/grass_model.hlsl" "${CMAKE_CURRENT_BINARY_DIR}/generated/understory_vs.hpp" UnderstoryVS vs_3_0
  COMMAND shaderc "${CMAKE_CURRENT_SOURCE_DIR}/shaders/grass_model.hlsl" "${CMAKE_CURRENT_BINARY_DIR}/generated/understory_ps.hpp" UnderstoryPS ps_3_0
  COMMAND shaderc "${CMAKE_CURRENT_SOURCE_DIR}/shaders/grass_model.hlsl" "${CMAKE_CURRENT_BINARY_DIR}/generated/snow_drift_vs.hpp" SnowDriftVS vs_3_0
  COMMAND shaderc "${CMAKE_CURRENT_SOURCE_DIR}/shaders/grass_model.hlsl" "${CMAKE_CURRENT_BINARY_DIR}/generated/snow_drift_ps.hpp" SnowDriftPS ps_3_0
  DEPENDS shaderc shaders/grass_model.hlsl)
list(APPEND FENB_GRASS_SHADERS "${CMAKE_CURRENT_BINARY_DIR}/generated/grass_model_vs.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/grass_model_ps.hpp"
  "${CMAKE_CURRENT_BINARY_DIR}/generated/understory_vs.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/understory_ps.hpp"
  "${CMAKE_CURRENT_BINARY_DIR}/generated/snow_drift_vs.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/snow_drift_ps.hpp")
set(FENB_BUSH_ART "${CMAKE_CURRENT_BINARY_DIR}/generated/bush_varieties.hpp")
add_custom_command(OUTPUT "${FENB_BUSH_ART}"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated"
  COMMAND "${FENB_NODE_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed-bush-varieties.mjs" "${FENB_BUSH_ART}"
  DEPENDS tools/embed-bush-varieties.mjs tools/pack-textures.mjs assets/undergrowth/narrow.dds assets/undergrowth/round.dds
          assets/undergrowth/blossom.dds assets/undergrowth/blue.dds)
list(APPEND FENB_GRASS_SHADERS "${FENB_BUSH_ART}")
set(FENB_MARSH_ART "${CMAKE_CURRENT_BINARY_DIR}/generated/marsh_art.hpp")
add_custom_command(OUTPUT "${FENB_MARSH_ART}"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated"
  COMMAND "${FENB_NODE_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/embed-marsh.mjs" "${FENB_MARSH_ART}"
  DEPENDS tools/embed-marsh.mjs tools/pack-textures.mjs assets/grass/universe/obj_macoprgr3-01.dds)
list(APPEND FENB_GRASS_SHADERS "${FENB_MARSH_ART}")
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/snow_pressure_ps.hpp"
  COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated"
  COMMAND shaderc "${CMAKE_CURRENT_SOURCE_DIR}/shaders/snow_pressure.hlsl" "${CMAKE_CURRENT_BINARY_DIR}/generated/snow_pressure_ps.hpp" SnowPressurePS ps_3_0
  DEPENDS shaderc shaders/snow_pressure.hlsl)
list(APPEND FENB_GRASS_SHADERS "${CMAKE_CURRENT_BINARY_DIR}/generated/snow_pressure_ps.hpp")
target_sources(d3d9 PRIVATE src/grass.cpp "${FENB_GRASS_CATALOG}" ${FENB_GRASS_SHADERS})

include(CTest)
if(BUILD_TESTING)
  add_executable(mod-layout-test tests/mod_layout_test.cpp)
  target_include_directories(mod-layout-test PRIVATE src)
  if(MSVC)
    target_compile_options(mod-layout-test PRIVATE /UNDEBUG)
  else()
    target_link_options(mod-layout-test PRIVATE -static)
  endif()
  add_test(NAME mod-layout COMMAND mod-layout-test)
  find_program(FENB_TEST_POWERSHELL NAMES pwsh powershell)
  if(FENB_TEST_POWERSHELL)
    add_test(NAME mod-update-policy COMMAND "${FENB_TEST_POWERSHELL}" -NoProfile -ExecutionPolicy Bypass -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/mod_update_policy_test.ps1")
  endif()
  add_test(NAME grass-model-source COMMAND "${FENB_NODE_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/grass_model_test.mjs")
  set_tests_properties(grass-model-source PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
  add_executable(tree-test tests/tree_test.cpp "${CMAKE_CURRENT_SOURCE_DIR}/src/generated/trees.hpp")
  target_include_directories(tree-test PRIVATE src)
  target_link_libraries(tree-test PRIVATE packed-texture dxguid bcrypt "$<IF:$<CXX_COMPILER_ID:MSVC>,d3d9.lib,-ld3d9>")
  add_test(NAME trees COMMAND tree-test)
  add_executable(grass-test tests/grass_test.cpp src/grass.cpp "${FENB_GRASS_CATALOG}" ${FENB_GRASS_SHADERS})
  target_include_directories(grass-test PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" src)
  target_link_libraries(grass-test PRIVATE packed-texture dxguid bcrypt gdiplus "$<IF:$<CXX_COMPILER_ID:MSVC>,d3d9.lib,-ld3d9>")
  add_test(NAME grass COMMAND grass-test)
  set_tests_properties(grass PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
  add_executable(material-test tests/material_test.cpp "${FENB_MATERIAL_CATALOG}" ${FENB_MATERIAL_SHADERS})
  target_include_directories(material-test PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" src)
  target_link_libraries(material-test PRIVATE dxguid bcrypt gdiplus "$<IF:$<CXX_COMPILER_ID:MSVC>,d3d9.lib,-ld3d9>")
  if(MINGW)
    target_link_options(material-test PRIVATE -static)
  endif()
  add_test(NAME material COMMAND material-test)
  add_test(NAME material-msaa COMMAND material-test --msaa)
  add_executable(resource-cache-test tests/resource_cache_test.cpp)
  target_include_directories(resource-cache-test PRIVATE src)
  if(MSVC)
    target_compile_options(resource-cache-test PRIVATE /UNDEBUG)
  endif()
  add_test(NAME resource-cache COMMAND resource-cache-test)
  add_executable(optimization-test tests/optimization_test.cpp)
  target_include_directories(optimization-test PRIVATE src)
  if(MSVC)
    target_compile_options(optimization-test PRIVATE /UNDEBUG)
  endif()
  add_test(NAME optimization COMMAND optimization-test)
  add_executable(optimization-engine-controls-test tests/optimization_test.cpp)
  target_include_directories(optimization-engine-controls-test PRIVATE src)
  target_compile_definitions(optimization-engine-controls-test PRIVATE FENB_ENGINE_OPTIMIZATIONS)
  if(MSVC)
    target_compile_options(optimization-engine-controls-test PRIVATE /UNDEBUG)
  endif()
  add_test(NAME optimization-engine-controls COMMAND optimization-engine-controls-test)
  add_executable(actor-visibility-test tests/actor_visibility_test.cpp)
  target_include_directories(actor-visibility-test PRIVATE src)
  if(MSVC)
    target_compile_options(actor-visibility-test PRIVATE /UNDEBUG)
  endif()
  add_test(NAME actor-visibility COMMAND actor-visibility-test)
  add_executable(optimization-binding-test tests/optimization_binding_test.cpp)
  target_include_directories(optimization-binding-test PRIVATE src)
  target_link_libraries(optimization-binding-test PRIVATE winmm user32)
  add_executable(optimization-engine-binding-test tests/optimization_binding_test.cpp)
  target_include_directories(optimization-engine-binding-test PRIVATE src)
  target_compile_definitions(optimization-engine-binding-test PRIVATE FENB_ENGINE_OPTIMIZATIONS)
  target_link_libraries(optimization-engine-binding-test PRIVATE winmm user32)
  if(MINGW)
    target_link_options(optimization-binding-test PRIVATE -static -municode)
    target_link_options(optimization-engine-binding-test PRIVATE -static -municode)
  endif()
  add_executable(resource-benchmark EXCLUDE_FROM_ALL tests/resource_benchmark.cpp)
  target_include_directories(resource-benchmark PRIVATE src)
  add_executable(crowd-benchmark EXCLUDE_FROM_ALL tests/crowd_benchmark.cpp)
  target_include_directories(crowd-benchmark PRIVATE src)
  target_link_libraries(crowd-benchmark PRIVATE gdi32)
  if(MINGW)
    target_link_options(resource-benchmark PRIVATE -static -municode)
    target_link_options(crowd-benchmark PRIVATE -static -municode)
  endif()
  foreach(native_test IN ITEMS animation camera world mover mover_legacy mover_services app sfx_follow sfx_time refinement layer_time background hybrid binding)
    add_executable(native-${native_test}-test tests/native_${native_test}_test.cpp)
    target_include_directories(native-${native_test}-test PRIVATE src)
    target_link_libraries(native-${native_test}-test PRIVATE winmm user32)
    if(MSVC)
      target_compile_options(native-${native_test}-test PRIVATE /UNDEBUG)
    endif()
    if(native_test STREQUAL "binding")
      target_sources(native-${native_test}-test PRIVATE src/fps_limiter.cpp src/environment.cpp)
      if(MINGW)
        target_link_options(native-${native_test}-test PRIVATE -municode)
      endif()
      set(FENB_NATIVE_TEST_IMAGE "" CACHE FILEPATH "Optional client PE for nonexecuting native binding tests")
      set(FENB_PRESENTATION_TEST_IMAGE "" CACHE FILEPATH "Optional rebuilt client PE for presentation binding tests")
      if(FENB_NATIVE_TEST_IMAGE)
        add_test(NAME native-binding COMMAND native-binding-test "${FENB_NATIVE_TEST_IMAGE}")
        add_test(NAME optimization-binding COMMAND optimization-binding-test "${FENB_NATIVE_TEST_IMAGE}")
        add_test(NAME optimization-engine-binding COMMAND optimization-engine-binding-test "${FENB_NATIVE_TEST_IMAGE}")
        add_test(NAME refinement-binding COMMAND native-refinement-test "${FENB_NATIVE_TEST_IMAGE}")
      endif()
      if(FENB_PRESENTATION_TEST_IMAGE)
        add_test(NAME presentation-binding COMMAND native-binding-test "${FENB_PRESENTATION_TEST_IMAGE}" --presentation)
      endif()
    else()
      add_test(NAME native-${native_test} COMMAND native-${native_test}-test)
    endif()
  endforeach()
  add_executable(presentation-clock-test tests/presentation_clock_test.cpp)
  target_include_directories(presentation-clock-test PRIVATE src)
  if(MSVC)
    target_compile_options(presentation-clock-test PRIVATE /UNDEBUG)
  endif()
  add_test(NAME presentation-clock COMMAND presentation-clock-test)
  add_executable(camera-current-test tests/camera_current_test.cpp)
  target_include_directories(camera-current-test PRIVATE src)
  if(MSVC)
    target_compile_options(camera-current-test PRIVATE /UNDEBUG)
  endif()
  add_test(NAME camera-current-time COMMAND camera-current-test)
  add_executable(visual-animation-test tests/visual_animation_test.cpp)
  target_include_directories(visual-animation-test PRIVATE src)
  # Keep assertions enabled in the Release validation executable.
  if(MSVC)
    target_compile_options(visual-animation-test PRIVATE /UNDEBUG)
  endif()
  add_test(NAME visual-animation COMMAND visual-animation-test)
  add_executable(visual-restore-test tests/visual_restore_test.cpp)
  target_include_directories(visual-restore-test PRIVATE src)
  if(MSVC)
    target_compile_options(visual-restore-test PRIVATE /UNDEBUG)
  endif()
  add_test(NAME visual-restore COMMAND visual-restore-test)
  add_test(NAME updater-transactions COMMAND powershell.exe -NoProfile -ExecutionPolicy Bypass
    -File "${CMAKE_CURRENT_SOURCE_DIR}/tests/updater_test.ps1" -Binary "$<TARGET_FILE:d3d9>"
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
  if(FENB_DIAGNOSTICS)
    add_executable(water-capture-test tests/water_capture_test.cpp src/pipeline_probe.cpp src/water.cpp src/scene_fx.cpp
      "${CMAKE_CURRENT_BINARY_DIR}/generated/probe_depth.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/probe_vertices_vs.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/probe_vertices_ps.hpp"
      "${CMAKE_CURRENT_BINARY_DIR}/generated/reflection_ps.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/reflection_color_ps.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/water_vs.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/water_ps.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/water_v2.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/ice_ps.hpp"
      "${CMAKE_CURRENT_BINARY_DIR}/generated/scene_shaders.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/caustics.hpp")
    target_include_directories(water-capture-test PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" src)
    target_compile_definitions(water-capture-test PRIVATE FENB_DIAGNOSTICS)
    target_link_libraries(water-capture-test PRIVATE packed-texture dxguid bcrypt "$<IF:$<CXX_COMPILER_ID:MSVC>,d3d9.lib,-ld3d9>")
    if(NOT MSVC)
      target_link_options(water-capture-test PRIVATE -static)
    endif()
    add_test(NAME water-capture COMMAND water-capture-test WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
  endif()
  add_executable(sky-detail-test tests/sky_detail_test.cpp "${CMAKE_CURRENT_BINARY_DIR}/generated/scene_shaders.hpp")
  target_include_directories(sky-detail-test PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" src)
  if(MSVC)
    target_link_libraries(sky-detail-test PRIVATE "d3d9.lib")
  else()
    target_link_options(sky-detail-test PRIVATE -static)
    target_link_libraries(sky-detail-test PRIVATE "-ld3d9")
  endif()
  add_test(NAME sky-detail COMMAND sky-detail-test WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
  add_executable(clarity-test tests/clarity_test.cpp "${CMAKE_CURRENT_BINARY_DIR}/generated/scene_shaders.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/shaders.hpp")
  target_include_directories(clarity-test PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" src)
  if(MSVC)
    target_link_libraries(clarity-test PRIVATE "d3d9.lib")
  else()
    target_link_options(clarity-test PRIVATE -static)
    target_link_libraries(clarity-test PRIVATE "-ld3d9")
  endif()
  add_test(NAME vfx-clarity COMMAND clarity-test WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
  add_executable(sfx-test tests/sfx_test.cpp "${CMAKE_CURRENT_BINARY_DIR}/generated/sfx_shaders.hpp")
  target_include_directories(sfx-test PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" src)
  target_link_libraries(sfx-test PRIVATE dxguid bcrypt)
  if(FENB_ENGINE_OPTIMIZATIONS)
    target_compile_definitions(sfx-test PRIVATE FENB_ENGINE_OPTIMIZATIONS)
  endif()
  if(MSVC)
    target_link_libraries(sfx-test PRIVATE "d3d9.lib")
  else()
    target_link_options(sfx-test PRIVATE -static)
    target_link_libraries(sfx-test PRIVATE "-ld3d9")
  endif()
  add_test(NAME sfx-material COMMAND sfx-test WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
  add_executable(water-test tests/water_test.cpp src/water.cpp src/scene_fx.cpp
    "${CMAKE_CURRENT_BINARY_DIR}/generated/reflection_ps.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/reflection_color_ps.hpp"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/water_vs.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/water_ps.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/water_v2.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/ice_ps.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/caustics.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/scene_shaders.hpp")
  target_include_directories(water-test PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" src)
  target_link_libraries(water-test PRIVATE packed-texture dxguid bcrypt)
  if(MSVC)
    target_link_libraries(water-test PRIVATE "d3d9.lib")
  else()
    target_link_options(water-test PRIVATE -static)
    target_link_libraries(water-test PRIVATE "-ld3d9")
  endif()
  add_test(NAME water-material COMMAND water-test WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
  add_test(NAME water-material-msaa COMMAND water-test --msaa WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
  add_executable(water-scene-test tests/water_scene_test.cpp src/water.cpp src/scene_fx.cpp
    "${CMAKE_CURRENT_BINARY_DIR}/generated/reflection_ps.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/reflection_color_ps.hpp"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/water_vs.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/water_ps.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/water_v2.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/ice_ps.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/caustics.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/scene_shaders.hpp")
  target_include_directories(water-scene-test PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" src)
  target_link_libraries(water-scene-test PRIVATE packed-texture dxguid bcrypt)
  if(MSVC)
    target_link_libraries(water-scene-test PRIVATE "d3d9.lib")
  else()
    target_link_options(water-scene-test PRIVATE -static)
    target_link_libraries(water-scene-test PRIVATE "-ld3d9")
  endif()
  add_test(NAME water-scene COMMAND water-scene-test WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
  add_test(NAME water-scene-msaa COMMAND water-scene-test --msaa WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
  add_test(NAME water-scene-d24 COMMAND water-scene-test --depth24 WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
  add_test(NAME water-scene-d24-msaa COMMAND water-scene-test --depth24 --msaa WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
  add_executable(environment-test tests/environment_test.cpp src/environment.cpp src/fps_limiter.cpp)
  target_include_directories(environment-test PRIVATE src)
  target_link_libraries(environment-test PRIVATE "$<IF:$<CXX_COMPILER_ID:MSVC>,d3d9.lib,-ld3d9>" bcrypt winmm)
  if(NOT MSVC)
    target_link_options(environment-test PRIVATE -static)
  endif()
  add_test(NAME environment COMMAND environment-test WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
  foreach(mode IN ITEMS standard engine)
    add_executable(environment-controls-${mode}-test tests/environment_controls_test.cpp)
    target_include_directories(environment-controls-${mode}-test PRIVATE src)
    target_link_libraries(environment-controls-${mode}-test PRIVATE "$<IF:$<CXX_COMPILER_ID:MSVC>,d3d9.lib,-ld3d9>")
    if(mode STREQUAL "engine")
      target_compile_definitions(environment-controls-${mode}-test PRIVATE FENB_ENGINE_OPTIMIZATIONS)
    endif()
    if(NOT MSVC)
      target_link_options(environment-controls-${mode}-test PRIVATE -static)
    endif()
    add_test(NAME environment-controls-${mode} COMMAND environment-controls-${mode}-test)
  endforeach()
  add_executable(fps-limiter-test tests/fps_limiter_test.cpp src/fps_limiter.cpp)
  target_include_directories(fps-limiter-test PRIVATE src)
  target_link_libraries(fps-limiter-test PRIVATE bcrypt winmm)
  add_test(NAME fps-limiter COMMAND fps-limiter-test WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
  add_executable(client-layout-test tests/client_layout_test.cpp src/fps_limiter.cpp src/environment.cpp)
  target_include_directories(client-layout-test PRIVATE src)
  target_link_libraries(client-layout-test PRIVATE "$<IF:$<CXX_COMPILER_ID:MSVC>,d3d9.lib,-ld3d9>" winmm)
  if(NOT MSVC)
    target_link_options(client-layout-test PRIVATE -static)
  endif()
  add_test(NAME client-layout COMMAND client-layout-test WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
  add_executable(depth-policy-test tests/depth_policy_test.cpp src/settings.cpp src/fps_limiter.cpp)
  add_executable(depth-copy-test tests/depth_copy_test.cpp)
  target_include_directories(depth-copy-test PRIVATE src)
  target_link_libraries(depth-copy-test PRIVATE dxguid "$<IF:$<CXX_COMPILER_ID:MSVC>,d3d9.lib,-ld3d9>")
  if(NOT MSVC)
    target_link_options(depth-copy-test PRIVATE -static)
  endif()
  add_test(NAME shared-depth COMMAND depth-copy-test WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
  add_executable(scene-fx-test tests/scene_fx_test.cpp src/scene_fx.cpp src/effects.cpp src/settings.cpp
    "${CMAKE_CURRENT_BINARY_DIR}/generated/scene_shaders.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/shaders.hpp")
  target_include_directories(scene-fx-test PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" src)
  target_link_libraries(scene-fx-test PRIVATE packed-texture dxguid bcrypt "$<IF:$<CXX_COMPILER_ID:MSVC>,d3d9.lib,-ld3d9>")
  if(NOT MSVC)
    target_link_options(scene-fx-test PRIVATE -static)
  endif()
  add_test(NAME scene-fx COMMAND scene-fx-test WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
  add_test(NAME scene-fx-msaa COMMAND scene-fx-test --msaa WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
  target_include_directories(depth-policy-test PRIVATE src)
  target_link_libraries(depth-policy-test PRIVATE bcrypt winmm "$<IF:$<CXX_COMPILER_ID:MSVC>,d3d9.lib,-ld3d9>")
  if(NOT MSVC)
    target_link_options(depth-policy-test PRIVATE -static)
  endif()
  add_test(NAME depth-policy COMMAND depth-policy-test WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
  add_executable(settings-test tests/settings_test.cpp src/settings.cpp)
  target_include_directories(settings-test PRIVATE src)
  # The settings fixture reads the shipped defaults and writes its own round-trip files.
  file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/build")
  configure_file(config/FENB.ini config/FENB.ini COPYONLY)
  if(FENB_ENGINE_OPTIMIZATIONS)
    target_compile_definitions(settings-test PRIVATE FENB_ENGINE_OPTIMIZATIONS)
    include(tests/performance.cmake)
  endif()
  add_test(NAME settings COMMAND settings-test)
  add_executable(FENB-preview tests/dx9_test.cpp src/settings.cpp "${CMAKE_CURRENT_BINARY_DIR}/generated/sfx_shaders.hpp")
  target_include_directories(FENB-preview PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" src)
  target_link_libraries(FENB-preview PRIVATE "$<IF:$<CXX_COMPILER_ID:MSVC>,d3d9.lib,-ld3d9>" dxguid gdi32 gdiplus psapi bcrypt)
  add_dependencies(FENB-preview d3d9)
  if(FENB_DIAGNOSTICS)
    add_test(NAME modloader-update-abi COMMAND FENB-preview --diagnostic-update-contract)
  else()
    add_test(NAME modloader-update-abi COMMAND FENB-preview --update-contract)
  endif()
  add_test(NAME msaa-live-recovery COMMAND FENB-preview --aa-test)
  add_test(NAME adaptive-particles COMMAND FENB-preview --particle-test)
  add_executable(hud-test tests/hud_test.cpp src/settings.cpp)
  target_include_directories(hud-test PRIVATE src)
  target_link_libraries(hud-test PRIVATE "$<IF:$<CXX_COMPILER_ID:MSVC>,d3d9.lib,-ld3d9>" dxguid)
  add_dependencies(hud-test d3d9)
  add_test(NAME hud-preservation COMMAND hud-test)
  # These programs replace FENB.ini next to the preview DLL during the test.
  set_tests_properties(msaa-live-recovery adaptive-particles hud-preservation PROPERTIES RESOURCE_LOCK fenb_preview_config)
  add_executable(runtime-test tests/runtime_test.cpp src/runtime.cpp src/settings.cpp src/effects.cpp src/water.cpp src/scene_fx.cpp src/grass.cpp src/fps_limiter.cpp src/environment.cpp src/ui.cpp
    "${CMAKE_CURRENT_BINARY_DIR}/generated/shaders.hpp"
    "${IMGUI}/imgui.cpp" "${IMGUI}/imgui_draw.cpp" "${IMGUI}/imgui_tables.cpp" "${IMGUI}/imgui_widgets.cpp"
    "${IMGUI}/backends/imgui_impl_dx9.cpp" "${IMGUI}/backends/imgui_impl_win32.cpp")
  target_sources(runtime-test PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated/water_vs.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/water_ps.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/water_v2.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/ice_ps.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/caustics.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/scene_shaders.hpp")
  target_sources(runtime-test PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated/reflection_ps.hpp" "${CMAKE_CURRENT_BINARY_DIR}/generated/reflection_color_ps.hpp")
  target_sources(runtime-test PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated/sfx_shaders.hpp")
  target_sources(runtime-test PRIVATE src/updater.cpp)
  target_sources(runtime-test PRIVATE src/optimization.cpp ${FENB_GRASS_SHADERS} "${FENB_GRASS_CATALOG}")
  target_compile_definitions(runtime-test PRIVATE FENB_UPDATER_OFFLINE_TESTS)
  target_include_directories(runtime-test PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" src "${IMGUI}")
  target_compile_definitions(runtime-test PRIVATE IMGUI_DISABLE_DEMO_WINDOWS IMGUI_DISABLE_DEBUG_TOOLS IMGUI_IMPL_WIN32_DISABLE_GAMEPAD IMGUI_USE_BGRA_PACKED_COLOR)
  # Use the system import library, not the d3d9 proxy target (this test instantiates Runtime directly).
  target_link_libraries(runtime-test PRIVATE packed-texture dxguid comctl32 dwmapi gdi32 imm32 bcrypt winmm)
  if(MSVC)
    target_link_libraries(runtime-test PRIVATE "d3d9.lib")
    target_compile_options(runtime-test PRIVATE /utf-8)
  else()
    target_link_options(runtime-test PRIVATE -static)
    target_link_libraries(runtime-test PRIVATE "-ld3d9")
  endif()
  add_test(NAME runtime-autosave COMMAND runtime-test WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
endif()

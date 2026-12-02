function(ytec_configure_target target_name)
  target_compile_definitions(
    ${target_name}
    PRIVATE
      UNICODE
      _UNICODE
      WIN32_LEAN_AND_MEAN
      NOMINMAX
  )

  target_compile_options(
    ${target_name}
    PRIVATE
      /W4
      /WX
      /permissive-
      /Zc:__cplusplus
      /utf-8
      /sdl
      /guard:cf
  )

  target_link_options(
    ${target_name}
    PRIVATE
      /DYNAMICBASE
      /NXCOMPAT
      /guard:cf
  )

  if(YTEC_ENABLE_ASAN)
    # Debug information is also required in optimized ASan configurations:
    # otherwise MSVC emits C5072, which our /WX policy correctly rejects.
    target_compile_options(${target_name} PRIVATE /fsanitize=address /Zi)
    # Use the runtime belonging to this compiler, before other import libraries.
    # Automatic inference can hang before main in the driver-session test with
    # this toolchain. The unchanged object passes with these explicit libraries.
    # Since VS 17.7 both CRT modes use the dynamic ASan runtime; only the thunk
    # differs. Resolve the effective CRT per configuration (including genex).
    if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "MSVC" OR MSVC_VERSION LESS 1937)
      message(FATAL_ERROR "Explicit ASan runtime linking requires MSVC 19.37 or newer")
    endif()
    get_filename_component(_ytec_compiler_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
    get_filename_component(_ytec_compiler_root "${_ytec_compiler_bin}/../../.." ABSOLUTE)
    set(_ytec_asan_lib_dir "${_ytec_compiler_root}/lib/x64")
    foreach(_ytec_asan_library dynamic dynamic_runtime_thunk static_runtime_thunk)
      if(NOT EXISTS "${_ytec_asan_lib_dir}/clang_rt.asan_${_ytec_asan_library}-x86_64.lib")
        message(FATAL_ERROR "Matching compiler ASan library missing: ${_ytec_asan_library}")
      endif()
    endforeach()
    get_target_property(_ytec_crt ${target_name} MSVC_RUNTIME_LIBRARY)
    if(NOT _ytec_crt)
      set(_ytec_crt "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
    endif()
    set(_ytec_dynamic_crt "$<IN_LIST:$<GENEX_EVAL:${_ytec_crt}>,MultiThreadedDLL;MultiThreadedDebugDLL>")
    set(_ytec_asan_thunk "$<IF:${_ytec_dynamic_crt},dynamic_runtime_thunk,static_runtime_thunk>")
    target_link_options(${target_name} PRIVATE
      /INCREMENTAL:NO
      /INFERASANLIBS:NO
      "${_ytec_asan_lib_dir}/clang_rt.asan_dynamic-x86_64.lib"
      "/WHOLEARCHIVE:${_ytec_asan_lib_dir}/clang_rt.asan_${_ytec_asan_thunk}-x86_64.lib"
    )
  endif()

  if(YTEC_ENABLE_MSVC_ANALYZE)
    target_compile_options(${target_name} PRIVATE /analyze /analyze:external-)
  endif()
endfunction()


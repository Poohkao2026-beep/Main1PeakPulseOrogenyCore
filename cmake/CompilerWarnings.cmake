function(peak_pulse_configure_warnings target)
  if(MSVC)
    # C4324: structure padded due to alignas; the cache-line padding is intentional.
    target_compile_options(${target} PRIVATE /W4 /permissive- /EHs-c- /GR- /wd4324)
    target_compile_definitions(${target} PRIVATE _HAS_EXCEPTIONS=0)
    if(PEAK_PULSE_WARNINGS_AS_ERRORS)
      target_compile_options(${target} PRIVATE /WX)
    endif()
  elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(
      ${target}
      PRIVATE
        -Wall
        -Wextra
        -Wpedantic
        -Wconversion
        -Wshadow
        -Wold-style-cast
        -fno-exceptions
        -fno-rtti
    )
    if(PEAK_PULSE_WARNINGS_AS_ERRORS)
      target_compile_options(${target} PRIVATE -Werror)
    endif()
  else()
    message(FATAL_ERROR "Unsupported compiler: ${CMAKE_CXX_COMPILER_ID}")
  endif()
endfunction()

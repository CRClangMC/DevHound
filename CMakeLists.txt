cmake_minimum_required(VERSION 3.20)
project(DevHound VERSION 2.0.3 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
  add_compile_options(/W4 /utf-8)
endif()

set(EVERYTHING_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/everything")
set(EVERYTHING_SOURCE "${EVERYTHING_DIR}/src/Everything.c")
set(DEVHOUND_RESOURCE "${CMAKE_CURRENT_SOURCE_DIR}/devhound.rc")

foreach(lang IN ITEMS zh en)
  add_executable(devhound-${lang}
    src-${lang}/main.cpp
    ${EVERYTHING_SOURCE}
    ${DEVHOUND_RESOURCE})
  target_include_directories(devhound-${lang} PRIVATE "${EVERYTHING_DIR}/include")
  if(MSVC)
    set_source_files_properties(${EVERYTHING_SOURCE} PROPERTIES
      COMPILE_OPTIONS "/W3"
      COMPILE_DEFINITIONS "UNICODE;_UNICODE")
  endif()
  if(WIN32)
    target_link_libraries(devhound-${lang} PRIVATE version psapi advapi32 user32)
  endif()
  if(MINGW)
    # wmain() is the Unicode entry point; MinGW needs this switch to link it.
    target_link_options(devhound-${lang} PRIVATE -municode)
  elseif(NOT MSVC)
    target_compile_options(devhound-${lang} PRIVATE -finput-charset=UTF-8 -fexec-charset=UTF-8)
  endif()
  set_target_properties(devhound-${lang} PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
endforeach()

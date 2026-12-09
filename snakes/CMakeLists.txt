cmake_minimum_required(VERSION 3.16)
project(snakes LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Protobuf REQUIRED)
find_program(PROTOC_EXECUTABLE protoc HINTS /opt/homebrew/bin /usr/local/bin)
if(NOT PROTOC_EXECUTABLE AND TARGET protobuf::protoc)
  set(PROTOC_EXECUTABLE protobuf::protoc)
endif()

set(PROTO_FILE "${CMAKE_CURRENT_SOURCE_DIR}/snakes.proto")
if(NOT EXISTS "${PROTO_FILE}")
  file(GLOB_RECURSE FOUND_PROTOS "${CMAKE_CURRENT_SOURCE_DIR}/*.proto")
  if(FOUND_PROTOS)
    list(GET FOUND_PROTOS 0 PROTO_FILE)
  endif()
endif()

if(NOT EXISTS "${PROTO_FILE}")
  message(FATAL_ERROR "Cannot find snakes.proto in ${CMAKE_CURRENT_SOURCE_DIR}")
endif()
if(NOT PROTOC_EXECUTABLE)
  message(FATAL_ERROR "protoc executable not found")
endif()

get_filename_component(PROTO_FILE_DIR "${PROTO_FILE}" DIRECTORY)
get_filename_component(PROTO_FILE_NAME "${PROTO_FILE}" NAME)

set(PROTO_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}")
file(MAKE_DIRECTORY "${PROTO_GEN_DIR}")

set(PROTO_SRCS "${PROTO_GEN_DIR}/snakes.pb.cc")
set(PROTO_HDRS "${PROTO_GEN_DIR}/snakes.pb.h")

add_custom_command(
        OUTPUT "${PROTO_SRCS}" "${PROTO_HDRS}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${PROTO_GEN_DIR}"
        COMMAND "${PROTOC_EXECUTABLE}"
        "--cpp_out=${PROTO_GEN_DIR}"
        "-I${PROTO_FILE_DIR}"
        "${PROTO_FILE}"
        DEPENDS "${PROTO_FILE}"
        COMMENT "Generating protobuf C++ sources from ${PROTO_FILE_NAME}"
        VERBATIM
)

add_custom_target(snakes_proto_gen DEPENDS "${PROTO_SRCS}" "${PROTO_HDRS}")

add_library(snakes_proto STATIC
        "${PROTO_SRCS}"
        "${PROTO_HDRS}"
)
add_dependencies(snakes_proto snakes_proto_gen)

target_include_directories(snakes_proto
        PUBLIC
        "${PROTO_GEN_DIR}"
)

target_link_libraries(snakes_proto
        PUBLIC
        protobuf::libprotobuf
)

file(GLOB ABSL_LIBS
        "/opt/homebrew/lib/libabsl_*.dylib"
        "/usr/local/lib/libabsl_*.dylib"
)
if(ABSL_LIBS)
  list(REMOVE_DUPLICATES ABSL_LIBS)
  target_link_libraries(snakes_proto
          PUBLIC
          ${ABSL_LIBS}
  )
endif()

file(GLOB_RECURSE APP_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cc"
)

find_package(PkgConfig QUIET)
set(SDL_INCLUDE_DIRS "")
set(SDL_LIBRARIES "")

if(PkgConfig_FOUND)
  pkg_check_modules(SDL2 QUIET sdl2 SDL2_ttf)
  if(SDL2_FOUND)
    set(SDL_INCLUDE_DIRS ${SDL2_INCLUDE_DIRS})
    set(SDL2_LIBRARIES ${SDL2_LINK_LIBRARIES})
  endif()
endif()

if(NOT SDL_LIBRARIES)
  find_path(SDL2_INC SDL.h HINTS /opt/homebrew/include/SDL2 /usr/local/include/SDL2)
  find_path(SDL2_TTF_INC SDL_ttf.h HINTS /opt/homebrew/include/SDL2 /usr/local/include/SDL2)
  find_library(SDL2_LIB NAMES SDL2 HINTS /opt/homebrew/lib /usr/local/lib)
  find_library(SDL2_TTF_LIB NAMES SDL2_ttf HINTS /opt/homebrew/lib /usr/local/lib)
  if(SDL2_INC)
    list(APPEND SDL_INCLUDE_DIRS "${SDL2_INC}")
  endif()
  if(SDL2_TTF_INC AND NOT SDL2_TTF_INC STREQUAL SDL2_INC)
    list(APPEND SDL_INCLUDE_DIRS "${SDL2_TTF_INC}")
  endif()
  if(SDL2_LIB)
    list(APPEND SDL_LIBRARIES "${SDL2_LIB}")
  endif()
  if(SDL2_TTF_LIB)
    list(APPEND SDL_LIBRARIES "${SDL2_TTF_LIB}")
  endif()
endif()

if(APP_SOURCES)
  add_executable(snakes ${APP_SOURCES}
          src/model/PathFinder.cpp)
  target_include_directories(snakes
          PRIVATE
          "${CMAKE_CURRENT_SOURCE_DIR}/include"
          "${CMAKE_CURRENT_SOURCE_DIR}/src"
          "${PROTO_GEN_DIR}"
          ${SDL_INCLUDE_DIRS}
  )
  target_link_libraries(snakes
          PRIVATE
          snakes_proto
          ${SDL_LIBRARIES}
  )
endif()

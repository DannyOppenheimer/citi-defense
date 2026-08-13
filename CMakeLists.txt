cmake_minimum_required(VERSION 3.9)
project(CitiDefense)

add_application(CitiDefense
    src/main.c
    src/level1.c
    src/resources.r
)

set_target_properties(CitiDefense PROPERTIES COMPILE_OPTIONS -ffunction-sections)
if(CMAKE_SYSTEM_NAME MATCHES Retro68)
    set_target_properties(CitiDefense PROPERTIES LINK_FLAGS "-Wl,-gc-sections")
endif()
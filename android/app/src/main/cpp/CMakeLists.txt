cmake_minimum_required(VERSION 3.18)
project(callvars)
# The Call_Vars equation engine, bundled with the app.
set(ENG ${CMAKE_CURRENT_SOURCE_DIR}/engine)
add_library(callvars SHARED engine_jni.cpp ${ENG}/TriangleLayer.cpp ${ENG}/AIEquationEngine.cpp)
target_include_directories(callvars PRIVATE ${ENG})
target_link_libraries(callvars log)

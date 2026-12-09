cmake_minimum_required(VERSION 3.20)
project(EstusExpress VERSION 1.0.0 LANGUAGES CXX)

add_library(estus_express_core INTERFACE)
target_include_directories(estus_express_core INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_features(estus_express_core INTERFACE cxx_std_17)

enable_testing()
add_executable(estus_express_tests tests/gesture_tests.cpp)
target_link_libraries(estus_express_tests PRIVATE estus_express_core)
add_test(NAME gesture_tests COMMAND estus_express_tests)
add_executable(estus_selection_tests tests/selection_tests.cpp)
target_link_libraries(estus_selection_tests PRIVATE estus_express_core)
add_test(NAME selection_tests COMMAND estus_selection_tests)

# The mod itself: 64-bit Windows only.
if(WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 8)
  add_library(EstusExpress SHARED tools/estus_express.cpp)
  target_link_libraries(EstusExpress PRIVATE estus_express_core bcrypt)
endif()

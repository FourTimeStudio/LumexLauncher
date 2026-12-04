# CMake generated Testfile for 
# Source directory: C:/PROJECTS/C++/LumexLauncher
# Build directory: C:/PROJECTS/C++/LumexLauncher/build
# 
# This file includes the relevant testing commands required for 
# testing this directory and lists subdirectories to be tested as well.
if(CTEST_CONFIGURATION_TYPE MATCHES "^([Dd][Ee][Bb][Uu][Gg])$")
  add_test(core "C:/PROJECTS/C++/LumexLauncher/build/Debug/lum-tests.exe")
  set_tests_properties(core PROPERTIES  _CMAKE_TEST_BUILD_DEPENDS "C:/PROJECTS/C++/LumexLauncher/build/Debug/lum-tests.exe" _BACKTRACE_TRIPLES "C:/PROJECTS/C++/LumexLauncher/CMakeLists.txt;82;add_test;C:/PROJECTS/C++/LumexLauncher/CMakeLists.txt;0;")
elseif(CTEST_CONFIGURATION_TYPE MATCHES "^([Rr][Ee][Ll][Ee][Aa][Ss][Ee])$")
  add_test(core "C:/PROJECTS/C++/LumexLauncher/build/Release/lum-tests.exe")
  set_tests_properties(core PROPERTIES  _CMAKE_TEST_BUILD_DEPENDS "C:/PROJECTS/C++/LumexLauncher/build/Release/lum-tests.exe" _BACKTRACE_TRIPLES "C:/PROJECTS/C++/LumexLauncher/CMakeLists.txt;82;add_test;C:/PROJECTS/C++/LumexLauncher/CMakeLists.txt;0;")
elseif(CTEST_CONFIGURATION_TYPE MATCHES "^([Mm][Ii][Nn][Ss][Ii][Zz][Ee][Rr][Ee][Ll])$")
  add_test(core "C:/PROJECTS/C++/LumexLauncher/build/MinSizeRel/lum-tests.exe")
  set_tests_properties(core PROPERTIES  _CMAKE_TEST_BUILD_DEPENDS "C:/PROJECTS/C++/LumexLauncher/build/MinSizeRel/lum-tests.exe" _BACKTRACE_TRIPLES "C:/PROJECTS/C++/LumexLauncher/CMakeLists.txt;82;add_test;C:/PROJECTS/C++/LumexLauncher/CMakeLists.txt;0;")
elseif(CTEST_CONFIGURATION_TYPE MATCHES "^([Rr][Ee][Ll][Ww][Ii][Tt][Hh][Dd][Ee][Bb][Ii][Nn][Ff][Oo])$")
  add_test(core "C:/PROJECTS/C++/LumexLauncher/build/RelWithDebInfo/lum-tests.exe")
  set_tests_properties(core PROPERTIES  _CMAKE_TEST_BUILD_DEPENDS "C:/PROJECTS/C++/LumexLauncher/build/RelWithDebInfo/lum-tests.exe" _BACKTRACE_TRIPLES "C:/PROJECTS/C++/LumexLauncher/CMakeLists.txt;82;add_test;C:/PROJECTS/C++/LumexLauncher/CMakeLists.txt;0;")
else()
  add_test(core NOT_AVAILABLE)
endif()

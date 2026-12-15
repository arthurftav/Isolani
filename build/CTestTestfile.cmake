# CMake generated Testfile for 
# Source directory: I:/
# Build directory: I:/build
# 
# This file includes the relevant testing commands required for 
# testing this directory and lists subdirectories to be tested as well.
add_test("board" "I:/build/board_test.exe")
set_tests_properties("board" PROPERTIES  TIMEOUT "600" _BACKTRACE_TRIPLES "I:/CMakeLists.txt;76;add_test;I:/CMakeLists.txt;0;")
add_test("perft" "I:/build/perft_test.exe")
set_tests_properties("perft" PROPERTIES  TIMEOUT "600" _BACKTRACE_TRIPLES "I:/CMakeLists.txt;90;add_test;I:/CMakeLists.txt;0;")
add_test("perft_deep" "I:/build/perft_test.exe" "--deep")
set_tests_properties("perft_deep" PROPERTIES  LABELS "full" TIMEOUT "3600" _BACKTRACE_TRIPLES "I:/CMakeLists.txt;92;add_test;I:/CMakeLists.txt;0;")
add_test("zobrist" "I:/build/zobrist_test.exe")
set_tests_properties("zobrist" PROPERTIES  TIMEOUT "600" _BACKTRACE_TRIPLES "I:/CMakeLists.txt;99;add_test;I:/CMakeLists.txt;0;")
add_test("search" "I:/build/search_test.exe")
set_tests_properties("search" PROPERTIES  TIMEOUT "600" _BACKTRACE_TRIPLES "I:/CMakeLists.txt;106;add_test;I:/CMakeLists.txt;0;")
add_test("uci" "I:/build/uci_test.exe")
set_tests_properties("uci" PROPERTIES  TIMEOUT "600" _BACKTRACE_TRIPLES "I:/CMakeLists.txt;113;add_test;I:/CMakeLists.txt;0;")
add_test("book" "I:/build/book_test.exe")
set_tests_properties("book" PROPERTIES  TIMEOUT "600" _BACKTRACE_TRIPLES "I:/CMakeLists.txt;120;add_test;I:/CMakeLists.txt;0;")

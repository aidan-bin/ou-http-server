# ctest replays the committed corpus; CI fuzzes for real
add_executable(fuzz_request_buffer fuzz_request_buffer.cpp)
target_link_libraries(fuzz_request_buffer PRIVATE http_lib)
target_include_directories(fuzz_request_buffer PRIVATE ${PROJECT_SOURCE_DIR}/src ${PROJECT_SOURCE_DIR}/tests)
target_link_options(fuzz_request_buffer PRIVATE -fsanitize=fuzzer)
add_test(NAME fuzz_request_buffer COMMAND fuzz_request_buffer -runs=0 ${CMAKE_CURRENT_SOURCE_DIR}/corpus/request_buffer)

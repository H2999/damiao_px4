# Standalone, hardware-free regression tests for the decoder used by the driver.
cmake_minimum_required(VERSION 3.16)
project(icm45686_fifo_test LANGUAGES CXX)
enable_testing()
add_executable(icm45686_fifo_test ICM45686FifoTest.cpp)
set_target_properties(icm45686_fifo_test PROPERTIES CXX_STANDARD 14 CXX_STANDARD_REQUIRED YES CXX_EXTENSIONS NO)
target_compile_options(icm45686_fifo_test PRIVATE -Wall -Wextra -Werror -pedantic)
add_test(NAME icm45686_fifo COMMAND icm45686_fifo_test)

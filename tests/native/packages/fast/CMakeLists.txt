cmake_minimum_required(VERSION 3.21)
project(fast CXX)

find_package(Jazz REQUIRED)
jz_add_package(fast fast.cpp)

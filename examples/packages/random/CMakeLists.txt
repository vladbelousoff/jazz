cmake_minimum_required(VERSION 3.21)
project(random CXX)

find_package(Jazz REQUIRED)
jz_add_package(random random.cpp)

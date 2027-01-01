cmake_minimum_required(VERSION 3.21)
project(hello C)

find_package(Jazz REQUIRED)
jz_add_package(hello hello.c half.c)

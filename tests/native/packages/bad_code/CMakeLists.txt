cmake_minimum_required(VERSION 3.21)
project(bad_code C)

find_package(Jazz REQUIRED)
jz_add_package(bad_code bad_code.c)

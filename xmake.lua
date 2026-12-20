set_project("C4R")
set_languages("c++23")

target("c4rc")
    set_kind("binary")
    add_files("compiler/source/main.cpp")

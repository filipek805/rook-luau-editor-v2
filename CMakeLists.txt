cmake_minimum_required(VERSION 3.16)

project(Rook VERSION 0.2.0 LANGUAGES C)

include(GNUInstallDirs)
include(CTest)
find_package(PkgConfig REQUIRED)
pkg_check_modules(GTK REQUIRED IMPORTED_TARGET gtk+-3.0 gtksourceview-4)

set(ROOK_SOURCES
    src/main.c
    src/editor.c
    src/checker.c
)

add_executable(rook ${ROOK_SOURCES})
target_compile_features(rook PRIVATE c_std_11)
target_compile_options(rook PRIVATE
    $<$<C_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic>
)
target_compile_definitions(rook PRIVATE
    ROOK_INSTALL_DATA_DIR="${CMAKE_INSTALL_FULL_DATADIR}/rook"
    ROOK_SOURCE_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data"
)
target_link_libraries(rook PRIVATE PkgConfig::GTK)

install(TARGETS rook
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
install(FILES data/rook.css
    DESTINATION ${CMAKE_INSTALL_DATADIR}/rook
)
install(DIRECTORY data/language-specs
    DESTINATION ${CMAKE_INSTALL_DATADIR}/rook
)

if(BUILD_TESTING)
    add_executable(rook_checker_tests
        tests/checker_test.c
        src/checker.c
    )
    target_include_directories(rook_checker_tests PRIVATE src)
    target_compile_features(rook_checker_tests PRIVATE c_std_11)
    target_compile_options(rook_checker_tests PRIVATE
        $<$<C_COMPILER_ID:GNU,Clang>:-Wall;-Wextra;-Wpedantic>
    )
    add_test(NAME checker COMMAND rook_checker_tests)
endif()

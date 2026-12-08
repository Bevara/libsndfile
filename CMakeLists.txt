cmake_minimum_required(VERSION 3.7)
project(Filters)

include(filters.cmake)

add_definitions(-fpic)

SET(LIBSNDFILE_SRC
        ${CMAKE_CURRENT_SOURCE_DIR}/dec_sndfile.c
        ${CMAKE_CURRENT_SOURCE_DIR}/sndfile_stubs.c
)

SET(LIBSNDFILE_LIBS
        ${CMAKE_CURRENT_SOURCE_DIR}/lib/libsndfile.a
)

SET(LIBSNDFILE_INC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

add_filter(libsndfile
        "${LIBSNDFILE_SRC}"
        "${LIBSNDFILE_LIBS}"
        []
        ""
        "${LIBSNDFILE_INC}"
        ""
        "1")

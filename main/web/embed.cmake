# Writes OUT, a C file with the web page as an array: web_page and web_page_len (web.c). The firmware and the
# simulator include this file. A change of index.html runs CMake again.
set(DM_WEB_PAGE ${CMAKE_CURRENT_LIST_DIR}/index.html)
function(dm_embed_web_page out)
    file(READ ${DM_WEB_PAGE} hex HEX)
    string(LENGTH "${hex}" n)
    math(EXPR n "${n} / 2")
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
    file(WRITE ${out} "#include <stddef.h>\nconst char web_page[] = {${bytes}0};\nconst size_t web_page_len = ${n};\n")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${DM_WEB_PAGE})
endfunction()

add_library(harmosail_vterm STATIC
    src/encoding.c src/keyboard.c src/mouse.c src/parser.c src/pen.c
    src/screen.c src/state.c src/unicode.c src/vterm.c)
set_target_properties(harmosail_vterm PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
target_include_directories(harmosail_vterm PUBLIC include)

cmake_minimum_required(VERSION 3.28.3)

project(BrailleSnake VERSION 0.1.0 LANGUAGES C)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_library(BrailleSnake)
target_compile_options(BrailleSnake PRIVATE -Wall -Wextra -Wstrict-prototypes)
# The version printed by -h: set it in project() above, nowhere else
target_compile_definitions(BrailleSnake PUBLIC VERSION="${PROJECT_VERSION}")
target_link_libraries(BrailleSnake PRIVATE m)
target_sources(BrailleSnake
  PRIVATE
    src/main.c
    src/char-encoder.c
    src/double-buffer.c
    src/game.h
    src/game.c
    src/mode-tmux.c
    src/mode-tmux.h
    src/mode-tty.c
    src/mode-tty.h

  PUBLIC
    FILE_SET HEADERS
    BASE_DIRS
      include
    FILES
      include/braille-snake.h
)

add_executable(BrailleSnakeMain)
target_sources(BrailleSnakeMain PRIVATE src/main.c)
target_link_libraries(BrailleSnakeMain PRIVATE BrailleSnake)
set_target_properties(BrailleSnakeMain PROPERTIES
    OUTPUT_NAME braille-snake
)

install(TARGETS BrailleSnakeMain
        RUNTIME DESTINATION bin)

add_executable(TestCharList)
target_sources(TestCharList PRIVATE tests/char_list.c)
target_link_libraries(TestCharList PRIVATE BrailleSnake)

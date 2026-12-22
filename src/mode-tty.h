#pragma once

#include "game.h"

int run_tty_mode(Game *g);

// size of the terminal, or -1 if the output is not a terminal
int tty_size(int *cols, int *rows);

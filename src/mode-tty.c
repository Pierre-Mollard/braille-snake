#include "mode-tty.h"
#include "braille-snake.h"
#include "game.h"
#include <errno.h>
#include <signal.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/poll.h>
#include <termios.h>

struct snake_ctx g_snake_tty_ctx = {0};

char *txt_game_title = "BRAILLE SNAKE";
char *txt_game_over_simple = "[GAMEOVER]";
char *txt_win_simple = "[WIN]";
char *txt_quit_details = "press q/Q/x/X/ESC to quit";
char *txt_reset_details = "press r/R to restart";
char *txt_game_over_one_line = "[GAMEOVER] (q/r?)";
char *txt_win_one_line = "[WIN] (q/r?)";

// how long to wait for the rest of a key sequence after ESC
#define ESC_DELAY_MS 25

static struct termios g_old_termios;
static struct termios g_raw_termios;
static bool g_screen_taken = false;

static volatile sig_atomic_t g_suspend = 0; // Ctrl+Z
static volatile sig_atomic_t g_redraw = 0;  // back from a stop, or resized

static void handle_tty_signal(int signo) {
  if (signo == SIGTSTP)
    g_suspend = 1;
  else
    g_redraw = 1;
}

static void catch_tty_signal(int signo) {
  struct sigaction sa = {0};
  sa.sa_handler = handle_tty_signal;
  sigemptyset(&sa.sa_mask);
  if (sigaction(signo, &sa, NULL) == -1)
    perror("sigaction");
}

int tty_size(int *cols, int *rows) {
  struct winsize ws;
  if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == -1 || ws.ws_col == 0 ||
      ws.ws_row == 0)
    return -1;

  *cols = ws.ws_col;
  *rows = ws.ws_row;
  return 0;
}

// NOTE: called only once. After a stop, the settings of the terminal may not be
// the original ones anymore
static int prepare_raw_mode(void) {
  if (tcgetattr(STDIN_FILENO, &g_old_termios) == -1)
    return -1;

  g_raw_termios = g_old_termios;
  g_raw_termios.c_lflag &= ~(ICANON | ECHO);
  g_raw_termios.c_cc[VMIN] = 0;
  g_raw_termios.c_cc[VTIME] = 0;
  return 0;
}

// in the background, the terminal belongs to the shell
static bool owns_terminal(void) {
  return tcgetpgrp(STDIN_FILENO) == getpgrp();
}

static void tty_enter(void) {
  tcsetattr(STDIN_FILENO, TCSAFLUSH, &g_raw_termios);
  g_screen_taken = true;
  draw_first();
  draw_full(&g_snake_tty_ctx);
}

static void tty_leave(void) {
  if (!g_screen_taken)
    return;

  g_screen_taken = false;
  draw_last();
  if (owns_terminal())
    tcsetattr(STDIN_FILENO, TCSAFLUSH, &g_old_termios);
}

static void tty_suspend(void) {
  tty_leave();
  signal(SIGTSTP, SIG_DFL);
  raise(SIGTSTP); // stops here, until fg sends SIGCONT
  catch_tty_signal(SIGTSTP);
}

int tty_init(Game *g) {

  if (prepare_raw_mode() == -1) {
    fprintf(stderr, "braille-snake: the input must be a terminal\n");
    return -1;
  }

  // before touching the terminal, so that a failure leaves it as it was
  if (create_buffers(&g_snake_tty_ctx, g->total_height, g->total_width) == -1)
    return -1;

  atexit(tty_leave);

  catch_tty_signal(SIGTSTP);
  catch_tty_signal(SIGCONT);
  catch_tty_signal(SIGWINCH);

  tty_enter();
  return 0;
}

void tty_destroy(void) {

  tty_leave();

  free_buffers(&g_snake_tty_ctx);
}

Command tty_input(char input_char) {
  if (input_char == 'k' || input_char == 'K') {
    return CMD_UP;
  }
  if (input_char == 'j' || input_char == 'J') {
    return CMD_DOWN;
  }
  if (input_char == 'l' || input_char == 'L') {
    return CMD_RIGHT;
  }
  if (input_char == 'h' || input_char == 'H') {
    return CMD_LEFT;
  }
  if (input_char == 'r' || input_char == 'R') {
    return CMD_RESTART;
  }
  if (input_char == 'q' || input_char == 'Q') {
    return CMD_QUIT;
  }
  if (input_char == 'x' || input_char == 'X') {
    return CMD_QUIT;
  }
  return CMD_NONE;
}

void render_game_braille(const Game *g, int offset_x, int offset_y) {

  const Player *player = &g->player;
  int game_width = g->game_width;
  int game_height = g->game_height;

  for (int j = 0, cell_y = 0; j < game_height; j += 4, cell_y++) {
    for (int i = 0, cell_x = 0; i < game_width; i += 2, cell_x++) {
      bool in_grid[4][2] = {0};
      in_grid[0][0] = player->game_array[j * game_width + i];
      in_grid[0][1] = player->game_array[j * game_width + i + 1];
      in_grid[1][0] = player->game_array[(j + 1) * game_width + i];
      in_grid[1][1] = player->game_array[(j + 1) * game_width + (i + 1)];
      in_grid[2][0] = player->game_array[(j + 2) * game_width + i];
      in_grid[2][1] = player->game_array[(j + 2) * game_width + (i + 1)];
      in_grid[3][0] = player->game_array[(j + 3) * game_width + i];
      in_grid[3][1] = player->game_array[(j + 3) * game_width + (i + 1)];
      unsigned char utf8_braille[4];
      uint32_t hexa_braille = 0;
      int rc = encode_grid_to_braille(in_grid, utf8_braille, &hexa_braille);
      put_utf8(&g_snake_tty_ctx, rc == 0 ? hexa_braille : '!',
               cell_x + offset_x, cell_y + offset_y);
    }
  }
}

void draw_edges(const Game *g, int x, int y, int width, int height) {

  bool simple_mode = g->simple_mode;

  uint32_t hline = simple_mode ? '-' : 0x2550;
  uint32_t vline = simple_mode ? '|' : 0x2551;
  uint32_t top_left = simple_mode ? 'x' : 0x2554;
  uint32_t top_right = simple_mode ? 'x' : 0x2557;
  uint32_t bottom_left = simple_mode ? 'x' : 0x255A;
  uint32_t bottom_right = simple_mode ? 'x' : 0x255D;

  for (int i = x; i < x + width; i++) {
    put_utf8(&g_snake_tty_ctx, hline, i, y);
    put_utf8(&g_snake_tty_ctx, hline, i, height + y);
  }
  for (int i = y; i < y + height; i++) {
    put_utf8(&g_snake_tty_ctx, vline, x, i);
    put_utf8(&g_snake_tty_ctx, vline, x + width, i);
  }
  put_utf8(&g_snake_tty_ctx, top_left, x, y);
  put_utf8(&g_snake_tty_ctx, top_right, x + width, y);
  put_utf8(&g_snake_tty_ctx, bottom_left, x, y + height);
  put_utf8(&g_snake_tty_ctx, bottom_right, x + width, y + height);
}

void game_render_tty_running(const Game *g, long long time_frame,
                             double time_now, uint32_t utf8_symbol) {

  const Player *player = &g->player;

  int total_width = g->total_width;
  int total_height = g->total_height;

  char input_display_content[20];
  char output_display_content[40];
  char output_time_content[40];
  char output_score_content[40];

  clear_everything(&g_snake_tty_ctx);

  if (!g->one_line_mode) {
    int local_room_used = -2;
    put_str(&g_snake_tty_ctx, txt_game_title, strlen(txt_game_title),
            total_width / 2 - (strlen(txt_game_title) / 2), 0);

    snprintf(output_score_content, sizeof(output_score_content), "[score:%3d]",
             player->score);
    local_room_used += strlen(output_score_content);
    if (local_room_used < total_width)
      put_str(&g_snake_tty_ctx, output_score_content,
              strlen(output_score_content),
              total_width - strlen(output_score_content), 1);

    snprintf(output_display_content, sizeof(output_display_content), "[x%d]",
             player->multiplier);
    local_room_used += strlen(output_display_content);
    if (local_room_used < total_width)
      put_str(&g_snake_tty_ctx, output_display_content,
              strlen(output_display_content),
              total_width - (strlen(output_display_content) +
                             strlen(output_score_content)),
              1);

    snprintf(input_display_content, sizeof(input_display_content), "[input: ]");
    local_room_used += strlen(input_display_content);
    if (local_room_used < total_width) {
      put_str(&g_snake_tty_ctx, input_display_content,
              strlen(input_display_content), 0, 1);
      put_utf8(&g_snake_tty_ctx, utf8_symbol, 7, 1);
    }

    draw_edges(g, 0, 2, total_width - g->padding_width + 1,
               total_height - g->padding_height + 1);
    render_game_braille(g, 1, 3);

    local_room_used = -1;
    snprintf(output_display_content, sizeof(output_display_content),
             "[speed:x=%2d,y=%2d]", player->speed_x, player->speed_y);
    local_room_used += strlen(output_display_content);
    if (local_room_used < total_width) {
      put_str(&g_snake_tty_ctx, output_display_content,
              strlen(output_display_content), 0, total_height - 1);
    }
    if (g->god_mode) {
      local_room_used += strlen("[god_mode]");
      if (local_room_used < total_width)
        put_str(&g_snake_tty_ctx, "[god_mode]", strlen(output_display_content),
                strlen(output_display_content), total_height - 1);
    }
    snprintf(output_display_content, sizeof(output_display_content),
             "[time:%4.1f]", time_now);
    local_room_used += strlen(output_display_content);
    if (local_room_used < total_width)
      put_str(&g_snake_tty_ctx, output_display_content,
              strlen(output_display_content),
              total_width - strlen(output_display_content), total_height - 1);

    snprintf(output_time_content, sizeof(output_time_content),
             "[updates:%lldms]", time_frame);
    local_room_used += strlen(output_time_content);
    if (local_room_used < total_width)
      put_str(&g_snake_tty_ctx, output_time_content,
              strlen(output_time_content),
              total_width - strlen(output_display_content) -
                  strlen(output_time_content),
              total_height - 1);
  } else {
    if (!g->simple_mode) {
      snprintf(input_display_content, sizeof(input_display_content),
               "[input: ]");
      put_str(&g_snake_tty_ctx, input_display_content,
              strlen(input_display_content), 0, 0);
      put_utf8(&g_snake_tty_ctx, utf8_symbol, ONE_LINE_LEFT - 2, 0);
    }
    render_game_braille(g, g->simple_mode ? 0 : ONE_LINE_LEFT, 0);
    if (!g->simple_mode) {
      snprintf(output_score_content, sizeof(output_score_content),
               "[score:%3d]", player->score);
      put_str(&g_snake_tty_ctx, output_score_content,
              strlen(output_score_content),
              total_width - (int)strlen(output_score_content), 0);
    }
  }
  draw_diff(&g_snake_tty_ctx);
}

void game_render_tty_dead(const Game *g) {

  int total_width = g->total_width;
  int total_height = g->total_height;

  if (!g->one_line_mode) {
    if (total_width > (int)strlen(txt_quit_details)) {
      put_str(&g_snake_tty_ctx, txt_game_over_simple,
              strlen(txt_game_over_simple),
              total_width / 2 - (strlen(txt_game_over_simple) / 2),
              total_height / 2 - 1);
      put_str(&g_snake_tty_ctx, txt_quit_details, strlen(txt_quit_details),
              total_width / 2 - (strlen(txt_quit_details) / 2),
              total_height / 2);
      put_str(&g_snake_tty_ctx, txt_reset_details, strlen(txt_reset_details),
              total_width / 2 - (strlen(txt_reset_details) / 2),
              total_height / 2 + 4);
    } else {
      put_str(&g_snake_tty_ctx, txt_game_over_one_line,
              strlen(txt_game_over_one_line),
              total_width / 2 - (strlen(txt_game_over_one_line) / 2),
              total_height / 2 - 1);
    }
  } else {
    int offset = g->simple_mode ? 0 : ONE_LINE_LEFT;
    put_str(&g_snake_tty_ctx, txt_game_over_one_line,
            strlen(txt_game_over_one_line), offset, 0);
  }
  draw_diff(&g_snake_tty_ctx);
}

void game_render_tty_win(const Game *g) {

  int total_width = g->total_width;
  int total_height = g->total_height;

  if (!g->one_line_mode) {
    if (total_width > (int)strlen(txt_quit_details)) {
      put_str(&g_snake_tty_ctx, txt_win_simple, strlen(txt_win_simple),
              total_width / 2 - (strlen(txt_win_simple) / 2),
              total_height / 2 - 1);
      put_str(&g_snake_tty_ctx, txt_quit_details, strlen(txt_quit_details),
              total_width / 2 - (strlen(txt_quit_details) / 2),
              total_height / 2);
      put_str(&g_snake_tty_ctx, txt_reset_details, strlen(txt_reset_details),
              total_width / 2 - (strlen(txt_reset_details) / 2),
              total_height / 2 + 4);
    } else {
      put_str(&g_snake_tty_ctx, txt_win_one_line, strlen(txt_win_one_line),
              total_width / 2 - (strlen(txt_win_one_line) / 2),
              total_height / 2 - 1);
    }
  } else {
    int offset = g->simple_mode ? 0 : ONE_LINE_LEFT;
    put_str(&g_snake_tty_ctx, txt_win_one_line, strlen(txt_win_one_line),
            offset, 0);
  }
  draw_diff(&g_snake_tty_ctx);
}

// next byte of a key sequence, or -1 if nothing follows
static int read_sequence_byte(void) {
  struct pollfd pfd = {.fd = STDIN_FILENO, .events = POLLIN, .revents = 0};
  int ready;
  do {
    ready = poll(&pfd, 1, ESC_DELAY_MS);
  } while (ready == -1 && errno == EINTR); // a signal is not an Esc key

  unsigned char c;
  if (ready > 0 && read(STDIN_FILENO, &c, 1) == 1)
    return c;
  return -1;
}

// reads what follows an ESC byte. Arrows are ESC [ A or ESC O A, depending on
// the terminal
static Command read_escape(uint32_t *symbol) {
  int intro = read_sequence_byte();
  if (intro == -1)
    return CMD_QUIT; // nothing follows: it was the Esc key
  if (intro != '[' && intro != 'O')
    return CMD_NONE; // Alt + key

  int c = read_sequence_byte();
  // skips the parameters, as in ESC [ 1 ; 5 C
  while (intro == '[' && c != -1 && (c < 0x40 || c > 0x7E))
    c = read_sequence_byte();

  switch (c) {
  case 'A':
    *symbol = 0x2191;
    return CMD_UP;
  case 'B':
    *symbol = 0x2193;
    return CMD_DOWN;
  case 'C':
    *symbol = 0x2192;
    return CMD_RIGHT;
  case 'D':
    *symbol = 0x2190;
    return CMD_LEFT;
  default:
    return CMD_NONE;
  }
}

int run_tty_mode(Game *game) {

  uint32_t utf8_symbol = ' ';

  struct pollfd poll_fd[1];
  poll_fd[0].fd = STDIN_FILENO;
  poll_fd[0].events = POLLIN;
  poll_fd[0].revents = 0;

  long long time_frame = 100;
  long long first_tick = now_ms();
  long long next_tick = first_tick + time_frame;

  GameState game_state = GS_RUN;

  if (tty_init(game) == -1)
    return EXIT_FAILURE;
  game_render_tty_running(game, time_frame, 0.0, utf8_symbol);

  while (app_is_running()) {
    if (g_suspend) {
      g_suspend = 0;
      long long stopped_at = now_ms();
      tty_suspend();
      first_tick += now_ms() - stopped_at;
      g_redraw = 1;
      continue; // it may have been killed while it was stopped
    }
    if (g_redraw) {
      g_redraw = 0;
      tty_enter();
      if (next_tick < now_ms())
        next_tick = now_ms() + time_frame;
    }

    long long ms_left = next_tick - now_ms();
    if (ms_left < 0)
      ms_left = 0;
    if (game_state != GS_RUN)
      ms_left = IDLE_POLL_MS;

    int ret_poll = poll(poll_fd, 1, (int)ms_left);
    if (ret_poll == -1) {
      if (errno == EINTR)
        continue;
      perror("poll");
      break;
    }

    if (ret_poll > 0 && !(poll_fd[0].revents & POLLIN))
      break; // the terminal is gone: no key will ever come

    if (ret_poll > 0) {
      unsigned char c;
      Command command = CMD_NONE;

      ssize_t n = read(STDIN_FILENO, &c, 1);
      if (n == -1 && errno == EINTR)
        continue;
      if (n <= 0)
        break; // end of the input

      if (c == ESC_CHAR) {
        command = read_escape(&utf8_symbol);
      } else {
        // only what fits in one cell: no Enter, no Tab, no part of an é
        if (c >= 0x20 && c < 0x7F)
          utf8_symbol = c;
        command = tty_input((char)c);
      }

      if (game_state == GS_RUN) {
        if (command != CMD_NONE)
          game_handle_command(game, command);
      } else {
        if (command == CMD_RESTART) {
          game_reset(game);
          first_tick = now_ms();
          next_tick = first_tick + time_frame;
          game_state = GS_RUN;
          game_render_tty_running(game, time_frame, 0.0, utf8_symbol);
        } else if (command == CMD_QUIT) {
          break;
        }
      }

      if (game_state == GS_RUN && (command == CMD_QUIT)) {
        break;
      }
    }

    if (game_state == GS_RUN && now_ms() >= next_tick) {
      game_state = game_tick(game);

      if (game_state == GS_RUN) {
        time_frame = game_frame_ms(game);

        spawn_goal(game);
        double time_now = (now_ms() - first_tick) / 1000.0;
        game_render_tty_running(game, time_frame, time_now, utf8_symbol);
      } else if (game_state == GS_LOSE) {
        game_render_tty_dead(game);
      } else if (game_state == GS_WIN) {
        game_render_tty_win(game);
      }

      next_tick += time_frame;
      if (next_tick < now_ms()) // late: don't replay the missed moves
        next_tick = now_ms() + time_frame;
    }
  }

  tty_destroy();
  return EXIT_SUCCESS;
}

#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/poll.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "braille-snake.h"
#include "game.h"
#include "mode-tmux.h"
#include "mode-tty.h"

static volatile sig_atomic_t g_running = 1;

static void handle_stop(int signo) {
  (void)signo;
  g_running = 0;
}

static int install_signal_handlers(void) {
  const int signals[] = {SIGINT, SIGTERM, SIGHUP};
  struct sigaction sa = {0};
  sa.sa_handler = handle_stop;
  sigemptyset(&sa.sa_mask);

  for (size_t i = 0; i < sizeof(signals) / sizeof(signals[0]); i++) {
    if (sigaction(signals[i], &sa, NULL) == -1)
      return -1;
  }

  return 0;
}

int app_is_running(void) { return g_running; }

long long now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

void usage(const char *prog_name) {
  printf("Usage: %s [options]\n", prog_name);
  printf("\n");
  printf("Braille Snake terminal game.\n");
  printf("One food = 1 growth + score points \n");
  printf("Version: [%s]\n", VERSION);
  printf("\n");
  printf("Options:\n");
  printf("  -h            Show this help and exit\n");
  printf("  -c <value>    Number of columns (min: 10, or 22 with -o, or 2 "
         "with -o -s, max: 1000)\n");
  printf("  -l <value>    Number of lines (min: 6, max: 1000, unused with "
         "-o)\n");
  printf(
      "  -f <value>    Max food spawned at the same time (min: 1, max: 10)\n");
  printf("  -g            Enable god mode\n");
  printf("  -s            Draw dashed border with fewer elements\n");
  printf("  -o            One-line mode (forces line count to 1)\n");
  printf(
      "  -m <value>    Multiplier for score and growth (min: 1, max: 1000)\n");
  printf("  -t <cmd>      Enable tmux integration (run as server)\n");
  printf("  -a            Enable tmux advanced integration (conf tmux system "
         "cmd)\n");
  printf("  -k 1          Refresh tmux game after render only (if slow "
         "refresh)\n");
  printf(
      "  -k 2          Refresh tmux game after move only (if slow refresh)\n");
  printf("  -k 3          Refresh tmux game after render or move only (if slow "
         "refresh)\n");
  printf("\n");
  printf("Examples:\n");
  printf("  %s -c 40 -l 20\n", prog_name);
  printf("  %s -c 60 -l 1 -o\n", prog_name);
  printf("  %s -f 5 -g\n", prog_name);
  printf("\n");
  printf("Controls:\n");
  printf("  h j k l / arrows      Move left/down/up/right\n");
  printf("  q/Q                   Quit\n");
  printf("\n");
  printf("Tmux commands:\n");
  printf("  init                  Start server\n");
  printf("  render                Output scene\n");
  printf("  up                    Go up\n");
  printf("  down                  Go down\n");
  printf("  left                  Go left\n");
  printf("  right                 Go right\n");
  printf("  quit                  Quit game\n");
  printf("  restart               Restart game\n");
  printf("\n");
}

// quits with a message if the text is not a number from min to max
static int parse_number(const char *prog_name, int option, const char *text,
                        long min, long max) {
  char *end;
  errno = 0;
  long value = strtol(text, &end, 10);
  if (end == text || *end != '\0' || errno == ERANGE || value < min ||
      value > max) {
    fprintf(stderr, "%s: -%c needs a number from %ld to %ld, not '%s'\n",
            prog_name, option, min, max, text);
    exit(EXIT_FAILURE);
  }
  return (int)value;
}

int main(int argc, char *argv[]) {
  Game game = {0};

  bool user_tmux_mode = false;
  bool user_simple_mode = false;
  bool user_god_mode = false;
  bool user_one_line_mode = false;
  bool user_tmux_advanced = false;
  FastModeConf user_slow_update_mode = FS_MODE_NONE;
  int user_total_height = 30;
  int user_total_width = 80;
  bool width_given = false;
  bool height_given = false;
  int user_max_bonus = 3;
  int user_multiplier = 1;
  int user_padding_height = 5;
  int user_padding_width = 2;
  char tmux_command_buf[64] = {0};

  int opt;
  while ((opt = getopt(argc, argv, "hl:c:gsof:m:t:k:a")) != -1) {
    switch (opt) {
    case 'm':
      user_multiplier = parse_number(argv[0], opt, optarg, 1, 1000);
      break;
    case 'c':
      // the real minimum depends on the mode: game_init checks it
      user_total_width = parse_number(argv[0], opt, optarg, 1, 1000);
      width_given = true;
      break;
    case 'l':
      user_total_height = parse_number(argv[0], opt, optarg, 1, 1000);
      height_given = true;
      break;
    case 'f':
      user_max_bonus = parse_number(argv[0], opt, optarg, 1, 10);
      break;
    case 'g':
      user_god_mode = true;
      break;
    case 's':
      user_simple_mode = true;
      break;
    case 'o':
      user_one_line_mode = true;
      break;
    case 'k':
      switch (parse_number(argv[0], opt, optarg, 0, 3)) {
      case 0:
        user_slow_update_mode = FS_MODE_NONE;
        break;
      case 1:
        user_slow_update_mode = FS_MODE_RENDER;
        break;
      case 2:
        user_slow_update_mode = FS_MODE_MOVE;
        break;
      case 3:
        user_slow_update_mode = FS_MODE_MOVE_RENDER;
        break;
      }
      break;
    case 't':
      user_tmux_mode = true;
      strncpy(tmux_command_buf, optarg, sizeof(tmux_command_buf) - 1);
      tmux_command_buf[sizeof(tmux_command_buf) - 1] = '\0';

      // override user params in tmux mode
      user_one_line_mode = true;
      user_simple_mode = true;
      user_total_width = 6;
      user_max_bonus = 1;
      break;
    case 'a':
      user_tmux_advanced = true;
      break;
    case 'h':
      usage(argv[0]);
      return EXIT_SUCCESS;
    default: // '?', getopt has already printed the problem
      fprintf(stderr, "Try '%s -h'\n", argv[0]);
      return EXIT_FAILURE;
    }
  }

  if (optind < argc) {
    fprintf(stderr, "%s: unexpected argument '%s'\nTry '%s -h'\n", argv[0],
            argv[optind], argv[0]);
    return EXIT_FAILURE;
  }

  int cols, rows;
  if (!user_tmux_mode && tty_size(&cols, &rows) == 0) {
    // the default board shrinks to fit, but a chosen one has to fit
    if (!width_given && user_total_width > cols)
      user_total_width = cols;
    if (!height_given && user_total_height > rows)
      user_total_height = rows;

    int lines = user_one_line_mode ? 1 : user_total_height;
    if (user_total_width > cols || lines > rows) {
      fprintf(stderr,
              "%s: the game needs %d columns and %d line(s), but the terminal "
              "has %d and %d\n",
              argv[0], user_total_width, lines, cols, rows);
      return EXIT_FAILURE;
    }
  }

  game.padding_height = user_padding_height;
  game.padding_width = user_padding_width;
  game.total_height = user_total_height;
  game.total_width = user_total_width;
  game.god_mode = user_god_mode;
  game.simple_mode = user_simple_mode;
  game.one_line_mode = user_one_line_mode;
  game.max_concurrent_bonus = user_max_bonus;
  game.player.multiplier = user_multiplier;
  game.slow_update = user_slow_update_mode; // only for tmux mode
  game.tmux_advanced = user_tmux_advanced;  // only for tmux mode

  if (user_tmux_mode) {
    if (tmux_command_buf[0] == '\0') {
      fprintf(stderr, "tmux command empty\n");
      return EXIT_FAILURE;
    }

    tmux_command_type cmd_type = TMCD_ERROR;
    int rc = tmux_user_out_cmd(tmux_command_buf, &cmd_type);
    if (rc != EXIT_SUCCESS && cmd_type == TMCD_UNDEF) {
      printf("tmux_handle_command not found\n");
      return EXIT_FAILURE;
    }
    if (rc != EXIT_SUCCESS || cmd_type == TMCD_ERROR) {
      // print inside function used, printf("tmux_handle_command failed\n");
      return EXIT_FAILURE;
    }
    if (rc == EXIT_SUCCESS && cmd_type == TMCD_CLIENT)
      return EXIT_SUCCESS;
  }

  if (install_signal_handlers() == -1) {
    perror("sigaction");
    return EXIT_FAILURE;
  }

  if (game_init(&game, user_total_width, user_total_height) == -1)
    return EXIT_FAILURE;

  int rc = user_tmux_mode ? run_tmux_mode(&game) : run_tty_mode(&game);

  game_destroy(&game);
  return rc;
}

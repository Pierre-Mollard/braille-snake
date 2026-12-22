#include "mode-tmux.h"
#include "braille-snake.h"
#include "game.h"
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <unistd.h>

// a server with one thread must not wait for a silent client
#define CLIENT_TIMEOUT_MS 50

// Gives the path of a file in /tmp/braille-snake-UID, a folder that only this
// user can open. In /tmp itself, anyone could create the file first, for example
// as a link to a file of the user.
static int private_path(char *out, size_t size, const char *name) {
  char dir[64];
  snprintf(dir, sizeof(dir), "/tmp/braille-snake-%ld", (long)getuid());

  if (mkdir(dir, 0700) == -1 && errno != EEXIST) {
    perror(dir);
    return -1;
  }

  // lstat and not stat, which would follow a link
  struct stat st;
  if (lstat(dir, &st) == -1 || !S_ISDIR(st.st_mode) || st.st_uid != getuid() ||
      (st.st_mode & 077) != 0) {
    fprintf(stderr, "braille-snake: %s is not a private folder of yours\n",
            dir);
    return -1;
  }

  int len = snprintf(out, size, "%s/%s", dir, name);
  return len > 0 && (size_t)len < size ? 0 : -1;
}

static int server_address(struct sockaddr_un *addr) {
  memset(addr, 0, sizeof(*addr));
  addr->sun_family = AF_UNIX;
  return private_path(addr->sun_path, sizeof(addr->sun_path), "server.sock");
}

static int server_init(tmux_server *srv, Game *g) {
  char lock_path[128];
  if (private_path(lock_path, sizeof(lock_path), "server.lock") == -1 ||
      server_address(&srv->addr) == -1)
    return EXIT_FAILURE;

  // NOTE: CLOEXEC because system() starts other programs: one that outlives the
  // server would keep the lock
  srv->fd_lock =
      open(lock_path, O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
  if (srv->fd_lock == -1) {
    perror("open lock file");
    return EXIT_FAILURE;
  }

  if (flock(srv->fd_lock, LOCK_EX | LOCK_NB) == -1) {
    char pidbuf[32] = {0};
    lseek(srv->fd_lock, 0, SEEK_SET);
    ssize_t n = read(srv->fd_lock, pidbuf, sizeof(pidbuf) - 1);
    if (n > 0) {
      fprintf(stderr, "braille-snake: server already running (pid %s)\n",
              pidbuf);
    } else {
      fprintf(stderr, "braille-snake: server already running\n");
    }
    close(srv->fd_lock);
    return EXIT_FAILURE;
  }

  ftruncate(srv->fd_lock, 0);
  dprintf(srv->fd_lock, "%ld", (long)getpid());
  fsync(srv->fd_lock);

  srv->fd_sock = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (srv->fd_sock == -1) {
    perror("socket");
    close(srv->fd_lock);
    return EXIT_FAILURE;
  }

  srv->render_size = g->game_width / BRAILLE_RATIO_W;
  srv->render_buf = calloc(srv->render_size, sizeof(*srv->render_buf));
  srv->output_buf =
      calloc(srv->render_size * UTF8_RES + 1, sizeof(*srv->output_buf));
  if (!srv->render_buf || !srv->output_buf) {
    perror("server buffers");
    close(srv->fd_sock);
    close(srv->fd_lock);
    free(srv->render_buf);
    free(srv->output_buf);
    return EXIT_FAILURE;
  }

  unlink(srv->addr.sun_path);

  if (bind(srv->fd_sock, (struct sockaddr *)&srv->addr, sizeof(srv->addr)) ==
      -1) {
    perror("bind");
    close(srv->fd_sock);
    close(srv->fd_lock);
    free(srv->render_buf);
    free(srv->output_buf);
    return EXIT_FAILURE;
  }

  if (listen(srv->fd_sock, 8) == -1) {
    perror("listen");
    unlink(srv->addr.sun_path);
    close(srv->fd_sock);
    close(srv->fd_lock);
    free(srv->render_buf);
    free(srv->output_buf);
    return EXIT_FAILURE;
  }

  return EXIT_SUCCESS;
}

static int server_shutdown(tmux_server *srv) {
  unlink(srv->addr.sun_path);
  close(srv->fd_sock);
  close(srv->fd_lock);
  free(srv->render_buf);
  free(srv->output_buf);
  return EXIT_SUCCESS;
}

// sends a command, and copies the answer to stdout if there is one to wait for
static int send_command(const char *content, bool has_answer) {
  struct sockaddr_un addr;
  if (server_address(&addr) == -1)
    return EXIT_FAILURE;

  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  if (fd == -1) {
    perror("socket");
    return EXIT_FAILURE;
  }

  if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == -1) {
    perror("connect");
    close(fd);
    return EXIT_FAILURE;
  }

  if (send(fd, content, strlen(content), MSG_NOSIGNAL) == -1) {
    perror("send");
    close(fd);
    return EXIT_FAILURE;
  }
  shutdown(fd, SHUT_WR); // tells the server that the command is complete

  ssize_t n = 0;
  if (has_answer) {
    char buffer[1024];
    while ((n = read(fd, buffer, sizeof(buffer))) > 0)
      fwrite(buffer, 1, (size_t)n, stdout);
    if (n == -1)
      perror("read");
  }

  close(fd);
  return n == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}

void render_game_braille_tmux(const Game *g, tmux_server *srv) {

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
      size_t pos = (size_t)(cell_y)*srv->render_size + (size_t)(cell_x);
      srv->render_buf[pos] = hexa_braille;
      if (rc != 0)
        srv->render_buf[pos] = '!';
    }
  }
}

// NOTE: this could be optimized by separating 'render' (render_utf8_tmux) and
// 'process' (render_game_braille_tmux)
// returns the number of bytes written, without the final '\0'
size_t render_utf8_tmux(tmux_server *srv) {
  char *cursor = srv->output_buf;
  for (size_t i = 0; i < srv->render_size; i++) {

    uint32_t hex = srv->render_buf[i];
    char utf8[4];
    size_t symbol_len = utf8_encode(hex, utf8);
    for (size_t i = 0; i < symbol_len; i++) {
      *cursor++ = utf8[i];
    }
  }
  *cursor = '\0'; // tmux_advanced uses it as a string
  return (size_t)(cursor - srv->output_buf);
}

// Reads one command, up to a newline or to the end of what the client sends. A
// stream has no message boundaries: a command can arrive in several pieces.
static int read_command(int client_fd, char *buffer, size_t size) {
  long long deadline = now_ms() + CLIENT_TIMEOUT_MS;
  size_t used = 0;

  while (used < size - 1 && memchr(buffer, '\n', used) == NULL) {
    struct pollfd pfd = {.fd = client_fd, .events = POLLIN, .revents = 0};
    long long ms_left = deadline - now_ms();
    if (poll(&pfd, 1, ms_left > 0 ? (int)ms_left : 0) <= 0)
      return -1; // silent for too long, or a signal

    ssize_t n = read(client_fd, buffer + used, size - 1 - used);
    if (n == -1)
      return -1;
    if (n == 0)
      break;
    used += (size_t)n;
  }

  buffer[used] = '\0';
  buffer[strcspn(buffer, "\n")] = '\0';
  return 0;
}

static bool send_answer(int client_fd, const char *text, size_t size) {
  // NOTE: MSG_NOSIGNAL because writing to a client that has left sends SIGPIPE,
  // which would kill the server
  if (send(client_fd, text, size, MSG_NOSIGNAL) == -1) {
    perror("send");
    return false;
  }
  return true;
}

Command server_handle_ready_client(tmux_server *srv, Game *game,
                                   GameState state, bool *rendered) {

  *rendered = false;

  int client_fd = accept(srv->fd_sock, NULL, NULL);
  if (client_fd == -1) {
    perror("accept");
    return CMD_NONE;
  }

  char buffer[512];
  if (read_command(client_fd, buffer, sizeof(buffer)) == -1) {
    close(client_fd);
    return CMD_NONE;
  }
  printf("read: %s\n", buffer);

  Command command = CMD_NONE;
  if (strcmp(buffer, "render") == 0) {
    if (state == GS_RUN) {
      render_game_braille_tmux(game, srv);
      size_t len = render_utf8_tmux(srv);
      *rendered = send_answer(client_fd, srv->output_buf, len);
    } else {
      const char *text = state == GS_WIN ? "WIN" : "GAMEOVER";
      send_answer(client_fd, text, strlen(text));
    }
  } else if (strcmp(buffer, "up") == 0) {
    command = CMD_UP;
  } else if (strcmp(buffer, "down") == 0) {
    command = CMD_DOWN;
  } else if (strcmp(buffer, "right") == 0) {
    command = CMD_RIGHT;
  } else if (strcmp(buffer, "left") == 0) {
    command = CMD_LEFT;
  } else if (strcmp(buffer, "restart") == 0) {
    command = CMD_RESTART;
  } else if (strcmp(buffer, "quit") == 0) {
    command = CMD_QUIT;
  }

  close(client_fd);
  return command;
}

int tmux_user_out_cmd(const char *input, tmux_command_type *cmd_type) {
  if (strcmp(input, "init") == 0) {
    *cmd_type = TMCD_SERVER;
    return EXIT_SUCCESS;
  } else if (strcmp(input, "render") == 0) {
    *cmd_type = TMCD_CLIENT;
    return send_command(input, true);
  } else if (strcmp(input, "up") == 0) {
    *cmd_type = TMCD_CLIENT;
    return send_command(input, false);
  } else if (strcmp(input, "down") == 0) {
    *cmd_type = TMCD_CLIENT;
    return send_command(input, false);
  } else if (strcmp(input, "right") == 0) {
    *cmd_type = TMCD_CLIENT;
    return send_command(input, false);
  } else if (strcmp(input, "left") == 0) {
    *cmd_type = TMCD_CLIENT;
    return send_command(input, false);
  } else if (strcmp(input, "restart") == 0) {
    *cmd_type = TMCD_CLIENT;
    return send_command(input, false);
  } else if (strcmp(input, "quit") == 0) {
    *cmd_type = TMCD_CLIENT;
    return send_command(input, false);
  }

  *cmd_type = TMCD_UNDEF;
  return EXIT_FAILURE;
}

bool is_movement_cmd(Command cmd) {
  switch (cmd) {
  case CMD_UP:
  case CMD_DOWN:
  case CMD_LEFT:
  case CMD_RIGHT:
    return true;
  default:
    return false;
  }
}

int run_tmux_mode(Game *g) {
  tmux_server srv;
  if (server_init(&srv, g) != 0)
    return EXIT_FAILURE;

  long long time_frame = 100;
  long long first_tick = now_ms();
  long long next_tick = first_tick + time_frame;
  GameState state = GS_RUN;
  Command command = CMD_NONE;

  bool is_slow_mode = g->slow_update != FS_MODE_NONE;
  bool is_slow_mode_render = (g->slow_update == FS_MODE_RENDER) ||
                             (g->slow_update == FS_MODE_MOVE_RENDER);
  bool is_slow_mode_move = (g->slow_update == FS_MODE_MOVE) ||
                           (g->slow_update == FS_MODE_MOVE_RENDER);

  printf("running server mode\n");
  while (app_is_running()) {
    command = CMD_NONE;
    int poll_timeout;

    if (is_slow_mode || state != GS_RUN) {
      poll_timeout = IDLE_POLL_MS;
    } else {
      long long ms_left = next_tick - now_ms();
      poll_timeout = (int)(ms_left < 0 ? 0 : ms_left);
    }

    struct pollfd pfd = {.fd = srv.fd_sock, .events = POLLIN, .revents = 0};

    int ret = poll(&pfd, 1, poll_timeout);
    if (ret == -1) {
      if (errno == EINTR)
        continue;
      break;
    }

    bool served_rendering = false;
    if (ret > 0 && (pfd.revents & POLLIN)) {
      command = server_handle_ready_client(&srv, g, state, &served_rendering);

      if (state == GS_RUN) {
        if (command != CMD_NONE)
          game_handle_command(g, command);
      } else {
        if (command == CMD_RESTART) {
          printf("reset after end\n");
          game_reset(g);
          first_tick = now_ms();
          next_tick = first_tick + time_frame;
          state = GS_RUN;
        } else if (command == CMD_QUIT) {
          printf("quit after end\n");
          break;
        }
      }

      if (state == GS_RUN && (command == CMD_QUIT)) {
        printf("quit during game\n");
        break;
      }
      if (state == GS_RUN && (command == CMD_RESTART)) {
        printf("restart during game\n");
        game_reset(g);
        first_tick = now_ms();
        next_tick = first_tick + time_frame;
        state = GS_RUN;
      }
    }

    bool should_tick;
    if (is_slow_mode) {
      should_tick = (state == GS_RUN) &&
                    ((is_movement_cmd(command) && is_slow_mode_move) ||
                     (served_rendering && is_slow_mode_render));
    } else {
      should_tick = (state == GS_RUN) && (now_ms() >= next_tick);
    }

    if (should_tick) {
      state = game_tick(g);

      time_frame = game_frame_ms(g);

      spawn_goal(g);

      if (g->tmux_advanced) {
        char cmd[4096]; // up to 1000 columns of 3 bytes

        if (state == GS_RUN) {
          render_game_braille_tmux(g, &srv);
          render_utf8_tmux(&srv);
          snprintf(cmd, sizeof(cmd), "tmux set-option -g @snake_render '%s'",
                   srv.output_buf);
        } else if (state == GS_LOSE) {

          snprintf(cmd, sizeof(cmd),
                   "tmux set-option -g @snake_render '! GAMEOVER !'");
        } else if (state == GS_WIN) {
          snprintf(cmd, sizeof(cmd),
                   "tmux set-option -g @snake_render '  ! WIN !   '");
        }
        printf(">> %s\n", cmd);
        system(cmd);
      }

      next_tick += time_frame;
      if (next_tick < now_ms()) // late: don't replay the missed moves
        next_tick = now_ms() + time_frame;
    }
  }

  server_shutdown(&srv);
  return EXIT_SUCCESS;
}

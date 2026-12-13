#include "sdk.h"

enum {LANES = 5, CELL = 62, TOP = 86, FLOOR = 302, PLAYER_Y = 268};
enum {READY, PLAYING, GAME_OVER};

static UiScene scene;
static struct {
  int state, lane, obstacle[2], y;
  u32 score, best, random;
} game;

static u32 random_lane(void) {
  game.random = game.random * 1664525u + 1013904223u;
  return (game.random >> 16) % LANES;
}
static void wave(void) {
  game.y = TOP - 18;
  game.obstacle[0] = (int)random_lane();
  game.obstacle[1] = (game.obstacle[0] + 1 + (int)(random_lane() % 4)) % LANES;
}
static void start(void) {
  game.state = PLAYING;
  game.lane = 2;
  game.score = 0;
  wave();
  game.obstacle[0] = 2;
  game.obstacle[1] = 4;
}
static int center(int lane) { return 36 + CELL / 2 + CELL * lane; }

static void step(void) {
  int speed = 3 + (int)(game.score < 20 ? game.score : 20) / 4;
  game.y += speed;
  if ((game.lane == game.obstacle[0] || game.lane == game.obstacle[1]) &&
      game.y < PLAYER_Y + 18 && game.y + 18 > PLAYER_Y) {
    game.state = GAME_OVER;
  } else if (game.y >= FLOOR) {
    game.score++;
    if (game.score > game.best)
      game.best = game.score;
    wave();
  }
}

static int draw(int window) {
  char score[12], best[12];
  number(game.score, score);
  number(game.best, best);
  ui_begin(&scene);
  ui_fill(&scene, 1, 30, 380, 294, 0x15242b);
  ui_mono(&scene, 36, 48, "SCORE", 0xa8c2c6);
  ui_mono(&scene, 86, 48, score, 0xe8f0ef);
  ui_mono(&scene, 254, 48, "BEST", 0xa8c2c6);
  ui_mono(&scene, 300, 48, best, 0xe8f0ef);
  for (int lane = 0; lane < LANES; lane++)
    ui_fill(&scene, 36 + lane * CELL, TOP, CELL - 2, FLOOR - TOP,
            lane == game.lane ? 0x223d44 : 0x1b3038);
  if (game.state != READY) {
    int top = game.y < TOP ? TOP : game.y;
    int bottom = game.y + 18 > FLOOR ? FLOOR : game.y + 18;
    for (int i = 0; i < 2 && bottom > top; i++) {
      int x = center(game.obstacle[i]);
      ui_fill(&scene, x - 17, top, 34, bottom - top, 0xf09a63);
    }
  }
  int x = center(game.lane);
  u32 ship = game.state == GAME_OVER ? 0xf09a63 : 0x72dfcb;
  ui_fill(&scene, x - 5, PLAYER_Y, 10, 6, ship);
  ui_fill(&scene, x - 12, PLAYER_Y + 6, 24, 10, ship);
  ui_fill(&scene, x - 12, PLAYER_Y + 16, 6, 2, ship);
  ui_fill(&scene, x + 6, PLAYER_Y + 16, 6, 2, ship);
  if (game.state != PLAYING) {
    ui_fill(&scene, 81, 142, 220, 70, 0x101b21);
    ui_mono(&scene, 135, 155, game.state == READY ? "DODGE LANE" : "RUN OVER",
            0xe8f0ef);
    ui_mono(&scene, 110, 180, game.state == READY ? "SPACE to start" : "SPACE to retry",
            0x72dfcb);
  }
  ui_mono(&scene, 60, 307, "Left / Right    Space    Esc", 0xa8c2c6);
  return Scene(window, &scene);
}

int main(void) {
  int window = Window("Dodge Lane", 382, 326);
  if (window < 0)
    return 1;
  game.lane = 2;
  game.random = (u32)api(SYS_TICKS, 0, 0, 0);
  if (draw(window) < 0)
    return 1;
  for (;;) {
    UiEvent event;
    while (Event(&event) == S_OK) {
      if (event.type == MSG_CLOSE || (event.type == MSG_KEY && event.key == 27))
        return 0;
      if (game.state == PLAYING && event.type == MSG_KEY) {
        if (event.key == 0x14b && game.lane > 0)
          game.lane--;
        if (event.key == 0x14d && game.lane + 1 < LANES)
          game.lane++;
      } else if (game.state != PLAYING &&
                 (event.type == MSG_KEY || event.type == MSG_TEXT) && event.key == ' ') {
        start();
      }
    }
    if (game.state == PLAYING) {
      step();
      if (draw(window) < 0)
        return 1;
    }
    Yield(3);
  }
}

/* User Shell welcome lettering, emitted as plain text. */
#ifndef SINO_USER_BANNER_H
#define SINO_USER_BANNER_H
#ifdef __cplusplus
extern "C" {
#endif
#define BANNER_ROWS 6
static const char *const banner[BANNER_ROWS][2] = {
  {"  _____   _____          ", "  _____   _    _   ______   _        _      "},
  {" / ____| |_   _|         ", " / ____| | |  | | |  ____| | |      | |     "},
  {"| (___     | |     _____ ", "| (___   | |__| | | |__    | |      | |     "},
  {" \\___ \\    | |    |_____|", " \\___ \\  |  __  | |  __|   | |      | |     "},
  {" ____) |  _| |_          ", " ____) | | |  | | | |____  | |____  | |____ "},
  {"|_____/  |_____|         ", "|_____/  |_|  |_| |______| |______| |______|"}
};
#ifdef __cplusplus
}
#endif
#endif

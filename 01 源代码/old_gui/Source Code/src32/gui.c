#include "locale.h"
#include "klog.h"
#include "rtc.h"
/* Native Platinum desktop and cooperative built-in applications. */
#include "graphics.h"
#include "pixel_update.h"
#include "vfs.h"
#include "storage.h"
#include "settings.h"
#include "process.h"
#include "lib/kstring.h"
#include "mm/page.h"
#include "panic.h"
#include "theme.h"
#define EDIT_CAP 16384
#define NW 8
#define DIALOG_X ((GUI_WIDTH - 474) / 2)
#define DIALOG_Y ((GUI_HEIGHT - 238) / 2)
enum { FILES = 1, EDIT, TERM = 6, SYSTEM, USERAPP = 9 };
typedef struct {
  int used, app, x, y, w, h, minimized, dirty, folder, selected, first, node,
      modified;
  int caret, anchor, scroll, hscroll, len, zoomed, ox, oy, ow, oh;
  char title[64], path[VFS_PATH], text[EDIT_CAP + 1];
  i32 value, acc;
  int op, entry, decimal, digits, error;
  u32 node_generation;
} Window;
u32 gui_key_epoch, gui_mouse_epoch, gui_window_renders;
int gui_pointer_x = 512, gui_pointer_y = 384;
Window windows[NW];
u32 gui_window_stride = sizeof(Window);
int gui_active, gui_focus = -1;
static u32 user_owner[NW], user_guard[NW];
static UiCanvas* user_scene[NW];
static struct {
  u32* data;
  u32 width, height, pages;
  Rect pending;
} user_pixels[NW];
typedef struct {
  int x, y, w, h, node;
  u32 generation, flags;
} DropRegion;
typedef struct {
  u32 count;
  DropRegion zone[DROP_ZONES];
} DropMap;
static DropMap* user_drop[NW];
static u32 file_clip_generation, press_generation;
static int user_files_dirty;
static int order[NW], count, desk_selected = -1, desk_nodes[32], desk_count;
static int menu = -1, menu_row = -1, drag = -1, resize = -1, dx, dy,
           old_buttons;
static int modal, owner = -1, action, dialog_selected, dialog_len, closing;
static char dialog[128], message[128], dialog_title[64],
    clipboard[EDIT_CAP + 1];
static int cliplen;
static Rect damage;
static int damaged, desktop_dirty = 1;
static char undo_text[NW][EDIT_CAP + 1];
static int undo_len[NW], undo_caret[NW], undo_valid[NW];
static int selecting = -1;
static char file_clipboard[VFS_PATH];
static int file_cut;
static int context_open, context_x, context_y, context_row = -1,
                                               context_node = -1;
static int press_node = -999, press_owner = -1, press_x, press_y, press_double,
           dnd, dnd_x, dnd_y, dnd_target = -1;
static int desk_x[VFS_NODES], desk_y[VFS_NODES];
static u32 desk_generation[VFS_NODES];
static int ime_on, ime_len, ime_page;
static char ime_text[32];
static int last_node = -999;
static u32 last_click;
static char clock_text[9];
static u32 desktop_terminal_pid;
static const TextKey appnames[] = {
    [0] = GUI_LABEL_DESKTOP,       [FILES] = GUI_LABEL_FILES,
    [EDIT] = GUI_LABEL_TEXTEDIT,
    [TERM] = GUI_LABEL_TERMINAL,
    [SYSTEM] = GUI_LABEL_SETTINGS,
    [USERAPP] = GUI_LABEL_USER_APPLICATION};
static const TextKey menus[] = {GUI_LABEL_SINO,   GUI_LABEL_FILE,
                                GUI_LABEL_EDIT,   GUI_LABEL_DISPLAY,
                                GUI_LABEL_WINDOW, GUI_LABEL_TOOLS};
static int menux[] = {10, 167, 213, 260, 311, 387};
static int min(int a, int b) {
  return a < b ? a : b;
}
static int max(int a, int b) {
  return a > b ? a : b;
}
static int inside(int x, int y, int a, int b, int w, int h) {
  return x >= a && y >= b && x < a + w && y < b + h;
}
static void copy(char* d, const char* s) {
  while ((*d++ = *s++)) {
  }
}
static int suffix(const char* s, const char* end) {
  u32 a = strlen(s), b = strlen(end);
  return a >= b && streq(s + a - b, end);
}

static Rect bounds(Window* w) {
  return (Rect){w->x, w->y, w->w + 5, w->h + 5};
}
static void invalidate(Rect r) {
  if (r.w <= 0 || r.h <= 0)
    return;
  if (!damaged) {
    damage = r;
    damaged = 1;
  } else {
    int x = min(damage.x, r.x), y = min(damage.y, r.y);
    damage.w = max(damage.x + damage.w, r.x + r.w) - x;
    damage.h = max(damage.y + damage.h, r.y + r.h) - y;
    damage.x = x;
    damage.y = y;
  }
}
static void changed(int i) {
  if (i >= 0 && windows[i].used) {
    windows[i].dirty = 1;
    user_pixels[i].pending = (Rect){0};
    invalidate(bounds(&windows[i]));
  }
}
static const char* node_label(int);
static void all_changed(void) {
  for (int i = 0; i < NW; i++)
    if (windows[i].used && windows[i].app == USERAPP &&
        (user_guard[i] & WINDOW_DESKTOP_COMMANDS))
      process_message(user_owner[i],
                      (UiEvent){MSG_FILES_CHANGED, (u32)i, 0, 0, 0});
  for (int i = 0; i < NW; i++) {
    Window* w = &windows[i];
    if (w->used && w->node >= 0 && w->app == EDIT) {
      if (!nodes[w->node].used ||
          vfs_generation[w->node] != w->node_generation) {
        w->node = -1;
        w->path[0] = 0;
        w->modified = 1;
      } else {
        vfs_path(w->node, w->path);
        copy(w->title, nodes[w->node].name);
      }
    }
  }
  desktop_dirty = 1;
  for (int i = 0; i < NW; i++)
    if (windows[i].used)
      changed(i);
  invalidate((Rect){0, 0, GUI_WIDTH, GUI_HEIGHT});
}
static const char* vfs_message(void) {
  static char text[128];
  if (vfs_error_key == VFS_ERROR_NODE_LIMIT) {
    if (locale_format(text, sizeof(text), vfs_error_key, "", VFS_NODES) < 0)
      return locale_text(VFS_ERROR_UNKNOWN_ERROR);
    return text;
  }
  return locale_text(vfs_error_key);
}
static void notice(const char* s) {
  copy(message, s);
  modal = 2;
  copy(dialog_title, "SINO Desktop");
  invalidate((Rect){DIALOG_X, DIALOG_Y, 474, 224});
}
static void button(int x, int y, int w, const char* s) {
  g_box(x, y, w, 26, 0x545860, THEME_BG);
  g_bevel(x + 1, y + 1, w - 2, 24, 0);
  g_text(3, x + (w - g_width(3, s)) / 2, y + 2, s, THEME_INK);
}
static int path_join(int folder, const char* name, char* out) {
  vfs_path(folder, out);
  u32 n = strlen(out);
  if (n + (n > 1) + strlen(name) >= VFS_PATH)
    return 0;
  if (n > 1)
    out[n++] = '/';
  copy(out + n, name);
  return 1;
}
static int read_clock(void) {
  TimeOfDay t;
  char next[9];
  if (rtc_time(&t))
    copy(next, "--:--:--");
  else {
    next[0] = '0' + t.hour / 10;
    next[1] = '0' + t.hour % 10;
    next[2] = ':';
    next[3] = '0' + t.minute / 10;
    next[4] = '0' + t.minute % 10;
    next[5] = ':';
    next[6] = '0' + t.second / 10;
    next[7] = '0' + t.second % 10;
    next[8] = 0;
  }
  if (streq(next, clock_text))
    return 0;
  copy(clock_text, next);
  return 1;
}
static void icon(int x, int y, int kind, int small) {
  int s = small ? 20 : 36;
  u32 body = kind == 1   ? THEME_FOLDER_BODY
             : kind == 2 ? 0xe8e9ec
             : kind == 3 ? 0xc5c9ce
             : kind == 4 ? 0xd1d4d9
                         : 0xf9f8f3;
  if (kind == 1) {
    g_box(x, y + 4, s, s * 2 / 3, THEME_FOLDER_BORDER, body);
    g_box(x + 2, y, s / 2, 7, THEME_FOLDER_BORDER, body);
    g_line(x + 1, y + 7, x + s - 2, y + 7, THEME_FOLDER_DIVIDER);
  } else if (kind == 3) {
    g_box(x, y, s, s * 3 / 4, 0x4d535b, body);
    g_line(x + 2, y + 2, x + s - 3, y + 2, 0xffffff);
    g_fill(x + 4, y + s / 2, s - 8, 3, 0x787f88);
    g_fill(x + s - 7, y + s / 2, 2, 2, 0x71a16e);
  } else if (kind == 4) {
    g_box(x + 4, y + 4, s - 8, s - 7, 0x616771, body);
    g_fill(x + 1, y + 1, s - 2, 3, 0xe9eaed);
    for (int j = 9; j < s - 5; j += 5)
      g_line(x + 9, y + j, x + s - 10, y + j, 0x8b929c);
  } else {
    g_box(x + 4, y, s - 8, s, 0x626773, body);
    g_line(x + 7, y + 4, x + s - 8, y + 4, 0xffffff);
    if (kind == 2) {
      g_box(x + 8, y + 8, s - 16, s - 16, THEME_BLUE, 0xa4b8d8);
      g_line(x + 10, y + s - 11, x + s - 11, y + 11, 0xffffff);
    } else
      for (int j = 9; j < s - 3; j += 5)
        g_line(x + 9, y + j, x + s - 10, y + j, 0x9ca7b5);
  }
}
static int node_kind(int n) {
  if (nodes[n].dir)
    return 1;
  if (suffix(nodes[n].name, ".app"))
    return 2;
  return 0;
}
static void desktop_icon(int x, int y, int kind, const char* name,
                         int selected) {
  char label[40];
  copy(label, name);
  if (g_width(0, label) > 106) {
    int n = (int)strlen(label);
    while (n > 0) {
      n = utf_prev(label, n);
      label[n] = 0;
      if (g_width(0, label) < 90)
        break;
    }
    copy(label + n, "...");
  }
  name = label;
  icon(x + 30, y, kind, 0);
  int wid = min(114, g_width(0, name) + 10);
  if (selected)
    g_round(x + 48 - wid / 2, y + 42, wid, 23, 3, THEME_BLUE);
  g_center(x - 10, y + 43, 116, name, selected ? 0xffffff : 0xf6f8fa);
}
static void desktop_draw(void) {
  g_target(DESKTOP_CACHE, GUI_WIDTH, GUI_HEIGHT);
  for (int y = 0; y < GUI_HEIGHT; y++)
    g_fill(0, y, GUI_WIDTH, 1, THEME_DESKTOP_BASE + (u32)(y / 64) * 0x010101);
  for (int y = 35; y < GUI_HEIGHT; y += 4)
    for (int x = (y & 4) ? 0 : 2; x < GUI_WIDTH; x += 4)
      g_fill(x, y, 1, 1, THEME_DESKTOP_DOT);
  g_text(1, 35, GUI_HEIGHT - 76, "SINO", THEME_DESKTOP_WATERMARK);
  g_text(0, 37, GUI_HEIGHT - 42, locale_text(GUI_LABEL_PLATINUM_DESKTOP_0_10),
         THEME_DESKTOP_VERSION);
  desktop_icon(GUI_WIDTH - 124, 57, 3, locale_text(GUI_LABEL_COMPUTER),
               desk_selected == -2);
  desktop_icon(GUI_WIDTH - 124, 159, 3, locale_text(GUI_LABEL_STARTUP_DISK),
               desk_selected == -3);
  desktop_icon(GUI_WIDTH - 124, 261, 2, locale_text(GUI_LABEL_APPLICATIONS),
               desk_selected == -4);
  desktop_icon(GUI_WIDTH - 124, GUI_HEIGHT - 111, 4,
               locale_text(GUI_LABEL_TRASH), desk_selected == -5);
  desk_count = 0;
  int d = vfs_lookup("/home/user/Desktop");
  for (int i = 1; i < VFS_NODES && desk_count < 32; i++)
    if (nodes[i].used && nodes[i].parent == d) {
      int k = desk_count;
      desk_nodes[desk_count++] = i;
      if (desk_generation[i] != vfs_generation[i]) {
        desk_x[i] = 24 + (k / 6) * 122;
        desk_y[i] = 57 + (k % 6) * 98;
        desk_generation[i] = vfs_generation[i];
      }
      desktop_icon(desk_x[i], desk_y[i], node_kind(i), node_label(i),
                   desk_selected == i);
    }
  desktop_dirty = 0;
}
static void ime_reset(void);
static void focus(int id) {
  int previous = gui_focus;
  if (previous != id && ime_len)
    ime_reset();
  for (int p = 0; p < count; p++)
    if (order[p] == id) {
      for (int j = p; j < count - 1; j++)
        order[j] = order[j + 1];
      order[count - 1] = id;
      break;
    }
  gui_focus = id;
  windows[id].minimized = 0;
  changed(previous);
  changed(id);
  invalidate((Rect){0, 0, GUI_WIDTH, 31});
}

static int new_window(int app, const char* title, int width, int height) {
  if (app != EDIT && app != SYSTEM && app != USERAPP)
    return -1;
  int id;
  for (id = 0; id < NW; id++)
    if (!windows[id].used)
      break;
  if (id == NW) {
    notice(locale_text(GUI_LABEL_EIGHT_WINDOWS_ARE_OPEN_CLOSE_ONE_FIRST));
    return -1;
  }
  Window* w = &windows[id];
  memset(w, 0, sizeof(*w));
  w->used = 1;
  w->app = app;
  w->x = 62 + (id % 5) * 34;
  w->y = 70 + (id % 5) * 30;
  w->w = min(width, GUI_WIDTH - 16);
  w->h = min(height, GUI_HEIGHT - 48);
  w->x = max(8, min(w->x, GUI_WIDTH - w->w - 8));
  w->y = max(32, min(w->y, GUI_HEIGHT - w->h - 8));
  w->node = -1;
  w->selected = -1;
  w->folder = vfs_lookup("/home/user/Desktop");
  w->anchor = -1;
  undo_valid[id] = 0;
  w->entry = 1;
  copy(w->title, title);
  order[count++] = id;
  focus(id);
  return id;
}
static void open_node(int);
static void folder_open(int n) {
  if (n < 0 || !nodes[n].used || !nodes[n].dir)
    return;
  char path[VFS_PATH];
  vfs_path(n, path);
  if (count >= NW || process_launch_args("/boot/files.snx", CAP_HOME, path) < 0)
    notice(locale_text(GUI_STATUS_FILES_LAUNCH_FAILED));
}
static int app_from_name(const char* s) {
  const char* names[] = {"Files.app",  "TextEdit.app", "",
                         "",           "",             "Terminal.app",
                         "System.app"};
  for (u32 i = 0; i < sizeof(names) / sizeof(names[0]); i++)
    if (names[i][0] && streq(s, names[i]))
      return i + 1;
  return 0;
}
static const char* node_label(int n) {
  const char* paths[] = {"/home/user",
                         "/home/user/Desktop",
                         "/home/user/Documents",
                         "/Applications",
                         "/boot",
                         "/home/user/Trash"};
  const char* labels[] = {
      locale_text(GUI_LABEL_HOME),         locale_text(GUI_LABEL_DESKTOP),
      locale_text(GUI_LABEL_DOCUMENTS),    locale_text(GUI_LABEL_APPLICATIONS),
      locale_text(GUI_LABEL_STARTUP_DISK), locale_text(GUI_LABEL_TRASH)};
  if (n == 0)
    return locale_text(GUI_LABEL_COMPUTER);
  for (int i = 0; i < 6; i++)
    if (n == vfs_lookup(paths[i]))
      return labels[i];
  int app = app_from_name(nodes[n].name);
  if (app)
    return locale_text(appnames[app]);
  if (suffix(nodes[n].name, ".lnk")) {
    static char label[64];
    char contents[200];
    int bytes = vfs_read(n, (u8*)contents, 199);
    if (bytes > 0) {
      contents[bytes] = 0;
      for (int i = 0; i < bytes; i++)
        if (contents[i] == 10) {
          u32 j = 0;
          while (contents[++i] && j < 63 && contents[i] != 10 &&
                 contents[i] != 13)
            label[j++] = contents[i];
          label[j] = 0;
          if (j)
            return label;
          break;
        }
    }
    copy(label, nodes[n].name);
    label[strlen(label) - 4] = 0;
    return label;
  }
  return nodes[n].name;
}

static int launch(int app) {
  if (app == TERM) {
    if (desktop_terminal_pid && process_alive(desktop_terminal_pid)) {
      for (int i = 0; i < NW; i++)
        if (windows[i].used && windows[i].app == USERAPP &&
            user_owner[i] == desktop_terminal_pid) {
          focus(i);
          return i;
        }
      return -1;
    }
    int pid = count < NW ? process_launch_args("/boot/term.snx", 0, "/write") : -1;
    if (pid < 0)
      notice(locale_text(GUI_LABEL_CANNOT_START_SHELL));
    else
      desktop_terminal_pid = (u32)pid;
    return -1;
  }
  if (app == SYSTEM)
    settings_open();
  if (app == FILES) {
    folder_open(vfs_lookup("/home/user"));
    return gui_focus;
  }
  if (app == SYSTEM)
    for (int i = 0; i < NW; i++)
      if (windows[i].used && windows[i].app == app) {
        focus(i);
        return i;
      }
  int width = app == SYSTEM ? 740 : 660,
      height = app == SYSTEM ? 550 : 460;
  int id = new_window(app, locale_text(appnames[app]), width, height);
  if (id < 0)
    return -1;
  Window* w = &windows[id];
  if (app == EDIT)
    copy(w->title, locale_text(GUI_LABEL_UNTITLED));
  return id;
}
static int launch_native(int n) {
  if (suffix(nodes[n].name, ".lnk")) {
    char link[200];
    int bytes = vfs_read(n, (u8*)link, 199);
    if (bytes > 0) {
      link[bytes] = 0;
      for (int i = 0; link[i]; i++)
        if (link[i] == 10 || link[i] == 13) {
          link[i] = 0;
          break;
        }
      char path[VFS_PATH];
      if (link[0] != '/' || vfs_canonical(link, path) < 0 || !suffix(path, ".snx"))
        return S_INVALID;
      return process_launch(path, CAP_HOME);
    }
    return S_INVALID;
  }
  char path[VFS_PATH];
  vfs_path(n, path);
  return process_launch(path, CAP_HOME);
}
static int is_native(int n) {
  return !nodes[n].dir && (suffix(nodes[n].name, ".lnk") || suffix(nodes[n].name, ".snx"));
}
static void open_node(int n) {
  if (n < 0 || !nodes[n].used)
    return;
  if (is_native(n)) {
    if (launch_native(n) < 0)
      notice(locale_text(GUI_LABEL_CANNOT_START_USER_APPLICATION));
    return;
  }
  if (nodes[n].dir) {
    folder_open(n);
    return;
  }
  int app = app_from_name(nodes[n].name);
  if (app) {
    launch(app);
    return;
  }
  if (nodes[n].size > EDIT_CAP) {
    notice(locale_text(GUI_LABEL_TEXTEDIT_SUPPORTS_FILES_UP_TO_16_KB));
    return;
  }
  int id = launch(EDIT);
  if (id < 0)
    return;
  Window* w = &windows[id];
  w->node = n;
  w->node_generation = vfs_generation[n];
  vfs_path(n, w->path);
  copy(w->title, nodes[n].name);
  w->len = vfs_read(n, (u8*)w->text, EDIT_CAP);
  if (w->len < 0) {
    w->len = 0;
    notice(vfs_message());
  }
  w->text[w->len] = 0;

  changed(id);
}
static void prompt(int what, int id, const char* title, const char* initial) {
  modal = 1;
  action = what;
  owner = id;
  copy(dialog_title, title);
  copy(dialog, initial);
  dialog_len = (int)strlen(dialog);
  dialog_selected = 1;
  message[0] = 0;
  invalidate((Rect){DIALOG_X, DIALOG_Y, 474, 224});
}
static int current_folder(void) {
  return vfs_lookup("/home/user/Desktop");
}
static void free_user_pixels(int id) {
  if (user_pixels[id].data) {
    page_free_run(user_pixels[id].data, user_pixels[id].pages);
    memset(&user_pixels[id], 0, sizeof(user_pixels[id]));
  }
}
static void close_now(int id) {
  if (id < 0)
    return;
  Window* w = &windows[id];
  user_guard[id] = 0;
  if (press_owner == id) {
    press_node = -999;
    dnd = 0;
  }
  if (user_owner[id]) {
    u32 pid = user_owner[id];
    user_owner[id] = 0;
    process_kill(pid, 0);
  }
  if (user_drop[id]) {
    page_free(user_drop[id]);
    user_drop[id] = 0;
  }
  if (user_scene[id]) {
    page_free_run(user_scene[id], (sizeof(UiCanvas) + 4095) / 4096);
    user_scene[id] = 0;
  }
  free_user_pixels(id);
  invalidate(bounds(w));
  for (int p = 0; p < count; p++)
    if (order[p] == id) {
      for (int j = p; j < count - 1; j++)
        order[j] = order[j + 1];
      count--;
      break;
    }
  w->used = 0;
  gui_focus = -1;
  for (int p = count - 1; p >= 0; p--)
    if (!windows[order[p]].minimized) {
      gui_focus = order[p];
      changed(gui_focus);
      break;
    }
  invalidate((Rect){0, 0, GUI_WIDTH, 31});
}
static void close_window(int id) {
  if (id >= 0 && windows[id].app == USERAPP && user_owner[id] &&
      (user_guard[id] & 1)) {
    process_message(user_owner[id], (UiEvent){MSG_CLOSE, (u32)id, 0, 0, 0});
    return;
  }
  if (id >= 0 && windows[id].app == SYSTEM && settings_pending)
    settings_cancel();
  if (id >= 0 && windows[id].modified) {
    modal = 3;
    owner = id;
    copy(dialog_title, locale_text(GUI_LABEL_SAVE_CHANGES_BEFORE_CLOSING));
    copy(message, windows[id].title);
    invalidate((Rect){DIALOG_X, DIALOG_Y, 474, 224});
  } else
    close_now(id);
}

static int save_window(int id) {
  Window* w = &windows[id];
  if (w->node < 0 || !nodes[w->node].used ||
      vfs_generation[w->node] != w->node_generation ||
      nodes[w->node].readonly) {
    prompt(4, id, locale_text(GUI_LABEL_SAVE_AS_FULL_PATH),
           w->path[0] ? w->path : "/home/user/Desktop/Untitled.txt");
    return 0;
  }
  int ok = vfs_write(w->node, (u8*)w->text, (u32)w->len, 0);
  if (ok < 0) {
    notice(vfs_message());
    return 0;
  }
  if (storage_ready && !storage_sync()) {
    notice(locale_text(storage_error_key));
    return 0;
  }
  w->modified = 0;
  all_changed();
  return 1;
}
static void trash_node(int n) {
  if (n < 0)
    return;
  char p[VFS_PATH];
  vfs_path(n, p);
  int trash = vfs_lookup("/home/user/Trash");
  int result = nodes[n].parent == trash ? vfs_remove(p, nodes[n].dir)
                                        : vfs_move(p, "/home/user/Trash");
  if (result < 0)
    notice(vfs_message());
  else {
    desk_selected = -1;
    all_changed();
  }
}
static void command(int cmd) {
  int id = gui_focus;
  Window* w = id >= 0 ? &windows[id] : 0;
  char p[VFS_PATH];
  if (w && w->app == USERAPP && (user_guard[id] & WINDOW_DESKTOP_COMMANDS) &&
      cmd != 7 && cmd != 12 && cmd != 13) {
    process_message(user_owner[id], (UiEvent){MSG_COMMAND, (u32)id, 0, 0, cmd});
    return;
  }
  switch (cmd) {
    case 1:
      launch(EDIT);
      break;
    case 2:
      prompt(1, id, locale_text(GUI_LABEL_NEW_FOLDER),
             locale_text(GUI_LABEL_NEW_FOLDER));
      break;
    case 3:
      prompt(2, id, locale_text(GUI_LABEL_NEW_TEXT_FILE),
             locale_text(GUI_LABEL_UNTITLED_TXT));
      break;
    case 4:
      if (w && w->app == EDIT)
        save_window(id);
      break;
    case 5:
      if (w && w->app == EDIT)
        prompt(4, id, locale_text(GUI_LABEL_SAVE_AS_FULL_PATH),
               w->path[0] ? w->path : "/home/user/Desktop/Untitled.txt");
      break;
    case 6:
      if (desk_selected >= 0)
        open_node(desk_selected);
      else
        prompt(5, id, locale_text(GUI_LABEL_OPEN_FULL_PATH), "/home/user/");
      break;
    case 7:
      close_window(id);
      break;
    case 8: {
      int n = desk_selected;
      if (n >= 0)
        prompt(3, id, locale_text(GUI_LABEL_RENAME), nodes[n].name);
      break;
    }
    case 9:
      trash_node(desk_selected);
      break;
    case 10:
      folder_open(vfs_lookup("/home/user"));
      break;
    case 11:
      folder_open(vfs_lookup("/Applications"));
      break;
    case 12:
      all_changed();
      break;
    case 13:
      if (!storage_sync())
        notice(locale_text(storage_error_key));
      else
        notice(
            locale_text(GUI_LABEL_HOME_FILES_HAVE_BEEN_SAVED_TO_THE_DATA_DISK));
      break;
    case 14: {
      int n = desk_selected;
      if (n >= 0) {
        vfs_path(n, p);
        prompt(6, id, locale_text(GUI_LABEL_MOVE_TO_FULL_PATH), p);
      }
      break;
    }
    case 15:
      prompt(5, id, locale_text(GUI_LABEL_OPEN_FULL_PATH), "/home/user/");
      break;
  }
}
static int valid_name(const char* s) {
  if (!*s || strlen(s) > 31 || streq(s, ".") || streq(s, ".."))
    return 0;
  while (*s) {
    if (*s == '/' || *s == '\\')
      return 0;
    s++;
  }
  return 1;
}
static void accept_dialog(void) {
  if (!dialog[0])
    return;
  int what = action, id = owner, dir = current_folder(), result = -1;
  char p[VFS_PATH], source[VFS_PATH];
  if (what == 1 || what == 2) {
    if (!valid_name(dialog)) {
      copy(
          message,
          locale_text(
              GUI_LABEL_USE_UP_TO_31_ASCII_LETTERS_OR_10_CHINESE_CHARACTERS_NO_SLASHES));
      return;
    }
    if (!path_join(dir, dialog, p)) {
      copy(message,
           locale_text(GUI_LABEL_THE_PATH_IS_TOO_LONG_USE_A_SHORTER_NAME));
      return;
    }
    if (vfs_lookup(p) >= 0) {
      copy(message,
           locale_text(GUI_LABEL_A_FILE_OR_FOLDER_ALREADY_HAS_THAT_NAME));
      return;
    }
    result = vfs_create(p, what == 1, 0);
  } else if (what == 3 || what == 6) {
    int n = desk_selected;
    if (n < 0)
      return;
    vfs_path(n, source);
    if (what == 3) {
      if (!valid_name(dialog)) {
        copy(
            message,
            locale_text(
                GUI_LABEL_USE_UP_TO_31_ASCII_LETTERS_OR_10_CHINESE_CHARACTERS_NO_SLASHES));
        return;
      }
      if (!path_join(nodes[n].parent, dialog, p)) {
        copy(message,
             locale_text(GUI_LABEL_THE_PATH_IS_TOO_LONG_USE_A_SHORTER_NAME));
        return;
      }
    } else
      copy(p, dialog);
    result = vfs_move(source, p);
  } else if (what == 4) {
    Window* w = &windows[id];
    int old = w->node;
    result = vfs_lookup(dialog);
    if (result >= 0 && result != old) {
      copy(message,
           locale_text(GUI_LABEL_THIS_FILE_ALREADY_EXISTS_CHOOSE_ANOTHER_NAME));
      return;
    }
    if (result < 0)
      result = vfs_create(dialog, 0, 0);
    if (result >= 0) {
      w->node = result;
      w->node_generation = vfs_generation[result];
      vfs_path(result, w->path);
      copy(w->title, nodes[result].name);
      modal = 0;
      if (!save_window(id))
        return;
      if (closing) {
        closing = 0;
        close_now(id);
      }
      all_changed();
      return;
    }
  } else if (what == 5) {
    result = vfs_lookup(dialog);
    if (result >= 0) {
      modal = 0;
      open_node(result);
      invalidate((Rect){DIALOG_X, DIALOG_Y, 474, 224});
      return;
    }
  }
  if (result < 0) {
    copy(message, vfs_message());
    return;
  }
  modal = 0;
  invalidate((Rect){DIALOG_X, DIALOG_Y, 474, 224});
  all_changed();
  if (what == 2)
    open_node(result);
}
static void edit_position(Window* w, int pos, int* line, int* col) {
  *line = 0;
  *col = 0;
  int i = 0;
  while (i < pos) {
    u32 c = utf_next(w->text, &i);
    if (c == '\n') {
      (*line)++;
      *col = 0;
    } else
      (*col)++;
  }
}
static int edit_index(Window* w, int line, int col) {
  int i = 0, row = 0;
  while (i < w->len && row < line)
    if (utf_next(w->text, &i) == '\n')
      row++;
  while (i < w->len && w->text[i] != '\n' && col-- > 0)
    utf_next(w->text, &i);
  return i;
}
static int edit_hit(Window* w, int line, int pixel) {
  int i = edit_index(w, line, 0), x = 0;
  while (i < w->len && w->text[i] != '\n') {
    int next = i;
    int a = g_advance(0, utf_next(w->text, &next));
    if (pixel < x + a / 2)
      break;
    x += a;
    i = next;
  }
  return i;
}
static void edit_reveal(Window* w) {
  int l, c, x = 0;
  edit_position(w, w->caret, &l, &c);
  int height = (w->h - 115) / 18, width = w->w - 48;
  if (l < w->scroll)
    w->scroll = l;
  if (l >= w->scroll + height)
    w->scroll = l - height + 1;
  for (int i = edit_index(w, l, 0); i < w->caret;)
    x += g_advance(0, utf_next(w->text, &i));
  if (x < w->hscroll)
    w->hscroll = x;
  if (x >= w->hscroll + width)
    w->hscroll = x - width + 1;
}
static void edit_draw(Window* w) {
  g_fill(2, 30, w->w - 4, 37, 0xe4e5e8);
  button(12, 35, 65, locale_text(GUI_LABEL_SAVE));
  button(87, 35, 80, locale_text(GUI_LABEL_SAVE_AS));
  g_text(0, 181, 39,
         w->modified ? locale_text(GUI_LABEL_EDITED)
                     : locale_text(GUI_LABEL_UTF_8_TEXT_CTRL_SPACE_PINYIN),
         0x737984);
  g_fill(12, 77, w->w - 25, w->h - 111, 0xfffefa);
  g_clip((Rect){18, 79, w->w - 40, w->h - 115});
  int pos = edit_index(w, w->scroll, 0), row = 0, x = 20 - w->hscroll,
      lo = w->anchor < 0 ? w->caret : min(w->caret, w->anchor),
      hi = w->anchor < 0 ? w->caret : max(w->caret, w->anchor);
  for (int i = pos; i <= w->len && row < (w->h - 115) / 18;) {
    int next = i;
    u32 c = i < w->len ? utf_next(w->text, &next) : 0;
    int y = 78 + row * 18, a = i < w->len ? g_advance(0, c) : 4;
    if (i >= lo && i < hi)
      g_fill(x, y + 2, a, 18, 0xc6d9f2);
    if (i == w->caret && gui_focus == (int)(w - windows))
      g_fill(x, y + 4, 1, 14, THEME_BLUE);
    if (i == w->len)
      break;
    if (c == '\n') {
      row++;
      x = 20 - w->hscroll;
    } else {
      g_glyph(0, x, y, c, THEME_INK);
      x += a;
    }
    i = next;
  }
  g_clip((Rect){0, 0, w->w, w->h});
  g_fill(2, w->h - 27, w->w - 4, 25, THEME_BG);
  char b[12];
  int l, c;
  edit_position(w, w->caret, &l, &c);
  g_text(0, 12, w->h - 25, locale_text(GUI_LABEL_LN), 0x646a74);
  number((u32)l + 1, b);
  g_text(0, 34, w->h - 25, b, THEME_INK);
  g_text(0, 78, w->h - 25, locale_text(GUI_LABEL_COL), 0x646a74);
  number((u32)c + 1, b);
  g_text(0, 109, w->h - 25, b, THEME_INK);
  g_cliptext(167, w->h - 25, w->w - 200,
             w->path[0] ? w->path : locale_text(GUI_LABEL_UNSAVED_DOCUMENT),
             0x646a74);
}
static void delete_selection(Window* w) {
  if (w->anchor >= 0 && w->anchor != w->caret) {
    int lo = min(w->anchor, w->caret), hi = max(w->anchor, w->caret);
    for (int i = lo; i <= w->len - (hi - lo); i++)
      w->text[i] = w->text[i + hi - lo];
    w->len -= hi - lo;
    w->caret = lo;
    w->modified = 1;
  }
  w->anchor = -1;
}
static void insert(Window* w, const char* s, int n) {
  delete_selection(w);
  if (n > EDIT_CAP - w->len) {
    notice(locale_text(GUI_LABEL_THIS_DOCUMENT_HAS_REACHED_THE_16_KB_LIMIT));
    return;
  }
  for (int i = w->len; i >= w->caret; i--)
    w->text[i + n] = w->text[i];
  memcpy(w->text + w->caret, s, (u32)n);
  w->len += n;
  w->caret += n;
  w->modified = 1;
}
static void edit_key(Window* w, int key) {
  int id = -1;
  for (int j = 0; j < NW; j++)
    if (w == &windows[j])
      id = j;
  if (id >= 0 && key == 26) {
    if (undo_valid[id]) {
      static char temp[EDIT_CAP + 1];
      int n = w->len, cursor = w->caret;
      memcpy(temp, w->text, (u32)n + 1);
      memcpy(w->text, undo_text[id], (u32)undo_len[id] + 1);
      w->len = undo_len[id];
      w->caret = undo_caret[id];
      memcpy(undo_text[id], temp, (u32)n + 1);
      undo_len[id] = n;
      undo_caret[id] = cursor;
      w->anchor = -1;
      w->modified = 1;
      edit_reveal(w);
    }
    return;
  }
  if (id >= 0 && (key == 8 || key == 0x153 || key == 13 || key == 9 ||
                  key == 24 || key == 22 || (key >= 32 && key < 127))) {
    memcpy(undo_text[id], w->text, (u32)w->len + 1);
    undo_len[id] = w->len;
    undo_caret[id] = w->caret;
    undo_valid[id] = 1;
  }
  int l, c;
  edit_position(w, w->caret, &l, &c);
  if (key == 1) {
    w->anchor = 0;
    w->caret = w->len;
  } else if (key == 3 || key == 24) {
    if (w->anchor >= 0) {
      int lo = min(w->anchor, w->caret);
      cliplen = max(w->anchor, w->caret) - lo;
      memcpy(clipboard, w->text + lo, (u32)cliplen);
      clipboard[cliplen] = 0;
      if (key == 24)
        delete_selection(w);
    }
  } else if (key == 22)
    insert(w, clipboard, cliplen);
  else if (key == 0x14b) {
    w->anchor = -1;
    if (w->caret)
      w->caret = utf_prev(w->text, w->caret);
  } else if (key == 0x14d) {
    w->anchor = -1;
    if (w->caret < w->len)
      utf_next(w->text, &w->caret);
  } else if (key == 0x148 || key == 0x150) {
    w->anchor = -1;
    w->caret = edit_index(w, max(0, l + (key == 0x148 ? -1 : 1)), c);
  } else if (key == 0x147) {
    w->anchor = -1;
    w->caret = edit_index(w, l, 0);
  } else if (key == 0x14f) {
    w->anchor = -1;
    w->caret = edit_index(w, l, EDIT_CAP);
  } else if (key == 0x149 || key == 0x151) {
    w->anchor = -1;
    w->caret = edit_index(w, max(0, l + (key == 0x149 ? -15 : 15)), c);
  } else if (key == 8 || key == 0x153) {
    if (w->anchor >= 0 && w->anchor != w->caret)
      delete_selection(w);
    else if (key == 8 && w->caret) {
      w->anchor = utf_prev(w->text, w->caret);
      delete_selection(w);
    } else if (key == 0x153 && w->caret < w->len) {
      w->anchor = w->caret;
      utf_next(w->text, &w->anchor);
      delete_selection(w);
    }
  } else if (key == 13 || key == 9 || (key >= 32 && key < 127)) {
    char ch = key == 13 ? '\n' : (char)key;
    if (key == 9)
      insert(w, "    ", 4);
    else
      insert(w, &ch, 1);
  }
  edit_reveal(w);
}
static void edit_command(int key) {
  int id = gui_focus;
  Window* w = id >= 0 ? &windows[id] : 0;
  if (w && w->app == USERAPP && (user_guard[id] & WINDOW_DESKTOP_COMMANDS)) {
    process_message(user_owner[id], (UiEvent){MSG_KEY, (u32)id, 0, 0, key});
    return;
  }
  if (w && w->app == EDIT) {
    edit_key(w, key);
    changed(id);
    return;
  }
  int selected = desk_selected;
  if ((key == 3 || key == 24) && selected >= 0) {
    vfs_path(selected, file_clipboard);
    file_cut = key == 24;
    file_clip_generation = vfs_generation[selected];
    return;
  }
  if (key != 22 || !file_clipboard[0])
    return;
  int source = vfs_lookup(file_clipboard);
  if (source < 0 || vfs_generation[source] != file_clip_generation) {
    notice(locale_text(GUI_LABEL_THE_COPIED_FILE_NO_LONGER_EXISTS));
    return;
  }
  char dest[VFS_PATH], name[VFS_NAME];
  copy(name, nodes[source].name);
  int folder = current_folder();
  if (!file_cut && vfs_child(folder, name) >= 0) {
    copy(name, "Copy of ");
    u32 n = 0;
    while (nodes[source].name[n] && n < 22) {
      name[8 + n] = nodes[source].name[n];
      n++;
    }
    while (n && ((u8)nodes[source].name[n] & 0xc0) == 0x80)
      n--;
    name[8 + n] = 0;
    for (int j = 2; vfs_child(folder, name) >= 0 && j < 65; j++) {
      char b[12];
      number((u32)j, b);
      copy(name, "Copy ");
      copy(name + 5, b);
      u32 k = strlen(name);
      name[k++] = ' ';
      n = 0;
      while (nodes[source].name[n] && k < 31)
        name[k++] = nodes[source].name[n++];
      while (n && ((u8)nodes[source].name[n] & 0xc0) == 0x80) {
        n--;
        k--;
      }
      name[k] = 0;
    }
  }
  if (!path_join(folder, name, dest)) {
    notice(locale_text(GUI_LABEL_THE_DESTINATION_PATH_IS_TOO_LONG));
    return;
  }
  int result = file_cut ? vfs_move(file_clipboard, dest)
                        : vfs_copy(file_clipboard, dest, (u8*)0xf00000);
  if (result < 0)
    notice(vfs_message());
  else {
    if (file_cut)
      file_clipboard[0] = 0;
    all_changed();
  }
}

static void user_draw(int id) {
  UiCanvas* scene = user_scene[id];
  Window* w = &windows[id];
  g_clip((Rect){1, 30, w->w - 2, w->h - 31});
  if (user_pixels[id].data) {
    g_blit_scaled(user_pixels[id].data, (int)user_pixels[id].width,
                  (int)user_pixels[id].height, (Rect){1, 30, w->w - 2, w->h - 31});
  } else if (scene)
    for (u32 i = 0; i < scene->count; i++) {
      UiCommand* c = &scene->commands[i];
      if (c->kind == UI_FILL)
        g_fill(c->x, c->y, c->w, c->h, c->color);
      else if (c->kind == UI_TEXT) {
        if (c->w)
          g_clip((Rect){max(1, c->x), max(30, c->y),
                        max(0, min(c->w, w->w - 1 - c->x)),
                        max(0, min(24, w->h - 1 - c->y))});
        g_text(c->h <= 3 ? c->h : 0, c->x, c->y, c->text, c->color);
        g_clip((Rect){1, 30, w->w - 2, w->h - 31});
      } else if (c->kind == UI_CELL_TEXT) {
        int offset = 0, x = c->x;
        while (c->text[offset]) {
          u32 cp = utf_next(c->text, &offset);
          g_glyph(2, x, c->y, cp, c->color);
          x += cp >= 128 ? 21 : 7;
        }
      } else if (c->kind == UI_BUTTON)
        button(c->x, c->y, c->w, c->text);
      else if (c->kind == UI_LINE)
        g_line(c->x, c->y, c->x + c->w, c->y + c->h, c->color);
      else if (c->kind == UI_ELLIPSE)
        g_ellipse(c->x, c->y, c->w, c->h, c->color);
      else if (c->kind == UI_PANEL) {
        g_box(c->x, c->y, c->w, c->h, 0x808080, c->color & 0xffffffu);
        g_bevel(c->x + 1, c->y + 1, c->w - 2, c->h - 2, (c->color >> 24) & 1);
        g_fill(c->x + 2, c->y + 2, c->w - 4, c->h - 4, c->color & 0xffffffu);
      } else if (c->kind == UI_GRID) {
        for (int y = c->y; y < c->y + c->h; y += 8)
          for (int x = c->x; x < c->x + c->w; x += 8)
            g_fill(x, y, 1, 1, c->color);
      } else if (c->kind == UI_SELECTION) {
        g_line(c->x, c->y, c->x + c->w - 1, c->y, c->color);
        g_line(c->x, c->y + c->h - 1, c->x + c->w - 1, c->y + c->h - 1,
               c->color);
        g_line(c->x, c->y, c->x, c->y + c->h - 1, c->color);
        g_line(c->x + c->w - 1, c->y, c->x + c->w - 1, c->y + c->h - 1,
               c->color);
        for (int j = 0; j < 8; j++) {
          int x = c->x + (j % 3) * (c->w - 5) / 2,
              y = c->y + (j / 3) * (c->h - 5) / 2;
          if (j == 3) {
            x = c->x;
            y = c->y + (c->h - 5) / 2;
          }
          if (j == 4) {
            x = c->x + c->w - 5;
            y = c->y + (c->h - 5) / 2;
          }
          if (j >= 5) {
            x = c->x + (j - 5) * (c->w - 5) / 2;
            y = c->y + c->h - 5;
          }
          g_fill(x, y, 5, 5, c->color);
        }
      }
    }
}
static void draw_grip(Window* w) {
  for (int j = 0; j < 3; j++)
    g_line(w->w - 13 + j * 4, w->h - 3, w->w - 3, w->h - 13 + j * 4,
           0x8c929d);
}
static void window_draw(int id) {
  gui_window_renders++;
  Window* w = &windows[id];
  g_target(WINDOW_CACHE(id), w->w, w->h);
  g_box(0, 0, w->w, w->h, THEME_WINDOW_BORDER, THEME_WINDOW_BODY);
  g_line(1, 1, w->w - 2, 1, 0xffffff);
  g_fill(2, 2, w->w - 4, 27, id == gui_focus ? THEME_TITLEBAR_FOCUS : THEME_TITLEBAR_BLUR);
  if (id == gui_focus)
    for (int y = 7; y < 26; y += 4) {
      g_line(28, y, w->w - 57, y, 0x91959e);
      g_line(28, y + 1, w->w - 57, y + 1, 0xf6f7f9);
    }
  int width = g_width(3, w->title) + (w->modified ? 20 : 0) + 18;
  g_fill((w->w - width) / 2, 3, width, 24,
         id == gui_focus ? THEME_TITLEBAR_FOCUS : THEME_TITLEBAR_BLUR);
  g_text(3, (w->w - g_width(3, w->title)) / 2, 5, w->title,
         id == gui_focus ? THEME_INK : THEME_TITLE_TEXT_BLUR);
  if (w->modified)
    g_round((w->w + width) / 2 - 9, 13, 4, 4, 2, THEME_BLUE);
  g_box(9, 9, 13, 13, 0x626771, THEME_BG);
  g_bevel(10, 10, 11, 11, 0);
  g_box(w->w - 45, 9, 13, 13, 0x626771, THEME_BG);
  g_line(w->w - 43, 18, w->w - 35, 18, 0x545b65);
  g_box(w->w - 25, 9, 13, 13, 0x626771, THEME_BG);
  g_box(w->w - 23, 11, 9, 9, 0x737984, 0xeeeeef);
  g_line(1, 29, w->w - 2, 29, THEME_TITLEBAR_LINE);
  switch (w->app) {
    case USERAPP:
      user_draw(id);
      break;

    case EDIT:
      edit_draw(w);
      break;
    case SYSTEM:
      settings_draw(w->w, w->h);
      break;
  }
  if (w->app == EDIT ||
      (w->app == USERAPP && (user_pixels[id].data ||
                             (user_guard[id] & WINDOW_DESKTOP_COMMANDS))))
    draw_grip(w);
  w->dirty = 0;
}
static int menu_count(void) {
  if (menu == 0)
    return 4;
  if (menu == 1)
    return 10;
  if (menu == 2)
    return 4;
  if (menu == 3)
    return 3;
  if (menu == 4)
    return count ? count : 1;
  return 3;
}
static const char* menu_label(int m, int row) {
  const char* sino[] = {locale_text(GUI_LABEL_SETTINGS),
                        locale_text(GUI_LABEL_FILES),
                        locale_text(GUI_LABEL_TEXTEDIT),
                        locale_text(GUI_LABEL_TERMINAL)};
  const char* file[] = {locale_text(GUI_LABEL_NEW_WINDOW_DOCUMENT_CTRL_N),
                        locale_text(GUI_LABEL_NEW_FOLDER),
                        locale_text(GUI_LABEL_NEW_TEXT_FILE),
                        locale_text(GUI_LABEL_OPEN_CTRL_O),
                        locale_text(GUI_LABEL_SAVE_CTRL_S),
                        locale_text(GUI_LABEL_SAVE_AS_ALTERNATE),
                        locale_text(GUI_LABEL_RENAME),
                        locale_text(GUI_LABEL_MOVE_TO),
                        locale_text(GUI_LABEL_MOVE_TO_TRASH_DELETE),
                        locale_text(GUI_LABEL_CLOSE_WINDOW_CTRL_W)};
  const char* edit[] = {locale_text(GUI_LABEL_SELECT_ALL_CTRL_A),
                        locale_text(GUI_LABEL_COPY_CTRL_C),
                        locale_text(GUI_LABEL_CUT_CTRL_X),
                        locale_text(GUI_LABEL_PASTE_CTRL_V)};
  const char* view[] = {locale_text(GUI_LABEL_HOME_ALTERNATE),
                        locale_text(GUI_LABEL_APPLICATIONS),
                        locale_text(GUI_LABEL_REFRESH_DESKTOP)};
  const char* special[] = {locale_text(GUI_LABEL_SAVE_HOME_TO_DISK),
                           locale_text(GUI_LABEL_SETTINGS),
                           locale_text(GUI_LABEL_DESKTOP_HELP)};
  if (m == 0)
    return sino[row];
  if (m == 1)
    return file[row];
  if (m == 2)
    return edit[row];
  if (m == 3)
    return view[row];
  if (m == 5)
    return special[row];
  if (!count)
    return locale_text(GUI_LABEL_NO_OPEN_WINDOWS);
  return windows[order[row]].title;
}
static void topbar(void) {
  const char* app_name = gui_focus >= 0
                             ? locale_text(appnames[windows[gui_focus].app])
                             : locale_text(GUI_LABEL_DESKTOP);
  if (gui_focus >= 0 && windows[gui_focus].app == USERAPP &&
      windows[gui_focus].title[0])
    app_name = windows[gui_focus].title;
  char app_label[68];
  copy(app_label, app_name);
  int limit = menux[1] - 57 - 12;
  if (g_width(3, app_label) > limit) {
    int n = (int)strlen(app_label);
    while (n > 0) {
      n = utf_prev(app_label, n);
      app_label[n] = 0;
      if (g_width(3, app_label) + g_width(3, "...") <= limit)
        break;
    }
    copy(app_label + n, "...");
  }
  g_fill(0, 0, GUI_WIDTH, 30, THEME_MENUBAR_BG);
  g_line(0, 0, (GUI_WIDTH - 1), 0, 0xffffff);
  g_line(0, 29, (GUI_WIDTH - 1), 29, THEME_MENUBAR_LINE);
  g_text(3, 57, 5, app_label, THEME_INK);
  for (int i = 0; i < 6; i++) {
    int wid = g_width(3, locale_text(menus[i])) + 12;
    if (menu == i)
      g_fill(menux[i] - 4, 1, wid, 28, THEME_BLUE);
    g_text(3, menux[i], 5, locale_text(menus[i]), menu == i ? 0xffffff : THEME_INK);
  }
  g_text(0, GUI_WIDTH - 206, 5, ime_on ? locale_text(GUI_LABEL_PINYIN) : "EN",
         THEME_BLUE);
  g_text(0, GUI_WIDTH - 108, 5, clock_text, THEME_INK);
  g_fill(GUI_WIDTH - 129, 11, 6, 6,
         storage_dirty   ? 0xbd9554
         : storage_ready ? 0x629175
                         : 0x999da4);
}
static void popup_draw(void) {
  if (menu < 0)
    return;
  int x = menux[menu] - 5, n = menu_count(),
      width = menu == 1   ? 274
              : menu == 4 ? 256
                          : 203;
  g_fill(x + 4, 34, width, n * 28 + 10, 0x37434e);
  g_box(x, 30, width, n * 28 + 10, 0x454b55, 0xf0f0f2);
  for (int row = 0; row < n; row++) {
    if (row == menu_row)
      g_fill(x + 3, 35 + row * 28, width - 6, 28, THEME_BLUE);
    g_cliptext(x + 12, 38 + row * 28, width - 25, menu_label(menu, row),
               row == menu_row ? 0xffffff : THEME_INK);
    if (menu == 4 && count && windows[order[row]].minimized)
      g_text(0, x + width - 27, 38 + row * 28, "_",
             row == menu_row ? 0xffffff : THEME_INK);
  }
}
static void dialog_draw(void) {
  g_fill((DIALOG_X + 7), (DIALOG_Y + 8), 468, 218, 0x46505a);
  g_box(DIALOG_X, DIALOG_Y, 474, 224, 0x414650, THEME_BG);
  g_bevel((DIALOG_X + 2), (DIALOG_Y + 2), 470, 220, 0);
  g_text(1, (DIALOG_X + 21), (DIALOG_Y + 20), dialog_title, THEME_INK);
  if (modal == 1) {
    g_box((DIALOG_X + 21), (DIALOG_Y + 68), 430, 35, 0x757e8c, 0xffffff);
    if (dialog_selected)
      g_fill((DIALOG_X + 27), (DIALOG_Y + 73), min(417, g_width(0, dialog) + 3),
             25, THEME_BLUE);
    g_cliptext((DIALOG_X + 27), (DIALOG_Y + 75), 417, dialog,
               dialog_selected ? 0xffffff : THEME_INK);
    if (!dialog_selected)
      g_fill((DIALOG_X + 27) + min(415, g_width(0, dialog)), (DIALOG_Y + 75), 1,
             23, THEME_BLUE);
    g_cliptext((DIALOG_X + 21), (DIALOG_Y + 116), 430, message, 0xa43d43);
    button((DIALOG_X + 231), (DIALOG_Y + 170), 100,
           locale_text(GUI_LABEL_CANCEL));
    button(
        (DIALOG_X + 343), (DIALOG_Y + 170), 108,
        action == 4 ? locale_text(GUI_LABEL_SAVE) : locale_text(GUI_LABEL_OK));
  } else if (modal == 3) {
    g_cliptext((DIALOG_X + 21), (DIALOG_Y + 73), 430, message, THEME_INK);
    g_text(0, (DIALOG_X + 21), (DIALOG_Y + 111),
           locale_text(GUI_LABEL_DISCARDING_LOSES_YOUR_UNSAVED_CHANGES),
           0x626a76);
    button((DIALOG_X + 84), (DIALOG_Y + 170), 111,
           locale_text(GUI_LABEL_DISCARD));
    button((DIALOG_X + 209), (DIALOG_Y + 170), 111,
           locale_text(GUI_LABEL_CANCEL));
    button((DIALOG_X + 334), (DIALOG_Y + 170), 117,
           locale_text(GUI_LABEL_SAVE));
  } else {
    g_cliptext((DIALOG_X + 21), (DIALOG_Y + 73), 430, message, THEME_INK);
    button((DIALOG_X + 343), (DIALOG_Y + 170), 108, locale_text(GUI_LABEL_OK));
  }
}
/* Subtract opaque windows before drawing lower layers. Covered pixels are
   never copied from the desktop or from hidden application surfaces. */
static void compose(Rect area, int p) {
  if (area.w <= 0 || area.h <= 0)
    return;
  for (; p >= 0; p--) {
    int id = order[p];
    Window* w = &windows[id];
    if (w->minimized)
      continue;
    int left = max(area.x, w->x), top = max(area.y, w->y),
        right = min(area.x + area.w, w->x + w->w + 5),
        bottom = min(area.y + area.h, w->y + w->h + 5);
    if (left >= right || top >= bottom)
      continue;
    compose((Rect){area.x, area.y, area.w, top - area.y}, p - 1);
    compose((Rect){area.x, bottom, area.w, area.y + area.h - bottom}, p - 1);
    compose((Rect){area.x, top, left - area.x, bottom - top}, p - 1);
    compose((Rect){right, top, area.x + area.w - right, bottom - top}, p - 1);
    g_clip((Rect){left, top, right - left, bottom - top});
    g_fill(w->x + w->w, w->y, 5, w->h + 5, THEME_WINDOW_SHADOW);
    g_fill(w->x, w->y + w->h, w->w, 5, THEME_WINDOW_SHADOW);
    g_blit(WINDOW_CACHE(id), w->w, w->x, w->y, w->w, w->h, 0, 0);
    return;
  }
  g_clip(area);
  g_blit(DESKTOP_CACHE, GUI_WIDTH, 0, 0, GUI_WIDTH, GUI_HEIGHT, 0, 0);
}

static int desktop_hit(int x, int y) {
  if (inside(x, y, GUI_WIDTH - 132, 50, 124, 80))
    return -2;
  if (inside(x, y, GUI_WIDTH - 132, 152, 124, 80))
    return -3;
  if (inside(x, y, GUI_WIDTH - 132, 254, 124, 80))
    return -4;
  if (inside(x, y, GUI_WIDTH - 132, GUI_HEIGHT - 118, 124, 85))
    return -5;
  for (int i = desk_count - 1; i >= 0; i--) {
    int n = desk_nodes[i];
    if (inside(x, y, desk_x[n] - 8, desk_y[n] - 7, 116, 80))
      return n;
  }
  return -1;
}
static int hit_window(int x, int y) {
  for (int p = count - 1; p >= 0; p--) {
    int id = order[p];
    Window* w = &windows[id];
    if (!w->minimized && inside(x, y, w->x, w->y, w->w, w->h))
      return id;
  }
  return -1;
}
static int drop_hit(int id, int x, int y, u32 flags) {
  DropMap* m = user_drop[id];
  Window* w = &windows[id];
  if (!m)
    return -1;
  x -= w->x;
  y -= w->y;
  for (int i = (int)m->count - 1; i >= 0; i--) {
    DropRegion* z = &m->zone[i];
    if (inside(x, y, z->x, z->y, z->w, z->h)) {
      if (!(z->flags & flags) || !nodes[z->node].used ||
          vfs_generation[z->node] != z->generation)
        return -1;
      return z->node;
    }
  }
  return -1;
}
static int drop_folder(int x, int y) {
  if (y < 31)
    return -1;
  int id = hit_window(x, y);
  if (id >= 0) {
    Window* w = &windows[id];
    (void)w;
    return drop_hit(id, x, y, DROP_TARGET);
  }
  int n = desktop_hit(x, y);
  if (n == -2)
    return vfs_lookup("/home/user");
  if (n == -3 || n == -4)
    return -1;
  if (n == -5)
    return vfs_lookup("/home/user/Trash");
  if (n >= 0 && n != press_node)
    return nodes[n].dir ? n : -1;
  return vfs_lookup("/home/user/Desktop");
}
static void file_press(int n, int id, int x, int y, u32 time) {
  press_node = n;
  press_generation = n >= 0 ? vfs_generation[n] : 0;
  press_owner = id;
  press_x = x;
  press_y = y;
  press_double = last_node == n && time - last_click < 40;
  last_node = n;
  last_click = time;
}
static void file_release(int x, int y) {
  int n = press_node;
  press_node = -999;
  if (dnd) {
    dnd = 0;
    invalidate((Rect){dnd_x - 4, dnd_y - 4, 150, 87});
    if (n < 0 || !nodes[n].used || vfs_generation[n] != press_generation)
      return;
    int dest = drop_folder(x, y);
    if (dest < 0 || nodes[dest].readonly) {
      notice(locale_text(GUI_LABEL_CHOOSE_A_WRITABLE_DESTINATION_FOLDER));
      return;
    }
    if (n == dest) {
      notice(locale_text(GUI_LABEL_A_FOLDER_CANNOT_BE_MOVED_INTO_ITSELF));
      return;
    }
    char target_path[VFS_PATH], source_path[VFS_PATH];
    vfs_path(dest, target_path);
    vfs_path(n, source_path);
    if (!streq(target_path, "/home/user")) {
      const char* prefix = "/home/user/";
      int valid = 1;
      for (int j = 0; prefix[j]; j++)
        if (target_path[j] != prefix[j]) {
          valid = 0;
          break;
        }
      if (!valid) {
        notice(locale_text(GUI_STATUS_DROP_HOME_REQUIRED));
        return;
      }
    }
    if (!nodes[n].readonly) {
      const char* prefix = "/home/user/";
      for (int j = 0; prefix[j]; j++)
        if (source_path[j] != prefix[j]) {
          notice(locale_text(GUI_STATUS_DROP_PROTECTED_SOURCE));
          return;
        }
    }
    int desktop = vfs_lookup("/home/user/Desktop");
    if (nodes[n].parent == desktop && dest == desktop) {
      desk_x[n] = max(8, min(GUI_WIDTH - 154, dnd_x - 30));
      desk_y[n] = max(45, min(GUI_HEIGHT - 78, dnd_y - 14));
      all_changed();
      return;
    }
    if (nodes[n].parent == dest)
      return;
    char src[VFS_PATH], to[VFS_PATH];
    vfs_path(n, src);
    vfs_path(dest, to);
    if (vfs_child(dest, nodes[n].name) >= 0) {
      notice(locale_text(
          GUI_LABEL_THE_DESTINATION_CONTAINS_AN_ITEM_WITH_THAT_NAME));
      return;
    }
    int result = nodes[n].readonly ? vfs_copy(src, to, (u8*)0xf00000)
                                   : vfs_move(src, to);
    if (result < 0)
      notice(vfs_message());
    else
      all_changed();
    return;
  }
  if (!press_double || n == -999)
    return;
  last_node = -999;
  if (n < 0) {
    const char* path = n == -2   ? "/"
                       : n == -3 ? "/boot"
                       : n == -4 ? "/Applications"
                                 : "/home/user/Trash";
    folder_open(vfs_lookup(path));
  } else if (press_owner >= 0 && windows[press_owner].used &&
             windows[press_owner].app == USERAPP) {
    /* Native clients decide what a double click means. */
    return;
  } else
    open_node(n);
}

static int context_count(void) {
  return context_node >= 0 ? 7 : 4;
}
static const char* context_label(int row) {
  const char* file[] = {locale_text(GUI_LABEL_OPEN),
                        locale_text(GUI_LABEL_RENAME_ALTERNATE),
                        locale_text(GUI_LABEL_COPY_CTRL_C_ALTERNATE),
                        locale_text(GUI_LABEL_CUT_CTRL_X_ALTERNATE),
                        locale_text(GUI_LABEL_PASTE_CTRL_V_ALTERNATE),
                        locale_text(GUI_LABEL_MOVE_TO_TRASH_DELETE),
                        locale_text(GUI_LABEL_PROPERTIES)};
  const char* blank[] = {locale_text(GUI_LABEL_NEW_FOLDER_ALTERNATE),
                         locale_text(GUI_LABEL_NEW_TEXT_FILE_ALTERNATE),
                         locale_text(GUI_LABEL_PASTE_CTRL_V_ALTERNATE),
                         locale_text(GUI_LABEL_REFRESH)};
  return context_node >= 0 ? file[row] : blank[row];
}
static void context_close(void) {
  context_open = 0;
  context_row = -1;
  invalidate((Rect){context_x, context_y, 224, context_count() * 28 + 12});
}
static void context_choose(int row) {
  int n = context_node;
  context_close();
  if (row < 0 || row >= context_count())
    return;
  if (n < 0) {
    const int cmds[] = {2, 3, 0, 12};
    if (row == 2)
      edit_command(22);
    else
      command(cmds[row]);
    return;
  }
  if (row == 0)
    command(6);
  else if (row == 1)
    command(8);
  else if (row == 2 || row == 3 || row == 4)
    edit_command(row == 2 ? 3 : row == 3 ? 24 : 22);
  else if (row == 5)
    command(9);
  else {
    char info[128];
    if (locale_format(info, sizeof(info),
                      nodes[n].dir ? GUI_TEMPLATE_FOLDER_PROPERTIES
                                   : GUI_TEMPLATE_FILE_PROPERTIES,
                      nodes[n].name, nodes[n].size) < 0)
      return;
    notice(info);
  }
}
static void right_click(int x, int y) {
  int user = hit_window(x, y);
  if (user >= 0 && windows[user].app == USERAPP) {
    focus(user);
    process_message(user_owner[user],
                    (UiEvent){MSG_CONTEXT, (u32)user, x - windows[user].x,
                              y - windows[user].y, 0});
    return;
  }
  if (modal || y < 31)
    return;
  menu = -1;
  press_node = -999;
  dnd = 0;
  if (ime_len)
    ime_reset();
  int id = hit_window(x, y);
  if (id >= 0)
    return;
  changed(gui_focus);
  gui_focus = -1;
  context_node = desktop_hit(x, y);
  if (context_node < 0)
    context_node = -1;
  desk_selected = context_node;
  desktop_dirty = 1;
  context_open = 1;
  context_row = -1;
  context_x = min(x, GUI_WIDTH - 224);
  context_y = max(32, min(y, GUI_HEIGHT - 12 - context_count() * 28));
  invalidate((Rect){0, 0, GUI_WIDTH, GUI_HEIGHT});
}
static void context_draw(void) {
  if (!context_open)
    return;
  int height = context_count() * 28 + 8;
  g_fill(context_x + 4, context_y + 4, 220, height, 0x475561);
  g_box(context_x, context_y, 220, height, 0x535b66, 0xf7f7f8);
  for (int row = 0; row < context_count(); row++) {
    int y = context_y + 4 + row * 28;
    if (row == context_row)
      g_fill(context_x + 3, y, 214, 28, THEME_BLUE);
    g_text(0, context_x + 12, y + 4, context_label(row),
           row == context_row ? 0xffffff : THEME_INK);
  }
}
static void drop_draw(void) {
  if (!dnd || press_node < 0)
    return;
  g_box(dnd_x + 10, dnd_y + 14, 135, 57,
        dnd_target >= 0 && !nodes[dnd_target].readonly ? THEME_BLUE : 0xa43d43,
        0xf0f3f6);
  icon(dnd_x + 15, dnd_y + 21, node_kind(press_node), 1);
  g_cliptext(dnd_x + 41, dnd_y + 20, 97, nodes[press_node].name, THEME_INK);
  g_text(0, dnd_x + 17, dnd_y + 45,
         dnd_target >= 0 && !nodes[dnd_target].readonly
             ? locale_text(GUI_LABEL_RELEASE_TO_MOVE)
             : locale_text(GUI_LABEL_CANNOT_DROP_HERE),
         0x626a76);
}
static int ime_editable(void) {
  return modal == 1 ||
         (!modal && gui_focus >= 0 &&
          (windows[gui_focus].app == EDIT ||
           (windows[gui_focus].app == USERAPP &&
            !(user_guard[gui_focus] & WINDOW_NO_IME))));
}
static void ime_reset(void) {
  ime_len = ime_page = 0;
  ime_text[0] = 0;
  invalidate((Rect){0, 0, GUI_WIDTH, GUI_HEIGHT});
}
static void ime_commit(const char* text, int n) {
  if (modal == 1) {
    if (n > 127 - (dialog_selected ? 0 : dialog_len))
      return;
    if (dialog_selected) {
      dialog_len = 0;
      dialog_selected = 0;
    }
    memcpy(dialog + dialog_len, text, (u32)n);
    dialog_len += n;
    dialog[dialog_len] = 0;
  } else if (gui_focus >= 0 && windows[gui_focus].app == USERAPP) {
    for (int offset = 0; offset < n;) {
      u32 cp = utf_next(text, &offset);
      process_message(user_owner[gui_focus],
                      (UiEvent){MSG_TEXT, (u32)gui_focus, 0, 0, (int)cp});
    }
  } else if (gui_focus >= 0 && windows[gui_focus].app == EDIT) {
    int id = gui_focus;
    Window* w = &windows[id];
    memcpy(undo_text[id], w->text, (u32)w->len + 1);
    undo_len[id] = w->len;
    undo_caret[id] = w->caret;
    undo_valid[id] = 1;
    insert(w, text, n);
    edit_reveal(w);
    changed(id);
  }
  ime_reset();
}
static const char* ime_phrases[][2] = {{"nihao", "你好"},
                                       {"zhongwen", "中文"},
                                       {"wenjian", "文件"},
                                       {"wenjianjia", "文件夹"},
                                       {"xinjian", "新建"},
                                       {"xinjianwenjian", "新建文件"},
                                       {"xinjianwenjianjia", "新建文件夹"},
                                       {"mingcheng", "名称"},
                                       {"wenben", "文本"},
                                       {"wendang", "文档"},
                                       {"baocun", "保存"},
                                       {"dakai", "打开"},
                                       {"guanbi", "关闭"},
                                       {"shanchu", "删除"},
                                       {"fuzhi", "复制"},
                                       {"zhantie", "粘贴"},
                                       {"jianqie", "剪切"},
                                       {"yidong", "移动"},
                                       {"zhongmingming", "重命名"},
                                       {"chongmingming", "重命名"},
                                       {"feizhilou", "废纸篓"},
                                       {"zhuomian", "桌面"},
                                       {"yingyong", "应用"},
                                       {"chengxu", "程序"},
                                       {"yingyongchengxu", "应用程序"},
                                       {"xitong", "系统"},
                                       {"shubiao", "鼠标"},
                                       {"jianpan", "键盘"},
                                       {"jisuanqi", "计算器"},
                                       {"tupian", "图片"},
                                       {"wenzi", "文字"},
                                       {"shuru", "输入"},
                                       {"pinyin", "拼音"},
                                       {"ceshi", "测试"},
                                       {"shijie", "世界"},
                                       {"huanying", "欢迎"},
                                       {"xiexie", "谢谢"},
                                       {"zaijian", "再见"},
                                       {"wo", "我"},
                                       {"women", "我们"},
                                       {"nimen", "你们"},
                                       {"zhongguo", "中国"},
                                       {"xuexi", "学习"},
                                       {"gongzuo", "工作"},
                                       {"biji", "笔记"},
                                       {"jihua", "计划"},
                                       {"xiangmu", "项目"},
                                       {"ziliao", "资料"},
                                       {"neirong", "内容"},
                                       {"shijian", "时间"},
                                       {"riqi", "日期"},
                                       {"jintian", "今天"},
                                       {"mingtian", "明天"},
                                       {"geren", "个人"},
                                       {"cipan", "磁盘"},
                                       {"chucun", "储存"},
                                       {"cunchu", "存储"},
                                       {"changjian", "常见"},
                                       {"kuaijie", "快捷"},
                                       {"xuanze", "选择"},
                                       {"queding", "确定"},
                                       {"quxiao", "取消"},
                                       {"xiugai", "修改"},
                                       {"chazhao", "查找"},
                                       {"shuxing", "属性"}};
static const char* ime_phrase(void) {
  for (u32 i = 0; i < sizeof(ime_phrases) / sizeof(ime_phrases[0]); i++)
    if (streq(ime_text, ime_phrases[i][0]))
      return ime_phrases[i][1];
  return 0;
}
static Rect ime_bounds(void) {
  int x = DIALOG_X + 21, y = modal ? DIALOG_Y + 106 : GUI_HEIGHT - 118;
  if (!modal && gui_focus >= 0) {
    Window* w = &windows[gui_focus];
    if (w->app == USERAPP)
      return (Rect){max(8, min(GUI_WIDTH - 458, w->x + 20)),
                    max(32, min(GUI_HEIGHT - 84, w->y + w->h - 78)), 450, 64};
    int l, c;
    edit_position(w, w->caret, &l, &c);
    int pixel = 0;
    for (int i = edit_index(w, l, 0); i < w->caret;)
      pixel += g_advance(0, utf_next(w->text, &i));
    x = max(8, min(GUI_WIDTH - 458, w->x + 20 + pixel - w->hscroll));
    y = max(32, min(GUI_HEIGHT - 84, w->y + 100 + (l - w->scroll) * 18));
  }
  return (Rect){x, y, 450, 64};
}
static void ime_choose(int index) {
  const char* phrase = ime_phrase();
  if (phrase) {
    if (!index)
      ime_commit(phrase, (int)strlen(phrase));
    return;
  }
  u16 chars[7];
  int n = g_candidates(ime_text, ime_page * 7, chars, 7);
  if (index >= 0 && index < n) {
    char encoded[4];
    int size = utf_encode(chars[index], encoded);
    ime_commit(encoded, size);
  }
}
static int ime_key(int key) {
  if (key == 0x220) {
    ime_on = !ime_on;
    ime_reset();
    return 1;
  }
  if (!ime_on || !ime_editable())
    return 0;
  if (key >= 'a' && key <= 'z') {
    if (ime_len < 31) {
      ime_text[ime_len++] = (char)key;
      ime_text[ime_len] = 0;
      ime_page = 0;
      invalidate((Rect){0, 0, GUI_WIDTH, GUI_HEIGHT});
    }
    return 1;
  }
  if (!ime_len)
    return 0;
  if (key == 27) {
    ime_reset();
    return 1;
  }
  if (key == 8) {
    ime_text[--ime_len] = 0;
    ime_page = 0;
    invalidate((Rect){0, 0, GUI_WIDTH, GUI_HEIGHT});
    return 1;
  }
  if (key == '[' || key == ']') {
    u16 next[1];
    if (key == '[' && ime_page)
      ime_page--;
    else if (key == ']' && !ime_phrase() &&
             g_candidates(ime_text, (ime_page + 1) * 7, next, 1))
      ime_page++;
    invalidate((Rect){0, 0, GUI_WIDTH, GUI_HEIGHT});
    return 1;
  }
  if (key == ' ' || (key >= '1' && key <= '7')) {
    ime_choose(key == ' ' ? 0 : key - '1');
    return 1;
  }
  if (key == 13) {
    char raw[32];
    copy(raw, ime_text);
    ime_commit(raw, ime_len);
    return 1;
  }
  if (key >= 32 && key < 127) {
    ime_choose(0);
    if (ime_len)
      ime_reset();
    return 0;
  }
  ime_reset();
  return 0;
}
static void ime_draw(void) {
  if (!ime_on || !ime_len || !ime_editable())
    return;
  Rect rect = ime_bounds();
  int x = rect.x, y = rect.y;
  g_fill(x + 3, y + 3, 450, 64, 0x4d5c68);
  g_box(x, y, 450, 64, 0x6b819c, 0xfcfcfa);
  g_text(0, x + 12, y + 6, ime_text, THEME_BLUE);
  g_text(0, x + 110, y + 6, locale_text(GUI_LABEL_PINYIN_SPACE_SELECTS_PAGE),
         0x737984);
  const char* phrase = ime_phrase();
  if (phrase) {
    g_fill(x + 8, y + 31, min(430, g_width(0, phrase) + 35), 26, 0xdce6f3);
    g_text(0, x + 12, y + 35, "1", 0x777f89);
    g_text(0, x + 30, y + 35, phrase, THEME_INK);
    return;
  }
  u16 chars[7];
  int n = g_candidates(ime_text, ime_page * 7, chars, 7);
  for (int i = 0; i < n; i++) {
    char b[2] = {(char)('1' + i), 0};
    int xx = x + 12 + i * 61;
    if (!i)
      g_fill(xx - 3, y + 31, 53, 26, 0xdce6f3);
    g_text(0, xx, y + 35, b, 0x777f89);
    g_glyph(0, xx + 15, y + 35, chars[i], THEME_INK);
  }
  if (!n)
    g_text(
        0, x + 12, y + 36,
        locale_text(GUI_LABEL_CONTINUE_PINYIN_OR_ENTER_FOR_THE_TYPED_LETTERS),
        0x737984);
}

static void render(void) {
  if (desktop_dirty)
    desktop_draw();
  for (int i = 0; i < NW; i++) {
    Window* w = &windows[i];
    if (!w->used || w->minimized) continue;
    Rect r = user_pixels[i].pending;
    if (w->dirty) {
      window_draw(i);
    } else if (r.w) {
      g_target(WINDOW_CACHE(i), w->w, w->h);
      g_clip(r);
      g_blit_scaled(user_pixels[i].data, user_pixels[i].width, user_pixels[i].height,
                    (Rect){1, 30, w->w - 2, w->h - 31});
      if (r.x + r.w > w->w - 13 && r.y + r.h > w->h - 13)
        draw_grip(w);
    }
    user_pixels[i].pending = (Rect){0};
  }
  g_target(GUI_BACK, GUI_WIDTH, GUI_HEIGHT);
  compose(damage, count - 1);
  g_clip(damage);
  topbar();
  popup_draw();
  context_draw();
  drop_draw();
  if (modal)
    dialog_draw();
  ime_draw();
  graphics_direct = drag >= 0 || resize >= 0;
  g_present(damage);
  graphics_direct = 0;
  damaged = 0;
}
static void menu_choose(int m, int row) {
  menu = -1;
  menu_row = -1;
  invalidate((Rect){0, 0, GUI_WIDTH, GUI_HEIGHT});
  if (row < 0)
    return;
  if (m == 0) {
    int apps[] = {SYSTEM, FILES, EDIT, TERM};
    launch(apps[row]);
  } else if (m == 1) {
    int cmds[] = {1, 2, 3, 15, 4, 5, 8, 14, 9, 7};
    command(cmds[row]);
  } else if (m == 2) {
    int keys[] = {1, 3, 24, 22};
    edit_command(keys[row]);
  } else if (m == 3)
    command(10 + row);
  else if (m == 4) {
    if (count && row < count)
      focus(order[row]);
  } else if (m == 5) {
    if (row == 0)
      command(13);
    else if (row == 1)
      launch(SYSTEM);
    else
      open_node(vfs_lookup("/boot/readme.txt"));
  }
}
static void zoom(int id) {
  Window* w = &windows[id];
  invalidate(bounds(w));
  if (w->app != EDIT &&
      !(w->app == USERAPP && (user_guard[id] & WINDOW_DESKTOP_COMMANDS)))
    return;
  if (w->zoomed) {
    w->x = w->ox;
    w->y = w->oy;
    w->w = w->ow;
    w->h = w->oh;
  } else {
    w->ox = w->x;
    w->oy = w->y;
    w->ow = w->w;
    w->oh = w->h;
    w->x = 8;
    w->y = 40;
    w->w = min(1000, GUI_WIDTH - 24);
    w->h = min(714, GUI_HEIGHT - 54);
  }
  w->zoomed = !w->zoomed;
  changed(id);
}
static void click(int x, int y, u32 time) {
  if (context_open) {
    int row = inside(x, y, context_x, context_y + 4, 220, context_count() * 28)
                  ? (y - context_y - 4) / 28
                  : -1;
    context_choose(row);
    return;
  }
  if (ime_len && ime_editable()) {
    Rect r = ime_bounds();
    if (inside(x, y, r.x, r.y + 31, r.w, 29)) {
      int index = ime_phrase() ? 0 : (x - r.x - 9) / 61;
      if (index >= 0 && index < 7)
        ime_choose(index);
      return;
    }
    ime_reset();
  }
  if (modal) {
    if (modal == 1) {
      if (inside(x, y, (DIALOG_X + 231), (DIALOG_Y + 170), 100, 26)) {
        modal = closing = 0;
        invalidate((Rect){DIALOG_X, DIALOG_Y, 474, 224});
      } else if (inside(x, y, (DIALOG_X + 343), (DIALOG_Y + 170), 108, 26))
        accept_dialog();
      else if (inside(x, y, (DIALOG_X + 21), (DIALOG_Y + 68), 430, 35))
        dialog_selected = 0;
    } else if (modal == 2) {
      modal = 0;
      invalidate((Rect){DIALOG_X, DIALOG_Y, 474, 224});
    } else if (y >= DIALOG_Y + 170 && y < DIALOG_Y + 196) {
      int id = owner;
      if (x >= DIALOG_X + 84 && x < DIALOG_X + 195) {
        modal = 0;
        close_now(id);
      } else if (x >= DIALOG_X + 209 && x < DIALOG_X + 320)
        modal = 0;
      else if (x >= DIALOG_X + 334 && x < DIALOG_X + 451) {
        modal = 0;
        closing = 1;
        if (save_window(id)) {
          closing = 0;
          close_now(id);
        }
      }
      invalidate((Rect){DIALOG_X, DIALOG_Y, 474, 224});
    }
    return;
  }
  if (y < 30) {
    if (x >= GUI_WIDTH - 209 && x < GUI_WIDTH - 147) {
      ime_on = !ime_on;
      ime_reset();
      return;
    }
    for (int i = 0; i < 6; i++)
      if (x >= menux[i] - 5 &&
          x < menux[i] + g_width(3, locale_text(menus[i])) + 8) {
        menu = menu == i ? -1 : i;
        menu_row = -1;
        invalidate((Rect){0, 0, GUI_WIDTH, GUI_HEIGHT});
        return;
      }
    return;
  }
  if (menu >= 0) {
    int m = menu, row = (y - 35) / 28, xx = menux[m] - 5,
        width = m == 1   ? 274
                : m == 4 ? 256
                         : 203;
    if (y < 35 || !inside(x, y, xx, 30, width, menu_count() * 28 + 10) ||
        row >= menu_count())
      row = -1;
    menu_choose(m, row);
    return;
  }
  for (int p = count - 1; p >= 0; p--) {
    int id = order[p];
    Window* w = &windows[id];
    if (w->minimized || !inside(x, y, w->x, w->y, w->w, w->h))
      continue;
    focus(id);
    int xx = x - w->x, yy = y - w->y;
    if (yy < 30) {
      if (xx < 27) {
        close_window(id);
        return;
      }
      if (xx >= w->w - 49 && xx < w->w - 29) {
        w->minimized = 1;
        invalidate(bounds(w));
        gui_focus = -1;
        for (int q = count - 2; q >= 0; q--)
          if (!windows[order[q]].minimized) {
            focus(order[q]);
            break;
          }
        invalidate((Rect){0, 0, GUI_WIDTH, 31});
        return;
      }
      if (xx >= w->w - 29) {
        zoom(id);
        return;
      }
      drag = id;
      dx = xx;
      dy = yy;
      return;
    }
    if ((w->app == EDIT ||
         (w->app == USERAPP && (user_pixels[id].data ||
                                (user_guard[id] & WINDOW_DESKTOP_COMMANDS)))) &&
        xx > w->w - 19 && yy > w->h - 19) {
      resize = id;
      dx = w->w - xx;
      dy = w->h - yy;
      return;
    }
    if (w->app == EDIT) {
      if (yy >= 35 && yy < 63) {
        if (xx < 80)
          save_window(id);
        else if (xx < 172)
          command(5);
      } else if (yy >= 78 && yy < w->h - 30) {
        w->caret = edit_hit(w, w->scroll + (yy - 78) / 18,
                            max(0, xx - 20 + w->hscroll));
        w->anchor = w->caret;
        selecting = id;
        edit_reveal(w);
        changed(id);
      }
    } else if (w->app == USERAPP) {
      {
        process_message(user_owner[id],
                        (UiEvent){MSG_CLICK, (u32)id, xx, yy, 0});
        int source = drop_hit(id, x, y, DROP_SOURCE);
        if (source >= 0)
          file_press(source, id, x, y, time);
      }
    } else if (w->app == SYSTEM) {
      settings_click(xx, yy, w->w, w->h);
      changed(id);
    }
    return;
  }
  int selected = -1;
  if (inside(x, y, GUI_WIDTH - 132, 50, 124, 80))
    selected = -2;
  else if (inside(x, y, GUI_WIDTH - 132, 152, 124, 80))
    selected = -3;
  else if (inside(x, y, GUI_WIDTH - 132, 254, 124, 80))
    selected = -4;
  else if (inside(x, y, GUI_WIDTH - 132, GUI_HEIGHT - 118, 124, 85))
    selected = -5;
  else
    for (int i = 0; i < desk_count; i++) {
      int n = desk_nodes[i];
      if (inside(x, y, desk_x[n] - 8, desk_y[n] - 7, 116, 80))
        selected = n;
    }
  if (gui_focus >= 0)
    changed(gui_focus);
  gui_focus = -1;
  desk_selected = selected;
  desktop_dirty = 1;
  invalidate((Rect){0, 0, GUI_WIDTH, GUI_HEIGHT});
  if (selected != -1)
    file_press(selected, -1, x, y, time);
}

static void keyboard(int key) {
  if (key == 27 && press_node != -999) {
    press_node = -999;
    dnd = 0;
    invalidate((Rect){0, 0, GUI_WIDTH, GUI_HEIGHT});
    return;
  }
  if (ime_key(key))
    return;
  if (context_open) {
    if (key == 27)
      context_close();
    else if (key == 0x148 || key == 0x150) {
      context_row = (context_row + (key == 0x148 ? context_count() - 1 : 1)) %
                    context_count();
      invalidate((Rect){context_x, context_y, 224, context_count() * 28 + 12});
    } else if (key == 13)
      context_choose(context_row);
    return;
  }
  if (modal) {
    if (key == 27) {
      modal = closing = 0;
      invalidate((Rect){DIALOG_X, DIALOG_Y, 474, 224});
    } else if (modal == 1) {
      if (key == 13)
        accept_dialog();
      else if (key == 1)
        dialog_selected = 1;
      else if (key == 8) {
        if (dialog_selected) {
          dialog[0] = 0;
          dialog_len = 0;
          dialog_selected = 0;
        } else if (dialog_len) {
          dialog_len = utf_prev(dialog, dialog_len);
          dialog[dialog_len] = 0;
        }
      } else if (key >= 32 && key < 127) {
        if (dialog_selected) {
          dialog_len = 0;
          dialog_selected = 0;
        }
        if (dialog_len < 127) {
          dialog[dialog_len++] = (char)key;
          dialog[dialog_len] = 0;
        }
      }
      invalidate((Rect){DIALOG_X, DIALOG_Y, 474, 224});
    } else if (key == 13 && modal == 2) {
      modal = 0;
      invalidate((Rect){DIALOG_X, DIALOG_Y, 474, 224});
    }
    return;
  }
  if (gui_focus >= 0 && windows[gui_focus].app == USERAPP &&
      (user_guard[gui_focus] & 2) && (key == 0x13f || key == 0x142)) {
    process_message(user_owner[gui_focus],
                    (UiEvent){MSG_KEY, (u32)gui_focus, 0, 0, key});
    return;
  }
  if (key == 27 && menu >= 0) {
    menu = -1;
    invalidate((Rect){0, 0, GUI_WIDTH, GUI_HEIGHT});
    return;
  }
  if (key == 0x13f)
    return;
  if (key >= 0x13b && key <= 0x141) {
    const int apps[] = {FILES, TERM, EDIT, 0, 0, 0, SYSTEM};
    if (apps[key - 0x13b])
      launch(apps[key - 0x13b]);
    return;
  }
  if (key == 0x20f) {
    if (count)
      focus(order[0]);
    return;
  }
  if (key == 0x158) {
    if (process_launch("/boot/term.snx", 0) < 0)
      notice(locale_text(GUI_LABEL_CANNOT_START_SHELL));
    return;
  }
  int id = gui_focus;
  Window* w = id >= 0 ? &windows[id] : 0;
  if (key == 23) {
    command(7);
    return;
  }
  if ((!w) && (key == 3 || key == 24 || key == 22)) {
    edit_command(key);
    return;
  }
  if (w && w->app == USERAPP) {
    process_message(user_owner[id], (UiEvent){MSG_KEY, (u32)id, 0, 0, key});
    return;
  }
  if (key == 14) {
    launch(EDIT);
    return;
  }
  if (key == 15) {
    command(15);
    return;
  }
  if (key == 19) {
    command(4);
    return;
  }
  if (w && w->app == USERAPP) {
    process_message(user_owner[id], (UiEvent){MSG_KEY, (u32)id, 0, 0, key});
    return;
  }
  if (!w) {
    if (key == 13) {
      if (desk_selected >= 0)
        open_node(desk_selected);
      else if (desk_selected == -2)
        folder_open(0);
      else if (desk_selected == -4)
        command(11);
    } else if (key == 0x153)
      command(9);
    return;
  }
  if (w->app == SYSTEM) {
    if (key == 27 && settings_pending)
      settings_cancel();
    changed(id);
  } else if (w->app == EDIT) {
    edit_key(w, key);
    changed(id);
  }
}

void gui_refresh(void) {
  const int zh[] = {10, 167, 213, 260, 311, 387},
            en[] = {10, 167, 222, 280, 352, 432};
  for (int i = 0; i < 6; i++)
    menux[i] = settings_language ? en[i] : zh[i];
  for (int i = 0; i < NW; i++)
    if (windows[i].used) {
      Window* w = &windows[i];
      w->w = min(w->w, GUI_WIDTH - 16);
      w->h = min(w->h, GUI_HEIGHT - 48);
      w->x = max(0, min(w->x, GUI_WIDTH - w->w - 5));
      w->y = max(32, min(w->y, GUI_HEIGHT - w->h - 5));
      if (w->app != EDIT && w->app != USERAPP)
        copy(w->title, locale_text(appnames[w->app]));
    }
  for (int i = 0; i < VFS_NODES; i++) {
    desk_x[i] = max(8, min(desk_x[i], GUI_WIDTH - 154));
    desk_y[i] = max(45, min(desk_y[i], GUI_HEIGHT - 78));
  }
  menu = -1;
  context_open = 0;
  all_changed();
}
void gui_init(void) {
  graphics_init();
  settings_boot();
  gui_refresh();
  int d = vfs_create("/home/user/Desktop", 1, 1),
      t = vfs_create("/home/user/Trash", 1, 1);
  if (d >= 0)
    nodes[d].pinned = 1;
  if (t >= 0)
    nodes[t].pinned = 1;
  read_clock();
  gui_active = 1;
  invalidate((Rect){0, 0, GUI_WIDTH, GUI_HEIGHT});
  render();
  pr_debug("SINO Platinum GUI, eight cached native windows ready\n");
}
void gui_files_changed(void) {
  user_files_dirty = 1;
}
void gui_step(void) {
  if (user_files_dirty) {
    user_files_dirty = 0;
    for (int i = 0; i < NW; i++)
      if (windows[i].used && (user_guard[i] & WINDOW_DESKTOP_COMMANDS))
        process_message(user_owner[i],
                        (UiEvent){MSG_FILES_CHANGED, (u32)i, 0, 0, 0});
    all_changed();
  }
  mouse_poll();
  MouseEvent e;
  int moved = 0, mx = mouse_x, my = mouse_y;
  while (mouse_read(&e)) {
    if (gui_focus >= 0 && windows[gui_focus].app == USERAPP && drag < 0 &&
        resize < 0 && !modal) {
      Window* w = &windows[gui_focus];
      if ((e.buttons & 1) && !(e.changed & 1))
        process_message(user_owner[gui_focus],
                        (UiEvent){MSG_MOUSE_MOVE, (u32)gui_focus, e.x - w->x,
                                  e.y - w->y, e.buttons});
      if (!(e.buttons & 1) && (e.changed & 1))
        process_message(
            user_owner[gui_focus],
            (UiEvent){MSG_MOUSE_UP, (u32)gui_focus, e.x - w->x, e.y - w->y, 0});
    }
    moved = 1;
    mx = e.x;
    my = e.y;
    if (drag >= 0) {
      if (e.buttons & 1) {
        Window* w = &windows[drag];
        invalidate(bounds(w));
        w->x = max(0, min(GUI_WIDTH - w->w, e.x - dx));
        w->y = max(32, min(GUI_HEIGHT - w->h, e.y - dy));
        invalidate(bounds(w));
      } else
        drag = -1;
    }
    if (resize >= 0) {
      if (e.buttons & 1) {
        Window* w = &windows[resize];
        invalidate(bounds(w));
        w->w = max(480, min(1000, min(GUI_WIDTH - w->x, e.x - w->x + dx)));
        w->h = max(280, min(714, min(GUI_HEIGHT - w->y, e.y - w->y + dy)));
        changed(resize);
      } else
        resize = -1;
    }
    if ((e.buttons & 2) && !(old_buttons & 2))
      right_click(e.x, e.y);
    if ((e.buttons & 1) && !(old_buttons & 1))
      click(e.x, e.y, e.time);

    if ((e.buttons & 1) && press_node >= 0 && !modal) {
      if (!dnd && (max(e.x - press_x, press_x - e.x) > 5 ||
                   max(e.y - press_y, press_y - e.y) > 5)) {
        dnd = 1;
        last_node = -999;
      }
      if (dnd) {
        invalidate((Rect){dnd_x - 4, dnd_y - 4, 154, 91});
        dnd_x = min(GUI_WIDTH - 150, e.x);
        dnd_y = min(GUI_HEIGHT - 88, e.y);
        dnd_target = drop_folder(e.x, e.y);
        invalidate((Rect){dnd_x - 4, dnd_y - 4, 154, 91});
      }
    }
    if (!(e.buttons & 1) && (old_buttons & 1) && press_node != -999)
      file_release(e.x, e.y);
    if (context_open) {
      int row =
          inside(e.x, e.y, context_x, context_y + 4, 220, context_count() * 28)
              ? (e.y - context_y - 4) / 28
              : -1;
      if (row != context_row) {
        context_row = row;
        invalidate(
            (Rect){context_x, context_y, 224, context_count() * 28 + 12});
      }
    }
    if (gui_focus >= 0 && windows[gui_focus].app == SYSTEM &&
        settings_mouse(e.x - windows[gui_focus].x, e.y - windows[gui_focus].y,
                       e.buttons & 1))
      changed(gui_focus);
    if (selecting >= 0) {
      Window* w = &windows[selecting];
      if (e.buttons & 1) {
        w->caret = edit_hit(w, w->scroll + max(0, (e.y - w->y - 78) / 18),
                            max(0, e.x - w->x - 20 + w->hscroll));
        edit_reveal(w);
        changed(selecting);
      } else {
        if (w->anchor == w->caret)
          w->anchor = -1;
        selecting = -1;
      }
    }
    if (e.wheel && gui_focus >= 0) {
      Window* w = &windows[gui_focus];
      if (w->app == USERAPP)
        process_message(
            user_owner[gui_focus],
            (UiEvent){MSG_SCROLL, (u32)gui_focus, 0, 0, e.wheel * 3});
      else if (w->app == EDIT)
        w->scroll = max(0, w->scroll + e.wheel * 3);
      changed(gui_focus);
    }
    if (menu >= 0 && !modal) {
      int row = (e.y - 35) / 28;
      if (e.y < 35 || e.x < menux[menu] - 5 ||
          e.x > menux[menu] + (menu == 1   ? 269
                               : menu == 4 ? 251
                                           : 198) ||
          row >= menu_count())
        row = -1;
      if (row != menu_row) {
        menu_row = row;
        invalidate((Rect){0, 30, GUI_WIDTH, menu_count() * 28 + 12});
      }
    }
    old_buttons = e.buttons;
  }
  int key, got_key = 0;
  while ((key = key_read())) {
    keyboard(key);
    got_key = 1;
  }
  if (read_clock())
    invalidate((Rect){GUI_WIDTH - 137, 0, 137, 30});
  if (settings_poll())
    for (int i = 0; i < NW; i++)
      if (windows[i].used && windows[i].app == SYSTEM)
        changed(i);
  storage_poll();
  if (damaged)
    render();
  if (moved) {
    g_pointer(mx, my);
    gui_pointer_x = mx;
    gui_pointer_y = my;
    gui_mouse_epoch++;
  }
  if (got_key)
    gui_key_epoch++;
}
void gui_panic(const char* s, u32 vector, u32 error) {
  (void)vector;
  (void)error;
  g_target(GUI_BACK, GUI_WIDTH, GUI_HEIGHT);
  g_fill(0, 0, GUI_WIDTH, GUI_HEIGHT, 0x242a34);
  g_text(1, 90, 240, "SINO stopped", 0xffffff);
  g_text(0, 90, 300, s, 0xe5e8ee);
  g_present((Rect){0, 0, GUI_WIDTH, GUI_HEIGHT});
}
void gui_tests(void) {
#ifdef SELFTEST
  Window* sample = &windows[NW - 1];
  if (sample->used)
    panic("Selftest window in use", 0, 0);
  memset(sample, 0, sizeof(*sample));
  sample->anchor = -1;
  insert(sample, "one\ntwo", 7);
  sample->anchor = 0;
  sample->caret = 3;
  insert(sample, "first", 5);
  if (!streq(sample->text, "first\ntwo"))
    panic("Editor replacement", 0, 0);
  memset(sample, 0, sizeof(*sample));
  pr_debug("SINO DESKTOP APP SELFTEST PASS\n");
#endif
}

int gui_user_open(u32 pid, const char* title, int width, int height) {
  UiCanvas* scene = page_alloc_run((sizeof(UiCanvas) + 4095) / 4096);
  if (!scene)
    return -1;
  int id = new_window(USERAPP, title, width, height);
  if (id < 0) {
    page_free_run(scene, (sizeof(UiCanvas) + 4095) / 4096);
    return -1;
  }
  user_owner[id] = pid;
  user_guard[id] = 0;
  user_scene[id] = scene;
  return (int)((pid << 8) | (u32)id);
}
void gui_user_close(int token) {
  int id = token & 255;
  u32 pid = (u32)token >> 8;
  if (id < NW && windows[id].used && windows[id].app == USERAPP &&
      user_owner[id] == pid) {
    user_owner[id] = 0;
    close_now(id);
  }
}
int gui_user_scene(int token, const UiScene* scene) {
  int id = token & 255;
  u32 pid = (u32)token >> 8;
  if (id >= NW || user_owner[id] != pid || !user_scene[id] ||
      scene->count > UI_CANVAS_COMMANDS)
    return S_INVALID;
  for (u32 i = 0; i < scene->count; i++) {
    const UiCommand* c = &((const UiCanvas*)scene)->commands[i];
    if (c->kind < UI_FILL || c->kind > UI_CELL_TEXT || c->x < 0 || c->x > 1000 ||
        c->y < 30 || c->y > 714 || c->text[79])
      return S_INVALID;
    if (c->kind == UI_LINE) { /* Preserve legacy positive clipping; signed
                                 deltas keep at most 1001 raster steps. */
      if (c->w < -1000 || c->w > 1000 || c->h < -714 || c->h > 714)
        return S_INVALID;
    } else {
      if (c->w < 0 || c->w > 1000 || c->h < 0 || c->h > 714)
        return S_INVALID;
      if (c->kind >= UI_PANEL && c->kind <= UI_SELECTION &&
          (c->w < 4 || c->h < 4))
        return S_INVALID;
      if (c->kind == UI_ELLIPSE && (c->w < 1 || c->h < 1))
        return S_INVALID;
    }
  }
  free_user_pixels(id);
  memcpy(user_scene[id], scene, 4 + scene->count * sizeof(UiCommand));
  changed(id);
  return 0;
}

int gui_user_pixels(int token, const WindowPixels* frame) {
  int id = token & 255;
  if (id >= NW || !user_scene[id] || user_owner[id] != (u32)token >> 8)
    return S_BADHANDLE;
  Window* w = &windows[id];
  if (user_pixels[id].width == frame->width && user_pixels[id].height == frame->height) {
    Rect dest = {1, 30, w->w - 2, w->h - 31};
    Rect r = pixel_update(user_pixels[id].data, (const u32*)frame->pixels,
                          frame->width, frame->height, dest);
    /* Pending full repaints and restored windows use the latest cached pixels. */
    if (w->dirty || w->minimized || !r.w || !r.h)
      return S_OK;
    Rect* pending = &user_pixels[id].pending;
    if (pending->w) {
      int x = min(pending->x, r.x), y = min(pending->y, r.y);
      r.w = max(pending->x + pending->w, r.x + r.w) - x;
      r.h = max(pending->y + pending->h, r.y + r.h) - y;
      r.x = x;
      r.y = y;
    }
    *pending = r;
    invalidate((Rect){w->x + r.x, w->y + r.y, r.w, r.h});
    return S_OK;
  }
  u32 bytes = frame->width * frame->height * sizeof(u32);
  u32 pages = (bytes + 4095) / 4096;
  if (user_pixels[id].pages < pages) {
    u32* data = page_alloc_run(pages);
    if (!data)
      return S_NOMEM;
    free_user_pixels(id);
    user_pixels[id].data = data;
    user_pixels[id].pages = pages;
  }
  memcpy(user_pixels[id].data, (const void*)frame->pixels, bytes);
  user_pixels[id].width = frame->width;
  user_pixels[id].height = frame->height;
  changed(id);
  return S_OK;
}

int gui_clip_read(u8* data, u32 cap) {
  if ((u32)cliplen > cap)
    return S_LIMIT;
  memcpy(data, clipboard, (u32)cliplen);
  return cliplen;
}
int gui_clip_write(const u8* data, u32 size) {
  if (size > EDIT_CAP)
    return S_LIMIT;
  memcpy(clipboard, data, size);
  clipboard[size] = 0;
  cliplen = (int)size;
  return 0;
}

int gui_user_policy(int token, u32 flags) {
  int id = token & 255;
  u32 pid = (u32)token >> 8;
  if (id >= NW || user_owner[id] != pid || flags > 15)
    return S_INVALID;
  user_guard[id] = flags;
  return 0;
}

int gui_user_title(int token, const char* title) {
  int id = token & 255;
  u32 pid = (u32)token >> 8;
  if (id >= NW || !windows[id].used || windows[id].app != USERAPP ||
      user_owner[id] != pid)
    return S_BADHANDLE;
  copy(windows[id].title, title);
  changed(id);
  invalidate((Rect){0, 0, GUI_WIDTH, 31});
  return 0;
}

/* Public desktop integration: value-only requests, never a legacy FILES window.
 */
int gui_open_path(const char* path) {
  int n = vfs_lookup(path);
  if (n < 0)
    return S_NOTFOUND;
  if (is_native(n)) {
    int result = launch_native(n);
    return result < 0 ? result : S_OK;
  }
  open_node(n);
  return S_OK;
}
int gui_file_clip(int op, FileClipboard* p) {
  if (op == 2) {
    file_clipboard[0] = 0;
    return 0;
  }
  if (op == 1) {
    int n = vfs_lookup(p->path);
    if (n < 0)
      return S_NOTFOUND;
    copy(file_clipboard, p->path);
    file_cut = (int)p->cut;
    file_clip_generation = vfs_generation[n];
    return 0;
  }
  int n = vfs_lookup(file_clipboard);
  if (!file_clipboard[0] || n < 0 || vfs_generation[n] != file_clip_generation)
    return S_NOTFOUND;
  copy(p->path, file_clipboard);
  p->cut = (u32)file_cut;
  return 0;
}
int gui_user_size(int token, WindowSize* out) {
  int id = token & 255;
  if (id >= NW || user_owner[id] != (u32)token >> 8 || !windows[id].used)
    return S_BADHANDLE;
  out->width = (u32)windows[id].w;
  out->height = (u32)windows[id].h;
  return 0;
}
int gui_user_drop_zones(int token, const UiDropZone* in, u32 count) {
  int id = token & 255;
  if (id >= NW || !windows[id].used || user_owner[id] != (u32)token >> 8)
    return S_BADHANDLE;
  if (count > DROP_ZONES)
    return S_LIMIT;
  if (!count) {
    if (user_drop[id])
      page_free(user_drop[id]);
    user_drop[id] = 0;
    return 0;
  }
  DropMap* next = page_alloc();
  if (!next)
    return S_NOMEM;
  next->count = count;
  for (u32 i = 0; i < count; i++) {
    const UiDropZone* z = &in[i];
    u32 len = 0;
    while (len < 128 && z->path[len])
      len++;
    if (len == 128 || !len || z->path[0] != '/' || !z->flags ||
        (z->flags & ~3u) || z->x < 0 || z->y < 30 || z->w <= 0 || z->h <= 0 ||
        z->w > windows[id].w || z->h > windows[id].h ||
        z->x > windows[id].w - z->w || z->y > windows[id].h - z->h) {
      page_free(next);
      return S_INVALID;
    }
    int n = vfs_lookup(z->path);
    if (n < 0 || ((z->flags & DROP_TARGET) && !nodes[n].dir)) {
      page_free(next);
      return S_INVALID;
    }
    next->zone[i] =
        (DropRegion){z->x, z->y, z->w, z->h, n, vfs_generation[n], z->flags};
  }
  if (user_drop[id])
    page_free(user_drop[id]);
  user_drop[id] = next;
  return 0;
}

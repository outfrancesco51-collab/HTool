/* HTool advanced menu (C++ implementation, C API for the SDL app).
 * State/actions for the .SCS browser panel: archive format, external
 * tool status, extraction/cache, C# scripting status. The SDL app
 * renders the lines; every action maps to a real operation or a
 * declared error, never a fake button. */
#ifndef HTOOL_ADVANCED_MENU_H
#define HTOOL_ADVANCED_MENU_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    HT_MENU_ACTION_NONE = 0,
    HT_MENU_ACTION_EXTRACT,       /* extract/index current .scs */
    HT_MENU_ACTION_PROBE_TOOLS,   /* re-probe extractor/packer/7z */
    HT_MENU_ACTION_CLEAR_CACHE,   /* drop extracted cache for archive */
    HT_MENU_ACTION_RUN_SCRIPT,    /* run selected C# example/script */
    HT_MENU_ACTION_TRANSLATE_DEF, /* SII/def -> JSON via C# host */
    HT_MENU_ACTION_INSTALL_PLUGIN /* arg: "<game_dir>|confirm" */
} ht_menu_action;

typedef struct ht_advanced_menu ht_advanced_menu;

ht_advanced_menu *ht_menu_create(void);
void ht_menu_free(ht_advanced_menu *menu);
/* Point the menu at an archive/folder; detects magic + probes tools. */
void ht_menu_set_archive(ht_advanced_menu *menu, const char *path,
                         const char *search_dir);
/* Render menu as text lines (B/N panel). Returns bytes written. */
size_t ht_menu_render(const ht_advanced_menu *menu, char *out, size_t cap);
/* Execute an action; result/log in out. Returns 0 ok, <0 declared error. */
int ht_menu_execute(ht_advanced_menu *menu, int action, const char *arg,
                    char *out, size_t out_cap);
/* Extracted dir after successful EXTRACT, else empty string. */
const char *ht_menu_extracted_dir(const ht_advanced_menu *menu);

#ifdef __cplusplus
}
#endif
#endif

/*
 * game.c
 * Copyright (C) 2009-2026 Joachim de Groot <jdegroot@web.de>
 *
 * NLarn is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the
 * Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * NLarn is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#ifdef __linux__
# ifndef _GNU_SOURCE
#  define _GNU_SOURCE
# endif
#endif

#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include <glib/gstdio.h>
#include <unistd.h>

#if (defined __unix) || (defined __unix__) || (defined __APPLE__)
# include <sys/file.h>
#endif

#ifdef WIN32
# include <WinDef.h>
# include <fileapi.h>
# include <errhandlingapi.h>
# include <winbase.h>
#endif

#include <glib/gi18n.h>

#include "cJSON.h"
#include "config.h"
#include "display.h"
#include "game.h"
#include "extdefs.h"
#include "player.h"
#include "spheres.h"
#include "random.h"

#ifndef O_BINARY
# define O_BINARY 0
#endif

const guint MOBUL = 100;
const guint TIMELIMIT = 30000;

static void game_new();
static bool game_load();
static void game_items_shuffle(game *g);

/* The lock stays on a separate file across save replacement and deletion. */
static int save_lock_fd = -1;

enum { SAVE_MAX_BYTES = 64 * 1024 * 1024 };

static void print_welcome_message(bool newgame)
{
    log_add_entry(nlarn->log, newgame
                  ? _("Welcome to NLarn %s!") : _("Welcome back to NLarn %s!"),
                  nlarn_version);
    log_add_entry(nlarn->log, _("For a list of commands, press '?'."));
}

static bool game_lock_savefile(void)
{
    if (save_lock_fd >= 0)
        return true;

    g_autofree char *lock_path = g_strconcat(nlarn_savefile, ".lock", NULL);
    int fd = g_open(lock_path, O_RDWR | O_CREAT, 0600);
    if (fd < 0)
        return false;

#if (defined __unix) || (defined __unix__) || (defined __APPLE__)
    if (flock(fd, LOCK_EX | LOCK_NB) < 0)
#elif defined(WIN32)
    OVERLAPPED overlap = {0};
    HANDLE handle = (HANDLE)_get_osfhandle(fd);
    if (!LockFileEx(handle, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY,
                    0, MAXDWORD, MAXDWORD, &overlap))
#endif
    {
#if defined(WIN32)
        int error = EACCES;
#else
        int error = errno;
#endif
        close(fd);
        errno = error;
        return false;
    }

    save_lock_fd = fd;
    return true;
}

void game_init(struct game_config *config)
{
    /* allocate space for game structure */
    nlarn = g_malloc0(sizeof(game));

    if (!game_load())
    {
        /* set game parameters */
        game_difficulty(nlarn) = config->difficulty;
        game_wizardmode(nlarn) = config->wizard;

        /* restoring a save game failed - start a new game. */
        game_new();

        /* put the player into the town */
        player_map_enter(nlarn->p, game_map(nlarn, 0), false);

        /* give player knowledge of the town */
        scroll_mapping(nlarn->p, NULL);

        if (config->name && strlen(config->name) > 0)
        {
            nlarn->p->name = g_strdup(config->name);
        }

        if (config->gender)
        {
            nlarn->p->sex = parse_gender(config->gender[0]);
        }

        if (config->stats && strlen(config->stats) > 0)
        {
            config->stats[0] = g_ascii_tolower(config->stats[0]);
            nlarn->player_stats_set = player_assign_bonus_stats(
                    nlarn->p, config->stats[0]);
        }


        if (config->wizard)
        {
            log_add_entry(nlarn->log, _("Wizard mode has been activated."));
        }

    } /* end new game only settings */

    /* parse auto pick-up settings */
    if (config->auto_pickup)
    {
        parse_autopickup_settings(config->auto_pickup,
                nlarn->p->settings.auto_pickup);
    }
}

game *game_destroy(game *g)
{
    g_assert(g != NULL);

    /* everything must go */
    for (int i = 0; i < MAP_MAX; i++)
    {
        if (g->maps[i] == NULL)
        {
            /* killed early during game initialisation */
            g_free(g);
            return NULL;
        }
        map_destroy(g->maps[i]);
    }

    player_destroy(g->p);
    log_destroy(g->log);

    if (g->store_stock)
        inv_destroy(g->store_stock, false);

    if (g->monastery_stock)
        inv_destroy(g->monastery_stock, false);

    g_hash_table_destroy(g->items);
    g_hash_table_destroy(g->effects);
    g_hash_table_destroy(g->monsters);
    g_ptr_array_free(g->dead_monsters, true);

    while (g->spheres->len > 0)
        sphere_destroy(g_ptr_array_index(g->spheres, g->spheres->len - 1), g);
    g_ptr_array_free(g->spheres, true);
    g_free(g);

    return NULL;
}

/* Serialize a lookup table that maps every member of an X-macro-declared
   enum to some other integer (e.g. a shuffled "appearance" index) as a
   JSON object keyed by each member's stable enum name, rather than by its
   ordinal position. This keeps the save file valid when new members are
   inserted into the enum, instead of relying on it never changing size or
   order. */
#define SAVE_ENUM_MAPPING(save, key, arr, count, EnumType) \
    do { \
        cJSON *_map = cJSON_CreateObject(); \
        for (int _idx = 0; _idx < (count); _idx++) \
            cJSON_AddNumberToObject(_map, EnumType##_string((EnumType)_idx), (arr)[_idx]); \
        cJSON_AddItemToObject((save), (key), _map); \
    } while (0)

/* Counterpart to SAVE_ENUM_MAPPING. Entries whose name is not found (the
   enum member did not exist yet when the save was written) are left at
   their identity mapping, which cannot collide with a value carried over
   from the save since no prior entry could have been assigned it. Entries
   whose name is no longer known (the enum member has since been removed)
   are silently dropped rather than corrupting another entry. The same
   applies to the enum's _MAX sentinel, which is a known name but not a
   valid index, and to mapped values outside of the range of the array:
   these are used as indices into the tables of appearances. */
#define LOAD_ENUM_MAPPING(save, key, arr, count, EnumType) \
    do { \
        for (int _idx = 0; _idx < (count); _idx++) \
            (arr)[_idx] = _idx; \
        cJSON *_map = cJSON_GetObjectItem((save), (key)); \
        cJSON *_entry; \
        cJSON_ArrayForEach(_entry, _map) \
        { \
            EnumType _id = EnumType##_value(_entry->string); \
            if ((int)_id >= 0 && (int)_id < (count) \
                    && _entry->valueint >= 0 && _entry->valueint < (count) \
                    && strcmp(EnumType##_string(_id), _entry->string) == 0) \
                (arr)[_id] = _entry->valueint; \
        } \
    } while (0)

int game_save(game *g)
{
    struct cJSON *obj;
    display_window *win = NULL;

    g_assert(g != NULL);

    /* if the display has been initialised, show a pop-up message */
    if (display_available())
        win = display_popup(2, 2, 0, NULL, _("Saving...."), 0);

    struct cJSON *save = cJSON_CreateObject();

    cJSON_AddNumberToObject(save, "nlarn_version", SAVEFILE_VERSION);
    cJSON_AddNumberToObject(save, "time_start", g->time_start);
    cJSON_AddNumberToObject(save, "gtime", g->gtime);
    cJSON_AddNumberToObject(save, "difficulty", g->difficulty);
    cJSON_AddItemToObject(save, "rng_state", rand_serialize());

    /* maps */
    cJSON_AddItemToObject(save, "maps", obj = cJSON_CreateArray());
    for (int idx = 0; idx < MAP_MAX; idx++)
    {
        cJSON_AddItemToArray(obj, map_serialize(g->maps[idx]));
    }

    cJSON_AddItemToObject(save, "amulet_created", obj = cJSON_CreateArray());
    for (int idx = 0; idx < AM_MAX; idx++)
        if (g->amulet_created[idx])
            cJSON_AddItemToArray(obj, cJSON_CreateString(amulet_t_string(idx)));

    cJSON_AddItemToObject(save, "armour_created", obj = cJSON_CreateArray());
    for (int idx = 0; idx < AT_MAX; idx++)
        if (g->armour_created[idx])
            cJSON_AddItemToArray(obj, cJSON_CreateString(armour_t_string(idx)));

    cJSON_AddItemToObject(save, "weapon_created", obj = cJSON_CreateArray());
    for (int idx = 0; idx < WT_MAX; idx++)
        if (g->weapon_created[idx])
            cJSON_AddItemToArray(obj, cJSON_CreateString(weapon_t_string(idx)));

    if (g->cure_dianthr_created) cJSON_AddTrueToObject(save, "cure_dianthr_created");

    SAVE_ENUM_MAPPING(save, "amulet_material_mapping",
                       g->amulet_material_mapping, AM_MAX, amulet_t);

    SAVE_ENUM_MAPPING(save, "potion_desc_mapping",
                       g->potion_desc_mapping, PO_MAX, potion_t);

    SAVE_ENUM_MAPPING(save, "ring_material_mapping",
                       g->ring_material_mapping, RT_MAX, ring_t);

    SAVE_ENUM_MAPPING(save, "scroll_desc_mapping",
                       g->scroll_desc_mapping, ST_MAX, scroll_t);

    SAVE_ENUM_MAPPING(save, "book_desc_mapping",
                       g->book_desc_mapping, SP_MAX, spell_id);

    cJSON_AddItemToObject(save, "monster_genocided", obj = cJSON_CreateArray());
    for (int idx = 0; idx < MT_MAX; idx++)
        if (g->monster_genocided[idx])
            cJSON_AddItemToArray(obj, cJSON_CreateString(monster_t_string(idx)));

    if (g->wizard) cJSON_AddTrueToObject(save, "wizard");
    if (g->fullvis) cJSON_AddTrueToObject(save, "fullvis");

    /* store stock */
    if (inv_length(g->store_stock) > 0)
    {
        cJSON_AddItemToObject(save, "store_stock", inv_serialize(g->store_stock));
    }

    /* monastery stock */
    if (inv_length(g->monastery_stock) > 0)
    {
        cJSON_AddItemToObject(save, "monastery_stock", inv_serialize(g->monastery_stock));
    }

    /* storage at player's home */
    if (inv_length(g->player_home) > 0)
    {
        cJSON_AddItemToObject(save, "player_home", inv_serialize(g->player_home));
    }

    /* log */
    cJSON_AddItemToObject(save, "log", log_serialize(g->log));

    /* add player */
    cJSON_AddItemToObject(save, "player",  player_serialize(g->p));

    /* add items */
    cJSON_AddItemToObject(save, "items", obj = cJSON_CreateArray());
    g_hash_table_foreach(g->items, item_serialize, obj);

    /* add effects */
    cJSON_AddItemToObject(save, "effects", obj = cJSON_CreateArray());
    g_hash_table_foreach(g->effects, (GHFunc)effect_serialize, obj);

    /* add monsters */
    cJSON_AddItemToObject(save, "monsters", obj = cJSON_CreateArray());
    g_hash_table_foreach(g->monsters, (GHFunc)monster_serialize, obj);

    /* add spheres */
    if (g->spheres->len > 0)
    {
        cJSON_AddItemToObject(save, "spheres", obj = cJSON_CreateArray());
        g_ptr_array_foreach(g->spheres, (GFunc)sphere_serialize, obj);
    }

    /* print save game into a string */
    char *sg = cJSON_Print(save);

    /* free memory claimed by JSON structures */
    cJSON_Delete(save);

    const char *reason = NULL;
    g_autofree char *temp_path = NULL;

    if (!sg || strlen(sg) > SAVE_MAX_BYTES)
    {
        reason = _("The save data could not be prepared.");
        goto done;
    }

    if (!game_lock_savefile())
    {
        reason = strerror(errno);
        goto done;
    }

    /* Write beside the old save so the rename can replace it atomically. */
    temp_path = g_strconcat(nlarn_savefile, ".XXXXXX", NULL);
    int fd = g_mkstemp_full(temp_path, O_RDWR | O_BINARY, 0600);
    if (fd < 0)
    {
        reason = strerror(errno);
        goto done;
    }

    gzFile file = gzdopen(fd, "wb");
    if (!file)
    {
        close(fd);
        reason = _("The compressed save could not be opened.");
    }
    else
    {
        size_t length = strlen(sg);
        int written = gzwrite(file, sg, length);
        if (gzclose(file) != Z_OK || written != (int)length)
            reason = _("The compressed save could not be written.");
    }

    if (!reason && g_rename(temp_path, nlarn_savefile) != 0)
        reason = strerror(errno);

    if (reason)
        g_unlink(temp_path);

done:
    if (reason)
        log_add_entry(g->log, _("Error writing save file \"%s\": %s"),
                      nlarn_savefile, reason);
    free(sg);
    if (win)
        display_window_destroy(win);

    return reason == NULL;
}

map *game_map(game *g, guint nmap)
{
    g_assert (g != NULL && nmap < MAP_MAX);

    return g->maps[nmap];
}

void game_spin_the_wheel(game *g)
{
    map *amap;

    g_assert(g != NULL);

    /* add the player's speed to the player's movement points */
    nlarn->p->movement += player_get_speed(nlarn->p);

    /* per-map actions */
    for (int nmap = 0; nmap < MAP_MAX; nmap++)
    {
        amap = game_map(g, nmap);

        /* call map timers */
        map_timer(amap);

        /* spawn some monsters every now and then */
        if (g->gtime % (100 + nmap) == 0)
        {
            map_fill_with_life(amap);
        }
    }

    amap = game_map(nlarn, Z(g->p->pos));

    /* check if player is stuck inside a wall without walk through wall */
    if ((map_tiletype_at(amap, g->p->pos) == LT_WALL)
            && !player_effect(g->p, ET_WALL_WALK))
    {
        player_die(g->p, PD_STUCK, 0);
    }

    /* check if the player is on a deep water tile without levitation */
    if ((map_tiletype_at(amap, g->p->pos) == LT_DEEPWATER)
            && !player_effect(g->p, ET_LEVITATION))
    {
        player_die(g->p, PD_DROWNED, 0);
    }

    /* check if the player is on a lava tile without levitation */
    if ((map_tiletype_at(amap, g->p->pos) == LT_LAVA)
            && !player_effect(g->p, ET_LEVITATION))
    {
        player_die(g->p, PD_MELTED, 0);
    }

    /* deal damage cause by map tiles to player */
    damage *dam = map_tile_damage(amap, g->p->pos,
                                  player_effect(g->p, ET_LEVITATION));

    if (dam != NULL)
        player_damage_take(g->p, dam, PD_MAP, map_tiletype_at(amap, g->p->pos));

    /* move all monsters */
    g_hash_table_foreach(g->monsters, (GHFunc)monster_move, g);

    /* destroy all monsters that have been killed during this turn */
    game_remove_dead_monsters(g);

    /* move all spheres */
    spheres_move(g);

    /* calculate bank interest */
    building_bank_calc_interest(g);

    g->gtime++; /* count up the time  */
    log_set_time(g->log, g->gtime); /* adjust time for log entries */
}

void game_remove_dead_monsters(game *g)
{
    g_assert (g != NULL);

    while (g->dead_monsters->len > 0)
    {
        g_ptr_array_remove_index(g->dead_monsters, g->dead_monsters->len - 1);
    }
}

gpointer game_item_register(game *g, item *it)
{
    g_assert (g != NULL && it != NULL);

    gpointer nkey = GUINT_TO_POINTER(++g->item_max_id);
    g_hash_table_insert(g->items, nkey, it);

    return nkey;
}

void game_item_unregister(game *g, gpointer it)
{
    g_assert (g != NULL && it != NULL);

    g_hash_table_remove(g->items, it);
}

item *game_item_get(game *g, gpointer id)
{
    g_assert(g != NULL && id != NULL);

    return (item *)g_hash_table_lookup(g->items, id);
}

gpointer game_effect_register(game *g, effect *e)
{
    g_assert (g != NULL && e != NULL);

    gpointer nkey = GUINT_TO_POINTER(++g->effect_max_id);
    g_hash_table_insert(g->effects, nkey, e);

    return nkey;
}

void game_effect_unregister(game *g, gpointer e)
{
    g_assert (g != NULL && e != NULL);

    g_hash_table_remove(g->effects, e);
}

effect *game_effect_get(game *g, gpointer id)
{
    g_assert(g != NULL && id != NULL);
    return (effect *)g_hash_table_lookup(g->effects, id);
}

gpointer game_monster_register(game *g, monster *m)
{
    g_assert (g != NULL && m != NULL);

    gpointer nkey = GUINT_TO_POINTER(++g->monster_max_id);
    g_hash_table_insert(g->monsters, nkey, m);

    return nkey;
}

void game_monster_unregister(game *g, gpointer m)
{
    g_assert (g != NULL && m != NULL);

    g_hash_table_remove(g->monsters, m);
}

monster *game_monster_get(game *g, gpointer id)
{
    g_assert(g != NULL && id != NULL);
    return (monster *)g_hash_table_lookup(g->monsters, id);
}

static void game_new()
{
    /* initialize object hashes (here as they will be needed by player_new) */
    nlarn->items = g_hash_table_new(&g_direct_hash, &g_direct_equal);
    nlarn->effects = g_hash_table_new(&g_direct_hash, &g_direct_equal);
    nlarn->monsters = g_hash_table_new(&g_direct_hash, &g_direct_equal);

    /* initialize the array to store monsters that died during the turn */
    nlarn->dead_monsters = g_ptr_array_new_with_free_func(
            (GDestroyNotify)monster_destroy);

    nlarn->spheres = g_ptr_array_new();

    /* generate player */
    nlarn->p = player_new();

    /* randomize unidentified item descriptions */
    game_items_shuffle(nlarn);

    /* fill the store */
    building_dndstore_init();

    /* initialize the monastery */
    building_monastery_init();

    /* generate levels */
    for (size_t idx = 0; idx < MAP_MAX; idx++)
    {
        /* if map_new fails, it returns NULL.
           loop while no map has been generated */
        do
        {
            nlarn->maps[idx] = map_new(idx, nlarn_mazefile);
        }
        while (nlarn->maps[idx] == NULL);
    }

    /* game time handling */
    nlarn->gtime = 1;
    nlarn->time_start = time(NULL);

    /* start a new diary */
    nlarn->log = log_new();

    /* welcome message */
    print_welcome_message(true);

    log_set_time(nlarn->log, nlarn->gtime);
}

void game_load_abort(const char *fmt, ...)
{
    va_list argp;

    va_start(argp, fmt);
    gchar *reason = g_strdup_vprintf(fmt, argp);
    va_end(argp);

    /* leave curses mode, otherwise the message would not be visible */
    display_shutdown();
    g_printerr("Failed to restore save file \"%s\": %s\n",
               nlarn_savefile, reason);

    exit(EXIT_FAILURE);
}

int game_load_enum_check(const char *type, const char *name, int id,
                         const char *id_name, int max)
{
    if (name == NULL)
        game_load_abort("a value of type %s is missing or not a name.", type);

    /* The name must match the name of the value found for it exactly, as
       unknown names are mapped to the first member of the enum. */
    if (id < 0 || id >= max || strcmp(name, id_name) != 0)
        game_load_abort("\"%s\" is not a valid %s.", name, type);

    return id;
}

position game_load_position(cJSON *value, const char *what)
{
    position pos = pos_invalid;

    if (cJSON_IsNumber(value))
        pos_val(pos) = value->valueint;

    if (!pos_valid(pos))
        game_load_abort("the %s is not on the map.", what);

    return pos;
}

static bool game_load()
{
    display_window *win = NULL;

    /* The lock must cover the lookup as well as future replacements. */
    if (!game_lock_savefile())
        game_load_abort("could not lock the save file: %s", strerror(errno));

    int fd = g_open(nlarn_savefile, O_RDONLY | O_BINARY, 0);
    if (fd < 0)
    {
        if (errno == ENOENT)
            return false;
        game_load_abort("could not open the save file: %s", strerror(errno));
    }

    gzFile sg = gzdopen(fd, "rb");
    if (!sg)
    {
        close(fd);
        game_load_abort("could not open the compressed save.");
    }

    if (display_available())
        win = display_popup(2, 2, 0, NULL, _("Loading...."), 0);

    GString *data = g_string_new(NULL);
    char chunk[8192];
    int bytes;
    bool too_large = false;

    while ((bytes = gzread(sg, chunk, sizeof(chunk))) > 0)
    {
        if (data->len + bytes > SAVE_MAX_BYTES)
        {
            too_large = true;
            break;
        }
        g_string_append_len(data, chunk, bytes);
    }

    int zstatus = gzclose(sg);
    if (too_large || bytes < 0 || zstatus != Z_OK || data->len == 0)
    {
        g_string_free(data, true);
        game_load_abort("the compressed save is incomplete, unreadable, or too large.");
    }

    const char *end = NULL;
    cJSON *save = cJSON_ParseWithOpts(data->str, &end, true);
    bool parsed = cJSON_IsObject(save) && end == data->str + data->len;
    g_string_free(data, true);
    if (!parsed)
    {
        cJSON_Delete(save);
        game_load_abort("the save does not contain a complete JSON object.");
    }

    const cJSON *version = cJSON_GetObjectItem(save, "nlarn_version");
    bool compatible_version = cJSON_IsNumber(version)
        && version->valuedouble == SAVEFILE_VERSION;

    /* handle incompatible save file */
    if (!compatible_version)
    {
        /* free the memory allocated by loading the save file */
        cJSON_Delete(save);

        /* if a pop-up message has been opened, destroy it here */
        if (win != NULL)
            display_window_destroy(win);

        /* offer to delete the incompatible save game */
        if (display_get_yesno(_("Saved game could not be loaded. "
                    "Delete and start new game?"), NULL, NULL, NULL))
        {
            if (g_unlink(nlarn_savefile) != 0)
                game_load_abort("could not delete the incompatible save: %s", strerror(errno));
        }
        else
        {
            display_shutdown();
            g_printerr("Save file \"%s\" is not compatible to current version.\n",
                    nlarn_savefile);

            exit(EXIT_FAILURE);
        }

        return false;
    }

    /* restore saved game */
    nlarn->time_start = cJSON_GetObjectItem(save, "time_start")->valueint;
    nlarn->gtime = cJSON_GetObjectItem(save, "gtime")->valueint;
    nlarn->difficulty = cJSON_GetObjectItem(save, "difficulty")->valueint;
    rand_deserialize(cJSON_GetObjectItem(save, "rng_state"));

    if (cJSON_GetObjectItem(save, "wizard"))
        nlarn->wizard = true;

    if (cJSON_GetObjectItem(save, "fullvis"))
        nlarn->fullvis = true;

    /* amulet_created, armour_created, weapon_created and monster_genocided
       are stored as arrays of enum names rather than by ordinal position,
       so inserting, removing or reordering enum members does not disturb
       saves written by an older version of the game. */
    cJSON *obj = cJSON_GetObjectItem(save, "amulet_created");
    cJSON *elem;
    cJSON_ArrayForEach(elem, obj)
        ENUM_FLAG_SET_BY_NAME(nlarn->amulet_created, amulet_t, elem->valuestring);

    obj = cJSON_GetObjectItem(save, "armour_created");
    cJSON_ArrayForEach(elem, obj)
        ENUM_FLAG_SET_BY_NAME(nlarn->armour_created, armour_t, elem->valuestring);

    obj = cJSON_GetObjectItem(save, "weapon_created");
    cJSON_ArrayForEach(elem, obj)
        ENUM_FLAG_SET_BY_NAME(nlarn->weapon_created, weapon_t, elem->valuestring);

    if (cJSON_GetObjectItem(save, "cure_dianthr_created"))
        nlarn->cure_dianthr_created = true;

    LOAD_ENUM_MAPPING(save, "amulet_material_mapping",
                       nlarn->amulet_material_mapping, AM_MAX, amulet_t);

    LOAD_ENUM_MAPPING(save, "potion_desc_mapping",
                       nlarn->potion_desc_mapping, PO_MAX, potion_t);

    LOAD_ENUM_MAPPING(save, "ring_material_mapping",
                       nlarn->ring_material_mapping, RT_MAX, ring_t);

    LOAD_ENUM_MAPPING(save, "scroll_desc_mapping",
                       nlarn->scroll_desc_mapping, ST_MAX, scroll_t);

    LOAD_ENUM_MAPPING(save, "book_desc_mapping",
                       nlarn->book_desc_mapping, SP_MAX, spell_id);

    obj = cJSON_GetObjectItem(save, "monster_genocided");
    cJSON_ArrayForEach(elem, obj)
        ENUM_FLAG_SET_BY_NAME(nlarn->monster_genocided, monster_t, elem->valuestring);


    /* restore effects (have to come first) */
    nlarn->effects = g_hash_table_new(&g_direct_hash, &g_direct_equal);
    obj = cJSON_GetObjectItem(save, "effects");

    for (int idx = 0; idx < cJSON_GetArraySize(obj); idx++)
        effect_deserialize(cJSON_GetArrayItem(obj, idx), nlarn);


    /* restore items */
    nlarn->items = g_hash_table_new(&g_direct_hash, &g_direct_equal);
    obj = cJSON_GetObjectItem(save, "items");
    for (int idx = 0; idx < cJSON_GetArraySize(obj); idx++)
        item_deserialize(cJSON_GetArrayItem(obj, idx), nlarn);


    /* restore maps */
    obj = cJSON_GetObjectItem(save, "maps");
    int size = cJSON_GetArraySize(obj);
    g_assert(size == MAP_MAX);
    for (int idx = 0; idx < size; idx++)
        nlarn->maps[idx] = map_deserialize(cJSON_GetArrayItem(obj, idx));


    /* restore dnd store stock */
    obj = cJSON_GetObjectItem(save, "store_stock");
    if (obj != NULL) nlarn->store_stock = inv_deserialize(obj);

    /* restore monastery stock */
    obj = cJSON_GetObjectItem(save, "monastery_stock");
    if (obj != NULL) nlarn->monastery_stock = inv_deserialize(obj);

    /* restore storage of player's home */
    obj = cJSON_GetObjectItem(save, "player_home");
    if (obj != NULL) nlarn->player_home = inv_deserialize(obj);

    /* restore log */
    nlarn->log = log_deserialize(cJSON_GetObjectItem(save, "log"));


    /* restore player */
    nlarn->p = player_deserialize(cJSON_GetObjectItem(save, "player"));


    /* restore monsters */
    nlarn->monsters = g_hash_table_new(&g_direct_hash, &g_direct_equal);
    obj = cJSON_GetObjectItem(save, "monsters");

    for (int idx = 0; idx < cJSON_GetArraySize(obj); idx++)
        monster_deserialize(cJSON_GetArrayItem(obj, idx), nlarn);

    /* initialize the array to store monsters that died during the turn */
    nlarn->dead_monsters = g_ptr_array_new_with_free_func(
            (GDestroyNotify)monster_destroy);


    /* restore spheres */
    nlarn->spheres = g_ptr_array_new();

    if ((obj = cJSON_GetObjectItem(save, "spheres")))
    {
        for (int idx = 0; idx < cJSON_GetArraySize(obj); idx++)
            sphere_deserialize(cJSON_GetArrayItem(obj, idx), nlarn);
    }

    /* free parsed save game */
    cJSON_Delete(save);

    /* set log turn number to current game turn number */
    log_set_time(nlarn->log, nlarn->gtime);

    /* welcome message */
    print_welcome_message(false);

    /* refresh FOV */
    player_update_fov(nlarn->p);

    /* no need to define the player's stats */
    nlarn->player_stats_set = true;

    /* if a pop-up message has been opened, destroy it here */
    if (win != NULL)
        display_window_destroy(win);

    return true;
}

static void game_items_shuffle(game *g)
{
    shuffle(g->amulet_material_mapping, AM_MAX, 0);
    shuffle(g->potion_desc_mapping, PO_MAX, 1);
    shuffle(g->ring_material_mapping, RT_MAX, 0);
    shuffle(g->scroll_desc_mapping, ST_MAX, 1);
    shuffle(g->book_desc_mapping, SP_MAX, 0);
}

void game_delete_savefile()
{
    if (save_lock_fd >= 0 && g_unlink(nlarn_savefile) != 0 && errno != ENOENT)
        log_add_entry(nlarn->log, _("Could not delete the save file \"%s\": %s"),
                      nlarn_savefile, strerror(errno));
}

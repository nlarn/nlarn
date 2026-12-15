/*
 * map.c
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

#include <glib.h>
#include <stdlib.h>

#include <glib/gi18n.h>

#include "container.h"
#include "display.h"
#include "items.h"
#include "map.h"
#include "extdefs.h"
#include "random.h"
#include "sobjects.h"
#include "spheres.h"

DEFINE_ENUM(map_tile_t, MAP_TILE_TYPE_ENUM)

static int map_fill_with_stationary_objects(map *maze);
static void map_fill_with_objects(map *m);
static void map_fill_with_traps(map *m);

static void map_tile_from_char(map *m, position pos, int *num_specials, position *special, char c);
static bool map_load_from_file(map *m, const char *mazefile, guint which, position *special);
static void map_make_maze(map *m, int treasure_room);
static void map_make_maze_eat(map *m, int x, int y);
static void map_make_river(map *m, map_tile_t rivertype);
static void map_make_lake(map *m, map_tile_t laketype);
static void map_make_treasure_room(map *m, rectangle **rooms);
static int map_validate(map *m);
static void map_clear(map *m);
static void place_special_item(map *m, position npos);

const map_tile_data map_tiles[LT_MAX] =
{
    /* type         gly  color            desc           pa tr */
    { LT_NONE,      ' ', COLOURLESS,      NULL,          0, 0 },
    { LT_MOUNTAIN,  '^', GRAVEL,          N_("a mountain"),  0, 0 },
    { LT_GRASS,     '"', GRASS_GREEN,     N_("grass"),       1, 1 },
    { LT_DIRT,      '.', GREEN_BROWN,     N_("dirt"),        1, 1 },
    { LT_TREE,      '&', TREE_GREEN,      N_("a tree"),      0, 0 },
    { LT_FLOOR,     '.', GRANITE,         N_("floor"),       1, 1 },
    { LT_WATER,     '~', WATER_BLUE,      N_("water"),       1, 1 },
    { LT_DEEPWATER, '~', DEEP_SEA_BLUE,   N_("deep water"),  0, 1 },
    { LT_LAVA,      '~', LAVA,            N_("lava"),        0, 1 },
    { LT_FIRE,      '*', LUMINOUS_RED,    N_("fire"),        1, 1 },
    { LT_CLOUD,     '*', WHITE,           N_("a gas cloud"), 1, 1 },
    { LT_WALL,      '#', GRANITE,         N_("a wall"),      0, 0 },
};

/* keep track which levels have been used before */
static int map_used[MAP_MAZE_NUM + 1] = { 1, 0 };

const char *map_names[MAP_MAX] =
{
    "Town",
    "D1",
    "D2",
    "D3",
    "D4",
    "D5",
    "D6",
    "D7",
    "D8",
    "D9",
    "D10",
    "V1",
    "V2",
    "V3"
};

static bool is_town(int nlevel)
{
    return (nlevel == 0);
}

static bool is_caverns_bottom(int nlevel)
{
    return (nlevel == MAP_CMAX - 1);
}

static bool is_volcano_bottom(int nlevel)
{
    return (nlevel == MAP_MAX - 1);
}

static bool is_volcano_map(int nlevel)
{
    return (nlevel >= MAP_CMAX);
}

map *map_new(int num, const char *mazefile)
{
    bool map_loaded = false;
    position special = pos_invalid;

    map *nmap = nlarn->maps[num] = g_malloc0(sizeof(map));
    nmap->nlevel = num;

    /* create map */
    if ((num == 0) /* town is stored in file */
            || is_caverns_bottom(num) /* level 10 */
            || is_volcano_bottom(num) /* volcano level 3 */
            || (num > 1 && chance(25)))
    {
        map_loaded = map_load_from_file(nmap, mazefile, (num == 0) ? 0 : -1,
                                        &special);
        if (map_loaded && num > 0)
            map_loaded = map_fill_with_stationary_objects(nmap);

        if (!map_loaded)
        {
            if (is_town(num))
            {
                display_shutdown();
                g_printerr("%s\n", _("The town maze is missing or corrupted."));
                exit(EXIT_FAILURE);
            }

            /* Discard a failed candidate without touching spheres. */
            map_clear(nmap);
            special = pos_invalid;
        }
    }

    if (!map_loaded)
    {
        /* determine if to add treasure room */
        bool treasure_room = num > 1 && chance(25);

        /* generate random map */
        bool keep_maze = true;
        do
        {
            /* dig cave */
            map_make_maze(nmap, treasure_room);

            /* check if entire map is reachable */
            keep_maze = map_validate(nmap);
        }
        while (!keep_maze);
    }

    if (is_caverns_bottom(num) || is_volcano_bottom(num))
    {
        if (!pos_valid(special) || !map_pos_validate(nmap, special, LE_MONSTER, false))
            special = map_find_space(nmap, LE_MONSTER, false);
        if (!pos_valid(special))
            special = map_find_space(nmap, LE_GROUND, false);
        if (pos_valid(special))
            place_special_item(nmap, special);
    }

    if (num != 0)
    {
        /* hometown is not filled with crap */
        map_fill_with_objects(nmap);

        /* and not trapped */
        map_fill_with_traps(nmap);
    }

    /* add inhabitants to the map */
    map_fill_with_life(nmap);

    return nmap;
}

cJSON *map_serialize(map *m)
{
    cJSON *grid, *tile;

    cJSON *mser = cJSON_CreateObject();

    cJSON_AddNumberToObject(mser, "nlevel", m->nlevel);
    cJSON_AddNumberToObject(mser, "visited", m->visited);

    cJSON_AddItemToObject(mser, "grid", grid = cJSON_CreateArray());

    for (int y = 0; y < MAP_MAX_Y; y++)
    {
        for (int x = 0; x < MAP_MAX_X; x++)
        {
            cJSON_AddItemToArray(grid, tile = cJSON_CreateObject());

            cJSON_AddStringToObject(tile, "type",
                    map_tile_t_string(m->grid[y][x].type));

            if (m->grid[y][x].base_type > 0
                    && m->grid[y][x].base_type != m->grid[y][x].type)
            {
                cJSON_AddStringToObject(tile, "base_type",
                        map_tile_t_string(m->grid[y][x].base_type));
            }

            if (m->grid[y][x].timer)
            {
                cJSON_AddNumberToObject(tile, "timer",
                                        m->grid[y][x].timer);
            }

            if (m->grid[y][x].sobject)
            {
                cJSON_AddStringToObject(tile, "sobject",
                        sobject_t_string(m->grid[y][x].sobject));
            }

            if (m->grid[y][x].trap)
            {
                cJSON_AddStringToObject(tile, "trap",
                        trap_t_string(m->grid[y][x].trap));
            }

            if (m->grid[y][x].spill)
            {
                cJSON_AddStringToObject(tile, "spill",
                        colour_t_string(m->grid[y][x].spill));
            }

            if (m->grid[y][x].spilltime)
            {
                cJSON_AddNumberToObject(tile, "spilltime",
                                        m->grid[y][x].spilltime);
            }

            if (m->grid[y][x].m_oid)
            {
                cJSON_AddNumberToObject(tile, "monster",
                                        GPOINTER_TO_UINT(m->grid[y][x].m_oid));
            }

            if (m->grid[y][x].ilist )
            {
                cJSON_AddItemToObject(tile, "inventory",
                                      inv_serialize(m->grid[y][x].ilist));
            }
        }
    }

    return mser;
}

map *map_deserialize(cJSON *mser)
{
    map *m = g_malloc0(sizeof(map));

    m->nlevel = cJSON_GetObjectItem(mser, "nlevel")->valueint;
    m->visited = cJSON_GetObjectItem(mser, "visited")->valueint;

    cJSON *grid = cJSON_GetObjectItem(mser, "grid");

    for (int y = 0; y < MAP_MAX_Y; y++)
    {
        for (int x = 0; x < MAP_MAX_X; x++)
        {
            cJSON *tile = cJSON_GetArrayItem(grid, x + (y * MAP_MAX_X));

            /* The types are used as indices into the tables of tile,
               object and trap data, hence only accept known values. */
            cJSON *obj = cJSON_GetObjectItem(tile, "type");
            m->grid[y][x].type = SAVE_ENUM_VALUE(map_tile_t, LT_MAX,
                cJSON_GetStringValue(obj));

            obj = cJSON_GetObjectItem(tile, "base_type");
            if (obj != NULL) m->grid[y][x].base_type =
                SAVE_ENUM_VALUE(map_tile_t, LT_MAX, cJSON_GetStringValue(obj));

            obj = cJSON_GetObjectItem(tile, "timer");
            if (cJSON_IsNumber(obj) && obj->valuedouble >= 0
                    && obj->valuedouble <= G_MAXUINT32)
                m->grid[y][x].timer = (guint32)obj->valuedouble;

            obj = cJSON_GetObjectItem(tile, "sobject");
            if (obj != NULL) m->grid[y][x].sobject =
                SAVE_ENUM_VALUE(sobject_t, LS_MAX, cJSON_GetStringValue(obj));

            obj = cJSON_GetObjectItem(tile, "trap");
            if (obj != NULL) m->grid[y][x].trap =
                SAVE_ENUM_VALUE(trap_t, TT_MAX, cJSON_GetStringValue(obj));

            obj = cJSON_GetObjectItem(tile, "spill");
            if (obj != NULL) m->grid[y][x].spill =
                SAVE_ENUM_VALUE(colour_t, G_MAXINT, cJSON_GetStringValue(obj));

            obj = cJSON_GetObjectItem(tile, "spilltime");
            if (obj != NULL) m->grid[y][x].spilltime = obj->valueint;

            obj = cJSON_GetObjectItem(tile, "monster");
            if (obj != NULL) m->grid[y][x].m_oid = GUINT_TO_POINTER(obj->valueint);

            obj = cJSON_GetObjectItem(tile, "inventory");
            if (obj != NULL) m->grid[y][x].ilist = inv_deserialize(obj);
        }
    }

    return m;
}

char *map_dump(map *m, position ppos)
{
    position pos = pos_invalid;
    monster *mon;

    GString *dump = g_string_new_len(NULL, MAP_SIZE);

    Z(pos) = m->nlevel;

    for (Y(pos) = 0; Y(pos) < MAP_MAX_Y; Y(pos)++)
    {
        for (X(pos) = 0; X(pos) < MAP_MAX_X; X(pos)++)
        {
            if (pos_identical(pos, ppos))
            {
                g_string_append_c(dump, '@');
            }
            else if ((mon = map_get_monster_at(m, pos)))
            {
                g_string_append_unichar(dump, monster_glyph(mon));
            }
            else if (map_trap_at(m, pos))
            {
                g_string_append_c(dump, '^');
            }
            else if (map_sobject_at(m, pos))
            {
                g_string_append_unichar(dump, so_get_glyph(map_sobject_at(m, pos)));
            }
            else
            {
                g_string_append_unichar(dump, mt_get_glyph(map_tiletype_at(m, pos)));
            }
        }
        g_string_append_c(dump, '\n');
    }

    return g_string_free(dump, false);
}

void map_destroy(map *m)
{
    g_assert(m != NULL);

    /* destroy spheres on this level */
    for (guint idx = nlarn->spheres->len; idx > 0; idx--)
    {
        sphere *s = g_ptr_array_index(nlarn->spheres, idx - 1);
        if (Z(s->pos) == m->nlevel)
            sphere_destroy(s, nlarn);
    }

    map_clear(m);
    g_free(m);
}

static void map_clear(map *m)
{
    /* The candidate is still installed while its monsters are unregistered. */
    for (int y = 0; y < MAP_MAX_Y; y++)
        for (int x = 0; x < MAP_MAX_X; x++)
        {
            if (m->grid[y][x].m_oid != NULL) {
                monster *mon = game_monster_get(nlarn, m->grid[y][x].m_oid);

                /* I wonder why it is possible that a monster ID is stored at
                 * a position while there is no matching monster registered.
                 * This seems to occur when called by game_destroy(). */
                if (mon != NULL) monster_destroy(mon);
            }

            if (m->grid[y][x].ilist != NULL)
                inv_destroy(m->grid[y][x].ilist, true);
        }

    memset(m->grid, 0, sizeof(m->grid));
}

/* return coordinates of a free space */
position map_find_space(map *m, map_element_t element, bool dead_end)
{
    rectangle entire_map = rect_new(1, 1, MAP_MAX_X - 2, MAP_MAX_Y - 2);
    return map_find_space_in(m, entire_map, element, dead_end);
}

position map_find_space_in(map *m,
                           rectangle where,
                           map_element_t element,
                           bool dead_end)
{
    position pos = pos_invalid;
    int iteration = 0;

    g_assert (m != NULL && element < LE_MAX);

    X(pos) = rand_m_n(where.x1, where.x2);
    Y(pos) = rand_m_n(where.y1, where.y2);
    Z(pos) = m->nlevel;

    /* number of positions inside the rectangle */
    int count = (where.x2 - where.x1 + 1) * (where.y2 - where.y1 + 1);

    do
    {
        X(pos)++;

        if (X(pos) > where.x2)
        {
            X(pos) = where.x1;
            Y(pos)++;
        }

        if (Y(pos) > where.y2)
        {
            Y(pos) = where.y1;
        }

        iteration++;
    }
    while (!map_pos_validate(m, pos, element, dead_end) && (iteration <= count));

    if (iteration > count )
        pos = pos_invalid;

    return pos;
}

int *map_get_surrounding(map *m, position pos, sobject_t type)
{
    int nmove = 1;
    int *dirs = g_malloc0(sizeof(int) * GD_MAX);

    while (nmove < GD_MAX)
    {
        position p = pos_move(pos, nmove);

        if (pos_valid(p) && map_sobject_at(m, p) == type)
        {
            dirs[nmove] = true;
        }

        nmove++;
    }

    return dirs;
}

position map_find_sobject(map *m, sobject_t sobject)
{
    position pos = pos_invalid;

    g_assert(m != NULL);

    Z(pos) = m->nlevel;

    for (Y(pos) = 0; Y(pos) < MAP_MAX_Y; Y(pos)++)
        for (X(pos) = 0; X(pos) < MAP_MAX_X; X(pos)++)
            if (map_sobject_at(m, pos) == sobject)
                return pos;

    /* if we reach this point, the sobject is not on the map */
    return pos_invalid;
}

bool map_pos_validate(map *m, position pos, map_element_t element,
                          bool dead_end)
{
    g_assert(m != NULL && element < LE_MAX);

    /* if the position is invalid it is invalid for the map as well */
    if (!pos_valid(pos))
        return false;

    /* if the position is on another map it is invalid for this level */
    if (Z(pos) != m->nlevel)
        return false;

    /* make shortcut */
    map_tile *tile = map_tile_at(m, pos);

    /* check for a dead end */
    if (dead_end)
    {
        int wall_count = 0;
        position p = pos;

        /* the neighbours of a position on the edge of the map are
           outside of the map; the edge counts as a wall */
        for (Y(p) = Y(pos) -1; Y(p) < Y(pos) + 2; Y(p)++)
            for (X(p) = X(pos) -1; X(p) < X(pos) + 2; X(p)++)
                if (!pos_valid(p) || map_tiletype_at(m, p) == LT_WALL)
                    wall_count++;

        if (wall_count < 7)
        {
            /* not enclosed by walls */
            return false;
        }
    }

    switch (element)
    {
    case LE_GROUND:
        return mt_is_passable(tile->type);
        break;

    case LE_SOBJECT:
        if (mt_is_passable(tile->type) && (tile->sobject == LS_NONE))
        {
            /* find free space */
            position p = pos;

            for (Y(p) = Y(pos) -1; Y(p) < Y(pos) + 2; Y(p)++)
                for (X(p) = X(pos) -1; X(p) < X(pos) + 2; X(p)++)
                {
                    /* there is nothing beyond the edge of the map */
                    if (pos_valid(p) && map_sobject_at(m, p) != LS_NONE)
                        return false;
                }

            return true;
        }
        break;

    case LE_TRAP:
        return (mt_is_passable(tile->type)
                && (tile->sobject == LS_NONE)
                && (tile->trap == TT_NONE));
        break;

    case LE_ITEM:
        /* we can stack like mad, so we only need to check if
         * there is an open space */
        return (map_pos_passable(m, pos) && (tile->sobject == LS_NONE));
        break;

    case LE_MONSTER:
    case LE_SWIMMING_MONSTER:
    case LE_FLYING_MONSTER:
    case LE_XORN:
        /* not OK if player is standing on that tile */
        if (pos_identical(pos, nlarn->p->pos))
            return false;

        if (map_is_monster_at(m, pos))
            return false;

        return monster_valid_dest(m, pos, element);
        break;

    case LE_MAX:
        return false;
        break;

    } /* switch */

    return false;
}

int map_pos_is_visible(map *m, position s, position t)
{
    /* positions on different levels? */
    if (Z(s) != Z(t))
        return false;

    int x = X(s);
    int y = Y(s);

    int delta_x = abs(X(t) - X(s)) << 1;
    int delta_y = abs(Y(t) - Y(s)) << 1;

    /* if x1 == x2 or y1 == y2, then it does not matter what we set here */
    signed int ix = X(t) > X(s) ? 1 : -1;
    signed int iy = Y(t) > Y(s) ? 1 : -1;

    if (delta_x >= delta_y)
    {
        /* error may go below zero */
        int error = delta_y - (delta_x >> 1);

        while (x != X(t))
        {
            if (error >= 0)
            {
                if (error || (ix > 0))
                {
                    y += iy;
                    error -= delta_x;
                }
            }

            x += ix;
            error += delta_y;

            if (!mt_is_transparent(m->grid[y][x].type)
                    || !so_is_transparent(m->grid[y][x].sobject))
            {
                return false;
            }
        }
    }
    else
    {
        /* error may go below zero */
        int error = delta_x - (delta_y >> 1);

        while (y != Y(t))
        {
            if (error >= 0)
            {
                if (error || (iy > 0))
                {
                    x += ix;
                    error -= delta_y;
                }
            }

            y += iy;
            error += delta_x;

            if (!mt_is_transparent(m->grid[y][x].type)
                    || !so_is_transparent(m->grid[y][x].sobject))
            {
                return false;
            }
        }
    }

    return true;
}

GList *map_ray(map *m, position source, position target)
{
    GList *ray = NULL;
    position pos = source;

    /* Insert the source position */
    ray = g_list_append(ray, GUINT_TO_POINTER(source.val));

    int delta_x = abs(X(target) - X(source)) << 1;
    int delta_y = abs(Y(target) - Y(source)) << 1;

    /* if x1 == x2 or y1 == y2, then it does not matter what we set here */
    int inc_x = X(target) > X(source) ? 1 : -1;
    int inc_y = Y(target) > Y(source) ? 1 : -1;

    if (delta_x >= delta_y)
    {
        /* error may go below zero */
        int error = delta_y - (delta_x >> 1);

        while (X(pos) != X(target))
        {
            if (error >= 0)
            {
                if (error || (inc_x > 0))
                {
                    Y(pos) += inc_y;
                    error -= delta_x;
                }
            }

            X(pos) += inc_x;
            error += delta_y;

            /* append even the last position to the list */
            ray = g_list_append(ray, GUINT_TO_POINTER(pos.val));

            if (!map_pos_transparent(m, pos))
                break; /* stop following ray */
        }
    }
    else
    {
        /* error may go below zero */
        int error = delta_x - (delta_y >> 1);

        while (Y(pos) != Y(target))
        {
            if (error >= 0)
            {
                if (error || (inc_y > 0))
                {
                    X(pos) += inc_x;
                    error -= delta_y;
                }
            }

            Y(pos) += inc_y;
            error += delta_x;

            /* append even the last position to the list */
            ray = g_list_append(ray, GUINT_TO_POINTER(pos.val));

            if (!map_pos_transparent(m, pos))
                break; /* stop following ray */
        }
    }

    if (ray && GPOINTER_TO_UINT(g_list_last(ray)->data) != target.val)
    {
        g_list_free(ray);
        ray = NULL;
    }

    return ray;
}

bool map_trajectory(position source, position target,
                        const damage_originator * const damo,
                        trajectory_hit_sth pos_hitfun,
                        gpointer data1, gpointer data2, bool reflectable,
                        wchar_t glyph, colour_t fg, bool keep_ray)
{
    g_assert(pos_valid(source) && pos_valid(target));

    map *tmap = game_map(nlarn, Z(source));

    /* get the ray */
    GList *ray = map_ray(tmap, source, target);
    GList *iter = ray;

    /* it was impossible to get a ray for the given positions */
    if (!ray)
        return false;

    /* follow the ray to determine if it hits something */
    do
    {
        bool result = false;
        position cursor;
        pos_val(cursor) = GPOINTER_TO_UINT(iter->data);

        /* skip the source position */
        if (pos_identical(source, cursor))
            continue;

        /* the position is affected, call the callback function */
        if (pos_hitfun(iter, damo, data1, data2))
        {
            /* the callback returned that the ray if finished */
            result = true;
        }

        /* check for reflection: mirrors and the amulet of reflection */
        if (reflectable && ((map_sobject_at(tmap, cursor) == LS_MIRROR)
                || (pos_identical(cursor, nlarn->p->pos)
                            && player_effect(nlarn->p, ET_REFLECTION))))
        {
            g_list_free(ray);
            /* repaint the screen before showing the reflection, otherwise
             * the reflection wouldn't be visible! */
            display_paint_screen(nlarn->p);

            return map_trajectory(cursor, source, damo, pos_hitfun, data1,
                                  data2, false,  glyph, fg, keep_ray);
        }

        /* after checking for reflection, abort the function if the
           callback indicated success */
        if (result == true)
        {
            g_list_free(ray);
            return result;
        }

        /* show the position of the ray only when visible to the player */
        if (fov_get(nlarn->p->fv, cursor))
            display_animate_glyph(cursor, glyph, fg, keep_ray);
    }
    while ((iter = iter->next));

    /* none of the trigger functions succeeded */
    g_list_free(ray);
    return false;
}

area *map_get_obstacles(map *m, position center, int radius, bool doors)
{
    position pos = pos_invalid;
    int x, y;

    g_assert(m != NULL);

    if (!pos_valid(center))
    {
        return NULL;
    }

    area *narea = area_new(X(center) - radius, Y(center) - radius,
                           radius * 2 + 1, radius * 2 + 1);

    Z(pos) = m->nlevel;

    for (Y(pos) = Y(center) - radius, y = 0;
         Y(pos) <= Y(center) + radius;
         Y(pos)++, y++)
    {
        for (X(pos) = X(center) - radius, x = 0;
             X(pos) <= X(center) + radius;
             X(pos)++, x++)
        {
            if (!pos_valid(pos))
            {
                area_point_set(narea, x, y);
                continue;
            }
            if (doors && map_sobject_at(m, pos) == LS_CLOSEDDOOR)
                continue;
            else if (!map_pos_transparent(m, pos))
                area_point_set(narea, x, y);
        }
    }

    return narea;
}

void map_set_tiletype(map *m, area *ar, map_tile_t type, guint32 duration)
{
    position pos = pos_invalid;
    int x, y;

    g_assert (m != NULL && ar != NULL);

    position center = pos_invalid;
    X(center) = ar->start_x + ar->size_x / 2;
    Y(center) = ar->start_y + ar->size_y / 2;
    Z(center) = m->nlevel;

    Z(pos) = m->nlevel;
    for (Y(pos) = ar->start_y, y = 0;
            Y(pos) < ar->start_y + ar->size_y;
            Y(pos)++, y++)
    {
        for (X(pos) = ar->start_x, x = 0;
                X(pos) < ar->start_x + ar->size_x;
                X(pos)++, x++)
        {
            /* check if pos is inside the map */
            if (!pos_valid(pos))
                continue;

            /* if the position is marked in area set the tile to type */
            if (area_point_get(ar, x, y))
            {
                map_tile *tile = map_tile_at(m, pos);

                /* store original type if it has not been set already
                   (this can occur when casting multiple flood
                   spells on the same tile) */
                if (tile->base_type == LT_NONE)
                    tile->base_type = map_tiletype_at(m, pos);

                tile->type = type;
                /* if non-permanent, let the radius shrink with time */
                if (duration != 0)
                {
                    guint32 decay = 5 * pos_distance(pos, center);
                    tile->timer = duration > decay ? duration - decay : 1;
                }
                else
                {
                    tile->timer = 0;
                }
            }
        }
    }
}

damage *map_tile_damage(map *m, position pos, bool flying)
{
    g_assert (m != NULL && pos_valid(pos));

    switch (map_tiletype_at(m, pos))
    {
    case LT_CLOUD:
        return damage_new(DAM_ACID, ATT_NONE, 3 + rand_0n(2), DAMO_MAP, NULL);
        break;

    case LT_FIRE:
        return damage_new(DAM_FIRE, ATT_NONE, 5 + rand_0n(2), DAMO_MAP, NULL);
        break;

    case LT_WATER:
        if (flying)
            return NULL;

        return damage_new(DAM_WATER, ATT_NONE, 4 + rand_0n(2), DAMO_MAP, NULL);
        break;

    default:
        return NULL;
    }
}

char *map_inv_description(map *m, position pos, bool here, int (*ifilter)(item *))
{
    g_assert(m != NULL);
    g_assert(pos_valid(pos));
    g_assert(m->nlevel == Z(pos));

    if (inv_length_filtered(*map_ilist_at(m, pos), ifilter) > 3)
    {
        return g_strdup(here ? _("There are multiple items here.")
                             : _("There are multiple items there."));
    }

    GString *items_desc = NULL;

    for (guint idx = 0; idx < inv_length_filtered(*map_ilist_at(m, pos), ifilter); idx++)
    {
        item *it = inv_get_filtered(*map_ilist_at(m, pos), idx, ifilter);
        gchar *item_desc = item_describe(it, player_item_known(nlarn->p, it),
                                            false, false);

        if (idx > 0)
            g_string_append_printf(items_desc, _(" and %s"), item_desc);
        else
            items_desc = g_string_new(item_desc);

        g_free(item_desc);
    }

    if (items_desc != NULL)
    {
        char *description = g_strdup_printf(here ? _("You see %s here.")
                                                 : _("You see %s there."),
                                            items_desc->str);
        g_string_free(items_desc, true);

        return description;
    }

    return NULL;
}

char *map_pos_examine(position pos)
{
    map *cm = game_map(nlarn, Z(pos));
    monster *monst;
    char *tmp = NULL;
    GString *desc = g_string_new(NULL);

    g_assert(pos_valid(pos));

    const bool here = pos_identical(pos, nlarn->p->pos);

    /* describe the level tile */
    g_string_append_printf(desc, "%s. ",
            noun_phrase(mt_get_desc_raw(map_tiletype_at(cm, pos)),
                        ART_NONE, GC_NOM, false, true));

    bool has_mimic = false;
    /* add description of monster, if there is one on the tile */
    if ((monst = map_get_monster_at(cm, pos)))
    {
        if (game_wizardmode(nlarn) || monster_in_sight(monst))
        {
            tmp = monster_desc(monst);

            tmp[0] = g_ascii_toupper(tmp[0]);
            g_string_append_printf(desc, "%s. ", tmp);
            g_free(tmp);

            if (monster_unknown(monst))
                has_mimic = true;
        }
    }

    /* add message if target tile contains a stationary object */
    if (map_sobject_at(cm, pos) > LS_NONE)
    {
        g_string_append_printf(desc,
                here ? _("You see %s here. ") : _("You see %s there. "),
                noun_phrase(so_get_desc_raw(map_sobject_at(cm, pos)),
                            ART_NONE, GC_ACC, false, false));
    }

    /* add message if target tile contains a known trap */
    if (player_memory_of(nlarn->p, pos).trap)
    {
        g_string_append_printf(desc,
                here ? _("There is %s here. ") : _("There is %s there. "),
                noun_phrase(trap_description_raw(map_trap_at(cm, pos)),
                            ART_INDEF, GC_NOM, false, false));
    }

    /* add message if target tile contains items, but only if there's
       no mimic there (items don't stack correctly otherwise) */
    if (!has_mimic && inv_length(*map_ilist_at(cm, pos)) > 0)
    {
        char *inv_description = map_inv_description(cm, pos, here, NULL);
        g_string_append(desc, inv_description);
        g_free(inv_description);
    }

    return g_string_free(desc, false);
}

monster *map_get_monster_at(map *m, position pos)
{
    g_assert(m != NULL && m->nlevel == Z(pos) && pos_valid(pos));

    gpointer mid = m->grid[Y(pos)][X(pos)].m_oid;
    return (mid != NULL) ? game_monster_get(nlarn, mid) : NULL;
}

mobile_type_t map_mobile_type_at(map *m, position pos)
{
    g_assert(m != NULL && pos_valid(pos));

    if (Z(pos) != m->nlevel)
        return MOBILE_NONE;

    if (map_get_monster_at(m, pos) != NULL)
        return MOBILE_MONSTER;

    if (pos_identical(nlarn->p->pos, pos))
        return MOBILE_PLAYER;

    for (guint i = 0; i < nlarn->spheres->len; i++)
    {
        sphere *s = g_ptr_array_index(nlarn->spheres, i);
        if (pos_identical(s->pos, pos))
            return MOBILE_SPHERE;
    }

    return MOBILE_NONE;
}

void map_fill_with_life(map *m)
{
    g_assert(m != NULL);

    guint new_monster_count = rand_1n(14 + m->nlevel);

    if (m->nlevel == 0)
    {
        /* do not add an excessive amount of town people */
        new_monster_count = min(5, new_monster_count);
    }

    /* create monsters until the desired count is reached */
    while (m->mcount <= new_monster_count)
    {
        position pos = pos_invalid;

        do
        {
            pos = map_find_space(m, LE_MONSTER, false);

            if (!pos_valid(pos))
            {
                /* it seems that the map is fully crowded,
                   thus abort monster creation. */
                return;
            }
        }
        while (fov_get(nlarn->p->fv, pos));

        monster_new_by_level(pos);
    }
}

bool map_is_exit_at(map *m, position pos)
{
    g_assert (m != NULL && pos_valid(pos));

    switch (map_sobject_at(m, pos))
    {
    case LS_CAVERNS_ENTRY:
    case LS_CAVERNS_EXIT:
    case LS_ELEVATORDOWN:
    case LS_ELEVATORUP:
    case LS_STAIRSUP:
    case LS_STAIRSDOWN:
        return true;
        break;

    default:
        return false;
        break;
    }
}

void map_timer(map *m)
{
    position pos = pos_invalid;
    item_erosion_type erosion;

    g_assert (m != NULL);

    Z(pos) = m->nlevel;

    for (Y(pos) = 0; Y(pos) < MAP_MAX_Y; Y(pos)++)
    {
        for (X(pos) = 0; X(pos) < MAP_MAX_X; X(pos)++)
        {
            if (map_timer_at(m, pos))
            {
                map_tile *tile = map_tile_at(m, pos);
                tile->timer--;

                /* affect items every three turns */
                if ((tile->ilist != NULL) && (tile->timer % 5 == 0))
                {
                    switch (tile->type)
                    {
                    case LT_CLOUD:
                        erosion = IET_CORRODE;
                        break;

                    case LT_FIRE:
                        erosion = IET_BURN;
                        break;

                    case LT_WATER:
                        erosion = IET_RUST;
                        break;
                    default:
                        erosion = IET_NONE;
                        break;
                    }

                    inv_erode(&tile->ilist, erosion,
                            fov_get(nlarn->p->fv, pos), NULL);
                }

                /* reset tile type if temporary effect has expired */
                if (tile->timer == 0)
                {
                    if ((tile->type == LT_FIRE)
                            && (tile->base_type == LT_GRASS))
                    {
                        tile->base_type = LT_NONE;
                        tile->type = LT_DIRT;
                    }
                    else
                    {
                        tile->type = tile->base_type;
                    }
                }
            } /* if map_timer_at */

            if (map_spill_at(m, pos))
            {
                map_tile *tile = map_tile_at(m, pos);

                tile->spilltime--;
                if (tile->spilltime < 1)
                {
                    tile->spill = 0;
                }
            } /* map_spill_at */
        } /* for X(pos) */
    } /* for Y(pos) */
}

/* Check if there is a door at the given position, which may be outside
   of the map: the neighbours of a position on the edge of the map are. */
static bool map_door_at(map *m, position pos)
{
    if (!pos_valid(pos))
        return false;

    const sobject_t so = map_sobject_at(m, pos);

    return (so == LS_CLOSEDDOOR || so == LS_OPENDOOR);
}

/* Check if a door is enclosed at the given side: by a wall, another door
   or the edge of the map. */
static bool map_door_enclosed_at(map *m, position pos)
{
    if (!pos_valid(pos))
        return true;

    return (map_tiletype_at(m, pos) == LT_WALL) || map_door_at(m, pos);
}

wchar_t map_get_door_glyph(map *m, position pos, sobject_t door)
{
    g_assert(m != NULL && pos_valid(pos));

    /* these are not on the map for a door on the edge of the map */
    position n = pos_move(pos, GD_NORTH);
    position e = pos_move(pos, GD_EAST);
    position s = pos_move(pos, GD_SOUTH);
    position w = pos_move(pos, GD_WEST);

    /* some predefined maps have double doors, thus it is
       necessary to check for adjacent doors */

    if (door == LS_CLOSEDDOOR)
    {
        /* #-# */
        if (map_door_enclosed_at(m, e) && map_door_enclosed_at(m, w))
             return '-';

        /* #
         * |
         * # */
        if (map_door_enclosed_at(m, n) && map_door_enclosed_at(m, s))
            return '|';
    }
    else
    {
        /* #-# */
        if (map_door_at(m, e))
            return '/';

        if (map_door_at(m, w))
            return '\\';

        /* #
         * |
         * # */
        if (map_door_at(m, s))
            return '\\';

        if (map_door_at(m, n))
            return '/';
    }

    /* no idea. */
    return so_get_glyph(door);
}

display_cell map_get_tile(map *m, position pos)
{
    display_cell dc = {};

    inventory **inv = map_ilist_at(m, pos);
    const bool has_items = inv_length(*inv) > 0;

    if (map_sobject_at(m, pos))
    {
        /* draw stationary objects first */
        sobject_t ms = map_sobject_at(m, pos);
        if (ms == LS_CLOSEDDOOR || ms == LS_OPENDOOR)
            dc.glyph = map_get_door_glyph(m, pos, ms);
        else
            dc.glyph = so_get_glyph(ms);

        dc.colour = so_get_colour(ms);
        dc.reversed = has_items;
    }
    else if (has_items)
    {
        /* draw items */
        item *it;

        /* memorize the most interesting item on the tile */
        if (inv_length_filtered(*inv, item_filter_gems) > 0)
        {
            /* there's a gem in the stack */
            it = inv_get_filtered(*inv, 0, item_filter_gems);
        }
        else if (inv_length_filtered(*inv, item_filter_gold) > 0)
        {
            /* there is gold in the stack */
            it = inv_get_filtered(*inv, 0, item_filter_gold);
        }
        else
        {
            /* memorize the topmost item on the stack */
            it = inv_get(*inv, inv_length(*inv) - 1);
        }

        dc.glyph = item_glyph(it->type);
        dc.colour = item_colour(it);
        dc.reversed = (map_trap_at(m, pos)
                && player_memory_of(nlarn->p, pos).trap);

    }
    else if (map_trap_at(m, pos) && (game_fullvis(nlarn) || player_memory_of(nlarn->p, pos).trap))
    {
        /* draw traps */
        dc.colour = trap_colour(map_trap_at(m, pos));
        dc.glyph = '^';
    }
    else
    {
        /* draw tile */
        dc.colour = mt_get_colour(map_tiletype_at(m, pos));
        dc.glyph = mt_get_glyph(map_tiletype_at(m, pos));
    }

    // eventually something was spilled at the position
    if (map_spill_at(m, pos))
        dc.colour = map_spill_at(m, pos);

    return dc;
}

static int map_fill_with_stationary_objects(map *m)
{
    position pos = pos_invalid;

    /* volcano shaft up from the temple */
    if (m->nlevel == MAP_CMAX)
    {
        pos = map_find_space(m, LE_SOBJECT, true);
        if (!pos_valid(pos)) return false;
        map_sobject_set(m, pos, LS_ELEVATORUP);
    }

    /*  make the fixed objects in the maze: STAIRS */
    if (!is_town(m->nlevel) && !is_caverns_bottom(m->nlevel)
            && !is_volcano_bottom(m->nlevel))
    {
        pos = map_find_space(m, LE_SOBJECT, true);
        if (!pos_valid(pos)) return false;
        map_sobject_set(m, pos, LS_STAIRSDOWN);
    }

    if ((m->nlevel > 1) && (m->nlevel != MAP_CMAX))
    {
        pos = map_find_space(m, LE_SOBJECT, true);
        if (!pos_valid(pos)) return false;
        map_sobject_set(m, pos, LS_STAIRSUP);
    }

    /* make the random objects in the maze */
    /* 33 percent chance for an altar */
    if (chance(33))
    {
        pos = map_find_space(m, LE_SOBJECT, false);
        if (!pos_valid(pos)) return false;
        map_sobject_set(m, pos, LS_ALTAR);
    }

    /* up to three statues */
    for (guint i = 0, i_max = rand_0n(3); i < i_max; i++)
    {
        pos = map_find_space(m, LE_SOBJECT, false);
        if (!pos_valid(pos)) return false;
        map_sobject_set(m, pos, LS_STATUE);
    }

    /* up to three fountains */
    for (guint i = 0, i_max = rand_0n(3); i < i_max; i++)
    {
        pos = map_find_space(m, LE_SOBJECT, false);
        if (!pos_valid(pos)) return false;
        map_sobject_set(m, pos, LS_FOUNTAIN);
    }

    /* up to two thrones */
    for (guint i = 0, i_max = rand_0n(2); i < i_max; i++)
    {
        pos = map_find_space(m, LE_SOBJECT, false);
        if (!pos_valid(pos)) return false;
        map_sobject_set(m, pos, LS_THRONE);
    }

    /* up to two  mirrors */
    for (guint i = 0, i_max = rand_0n(2); i < i_max; i++)
    {
        pos = map_find_space(m, LE_SOBJECT, false);
        if (!pos_valid(pos)) return false;
        map_sobject_set(m, pos, LS_MIRROR);
    }

    if (m->nlevel == 5)
    {
        /* branch office of the bank */
        pos = map_find_space(m, LE_SOBJECT, true);
        if (!pos_valid(pos)) return false;
        map_sobject_set(m, pos, LS_BANK2);
    }

    return true;
}

static void map_fill_with_objects(map *m)
{
    /* up to two pieces of armour */
    for (guint i = 0, i_max = rand_0n(2); i <= i_max; i++)
    {
        map_item_add(m, item_new_by_level(IT_ARMOUR, m->nlevel));
    }

    /* up to two amulets on levels > 5 */
    if (m->nlevel > 5)
    {
        for (guint i = 0, i_max = rand_0n(2); i <= i_max; i++)
            map_item_add(m, item_new_by_level(IT_AMULET, m->nlevel));
    }

    /* up to two piles of ammunition */
    for (guint i = 0, i_max = rand_0n(2); i <= i_max; i++)
    {
        map_item_add(m, item_new_by_level(IT_AMMO, m->nlevel));
    }

    /* up to three books */
    for (guint i = 0, i_max = rand_0n(3); i <= i_max; i++)
    {
        map_item_add(m, item_new_by_level(IT_BOOK, m->nlevel));
    }

    /* up to two containers */
    for (guint i = 1, i_max = rand_0n(2); i <= i_max; i++)
    {
        /* random container type */
        item *container = item_new(IT_CONTAINER, rand_1n(CT_MAX));

        /* up to 5 items inside the container */
        for (guint j = 0, j_max = rand_0n(5); j < j_max; j++)
        {
            item_t it;

            /* prevent containers and unique items inside the container */
            /* rand_1n(IT_MAX) returns any item type: IT_NONE < type < IT_MAX */
            do
            {
                it = rand_1n(IT_MAX);
            }
            while (!item_is_desirable(it));

            inv_add(&(container->content), item_new_by_level(it, m->nlevel));
        }

        /* there is a chance that the container is trapped */
        if (chance(33))
        {
            container->cursed = true;
        }

        /* add the container to the map */
        map_item_add(m, container);
    }

    /* up to 10 piles of gold */
    for (guint i = 0, i_max = rand_0n(10); i <= i_max; i++)
    {
        /* There is nothing like a newly minted pound. */
        map_item_add(m, item_new(IT_GOLD, rand_m_n(10, (m->nlevel + 1) * 15)));
    }

    /* up to three gems */
    for (guint i = 0, i_max = rand_0n(3); i <= i_max; i++)
    {
        map_item_add(m, item_new_random(IT_GEM, false));
    }

    /* up to four potions */
    for (guint i = 0, i_max = rand_0n(4); i <= i_max; i++)
    {
        map_item_add(m, item_new_by_level(IT_POTION, m->nlevel));
    }

    /* up to three scrolls */
    for (guint i = 0, i_max = rand_0n(3); i <= i_max; i++)
    {
        map_item_add(m, item_new_by_level(IT_SCROLL, m->nlevel));
    }

    /* up to two rings */
    for (guint i = 0, i_max = rand_0n(2); i <= i_max; i++)
    {
        map_item_add(m, item_new_by_level(IT_RING, m->nlevel));
    }

    /* up to two weapons */
    for (guint i = 0, i_max = rand_0n(2); i <= i_max; i++)
    {
        map_item_add(m, item_new_by_level(IT_WEAPON, m->nlevel));
    }

} /* map_fill_with_objects */

static void map_fill_with_traps(map *m)
{
    g_assert(m != NULL);

    /* Trapdoor cannot be placed in the last caverns map and the last volcano map */
    bool trapdoor = (!is_caverns_bottom(m->nlevel)
            && !is_volcano_bottom(m->nlevel));

    for (guint count = 0, count_max = rand_0n((trapdoor ? 8 : 6)); count < count_max; count++)
    {
        position pos = map_find_space(m, LE_TRAP, false);

        /* no space left for further traps */
        if (!pos_valid(pos))
            break;

        map_trap_set(m, pos, rand_1n(trapdoor ? TT_MAX : TT_TRAPDOOR));
    }
} /* map_fill_with_traps */

/* Subroutine to make the caverns for a given map. Only walls are made. */
static void map_make_maze(map *m, int treasure_room)
{
    position pos = pos_invalid;
    rectangle **rooms = NULL;
    bool want_monster = false;

    g_assert (m != NULL);

    Z(pos) = m->nlevel;

generate:
    map_clear(m);

    for (Y(pos) = 0; Y(pos) < MAP_MAX_Y; Y(pos)++)
        for (X(pos) = 0; X(pos) < MAP_MAX_X; X(pos)++)
            map_tiletype_set(m, pos, LT_WALL);

    /* Maybe add a river or lake. */
    const map_tile_t rivertype = (is_volcano_map(m->nlevel) ? LT_LAVA : LT_DEEPWATER);

    if (m->nlevel > 1
            && (is_volcano_map(m->nlevel) ? chance(90) : chance(40)))
    {
        if (chance(70))
            map_make_river(m, rivertype);
        else
            map_make_lake(m, rivertype);

        if (m->grid[1][1].type == LT_WALL)
            map_make_maze_eat(m, 1, 1);
    }
    else
        map_make_maze_eat(m, 1, 1);

    /* add exit to town on map 1 */
    if (m->nlevel == 1)
    {
        m->grid[MAP_MAX_Y - 1][(MAP_MAX_X - 1) / 2].type = LT_FLOOR;
        m->grid[MAP_MAX_Y - 1][(MAP_MAX_X - 1) / 2].sobject = LS_CAVERNS_EXIT;
    }

    /* generate open spaces */
    int nrooms = rand_1n(3) + 3;
    if (treasure_room)
        nrooms++;

    rooms = g_malloc0(sizeof(rectangle*) * (nrooms + 1));

    for (int room = 0; room < nrooms; room++)
    {
        rooms[room] = g_malloc0(sizeof(rectangle));

        /* rand_m_n(1, 3) gives 1 or 2; rand_1n(2) would always return 1
           and thus create rooms of always the same height */
        int my = rand_1n(11) + 2;
        rooms[room]->y1 = my - rand_m_n(1, 3);
        rooms[room]->y2 = my + rand_m_n(1, 3);

        int mx;
        if (is_volcano_map(m->nlevel))
        {
            mx = rand_1n(60) + 3;
            rooms[room]->x1 = mx - rand_m_n(1, 3);
            rooms[room]->x2 = mx + rand_m_n(1, 3);

            want_monster = true;
        }
        else
        {
            mx = rand_1n(44) + 5;
            rooms[room]->x1 = mx - rand_1n(4);
            rooms[room]->x2 = mx + rand_1n(12) + 3;
        }

        for (Y(pos) = rooms[room]->y1 ; Y(pos) < rooms[room]->y2 ; Y(pos)++)
        {
            for (X(pos) = rooms[room]->x1 ; X(pos) < rooms[room]->x2 ; X(pos)++)
            {
                map_tile *tile = map_tile_at(m, pos);
                if (tile->type == rivertype)
                    continue;

                tile->type = LT_FLOOR;

                if (want_monster == true)
                {
                    monster_new_by_level(pos);
                    want_monster = false;
                }
            }
        }
    }

    /* mark the end of the rooms array */
    rooms[nrooms] = NULL;

    bool placed = map_fill_with_stationary_objects(m);

    if (placed && treasure_room)
        map_make_treasure_room(m, rooms);

    /* clean up */
    for (int room = 0; room < nrooms; room++)
        g_free(rooms[room]);

    g_free(rooms);
    if (!placed)
        goto generate;
}

/* function to eat away a filled in maze */
static void map_make_maze_eat(map *m, int x, int y)
{
    int try = 2;

    int dir = rand_1n(4);

    while (try)
    {
        switch (dir)
        {
        case 1: /* west */
            if ((x > 2) &&
                    (m->grid[y][x - 1].type == LT_WALL) &&
                    (m->grid[y][x - 2].type == LT_WALL))
            {
                m->grid[y][x - 1].type = m->grid[y][x - 2].type = LT_FLOOR;
                map_make_maze_eat(m, x - 2, y);
            }
            break;

        case 2: /* east */
            if (x < (MAP_MAX_X - 3) &&
                    (m->grid[y][x + 1].type == LT_WALL) &&
                    (m->grid[y][x + 2].type == LT_WALL))
            {
                m->grid[y][x + 1].type = m->grid[y][x + 2].type = LT_FLOOR;
                map_make_maze_eat(m, x + 2, y);
            }
            break;

        case 3: /* south */
            if ((y > 2) &&
                    (m->grid[y - 1][x].type == LT_WALL) &&
                    (m->grid[y - 2][x].type == LT_WALL))
            {
                m->grid[y - 1][x].type = m->grid[y - 2][x].type = LT_FLOOR;
                map_make_maze_eat(m, x, y - 2);
            }
            break;

        case 4: /* north */
            if ((y < MAP_MAX_Y - 3) &&
                    (m->grid[y + 1][x].type == LT_WALL) &&
                    (m->grid[y + 2][x].type == LT_WALL))
            {
                m->grid[y + 1][x].type = m->grid[y + 2][x].type = LT_FLOOR;
                map_make_maze_eat(m, x, y + 2);
            }

            break;
        };
        if (++dir > 4)
        {
            dir = 1;
            try--;
        }
    }
}

/* The river/lake creation algorithm has been copied in entirety
   from Dungeon Crawl Stone Soup, with only very slight changes. (jpeg) */
static void map_make_vertical_river(map *m, map_tile_t rivertype)
{
    gint width  = 3 + rand_0n(4);
    gint startx = 6 - width + rand_0n(MAP_MAX_X - 8);

    const gint starty = rand_1n(4);
    const gint endy   = MAP_MAX_Y - (4 - starty);
    const gint minx   = rand_1n(3);
    const gint maxx   = MAP_MAX_X - rand_1n(3);

    position pos = pos_invalid;
    Z(pos) = m->nlevel;
    for (Y(pos) = starty; Y(pos) < endy; Y(pos)++)
    {
        if (chance(33)) startx++;
        if (chance(33)) startx--;
        if (chance(50)) width++;
        if (chance(50)) width--;

        if (width < 2) width = 2;
        if (width > 6) width = 6;

        for (X(pos) = startx; X(pos) < startx + width; X(pos)++)
        {
            if (X(pos) > minx && X(pos) < maxx && chance(99))
                map_tiletype_set(m, pos, rivertype);
        }
    }
}

static void map_make_river(map *m, map_tile_t rivertype)
{
    if (chance(20))
    {
        map_make_vertical_river(m, rivertype);
        return;
    }

    gint width  = 3 + rand_0n(4);
    gint starty = 10 - width + rand_0n(MAP_MAX_Y - 12);

    const gint startx = rand_1n(7);
    const gint endx   = MAP_MAX_X - (7 - startx);
    const gint miny   = rand_1n(3);
    const gint maxy   = MAP_MAX_Y - rand_1n(3);

    position pos = pos_invalid;
    Z(pos) = m->nlevel;
    for (X(pos) = startx; X(pos) < endx; X(pos)++)
    {
        if (chance(33)) starty++;
        if (chance(33)) starty--;
        if (chance(50)) width++;
        if (chance(50)) width--;

        /* sanity checks */
        if (starty < 2) starty = 2;
        if (starty > maxy) starty = maxy;
        if (width < 2) width = 2;
        if (width > 6) width = 6;

        for (Y(pos) = starty; Y(pos) < starty + width; Y(pos)++)
        {
            if (Y(pos) > miny && Y(pos) < maxy && chance(99))
                map_tiletype_set(m, pos, rivertype);
        }
    }
}

static void map_make_lake(map *m, map_tile_t laketype)
{
    gint x1 = 5 + rand_0n(MAP_MAX_X - 30);
    gint y1 = 3 + rand_0n(MAP_MAX_Y - 15);
    gint x2 = x1 + 4 + rand_0n(16);
    gint y2 = y1 + 4 + rand_0n(5);

    position pos = pos_invalid;
    Z(pos) = m->nlevel;
    for (Y(pos) = y1; Y(pos) < y2; Y(pos)++)
    {
        if (Y(pos) <= 1 || Y(pos) >= MAP_MAX_Y - 1)
            continue;

        if (chance(50))  x1 += rand_0n(3);
        if (chance(50))  x1 -= rand_0n(3);
        if (chance(50))  x2 += rand_0n(3);
        if (chance(50))  x2 -= rand_0n(3);

        if (Y(pos) - y1 < (y2 - y1) / 2)
        {
            x2 += rand_0n(3);
            x1 -= rand_0n(3);
        }
        else
        {
            x2 -= rand_0n(3);
            x1 += rand_0n(3);
        }

        for (X(pos) = x1; X(pos) < x2 ; X(pos)++)
        {
            if (X(pos) <= 1 || X(pos) >= MAP_MAX_X - 1)
                continue;

            if (chance(99))
                map_tiletype_set(m, pos, laketype);
        }
    }
}

static void place_special_item(map *m, position npos)
{
    map_tile *tile = map_tile_at(m, npos);

    switch (m->nlevel)
    {
    case MAP_CMAX - 1: /* the amulet of larn */
        inv_add(&tile->ilist, item_new(IT_AMULET, AM_LARN));

        monster_new(
                MT_DEMONLORD_I + rand_0n(min(game_difficulty(nlarn), 7)),
                npos, NULL);
        break;

    case MAP_MAX - 1: /* potion of cure dianthroritis */
        inv_add(&tile->ilist, item_new(IT_POTION, PO_CURE_DIANTHR));
        monster_new(MT_DEMON_PRINCE, npos, NULL);
        break;

    default:
        /* plain level, add neither monster nor item */
        break;
    }
}

static void map_tile_from_char(map *m, position pos, int *num_specials, position *special, char c)
{
    map_tile *tile = map_tile_at(m, pos);

    /* floor is the default */
    tile->type = LT_FLOOR;

    switch (c)
    {

    case '^': /* mountain */
        tile->type = LT_MOUNTAIN;
        break;

    case '"': /* grass */
        tile->type = LT_GRASS;
        break;

    case '.': /* dirt */
        tile->type = LT_DIRT;
        break;

    case '&': /* tree */
        tile->type = LT_TREE;
        break;

    case '~': /* deep water */
        tile->type = LT_DEEPWATER;
        break;

    case '=': /* lava */
        tile->type = LT_LAVA;
        break;

    case '#': /* wall */
        tile->type =  LT_WALL;
        break;

    case '_': /* altar */
        tile->sobject = LS_ALTAR;
        break;

    case '+': /* door */
        tile->sobject = LS_CLOSEDDOOR;
        break;

    case 'O': /* caverns entrance */
        tile->sobject = LS_CAVERNS_ENTRY;
        break;

    case 'I': /* elevator */
        tile->sobject = LS_ELEVATORDOWN;
        break;

    case 'H': /* home */
        tile->sobject = LS_HOME;
        break;

    case 'D': /* dnd store */
        tile->sobject = LS_DNDSTORE;
        break;

    case 'T': /* trade post */
        tile->sobject = LS_TRADEPOST;
        break;

    case 'L': /* LRS */
        tile->sobject = LS_LRS;
        break;

    case 'S': /* school */
        tile->sobject = LS_SCHOOL;
        break;

    case 'B': /* bank */
        tile->sobject = LS_BANK;
        break;

    case 'M': /* monastery */
        tile->sobject = LS_MONASTERY;
        break;

    case '!': /* potion of cure dianthroritis, eye of larn */
        if ((*num_specials)-- == 0)
            *special = pos;
        break;

    case 'm': /* random monster */
        monster_new_by_level(pos);
        break;

    case 'o': /* random item */
        {
            item_t it;
            /* rand_1n(IT_MAX) returns any item type: IT_NONE < type < IT_MAX */
            do {
                it = rand_1n(IT_MAX);
            } while (it == IT_CONTAINER);

            inv_add(&tile->ilist, item_new_by_level(it, m->nlevel));
        }
        break;
    };
}

/*
 *  function to read in a maze from a data file
 *
 *  Format of maze data file:
 *  For each maze:  MAP_MAX_Y + 1 lines (MAP_MAX_Y used)
 *                  MAP_MAX_X characters per line
 *
 *  Special characters in maze data file:
 *
 *      #   wall
 *      +   door
 *      m   random monster
 *      !   potion of cure dianthroritis, or the amulet of larn, as appropriate
 *      o   random object
 */
static bool map_load_from_file(map *m, const char *mazefile, guint which, position *special)
{
    position pos;       /* current position on map */
    int map_num = 0;    /* number of selected map */
    gchar *content = NULL;

    /* slurp maze file */
    if (!g_file_get_contents(mazefile, &content, NULL, NULL))
    {
        return false;
    }

    /* roll the dice: which map? */
    if (which <= MAP_MAX_MAZE_NUM)
    {
        map_num = which;
    }
    else
    {
        int tries = 0;
        do
        {
            /* any maze but the town: 1 .. MAP_MAX_MAZE_NUM;
               rand_1n(n) returns values below n */
            map_num = rand_1n(MAP_MAX_MAZE_NUM + 1);
        }
        while (map_used[map_num] && ++tries < 100);

        map_used[map_num] = true;
    }

    /* Split content by line */
    gchar **lines = g_strsplit(content, "\n", -1);
    g_free(content);

    guint num_lines = g_strv_length(lines);
    /* every map consists of MAP_MAX_Y lines + 1 blank line */
    guint start_line = map_num * (MAP_MAX_Y + 1);

    /* validate file */
    if (start_line + MAP_MAX_Y > num_lines)
    {
        g_strfreev(lines);
        return false;
    }

    for (guint y = 0; y < MAP_MAX_Y; y++)
    {
        if (strlen(lines[start_line + y]) < MAP_MAX_X)
        {
            g_strfreev(lines);
            return false;
        }
    }

    // Sometimes flip the maps. (Never the town)
    bool flip_vertical   = (map_num > 0 && chance(50));
    bool flip_horizontal = (map_num > 0 && chance(50));

    /* replace which of 3 '!' with a special item? (if appropriate) */
    int spec_count = rand_0n(3);

    Z(pos) = m->nlevel;
    for (Y(pos) = 0; Y(pos) < MAP_MAX_Y; Y(pos)++)
    {
        gchar *line = lines[start_line + Y(pos)];

        for (X(pos) = 0; X(pos) < MAP_MAX_X; X(pos)++)
        {
            position map_pos = pos;
            if (flip_vertical)
                X(map_pos) = MAP_MAX_X - X(pos) - 1;
            if (flip_horizontal)
                Y(map_pos) = MAP_MAX_Y - Y(pos) - 1;

            map_tile_from_char(m, map_pos, &spec_count, special, line[X(pos)]);
        }
    }

    g_strfreev(lines);

    /* Fall back to generation for a map without any passable tile. */
    if (!pos_valid(map_find_space(m, LE_GROUND, false)))
        return false;

    return true;
}

/*
 * function to make a treasure room on a map
 */
static void map_make_treasure_room(map *m, rectangle **rooms)
{
    position pos = pos_invalid, npos = pos_invalid;
    sobject_t mst;

    int nrooms = 0; /* count of available rooms */

    /* There's nothing to do if there are no rooms. */
    if (rooms == NULL) { return; }

    /* determine number of rooms */
    while(rooms[nrooms] != NULL) { nrooms++; }

    /* choose a room to turn into a treasure room */
    int room = rand_0n(nrooms);

    /* sanity check */
    if (rooms[room] == NULL) { return; }

    Z(pos) = Z(npos) = m->nlevel;

    for (Y(pos) = rooms[room]->y1; Y(pos) <= rooms[room]->y2; Y(pos)++)
    {
        for (X(pos) = rooms[room]->x1; X(pos) <= rooms[room]->x2; X(pos)++)
        {
            if ( (Y(pos) == rooms[room]->y1)
                    || (Y(pos) == rooms[room]->y2)
                    || (X(pos) == rooms[room]->x1)
                    || (X(pos) == rooms[room]->x2) )
            {
                /* if we are on the border of a room, make wall */
                map_tiletype_set(m, pos, LT_WALL);
            }
            else
            {
                /* make sure there's floor here */
                map_tiletype_set(m, pos, LT_FLOOR);

                /* create loot */
                item *itm = item_new_random(IT_GOLD, false);
                inv_add(map_ilist_at(m, pos), itm);

                /* create a monster */
                monster_new_by_level(pos);
            }

            /* now clear out interior */
            if ((mst = map_sobject_at(m, pos)))
            {
                int success = false;
                do
                {
                    npos = map_find_space(m, LE_SOBJECT, false);

                    /* nowhere to move the object to: leave it in place */
                    if (!pos_valid(npos))
                        break;

                    if (!pos_in_rect(npos, *rooms[room]))
                    {
                        /* pos is outside of room */
                        map_sobject_set(m, npos, mst);
                        map_sobject_set(m, pos, LS_NONE);

                        success = true;
                    }
                }
                while (!success);
            } /* if map_sobject_at() */
        } /* for x */
    } /* for y */

    /* Place the door on the treasure room: in one of the four walls, but
       never in a corner. Note that rand_0n(n) returns 0 .. n - 1 and
       rand_m_n(m, n) returns m .. n - 1. */
    if (rand_0n(2))
    {
        /* horizontal: in the top or the bottom wall */
        X(pos) = rand_m_n(rooms[room]->x1 + 1, rooms[room]->x2);

        /* a door in a top wall right below the edge of the map
           would lead nowhere */
        Y(pos) = (rand_0n(2) && rooms[room]->y1 > 1)
            ? rooms[room]->y1
            : rooms[room]->y2;
    }
    else
    {
        /* vertical: in the left or the right wall */
        X(pos) = rand_0n(2) ? rooms[room]->x1 : rooms[room]->x2;
        Y(pos) = rand_m_n(rooms[room]->y1 + 1, rooms[room]->y2);
    }

    map_tiletype_set(m, pos, LT_FLOOR);
    map_sobject_set(m, pos, LS_CLOSEDDOOR);
}

/* verify that every space on the map can be reached */
static int map_validate(map *m)
{
    position pos = pos_invalid;
    int connected = true;
    area *floodmap = NULL;
    area *obsmap = area_new(0, 0, MAP_MAX_X, MAP_MAX_Y);

    Z(pos) = m->nlevel;

    /* generate an obstacle map */
    for (Y(pos) = 0; Y(pos) < MAP_MAX_Y; Y(pos)++)
        for (X(pos) = 0; X(pos) < MAP_MAX_X; X(pos)++)
            if (!map_pos_passable(m, pos)
                    && (map_sobject_at(m, pos) != LS_CLOSEDDOOR))
            {
                area_point_set(obsmap, X(pos), Y(pos));
            }

    /* get position of entrance */
    switch (m->nlevel)
    {
        /* caverns entrance */
    case 1:
        pos = map_find_sobject(m, LS_CAVERNS_EXIT);
        break;

        /* volcano entrance */
    case MAP_CMAX:
        pos = map_find_sobject(m, LS_ELEVATORUP);
        break;

    default:
        pos = map_find_sobject(m, LS_STAIRSDOWN);
        break;
    }

    if (!pos_valid(pos))
        pos = map_find_sobject(m, LS_STAIRSUP);
    if (!pos_valid(pos))
    {
        area_destroy(obsmap);
        return false;
    }

    /* flood fill the maze starting at the entrance */
    floodmap = area_flood(obsmap, X(pos), Y(pos));

    /* compare flooded area with obstacle map */
    for (Y(pos) = 0; Y(pos) < MAP_MAX_Y; Y(pos)++)
    {
        for (X(pos) = 0; X(pos) < MAP_MAX_X; X(pos)++)
        {
            int pp = map_pos_passable(m, pos);
            int cd = (map_sobject_at(m, pos) == LS_CLOSEDDOOR);

            /* point should be set on floodmap if it is passable */
            if (area_point_get(floodmap, X(pos), Y(pos)) != (pp || cd))
            {
                connected = false;
                break;
            }
        }

        if (!connected)
            break;
    }

    area_destroy(floodmap);

    return connected;
}

/* subroutine to put an item onto an empty space */
void map_item_add(map *m, item *what)
{
    position pos = map_find_space(m, LE_ITEM, false);

    if (!pos_valid(pos))
    {
        /* there is no space left on the map: discard the item */
        item_destroy(what);
        return;
    }

    inv_add(map_ilist_at(m, pos), what);
}

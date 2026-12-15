/*
 * spheres.c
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

#include <glib/gi18n.h>

#include "game.h"
#include "extdefs.h"
#include "random.h"
#include "spheres.h"

static sphere *sphere_at(const game *g, position pos, const sphere *s);
static void sphere_hit_player(const game *g, sphere *s);
static void sphere_kill_monster(sphere *s, monster *m);
static void sphere_hit_sphere(const game *g, sphere *s, sphere *other);

sphere *sphere_new(const position pos, player *owner, const int lifetime)
{
    sphere *s = g_malloc0(sizeof(sphere));

    s->pos = pos;
    s->owner = owner;

    s->dir = rand_1n(GD_MAX);

    /* prevent spheres hanging around */
    if (s->dir == GD_CURR)
        s->dir++;

    s->lifetime = lifetime;

    return s;
}

void sphere_destroy(sphere *s, const game *g)
{
    g_assert(s != NULL);

    g_ptr_array_remove_fast(g->spheres, s);
    g_free(s);
}

void sphere_serialize(const sphere *s, cJSON *root)
{
    cJSON *sval;

    cJSON_AddItemToArray(root, sval = cJSON_CreateObject());

    cJSON_AddNumberToObject(sval, "dir", s->dir);
    cJSON_AddNumberToObject(sval, "lifetime", s->lifetime);
    cJSON_AddNumberToObject(sval, "pos", pos_val(s->pos));

    if (!s->owner)
        cJSON_AddFalseToObject(sval, "owner");
}

void sphere_deserialize(const cJSON *serialized, const game *g)
{
    sphere *s = g_malloc0(sizeof(sphere));

    /* The sphere is moved into this direction; pos_move() only accepts
       real directions. A sphere never stays where it is, see sphere_new(). */
    const cJSON *dir = cJSON_GetObjectItem(serialized, "dir");
    if (!cJSON_IsNumber(dir) || dir->valueint <= GD_NONE
            || dir->valueint >= GD_MAX || dir->valueint == GD_CURR)
    {
        game_load_abort("the direction of a sphere is not valid.");
    }

    s->dir = dir->valueint;
    s->lifetime = cJSON_GetObjectItem(serialized, "lifetime")->valueint;
    s->pos = game_load_position(cJSON_GetObjectItem(serialized, "pos"),
                                "position of a sphere");

    if (!cJSON_GetObjectItem(serialized, "owner"))
        s->owner = g->p;

    g_ptr_array_add(g->spheres, s);
}

static void sphere_move(sphere *s, game *g)
{
    int tries = 0;
    monster *m;

    g_assert(s != NULL && g != NULL);

    if (!s->lifetime || --s->lifetime == 0)
        return;

    map *smap = game_map(g, Z(s->pos));

    /* try to move sphere into its direction */
    direction dir = s->dir;
    position new_pos = pos_move(s->pos, dir);

    /* if the new position does not work, try to find another one */
    while ((!pos_valid(new_pos) || !map_pos_passable(smap, new_pos))
            && (tries < GD_MAX))
    {
        dir++;

        if (dir == GD_CURR)
            dir++;

        if (dir == GD_MAX)
            dir = 1;

        new_pos = pos_move(s->pos, dir);
        tries++;
    }

    /* new position has been found, save it and the direction */
    if (tries < GD_MAX)
    {
        s->dir = dir;
        s->pos = new_pos;
    }
    /* otherwise stand still */

    /* A sphere can hit the player even if nobody owns it. */
    if (pos_identical(s->pos, g->p->pos))
    {
        sphere_hit_player(g, s);
        return;
    }

    /* check if a monster is located at the sphere's position */
    if ((m = map_get_monster_at(smap, s->pos)))
    {
        /* demons dispel spheres */
        if (monster_flags(m, DEMON))
        {
            if (monster_in_sight(m))
            {
                log_add_entry(nlarn->log, _("%s dispels the sphere!"),
                        monster_get_name_art(m, ART_DEF, GC_NOM, true));
            }

            s->lifetime = 0;

            return;
        }

        /* disenchantress cancels sphere */
        if (monster_type(m) == MT_DISENCHANTRESS)
        {
            if (monster_in_sight(m))
            {
                log_add_entry(nlarn->log,
                        "The %s causes cancellation of the sphere!",
                        monster_name(m));
            }

            s->lifetime = 0;

            return;
        }

        /* kill monster */
        sphere_kill_monster(s, m);

        return;
    }

    /* check if another sphere is located at the same position */
    sphere *other;
    if ((other = sphere_at(g, s->pos, s)))
    {
        sphere_hit_sphere(g, s, other);
    }
}

void spheres_move(game *g)
{
    /* A collision can retire either the current sphere or another one. */
    for (guint idx = 0; idx < g->spheres->len; idx++)
        sphere_move(g_ptr_array_index(g->spheres, idx), g);

    for (guint idx = g->spheres->len; idx > 0; idx--)
    {
        sphere *s = g_ptr_array_index(g->spheres, idx - 1);
        if (!s->lifetime)
            sphere_destroy(s, g);
    }
}

static sphere *sphere_at(const game *g, const position pos, const sphere *s)
{
    for (guint idx = 0; idx < g->spheres->len; idx++)
    {
        sphere *cs = g_ptr_array_index(g->spheres, idx);

        if (s != cs && cs->lifetime && pos_identical(cs->pos, pos))
            return cs;
    }

    return NULL;
}

static void sphere_hit_player(const game *g, sphere *s)
{
    log_add_entry(nlarn->log, _("You are hit by a sphere of annihilation!"));

    if (player_effect(g->p, ET_CANCELLATION))
    {
        /* cancellation protects from spheres */
        log_add_entry(nlarn->log,
                "As the cancellation takes effect, you "
                "hear a great earth shaking blast!");

        s->lifetime = 0;

        effect *e = player_effect_get(g->p, ET_CANCELLATION);
        player_effect_del(g->p, e);
    }
    else
    {
        player_die(g->p, PD_SPHERE, 0);
    }
}

static void sphere_kill_monster(sphere *s, monster *m)
{
    g_assert(s != NULL && m != NULL);

    if (monster_in_sight(m))
    {
        log_add_entry(nlarn->log,
                "The sphere of annihilation hits the %s.",
                monster_name(m));
    }

    /* xp for killing the monster */
    const int mexp = monster_exp(m);

    monster *monster = monster_damage_take(m,
        damage_new(DAM_MAGICAL, ATT_MAGIC, 2000, DAMO_SPHERE, s));

    if (!monster && s->owner)
    {
        /* the monster has been killed, grant experience */
        player_exp_gain(s->owner, mexp);
    }
}

static void sphere_hit_sphere(const game *g, sphere *s, sphere *other)
{
    if (fov_get(g->p->fv, s->pos))
    {
        log_add_entry(nlarn->log,
                "Two spheres of annihilation collide! "
                "You hear a great earth shaking blast!");
    }
    else if(Z(g->p->pos) == Z(s->pos))
    {
        /* The player is on the same level as the spheres */
        log_add_entry(nlarn->log, _("You hear a great earth shaking blast!"));
    }

    /* show the explosion site on the floor */
    const int radius = 3;
    map *smap = game_map(nlarn, Z(s->pos));
    area *obstacles = map_get_obstacles(smap, s->pos, radius, false);
    area *explosion = area_new_circle_flooded(s->pos, radius, obstacles);

    position pos;
    Z(pos) = smap->nlevel;

    damage *dam = damage_new(DAM_PHYSICAL, ATT_BREATH, (int)rand_m_n(25,50), DAMO_SPHERE, s);
    monster *m;
    bool player_hit = false;

    for (int y = 0; y < explosion->size_y; y++) {
        for (int x = 0; x < explosion->size_x; x++) {
            if (area_point_get(explosion, x, y)) {
                X(pos) = explosion->start_x + x;
                Y(pos) = explosion->start_y + y;
                map_spill_set(smap, pos, COSMETIC_MAUVE);

                /* hit living creatures on the affected positions */
                if ((m = map_get_monster_at(smap, pos))) {
                    monster_damage_take(m, damage_copy(dam));
                }

                if (pos_identical(pos, g->p->pos))
                    player_hit = true;
            }
        }
    }
    area_destroy(explosion);
    s->lifetime = 0;
    other->lifetime = 0;

    /* Lethal player damage can end the game without returning here. */
    if (player_hit)
        player_damage_take(g->p, dam, PD_SPHERE, 0);
    else
        damage_free(dam);
}

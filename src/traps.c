/*
 * traps.c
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

#include "colours.h"
#include "effects.h"
#include "game.h"
#include "extdefs.h"
#include "player.h"
#include "random.h"
#include "traps.h"

DEFINE_ENUM(trap_t, TRAP_TYPE_ENUM)

const trap_data traps[TT_MAX] =
{
    /*
        trap type - effect type - glyph colour
        trigger chance - effect chance - base damage
        description
        player trigger message
        effect message
        monster trigger message
    */
    {
        TT_NONE, ET_NONE, COLOURLESS,
        0, 0, 0,
        NULL,
        NULL,
        NULL,
        NULL,
    },
    {
        TT_ARROW, ET_POISON, CLAM_SHELL,
        75, 50, 10,
        N_("arrow trap"),
        N_("You are hit by an arrow."),
        N_("The arrow was poisoned."),
        N_("%s is hit by an arrow."),
    },
    {
        TT_DART, ET_POISON, LIGHT_SLATE_BLUE,
        75, 50, 5,
        N_("dart trap"),
        N_("You are hit by a dart."),
        N_("The dart was poisoned."),
        N_("%s is hit by a dart."),
    },
    {
        TT_TELEPORT, ET_NONE, OPERA_MAUVE,
        55, 0, 0,
        N_("teleport trap"),
        N_("Zaaaappp! You've been teleported!"),
        NULL,
        N_("%s has been teleported away."),
    },
    {
        TT_PIT, ET_TRAPPED, GREEN_BROWN,
        80, 100, 6,
        N_("pit"),
        N_("You fall into a pit!"),
        NULL,
        N_("%s falls into a pit."),
    },
    {
        TT_SPIKEDPIT, ET_POISON, GREEN_BROWN,
        80, 60, 12,
        N_("pit full of spikes"),
        N_("You fall into a pit full of spikes!"),
        NULL,
        N_("%s falls into a pit full of spikes."),
    },
    {
        TT_SLEEPGAS, ET_SLEEP, LIGHT_FUCHSIA,
        75, 100, 0,
        N_("sleeping gas trap"),
        N_("A cloud of gas engulfs you."),
        NULL,
        N_("%s is engulfed in a cloud of gas."),
    },
    {
        TT_MANADRAIN, ET_NONE, PALE_RED,
        75, 0, 0,
        N_("magic energy drain trap"),
        N_("You feel your magical energy drained away!"),
        NULL,
        NULL,
    },
    {
        TT_TRAPDOOR, ET_NONE, ELM_BROWN_RED,
        75, 0, 5,
        N_("trapdoor"),
        N_("You fall through a trap door!"),
        NULL,
        N_("%s falls through a trap door!"),
    },
};

static int modified_effect_chance(trap_t trap, effect_t et, int level)
{
    const int base_chance = trap_effect_chance(trap);
    if (et == ET_POISON && level < 5)
    {
        /* lower poison chance in early levels */
        return (base_chance * level / 5);
    }

    return base_chance;
}

int player_trap_trigger(player *p, trap_t trap, int force)
{
    /* additional time of turn, if any */
    int ttime = 0;

    const int dex = player_get_dex(p);

    /* chance to trigger the trap on target tile */
    int possibility = trap_chance(trap);

    /* the value of the player's burden effect */
    int bval = player_effect(p, ET_BURDENED);

    if (player_memory_of(p, p->pos).trap == trap)
    {
        // Dex decreases the chance of triggering a known trap.
        if (dex >= 22)
            possibility = 0;
        else
            possibility = (22 - dex)/2;
    }

    /* Check if the player triggers the trap.
       Being burdened increases the chance due to clumsy movement.
       Ensure the value does not exceed 100 for very burdened players. */
    if (force || chance(min(100, possibility + bval)))
    {
        /* log the trap's triggered message */
        log_add_entry(nlarn->log, trap_p_message(trap));

        /* refresh player's knowledge of trap */
        player_memory_of(p, p->pos).trap = trap;

        if (trap_damage(trap))
        {
            /* deal more damage the deeper the dungeon
               level and if the player is burdened */
            damage *dam = damage_new(DAM_PHYSICAL, ATT_NONE,
                    rand_1n(trap_damage(trap) + bval) + Z(p->pos),
                    DAMO_TRAP, NULL);

            player_damage_take(p, dam, PD_TRAP, trap);
        }

        switch (trap)
        {
        case TT_TRAPDOOR:
            ttime += player_map_enter(p, game_map(nlarn, Z(p->pos) + 1), true);
            break;

        case TT_TELEPORT:
        {
            position npos = map_find_space(game_map(nlarn, Z(p->pos)),
                                           LE_MONSTER, false);

            /* stay put if there is no free space on the entire map */
            if (pos_valid(npos))
                p->pos = npos;
        }
            break;

        case TT_MANADRAIN:
            if (p->mp > 1)
            {
                p->mp -= rand_1n(p->mp / 2);
            }
            break;

        default:
            if (trap == TT_SPIKEDPIT)
            {
                const trap_t trap2 = TT_PIT;

                if (trap_effect(trap2)
                        && chance(modified_effect_chance(trap2, trap_effect(trap2),
                                  Z(p->pos))))
                {
                    /* display message if there is one */
                    if (trap_e_message(trap2))
                        log_add_entry(nlarn->log, trap_e_message(trap2));

                    player_effect_add(p, effect_new(trap_effect(trap2)));
                }
            }

            /* if there is an effect on the trap add it to player's effects. */
            if (trap_effect(trap)
                    && chance(modified_effect_chance(trap,
                            trap_effect(trap),Z(p->pos))))
            {
                /* display message if there is one */
                if (trap_e_message(trap))
                {
                    log_add_entry(nlarn->log, trap_e_message(trap));
                }

                player_effect_add(p, effect_new(trap_effect(trap)));
            }
        }
    }
    /* not triggering */
    else if (player_memory_of(p, p->pos).trap == trap)
    {
        log_add_entry(nlarn->log, _("You evade the %s."), trap_description(trap));
    }
    else if (dex > 12 && chance((dex-12)/2))
    {
        /* detect the trap despite not setting it off */
        log_add_entry(nlarn->log, _("You notice there's a %s here!"),
                      trap_description(trap));
        player_memory_of(p, p->pos).trap = trap;
    }

    return ttime;
}

monster *monster_trap_trigger(monster *m)
{
    g_assert (m != NULL);

    /* the trap */
    trap_t trap = map_trap_at(monster_map(m), monster_pos(m));

    /* flying monsters are only affected by sleeping gas traps */
    if ((monster_flags(m, FLY) || monster_effect(m, ET_LEVITATION))
        && (trap != TT_SLEEPGAS))
    {
        return m;
    }

    /* return if the monster has not triggered the trap */
    if (!chance(trap_chance(trap)))
    {
        return m;
    }

    if (trap_m_message(trap) != NULL && monster_in_sight(m))
    {
        log_add_entry(nlarn->log, trap_m_message(trap),
                      monster_get_name_art(m, ART_DEF, GC_NOM, true));

        /* set player's knowledge of trap */
        player_memory_of(nlarn->p, monster_pos(m)).trap = trap;
    }

    /* monster triggered the trap */
    switch (trap)
    {
    case TT_TRAPDOOR:
        monster_level_enter(m, game_map(nlarn, Z(monster_pos(m)) + 1));
        break;

    case TT_TELEPORT:
    {
        position npos = map_find_space(monster_map(m), LE_MONSTER, false);

        /* stay put if there is no free space on the entire map */
        if (pos_valid(npos))
            monster_pos_set(m, monster_map(m), npos);
    }
        break;

    case TT_SPIKEDPIT:
    {
        const trap_t trap2 = TT_PIT;

        if (trap_effect(trap2) && chance(trap_effect_chance(trap2)))
        {
            monster_effect_add(m, effect_new(trap_effect(trap2)));
        }
    }
    // intentional fall-through

    default:
        /* if there is an effect on the trap add it to the
         * monster's list of effects. */
        if (trap_effect(trap))
        {
            (void)monster_effect_add(m, effect_new(trap_effect(trap)));
        }
    } /* switch (trap) */

    /* inflict damage caused by the trap */
    if (trap_damage(trap))
    {
        damage *dam = damage_new(DAM_PHYSICAL, ATT_NONE,
                rand_1n(trap_damage(trap)), DAMO_TRAP, NULL);

        m = monster_damage_take(m, dam);
    }

    return m;
}

guint trap_disarm(struct player *p)
{
    map *cmap = game_map(nlarn, Z(p->pos));
    trap_t tt = map_trap_at(cmap, p->pos);
    bool magical_trap = (tt == TT_TELEPORT || tt == TT_MANADRAIN);

    if (tt == TT_NONE)
    {
        log_add_entry(nlarn->log, _("There is no trap here."));
        return 0;
    }

    if (tt == TT_PIT || tt == TT_SPIKEDPIT)
    {
        log_add_entry(nlarn->log, _("How do you think you can disable a %s? "
                "Fill it with rubble?"), trap_description(tt));

        return 0;
    }

    /* determine the player's chance to disable the trap */
    gint64 prop = ((100 - trap_chance(tt)) / 10) + (gint64)p->level;

    if (magical_trap)
    {
        prop += player_get_int(p);
    }
    else
    {
        prop += player_get_dex(p);
    }

    /* Disarming traps is supposed to be tricky. */
    prop /= 2;

    /* Determine the number of turns required to disable the trap. */
    guint turns = trap_chance(tt) / 5;

    if (!player_make_move(p, turns, true, _("disabling the %s"),
                trap_description(tt)))
        return 0;

    if (chance(prop))
    {
        log_add_entry(nlarn->log, magical_trap
                ? _("You manage to dispel the %s!")
                : _("You manage to disarm the %s!"),
                trap_description(tt));

        map_trap_set(cmap, p->pos, TT_NONE);
        player_memory_of(p, p->pos).trap = TT_NONE;

        /* arrow traps may drop some arrows */
        if (tt == TT_ARROW && chance(34))
        {
            item *arrows = item_new(IT_AMMO, AMT_ARROW);
            arrows->count = rand_1n(6);
            inv_add(map_ilist_at(cmap, p->pos), arrows);
        }
    }
    else if (chance(trap_chance(tt)))
    {
        /* player has triggered the trap */
        log_add_entry(nlarn->log, _("You accidentally trigger the %s."),
                trap_description(tt));
        return player_trap_trigger(p, tt, true);
    }
    else
    {
        log_add_entry(nlarn->log, _("You fail to disarm the %s."),
                trap_description(tt));
    }

    return 0;
}

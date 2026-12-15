/*
 * potions.c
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
#include "display.h"
#include "game.h"
#include "extdefs.h"
#include "player.h"
#include "potions.h"
#include "random.h"

DEFINE_ENUM(potion_t, POTION_TYPE_ENUM)

const potion_data potions[PO_MAX] =
{
    /* id               name                                 effect             price  store_stock */
    { PO_WATER,         NC_("potion", "holy water"),         ET_NONE,             500, 0 },
    { PO_SLEEP,         NC_("potion", "sleep"),              ET_SLEEP,             50, 0 },
    { PO_HEAL,          NC_("potion", "healing"),            ET_INC_HP,           100, 0 },
    { PO_INC_LEVEL,     NC_("potion", "raise level"),        ET_INC_LEVEL,        500, 0 },
    { PO_INC_RND,       NC_("potion", "increase ability"),   ET_INC_RND,           50, 0 },
    { PO_INC_STR,       NC_("potion", "gain strength"),      ET_INC_STR,          100, 0 },
    { PO_LEARNING,      NC_("potion", "learning"),           ET_INC_INT,           50, 0 },
    { PO_INC_WIS,       NC_("potion", "gain wisdom"),        ET_INC_WIS,           50, 0 },
    { PO_INC_CON,       NC_("potion", "sturdiness"),         ET_INC_CON,          100, 0 },
    { PO_RECOVERY,      NC_("potion", "recovery"),           ET_NONE,             200, 0 },
    { PO_DIZZINESS,     NC_("potion", "dizziness"),          ET_DIZZINESS,        100, 0 },
    { PO_OBJ_DETECT,    NC_("potion", "object detection"),   ET_NONE,             100, 2 },
    { PO_MON_DETECT,    NC_("potion", "monster detection"),  ET_DETECT_MONSTER,   100, 2 },
    { PO_AMNESIA,       NC_("potion", "forgetfulness"),      ET_NONE,             100, 0 },
    { PO_BLINDNESS,     NC_("potion", "blindness"),          ET_BLINDNESS,         50, 0 },
    { PO_CONFUSION,     NC_("potion", "confusion"),          ET_CONFUSION,         50, 0 },
    { PO_HEROISM,       NC_("potion", "heroism"),            ET_HEROISM,          500, 0 },
    { PO_GIANT_STR,     NC_("potion", "giant strength"),     ET_INC_STR,          200, 0 },
    { PO_FIRE_RES,      NC_("potion", "fire resistance"),    ET_RESIST_FIRE,      200, 0 },
    { PO_TRE_DETECT,    NC_("potion", "treasure finding"),   ET_NONE,             100, 1 },
    { PO_MAX_HP,        NC_("potion", "instant healing"),    ET_MAX_HP,           500, 0 },
    { PO_INC_MP,        NC_("potion", "power"),              ET_INC_MP,           200, 5 },
    { PO_POISON,        NC_("potion", "poison"),             ET_POISON,            50, 0 },
    { PO_SEE_INVISIBLE, NC_("potion", "see invisible"),      ET_INFRAVISION,      200, 1 },
    { PO_LEVITATION,    NC_("potion", "levitation"),         ET_LEVITATION,       200, 0 },
    { PO_CURE_DIANTHR,  NC_("potion", "cure dianthroritis"), ET_NONE,           10000, 0 },
};

static int potion_with_effect(struct player *p, item *potion);
static int potion_amnesia(struct player *p, item *potion);
static int potion_detect_item(struct player *p, item *potion);
static int potion_recovery(struct player *p, item *potion);
static int potion_holy_water(player *p, item *potion);
static int potion_poison_weapon(player *p, item *potion);

struct potion_obfuscation_s
{
    const char* desc;
    const colour_t fg;
}
potion_obfuscation[PO_MAX] =
{
    { NC_("potion", "clear"),          ICE_COLD_GREEN,  },
    { NC_("potion", "bubbly"),         MANGO_ORANGE,    },
    { NC_("potion", "clotted"),        NATURE_APRICOT,  },
    { NC_("potion", "smoky"),          ASH_GREY,        },
    { NC_("potion", "milky"),          BUTTER,          },
    { NC_("potion", "fizzy"),          AQUAMARINE,      },
    { NC_("potion", "murky"),          GLADIOLA_BLUE,   },
    { NC_("potion", "effervescent"),   AZUL,            },
    { NC_("potion", "dark"),           GRAVEL,          },
    { NC_("potion", "turbid"),         CLAM_SHELL,      },
    { NC_("potion", "mucilaginous"),   TEALISH_GREEN,   },
    { NC_("potion", "gluey"),          BRINK_PINK,      },
    { NC_("potion", "gooey"),          PALE_PURPLE,     },
    { NC_("potion", "coagulated"),     PALE_OAK,        },
    { NC_("potion", "white"),          WHITE,           },
    { NC_("potion", "red"),            LUMINOUS_RED,    },
    { NC_("potion", "blue"),           BRIGHT_BLUE,     },
    { NC_("potion", "green"),          LIME_JUICE_GREEN },
    { NC_("potion", "yellow"),         SULFUR_YELLOW,   },
    { NC_("potion", "orange"),         LUMINOUS_ORANGE, },
    { NC_("potion", "polychrome"),     FRESH_GREEN,     },
    { NC_("potion", "dichroic"),       PERSIAN_PINK,    },
    { NC_("potion", "tricoloured"),    CANDY_PINK,      },
    { NC_("potion", "black"),          BALTIC_SEA,      },
    { NC_("potion", "turquoise"),      TURQUOISE_BLUE,  },
    { NC_("potion", "foaming"),        FRESH_GREEN,     },
};

char *potion_desc(potion_t potion_id)
{
    g_assert(potion_id < PO_MAX);
    return (char *)g_dpgettext2(NULL, "potion",
            potion_obfuscation[nlarn->potion_desc_mapping[potion_id]].desc);
}

colour_t potion_colour(potion_t potion_id)
{
    g_assert(potion_id < PO_MAX);
    return potion_obfuscation[nlarn->potion_desc_mapping[potion_id]].fg;
}

item_usage_result potion_quaff(struct player *p, item *potion)
{
    item_usage_result result = { false, false };

    // These potions aren't drunk.
    bool drunk = !(potion->id == PO_CURE_DIANTHR || potion->id == PO_WATER
                   || potion->id == PO_POISON);

    if (potion->cursed && potion->blessed_known)
    {
        log_add_entry(nlarn->log, drunk
                ? _("You'd rather not drink this cursed potion.")
                : _("You'd rather not use this cursed potion."));
        return result;
    }

    /* prepare item description */
    gchar *description = item_describe(potion, player_item_known(p, potion),
                                       true, potion->count == 1);

    log_add_entry(nlarn->log, drunk ? _("You drink %s.") : _("You use %s."),
                  description);

    /* try to complete quaffing the potion */
    if (!player_make_move(p, 2, true,
                          drunk ? _("drinking %s") : _("using %s"), description))
    {
        /* the action has been aborted */
        g_free(description);
        return result;
    }

    g_free(description);

    /* the potion has successfully been quaffed */
    result.used_up = true;

    if (potion->cursed)
    {
        damage *dam = damage_new(DAM_POISON, ATT_NONE, rand_1n(p->hp),
                                 DAMO_ITEM, NULL);

        log_add_entry(nlarn->log, _("The potion is foul!"));

        log_add_entry(nlarn->log, _("You spit gore!"));
        player_damage_take(p, dam, PD_CURSE, potion->type);
    }
    else
    {
        effect *e;

        switch (potion->id)
        {
        case PO_AMNESIA:
            result.identified = potion_amnesia(p, potion);
            break;

        case PO_OBJ_DETECT:
        case PO_TRE_DETECT:
            result.identified = potion_detect_item(p, potion);
            break;

        case PO_WATER:
            result.identified = true;
            result.used_up = potion_holy_water(p, potion);
            break;

        case PO_POISON:
            result.identified = true;
            result.used_up = potion_poison_weapon(p, potion);
            break;

        case PO_RECOVERY:
            result.identified = potion_recovery(p, potion);
            break;

        case PO_MAX_HP:
            result.identified = potion_with_effect(p, potion);

            // Potions of instant healing can cure poisoning and sickness
            if ((e = player_effect_get(nlarn->p, ET_SICKNESS)))
            {
                player_effect_del(nlarn->p, e);
                result.identified = true;
            }
            if ((e = player_effect_get(nlarn->p, ET_POISON)))
            {
                player_effect_del(nlarn->p, e);
                result.identified = true;
            }
            break;

        case PO_SEE_INVISIBLE:
            // The potion of see invisible can cure blindness,
            // but then doesn't grant invisibility.
            if ((e = player_effect_get(nlarn->p, ET_BLINDNESS)))
            {
                player_effect_del(nlarn->p, e);
                result.identified = true;
            } else {
                result.identified = potion_with_effect(p, potion);
            }
            break;

        case PO_CURE_DIANTHR:
            log_add_entry(nlarn->log, _("You really want to keep the potion for your daughter."));
            result.used_up = false;
            break;

        default:
            result.identified = potion_with_effect(p, potion);
            break;
        }
    }

    if (result.used_up)
    {
        /* increase number of potions quaffed */
        p->stats.potions_quaffed++;
    }

    return result;
}

static int potion_with_effect(struct player *p, item *potion)
{
    int identified = true;

    g_assert(p != NULL && potion != NULL);

    if (potion_effect(potion) > ET_NONE)
    {
        effect *eff = effect_new(potion_effect(potion));
        /* allow referencing the effect back to the potion */
        eff->item = potion->oid;

        /* silly potion of giant strength */
        if (potion->id == PO_GIANT_STR)
        {
            eff->turns = divert(250, 20);
            eff->amount = 10;
        }

        // Blessed potions last longer or have a stronger effect.
        // And yes, this also holds for bad effects!
        if (potion->blessed)
        {
            if (eff->turns > 1)
                eff->turns *= 2;
            else
                eff->amount *= 2;
        }

        /* this has to precede player_effect_add() as eff might be destroyed
           (e.g. potion of sleep) */
        if (!effect_get_msg_start(eff))
            identified = false;

        player_effect_add(p, eff);
    }

    return identified;
}

static int potion_amnesia(player *p, item *potion __attribute__((unused)))
{
    position pos = pos_invalid;

    g_assert (p != NULL);

    /* set position's level to player's position */
    Z(pos) = Z(p->pos);

    for (Y(pos) = 0; Y(pos) < MAP_MAX_Y; Y(pos)++)
    {
        for (X(pos) = 0; X(pos) < MAP_MAX_X; X(pos)++)
        {
            player_memory_of(p, pos).type = LT_NONE;
            player_memory_of(p, pos).sobject = LS_NONE;
            player_memory_of(p, pos).item = IT_NONE;
            player_memory_of(p, pos).trap = TT_NONE;
        }
    }

    log_add_entry(nlarn->log, _("You stagger for a moment..."));

    return true;
}

static int potion_detect_item(player *p, item *potion)
{
    position pos = pos_invalid;
    int count = 0; /* count detected items */
    inventory *inv;

    g_assert(p != NULL && potion != NULL);

    Z(pos) = Z(p->pos);
    map *pmap = game_map(nlarn, Z(pos));

    for (Y(pos) = 0; Y(pos) < MAP_MAX_Y; Y(pos)++)
    {
        for (X(pos) = 0; X(pos) < MAP_MAX_X; X(pos)++)
        {
            bool found_item = false;
            if ((inv = *map_ilist_at(pmap, pos)))
            {
                for (guint idx = 0; idx < inv_length(inv); idx++)
                {
                    item *it = inv_get(inv, idx);

                    if (potion->id == PO_TRE_DETECT)
                    {
                        if ((it->type == IT_GOLD) || (it->type == IT_GEM))
                        {
                            player_memory_of(p, pos).item = it->type;
                            player_memory_of(p, pos).item_colour = item_colour(it);
                            found_item = true;
                            count++;
                            break;
                        }
                    }
                    else
                    {
                        if ((it->type != IT_GOLD) && (it->type != IT_GEM))
                        {
                            player_memory_of(p, pos).item = it->type;
                            player_memory_of(p, pos).item_colour = item_colour(it);
                            found_item = true;
                            count++;
                            break;
                        }
                    }
                }
            }

            /* blessed potions also detect items carried by monsters */
            if (!found_item && potion->blessed)
            {
                monster *m = map_get_monster_at(pmap, pos);

                if (m == NULL)
                    continue;

                int item_type = IT_NONE;
                if (potion->id == PO_TRE_DETECT)
                {
                    if (monster_is_carrying_item(m, IT_GEM))
                        item_type = IT_GEM;
                    else if (monster_is_carrying_item(m, IT_GOLD))
                        item_type = IT_GOLD;
                }
                else
                {
                    for (item_t type = IT_AMULET; type < IT_MAX; type++)
                    {
                        if (type == IT_GOLD || type == IT_GEM)
                            continue;

                        if (monster_is_carrying_item(m, type))
                        {
                            item_type = type;
                            break;
                        }
                    }
                }

                if (item_type != IT_NONE)
                {
                    /* colour these differently from items that
                       don't move around */

                    player_memory_of(p, pos).item = item_type;
                    player_memory_of(p, pos).item_colour = DOVE_GREY;
                    count++;
                }
            }
        }
    }

    if (pmap->nlevel == 5 && potion->id == PO_TRE_DETECT)
    {
        pos = map_find_sobject(pmap, LS_BANK2);
        if (pos_valid(pos))
            player_memory_of(p, pos).sobject = LS_BANK2;
    }

    if (count && (potion->id == PO_TRE_DETECT))
    {
        log_add_entry(nlarn->log, _("You sense the presence of treasure."));
    }
    else if (count && (potion->id == PO_OBJ_DETECT))
    {
        log_add_entry(nlarn->log, _("You sense the presence of objects."));
    }

    return count;
}

static int potion_recovery(player *p, item *potion __attribute__((unused)))
{
    g_assert (p != NULL);

    bool success = false;
    effect *e;

    for (effect_t et = ET_DEC_CON; et <= ET_DEC_WIS; et++)
    {
        if ((e = player_effect_get(p, et)))
        {
            player_effect_del(p, e);
            success = true;
        }
    }
    if ((e = player_effect_get(p, ET_DIZZINESS)))
    {
        player_effect_del(p, e);
        success = true;
    }

    if (success)
        log_add_entry(nlarn->log, _("You feel more capable."));

    return success;
}

static int potion_holy_water(player *p, item *potion __attribute__((unused)))
{
    g_assert (p != NULL);

    if (inv_length_filtered(p->inventory, item_filter_nonblessed) == 0)
    {
        /* player has no cursed items */
        log_add_entry(nlarn->log, _("You're not carrying any items in need of a "
                                  "blessing."));
        return false;
    }

    item *it = display_inventory(_("Choose an item to bless"), p, &p->inventory,
                                 NULL, false, false, false, item_filter_nonblessed);

    if (it != NULL)
    {
        // Get the description before blessing the item.
        gchar *buf = item_describe_gc(it, player_item_known(p, it),
                                      false, true, GC_NOM);

        if (it->blessed)
        {
            it->blessed_known = true;
            log_add_entry(nlarn->log, it->count == 1
                          ? _("Nothing happens. Apparently, %s was "
                              "already blessed.")
                          : _("Nothing happens. Apparently, %s were "
                              "already blessed."), buf);

            g_free(buf);

            /* the gained knowledge may allow merging with another stack */
            player_item_remerge(p, it);
            return true;
        }

        buf[0] = g_ascii_toupper(buf[0]);

        log_add_entry(nlarn->log, it->count == 1
                      ? _("%s glows in a white light.")
                      : _("%s glow in a white light."), buf);

        g_free(buf);

        if (it->cursed)
            it->cursed = false;
        else if (!it->blessed)
            it->blessed = true;

        /* the state change may allow merging with another stack */
        player_item_remerge(p, it);

        return true;
    }
    return false;
}

static int potion_poison_weapon(player *p, item *potion __attribute__((unused)))
{
    g_assert (p != NULL);

    if (inv_length_filtered(p->inventory, item_filter_poisonable) == 0)
    {
        log_add_entry(nlarn->log,
                      _("You're not carrying a weapon that could be poisoned."));
        return false;
    }

    item *it = display_inventory(_("Choose a weapon to poison"), p, &p->inventory,
                                 NULL, false, false, false, item_filter_poisonable);

    if (it != NULL)
    {
        gchar *buf = item_describe(it, player_item_known(p, it), false, true);

        log_add_entry(nlarn->log, _("You coat %s with poison."), buf);

        g_free(buf);

        it->charges = 5;
        it->charge_source = SP_MAX; /* non-spell source */

        return true;
    }
    return false;
}

bool potion_pos_hit(const GList *traj,
    const damage_originator *damo __attribute__((unused)),
    gpointer data1,
    gpointer data2 __attribute__((unused)))
{
    item *potion = (item *)data1;
    position pos; pos_val(pos) = GPOINTER_TO_UINT(traj->data);
    map *pmap = game_map(nlarn, Z(pos));
    map_tile_t mtt = map_tiletype_at(pmap, pos);
    sobject_t mst = map_sobject_at(pmap, pos);
    monster *m = map_get_monster_at(pmap, pos);

    /* get the description of the potion */
    gchar *desc = item_describe_gc(potion,
            player_item_known(nlarn->p, potion), true, true, GC_NOM);
    /* upper case first letter of the description */
    desc[0] = g_ascii_toupper(desc[0]);

    if (mst > LS_NONE && !so_is_passable(mst))
    {
        /* The potion hit a sobject. */
        log_add_entry(nlarn->log, _("%s shatters at %s."),
                      desc, noun_phrase(so_get_desc_raw(mst), ART_NONE,
                                        GC_DAT, false, false));

        map_spill_set(pmap, pos, potion_colour(potion->id));
    }
    else if (!map_pos_passable(pmap, pos))
    {
        /* The potion hit a wall or something similar. */
        log_add_entry(nlarn->log, (mtt <= LT_FLOOR
                      ? _("%s shatters on the %s.")
                      : _("%s splashes into the %s.")), desc,
                      noun_phrase(mt_get_desc_raw(mtt), ART_NONE,
                                  (mtt <= LT_FLOOR) ? GC_DAT : GC_ACC,
                                  false, false));

        if (mtt <= LT_FLOOR)
        {
            map_spill_set(pmap, pos, potion_colour(potion->id));
        }
    }
    else if (m != NULL)
    {
        /* there is a monster at the position the potion might have hit */
        if (!chance(combat_chance_player_to_monster_hit(nlarn->p, m, false)))
        {
            g_free(desc);
            return false;
        }

        log_add_entry(nlarn->log, _("%s shatters on the %s."),
                  desc, monster_get_name(m));

        if (potion_effect(potion))
            monster_effect_add(m, effect_new(potion_effect(potion)));

        if (potion->id == PO_WATER && potion->blessed && monster_flags(m, UNDEAD))
        {
            /* this is supposed to hurt really nasty */
            log_add_entry(nlarn->log, _("Smoke emerges where %s pours over the %s."),
                          desc, monster_get_name(m));

            damage *dam = damage_new(DAM_PHYSICAL, ATT_TOUCH, rand_1n(monster_hp(m) + 1),
                                     DAMO_PLAYER, nlarn->p);

            monster_damage_take(m, dam);
        }
    }
    else if (pos_identical(nlarn->p->pos, pos))
    {
        /* TODO: potion hit the player */
    }
    else
    {
        /* the potion passed unhindered */
        g_free(desc);
        return false;
    }

    item_destroy(potion);
    g_free(desc);

    return true;
}

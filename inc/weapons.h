/*
 * weapons.h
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

#ifndef WEAPONS_H
#define WEAPONS_H

#include <libintl.h>

#include "enumFactory.h"
#include "grammar.h"
#include "items.h"

typedef enum ammo_class
{
    AMMO_SLING,
    AMMO_BOW,
    AMMO_CROSSBOW,
    AMMO_MAX
} ammo_class;

#define AMMO_TYPE_ENUM(AMMO_TYPE) \
    AMMO_TYPE(AMT_STONE,) \
    AMMO_TYPE(AMT_SBULLET,) \
    AMMO_TYPE(AMT_OARROW,) \
    AMMO_TYPE(AMT_ARROW,) \
    AMMO_TYPE(AMT_BOLT,) \
    AMMO_TYPE(AMT_MAX,)

DECLARE_ENUM(ammo_t, AMMO_TYPE_ENUM)

typedef struct ammo_data
{
    ammo_t type;
    const char *name;
    ammo_class ac;
    int damage;
    int accuracy;
    int material;
    int weight;
    int price;
    unsigned
    obtainable: 1;
} ammo_data;

typedef enum weapon_class
{
    WC_MELEE,   /* melee weapon */
    WC_RANGED,  /* ranged weapon */
    WC_MAX
} weapon_class;

#define WEAPON_TYPE_ENUM(WEAPON_TYPE) \
    WEAPON_TYPE(WT_ODAGGER,) \
    WEAPON_TYPE(WT_DAGGER,) \
    WEAPON_TYPE(WT_SLING,) \
    WEAPON_TYPE(WT_OSHORTSWORD,) \
    WEAPON_TYPE(WT_SHORTSWORD,) \
    WEAPON_TYPE(WT_ESHORTSWORD,) \
    WEAPON_TYPE(WT_OSPEAR,) \
    WEAPON_TYPE(WT_SPEAR,) \
    WEAPON_TYPE(WT_ESPEAR,) \
    WEAPON_TYPE(WT_OBOW,) \
    WEAPON_TYPE(WT_BOW,) \
    WEAPON_TYPE(WT_CLUB,) \
    WEAPON_TYPE(WT_MACE,) \
    WEAPON_TYPE(WT_FLAIL,) \
    WEAPON_TYPE(WT_BATTLEAXE,) \
    WEAPON_TYPE(WT_CROSSBOW,) \
    WEAPON_TYPE(WT_LONGSWORD,) \
    WEAPON_TYPE(WT_ELONGSWORD,) \
    WEAPON_TYPE(WT_2SWORD,) \
    WEAPON_TYPE(WT_SWORDSLASHING,) \
    WEAPON_TYPE(WT_LANCEOFDEATH,) \
    WEAPON_TYPE(WT_VORPALBLADE,) \
    WEAPON_TYPE(WT_SLAYER,) \
    WEAPON_TYPE(WT_SUNSWORD,) \
    WEAPON_TYPE(WT_BESSMAN,) \
    WEAPON_TYPE(WT_MAX,)

DECLARE_ENUM(weapon_t, WEAPON_TYPE_ENUM)

typedef struct weapon_data
{
    weapon_t type;
    const char *name;
    const char *short_name;
    weapon_class wc;    /* weapon class */
    ammo_class ammo;    /* required class of ammunition for ranged weapons */
    int damage;         /* weapon's base damage */
    int accuracy;       /* weapon accuracy */
    int material;       /* material type from item_materials */
    int weight;         /* used to determine inventory weight and if item can be thrown */
    int price;          /* base price in the shops */
    bool
        twohanded: 1,   /* needs two hands */
        unique: 1,      /* unique */
        article: 1,     /* needs an article in the description */
        obtainable: 1,  /* available in the shop */
        throwable: 1;   /* can be thrown */
} weapon_data;

/* forward declarations */
struct player;

/* external vars */
extern const ammo_data ammos[AMT_MAX];
extern const char *ammo_class_name[AMMO_MAX];
extern const weapon_data weapons[WT_MAX];

/* functions */
/**
 * Fire the wielded ranged weapon.
 *
 * @param p the player
 * @param target the position to fire at; when invalid, the player is
 *               prompted to choose a target interactively.
 * @return the number of turns elapsed
 */
int  weapon_fire(struct player *p, position target);
void weapon_swap(struct player *p);
bool weapon_throw_pos_hit(const GList *traj, const damage_originator *damo,
    gpointer data1, gpointer data2);

/**
 * Trajectory hit callback shared by the player's and monsters' ranged
 * attacks: rolls to hit, deals damage of the appropriate type (an
 * unconditional hit when a monster's shot passes through another
 * monster's square), and drops or destroys the spent ammunition exactly
 * like a player-fired shot would.
 *
 * @param traj the trajectory up to the current position
 * @param damo the originator of the shot
 * @param data1 the shooter's weapon (item*)
 * @param data2 the single piece of ammunition being fired (item*)
 * @return true if the shot hit something and stops, false otherwise
 */
bool weapon_shoot_hit(const GList *traj, const damage_originator *damo,
    gpointer data1, gpointer data2);

/**
 * @brief Return a shortened description of a given weapon
 *
 * @param weapon a weapon
 * @param available_space The maximum length of the returned string
 * @return a newly allocated string that must be g_free()'d
 */
char *weapon_shortdesc(item *weapon, guint available_space);

/**
 * Returns the percentual chance that the given weapon type
 * can instantly kill the given monster type.
 *
 * @param wt A weapon_t
 * @param mt A monster_t
 * @return The percentual instant-kill chance (0-100).
 */
int weapon_instakill_chance(weapon_t wt, monster_t mt);

static inline int ammo_base_damage(const item *ammo)
{
    g_assert(ammo->id < AMT_MAX);
    return ammos[ammo->id].damage;
}

static inline int ammo_damage(const item *ammo)
{
    int dmg = ammo_base_damage(ammo)
              + item_condition_bonus(ammo);

    /* even the worst ammo will not heal monsters */
    return max(0, dmg);
}

static inline int ammo_base_accuracy(const item *ammo)
{
    g_assert(ammo->id < AMT_MAX);
    return ammos[ammo->id].accuracy;
}

static inline int ammo_accuracy(const item *ammo)
{
    return ammo_base_accuracy(ammo) + item_condition_bonus(ammo);
}

static inline int weapon_base_damage(const item *weapon)
{
    g_assert(weapon->id < WT_MAX);
    return weapons[weapon->id].damage;
}

static inline int weapon_damage(const item *weapon)
{
    int dmg = weapon_base_damage(weapon)
              + item_condition_bonus(weapon);

    /* even the worst weapon will not heal monsters */
    return max(1, dmg);
}

static inline int weapon_base_acc(const item *weapon)
{
    g_assert(weapon->id < WT_MAX);
    return weapons[weapon->id].accuracy;
}

static inline int weapon_acc(const item *weapon)
{
    return weapon_base_acc(weapon) + item_condition_bonus(weapon);
}

/* macros */
#define ammo_name_raw(itm)      (gettext(ammos[(itm)->id].name))
#define ammo_name(itm)          (noun_phrase(ammo_name_raw(itm), \
                                 ART_NONE, GC_NOM, false, false))
#define ammo_name_pl(itm)       (noun_plural(gettext(ammos[(itm)->id].name)))
#define ammo_class(itm)         (ammos[(itm)->id].ac)
#define ammo_material(itm)      (ammos[(itm)->id].material)
#define ammo_weight(itm)        (ammos[(itm)->id].weight)
#define ammo_price(itm)         (ammos[(itm)->id].price)
#define ammo_t_obtainable(atm)  (ammos[atm].obtainable)

#define weapon_type_obtainable(id)   (weapons[id].obtainable)
#define weapon_name_raw(weapon)      (gettext(weapons[(weapon)->id].name))
#define weapon_name(weapon)          (noun_phrase( \
        weapon_name_raw(weapon), ART_NONE, GC_NOM, false, false))
#define weapon_name_art(weapon, article, gcase, capitalise) (noun_phrase( \
        gettext(weapons[(weapon)->id].name), article, gcase, false, capitalise))
#define weapon_short_name(weapon)    (noun_phrase( \
        gettext(weapons[(weapon)->id].short_name), ART_NONE, GC_NOM, false, false))
#define weapon_class(weapon)         (weapons[(weapon)->id].wc)
#define weapon_ammo(weapon)          (weapons[(weapon)->id].ammo)
#define weapon_material(weapon)      (weapons[(weapon)->id].material)
#define weapon_weight(weapon)        (weapons[(weapon)->id].weight)
#define weapon_price(weapon)         (weapons[(weapon)->id].price)
#define weapon_is_twohanded(weapon)  (weapons[(weapon)->id].twohanded)
#define weapon_is_ranged(weapon)     (weapons[(weapon)->id].wc == WC_RANGED)
#define weapon_is_unique(weapon)     (weapons[(weapon)->id].unique)
#define weapon_is_throwable(weapon)  (weapons[(weapon)->id].throwable)
#define weapon_needs_article(weapon) (weapons[(weapon)->id].article)

/**
 * @brief Item filter function for the poison potion.
 * @param it a pointer to an item
 * @return true if the item is a melee weapon without a bound on-hit proc
 */
static inline int item_filter_poisonable(item *it)
{
    return (IT_WEAPON == it->type) && (weapon_class(it) == WC_MELEE)
        && (it->charges == 0);
}

/**
 * Apply a weapon's bound on-hit proc (if any) after a successful hit:
 * poison coatings add a stacking poison effect to the target, spell-bound
 * elemental charges deal a second instance of damage. Consumes one
 * charge either way.
 *
 * @param p the attacking player
 * @param weapon the weapon that just hit, or NULL
 * @param m the monster that was hit
 * @return the monster, or NULL if this finished it off
 */
struct monster *weapon_apply_charge(struct player *p, item *weapon,
        struct monster *m);

#endif

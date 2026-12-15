/*
 * monsters.c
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
#include <string.h>

#include "colours.h"
#include "display.h"
#include "fov.h"
#include "game.h"
#include "items.h"
#include "map.h"
#include "monsters.h"
#include "extdefs.h"
#include "pathfinding.h"
#include "random.h"

DEFINE_ENUM(monster_flag, MONSTER_FLAG_ENUM)
DEFINE_ENUM(monster_t, MONSTER_TYPE_ENUM)
DEFINE_ENUM(monster_action_t, MONSTER_ACTION_TYPE_ENUM)

/* local monster definition for data storage */
typedef struct {
    const char *name;        /* monster's name */
    const char *plural_name;
    const wchar_t glyph;
    colour_t colour;
    int exp;                 /* xp granted to player */
    int gold_chance;
    int gold;
    int reroll_chance;
    int ac;
    int hp_max;
    int level;
    int intelligence;        /* used to choose movement */
    speed speed;
    size size;
    int flags;
    attack attacks[3];
    monster_action_t default_ai;
    const char *sound;
} monster_data_t;

/* monster information hiding */
struct monster
{
    monster_t type;
    gpointer oid;            /* monsters id inside the monster hash */
    gint32 hp_max;
    gint32 hp;
    position pos;
    fov *fv;
    int movement;
    monster_action_t action; /* current action */
    guint32 lastseen;        /* number of turns since when player was last seen; 0 = never */
    position player_pos;     /* last known position of player */
    inventory *inv;
    item *eq_weapon;
    GPtrArray *effects;
    guint number;            /* random value for some monsters */
    gpointer leader;         /* for pack monsters: ID of the leader */
    gint visrange;           /* visibility range */
    guint32
        unknown: 1;      /* monster is unknown (mimic) */

    /* cached path, so that a monster pursuing a stationary target does
       not need to redo the full pathfinding search on every single turn;
       not serialized, just like fv above */
    path *cached_path;
    position cached_path_goal;  /* destination the cached path leads to */
    position cached_path_pos;   /* position the monster is expected to be
                                    at when the cached path is consulted
                                    next; used to detect a turn in which
                                    the monster did not actually advance
                                    (e.g. spent it opening a door) */
    bool cached_path_failed;    /* true if the last search for
                                    cached_path_goal found no path */
    guint32 cached_path_retry_after; /* game turn after which a failed
                                         search may be retried */
};

const char *monster_ai_desc[] =
{
    NULL,                   /* MA_NONE */
    N_("fleeing"),          /* MA_FLEE */
    N_("idling"),           /* MA_REMAIN */
    N_("wandering"),        /* MA_WANDER */
    N_("attacking"),        /* MA_ATTACK */
    N_("puzzled"),          /* MA_CONFUSION */
    N_("obedient"),         /* MA_SERVE */
    N_("working"),          /* MA_CIVILIAN */
};

const char *monster_attack_verb[] =
{
    NULL,
    N_("hits"),         /* ATT_WEAPON */
    N_("points at"),    /* ATT_MAGIC */
    N_("claws"),        /* ATT_CLAW */
    N_("bites"),        /* ATT_BITE */
    N_("stings"),       /* ATT_STING */
    N_("slams"),        /* ATT_SLAM */
    N_("kicks"),        /* ATT_KICK */
    N_("touches"),      /* ATT_TOUCH */
    N_("breathes at"),  /* ATT_BREATH */
    N_("gazes at"),     /* ATT_GAZE */
    N_("shoots at"),    /* ATT_SHOOT */
};

static struct _monster_breath_data
{
    const char *desc;
    const wchar_t glyph;
    colour_t fg;
} monster_breath_data[] =
{
    { NULL, 0, 0 },                                     /* DAM_NONE */
    { NULL, 0, 0 },                                     /* DAM_PHYSICAL */
    { N_("psionic blast"), '*', WHITE },                /* DAM_MAGICAL */
    { N_("burst of fire"), '~', LAVA },                 /* DAM_FIRE */
    { N_("beam of frost"), '*', ICE_COLD_GREEN },       /* DAM_COLD */
    { N_("gush of acid"), '*', ELECTRIC_BLUE },         /* DAM_ACID */
    { N_("flood of water"), '~', BRIGHT_BLUE },         /* DAM_WATER */
    { N_("ray of lightning"), '*', DYNAMIC_YELLOW },    /* DAM_ELECTRICITY */
    { N_("burst of noxious fumes"), '%', VENOM_GREEN }, /* DAM_POISON */
};

/* the breath's translated description; may carry grammar metadata */
#define monster_breath_desc_raw(dam_type) \
    (gettext(monster_breath_data[(dam_type)].desc))

monster_data_t monster_data[] = {
    { /* MT_GIANT_BAT */
        .name = N_("giant bat"), .glyph = 'b', .colour = AUTUMN_LEAF_BROWN,
        .exp = 1, .ac = 0, .hp_max = 2,
        .level = 1, .intelligence = 3, .speed = XFAST, .size = SMALL,
        .flags = HEAD | FLY | INFRAVISION,
        .attacks = {
            { .type = ATT_BITE, .base = 1, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_GNOME */
        .name = N_("gnome"), .glyph = 'g', .colour = CONIFER,
        .exp = 2, .gold_chance = 80, .gold = 30, .ac = 0, .hp_max = 6,
        .level = 1, .intelligence = 8, .speed = NORMAL, .size = SMALL,
        .flags = HEAD | HANDS,
        .attacks = {
            { .type = ATT_WEAPON, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_HOBGOBLIN */
        .name = N_("hobgoblin"), .glyph = 'H', .colour = GREEN_BROWN,
        .exp = 2, .gold_chance = 30, .gold = 40, .ac = 1, .hp_max = 8,
        .level = 1, .intelligence = 5, .speed = SLOW, .size = MEDIUM,
        .flags = HEAD | HANDS | INFRAVISION,
        .attacks = {
            { .type = ATT_WEAPON, .damage = DAM_PHYSICAL },
            { .type = ATT_SHOOT, .base = 3, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_JACKAL */
        .name = N_("jackal"), .glyph = 'J', .colour = ELM_BROWN_RED,
        .exp = 1, .ac = 0, .hp_max = 3,
        .level = 1, .intelligence = 4, .speed = FAST, .size = SMALL,
        .flags = HEAD,
        .attacks = {
            { .type = ATT_BITE, .base = 1, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER, .sound = N_("growl")
    },
    { /* MT_KOBOLD */
        .name = N_("kobold"), .glyph = 'k', .colour = DEEP_SEA_GREEN,
        .exp = 1, .gold_chance = 10, .gold = 100, .ac = 0, .hp_max = 4,
        .level = 1, .intelligence = 7, .speed = NORMAL, .size = SMALL,
        .flags = HEAD | HANDS | INFRAVISION,
        .attacks = {
            { .type = ATT_WEAPON, .damage = DAM_PHYSICAL },
            { .type = ATT_SHOOT, .base = 2, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_ORC */
        .name = N_("orc"), .glyph = 'O', .colour = DUSTY_GREY,
        .exp = 2, .gold_chance = 50, .gold = 80, .ac = 3, .hp_max = 12,
        .level = 2, .intelligence = 9, .speed = NORMAL, .size = MEDIUM,
        .flags = HEAD | HANDS | INFRAVISION | PACK,
        .attacks = {
            { .type = ATT_WEAPON, .damage = DAM_PHYSICAL },
            { .type = ATT_SHOOT, .base = 4, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER, .sound = N_("shout")
    },
    { /* MT_SNAKE */
        .name = N_("snake"), .glyph = 'S', .colour = APPLE_GREEN,
        .exp = 1, .ac = 1, .hp_max = 3,
        .level = 2, .intelligence = 3, .speed = NORMAL, .size = TINY,
        .flags = HEAD,
        .attacks = {
            { .type = ATT_BITE, .base = 4, .damage = DAM_PHYSICAL, .toxin = ET_POISON, .toxin_chance = 15 },
        }, .default_ai = MA_WANDER, .sound = N_("hiss")
    },
    { /* MT_CENTIPEDE */
        .name = N_("giant centipede"), .glyph = 'c', .colour = ALSIKE_CLOVER_RED,
        .exp = 2, .ac = 1, .hp_max = 5,
        .level = 2, .intelligence = 2, .speed = NORMAL, .size = SMALL,
        .flags = HEAD,
        .attacks = {
            { .type = ATT_BITE, .base = 4, .damage = DAM_PHYSICAL, .toxin = ET_DEC_STR, .toxin_chance = 50 },
        }, .default_ai = MA_WANDER
    },
    { /* MT_JACULUS */
        .name = N_("jaculus"), .plural_name = N_("jaculi"), .glyph = 'j', .colour = FOAM_GREEN,
        .exp = 1, .ac = 3, .hp_max = 8,
        .level = 2, .intelligence = 3, .speed = XFAST, .size = MEDIUM,
        .flags = HEAD | FLY,
        .attacks = {
            { .type = ATT_BITE, .base = 2, .damage = DAM_PHYSICAL },
            { .type = ATT_CLAW, .base = 2, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_TROGLODYTE */
        .name = N_("troglodyte"), .glyph = 't', .colour = CARBON_GREY,
        .exp = 3, .gold_chance = 25, .gold = 320, .ac = 4, .hp_max = 10,
        .level = 2, .intelligence = 5, .speed = NORMAL, .size = MEDIUM,
        .flags = HEAD | HANDS,
        .attacks = {
            { .type = ATT_WEAPON, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_GIANT_ANT */
        .name = N_("giant ant"), .glyph = 'A', .colour = DARK_SAND,
        .exp = 5, .ac = 2, .hp_max = 6,
        .level = 2, .intelligence = 3, .speed = NORMAL, .size = SMALL,
        .flags = HEAD | PACK,
        .attacks = {
            { .type = ATT_BITE, .base = 4, .damage = DAM_PHYSICAL, .toxin = ET_DEC_STR, .toxin_chance = 55 },
        }, .default_ai = MA_WANDER
    },
    { /* MT_FLOATING_EYE */
        .name = N_("floating eye"), .glyph = 'E', .colour = PALE_GREEN_ONION,
        .exp = 2, .ac = 2, .hp_max = 12,
        .level = 3, .intelligence = 3, .speed = XSLOW, .size = MEDIUM,
        .flags = FLY | INFRAVISION | RES_CONF,
        .attacks = {
            { .type = ATT_GAZE, .base = 66, .damage = DAM_PARALYSIS },
        }, .default_ai = MA_WANDER
    },
    { /* MT_LEPRECHAUN */
        .name = N_("leprechaun"), .glyph = 'L', .colour = IRELAND_GREEN,
        .exp = 45, .gold = 1500, .ac = 6, .hp_max = 13,
        .level = 3, .intelligence = 6, .speed = NORMAL, .size = SMALL,
        .flags = HEAD | HANDS,
        .attacks = {
            { .type = ATT_CLAW, .base = 2, .damage = DAM_PHYSICAL },
            { .type = ATT_TOUCH, .damage = DAM_STEAL_GOLD },
        }, .default_ai = MA_WANDER
    },
    { /* MT_NYMPH */
        .name = N_("nymph"), .glyph = 'n', .colour = DUSTY_PINK,
        .exp = 45, .ac = 5, .hp_max = 18,
        .level = 3, .intelligence = 9, .speed = NORMAL, .size = MEDIUM,
        .flags = HEAD | HANDS,
        .attacks = {
            { .type = ATT_TOUCH, .damage = DAM_STEAL_ITEM },
        }, .default_ai = MA_WANDER
    },
    { /* MT_QUASIT */
        .name = N_("quasit"), .glyph = 'Q', .colour = DENTIST_GREEN,
        .exp = 15, .ac = 6, .hp_max = 10,
        .level = 3, .intelligence = 3, .speed = FAST, .size = SMALL,
        .flags = HEAD | HANDS | DEMON,
        .attacks = {
            { .type = ATT_CLAW, .base = 3, .damage = DAM_PHYSICAL, .toxin = ET_DEC_DEX, .toxin_chance = 75 },
        }, .default_ai = MA_WANDER
    },
    { /* MT_RUST_MONSTER */
        .name = N_("rust monster"), .glyph = 'R', .colour = AUTUMN_LEAF_ORANGE,
        .exp = 25, .ac = 6, .hp_max = 18,
        .level = 3, .intelligence = 3, .speed = NORMAL, .size = MEDIUM,
        .flags = HEAD | METALLIVORE,
        .attacks = {
            { .type = ATT_BITE, .base = 3, .damage = DAM_PHYSICAL },
            { .type = ATT_TOUCH, .base = 1, .damage = DAM_RUST },
        }, .default_ai = MA_WANDER
    },
    { /* MT_ZOMBIE */
        .name = N_("zombie"), .glyph = 'Z', .colour = OLIVE_GREY,
        .exp = 7, .ac = 2, .hp_max = 12,
        .level = 3, .intelligence = 3, .speed = VSLOW, .size = MEDIUM,
        .flags = HEAD | HANDS | UNDEAD | RES_SLEEP | RES_POISON | RES_CONF,
        .attacks = {
            { .type = ATT_BITE, .base = 2, .damage = DAM_PHYSICAL, .toxin = ET_SICKNESS, .toxin_chance = 30 },
            { .type = ATT_CLAW, .base = 2, .damage = DAM_PHYSICAL, .toxin = ET_SICKNESS, .toxin_chance = 30 },
        }, .default_ai = MA_WANDER, .sound = N_("groan")
    },
    { /* MT_ASSASSIN_BUG */
        .name = N_("assassin bug"), .glyph = 'a', .colour = DEEP_ORANGE,
        .exp = 15, .ac = 1, .hp_max = 20,
        .level = 4, .intelligence = 3, .speed = FAST, .size = TINY,
        .flags = HEAD | RES_POISON,
        .attacks = {
            { .type = ATT_BITE, .base = 3, .damage = DAM_PHYSICAL, .toxin = ET_POISON, .toxin_chance = 40 },
        }, .default_ai = MA_WANDER
    },
    { /* MT_BUGBEAR */
        .name = N_("bugbear"), .glyph = 'B', .colour = DEEP_ORANGE,
        .exp = 35, .gold_chance = 10, .gold = 400, .ac = 5, .hp_max = 20,
        .level = 4, .intelligence = 5, .speed = SLOW, .size = MEDIUM,
        .flags = HEAD | HANDS | INFRAVISION,
        .attacks = {
            { .type = ATT_BITE, .base = 5, .damage = DAM_PHYSICAL, .rand = 10 },
            { .type = ATT_WEAPON, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_HELLHOUND */
        .name = N_("hell hound"), .glyph = 'h', .colour = LAVA,
        .exp = 35, .ac = 5, .hp_max = 16,
        .level = 4, .intelligence = 6, .speed = FAST, .size = SMALL,
        .flags = HEAD | RES_FIRE | RES_MAGIC,
        .attacks = {
            { .type = ATT_BITE, .base = 2, .damage = DAM_PHYSICAL },
            { .type = ATT_BREATH, .base = 8, .damage = DAM_FIRE, .rand = 15 },
        }, .default_ai = MA_WANDER, .sound = N_("bark")
    },
    { /* MT_ICE_LIZARD */
        .name = N_("ice lizard"), .glyph = 'i', .colour = CHALKY_BLUE_WHITE,
        .exp = 25, .ac = 4, .hp_max = 20,
        .level = 4, .intelligence = 6, .speed = SLOW, .size = MEDIUM,
        .flags = HEAD | SWIM | RES_COLD,
        .attacks = {
            { .type = ATT_CLAW, .base = 2, .damage = DAM_PHYSICAL },
            { .type = ATT_SLAM, .base = 14, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_CENTAUR */
        .name = N_("centaur"), .glyph = 'C', .colour = AUTUMN_LEAF_BROWN,
        .exp = 45, .gold_chance = 50, .gold = 80, .ac = 6, .hp_max = 24,
        .level = 4, .intelligence = 10, .speed = FAST, .size = LARGE,
        .flags = HEAD | HANDS | PACK,
        .attacks = {
            { .type = ATT_KICK, .base = 6, .damage = DAM_PHYSICAL },
            { .type = ATT_WEAPON, .damage = DAM_PHYSICAL },
            { .type = ATT_SHOOT, .base = 6, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_TROLL */
        .name = N_("troll"), .glyph = 'T', .colour = SMOOTHIE_GREEN,
        .exp = 300, .gold_chance = 20, .gold = 400, .ac = 8, .hp_max = 50,
        .level = 5, .intelligence = 9, .speed = SLOW, .size = LARGE,
        .flags = HEAD | HANDS | REGENERATE,
        .attacks = {
            { .type = ATT_CLAW, .base = 5, .damage = DAM_PHYSICAL },
            { .type = ATT_WEAPON, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER, .sound = N_("grunt")
    },
    { /* MT_YETI */
        .name = N_("yeti"), .glyph = 'Y', .colour = GREY_GOOSE,
        .exp = 100, .gold_chance = 10, .gold = 200, .ac = 4, .hp_max = 35,
        .level = 5, .intelligence = 5, .speed = NORMAL, .size = LARGE,
        .flags = HEAD | HANDS | RES_COLD,
        .attacks = {
            { .type = ATT_CLAW, .base = 4, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_ELF */
        .name = N_("elf"), .plural_name = N_("elves"), .glyph = 'e', .colour = GREY_CLOUD,
        .exp = 35, .gold_chance = 50, .gold = 150, .ac = 6, .hp_max = 22,
        .level = 5, .intelligence = 15, .speed = FAST, .size = MEDIUM,
        .flags = HEAD | HANDS | INFRAVISION,
        .attacks = {
            { .type = ATT_WEAPON, .damage = DAM_PHYSICAL },
            { .type = ATT_SHOOT, .base = 5, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_GELATINOUSCUBE */
        .name = N_("gelatinous cube"), .glyph = 'g', .colour = ALABASTER_GREEN,
        .exp = 45, .ac = 1, .hp_max = 22,
        .level = 5, .intelligence = 3, .speed = XSLOW, .size = LARGE,
        .flags = METALLIVORE | RES_SLEEP | RES_POISON | RES_CONF | RES_ACID | PASSIVE,
        .attacks = {
            { .type = ATT_SLAM, .base = 1, .damage = DAM_ACID },
        }, .default_ai = MA_WANDER
    },
    { /* MT_WHITE_DRAGON */
        .name = N_("white dragon"), .glyph = 'd', .colour = WHITE,
        .exp = 1000, .gold = 500, .ac = 8, .hp_max = 55,
        .level = 5, .intelligence = 16, .speed = NORMAL, .size = GIANT,
        .flags = HEAD | DRAGON | RES_COLD,
        .attacks = {
            { .type = ATT_BITE, .base = 4, .damage = DAM_PHYSICAL },
            { .type = ATT_CLAW, .base = 4, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_METAMORPH */
        .name = N_("metamorph"), .glyph = 'm', .colour = SILVER,
        .exp = 40, .ac = 3, .hp_max = 30,
        .level = 6, .intelligence = 3, .speed = NORMAL, .size = MEDIUM,
        .flags = 0,
        .attacks = {
            { .type = ATT_WEAPON, .base = 3, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_VORTEX */
        .name = N_("vortex"), .plural_name = N_("vortexes"), .glyph = 'v', .colour = SKY_BLUE,
        .exp = 55, .ac = 6, .hp_max = 30,
        .level = 6, .intelligence = 3, .speed = VFAST, .size = TINY,
        .flags = RES_SLEEP | RES_POISON | FLY | RES_ELEC | RES_CONF,
        .attacks = {
            { .type = ATT_SLAM, .base = 3, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_ZILLER */
        .name = N_("ziller"), .glyph = 'z', .colour = WOOL_VIOLET,
        .exp = 35, .ac = 8, .hp_max = 30,
        .level = 6, .intelligence = 3, .speed = SLOW, .size = MEDIUM,
        .flags = HEAD | RES_CONF,
        .attacks = {
            { .type = ATT_CLAW, .base = 3, .damage = DAM_PHYSICAL, .toxin = ET_DEC_RND, .toxin_chance = 80 },
        }, .default_ai = MA_WANDER
    },
    { /* MT_VIOLET_FUNGUS */
        .name = N_("violet fungus"), .plural_name = N_("violet fungi"), .glyph = 'F', .colour = VIOLET,
        .exp = 100, .ac = 0, .hp_max = 38,
        .level = 6, .intelligence = 3, .speed = XSLOW, .size = MEDIUM,
        .flags = RES_SLEEP | RES_POISON | RES_CONF,
        .attacks = {
            { .type = ATT_SLAM, .base = 3, .damage = DAM_PHYSICAL, .toxin = ET_POISON, .toxin_chance = 50 },
        }, .default_ai = MA_WANDER
    },
    { /* MT_WRAITH */
        .name = N_("wraith"), .glyph = 'W', .colour = VAMPIRE_GREY,
        .exp = 325, .ac = 7, .hp_max = 30,
        .level = 6, .intelligence = 3, .speed = NORMAL, .size = MEDIUM,
        .flags = HEAD | HANDS | UNDEAD | RES_SLEEP | RES_POISON | RES_CONF,
        .attacks = {
            { .type = ATT_TOUCH, .base = 50, .damage = DAM_DRAIN_LIFE },
        }, .default_ai = MA_WANDER
    },
    { /* MT_FORVALAKA */
        .name = N_("forvalaka"), .glyph = 'f', .colour = IRIDIUM,
        .exp = 280, .ac = 4, .hp_max = 50,
        .level = 6, .intelligence = 7, .speed = DOUBLE, .size = MEDIUM,
        .flags = HEAD | UNDEAD | INFRAVISION | RES_POISON,
        .attacks = {
            { .type = ATT_BITE, .base = 5, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_LAMA_NOBE */
        .name = N_("lama nobe"), .glyph = 'l', .colour = LIGHT_FUCHSIA,
        .exp = 80, .ac = 3, .hp_max = 35,
        .level = 7, .intelligence = 6, .speed = NORMAL, .size = MEDIUM,
        .flags = HEAD,
        .attacks = {
            { .type = ATT_BITE, .base = 3, .damage = DAM_PHYSICAL },
            { .type = ATT_GAZE, .base = 25, .damage = DAM_BLINDNESS },
        }, .default_ai = MA_WANDER
    },
    { /* MT_OSQUIP */
        .name = N_("osquip"), .glyph = 'o', .colour = SAND,
        .exp = 100, .ac = 5, .hp_max = 35,
        .level = 7, .intelligence = 4, .speed = VFAST, .size = SMALL,
        .flags = HEAD | PACK,
        .attacks = {
            { .type = ATT_BITE, .base = 2, .damage = DAM_PHYSICAL, .rand = 6 },
        }, .default_ai = MA_WANDER
    },
    { /* MT_ROTHE */
        .name = N_("rothe"), .glyph = 'r', .colour = AUTUMN_LEAF_BROWN,
        .exp = 250, .ac = 5, .hp_max = 50,
        .level = 7, .intelligence = 5, .speed = VFAST, .size = LARGE,
        .flags = HEAD | INFRAVISION | PACK,
        .attacks = {
            { .type = ATT_BITE, .base = 5, .damage = DAM_PHYSICAL },
            { .type = ATT_CLAW, .base = 3, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_XORN */
        .name = N_("xorn"), .glyph = 'X', .colour = PALE_RED,
        .exp = 300, .ac = 10, .hp_max = 60,
        .level = 7, .intelligence = 13, .speed = NORMAL, .size = MEDIUM,
        .flags = INFRAVISION | RES_COLD | RES_FIRE,
        .attacks = {
            { .type = ATT_BITE, .base = 6, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_VAMPIRE */
        .name = N_("vampire"), .glyph = 'V', .colour = DRIED_BLOOD,
        .exp = 1000, .ac = 7, .hp_max = 50,
        .level = 7, .intelligence = 17, .speed = NORMAL, .size = MEDIUM,
        .flags = HEAD | HANDS | FLY | UNDEAD | INFRAVISION | REGENERATE | RES_SLEEP | RES_POISON | RES_CONF,
        .attacks = {
            { .type = ATT_BITE, .base = 75, .damage = DAM_DRAIN_LIFE },
            { .type = ATT_WEAPON, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_STALKER */
        .name = N_("invisible stalker"), .glyph = 'I', .colour = ASH_GREY,
        .exp = 350, .ac = 7, .hp_max = 50,
        .level = 7, .intelligence = 14, .speed = FAST, .size = MEDIUM,
        .flags = HEAD | FLY | INVISIBLE,
        .attacks = {
            { .type = ATT_SLAM, .base = 6, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_POLTERGEIST */
        .name = N_("poltergeist"), .glyph = 'p', .colour = REGENT_GREY,
        .exp = 450, .ac = 6, .hp_max = 50,
        .level = 8, .intelligence = 5, .speed = NORMAL, .size = MEDIUM,
        .flags = FLY | SPIRIT | INVISIBLE | RES_SLEEP | RES_POISON,
        .attacks = {
            { .type = ATT_WEAPON, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER, .sound = N_("laugh")
    },
    { /* MT_DISENCHANTRESS */
        .name = N_("disenchantress"), .plural_name = N_("disenchantresses"), .glyph = 'q', .colour = PALE_TURQUOISE,
        .exp = 500, .ac = 7, .hp_max = 50,
        .level = 8, .intelligence = 5, .speed = NORMAL, .size = MEDIUM,
        .flags = HEAD | HANDS | METALLIVORE,
        .attacks = {
            { .type = ATT_TOUCH, .damage = DAM_REM_ENCH },
        }, .default_ai = MA_WANDER
    },
    { /* MT_SHAMBLINGMOUND */
        .name = N_("shambling mound"), .glyph = 's', .colour = GREEN_BROWN,
        .exp = 400, .ac = 8, .hp_max = 45,
        .level = 8, .intelligence = 6, .speed = VSLOW, .size = GIANT,
        .flags = RES_SLEEP | RES_POISON | RES_ELEC,
        .attacks = {
            { .type = ATT_SLAM, .base = 5, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_YELLOW_MOLD */
        .name = N_("yellow mold"), .glyph = 'y', .colour = HONEY_YELLOW,
        .exp = 250, .ac = 0, .hp_max = 35,
        .level = 8, .intelligence = 3, .speed = XSLOW, .size = SMALL,
        .flags = RES_SLEEP | RES_POISON | RES_CONF,
        .attacks = {
            { .type = ATT_TOUCH, .base = 4, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_UMBER_HULK */
        .name = N_("umber hulk"), .glyph = 'U', .colour = DARK_ORANGE,
        .exp = 600, .ac = 12, .hp_max = 65,
        .level = 8, .intelligence = 14, .speed = SLOW, .size = GIANT,
        .flags = HEAD | HANDS | INFRAVISION | RES_CONF,
        .attacks = {
            { .type = ATT_CLAW, .base = 7, .damage = DAM_PHYSICAL },
            { .type = ATT_GAZE, .base = 75, .damage = DAM_CONFUSION },
        }, .default_ai = MA_WANDER
    },
    { /* MT_GNOME_KING */
        .name = N_("gnome king"), .glyph = 'G', .colour = CONIFER,
        .exp = 3000, .gold = 2000, .reroll_chance = 80, .ac = 11, .hp_max = 100,
        .level = 9, .intelligence = 18, .speed = NORMAL, .size = SMALL,
        .flags = HEAD | HANDS | RES_SLEEP,
        .attacks = {
            { .type = ATT_WEAPON, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_MIMIC */
        .name = N_("mimic"), .glyph = 'M', .colour = AUTUMN_LEAF_BROWN,
        .exp = 99, .ac = 5, .hp_max = 55,
        .level = 9, .intelligence = 8, .speed = SLOW, .size = MEDIUM,
        .flags = MIMIC,
        .attacks = {
            { .type = ATT_SLAM, .base = 6, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_WATER_LORD */
        .name = N_("water lord"), .glyph = 'w', .colour = DEEP_SEA_BLUE,
        .exp = 15000, .ac = 12, .hp_max = 150,
        .level = 9, .intelligence = 20, .speed = NORMAL, .size = LARGE,
        .flags = HEAD | NOBEHEAD | HANDS | RES_SLEEP | SWIM,
        .attacks = {
            { .type = ATT_WEAPON, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_PURPLE_WORM */
        .name = N_("purple worm"), .glyph = 'P', .colour = DEEP_PURPLE,
        .exp = 15000, .ac = 12, .hp_max = 120,
        .level = 9, .intelligence = 3, .speed = VSLOW, .size = GARGANTUAN,
        .flags = HEAD | RES_POISON,
        .attacks = {
            { .type = ATT_BITE, .base = 11, .damage = DAM_PHYSICAL, .toxin = ET_POISON, .toxin_chance = 30 },
            { .type = ATT_STING, .base = 4, .damage = DAM_PHYSICAL, .toxin = ET_POISON, .toxin_chance = 30 },
        }, .default_ai = MA_WANDER
    },
    { /* MT_XVART */
        .name = N_("xvart"), .glyph = 'x', .colour = CHALCEDONY_VIOLET,
        .exp = 1000, .ac = 11, .hp_max = 90,
        .level = 9, .intelligence = 13, .speed = NORMAL, .size = SMALL,
        .flags = HEAD | HANDS | INFRAVISION,
        .attacks = {
            { .type = ATT_WEAPON, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_BRONZE_DRAGON */
        .name = N_("bronze dragon"), .glyph = 'D', .colour = GREEN_BROWN,
        .exp = 4000, .gold = 300, .ac = 10, .hp_max = 80,
        .level = 9, .intelligence = 16, .speed = NORMAL, .size = GIANT,
        .flags = HEAD | FLY | DRAGON | RES_ACID,
        .attacks = {
            { .type = ATT_BITE, .base = 9, .damage = DAM_PHYSICAL },
            { .type = ATT_CLAW, .base = 9, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_GREEN_DRAGON */
        .name = N_("green dragon"), .glyph = 'D', .colour = GREEN_HAZE,
        .exp = 2500, .gold = 200, .ac = 12, .hp_max = 70,
        .level = 9, .intelligence = 15, .speed = NORMAL, .size = GIANT,
        .flags = HEAD | FLY | DRAGON | RES_POISON,
        .attacks = {
            { .type = ATT_BREATH, .base = 8, .damage = DAM_POISON },
            { .type = ATT_SLAM, .base = 25, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_SILVER_DRAGON */
        .name = N_("silver dragon"), .glyph = 'D', .colour = SILVER,
        .exp = 10000, .gold = 700, .ac = 13, .hp_max = 100,
        .level = 10, .intelligence = 20, .speed = NORMAL, .size = GIANT,
        .flags = HEAD | FLY | DRAGON | RES_ACID,
        .attacks = {
            { .type = ATT_BITE, .base = 12, .damage = DAM_PHYSICAL },
            { .type = ATT_CLAW, .base = 12, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_PLATINUM_DRAGON */
        .name = N_("platinum dragon"), .glyph = 'D', .colour = PLATINUM,
        .exp = 24000, .gold = 1000, .ac = 15, .hp_max = 130,
        .level = 11, .intelligence = 22, .speed = NORMAL, .size = GIANT,
        .flags = HEAD | FLY | DRAGON | RES_CONF,
        .attacks = {
            { .type = ATT_BITE, .base = 15, .damage = DAM_PHYSICAL },
            { .type = ATT_BREATH, .base = 15, .damage = DAM_MAGICAL, .rand = 30 },
        }, .default_ai = MA_WANDER
    },
    { /* MT_RED_DRAGON */
        .name = N_("red dragon"), .glyph = 'D', .colour = BLOOD_RED,
        .exp = 14000, .gold = 800, .ac = 14, .hp_max = 110,
        .level = 11, .intelligence = 19, .speed = NORMAL, .size = GIANT,
        .flags = HEAD | FLY | DRAGON | RES_FIRE,
        .attacks = {
            { .type = ATT_BREATH, .base = 20, .damage = DAM_FIRE, .rand = 25 },
            { .type = ATT_CLAW, .base = 13, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_SPIRIT_NAGA */
        .name = N_("spirit naga"), .glyph = 'N', .colour = BLUE_LOTUS,
        .exp = 20000, .ac = 16, .hp_max = 95,
        .level = 11, .intelligence = 23, .speed = FAST, .size = LARGE,
        .flags = HEAD | NOBEHEAD | FLY | SPIRIT | INFRAVISION | RES_SLEEP | RES_POISON | RES_CONF | RES_MAGIC,
        .attacks = {
            { .type = ATT_BITE, .base = 12, .damage = DAM_PHYSICAL },
            { .type = ATT_MAGIC, .base = 1, .damage = DAM_RANDOM },
        }, .default_ai = MA_WANDER
    },
    { /* MT_GREEN_URCHIN */
        .name = N_("green urchin"), .glyph = 'u', .colour = TEALISH_GREEN,
        .exp = 5000, .ac = 17, .hp_max = 85,
        .level = 10, .intelligence = 3, .speed = SLOW, .size = SMALL,
        .flags = 0,
        .attacks = {
            { .type = ATT_STING, .base = 12, .damage = DAM_PHYSICAL },
            { .type = ATT_STING, .base = 50, .damage = DAM_BLINDNESS },
        }, .default_ai = MA_WANDER
    },
    { /* MT_DEMONLORD_I */
        .name = N_("type I demon lord"), .glyph = '&', .colour = WOOL_VIOLET,
        .exp = 50000, .ac = 17, .hp_max = 140,
        .level = 12, .intelligence = 20, .speed = FAST, .size = MEDIUM,
        .flags = HEAD | NOBEHEAD | HANDS | FLY | INVISIBLE | INFRAVISION | DEMON | RES_POISON | RES_MAGIC | RES_SLEEP,
        .attacks = {
            { .type = ATT_BITE, .base = 18, .damage = DAM_PHYSICAL },
            { .type = ATT_CLAW, .base = 18, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_DEMONLORD_II */
        .name = N_("type II demon lord"), .glyph = '&', .colour = CHALCEDONY_VIOLET,
        .exp = 75000, .ac = 18, .hp_max = 160,
        .level = 13, .intelligence = 21, .speed = FAST, .size = MEDIUM,
        .flags = HEAD | NOBEHEAD | HANDS | FLY | INVISIBLE | INFRAVISION | DEMON | RES_POISON | RES_MAGIC | RES_SLEEP,
        .attacks = {
            { .type = ATT_BITE, .base = 18, .damage = DAM_PHYSICAL },
            { .type = ATT_CLAW, .base = 18, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_DEMONLORD_III */
        .name = N_("type III demon lord"), .glyph = '&', .colour = DEEP_MAGENTA,
        .exp = 100000, .ac = 19, .hp_max = 180,
        .level = 14, .intelligence = 22, .speed = FAST, .size = MEDIUM,
        .flags = HEAD | NOBEHEAD | HANDS | FLY | INVISIBLE | INFRAVISION | DEMON | RES_POISON | RES_MAGIC | RES_SLEEP,
        .attacks = {
            { .type = ATT_BITE, .base = 18, .damage = DAM_PHYSICAL },
            { .type = ATT_CLAW, .base = 18, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_DEMONLORD_IV */
        .name = N_("type IV demon lord"), .glyph = '&', .colour = BLOOD_RED,
        .exp = 125000, .ac = 20, .hp_max = 200,
        .level = 15, .intelligence = 23, .speed = FAST, .size = MEDIUM,
        .flags = HEAD | NOBEHEAD | HANDS | FLY | INVISIBLE | INFRAVISION | DEMON | RES_POISON | RES_MAGIC | RES_SLEEP,
        .attacks = {
            { .type = ATT_BITE, .base = 20, .damage = DAM_PHYSICAL },
            { .type = ATT_CLAW, .base = 20, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_DEMONLORD_V */
        .name = N_("type V demon lord"), .glyph = '&', .colour = RED_LILAC,
        .exp = 150000, .ac = 21, .hp_max = 220,
        .level = 16, .intelligence = 24, .speed = FAST, .size = MEDIUM,
        .flags = HEAD | NOBEHEAD | HANDS | FLY | INVISIBLE | INFRAVISION | DEMON | RES_POISON | RES_MAGIC | RES_SLEEP,
        .attacks = {
            { .type = ATT_BITE, .base = 22, .damage = DAM_PHYSICAL },
            { .type = ATT_CLAW, .base = 22, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_DEMONLORD_VI */
        .name = N_("type VI demon lord"), .glyph = '&', .colour = SUNSET_RED,
        .exp = 175000, .ac = 22, .hp_max = 240,
        .level = 17, .intelligence = 25, .speed = FAST, .size = LARGE,
        .flags = HEAD | NOBEHEAD | HANDS | FLY | INVISIBLE | INFRAVISION | DEMON | RES_POISON | RES_MAGIC | RES_SLEEP,
        .attacks = {
            { .type = ATT_BITE, .base = 24, .damage = DAM_PHYSICAL },
            { .type = ATT_CLAW, .base = 24, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_DEMONLORD_VII */
        .name = N_("type VII demon lord"), .glyph = '&', .colour = DARK_RED,
        .exp = 200000, .ac = 23, .hp_max = 260,
        .level = 18, .intelligence = 26, .speed = FAST, .size = GIANT,
        .flags = HEAD | NOBEHEAD | HANDS | FLY | INVISIBLE | INFRAVISION | DEMON | RES_POISON | RES_CONF | RES_MAGIC | RES_SLEEP,
        .attacks = {
            { .type = ATT_BITE, .base = 27, .damage = DAM_PHYSICAL },
            { .type = ATT_CLAW, .base = 27, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_DEMON_PRINCE */
        .name = N_("demon prince"), .glyph = '&', .colour = DRIED_BLOOD,
        .exp = 300000, .ac = 25, .hp_max = 345,
        .level = 25, .intelligence = 28, .speed = FAST, .size = GIANT,
        .flags = HEAD | NOBEHEAD | HANDS | FLY | INVISIBLE | INFRAVISION | DEMON | RES_FIRE | RES_SLEEP | RES_POISON | RES_CONF | RES_MAGIC,
        .attacks = {
            { .type = ATT_BITE, .base = 30, .damage = DAM_PHYSICAL },
            { .type = ATT_CLAW, .base = 30, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_WANDER
    },
    { /* MT_TOWN_PERSON */
        .name = N_("human"), .glyph = '@', .colour = LAVENDER,
        .exp = 0, .ac = 0, .hp_max = 10,
        .level = 1, .intelligence = 10, .speed = NORMAL, .size = MEDIUM,
        .flags = HEAD | HANDS,
        .attacks = {
            { .type = ATT_SLAM, .base = 0, .damage = DAM_PHYSICAL },
            { .type = ATT_WEAPON, .damage = DAM_PHYSICAL },
        }, .default_ai = MA_CIVILIAN
    },
};

static inline monster_action_t monster_default_ai(monster *m);
static bool monster_player_visible(monster *m);
static bool monster_attack_available(monster *m, attack_t type);
static bool monster_weapon_wield(monster *m);
static bool monster_item_disenchant(monster *m, struct player *p);
static bool monster_item_rust(monster *m, struct player *p);
static bool monster_player_rob(monster *m, struct player *p, item_t item_type);

static position monster_find_next_pos_to(monster *m, position dest);
static position monster_move_wander(monster *m, struct player *p);
static position monster_move_attack(monster *m, struct player *p);
static position monster_move_confused(monster *m, struct player *p);
static position monster_move_flee(monster *m, struct player *p);
static position monster_move_serve(monster *m, struct player *p);
static position monster_move_civilian(monster *m, struct player *p);

static void monster_fov_ensure(monster *m);
static monster *monster_nearest_hostile_to(monster *m, position anchor);
static position monster_engage_or_approach(monster *m, monster *target);

static bool monster_breath_hit(const GList *traj,
        const damage_originator *damo,
        gpointer data1, gpointer data2);

monster *monster_new(monster_t type, position pos, gpointer leader)
{
    g_assert(type < MT_MAX && pos_valid(pos));

    item_t itype;      /* item type */

    /* check if supplied position is suitable for a monster */
    if (!map_pos_validate(game_map(nlarn, Z(pos)), pos, LE_MONSTER, false))
    {
        return NULL;
    }

    /* don't create genocided monsters */
    if (monster_is_genocided(type))
    {
        /* try to find a replacement for the demon prince */
        if (type == MT_DEMON_PRINCE)
            return monster_new(MT_DEMONLORD_I + rand_0n(7), pos, NULL);
        else
            return NULL;
    }

    /* make room for monster */
    monster *nmonster = g_malloc0(sizeof(monster));

    nmonster->type = type;

    /* determine max hp; prevent the living dead */
    nmonster->hp_max = nmonster->hp = max(1, divert(monster_type_hp_max(type), 10));

    /* Some differentiation of the visible range per monster type */
    nmonster->visrange = max(3,
        5
        // Slower monsters see less, faster more.
        // We need to cast the values to int, otherwise we get an overflow!
        + (((int)monster_data[type].speed - (int)NORMAL) / 25)
        // flying monsters see further
        + (monster_type_flags(type, FLY) ? 2 : 0));

    nmonster->effects = g_ptr_array_new();
    nmonster->inv = inv_new(nmonster);

    /* fill monsters inventory */
    if (monster_gold_amount(nmonster) > 0)
    {
        const int gold_chance = monster_gold_chance(nmonster);
        if (gold_chance == 0 || chance(gold_chance))
        {
            /* add gold to monster's inventory, randomize the amount */
            int gcount = max(divert(monster_gold_amount(nmonster), 30), 1);
            inv_add(&nmonster->inv, item_new(IT_GOLD, gcount));
        }
    }

    /* add special items */
    switch (type)
    {
    case MT_LEPRECHAUN:
        if (chance(25))
        {
            inv_add(&nmonster->inv, item_new_random(IT_GEM, false));
        }
        break;

    case MT_TROGLODYTE:
    case MT_NYMPH:
    case MT_PLATINUM_DRAGON:
    case MT_RED_DRAGON:
    case MT_GNOME_KING:
        /* add something that is not a container */
        do
        {
            itype = rand_1n(IT_MAX);
        }
        while (!item_is_desirable(itype));

        inv_add(&nmonster->inv, item_new_by_level(itype, Z(pos)));
        break;

    case MT_TOWN_PERSON:
        /* initialize name counter */
        nmonster->number = rand_1n(40);
        break;

    default:
        /* no fancy stuff... */
        break;
    }

    bool give_melee  = monster_attack_available(nmonster, ATT_WEAPON);
    bool give_ranged = monster_attack_available(nmonster, ATT_SHOOT);

    /* if both weapon types are possible, pick one at random */
    if (give_melee && give_ranged)
    {
        if (chance(50))
            give_ranged = false;
        else
            give_melee = false;
    }

    /* generate a melee weapon */
    if (give_melee)
    {
        int weapon_count = 3;
        int wpns[weapon_count]; /* choice of weapon types */

        /* preset weapon types */
        switch (type)
        {
        case MT_HOBGOBLIN:
        case MT_ORC:
            wpns[0] = WT_ODAGGER;
            wpns[1] = WT_OSHORTSWORD;
            wpns[2] = WT_OSPEAR;
            break;

        case MT_TROLL:
            wpns[0] = WT_CLUB;
            wpns[1] = WT_CLUB;
            wpns[2] = WT_BATTLEAXE;
            break;

        case MT_ELF:
            wpns[0] = WT_ESHORTSWORD;
            wpns[1] = WT_ESPEAR;
            wpns[2] = WT_ELONGSWORD;
            break;

        case MT_BUGBEAR:
        case MT_CENTAUR:
        case MT_POLTERGEIST:
            wpns[0] = WT_MACE;
            wpns[1] = WT_FLAIL;
            wpns[2] = WT_BATTLEAXE;
            break;

        case MT_VAMPIRE:
        case MT_GNOME_KING:
        case MT_WATER_LORD:
        case MT_XVART:
            wpns[0] = WT_LONGSWORD;
            wpns[1] = WT_LONGSWORD;
            wpns[2] = WT_2SWORD;
            break;

        default:
            wpns[0] = WT_DAGGER;
            wpns[1] = WT_SHORTSWORD;
            wpns[2] = WT_SPEAR;
            break;
        }

        /* focus on the weakest weapon in the set */
        int weapon_idx = levy_element(weapon_count, 0.5, 1.0);

        item *weapon = item_new(IT_WEAPON, wpns[weapon_idx]);
        item_new_finetouch(weapon);
        inv_add(&nmonster->inv, weapon);

        /* wield the new weapon */
        nmonster->eq_weapon = weapon;
    }

    /* generate a ranged weapon and ammo */
    if (give_ranged)
    {
        weapon_t wpn_type;
        int ammo_id;

        switch (type)
        {
        case MT_KOBOLD:
            wpn_type = WT_SLING;
            ammo_id = AMT_SBULLET;
            break;
        case MT_CENTAUR:
            wpn_type = WT_CROSSBOW;
            ammo_id = AMT_BOLT;
            break;
        default: /* MT_HOBGOBLIN, MT_ORC, MT_ELF */
            wpn_type = WT_OBOW;
            ammo_id = AMT_OARROW;
            break;
        }

        item *ranged_wpn = item_new(IT_WEAPON, wpn_type);
        item_new_finetouch(ranged_wpn);
        inv_add(&nmonster->inv, ranged_wpn);
        nmonster->eq_weapon = ranged_wpn;

        item *ammo = item_new(IT_AMMO, ammo_id);
        item_new_finetouch(ammo);
        ammo->count = 5 + rand_0n(11);
        inv_add(&nmonster->inv, ammo);
    }

    /* initialize mimics */
    if (monster_flags(nmonster, MIMIC))
    {
        const int possible_types[] = { IT_AMULET, IT_GOLD, IT_RING, IT_GEM,
                                       IT_CONTAINER, IT_BOOK, IT_POTION,
                                       IT_SCROLL
                                     };

        /* put mimicked item into monster inventory */
        const int chosen_type = possible_types[rand_0n(8)];
        item *itm = item_new_by_level(chosen_type, Z(nmonster->pos));
        inv_add(&nmonster->inv, itm);

        /* the mimic is not known to be a monster */
        nmonster->unknown = true;
    }

    /* initialize AI */
    nmonster->action = monster_default_ai(nmonster);
    nmonster->player_pos = pos_invalid;
    nmonster->leader = leader;

    /* register monster with game */
    nmonster->oid = game_monster_register(nlarn, nmonster);

    /* set position */
    nmonster->pos = pos;

    /* link monster to tile */
    map_set_monster_at(game_map(nlarn, Z(pos)), pos, nmonster);

    /* add some members to the pack if we created a pack monster */
    if (monster_flags(nmonster, PACK) && !leader)
    {
        guint count = rand_1n(5);
        while (count > 0)
        {
            position mpos = map_find_space_in(game_map(nlarn, Z(pos)),
                                    rect_new_sized(pos, 4), LE_MONSTER, false);
            /* no space left? */
            if (!pos_valid(mpos)) break;

            /* valid position returned, place a pack member there */
            monster_new(type, mpos, nmonster->oid);
            count--;
        }
    }

    /* increment monster count */
    game_map(nlarn, Z(pos))->mcount++;

    return nmonster;
}

monster *monster_new_by_level(position pos)
{
    g_assert(pos_valid(pos));

    const int mlevel[] = {
        MT_KOBOLD,           // D1:   5
        MT_GIANT_ANT,        // D2:  11
        MT_ZOMBIE,           // D3:  17
        MT_CENTAUR,          // D4:  22
        MT_WHITE_DRAGON,     // D5:  27
        MT_FORVALAKA,        // D6:  33
        MT_STALKER,          // D7:  39
        MT_SHAMBLINGMOUND,   // D8:  42
        MT_MIMIC,            // D9:  46
        MT_BRONZE_DRAGON,    // D10: 50
        MT_PLATINUM_DRAGON,  // V1:  53
        MT_GREEN_URCHIN,     // V2:  56
        MT_DEMON_PRINCE      // V3
    };

    const int nlevel = Z(pos);
    int monster_id;

    if (nlevel == 0)
    {
        /* only town persons in town */
        monster_id = MT_TOWN_PERSON;
    }
    else
    {
        /* everything else in the caverns */
        int minstep = nlevel - 4;
        int maxstep = nlevel - 1;

        int monster_id_min;

        if (chance(2 * (gint64)game_difficulty(nlarn)))
            maxstep += 2;
        else if (chance(7 * ((gint64)game_difficulty(nlarn) + 1)))
            maxstep++;
        else if (chance(10))
            minstep--;

        if (minstep < 0)
            monster_id_min = MT_GIANT_BAT;
        else
            monster_id_min = mlevel[minstep] + 1;

        if (maxstep < 0)
            maxstep = 0;
        else if (maxstep > MAP_MAX - 2)
            maxstep = MAP_MAX - 2;

        int monster_id_max = mlevel[maxstep];

        do
        {
            monster_id = rand_m_n(monster_id_min, monster_id_max);
        }
        while ((monster_id < 0)
                || (monster_id >= MT_MAX)
                || nlarn->monster_genocided[monster_id]
                || chance(monster_type_reroll_chance(monster_id)));
    }

    return monster_new(monster_id, pos, NULL);
}

void monster_destroy(monster *m)
{
    g_assert(m != NULL && m->type < MT_MAX);

    /* free effects */
    while (m->effects->len > 0)
    {
        gpointer effect_id = g_ptr_array_remove_index(m->effects, m->effects->len - 1);
        effect *e = game_effect_get(nlarn, effect_id);
        effect_destroy(e);
    }

    g_ptr_array_free(m->effects, true);

    /* free inventory */
    if (m->inv)
        inv_destroy(m->inv, true);

    /* unregister monster */
    game_monster_unregister(nlarn, m->oid);

    /* decrement monster count */
    game_map(nlarn, Z(m->pos))->mcount--;

    /* free monster's FOV if existing */
    if (m->fv)
        fov_free(m->fv);

    /* free monster's cached path if existing */
    if (m->cached_path)
        path_destroy(m->cached_path);

    g_free(m);
}

void monster_serialize(gpointer oid, monster *m, cJSON *root)
{
    cJSON *mval;

    cJSON_AddItemToArray(root, mval = cJSON_CreateObject());
    cJSON_AddStringToObject(mval, "type", monster_t_string(monster_type(m)));
    cJSON_AddNumberToObject(mval, "oid", GPOINTER_TO_UINT(oid));
    cJSON_AddNumberToObject(mval, "hp_max", m->hp_max);
    cJSON_AddNumberToObject(mval, "hp", m->hp);
    cJSON_AddNumberToObject(mval,"pos", pos_val(m->pos));
    cJSON_AddNumberToObject(mval, "movement", m->movement);
    cJSON_AddStringToObject(mval, "action", monster_action_t_string(m->action));

    if (m->eq_weapon != NULL)
        cJSON_AddNumberToObject(mval, "eq_weapon",
                        GPOINTER_TO_UINT(m->eq_weapon->oid));

    if (m->number)
        cJSON_AddNumberToObject(mval, "number", m->number);

    cJSON_AddNumberToObject(mval, "visrange", m->visrange);


    if (m->leader)
        cJSON_AddNumberToObject(mval, "leader", GPOINTER_TO_UINT(m->leader));

    if (m->unknown)
        cJSON_AddTrueToObject(mval, "unknown");

    if (m->lastseen != 0)
    {
        cJSON_AddNumberToObject(mval,"lastseen", m->lastseen);
        cJSON_AddNumberToObject(mval,"player_pos", pos_val(m->player_pos));
    }

    /* inventory */
    if (inv_length(m->inv) > 0)
    {
        cJSON_AddItemToObject(mval, "inventory", inv_serialize(m->inv));
    }

    /* effects */
    if (m->effects->len > 0)
    {
        cJSON_AddItemToObject(mval, "effects", effects_serialize(m->effects));
    }
}

void monster_deserialize(cJSON *mser, game *g)
{
    cJSON *obj;
    monster *m = g_malloc0(sizeof(monster));

    const char *type_str = cJSON_GetStringValue(cJSON_GetObjectItem(mser, "type"));
    m->type = SAVE_ENUM_VALUE(monster_t, MT_MAX, type_str);
    guint oid = cJSON_GetObjectItem(mser, "oid")->valueint;
    m->oid = GUINT_TO_POINTER(oid);
    m->hp_max = cJSON_GetObjectItem(mser, "hp_max")->valueint;
    m->hp = cJSON_GetObjectItem(mser, "hp")->valueint;
    m->pos = game_load_position(cJSON_GetObjectItem(mser, "pos"),
                                "position of a monster");
    m->movement = cJSON_GetObjectItem(mser, "movement")->valueint;
    const char *action_str = cJSON_GetStringValue(cJSON_GetObjectItem(mser, "action"));
    m->action = SAVE_ENUM_VALUE(monster_action_t, G_MAXINT, action_str);

    if ((obj = cJSON_GetObjectItem(mser, "eq_weapon")))
        m->eq_weapon = game_item_get(nlarn, GUINT_TO_POINTER(obj->valueint));

    if ((obj = cJSON_GetObjectItem(mser, "number")))
        m->number = obj->valueint;

    m->visrange = cJSON_GetObjectItem(mser, "visrange")->valueint;

    if ((obj = cJSON_GetObjectItem(mser, "leader")))
    {
        guint leader = obj->valueint;
        m->leader = GUINT_TO_POINTER(leader);
    }

    if ((obj = cJSON_GetObjectItem(mser, "unknown")))
        m->unknown = obj->valueint;

    if ((obj = cJSON_GetObjectItem(mser, "lastseen")))
        m->lastseen = obj->valueint;

    if ((obj = cJSON_GetObjectItem(mser, "player_pos")))
    {
        pos_val(m->player_pos) = obj->valueint;

        /* the monster may not know where the player is, but it must not
           assume the player at a position outside of the map */
        if (!pos_valid(m->player_pos))
            m->player_pos = pos_invalid;
    }

    /* inventory */
    if ((obj = cJSON_GetObjectItem(mser, "inventory")))
        m->inv = inv_deserialize(obj);
    else
        m->inv = inv_new(m);

    /* effects */
    if ((obj = cJSON_GetObjectItem(mser, "effects")))
        m->effects = effects_deserialize(obj);
    else
        m->effects = g_ptr_array_new();

    /* add monster to game */
    g_hash_table_insert(g->monsters, m->oid, m);

    /* increase max_id to match used ids */
    if (oid > g->monster_max_id)
        g->monster_max_id = oid;

    /* increment the count of monsters of the map the monster is on */
    game_map(g, Z(m->pos))->mcount++;
}

int monster_hp_max(monster *m)
{
    g_assert(m != NULL && m->type < MT_MAX);
    return m->hp_max;
}

int monster_hp(monster *m)
{
    g_assert(m != NULL && m->type < MT_MAX);
    return m->hp;
}

void monster_hp_inc(monster *m, int amount)
{
    g_assert(m != NULL && m->type < MT_MAX);
    m->hp = min(m->hp + amount, m->hp_max);
}

gpointer monster_oid(monster *m)
{
    g_assert (m != NULL);
    return m->oid;
}

position monster_pos(monster *m)
{
    g_assert(m != NULL && m->type < MT_MAX);
    return m->pos;
}

static int monster_map_element(monster *m)
{
    if (monster_type(m) == MT_XORN)
        return LE_XORN;

    if (monster_flags(m, FLY))
        return LE_FLYING_MONSTER;

    if (monster_flags(m, SWIM))
        return LE_SWIMMING_MONSTER;

    return LE_MONSTER;
}

int monster_valid_dest(map *m, position pos, int map_elem)
{
    /* only civilians use LE_GROUND and can't move through the player */
    if (map_elem == LE_GROUND && pos_identical(pos, nlarn->p->pos))
        return false;

    switch (map_tiletype_at(m, pos))
    {
    case LT_WALL:
        return (map_elem == LE_XORN);

    case LT_DEEPWATER:
        if (map_elem == LE_SWIMMING_MONSTER)
            return true;
        // else fall through
    case LT_LAVA:
        return (map_elem == LE_FLYING_MONSTER);

    default:
        /* the map tile must be passable */
        return map_pos_passable(m, pos);
    }
}

int monster_pos_set(monster *m, map *mp, position target)
{
    g_assert(m != NULL && mp != NULL && pos_valid(target));

    if (map_pos_validate(mp, target, monster_map_element(m), false))
    {
        /* remove current reference to monster from tile */
        map_set_monster_at(monster_map(m), m->pos, NULL);

        /* set new position */
        m->pos = target;

        /* set reference to monster on tile */
        map_set_monster_at(mp, target, m);

        return true;
    }

    return false;
}

monster_t monster_type(monster *m)
{
    g_assert(m != NULL);
    return m->type;
}

bool monster_unknown(monster *m)
{
    g_assert (m != NULL);
    return m->unknown;
}

void monster_unknown_set(monster *m, bool what)
{
    g_assert (m != NULL);
    m->unknown = what;
}

inventory **monster_inv(monster *m)
{
    g_assert (m != NULL);
    return &m->inv;
}

static bool monster_nearby(monster *m)
{
    /* different level */
    if (Z(m->pos) != Z(nlarn->p->pos))
        return false;

    return fov_get(nlarn->p->fv, m->pos);
}

bool monster_in_sight(monster *m)
{
    g_assert (m != NULL);

    /* player is blind */
    if (player_effect(nlarn->p, ET_BLINDNESS))
        return false;

    /* different level */
    if (Z(m->pos) != Z(nlarn->p->pos))
        return false;

    /* invisible monster, player has no infravision */
    if (monster_flags(m, INVISIBLE) && !player_effect(nlarn->p, ET_INFRAVISION))
        return false;

    return fov_get(nlarn->p->fv, m->pos);
}

static const char *get_town_person_name(int value)
{
    // various jobs
    const char *npc_desc[] = { N_("peasant woman"), N_("old man"), N_("old woman"),
                               N_("little boy"), N_("young girl"), N_("fisherman"),
                               N_("midwife"), N_("errand boy"), N_("bar maid"),
                               N_("stable-lad"), N_("innkeeper"), N_("woodcutter"),
                               N_("carpenter"), N_("clerk"), N_("barber"),
                               N_("teacher"), N_("town guard"), N_("postman"),
                               N_("cobbler"), N_("baker"), N_("merchant"),
                               N_("clergyman"), N_("student"), N_("blacksmith"),
                               N_("nurse"), N_("seamstress"), N_("cartwright"),
                               N_("student"), N_("sales clerk"), N_("miller")
                             };
    if (value >= 30)
        return _("peasant");

    return _(npc_desc[value]);
}

monster_action_t monster_action(monster *m)
{
    g_assert (m != NULL);

    return m->action;
}

// Takes visibility into account.
// For the real name, use monster_name() directly.
/* the monster's apparent translated name, including grammar metadata */
static const char *monster_get_name_raw(monster *m)
{
    /* only show real names of invisible monsters in
     * wizard mode when full visibility is enabled */
    if (!monster_in_sight(m) && !game_fullvis(nlarn))
        return _("unseen monster");

    if (monster_type(m) == MT_TOWN_PERSON)
        return get_town_person_name(m->number);

    return _(monster_data[m->type].name);
}

const char *monster_get_name(monster *m)
{
    return noun_phrase(monster_get_name_raw(m), ART_NONE, GC_NOM, false, false);
}

const char *monster_get_name_art(monster *m, article_t article,
                                 grammar_case gcase, gboolean capitalise)
{
    return noun_phrase(monster_get_name_raw(m), article, gcase, false, capitalise);
}

const char* monster_type_plural_name(monster_t mt, const int count)
{
    if (count > 1)
    {
        if (monster_data[mt].plural_name == NULL)
        {
            /* need a static buffer to return to calling functions */
            static char buf[61] = { 0 };
            g_snprintf(buf, 60, "%ss", monster_type_name(mt));
            return buf;
        }
        else
        {
            return noun_phrase(_(monster_data[mt].plural_name),
                               ART_NONE, GC_NOM, true, false);
        }
    }

    return monster_type_name(mt);
}

void monster_die(monster *m, struct player *p)
{
    g_assert(m != NULL);

    /* if the player can see the monster describe the event */
    /* Also give a message for invisible monsters you killed yourself
       (the xp gain gives this away anyway). */
    if (monster_in_sight(m)
            || (p != NULL && map_pos_is_visible(monster_map(m),
                    p->pos, monster_pos(m))))
    {
        const char *message;

        /* give a different message if a servant is expired */
        if (monster_action(m) == MA_SERVE && m->number == 0)
            message = _("%s disappears!");
        else
            message = _("%s dies!");

        log_add_entry(nlarn->log, message,
                      monster_get_name_art(m, ART_DEF, GC_NOM, true));
    }

    /* make sure mimics never leave the mimicked item behind */
    if (monster_flags(m, MIMIC) && inv_length(m->inv) > 0)
    {
        inv_del(&m->inv, 0);
    }

    /* drop stuff the monster carries */
    if (inv_length(m->inv))
    {
        /* Did it fall into water? */
        const int tile = map_tiletype_at(monster_map(m), monster_pos(m));
        if (tile == LT_DEEPWATER || tile == LT_LAVA)
        {
            int count = 0;
            while (inv_length(m->inv) > 0)
            {
                item *it = inv_get(m->inv, 0);
                if (item_is_unique(it))
                {
                    /* teleport the item to safety */
                    inv_del_element(&m->inv, it);
                    map_item_add(game_map(nlarn, Z(nlarn->p->pos)), it);
                }
                else
                {
                    inv_del(&m->inv, 0);
                    count++;
                }
            }
            if (count && monster_nearby(m))
                log_add_entry(nlarn->log, _("You hear a splash!"));
        }
        else
        {
            /* dump items on the floor */
            inventory **floor = map_ilist_at(monster_map(m), monster_pos(m));
            while (inv_length(m->inv) > 0)
            {
                item *i = inv_get(m->inv, 0);
                // Drop all non-weapon non-ammo items, all weapons/ammo picked
                // up by the monster, all unique weapons, but only one third
                // of the starting weapons and ammo.
                if ((i->type != IT_WEAPON && i->type != IT_AMMO) || i->picked_up
                        || (i->type == IT_WEAPON && weapon_is_unique(i)) || chance(33)) {
                    /* Ensure the flag is always reset.
                       Reset before inv_add: stackable items (e.g. ammo) may be
                       merged into an existing stack and destroyed inside inv_add,
                       so accessing i afterwards would be a use-after-free. */
                    i->picked_up = false;
                    inv_add(floor, i);
                } else {
                    item_destroy(i);
                }

                inv_del(&m->inv, 0);
            }
        }
    }

    /* reward experience, but not for summoned monsters */
    if (p != NULL && (monster_action(m) != MA_SERVE))
    {
        player_exp_gain(p, monster_exp(m));
        p->stats.monsters_killed[m->type] += 1;
    }

    /* unlink the monster from its map */
    map_set_monster_at(monster_map(m), m->pos, NULL);

    /* assure that the monster's hp indicates that the monster is dead */
    if (m->hp > 0)
        m->hp = 0;

    /* add the monster to the list of dead monsters */
    g_ptr_array_add(nlarn->dead_monsters, m);
}

void monster_level_enter(monster *m, struct map *l)
{
    g_assert (m != NULL && l != NULL);

    sobject_t source = map_sobject_at(monster_map(m), m->pos);
    sobject_t target;
    position npos;
    const char *what = NULL;
    const char *how  = N_("comes");

    /* check if the monster used the stairs */
    switch (source)
    {
    case LS_CAVERNS_EXIT:
        target = LS_CAVERNS_ENTRY;
        what = N_("through");
        break;

    case LS_CAVERNS_ENTRY:
        target = LS_CAVERNS_EXIT;
        what = N_("through");
        break;

    case LS_STAIRSDOWN:
        target = LS_STAIRSUP;
        what = N_("down");
        break;

    case LS_STAIRSUP:
        target = LS_STAIRSDOWN;
        what = N_("up");
        break;

    case LS_ELEVATORDOWN:
        target = LS_ELEVATORUP;
        what = N_("down");
        break;

    case LS_ELEVATORUP:
        target = LS_ELEVATORDOWN;
        what = N_("up");
        break;

    default:
        target = LS_NONE;
    }

    /* determine new position */
    if (target)
    {
        /* monster came through a map entrance */
        npos = map_find_sobject(l, target);
    }
    else
    {
        /* monster fell through a trap door */
        npos = map_find_space(l, LE_MONSTER, false);
    }

    /* validate new position */
    if (pos_identical(nlarn->p->pos, npos))
    {
        /* player is standing at the target position */
        how = N_("squeezes past");
        npos = map_find_space_in(l, rect_new_sized(npos, 1), LE_MONSTER, false);
    }

    /* this also covers the case that no free space has been found */
    if (!map_pos_validate(l, npos, LE_MONSTER, false))
    {
        /* the position somehow isn't valid */
        return;
    }

    /* remove monster from old map  */
    map *oldmap = game_map(nlarn, Z(m->pos));
    map_set_monster_at(oldmap, m->pos, NULL);

    /* put monster into map */
    monster_pos_set(m, l, npos);

    /* reset the information of the player's last known position */
    m->lastseen = 0;

    /* log the event */
    if (monster_in_sight(m) && target)
    {
        log_add_entry(nlarn->log, _("%s %s %s %s."), monster_get_name_art(m, ART_DEF, GC_NOM, true),
                      _(how), _(what), so_get_desc(target));
    }
}

void monster_move(gpointer *oid __attribute__((unused)), monster *m, game *g)
{
    /* expire summoned monsters */
    if (monster_action(m) == MA_SERVE
            && !monster_effect(m, ET_CHARM_MONSTER))
    {
        m->number--;

        if (m->number == 0)
        {
            /* expired */
            monster_die(m, g->p);
            return;
        }
    }

    if (monster_hp(m) < 1)
        /* Monster is already dead. */
        return;

    position mpos = monster_pos(m);

    /* modify effects */
    monster_effects_expire(m);

    /* regenerate / inflict poison upon monster. */
    if (!monster_regenerate(m, g->gtime, g->difficulty))
        /* the monster died */
        return;

    /* damage caused by map effects */
    damage *dam = map_tile_damage(monster_map(m), monster_pos(m),
                                  monster_flags(m, FLY)
                                  || monster_effect(m, ET_LEVITATION));

    /* deal damage caused by floor effects */
    if ((dam != NULL) && !(m = monster_damage_take(m, dam)))
        /* the monster died */
        return;

    /* move the monster only if it is on the same map as the player or
       an adjacent map */
    bool map_adjacent = (Z(mpos) == Z(g->p->pos)
                             || (Z(mpos) == Z(g->p->pos) - 1)
                             || (Z(mpos) == Z(g->p->pos) + 1)
                             || (Z(mpos) == MAP_CMAX && Z(g->p->pos) == 0)
                            );
    if (!map_adjacent)
        return;

    // Corrode items engulfed by gelatinuous cubes every three turns
    if (MT_GELATINOUSCUBE == monster_type(m) && game_turn(nlarn) % 3 == 0)
        inv_erode(&m->inv, IET_CORRODE, monster_in_sight(m), NULL);

    // Update the monster's knowledge of player's position.
    if (monster_player_visible(m)
            || (player_effect(g->p, ET_AGGRAVATE_MONSTER)
                && pos_distance(m->pos, g->p->pos) < 15))
    {
        monster_update_player_pos(m, g->p->pos);
    }

    /* add the monster's speed to the monster's movement points */
    m->movement += monster_speed(m);

    /* let the monster make a move as long it has movement points left */
    while (m->movement >= NORMAL)
    {
        /* reduce the monster's movement points */
        m->movement -= NORMAL;

        /* update monsters action */
        if (monster_update_action(m, MA_NONE) && monster_in_sight(m))
        {
            /* the monster has chosen a new action and the player
               can see the new action, so let's describe it */

            if (m->action == MA_ATTACK && monster_sound(m))
            {
                const char *sound = monster_sound(m);
                log_add_entry(g->log,
                              sound[strlen(sound) - 1] == 's'
                                  ? _("%s %ses!") : _("%s %ss!"),
                              monster_name_art(m, ART_DEF, GC_NOM, true),
                              sound);
            }
            else if (m->action == MA_FLEE)
            {
                log_add_entry(g->log, _("%s turns to flee!"),
                        monster_get_name_art(m, ART_DEF, GC_NOM, true));
            }
        }

        /* Let the monster have a look at the items at its current position.
           If it chose to pick up something, the turn is over */
        if (monster_items_pickup(m))
            return;

        /* let the monster equip a weapon:
           if it returns true, the turn is over */
        if (monster_attack_available(m, ATT_WEAPON) &&
                inv_length_filtered(m->inv, item_filter_weapon) > 1 &&
                monster_weapon_wield(m))
            return;

        /* determine monster's next move */
        position m_npos = monster_pos(m);

        switch (m->action)
        {
        case MA_FLEE:
            m_npos = monster_move_flee(m, g->p);
            break;

        case MA_REMAIN:
            /* Sgt. Stan Still - do nothing */
            break;

        case MA_WANDER:
            m_npos = monster_move_wander(m, g->p);
            break;

        case MA_ATTACK:
            /* monster tries a ranged attack */
            if (monster_player_visible(m)
                    && monster_player_ranged_attack(m, g->p))
                return;

            m_npos = monster_move_attack(m, g->p);
            break;

        case MA_CONFUSION:
            m_npos = monster_move_confused(m, g->p);
            break;

        case MA_SERVE:
            m_npos = monster_move_serve(m, g->p);
            break;

        case MA_CIVILIAN:
            m_npos = monster_move_civilian(m, g->p);
            break;

        case MA_NONE:
            /* possibly a bug */
            break;
        }

        /* ******** if new position has been found - move the monster ********* */
        /* The movement functions may return a position outside of the map,
           e.g. when a confused monster on the edge of the map stumbles
           into a random direction. Such a position must not be used to
           look up anything on the map: the monster does not move. */
        if (pos_valid(m_npos) && !pos_identical(m_npos, monster_pos(m)))
        {
            /* get the monster's current map */
            map *mmap = monster_map(m);

            /* get stationary object at the monster's target position */
            sobject_t target_st = map_sobject_at(mmap, m_npos);

            /* vampires won't step onto mirrors */
            if ((m->type == MT_VAMPIRE) && (target_st == LS_MIRROR))
            {
                /* No movement - FIXME: should try to move around it */
            }

            else if (pos_identical(g->p->pos, m_npos))
            {
                /* The monster bumps into the player who is invisible to the
                   monster, thus the monster gains knowledge over the player's
                   current position. */
                monster_update_player_pos(m, g->p->pos);

                log_add_entry(g->log, _("%s bumps into you."),
                        monster_get_name_art(m, ART_DEF, GC_NOM, true));
            }

            /* check for door */
            else if ((target_st == LS_CLOSEDDOOR) && monster_flags(m, HANDS))
            {
                /* dim-witted or confused monster are unable to open doors */
                if (monster_int(m) < 4 || monster_effect_get(m, ET_CONFUSION))
                {
                    /* notify the player if the door is visible */
                    if (monster_in_sight(m))
                    {
                        log_add_entry(g->log, _("%s bumps into the door."),
                                      monster_get_name_art(m, ART_DEF, GC_NOM, true));
                    }
                }
                else
                {
                    /* the monster is capable of opening the door */
                    map_sobject_set(mmap, m_npos, LS_OPENDOOR);

                    /* notify the player if the door is visible */
                    if (monster_in_sight(m))
                    {
                        log_add_entry(g->log, _("%s opens the door."),
                                      monster_get_name_art(m, ART_DEF, GC_NOM, true));
                    }
                }
            }

            /* set the monsters new position */
            else
            {
                /* check if the new position is valid for this monster */
                if (map_pos_validate(mmap, m_npos, monster_map_element(m), false))
                {
                    /* the new position is valid -> reposition the monster */
                    position old_pos = monster_pos(m);
                    monster_pos_set(m, mmap, m_npos);

                    /* a fleeing monster with hands and sufficient intelligence
                       may close the open door it just stepped away from */
                    if (m->action == MA_FLEE
                            && monster_flags(m, HANDS)
                            && monster_int(m) > 6
                            && !monster_effect_get(m, ET_CONFUSION)
                            && map_sobject_at(mmap, old_pos) == LS_OPENDOOR
                            && pos_distance(monster_pos(m), g->p->pos) > 4)
                    {
                        map_sobject_set(mmap, old_pos, LS_CLOSEDDOOR);

                        if (monster_in_sight(m))
                            log_add_entry(g->log, _("%s closes the door."),
                                          monster_get_name_art(m, ART_DEF, GC_NOM, true));
                    }
                }
                else
                {
                    /* the new position is invalid */
                    map_tile_t nle = map_tiletype_at(mmap, m_npos);

                    switch (nle)
                    {
                        case LT_TREE:
                        case LT_WALL:
                            if (monster_in_sight(m))
                            {
                                log_add_entry(g->log, _("%s bumps into %s."),
                                        monster_get_name_art(m, ART_DEF, GC_NOM, true),
                                        noun_phrase(mt_get_desc_raw(nle), ART_NONE, GC_ACC, false, false));
                            }
                            break;

                        case LT_LAVA:
                        case LT_DEEPWATER:
                            if (monster_in_sight(m)) {
                                log_add_entry(g->log, _("%s sinks into %s."),
                                        monster_get_name_art(m, ART_DEF, GC_NOM, true),
                                        noun_phrase(mt_get_desc_raw(nle), ART_NONE, GC_DAT, false, false));
                            }
                            monster_die(m, g->p);
                            break;

                        default:
                            /* just do not move */
                            break;
                    }
                }

                /* check for traps */
                if (map_trap_at(mmap, monster_pos(m)))
                {
                    if (!monster_trap_trigger(m))
                        return; /* trap killed the monster */
                }

            } /* end new position */
        } /* end monster repositioning */
    } /* while movement >= NORMAL */

    /* increment count of turns since when player was last seen */
    if (m->lastseen) m->lastseen++;
}

void monster_polymorph(monster *m, int max_level)
{
    g_assert (m != NULL);

    /* Collect the monster types the monster may turn into: every type up
       to the demon lords which has not been genocided and does not exceed
       the level limit. Picking one of these, instead of rolling the dice
       until a suitable type shows up, terminates even if there is none. */
    monster_t candidates[MT_DEMON_PRINCE];
    guint ncandidates = 0;

    for (monster_t type = 0; type < MT_DEMON_PRINCE; type++)
    {
        if (!monster_is_genocided(type)
                && monster_data[type].level <= max_level)
        {
            candidates[ncandidates++] = type;
        }
    }

    /* nothing to turn into: the monster remains what it is */
    if (ncandidates == 0)
        return;

    /* make sure mimics never leave the mimicked item behind */
    if (monster_flags(m, MIMIC) && inv_length(m->inv) > 0)
    {
        inv_del(&m->inv, 0);
    }

    const map_element_t old_elem = monster_map_element(m);
    m->type = candidates[rand_0n(ncandidates)];

    /* if the new monster can't survive in this terrain, kill it */
    const map_element_t new_elem = monster_map_element(m);

    /* We need to temporarily remove the monster from its tile
       as monster_valid_dest() tests if there is a monster on
       the tile and hence would always return false. */
    map_set_monster_at(monster_map(m), m->pos, NULL);

    /* check if the position would be valid... */
    bool valid_pos = monster_valid_dest(monster_map(m), m->pos, new_elem);

    /* ...and restore the monster to its position */
    map_set_monster_at(monster_map(m), m->pos, m);

    if (!valid_pos)
    {
        if (monster_in_sight(m))
        {
            /* briefly display the new monster before it dies */
            display_paint_screen(nlarn->p);
            display_nap(250);

            switch (old_elem)
            {
            case LE_FLYING_MONSTER:
                log_add_entry(nlarn->log, _("%s falls into the %s!"),
                              monster_get_name_art(m, ART_DEF, GC_NOM, true),
                              noun_phrase(mt_get_desc_raw(map_tiletype_at(monster_map(m), m->pos)),
                                          ART_NONE, GC_ACC, false, false));
                break;
            case LE_SWIMMING_MONSTER:
                log_add_entry(nlarn->log, _("%s sinks like a rock!"),
                              monster_get_name_art(m, ART_DEF, GC_NOM, true));
                break;
            case LE_XORN:
                log_add_entry(nlarn->log, _("%s is trapped in the wall!"),
                              monster_get_name_art(m, ART_DEF, GC_NOM, true));
                break;
            default:
                break;
            }
        }
        monster_die(m, nlarn->p);
    }
    else
    {
        /* get the relative amount of hp left */
        float relative_hp = (float)m->hp / (float)m->hp_max;

        /* Determine the new maximum hitpoints for the new monster
           type and set the monster's current hit points to the
           relative value of the monster's remaining hit points. */
        m->hp_max = divert(monster_type_hp_max(m->type), 10);
        m->hp = (int)(m->hp_max * relative_hp);
    }
}

int monster_items_pickup(monster *m)
{
    g_assert(m != NULL);

    // The town people never take your stuff.
    if (monster_type(m) == MT_TOWN_PERSON)
        return false;

    /* monsters affected by levitation can't pick up stuff */
    if (monster_effect(m, ET_LEVITATION))
        return false;

    bool pick_up = false;
    inventory **tinv = map_ilist_at(monster_map(m), m->pos);
    for (guint idx = 0; idx < inv_length(*tinv); idx++)
    {
        item *it = inv_get(*tinv, idx);
        item_t typ = it->type;
        const char *pickup_desc = _("%s picks up %s.");

        /*  rust monster eats metal stuff */
        if (m->type == MT_RUST_MONSTER && IM_IRON == item_material(it))
        {
            if (monster_in_sight(m))
            {
                gchar *buf = item_describe(it,
                        player_item_identified(nlarn->p, it), false, false);

                log_add_entry(nlarn->log, _("%s touches %s with its antennae."),
                        monster_get_name_art(m, ART_DEF, GC_NOM, true), buf);
                g_free(buf);
            }

            item_erode(tinv, it, IET_RUST, monster_in_sight(m));

            return true;
        }

        if (m->type == MT_LEPRECHAUN && ((typ == IT_GEM) || (typ == IT_GOLD)))
        {
            /* leprechauns collect treasures */
            pick_up = true;
        }
        else if (it->type == IT_WEAPON && monster_attack_available(m, ATT_WEAPON))
        {
            /* monster can attack with weapons */
            if (m->eq_weapon == NULL)
                pick_up = true;
            /* compare this weapon with the weapon the monster wields */
            else if (weapon_damage(m->eq_weapon) < weapon_damage(it))
                pick_up = true;
        }
        else if (m->type == MT_GELATINOUSCUBE)
        {
            /* gelatinous cubes engulf all items */
            pick_up = true;
            pickup_desc = _("%s engulfs %s.");
        }

        if (pick_up)
        {
            // The monster will picked up the item.
            if (monster_in_sight(m))
            {
                gchar *buf = item_describe(it, player_item_identified(nlarn->p, it),
                                           false, false);

                log_add_entry(nlarn->log, pickup_desc,
                        monster_get_name_art(m, ART_DEF, GC_NOM, true), buf);
                g_free(buf);
            }

            inv_del_element(tinv, it);
            /* Flag the item as picked up to ensure we drop it on death.
               Set before inv_add: stackable items may be merged into an
               existing stack and destroyed inside inv_add, so accessing
               'it' afterwards would be a use-after-free. */
            it->picked_up = true;
            inv_add(&m->inv, it);

            /* finish this turn after picking up an item */
            return true;
        } /* end if pick_up */
    } /* end foreach item */

    return false;
}

guint monster_attack_count(monster *m)
{
    guint count = 0;

    while (count < G_N_ELEMENTS(monster_data[m->type].attacks)
            && monster_data[m->type].attacks[count].type != ATT_NONE)
    {
        count++;
    }

    return count;
}

attack monster_attack(monster *m, guint num)
{
    g_assert (m != NULL && num <= monster_attack_count(m));

    return monster_data[m->type].attacks[num - 1];
}

static int monster_breath_attack(monster *m, player *p, attack att)
{
    g_assert(att.type == ATT_BREATH);

    /* generate damage */
    damage *dam = damage_new(att.damage, att.type, att.base + game_difficulty(nlarn),
                             DAMO_MONSTER, m);

    /* the attack might have a random amount */
    if (att.rand > 0)
        dam->amount += rand_0n(att.rand);

    if (monster_in_sight(m))
    {
        log_add_entry(nlarn->log, _("%s breathes %s!"),
                      monster_get_name_art(m, ART_DEF, GC_NOM, true),
                      noun_phrase(monster_breath_desc_raw(att.damage),
                                  ART_INDEF, GC_ACC, false, false));
    }
    else
    {
        log_add_entry(nlarn->log, _("%s spews forth from nowhere!"),
                      noun_phrase(monster_breath_desc_raw(att.damage),
                                  ART_INDEF, GC_NOM, false, true));
    }

    /* handle the breath */
    map_trajectory(m->pos, p->pos, &(dam->dam_origin),
                   monster_breath_hit, dam, NULL, true,
                   monster_breath_data[att.damage].glyph,
                   monster_breath_data[att.damage].fg, true);

    /* the damage is copied in monster_breath_hit(), thus destroy the
       original damage here */
    damage_free(dam);

    return false;
}

static int modified_attack_amount(int amount, int damage_type)
{
    if (damage_type == DAM_POISON)
        return amount + (game_difficulty(nlarn) + 1)/2;

    return amount + game_difficulty(nlarn)/2;
}

bool monster_is_friendly(monster *m)
{
    g_assert(m != NULL);
    return m->action == MA_SERVE || m->action == MA_CIVILIAN;
}

void monster_attack_monster(monster *attacker, monster *target)
{
    g_assert(attacker != NULL && target != NULL);

    /* pick a random attack */
    attack att = monster_attack(attacker, rand_1n(monster_attack_count(attacker) + 1));
    if (att.type == ATT_NONE || att.type == ATT_BREATH)
        return;

    bool either_visible = monster_in_sight(attacker) || monster_in_sight(target);

    int amount;
    if (att.type == ATT_WEAPON)
    {
        amount = (attacker->eq_weapon != NULL)
                 ? weapon_damage(attacker->eq_weapon) : 1;
    }
    else
    {
        amount = att.base + monster_level(attacker)
                 + rand_0n(game_difficulty(nlarn) + 2);
    }
    if (att.rand) amount += rand_1n(att.rand);

    damage *dam = damage_new(att.damage, att.type, amount, DAMO_MONSTER, attacker);

    if (dam->type == DAM_PHYSICAL)
    {
        if (either_visible)
            log_add_entry(nlarn->log, _("%s %s %s."),
                          monster_get_name_art(attacker, ART_DEF, GC_NOM, true),
                          _(monster_attack_verb[att.type]),
                          monster_get_name_art(target, ART_DEF, GC_ACC, false));
        monster_damage_take(target, dam);
    }
    else
    {
        /* Only physical attacks make sense between monsters for now */
        damage_free(dam);
    }
}

void monster_player_attack(monster *m, player *p)
{
    g_assert(m != NULL && p != NULL);

    map *mmap = game_map(nlarn, Z(m->pos));

    /* the player is not at the monster's last known position */
    if (!pos_identical(m->player_pos, p->pos))
    {
        /* check if a friendly monster is blocking the path */
        monster *blocker = map_get_monster_at(mmap, m->player_pos);
        if (blocker != NULL && monster_is_friendly(blocker))
        {
            monster_attack_monster(m, blocker);
            return;
        }

        if (!map_is_monster_at(mmap, p->pos) && monster_in_sight(m))
        {
            log_add_entry(nlarn->log, _("%s bashes into thin air."),
                    monster_get_name_art(m, ART_DEF, GC_NOM, true));
        }

        m->lastseen++;

        return;
    }

    /* player is invisible and monster tries to hit player */
    if (player_effect(p, ET_INVISIBILITY) && !(monster_flags(m, INFRAVISION)
                                               || monster_effect(m, ET_INFRAVISION))
            && chance(65))
    {
        if (monster_in_sight(m))
        {
            log_add_entry(nlarn->log, _("%s misses wildly."),
                          monster_get_name_art(m, ART_DEF, GC_NOM, true));
        }
        return;
    }

    /* choose a random attack type */
    attack att = monster_attack(m, rand_1n(monster_attack_count(m) + 1));

    /* No attack has been found. Return to calling function. */
    if (att.type == ATT_NONE) return;

    /* handle breath attacks separately */
    if (att.type == ATT_BREATH)
    {
        monster_breath_attack(m, p, att);
        return;
    }

    /* generate damage */
    damage *dam = damage_new(att.damage, att.type,
                        modified_attack_amount(att.base, att.damage),
                        DAMO_MONSTER, m);

    /* a toxin carried alongside the attack gets its own, separate chance
       to affect the player once the primary damage has been applied */
    dam->toxin = att.toxin;
    dam->toxin_chance = att.toxin_chance
        + ((att.toxin == ET_POISON) ? (game_difficulty(nlarn) + 1)/2
                                     : game_difficulty(nlarn)/2);

    /* deal with random damage (spirit naga) */
    if (dam->type == DAM_RANDOM)
    {
        dam->type = rand_1n(DAM_MAX);

        // we need to adjust the damage amount for the different attack types
        if (dam->type < DAM_BLINDNESS)
        {
            // these expect the amount of removed HPs
            dam->amount = rand_m_n(15, 35);
        }
        else if (dam->type < DAM_STEAL_ITEM)
        {
            // these expect a probability
            dam->amount = 50;
        }
    }

    if (dam->type == DAM_DEC_RND)
        dam->type = rand_m_n(DAM_DEC_CON, DAM_DEC_RND);

    bool beheaded = false;
    /* set damage for weapon attacks */
    if (att.type == ATT_WEAPON)
    {
        /* make monster size affect weapon damage */
        int base = m->eq_weapon ? weapon_damage(m->eq_weapon) : 1;
        dam->amount = base + (int)rand_0n(game_difficulty(nlarn) + 2)
                      + monster_level(m) + 2 * (monster_size(m) - MEDIUM) / 25;

        /* the vorpal blade has a chance to behead the player */
        if (m->eq_weapon && m->eq_weapon->id == WT_VORPALBLADE && chance(5))
        {
            const int INSTANT_KILL = 10000;

            gchar *wdesc = item_describe_gc(m->eq_weapon,
                    player_item_known(p, m->eq_weapon), true, true, GC_DAT);

            log_add_entry(nlarn->log, _("%s beheads you with %s!"),
                          monster_get_name_art(m, ART_DEF, GC_NOM, true), wdesc);
            g_free(wdesc);

            dam->amount = INSTANT_KILL;
            beheaded = true;
        }
    }
    else if (dam->type == DAM_PHYSICAL)
    {
        /* increase damage with difficulty */
        dam->amount = att.base
                      + monster_level(m)
                      + rand_0n(game_difficulty(nlarn) + 2);
    }

    /* add variable damage */
    if (att.rand) dam->amount += rand_1n(att.rand);

    /* half damage if player is protected against spirits */
    if (player_effect(p, ET_SPIRIT_PROTECTION) && monster_flags(m, SPIRIT))
    {
        if (dam->type == DAM_PHYSICAL)
        {
            /* halve physical damage */
            dam->amount >>= 1;
        }
        else
        {
            log_add_entry(nlarn->log, _("%s %s you, but nothing happens."),
                monster_get_name_art(m, ART_DEF, GC_NOM, true), _(monster_attack_verb[att.type]));

            damage_free(dam);

            return;
        }
    }

    /* handle some damage types here */
    switch (dam->type)
    {
    case DAM_STEAL_GOLD:
    case DAM_STEAL_ITEM:
        if (monster_player_rob(m, p, (dam->type == DAM_STEAL_GOLD) ? IT_GOLD : IT_ALL))
        {
            /* teleport away; the thief stays put if there is no free
               space on the entire map */
            position tpos = map_find_space(mmap, LE_MONSTER, false);
            if (pos_valid(tpos))
                monster_pos_set(m, mmap, tpos);
        }

        damage_free(dam);
        break;

    case DAM_RUST:
        monster_item_rust(m, p);
        p->attacked = true;
        damage_free(dam);
        break;

    case DAM_REM_ENCH:
        monster_item_disenchant(m, p);
        p->attacked = true;
        damage_free(dam);
        break;

    default:
        if (!beheaded && (att.type != ATT_GAZE || !player_effect(p, ET_BLINDNESS)))
        {
            /* log the attack */
            log_add_entry(nlarn->log, _("%s %s you."), monster_get_name_art(m, ART_DEF, GC_NOM, true),
                          _(monster_attack_verb[att.type]));
        }
        /* 50% chance of reflecting adjacent gazes */
        if (att.type == ATT_GAZE && player_effect(p, ET_REFLECTION)
                && chance(50))
        {
            if (!player_effect(p, ET_BLINDNESS))
                log_add_entry(nlarn->log, _("The gaze is reflected harmlessly."));
        }
        else
            player_damage_take(p, dam, PD_MONSTER, m->type);
        break;
    }
}

int monster_player_ranged_attack(monster *m, player *p)
{
    g_assert(m != NULL && p != NULL);

    /* choose a random attack type */
    attack att = monster_attack(m, rand_1n(monster_attack_count(m) + 1));

    if (att.type == ATT_SHOOT)
    {
        /* don't use ranged attack when adjacent; fall back to melee */
        if (pos_adjacent(m->pos, p->pos))
            return false;

        /* find ammo in monster inventory for descriptions and trajectory colour */
        item *ammo_item = NULL;
        for (guint i = 0; i < inv_length(m->inv); i++)
        {
            item *it = inv_get(m->inv, i);
            if (it->type == IT_AMMO) { ammo_item = it; break; }
        }

        /* no ammo available (e.g. monster received melee loadout) */
        if (ammo_item == NULL)
            return false;

        /* no ranged weapon equipped (e.g. lost in a metamorphosis) */
        if (m->eq_weapon == NULL)
            return false;

        if (!player_effect(p, ET_BLINDNESS))
        {
            gchar *adesc = item_describe(ammo_item,
                    player_item_known(nlarn->p, ammo_item), true, false);
            log_add_entry(nlarn->log, _("%s shoots %s at you."),
                          monster_get_name_art(m, ART_DEF, GC_NOM, true), adesc);
            g_free(adesc);
        }

        /* pick trajectory appearance from ammo material */
        wchar_t glyph = item_glyph(IT_AMMO);
        colour_t traj_colour = item_colour(ammo_item);

        /* fire a single round; it is tracked separately from the rest of
           the stack so it can survive on the ground afterwards, exactly
           like a player-fired shot does */
        item *fired_ammo = (ammo_item->count > 1)
            ? item_split(ammo_item, 1) : ammo_item;
        if (fired_ammo == ammo_item)
            inv_del_element(&m->inv, ammo_item);

        damage_originator damo = { DAMO_MONSTER, m };
        map_trajectory(m->pos, p->pos, &damo, weapon_shoot_hit,
                       m->eq_weapon, fired_ammo, false, glyph, traj_colour, false);

        return true;
    }

    if (att.type == ATT_GAZE && chance(att.base/3))
    {
        if (!player_effect(p, ET_BLINDNESS))
        {
            log_add_entry(nlarn->log, _("%s %s you."), monster_get_name_art(m, ART_DEF, GC_NOM, true),
                          _(monster_attack_verb[att.type]));
        }
        if (player_effect(p, ET_REFLECTION))
        {
            if (!player_effect(p, ET_BLINDNESS))
                log_add_entry(nlarn->log, _("The gaze is reflected harmlessly."));
        }
        else
        {
            damage *dam = damage_new(att.damage, att.type,
                    att.base + game_difficulty(nlarn), DAMO_MONSTER, m);

            player_damage_take(p, dam, PD_MONSTER, m->type);
        }
        return true;
    }
    if (att.type != ATT_BREATH)
        return false;

    return monster_breath_attack(m, p, att);
}

monster *monster_damage_take(monster *m, damage *dam)
{
    struct player *p = NULL;

    g_assert(m != NULL && dam != NULL);

    if (dam->dam_origin.ot == DAMO_PLAYER)
        p = (player *)dam->dam_origin.originator;

    if (game_wizardmode(nlarn) && fov_get(nlarn->p->fv, m->pos))
        log_add_entry(nlarn->log, damage_to_str(dam));

    int hp_orig = m->hp;

    switch (dam->type)
    {
    case DAM_PHYSICAL:
        dam->amount -= monster_ac(m);
        bool monster_bleeds = monster_flags(m, HEAD)
            && (!monster_flags(m, UNDEAD))
            && (!monster_flags(m, DEMON));

        if (dam->amount < 1 && monster_in_sight(m))
        {
            log_add_entry(nlarn->log, _("%s isn't hurt."),
                    monster_get_name_art(m, ART_DEF, GC_NOM, true));
        }
        else if(dam->amount > 0 && monster_bleeds)
        {
            position spill_pos = pos_invalid;
            if (p)
            {
                // spill blood in the direction of the blow
                direction dir = pos_direction(p->pos, monster_pos(m));
                spill_pos = pos_move(monster_pos(m), dir);
            }
            else if (dam->dam_origin.ot == DAMO_MONSTER)
            {
                monster *src = (monster *)dam->dam_origin.originator;
                direction dir = pos_direction(monster_pos(src), monster_pos(m));
                spill_pos = pos_move(monster_pos(m), dir);
            }
            else
            {
                // spill blood at the monster's position
                spill_pos = monster_pos(m);
            }

            if (pos_valid(spill_pos)) {
                map_spill_set(game_map(nlarn, Z(monster_pos(m))),
                    spill_pos, BLOOD_RED);
            }
        }
        break;

    case DAM_MAGICAL:
        if (monster_flags(m, RES_MAGIC))
        {
            dam->amount /= monster_level(m);
            if (monster_in_sight(m))
            {
                log_add_entry(nlarn->log, dam->amount > 0
                            ? _("%s partly resists the magic.")
                            : _("%s resists the magic."),
                        monster_get_name_art(m, ART_DEF, GC_NOM, true));
            }
        }
        break;

    case DAM_FIRE:
        if (monster_flags(m, RES_FIRE))
        {
            /*
             * The monster's fire resistance reduces the damage taken
             * by 10% per monster level
             */
            dam->amount -= (guint)(((float)dam->amount / 100) *
                 /* prevent uint wrap around for monsters with level > 10 */
                 (min(monster_level(m), 10) * 10));
            if (monster_in_sight(m))
            {
                log_add_entry(nlarn->log, dam->amount > 0
                            ? _("%s partly resists the flames.")
                            : _("%s resists the flames."),
                        monster_get_name_art(m, ART_DEF, GC_NOM, true));
            }
        }
        break;

    case DAM_COLD:
        if (monster_flags(m, RES_COLD))
        {
            /*
             * The monster's cold resistance reduces the damage taken
             * by 10% per monster level
             */
            dam->amount -= (guint)(((float)dam->amount / 100) *
                 /* prevent uint wrap around for monsters with level > 10 */
                 (min(monster_level(m), 10) * 10));
            if (monster_in_sight(m))
            {
               log_add_entry(nlarn->log, dam->amount > 0
                        ? _("%s partly resists the cold.")
                        : _("%s loves the cold."),
                    monster_get_name_art(m, ART_DEF, GC_NOM, true));
            }
        }
        break;

    case DAM_ACID:
        if (monster_flags(m, RES_ACID))
        {
            /*
             * The monster's acid resistance reduces the damage taken
             * by 10% per monster level
             */
            dam->amount -= (guint)(((float)dam->amount / 100) *
                 /* prevent uint wrap around for monsters with level > 10 */
                 (min(monster_level(m), 10) * 10));
            if (monster_in_sight(m))
            {
                log_add_entry(nlarn->log, dam->amount > 0
                            ? _("%s partly resists the acid.")
                            : _("%s resists the acid."),
                        monster_get_name_art(m, ART_DEF, GC_NOM, true));
            }
        }
        break;

    case DAM_WATER:
        if (monster_flags(m, SWIM))
            dam->amount = 0;
        break;

    case DAM_ELECTRICITY:
        if (monster_flags(m, RES_ELEC))
        {
            dam->amount = 0;
            if (monster_in_sight(m))
            {
                log_add_entry(nlarn->log, _("%s is not affected!"),
                        monster_get_name_art(m, ART_DEF, GC_NOM, true));
            }
        }
        /* double damage for flying monsters */
        else if (monster_flags(m, FLY) || monster_effect(m, ET_LEVITATION))
        {
            dam->amount *= 2;
            // special message?
        }
        break;

    default:
        break;
    }

    /* subtract damage from HP;
     * prevent adding to HP after resistance has lowered damage amount */
    m->hp -= max(0, dam->amount);

    if (game_wizardmode(nlarn) && fov_get(nlarn->p->fv, m->pos))
        log_add_entry(nlarn->log, "[applied: %d]", hp_orig - m->hp);

    if (m->hp < hp_orig)
    {
        /* monster has been hit */
        if (m->type == MT_METAMORPH)
        {
            /*
             * The metamorph transforms if HP is low.
             * Get the percentage of hitpoints the metamorph has left.
             * If this is less than 80%, the metamorph will turn into
             * another monster that will usually be more dangerous.
             */
            float relative_hp = (float)m->hp / (float)m->hp_max;

            if ((m->hp > 0) && (relative_hp < 0.8))
            {
                char *wdesc = NULL;
                /* copy the phrase as it lives in a transient buffer */
                g_autofree char *old_name = g_strdup(
                        monster_name_art(m, ART_DEF, GC_NOM, true));
                bool seen_old = monster_in_sight(m);
                m->type = MT_BRONZE_DRAGON + rand_0n(9);
                bool seen_new = monster_in_sight(m);

                /* Determine the new maximum hitpoints for the new monster
                   type and set the monster's current hit points to the
                   relative value of the metamorphs remaining hit points. */
                if (relative_hp < 0.1) relative_hp = 0.1;
                m->hp_max = divert(monster_type_hp_max(m->type), 10);
                m->hp = (int)(m->hp_max * relative_hp);

                /* Drop the weapon if the monster the metamorph turned
                   into can not handle weapons. */
                if (m->eq_weapon && !monster_attack_available(m, ATT_WEAPON))
                {
                    /* If the monster stepped on a trap p is NULL, thus we
                       need to use nlarn->p here. */
                    wdesc = item_describe(m->eq_weapon,
                                    player_item_known(nlarn->p, m->eq_weapon),
                                    false, false);

                    inv_del_element(&m->inv, m->eq_weapon);
                    inv_add(map_ilist_at(monster_map(m), m->pos), m->eq_weapon);
                    m->eq_weapon = NULL;
                }

                if (p && (seen_old || seen_new))
                {
                    if (seen_old && wdesc != NULL)
                    {
                        log_add_entry(nlarn->log, _("%s drops %s."),
                                        old_name, wdesc);
                    }

                    if (seen_old && seen_new)
                    {
                        log_add_entry(nlarn->log, _("%s turns into %s!"),
                                old_name,
                                monster_get_name_art(m, ART_INDEF, GC_ACC, false));
                    }
                    else if (seen_old)
                    {
                        log_add_entry(nlarn->log, _("%s vanishes!"),
                                        old_name);
                    }
                    else
                    {
                        log_add_entry(nlarn->log, _("%s suddenly appears!"),
                                monster_get_name_art(m, ART_INDEF, GC_NOM, true));
                    }
                }

                if (wdesc != NULL) g_free(wdesc);
            }
        }
    }

    if (m->hp < 1)
    {
        /* monster dies */
        monster_die(m, p);
        m = NULL;
    }

    g_free(dam);

    return m;
}

bool monster_update_action(monster *m, monster_action_t override)
{
    monster_action_t naction; /* new action */

    if (override > MA_NONE)
    {
        /* set the monster's action to the requested value */
        m->action = override;

        /* if the monster is to be a servant, set its lifetime */
        if (override == MA_SERVE)
        {
            /* FIXME: it would be nice to have a variable amount of turns */
            m->number = 100;
        }
        return true;
    }

    /* handle some easy action updates before the more difficult decisions */
    switch (m->action)
    {
        case MA_SERVE:     /* once servant, forever servant */
        case MA_CIVILIAN:  /* town people never change their behaviour */
        case MA_CONFUSION: /* confusion is removed by monster_effect_del() */
        case MA_REMAIN:    /* status set by hold monster/sleep/being trapped */
            return false;
            break;

        default:
            /* continue to evaluate... */
            break;
    }

    /* max. number of turns a monster will look for the player */
    guint mtime = monster_int(m) + 25 + (5 * game_difficulty(nlarn));
    bool low_hp = (m->hp < (monster_hp_max(m) / 4));

    if (monster_flags(m, MIMIC) && m->unknown)
    {
        /* stationary monsters */
        naction = MA_REMAIN;
    }
    else if ((low_hp && (monster_int(m) > 4)) || monster_effect(m, ET_SCARED))
    {
        /* low HP or very scared => FLEE from player */
        naction = MA_FLEE;
    }
    else if (m->lastseen && (m->lastseen < mtime))
    {
        /* after having spotted the player, aggressive monster will follow
           the player for a certain amount of time turns, afterwards loose
           interest. Passive monsters never pursue. */
        naction = monster_flags(m, PASSIVE) ? MA_WANDER : MA_ATTACK;
    }
    else
    {
        /* if no action could be found, return to original behaviour */
        naction = MA_WANDER;
    }

    if (naction != m->action)
    {
        m->action = naction;
        return true;
    }

    return false;
}

void monster_update_player_pos(monster *m, position ppos)
{
    g_assert (m != NULL);

    /* Not for civilians or servants: the first don't care,
       the latter just know. This allows to use player_pos
       and lastseen for other purposes. */
    monster_action_t ma = monster_action(m);
    if (ma == MA_SERVE || ma == MA_CIVILIAN)
        return;

    m->player_pos = ppos;
    m->lastseen = 1;
}

bool monster_regenerate(monster *m, time_t gtime, int difficulty)
{
    /* temporary var for effect */
    effect *e;

    g_assert(m != NULL);

    /* number of turns between occasions */
    /* modify frequency by difficulty: more regeneration, less poison */
    int frequency = difficulty << 1;

    /* handle regeneration */
    if (monster_flags(m, REGENERATE) && (m->hp < monster_hp_max(m)))
    {
        // regenerate every (10 - difficulty) turns,
        // or every turn starting on difficulty 10
        if ( (difficulty >= 10) || (gtime % (10 - difficulty) == 0) )
            m->hp++;
    }

    /* handle poison */
    if ((e = monster_effect_get(m, ET_POISON)))
    {
        if ((gtime - e->start) % (22 + frequency) == 0)
        {
            m->hp -= e->amount;
        }

        if (m->hp < 1)
        {
            /* monster died from poison */
            monster_die(m, NULL);
            return false;
        }
    }

    return true;
}

item *get_mimic_item(monster *m)
{
    g_assert(m && monster_flags(m, MIMIC));

    /* polymorphed mimics may not pose as items */
    if (inv_length(m->inv) > 0)
        return inv_get(m->inv, 0);

    return NULL;
}

char *monster_desc(monster *m)
{
    const char *injury = NULL;

    g_assert (m != NULL);

    GString *desc = g_string_new(NULL);

    /* describe mimic as mimicked item */
    if (monster_unknown(m) && inv_length(m->inv) > 0)
    {
        item *it = get_mimic_item(m);
        gchar *item_desc= item_describe(it, player_item_known(nlarn->p, it),
                                        false, false);

        g_string_append_printf(desc, _("You see %s there"), item_desc);
        g_free(item_desc);

        return g_string_free(desc, false);
    }

    int hp_rel = (((float) m->hp / (float) monster_hp_max(m)) * 100);

    /* prepare health status description */
    if (m->hp == monster_hp_max(m))
        injury = N_("uninjured");
    else if (hp_rel > 80)
        injury = N_("slightly injured");
    else if (hp_rel > 20)
        injury = N_("injured");
    else if (hp_rel > 10)
        injury = N_("heavily injured");
    else
        injury = N_("critically injured");

    /* for fighting civilians, find the hostile target in FOV */
    monster *fight_target = (m->action == MA_CIVILIAN)
                            ? monster_nearest_hostile_to(m, m->pos)
                            : NULL;

    const char *action_desc = (fight_target != NULL) ? N_("fighting")
                                                      : monster_ai_desc[m->action];

    /* the injury and activity descriptions are attributive adjectives;
       translations may carry adjective ending placeholders */
    g_autofree char *adjectives = (action_desc != NULL)
        ? g_strdup_printf("%s, %s", _(injury), _(action_desc))
        : g_strdup(_(injury));

    g_string_append(desc, noun_phrase_adj(monster_get_name_raw(m), adjectives,
                                          ART_INDEF, GC_NOM, false, false));

    if (game_wizardmode(nlarn))
    {
        /* show monster's hp and max hp in wizard mode */
        g_string_append_printf(desc, " %s(%d/%d hp)",
            m->leader ? "(pack member) " : "",
            m->hp, m->hp_max);
    }

    if (m->eq_weapon != NULL)
    {
        /* describe the weapon the monster wields */
        gchar *weapon_desc = item_describe_gc(m->eq_weapon,
                        player_item_known(nlarn->p, m->eq_weapon),
                        true, false, GC_DAT);

        g_string_append_printf(desc, _(", armed with %s"), weapon_desc);
        g_free(weapon_desc);
    }

    if (fight_target != NULL)
    {
        g_string_append_printf(desc, _(", attacking %s"),
                monster_get_name_art(fight_target, ART_DEF, GC_DAT, false));
    }

    /* add effect description */
    if (m->effects->len > 0)
    {
        char **desc_list = strv_new();

        for (guint i = 0; i < m->effects->len; i++)
        {
            effect *e = game_effect_get(nlarn, g_ptr_array_index(m->effects, i));

            if (effect_get_desc(e))
            {
                strv_append_unique(&desc_list, effect_get_desc(e));
            }
        }

        char *effects = g_strjoinv(", ", desc_list);
        g_strfreev(desc_list);

        g_string_append_printf(desc, " (%s)", effects);

        g_free(effects);
    }

    return g_string_free(desc, false);
}

wchar_t monster_glyph(monster *m)
{
    g_assert (m != NULL);

    if (m->unknown && inv_length(m->inv) > 0)
    {
        item *it = inv_get(m->inv, 0);
        return item_glyph(it->type);
    }
    else
    {
        return monster_data[m->type].glyph;
    }
}

colour_t monster_color(monster *m)
{
    g_assert (m != NULL);

    if (m->unknown && inv_length(m->inv) > 0)
    {
        item *it = inv_get(m->inv, 0);
        return item_colour(it);
    }
    else
    {
        return monster_data[m->type].colour;
    }
}

void monster_genocide(monster_t monster_id)
{
    g_assert(monster_id < MT_MAX);

    nlarn->monster_genocided[monster_id] = true;
    GList *mlist = g_hash_table_get_values(nlarn->monsters);

    /* purge genocided monsters */
    for (GList *iter = mlist; iter != NULL; iter = iter->next)
    {
        monster *monst = (monster *)iter->data;
        if (monster_is_genocided(monst->type) && monst->hp > 0)
        {
            map_set_monster_at(monster_map(monst), monst->pos, NULL);

            /* add the monster to the game's list of dead monsters */
            g_ptr_array_add(nlarn->dead_monsters, monst);
        }
    }

    /* free the memory returned by g_hash_table_get_values() */
    g_list_free(mlist);

    /* destroy all monsters that have been genocided */
    game_remove_dead_monsters(nlarn);
}

int monster_is_genocided(monster_t monster_id)
{
    g_assert(monster_id < MT_MAX);
    return nlarn->monster_genocided[monster_id];
}

effect *monster_effect_add(monster *m, effect *e)
{
    g_assert(m != NULL && e != NULL);
    bool vis_effect = false;

    if (e->type == ET_SLEEP && monster_flags(m, RES_SLEEP))
    {
        /* the monster is resistant to sleep */
        effect_destroy(e);
        e = NULL;
    }
    else if (e->type == ET_POISON && monster_flags(m, RES_POISON))
    {
        /* the monster is poison resistant */
        effect_destroy(e);
        e = NULL;
    }
    else if (e->type == ET_LEVITATION && monster_flags(m, FLY))
    {
        /* levitation has no effect on flying monsters */
        effect_destroy(e);
        e = NULL;
    }
    else if (e->type == ET_CONFUSION && monster_flags(m, RES_CONF))
    {
        /* the monster is resistant against confusion */
        effect_destroy(e);
        e = NULL;
    }

    /* one time effects */
    if (e && e->turns == 1)
    {
        switch (e->type)
        {
        case ET_INC_HP:
            {
                int hp_orig = m->hp;
                m->hp += min ((m->hp_max  * e->amount) / 100, m->hp_max);

                if (m->hp > hp_orig)
                    vis_effect = true;
            }

            break;

        case ET_MAX_HP:
            if (m->hp < m->hp_max)
            {
                m->hp = m->hp_max;
                vis_effect = true;
            }
            break;

        default:
            /* nothing happens */
            break;
        }
    }
    else if (e)
    {
        /* multi-turn effects */
        e = effect_add(m->effects, e);

        /* if it's confusion, set the monster's "AI" accordingly */
        if (e && e->type == ET_CONFUSION) {
            monster_update_action(m, MA_CONFUSION);
        }

        /* charm monster turns monsters into servants */
        if (e && e->type == ET_CHARM_MONSTER) {
            monster_update_action(m, MA_SERVE);
        }

        /* no action if monster is held or sleeping */
        if (e && (e->type == ET_HOLD_MONSTER || e->type == ET_SLEEP || e->type == ET_TRAPPED))
        {
            monster_update_action(m, MA_REMAIN);
        }
    }

    /* show message if monster is visible */
    if (e && monster_in_sight(m)
        && effect_get_msg_m_start(e)
        && (e->turns > 0 || vis_effect))
    {
        const char *msg = effect_get_msg_m_start(e);
        log_add_entry(nlarn->log, msg,
                      monster_get_name_art(m, ART_DEF, GC_NOM,
                                           g_str_has_prefix(msg, "%s")));
    }

    /* clean up one-time effects */
    if (e && e->turns == 1)
    {
        effect_destroy(e);
        e = NULL;
    }

    return e;
}

int monster_effect_del(monster *m, effect *e)
{
    int result;

    g_assert(m != NULL && e != NULL);

    /* log info if the player can see the monster */
    if (monster_in_sight(m) && effect_get_msg_m_stop(e))
    {
        const char *msg = effect_get_msg_m_stop(e);
        log_add_entry(nlarn->log, msg,
                      monster_get_name_art(m, ART_DEF, GC_NOM,
                                           g_str_has_prefix(msg, "%s")));
    }

    if ((result = effect_del(m->effects, e)))
    {
        /* if confusion or charm is finished, set the AI back to the default */
        if (e->type == ET_CONFUSION || e->type == ET_CHARM_MONSTER) {
            monster_update_action(m, monster_default_ai(m));
        }

        /* end of holding, sleeping or being trapped */
        if (e->type == ET_HOLD_MONSTER || e->type == ET_SLEEP || e->type == ET_TRAPPED)
        {
            /* only reset the AI when no other "idling" effect is left */
            if (!monster_effect(m, ET_HOLD_MONSTER)
                    && !monster_effect(m, ET_SLEEP)
                    && !monster_effect(m, ET_TRAPPED))
            {
                monster_update_action(m, monster_default_ai(m));
            }
        }

        effect_destroy(e);
    }

    return result;
}

effect *monster_effect_get(monster *m , effect_t type)
{
    g_assert(m != NULL && type < ET_MAX);
    return effect_get(m->effects, type);
}

int monster_effect(monster *m, effect_t type)
{
    g_assert(m != NULL && type < ET_MAX);
    return effect_query(m->effects, type);
}

void monster_effects_expire(monster *m)
{
    guint idx = 0;

    g_assert(m != NULL);

    while (idx < m->effects->len)
    {
        gpointer effect_id = g_ptr_array_index(m->effects, idx);
        effect *e = game_effect_get(nlarn, effect_id);

        if (e->type == ET_TRAPPED)
        {
            /* if the monster is incapable of movement don't decrease
               trapped counter */
            if (monster_effect(m, ET_HOLD_MONSTER)
                    || monster_effect(m, ET_SLEEP))
            {
                idx++;
                continue;
            }
        }

        if (effect_expire(e) == -1)
        {
            /* effect has expired */
            monster_effect_del(m, e);
        }
        else
        {
            idx++;
        }
    }
}

static inline monster_action_t monster_default_ai(monster *m)
{
    return monster_data[m->type].default_ai;
}

static bool monster_player_visible(monster *m)
{
    /* monster is blinded */
    if (monster_effect(m, ET_BLINDNESS))
        return false;

    /* monster's visibility range */
    int monster_visrange;

    if (player_effect(nlarn->p, ET_STEALTH) || monster_effect(m, ET_TRAPPED))
        // If the player is stealthy, monsters will only recognize them when
        // standing next to them. Also being trapped reduces the range of
        // visibility to one surrounding tile.
        monster_visrange = 1;
    else
        monster_visrange = m->visrange;

    /* determine if the monster can see the player */
    if (pos_distance(monster_pos(m), nlarn->p->pos) > monster_visrange)
        return false;

    /* check if the player is invisible and if the monster has infravision */
    if (player_effect(nlarn->p, ET_INVISIBILITY)
        && !(monster_flags(m, INFRAVISION) || monster_effect(m, ET_INFRAVISION)))
        return false;

    /* determine if player's position is visible from monster's position */
    return map_pos_is_visible(monster_map(m), m->pos, nlarn->p->pos);
}

static bool monster_attack_available(monster *m, attack_t type)
{
    bool available = false;
    int pos = 1;
    int c = monster_attack_count(m);

    while (pos <= c)
    {
        attack att = monster_attack(m, pos);

        if (att.type == type)
        {
            available = true;
            break;
        }

        pos++;
    }

    return available;
}

static bool monster_weapon_wield(monster *m)
{
    item *orig_weapon = m->eq_weapon;

    for (guint idx = 0; idx < inv_length_filtered(m->inv, item_filter_weapon); idx++)
    {
        item *w = inv_get_filtered(m->inv, idx, item_filter_weapon);
        if (weapon_is_ranged(w)) continue;
        /* compare this weapon with the weapon the monster wields */
        if (!(m->eq_weapon) || weapon_damage(m->eq_weapon) < weapon_damage(w)) {
            /* FIXME: weapon effects */
            m->eq_weapon = w;
        }
    }

    if (orig_weapon == m->eq_weapon)
    {
        /* nothing changed */
        return false;
    }

    /* show message if the monster swapped the weapon and is visible */
    if (monster_in_sight(m))
    {
        gchar *buf = item_describe(m->eq_weapon, player_item_identified(nlarn->p,
                                m->eq_weapon), true, false);

        log_add_entry(nlarn->log, _("%s wields %s."), monster_get_name_art(m, ART_DEF, GC_NOM, true), buf);
        g_free(buf);
    }

    return true;
}

static bool monster_item_disenchant(monster *m, struct player *p)
{
    g_assert (m != NULL && p != NULL);

    /* disenchant random item */
    if (!inv_length(p->inventory))
    {
        /* empty inventory */
        return false;
    }

    item *it = inv_get(p->inventory, rand_0n(inv_length(p->inventory)));

    /* log the attack */
    log_add_entry(nlarn->log, _("%s hits you."),
                  monster_get_name_art(m, ART_DEF, GC_NOM, true));

    /* Don't destroy the potion of cure dianthroritis. */
    if (it->type == IT_POTION && it->id == PO_CURE_DIANTHR)
        return (inv_length(p->inventory) > 1);

    // Blessed items have a 50% chance of resisting the disenchantment.
    if (it->blessed && chance(50))
    {
        gchar *desc = item_describe_gc(it, player_item_known(nlarn->p, it),
                                    (it->count == 1), true, GC_NOM);

        desc[0] = g_ascii_toupper(desc[0]);
        log_add_entry(nlarn->log, (it->count == 1)
                      ? _("%s resists the attack.")
                      : _("%s resist the attack."),
                      desc);

        it->blessed_known = true;
        g_free(desc);
        return true;
    }
    log_add_entry(nlarn->log, _("You feel a sense of loss."));

    if (item_is_optimizable(it->type))
    {
        item_disenchant(it);
    }
    else
    {
        player_item_destroy(p, it);
    }

    return true;
}

/**
 * Special monster attack: rust players armour.
 *
 * @param m the attacking monster
 * @param p the player
 *
 */
static bool monster_item_rust(monster *m, struct player *p)
{
    item **it;

    g_assert(m != NULL && p != NULL);

    /* get a random piece of armour to damage */
    if ((it = player_get_random_armour(p, false)))
    {
        gchar *buf = item_describe(*it,
                player_item_identified(nlarn->p, *it), false, true);

        log_add_entry(nlarn->log, _("%s touches %s with its antennae."),
                monster_get_name_art(m, ART_DEF, GC_NOM, true), buf);
        g_free(buf);

        *it = item_erode(&p->inventory, *it, IET_RUST, true);
        return true;
    }
    else
    {
        log_add_entry(nlarn->log, _("Nothing happens."));
        return false;
    }
}

static bool monster_player_rob(monster *m, struct player *p, item_t item_type)
{
    item *it = NULL;

    g_assert (m != NULL && p != NULL);

    /* if player has a device of no theft abort the theft */
    if (player_effect(p, ET_NOTHEFT))
        return false;

    /* Leprechaun robs only gold */
    if (item_type == IT_GOLD)
    {
        /* get amount of gold pieces carried by the player */
        guint player_gold = player_get_gold(p);

        if (player_gold > 0)
        {
            /* steel gold carried by the player */
            it = item_new(IT_GOLD, rand_1n(1 + (player_gold >> 1)));
            player_remove_gold(p, it->count);

            log_add_entry(nlarn->log, _("%s picks your pocket. "
                          "Your purse feels lighter."),
                          monster_get_name_art(m, ART_DEF, GC_NOM, true));
        }
        else
        {
            /* grab gold at player's position */
            inventory **floor = map_ilist_at(monster_map(m), p->pos);
            if (inv_length_filtered(*floor, item_filter_gold))
            {
                it = inv_get_filtered(*floor, 0, item_filter_gold);
                inv_del_element(floor, it);

                if (monster_in_sight(m))
                {
                    log_add_entry(nlarn->log,
                            _("%s picks up some gold at your feet."),
                            monster_get_name_art(m, ART_DEF, GC_NOM, true));
                }
            }
        }
    }
    else if (item_type == IT_ALL) /* must be the nymph */
    {
        if (inv_length(p->inventory))
        {
            bool was_equipped = false;

            it = inv_get(p->inventory, rand_0n(inv_length(p->inventory)));
            gchar *buf = item_describe(it, player_item_known(p, it), false, false);

            if ((was_equipped = player_item_is_equipped(p, it)))
            {
                if (it->cursed)
                {
                    /* cursed items can't be stolen */
                    log_add_entry(nlarn->log, _("%s tries to steal %s but fails."),
                                  monster_get_name_art(m, ART_DEF, GC_NOM, true), buf);

                    it->blessed_known = true;
                    g_free(buf);

                    /* return true as there are things to steal */
                    return true;
                }

                player_item_unequip(p, NULL, it, true);
            }

            if (it->count > 1)
            {
                /* the player has multiple items. Steal only one. */
                it = item_split(it, rand_1n(it->count));
                g_free(buf);
                buf = item_describe(it, player_item_known(p, it), false, false);
            }
            else
            {
                /* this item's count is one. Steal exactly this one. */
                inv_del_element(&p->inventory, it);
            }

            if (was_equipped)
            {
                log_add_entry(nlarn->log, _("%s nimbly removes %s and steals it."),
                              monster_get_name_art(m, ART_DEF, GC_NOM, true), buf);
            }
            else
            {
                log_add_entry(nlarn->log, _("%s picks your pocket and steals %s."),
                              monster_get_name_art(m, ART_DEF, GC_NOM, true), buf);
            }

            g_free(buf);
        }
    }

    /* if item / gold has been stolen, add it to the monster's inventory */
    if (it)
    {
        inv_add(&m->inv, it);
        return true;
    }
    else
    {
        log_add_entry(nlarn->log, _("%s couldn't find anything to steal."),
                      monster_get_name_art(m, ART_DEF, GC_NOM, true));

        return false;
    }
}

static char *monster_get_fortune(const char *fortune_file)
{
    /* array of pointers to fortunes */
    static GPtrArray *fortunes = NULL;

    if (!fortunes)
    {
        /* Read the entire fortune file at once and split it into lines. */
        gchar *content = NULL;

        if (!g_file_get_contents(fortune_file, &content, NULL, NULL))
        {
            /* can't find file */
            return "Help me! I can't find the fortune file!";
        }

        fortunes = g_ptr_array_new();

        char **lines = g_strsplit(content, "\n", -1);
        g_free(content);

        for (guint idx = 0; lines[idx] != NULL; idx++)
        {
            /* strip a trailing carriage return (files edited on Windows) */
            char *line = g_strchomp(lines[idx]);

            /* skip empty lines (e.g. the one after the final newline) */
            if (line[0] == '\0')
            {
                g_free(lines[idx]);
                continue;
            }

            g_ptr_array_add(fortunes, line);
        }

        /* free the vector, but not the lines - those live in fortunes */
        g_free(lines);
    }

    if (fortunes->len == 0)
        return "Help me! The fortune file is empty!";

    return g_ptr_array_index(fortunes, rand_0n(fortunes->len));
}

static position monster_find_next_pos_to(monster *m, position dest)
{
    g_assert(m != NULL);
    g_assert(pos_valid(dest));

    /* next position */
    position npos = monster_pos(m);

    /* the cached path is no longer usable if the destination has
       changed, it has been fully consumed, or the monster did not
       actually arrive where the previous step expected it to be (e.g.
       it spent the turn opening a door instead of moving through it) */
    if (m->cached_path != NULL
            && (!pos_identical(m->cached_path_goal, dest)
                || !pos_identical(m->cached_path_pos, monster_pos(m))
                || g_queue_is_empty(m->cached_path->path)))
    {
        path_destroy(m->cached_path);
        m->cached_path = NULL;
    }

    /* a moment ago a search for this very destination failed; do not
       immediately retry the (expensive, possibly map-wide) search every
       single turn - a genuinely unreachable destination stays unreachable
       for a while */
    if (m->cached_path == NULL && m->cached_path_failed
            && pos_identical(m->cached_path_goal, dest)
            && game_turn(nlarn) < m->cached_path_retry_after)
    {
        return npos;
    }

    /* find a new path to the destination */
    if (m->cached_path == NULL)
    {
        m->cached_path = path_find(monster_map(m), monster_pos(m), dest,
                                   monster_map_element(m));
        m->cached_path_goal = dest;
        m->cached_path_failed = (m->cached_path == NULL);

        if (m->cached_path_failed)
            m->cached_path_retry_after = game_turn(nlarn) + 10;
    }

    if (m->cached_path && !g_queue_is_empty(m->cached_path->path))
    {
        path_element *el = g_queue_pop_head(m->cached_path->path);
        npos = el->pos;
        m->cached_path_pos = npos;
    }

    return npos;
}

static position monster_move_wander(monster *m, struct player *p __attribute__((unused)))
{
    int tries = 0;
    position npos;

    if (m->leader)
    {
        /* monster is part of a pack */
        monster *leader = game_monster_get(nlarn, m->leader);

        if (!leader)
        {
            /* It seems that the leader was killed.
               From now on, wander aimlessly */
            m->leader = NULL;
        } else {
            /* stay close to the pack leader */
            if (pos_distance(monster_pos(m), monster_pos(leader)) > 4)
                return monster_find_next_pos_to(m, monster_pos(leader));
        }
    }

    do
    {
        npos = pos_move(m->pos, rand_1n(GD_MAX));
        tries++;
    }
    while (tries < GD_MAX
            && !map_pos_validate(monster_map(m), npos, monster_map_element(m),
                                 false));

    /* new position has not been found, reset to current position */
    if (tries == GD_MAX) npos = monster_pos(m);

    return npos;
}

/* Returns true when m is set up to shoot at p and has a clear line of fire.
   "Set up" means: ranged weapon equipped, ammo in inventory, player visible
   and not adjacent.  "Clear" means no other monster lies on the ray between
   m and p that would intercept the shot. */
static bool monster_has_clear_shot(monster *m, player *p)
{
    if (m->eq_weapon == NULL || !weapon_is_ranged(m->eq_weapon))
        return false;

    if (!monster_player_visible(m) || pos_adjacent(monster_pos(m), p->pos))
        return false;

    /* ammo check */
    bool has_ammo = false;
    for (guint i = 0; i < inv_length(m->inv); i++)
    {
        if (inv_get(m->inv, i)->type == IT_AMMO) { has_ammo = true; break; }
    }
    if (!has_ammo)
        return false;

    /* check that no monster stands on the line between m and p */
    map *mmap = monster_map(m);
    GList *ray = map_ray(mmap, monster_pos(m), p->pos);
    if (!ray)
        return false;

    bool clear = true;
    /* skip source (first element) and target (last element) */
    for (GList *iter = ray->next; iter != NULL && iter->next != NULL; iter = iter->next)
    {
        position pos;
        pos_val(pos) = GPOINTER_TO_UINT(iter->data);
        if (map_get_monster_at(mmap, pos) != NULL)
        {
            clear = false;
            break;
        }
    }
    g_list_free(ray);
    return clear;
}

static position monster_move_attack(monster *m, struct player *p)
{
    position npos = monster_pos(m);
    map *mmap = monster_map(m);

    /* ranged-weapon monsters retreat when the player gets within melee range;
       when already adjacent, only flee if faster than the player — otherwise
       there is no escape and melee is the only sensible option */
    if (m->eq_weapon != NULL && weapon_is_ranged(m->eq_weapon)
            && m->lastseen == 1
            && pos_distance(monster_pos(m), m->player_pos) < 3
            && (!pos_adjacent(monster_pos(m), m->player_pos)
                || monster_speed(m) > player_get_speed(p)))
    {
        return monster_move_flee(m, p);
    }

    /* ranged monster with ammo and clear LOS: hold position and let the
       next round's ranged-attack attempt do the shooting */
    if (monster_has_clear_shot(m, p))
        return monster_pos(m);

    /* monster is standing next to player */
    if (pos_adjacent(monster_pos(m), m->player_pos) && (m->lastseen == 1))
    {
        monster_player_attack(m, p);

        /* monster's position might have changed (teleport) */
        if (!pos_identical(npos, monster_pos(m)))
            log_add_entry(nlarn->log, _("%s vanishes."), monster_name_art(m, ART_DEF, GC_NOM, true));

        return monster_pos(m);
    }

    /* attack an adjacent friendly monster */
    for (int dir = 1; dir < GD_MAX; dir++)
    {
        position adj = pos_move(monster_pos(m), dir);
        if (!pos_valid(adj) || Z(adj) != Z(monster_pos(m))) continue;
        monster *adj_m = map_get_monster_at(mmap, adj);
        if (adj_m != NULL && monster_is_friendly(adj_m))
        {
            monster_attack_monster(m, adj_m);
            return monster_pos(m);
        }
    }

    /* monster is standing on a map exit and the player has left the map */
    if (pos_identical(monster_pos(m), m->player_pos)
            && map_is_exit_at(mmap, monster_pos(m)))
    {
        int newmap;

        switch (map_sobject_at(mmap, monster_pos(m)))
        {
        case LS_STAIRSDOWN:
        case LS_CAVERNS_ENTRY:
            newmap = Z(m->pos) + 1;
            break;

        case LS_STAIRSUP:
        case LS_CAVERNS_EXIT:
            newmap = Z(m->pos) - 1;
            break;

        case LS_ELEVATORDOWN:
            /* move into the volcano from the town: the first volcano
               map follows the last map of the caverns */
            newmap = MAP_CMAX;
            break;

        case LS_ELEVATORUP:
            /* volcano monster enters the town */
            newmap = 0;
            break;

        default:
            newmap = Z(m->pos);
            break;
        }

        /* change the map */
        monster_level_enter(m, game_map(nlarn, newmap));

        return monster_pos(m);
    }

    /* when the player is not currently visible, look for friendly monsters
       to target instead */
    if (m->lastseen != 1)
    {
        if (!m->fv) m->fv = fov_new();
        fov_calculate(m->fv, mmap, m->pos, 6,
                      monster_flags(m, INFRAVISION)
                      || monster_effect(m, ET_INFRAVISION));

        GList *visible = fov_get_visible_monsters(m->fv);
        monster *ftarget = NULL;
        int best_dist = G_MAXINT;
        for (GList *iter = visible; iter != NULL; iter = iter->next)
        {
            monster *candidate = (monster *)iter->data;
            if (!monster_is_friendly(candidate)) continue;
            int dist = pos_distance(monster_pos(m), monster_pos(candidate));
            if (dist < best_dist)
            {
                best_dist = dist;
                ftarget = candidate;
            }
        }
        g_list_free(visible);
        if (ftarget != NULL)
            return monster_find_next_pos_to(m, monster_pos(ftarget));
    }

    /* monster heads into the direction of the player. */
    npos = monster_find_next_pos_to(m, m->player_pos);

    /* No path found. Stop following player */
    if (!pos_valid(npos)) m->lastseen = 0;

    return npos;
}

static position monster_move_confused(monster *m,
                                      __attribute__ ((unused)) struct player *p)
{
    /* as the monster is confused, choose a random movement direction */
    return pos_move(monster_pos(m), rand_1n(GD_MAX));
}

static position monster_move_flee(monster *m, struct player *p)
{
    int dist = 0;
    position npos = monster_pos(m);
    map *mmap = monster_map(m);
    bool can_use_doors = monster_flags(m, HANDS) && monster_int(m) > 6;

    for (int tries = 1; tries < GD_MAX; tries++)
    {
        /* try all fields surrounding the monster if the
         * distance between monster & player is greater */
        if (tries == GD_CURR)
            continue;

        position npos_tmp = pos_move(monster_pos(m), tries);

        bool is_valid = map_pos_validate(mmap, npos_tmp, monster_map_element(m),
                                         false);
        /* smart monsters with hands may flee through a closed door */
        bool is_openable_door = !is_valid
            && can_use_doors
            && pos_valid(npos_tmp)
            && Z(npos_tmp) == Z(m->pos)
            && map_sobject_at(mmap, npos_tmp) == LS_CLOSEDDOOR;

        if ((is_valid || is_openable_door)
                && pos_distance(p->pos, npos_tmp) > dist)
        {
            /* distance is bigger than current distance */
            npos = npos_tmp;
            dist = pos_distance(m->player_pos, npos_tmp);
        }
    }

    /* cornered: no tile increases the distance to the player, so there is
       nowhere left to flee to. Make a last stand instead of just standing
       there and taking hits. */
    if (pos_identical(npos, monster_pos(m)) && pos_adjacent(monster_pos(m), p->pos))
    {
        monster_player_attack(m, p);
    }

    return npos;
}

/* Ensure the monster's FOV is allocated and recalculated for the current turn. */
static void monster_fov_ensure(monster *m)
{
    if (!m->fv)
        m->fv = fov_new();
    fov_calculate(m->fv, monster_map(m), m->pos, 6,
                  monster_flags(m, INFRAVISION)
                  || monster_effect(m, ET_INFRAVISION));
}

/* Return the non-friendly monster visible to m that is closest to anchor,
   or NULL if none is visible. Requires m->fv to be current. */
static monster *monster_nearest_hostile_to(monster *m, position anchor)
{
    if (m->fv == NULL) return NULL;

    GList *visible = fov_get_visible_monsters(m->fv);
    monster *target = NULL;
    int best_dist = G_MAXINT;
    for (GList *iter = visible; iter != NULL; iter = iter->next)
    {
        monster *candidate = (monster *)iter->data;
        if (monster_is_friendly(candidate)) continue;
        int dist = pos_distance(monster_pos(candidate), anchor);
        if (dist < best_dist)
        {
            best_dist = dist;
            target = candidate;
        }
    }
    g_list_free(visible);
    return target;
}

/* Attack target if adjacent, otherwise step toward it.
   Returns the monster's resulting position. */
static position monster_engage_or_approach(monster *m, monster *target)
{
    if (pos_adjacent(m->pos, monster_pos(target)))
    {
        monster_attack_monster(m, target);
        return m->pos;
    }
    return monster_find_next_pos_to(m, monster_pos(target));
}

static position monster_move_serve(monster *m, struct player *p)
{
    /* If a new position cannot be found, keep the current position */
    position npos = m->pos;

    /* follow the player across level boundaries */
    if (Z(monster_pos(m)) != Z(p->pos))
    {
        map *mmap = monster_map(m);

        /* if already standing on an exit that leads toward the player's level, use it */
        if (map_is_exit_at(mmap, monster_pos(m)))
        {
            int newmap;
            switch (map_sobject_at(mmap, monster_pos(m)))
            {
            case LS_STAIRSDOWN:
            case LS_CAVERNS_ENTRY:  newmap = Z(m->pos) + 1; break;
            case LS_STAIRSUP:
            case LS_CAVERNS_EXIT:   newmap = Z(m->pos) - 1; break;
            case LS_ELEVATORDOWN:   newmap = MAP_CMAX;      break;
            case LS_ELEVATORUP:     newmap = 0;             break;
            default:                newmap = Z(m->pos);     break;
            }
            if (abs(newmap - Z(p->pos)) < abs(Z(m->pos) - Z(p->pos)))
            {
                monster_level_enter(m, game_map(nlarn, newmap));
                return monster_pos(m);
            }
        }

        /* navigate toward the exit that leads to the player's level */
        bool going_deeper = Z(p->pos) > Z(m->pos);
        const sobject_t down_exits[] = { LS_STAIRSDOWN, LS_CAVERNS_ENTRY, LS_ELEVATORDOWN };
        const sobject_t up_exits[]   = { LS_STAIRSUP, LS_CAVERNS_EXIT, LS_ELEVATORUP };
        const sobject_t *exits = going_deeper ? down_exits : up_exits;

        for (int i = 0; i < 3; i++)
        {
            position exit_pos = map_find_sobject(mmap, exits[i]);
            if (pos_valid(exit_pos))
                return monster_find_next_pos_to(m, exit_pos);
        }

        return npos;
    }

    monster_fov_ensure(m);

    /* engage the visible hostile closest to the player */
    monster *target = monster_nearest_hostile_to(m, p->pos);

    if (target != NULL)
        npos = monster_engage_or_approach(m, target);
    else if (pos_distance(monster_pos(m), p->pos) > 2)
        npos = monster_find_next_pos_to(m, p->pos);

    return npos;
}

static position monster_move_civilian(monster *m, struct player *p)
{
    position npos = m->pos;
    map *mmap = monster_map(m);

    monster_fov_ensure(m);

    /* engage the nearest visible hostile */
    monster *target = monster_nearest_hostile_to(m, m->pos);

    /* pick up a weapon from the floor when threatened and unarmed */
    if (target != NULL && m->eq_weapon == NULL)
    {
        inventory **ilist = map_ilist_at(mmap, m->pos);
        for (guint idx = 0; idx < inv_length(*ilist); idx++)
        {
            item *it = inv_get(*ilist, idx);
            if (it->type == IT_WEAPON && !weapon_is_ranged(it))
            {
                if (monster_in_sight(m))
                {
                    gchar *wdesc = item_describe(it, player_item_known(nlarn->p, it),
                                                 false, false);
                    log_add_entry(nlarn->log, _("%s picks up %s."),
                                  monster_get_name_art(m, ART_DEF, GC_NOM, true), wdesc);
                    g_free(wdesc);
                }
                inv_del_element(ilist, it);
                inv_add(&m->inv, it);
                it->picked_up = true;
                m->eq_weapon = it;
                break;
            }
        }
    }

    /* return a player-owned weapon once no hostiles are in sight */
    if (target == NULL && m->eq_weapon != NULL && m->eq_weapon->player_owned)
    {
        item *w = m->eq_weapon;
        m->eq_weapon = NULL;
        inv_del_element(&m->inv, w);
        if (monster_in_sight(m))
        {
            gchar *wdesc = item_describe(w, player_item_known(nlarn->p, w), false, false);
            log_add_entry(nlarn->log, _("%s drops %s."), monster_get_name_art(m, ART_DEF, GC_NOM, true), wdesc);
            g_free(wdesc);
        }
        inv_add(map_ilist_at(mmap, m->pos), w);
    }

    if (target != NULL)
        return monster_engage_or_approach(m, target);

    /* civilians will pick a random location on the map, travel and remain
       there for the number of turns that is determined by their town person
       number. They use the player_pos attribute to store that location. */

    if (!pos_valid(m->player_pos))
    {
        /* No target set -> find a new location to travel to.
           Civilians stay inside the town area. */
        rectangle town = rect_new(3, 4, MAP_MAX_X - 25, MAP_MAX_Y - 3);
        do
        {
            /* Ensure that the townsfolk do not loiter in locations
               important for the player. */
            m->player_pos = map_find_space_in(monster_map(m), town, LE_GROUND, false);
            /* no position is found if the town is entirely crowded; the
               person then stays put and tries again next turn */
        } while (pos_valid(m->player_pos)
                && map_sobject_at(monster_map(m), m->player_pos) != LS_NONE);
    }

    if (pos_identical(m->pos, m->player_pos)
        && m->lastseen >= (m->number + 25))
    {
        /* The person has stayed at the target position for long
           enough, thus reset the target position. */
        m->player_pos = pos_invalid;
    }
    else if (pos_valid(m->player_pos) && !pos_identical(m->pos, m->player_pos))
    {
        /* travel to the selected location */
        npos = monster_find_next_pos_to(m, m->player_pos);

        if (pos_identical(npos, m->player_pos))
        {
            /* arrived at target, thus reset the lastseen counter */
            m->lastseen = 1;
        }
        else if (pos_identical(npos, monster_pos(m)) || map_is_monster_at(monster_map(m), npos))
        {
            /* it seems there is no path to the target, or the destianation
               is blocked by another townsperson, thus get a new destination */
            m->player_pos = pos_invalid;
        }
    }

    /* check if the player is next to the civilian and not inside a building */
    if (pos_adjacent(m->pos, p->pos) && chance(40)
        && so_is_transparent(map_sobject_at(monster_map(m), p->pos)))
    {
        /* talk */
        log_add_entry(nlarn->log, _("%s says, \"%s\""),
                      monster_get_name_art(m, ART_DEF, GC_NOM, true),
                      monster_get_fortune(nlarn_fortunes));
    }

    /* change the town person's name from time to time */
    if (!fov_get(p->fv, m->pos) && chance(10))
    {
        m->number = rand_1n(40);
    }

    return npos;
}

int monster_is_carrying_item(monster *m, item_t type)
{
    inventory *inv = m->inv;

    for (guint idx = 0; idx < inv_length(inv); idx++)
    {
        item *it = inv_get(inv, idx);
        if (it->type == type)
            return true;
    }
    return false;
}

/* the monster's translated name, including grammar metadata */
static inline const char *monster_name_raw(monster *m) {
    return _(monster_data[m->type].name);
}

inline const char *monster_name(monster *m) {
    return noun_phrase(monster_name_raw(m), ART_NONE, GC_NOM, false, false);
}

const char *monster_name_art(monster *m, article_t article,
                             grammar_case gcase, gboolean capitalise)
{
    return noun_phrase(monster_name_raw(m), article, gcase, false, capitalise);
}

inline int monster_level(monster *m)
{
    return monster_data[m->type].level;
}

inline int monster_ac(monster *m)
{
    return monster_data[m->type].ac;
}

inline guint monster_int(monster *m)
{
    int intelligence = monster_data[m->type].intelligence
        + monster_effect(m, ET_HEROISM) - monster_effect(m, ET_DIZZINESS);
    return MAX(0, intelligence);
}

inline int monster_gold_chance(monster *m)
{
    return monster_data[m->type].gold_chance;
}

inline int monster_gold_amount(monster *m)
{
    return monster_data[m->type].gold;
}

inline int monster_exp(monster *m)
{
    return monster_data[m->type].exp;
}

inline int monster_size(monster *m)
{
    return monster_data[m->type].size;
}

inline int monster_speed(monster *m)
{
    return monster_data[m->type].speed
            + monster_effect(m, ET_SPEED)
            + (monster_effect(m, ET_HEROISM) * 5)
            - monster_effect(m, ET_SLOWNESS)
            - (monster_effect(m, ET_DIZZINESS) * 5);
}

inline int monster_flags(monster *m, monster_flag f)
{
    return monster_data[m->type].flags & f;
}

inline const char *monster_sound(monster *m) {
    return monster_data[m->type].sound
        ? _(monster_data[m->type].sound) : NULL;
}

inline const char *monster_type_name(monster_t type)
{
    return noun_phrase(_(monster_data[type].name), ART_NONE, GC_NOM, false, false);
}

inline const char *monster_type_name_art(monster_t type, article_t article,
                                         grammar_case gcase)
{
    return noun_phrase(_(monster_data[type].name), article, gcase, false, false);
}

inline int monster_type_level(monster_t type)
{
    return monster_data[type].level;
}

inline int monster_type_ac(monster_t type)
{
    return monster_data[type].ac;
}

inline int monster_type_size(monster_t type)
{
    return monster_data[type].size;
}

inline int monster_type_speed(monster_t type)
{
    return monster_data[type].speed;
}

inline int monster_type_flags(monster_t type, monster_flag f)
{
    return monster_data[type].flags & f;
}

inline int monster_type_hp_max(monster_t type)
{
    return monster_data[type].hp_max;
}

inline char monster_type_glyph(monster_t type)
{
    return monster_data[type].glyph;
}

inline int monster_type_reroll_chance(monster_t type)
{
    return monster_data[type].reroll_chance;
}


static bool monster_breath_hit(const GList *traj,
                                   const damage_originator *damo __attribute__((unused)),
                                   gpointer data1,
                                   gpointer data2 __attribute__((unused)))
{
    monster *m;
    damage *dam = (damage *)data1;
    item_erosion_type iet;
    bool terminated = false;
    position pos; pos_val(pos) = GPOINTER_TO_UINT(traj->data);
    map *mp = game_map(nlarn, Z(pos));

    /* determine if items should be eroded */
    switch (dam->type)
    {
    case DAM_FIRE:
        iet = IET_BURN;
        break;

    case DAM_ACID:
        iet = IET_CORRODE;
        break;

    case DAM_WATER:
        iet = IET_RUST;
        break;

    default:
        iet = IET_NONE;
        break;
    }

    if ((m = map_get_monster_at(mp, pos)))
    {
        /* The breath hit a monster. */
        if (monster_in_sight(m))
            log_add_entry(nlarn->log, _("%s hits %s."),
                          noun_phrase(monster_breath_desc_raw(dam->type),
                                      ART_DEF, GC_NOM, false, true),
                          monster_get_name_art(m, ART_DEF, GC_ACC, false));

        /* erode the monster's inventory */
        if (iet && monster_inv(m))
            inv_erode(monster_inv(m), iet, false, NULL);

        monster_damage_take(m, damage_copy(dam));

        /* the breath will sweep over small monsters */
        if (monster_size(m) >= LARGE)
            terminated = true;
    }

    if (pos_identical(pos, nlarn->p->pos))
    {
        /* The breath hit the player */
        if (player_effect(nlarn->p, ET_REFLECTION))
        {
            /* The player reflects the breath. Actual handling of the reflection
               is done in map_trajectory, just give a message here. */
            log_add_entry(nlarn->log, _("Your amulet reflects %s!"),
                          noun_phrase(monster_breath_desc_raw(dam->type),
                                      ART_DEF, GC_ACC, false, false));
        }
        else if (player_evade(nlarn->p))
        {
            if (!player_effect(nlarn->p, ET_BLINDNESS))
            {
                log_add_entry(nlarn->log, _("%s whizzes by you!"),
                        noun_phrase(monster_breath_desc_raw(dam->type),
                                    ART_DEF, GC_NOM, false, true));
            }
        }
        else
        {
            /* Player failed to evade and takes the damage */
            log_add_entry(nlarn->log, _("%s hits you!"),
                          noun_phrase(monster_breath_desc_raw(dam->type),
                                      ART_DEF, GC_NOM, false, true));
            player_damage_take(nlarn->p, damage_copy(dam), PD_MONSTER,
                               monster_type(dam->dam_origin.originator));

            /* erode the player's inventory */
            if (iet != IET_NONE)
            {
                /*
                 * Filter equipped and exposed items, e.g.
                 * a body armour will not be affected by erosion
                 * when the player wears a cloak over it.
                 */
                inv_erode(&nlarn->p->inventory, iet, true,
                        player_item_filter_unequippable);
            }

            terminated = true;
        }
    }

    if (iet > IET_NONE && map_ilist_at(mp, pos))
    {
        /* erode affected items */
        inv_erode(map_ilist_at(mp, pos), iet, fov_get(nlarn->p->fv, pos), NULL);
    }

    if (map_sobject_at(mp, pos) == LS_MIRROR && fov_get(nlarn->p->fv, pos))
    {
        /* A mirror will reflect the breath. Actual handling of the reflection
           is done in map_trajectory, just give a message here if the
           mirror is visible by the player. */
        log_add_entry(nlarn->log, _("The mirror reflects %s!"),
                      noun_phrase(monster_breath_desc_raw(dam->type),
                                  ART_DEF, GC_ACC, false, false));
    }

    return terminated;
}

/*
 * spells.c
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
#include "map.h"
#include "extdefs.h"
#include "random.h"
#include "sobjects.h"
#include "spells.h"
#include "spheres.h"
#include "weapons.h"

static bool spell_type_player(spell *s, struct player *p);
static bool spell_type_point(spell *s, struct player *p);
static bool spell_type_ray(spell *s, struct player *p);
static bool spell_type_flood(spell *s, struct player *p);
static bool spell_type_blast(spell *s, struct player *p);

static bool spell_alter_reality(spell *s, struct player *p);
static bool spell_create_sphere(spell *s, struct player *p);
static bool spell_cure_poison(spell *s, struct player *p);
static bool spell_cure_blindness(spell *s, struct player *p);
static bool spell_phantasmal_forces(spell *s, struct player *p);
static bool spell_scare_monsters(spell *s, struct player *p);
static bool spell_summon_demon(spell *s, struct player *p);
static bool spell_make_wall(spell *s, struct player *p);
static bool spell_drain_life(spell *s, struct player *p);
static bool spell_permanence(spell *s, struct player *p);
static int spell_filter_permanence_candidate(spell *s);

DEFINE_ENUM(spell_id, SPELL_TYPE_ENUM)

const spell_data spells[SP_MAX] =
{
    {
        SP_PRO, "pro",NC_("spell", "protection"),
        SC_PLAYER, DAM_NONE, ET_PROTECTION, spell_type_player,
        N_("Generates a protection field"),
        NULL, NULL,
        COLOURLESS, 1, 260, true, GC_NOM, GC_NOM
    },
    {
        SP_MLE, "mle", NC_("spell", "magic missile"),
        SC_RAY, DAM_MAGICAL, ET_NONE, spell_type_ray,
        N_("Creates and hurls a missile of magical energy"),
        N_("The missile hits %s."),
        N_("The missile bounces off %s."),
        CRYSTAL_BLUE, 1, 320, true, GC_ACC, GC_DAT
    },
    {
        SP_DEX, "dex", NC_("spell", "dexterity"),
        SC_PLAYER, DAM_NONE, ET_INC_DEX, spell_type_player,
        N_("Improves the caster's dexterity"),
        NULL, NULL,
        COLOURLESS, 1, 260, false, GC_NOM, GC_NOM
    },
    {
        SP_SLE, "sle", NC_("spell", "sleep"),
        SC_POINT, DAM_NONE, ET_SLEEP, spell_type_point,
        N_("Causes some monsters to go to sleep"),
        NULL,
        N_("%s doesn't sleep."),
        COLOURLESS, 1, 260, true, GC_NOM, GC_NOM
    },
    {
        SP_CHM, "chm", NC_("spell", "charm monster"),
        SC_POINT, DAM_NONE, ET_CHARM_MONSTER, spell_type_point,
        N_("Some monsters may be awed at your magnificence"),
        NULL, N_("%s isn't impressed."),
        COLOURLESS, 1, 260, false, GC_NOM, GC_NOM
    },
    {
        SP_SSP, "ssp", NC_("spell", "sonic spear"),
        SC_RAY, DAM_PHYSICAL, ET_NONE, spell_type_ray,
        N_("Causes your hands to emit a screeching sound toward what they point"),
        N_("The sound hits %s."),
        N_("%s can't hear the noise."),
        CONIFER, 2, 480, false, GC_ACC, GC_NOM
    },
    {
        SP_STR, "str", NC_("spell", "strength"),
        SC_PLAYER, DAM_NONE, ET_INC_STR, spell_type_player,
        N_("Increase the caster's strength for a short term"),
        NULL, NULL,
        COLOURLESS, 2, 460, false, GC_NOM, GC_NOM
    },
    {
        SP_CPO, "cpo", NC_("spell", "cure poison"),
        SC_PLAYER, DAM_NONE, ET_NONE, spell_cure_poison,
        N_("The caster is cured from poison"),
        NULL, NULL,
        COLOURLESS, 2, 460, true, GC_NOM, GC_NOM
    },
    {
        SP_HEL, "hel", NC_("spell", "healing"),
        SC_PLAYER, DAM_NONE, ET_INC_HP, spell_type_player,
        N_("Restores some HP to the caster"),
        NULL, NULL,
        COLOURLESS, 2, 500, true, GC_NOM, GC_NOM
    },
    {
        SP_CBL, "cbl", NC_("spell", "cure blindness"),
        SC_PLAYER, DAM_NONE, ET_NONE, spell_cure_blindness,
        N_("Restores sight to one so unfortunate as to be blinded"),
        NULL, NULL,
        COLOURLESS, 2, 400, true, GC_NOM, GC_NOM
    },
    {
        SP_CRE, "cre", NC_("spell", "create monster"),
        SC_OTHER, DAM_NONE, ET_NONE, spell_create_monster,
        N_("Creates a monster near the caster appropriate for the location"),
        NULL, NULL,
        COLOURLESS, 2, 400, false, GC_NOM, GC_NOM
    },
    {
        SP_PHA, "pha", NC_("spell", "phantasmal forces"),
        SC_OTHER, DAM_NONE, ET_NONE, spell_phantasmal_forces,
        N_("Creates illusions, and if believed, the monster flees"),
        N_("%s believed!"),
        N_("%s didn't believe the illusions!"),
        COLOURLESS, 2, 600, false, GC_NOM, GC_NOM
    },
    {
        SP_INV, "inv", NC_("spell", "invisibility"),
        SC_PLAYER, DAM_NONE, ET_INVISIBILITY, spell_type_player,
        N_("The caster becomes invisible"),
        NULL, NULL,
        COLOURLESS, 2, 600, false, GC_NOM, GC_NOM
    },
    {
        SP_BAL, "bal", NC_("spell", "fireball"),
        SC_BLAST, DAM_FIRE, ET_NONE, spell_type_blast,
        N_("Makes a ball of fire that burns on what it hits"),
        N_("The fireball hits %s."),
        NULL,
        LUMINOUS_ORANGE, 3, 1200, false, GC_ACC, GC_NOM
    },
    {
        SP_CLD, "cld", NC_("spell", "cone of cold"),
        SC_BLAST, DAM_COLD, ET_NONE, spell_type_blast,
        N_("Sends forth a cone of cold which freezes what it touches"),
        N_("The cone of cold strikes %s."),
        NULL,
        ALABASTER_GREEN, 3, 1200, false, GC_ACC, GC_NOM
    },
    {
        SP_PLY, "ply", NC_("spell", "polymorph"),
        SC_POINT, DAM_NONE, ET_NONE, spell_type_point,
        N_("You can find out what this does for yourself"),
        NULL,
        N_("%s resists."),
        COLOURLESS, 3, 950, false, GC_NOM, GC_NOM
    },
    {
        SP_CAN, "can", NC_("spell", "cancellation"),
        SC_PLAYER, DAM_NONE, ET_CANCELLATION, spell_type_player,
        N_("Protects the caster against spheres of annihilation"),
        NULL, NULL,
        COLOURLESS, 3, 950, false, GC_NOM, GC_NOM
    },
    {
        SP_HAS, "has", NC_("spell", "haste self"),
        SC_PLAYER, DAM_NONE, ET_SPEED, spell_type_player,
        N_("Speeds up the caster's movements"),
        NULL, NULL,
        COLOURLESS, 3, 950, false, GC_NOM, GC_NOM
    },
    {
        SP_CKL, "ckl", NC_("spell", "killing cloud"),
        SC_FLOOD, DAM_ACID, ET_NONE, spell_type_flood,
        N_("Creates a fog of poisonous gas which kills all that is within it"),
        N_("%s gasps for air."),
        NULL,
        COLOURLESS, 3, 1200, false, GC_NOM, GC_NOM
    },
    {
        SP_VPR, "vpr", NC_("spell", "vaporize rock"),
        SC_OTHER, DAM_NONE, ET_NONE, spell_vaporize_rock,
        N_("This changes rock to air"),
        NULL, NULL,
        COLOURLESS, 3, 950, false, GC_NOM, GC_NOM
    },
    {
        SP_DRY, "dry", NC_("spell", "dehydration"),
        SC_POINT, DAM_PHYSICAL, ET_NONE, spell_type_point,
        N_("Dries up water in the immediate vicinity"),
        N_("%s shrivels up."),
        N_("%s isn't affected."),
        COLOURLESS, 4, 1600, false, GC_NOM, GC_NOM
    },
    {
        SP_LIT, "lit", NC_("spell", "lightning"),
        SC_RAY, DAM_ELECTRICITY, ET_NONE, spell_type_ray,
        N_("Your finger will emit a lightning bolt when this spell is cast"),
        N_("A lightning bolt hits %s."),
        N_("%s loves fire and lightning!"),
        MOON_GLOW, 4, 1600, false, GC_ACC, GC_NOM
    },
    {
        SP_DRL, "drl", NC_("spell", "drain life"),
        SC_OTHER, DAM_MAGICAL, ET_NONE, spell_drain_life,
        N_("Sacrifice some life energy to your god to drain life from monsters in range"),
        NULL, NULL,
        COLOURLESS, 4, 1400, false, GC_NOM, GC_NOM
    },
    {
        SP_GLO, "glo", NC_("spell", "invulnerability"),
        SC_PLAYER, DAM_NONE, ET_INVULNERABILITY, spell_type_player,
        N_("This globe helps to protect the player from physical attack"),
        NULL, NULL,
        COLOURLESS, 4, 1400, false, GC_NOM, GC_NOM
    },
    {
        SP_FLO, "flo", NC_("spell", "flood"),
        SC_FLOOD, DAM_WATER, ET_NONE, spell_type_flood,
        N_("This creates an avalanche of H2O to flood the immediate chamber"),
        N_("%s struggles for air in the flood!"),
        N_("%s loves the water!"),
        COLOURLESS, 4, 1600, false, GC_NOM, GC_NOM
    },
    {
        SP_FGR, "fgr", NC_("spell", "finger of death"),
        SC_POINT, DAM_PHYSICAL, ET_NONE, spell_type_point,
        N_("This is a holy spell and calls upon your god to back you up"),
        N_("The heart of %s stopped."),
        N_("%s isn't affected."),
        COLOURLESS, 4, 1600, false, GC_GEN, GC_NOM
    },
    {
        SP_SCA, "sca", NC_("spell", "scare monsters"),
        SC_OTHER, DAM_NONE, ET_NONE, spell_scare_monsters,
        N_("Terrifies nearby monsters so that hopefully they flee the magic user"),
        NULL, NULL,
        COLOURLESS, 5, 2000, false, GC_NOM, GC_NOM
    },
    {
        SP_HLD, "hld", NC_("spell", "hold monster"),
        SC_POINT, DAM_NONE, ET_HOLD_MONSTER, spell_type_point,
        N_("The monster is frozen in his tracks if this is successful"),
        NULL, NULL,
        COLOURLESS, 5, 2000, false, GC_NOM, GC_NOM
    },
    {
        SP_STP, "stp", NC_("spell", "time stop"),
        SC_PLAYER, DAM_NONE, ET_TIMESTOP, spell_type_player,
        N_("All movement in the caverns ceases for a limited duration"),
        NULL, NULL,
        COLOURLESS, 5, 2500, false, GC_NOM, GC_NOM
    },
    {
        SP_TEL, "tel", NC_("spell", "teleport away"),
        SC_POINT, DAM_NONE, ET_NONE, spell_type_point,
        N_("Moves a particular monster around the caverns"),
        NULL, NULL,
        COLOURLESS, 5, 2000, false, GC_NOM, GC_NOM
    },
    {
        SP_MFI, "mfi", NC_("spell", "magic fire"),
        SC_FLOOD, DAM_FIRE, ET_NONE, spell_type_flood,
        N_("This causes a curtain of fire to appear all around you"),
        N_("%s cringes from the flame."),
        NULL,
        COLOURLESS, 5, 2500, false, GC_NOM, GC_NOM
    },
    {
        SP_MKW, "mkw", NC_("spell", "make wall"),
        SC_OTHER, DAM_NONE, ET_NONE, spell_make_wall,
        N_("Makes a wall in the specified place"),
        NULL, NULL,
        COLOURLESS, 6, 3000, false, GC_NOM, GC_NOM
    },
    {
        SP_SPH, "sph", NC_("spell", "sphere of annihilation"),
        SC_OTHER, DAM_NONE, ET_NONE, spell_create_sphere,
        N_("Anything caught in this sphere is instantly killed"),
        NULL, NULL,
        COLOURLESS, 6, 3500, false, GC_NOM, GC_NOM
    },
    {
        SP_SUM, "sum", NC_("spell", "summon demon"),
        SC_OTHER, DAM_NONE, ET_NONE, spell_summon_demon,
        N_("Summons a demon who hopefully helps you out"),
        NULL, NULL,
        COLOURLESS, 6, 3500, false, GC_NOM, GC_NOM
    },
    {
        SP_WTW, "wtw", NC_("spell", "walk through walls"),
        SC_PLAYER, DAM_NONE, ET_WALL_WALK, spell_type_player,
        N_("Allows the caster to walk through walls for a short period of time"),
        NULL, NULL,
        COLOURLESS, 6, 3800, false, GC_NOM, GC_NOM
    },
    {
        SP_ALT, "alt", NC_("spell", "alter reality"),
        SC_OTHER, DAM_NONE, ET_NONE, spell_alter_reality,
        N_("God only knows what this will do"),
        NULL,
        N_("Polinneaus won't let you mess with his caverns!"),
        COLOURLESS, 6, 3800, false, GC_NOM, GC_NOM
    },
    {
        SP_PMC, "per", NC_("spell", "permanence"),
        SC_OTHER, DAM_NONE, ET_NONE, spell_permanence,
        N_("Permanently binds one of the caster's spells to a piece of equipment"),
        NULL, NULL,
        COLOURLESS, 6, 3800, false, GC_NOM, GC_NOM
    },
};

struct book_obfuscation_s
{
    const char* desc;
    const int weight;
    const colour_t fg;
}
book_obfuscation[SP_MAX] =
{
    { NC_("book", "parchment-bound"), 800, ELM_BROWN_RED,     },
    { NC_("book", "thick"),          1200, GLADE_GREEN,       },
    { NC_("book", "dusty"),           800, DUSTY_GREY,        },
    { NC_("book", "leather-bound"),   800, ELM_BROWN_RED,     },
    { NC_("book", "heavy"),          1200, SPRUCE_BLUE,       },
    { NC_("book", "ancient"),         800, PALE_OLIVE_GREEN,  },
    { NC_("book", "buckram"),         800, SUNSET_RED,        },
    { NC_("book", "gilded"),          800, PALE_GOLD,         },
    { NC_("book", "embossed"),        800, ROCK_BLUE,         },
    { NC_("book", "old"),             800, DARK_RED,          },
    { NC_("book", "thin"),            400, PALE_GREEN_ONION,  },
    { NC_("book", "light"),           400, TRUE_LAVENDER,     },
    { NC_("book", "large"),          1200, ABSINTHE_TURQUOISE,},
    { NC_("book", "vellum"),          800, ELM_BROWN_RED,     },
    { NC_("book", "tan"),             800, ELM_BROWN_RED,     },
    { NC_("book", "papyrus"),         800, DARK_SAND,         },
    { NC_("book", "linen"),           800, GREY93,            },
    { NC_("book", "musty"),           800, OCEAN_GREEN,       },
    { NC_("book", "faded"),           800, OSLO_GREY,         },
    { NC_("book", "antique"),         800, FUSCOUS_GREY,      },
    { NC_("book", "worn out"),        800, BUTTER,            },
    { NC_("book", "tattered"),        800, GREY_GOOSE,        },
    { NC_("book", "aged"),            800, CARBON_GREY,       },
    { NC_("book", "ornate"),          800, AZUL,              },
    { NC_("book", "inconspicuous"),   800, GREY_CLOUD,        },
    { NC_("book", "awe-inspiring"),   800, LIGHT_PLUM,        },
    { NC_("book", "stained"),         800, ELM_BROWN_RED,     },
    { NC_("book", "mottled"),         800, BLUE_LILAC,        },
    { NC_("book", "plaid"),           800, MEDIUM_SLATE_BLUE, },
    { NC_("book", "wax-lined"),       800, COLZA_YELLOW,      },
    { NC_("book", "bamboo"),          800, LIGHT_PALE_GREEN,  },
    { NC_("book", "clasped"),         800, MEDIUM_VIOLET_RED, },
    { NC_("book", "well-thumbed"),    800, FUCHSIA,           },
    { NC_("book", "ragged"),          800, SMOOTHIE_GREEN,    },
    { NC_("book", "dull"),            800, GRANITE,           },
    { NC_("book", "canvas"),          800, BUTTER,            },
    { NC_("book", "chambray"),        800, DUSTY_BLUE,        },
};

/* the last cast spell */
/* local functions */
static int spell_cast(player *p, spell *s);
static void spell_print_success_message(spell *s, monster *m);
static void spell_print_failure_message(spell *s, monster *m);
static int count_adjacent_water_squares(position pos);
static int try_drying_ground(position pos);

/* no-op trajectory callback: lets the projectile reach the target undisturbed */
static bool spell_blast_traj_pos_hit(const GList *traj,
        const damage_originator *damo,
        gpointer data1, gpointer data2);

/* simple wrapper for spell_area_pos_hit() */
static bool spell_traj_pos_hit(const GList *traj,
        const damage_originator *damo,
        gpointer data1, gpointer data2);

static bool spell_area_pos_hit(position pos,
        const damage_originator *damo,
        gpointer data1, gpointer data2);

spell *spell_new(spell_id id)
{
    g_assert(id < SP_MAX);

    spell *nspell = g_malloc0(sizeof(spell));
    nspell->id = id;
    nspell->knowledge = 1;

    return nspell;
}

void spell_destroy(spell *s)
{
    g_assert(s != NULL);
    g_free(s);
}

cJSON *spell_serialize(spell *s)
{
    cJSON *sser = cJSON_CreateObject();

    cJSON_AddStringToObject(sser, "id", spell_id_string(s->id));
    cJSON_AddNumberToObject(sser, "knowledge", s->knowledge);
    cJSON_AddNumberToObject(sser, "used", s->used);

    return sser;
}

spell *spell_deserialize(cJSON *sser)
{
    spell *s = g_malloc0(sizeof(spell));

    const char *id_str = cJSON_GetStringValue(cJSON_GetObjectItem(sser, "id"));
    s->id = SAVE_ENUM_VALUE(spell_id, SP_MAX, id_str);
    s->knowledge = cJSON_GetObjectItem(sser, "knowledge")->valueint;
    s->used = cJSON_GetObjectItem(sser, "used")->valueint;

    return s;
}

cJSON *spells_serialize(GPtrArray *sparr)
{
    cJSON *sser = cJSON_CreateArray();

    for (guint idx = 0; idx < sparr->len; idx++)
    {
        spell *s = g_ptr_array_index(sparr, idx);
        cJSON_AddItemToArray(sser, spell_serialize(s));
    }

    return sser;
}

GPtrArray *spells_deserialize(cJSON *sser)
{
    GPtrArray *n_spells = g_ptr_array_new_with_free_func(
            (GDestroyNotify)spell_destroy);

    for (int idx = 0; idx < cJSON_GetArraySize(sser); idx++)
    {
        spell *s = spell_deserialize(cJSON_GetArrayItem(sser, idx));
        g_ptr_array_add(n_spells, s);
    }

    return n_spells;
}

int spell_sort(gconstpointer a, gconstpointer b)
{
    gint order;
    spell *spell_a = *((spell**)a);
    spell *spell_b = *((spell**)b);

    if (spell_a->id == spell_b->id)
        order = 0;
    else
        order = strcmp(spell_code(spell_a), spell_code(spell_b));

    return order;
}

/* Knowledge of a spell and intelligence make casting easier. */
static int spell_success_value(player *p, spell *sp)
{
    g_assert(p != NULL && sp != NULL);

    if (player_get_int(p) < (3 * spell_level(sp)))
        return 0;

    return (player_get_int(p) - 2 * (spell_level(sp) - sp->knowledge));
}


int spell_cast_new(struct player *p, spell_t type, int (*filter)(spell *))
{
    /* check if the player knows any spell */
    if (!p->known_spells || !p->known_spells->len)
    {
        log_add_entry(nlarn->log, _("You don't know any spells."));
        return 0;
    }

    /* spell casting is impossible when confused */
    if (player_effect(p, ET_CONFUSION))
    {
        log_add_entry(nlarn->log, _("You can't aim your magic!"));
        return 0;
    }

    /* when filtering, make sure the player knows a matching spell,
       otherwise the selection dialogue would be empty */
    if (type != SC_MAX || filter)
    {
        bool found = false;
        for (guint i = 0; i < p->known_spells->len; i++)
        {
            spell *s = g_ptr_array_index(p->known_spells, i);
            if ((type == SC_MAX || spell_type(s) == type) && (!filter || filter(s)))
            {
                found = true;
                break;
            }
        }

        if (!found)
        {
            log_add_entry(nlarn->log, _("You don't know a suitable spell."));
            return 0;
        }
    }

    /* show spell selection dialogue */
    p->last_spell = display_spell_select(_("Select a spell to cast"), p, type, filter);

    /* player aborted spell selection by pressing ESC */
    if (!p->last_spell)
        return 0;

    return spell_cast(p, p->last_spell);
}

int spell_cast_previous(struct player *p)
{
    /* spell casting is impossible when confused */
    if (player_effect(p, ET_CONFUSION))
    {
        log_add_entry(nlarn->log, _("You can't aim your magic!"));
        return 0;
    }

    /* not cast any spell before */
    if (!p->last_spell)
    {
        return spell_cast_new(p, SC_MAX, NULL);
    }

    return spell_cast(p, p->last_spell);
}

int spell_learn(player *p, spell_id spell_type)
{
    g_assert(p != NULL && spell_type < SP_MAX);

    if (!spell_known(p, spell_type))
    {
        /* Check if the player's intelligence is sufficient to learn the spell */
        if ((spells[spell_type].level * 3) > (int)player_get_int(p))
            /* spell is beyond the players scope */
            return false;

        /* Check if the player's level is spell sufficient to learn the spell */
        if (spells[spell_type].level > (int)p->level)
            /* spell is beyond the players scope */
            return false;

        spell *s = spell_new(spell_type);
        g_ptr_array_add(p->known_spells, s);
        return s->knowledge;
    }
    else
    {
        /* spell already known, improve knowledge */
        for (guint idx = 0; idx < p->known_spells->len; idx++)
        {
            /* search spell */
            spell *s = (spell *)g_ptr_array_index(p->known_spells, idx);

            if (s->id == spell_type)
            {
                /* found it */
                s->knowledge++;
                return s->knowledge;
            }
        }
    }

    /* should not reach this point, but who knows */
    return false;
}

int spell_known(player *p, spell_id spell_type)
{
    g_assert(p != NULL && spell_type < SP_MAX);

    for (guint idx = 0; idx < p->known_spells->len; idx++)
    {
        spell *s = g_ptr_array_index(p->known_spells, idx);
        if (s->id == spell_type)
        {
            return s->knowledge;
        }
    }

    return false;
}

gchar* spell_desc_by_id(spell_id sid)
{
    GString *desc = g_string_new(_(spells[sid].description));

    const char *stdesc;
    switch(spell_type_by_id(sid))
    {
        case SC_PLAYER:
            stdesc = _("affects the player");
            break;
        case SC_POINT:
            stdesc = _("affects a single monster");
            break;
        case SC_RAY:
            stdesc = _("emits a ray");
            break;
        case SC_FLOOD:
            stdesc = _("creates an effect which fills an area");
            break;
        case SC_BLAST:
            stdesc = _("creates an explosion");
            break;
        default:
            stdesc = NULL;
    }

    if (stdesc)
    {
        g_string_append_printf(desc, " (%s)", stdesc);
    }

    g_string_append_c(desc, '.');

    return g_string_free(desc, false);
}

static bool spell_type_player(spell *s, struct player *p)
{
    effect *e = NULL;

    g_assert(s != NULL && p != NULL && (spell_type(s) == SC_PLAYER));

    /* check if the player is already affected by the effect */
    if ((e = player_effect_get(p, spell_effect(s))))
    {
        /* player has cast this spell before */
        if (effect_type_inc_amount(e->type))
        {
            /* The effect amount can be incremented.
             * Increase the amount of the effect up to the base
             * effect value * spell knowledge value. */
            if (e->amount < (effect_type_amount(e->type) * (int)s->knowledge))
            {
                e->amount += effect_type_amount(e->type);
                log_add_entry(nlarn->log, _("You have extended the power of %s."),
                        spell_name_gen(s));

                /* force recalculation of burdened
                   status if extending strength */
                if (e->type == ET_INC_STR)
                {
                    player_inv_weight_recalc(p->inventory, NULL);
                }
            }
            else
            {
                /* maximum reached -> indicate failure */
                log_add_entry(nlarn->log, _("You have already extended the "
                        "power of %s to the extent of your knowledge."),
                        spell_name_gen(s));

                return false;
            }
        }
        else if (effect_type_inc_duration(e->type))
        {
            /* The duration of this effect can be incremented.
             * Increase the duration of the effect up to the base
             * effect duration * spell knowledge value. */
            if (e->turns + effect_type_duration(e->type)
                < (effect_type_duration(e->type) * s->knowledge))
            {
                e->turns += effect_type_duration(e->type);
                log_add_entry(nlarn->log, _("You have extended the duration "
                        "of %s."), spell_name_gen(s));
            }
            else
            {
                /* maximum reached -> indicate failure */
                log_add_entry(nlarn->log, _("You have already extended the "
                        "duration of %s to the extent of your knowledge."),
                        spell_name_gen(s));

                return false;
            }
        }

        return true;
    }

    e = effect_new(spell_effect(s));

    /* make effects that are permanent by default non-permanent */
    /* unless it is the spell of healing, which does work this way */
    if ((e->turns == 1) && (e->type != ET_INC_HP))
    {
        e->turns = 100 * s->knowledge;
    }

    if (e->type == ET_INC_HP)
    {
        e->amount *= s->knowledge;
    }

    player_effect_add(p, e);

    return true;
}

static bool spell_type_point(spell *s, struct player *p)
{
    monster *m = NULL;
    effect *e;
    char buffer[61];
    int amount = 0;

    g_assert(s != NULL && p != NULL && (spell_type(s) == SC_POINT));

    g_snprintf(buffer, 60, _("Select a target for %s."),
               spell_name_art(s, ART_DEF, GC_ACC, false));

    /* Allow non-visible positions if the player is blinded. */
    position pos = display_get_position(p, buffer, false, false, 0, false,
                                        !player_effect(p, ET_BLINDNESS));

    /* player pressed ESC */
    if (!pos_valid(pos))
    {
        log_add_entry(nlarn->log, _("Aborted."));
        return false;
    }

    if (pos_identical(pos, p->pos))
    {
        log_add_entry(nlarn->log, _("This spell only works on monsters."));
        return false;
    }

    /* When the player is blinded, check if the position can be reached.
       As it is possible to target any position, it might be a position
       the player could not target under normal circumstances. */
    if (player_effect(p, ET_BLINDNESS) &&
            !map_pos_is_visible(game_map(nlarn, Z(p->pos)), p->pos, pos))
    {
        /* be sure to waste the MPs and give no hints. */
        return true;
    }

    m = map_get_monster_at(game_map(nlarn, Z(p->pos)), pos);

    if (!m)
    {
        if (s->id == SP_DRY)
            return try_drying_ground(pos);

        if (!player_effect(p, ET_BLINDNESS))
        {
            log_add_entry(nlarn->log, _("There is no monster there."));
            return false;
        }
        else
        {
            /* The spell didn't do anything, but as the player is blinded
               assume it was targeted at the position intentionally probing
               for targets. */
            return true;
        }
    }

    switch (s->id)
    {
        /* charm monster */
    case SP_CHM:
        if ((gint64)rand_m_n(5, 30) * (monster_level(m) - (gint64)player_get_wis(p)) < 30)
        {
            e = effect_new(spell_effect(s));
            e->turns *= s->knowledge;
            monster_effect_add(m, e);
        }
        else
        {
            spell_print_failure_message(s, m);
        }

        break; /* SP_CHM */

        /* dehydration */
    case SP_DRY:
        // life forms not based on water are immune against this spell
        if (!(monster_flags(m, DEMON) || monster_flags(m, UNDEAD) || monster_flags(m, SPIRIT)))
        {
            amount = (guint)(40 * (1 + 0.2 * (s->knowledge - 1))) + p->level;
            spell_print_success_message(s, m);
            monster_damage_take(m,
                    damage_new(DAM_MAGICAL, ATT_MAGIC, amount, DAMO_PLAYER, p));
        }
        else
            spell_print_failure_message(s, m);
        break; /* SP_DRY */

        /* finger of death */
    case SP_FGR:
    {
        // Lower chances of against demons; no chance against dead beings.
        int roll = 20;
        if (monster_flags(m, DEMON)) roll = 40;

        if (!(monster_flags(m, SPIRIT) || monster_flags(m, UNDEAD))
                && (player_get_wis(p) + s->knowledge) > (guint)rand_m_n(10, roll))
        {
            /* Base damage: 75 with knowledge scaling (same formula as SP_DRY) */
            /* Bonus damage based on godly goodwill: +10 per point */
            int damage_amount = (int)(75 * (1 + 0.2 * (s->knowledge - 1))) + (p->godly_goodwill * 10);

            /* Ensure minimum damage to prevent negative values */
            if (damage_amount < 1) damage_amount = 1;

            /* If gods are angry (negative goodwill), risk backlash */
            if (p->godly_goodwill < 0 && chance(-(gint64)p->godly_goodwill))
            {
                /* Backlash: player takes damage instead */
                log_add_entry(nlarn->log, _("The gods are angry! The spell backfires!"));
                player_damage_take(p, damage_new(DAM_MAGICAL, ATT_MAGIC,
                            damage_amount, DAMO_PLAYER, NULL), PD_SPELL, SP_FGR);
                break;
            }

            spell_print_success_message(s, m);
            monster_damage_take(m, damage_new(DAM_MAGICAL, ATT_MAGIC,
                        damage_amount, DAMO_PLAYER, p));
        }
        else
            spell_print_failure_message(s, m);
        break; /* SP_FGR */
    }

        /* polymorph */
    case SP_PLY:
        if (chance(5 * MAX(1, monster_level(m) - 2 * (gint64)s->knowledge)))
        {
            /* It didn't work */
            spell_print_failure_message(s, m);
        }
        else
        {
            int max_level = max(1, monster_level(m) - (3 - (int)s->knowledge));
            if (monster_in_sight(m))
                log_add_entry(nlarn->log, _("%s shudders and transforms!"),
                              monster_name_art(m, ART_DEF, GC_NOM, true));
            monster_polymorph(m, max_level);
        }
        break;

        /* teleport */
    case SP_TEL:
        if (monster_in_sight(m))
        {
            log_add_entry(nlarn->log, _("%s disappears."),
                          monster_name_art(m, ART_DEF, GC_NOM, true));
        }

        map *mmap = game_map(nlarn, Z(monster_pos(m)));
        position tpos = map_find_space(mmap, LE_MONSTER, false);

        /* the monster stays put if there is no free space on the map */
        if (pos_valid(tpos))
            monster_pos_set(m, mmap, tpos);
        break; /* SP_TEL */

    default:
        /* spell has an effect, add that to the monster */
        g_assert(spell_effect(s) != ET_NONE);

        e = effect_new(spell_effect(s));

        if (!e->amount)
        {
            e->amount = p->intelligence;
        }

        e->amount *= s->knowledge;
        e = monster_effect_add(m, e);

        if (e)
            spell_print_success_message(s, m);
        else
            spell_print_failure_message(s, m);

        break;
    }

    return true;
}

static bool spell_type_ray(spell *s, struct player *p)
{
    g_assert(s != NULL && p != NULL && (spell_type(s) == SC_RAY));

    char buffer[61];

    g_snprintf(buffer, 60, _("Select a target for %s."),
               spell_name_art(s, ART_DEF, GC_ACC, false));
    /* Allow non-visible positions if the player is blinded. */
    position target = display_get_position(p, buffer, true, false, 0, false,
                                           !player_effect(p, ET_BLINDNESS));

    /* player pressed ESC */
    if (!pos_valid(target))
    {
        log_add_entry(nlarn->log, _("Aborted."));
        return false;
    }

    if (pos_identical(target, p->pos))
    {
        log_add_entry(nlarn->log, _("Why would you want to do that?"));
        return false;
    }

    damage_originator damo = { DAMO_PLAYER, p };
    damage *dam = damage_new(spells[s->id].damage_type, ATT_MAGIC, 0,
                             damo.ot, damo.originator);

    /* determine amount of damage */
    switch (s->id)
    {
    case SP_MLE:
        dam->amount = (1 + rand_1n(4)) * s->knowledge + p->level;
        break;

    case SP_SSP:
        dam->amount = (rand_1n(8) + rand_1n(8) + rand_1n(8)) * s->knowledge + 2 * p->level;
        break;

    case SP_CLD:
        dam->amount = (3 + rand_1n(15)) * s->knowledge + p->level;
        break;

    case SP_LIT:
        dam->amount = (4 + rand_1n(20)) * s->knowledge + p->level;
        break;
    default:
        /* this shouldn't happen */
        break;
    }

    /* throw a ray to the selected target */
    map_trajectory(p->pos, target, &damo, spell_traj_pos_hit,
                   s, dam, true, '*', spell_colour(s), true);

    /* The callback functions give a copy of the damage to the specific
       functions, thus the original has to be destroyed here. */
    damage_free(dam);

    return true;
}

static bool spell_type_flood(spell *s, struct player *p)
{
    char buffer[81];
    int radius = 0;
    guint64 amount = 0;
    map_tile_t type = LT_NONE;

    g_assert(s != NULL && p != NULL && (spell_type(s) == SC_FLOOD));

    g_snprintf(buffer, 60, _("Where do you want to place %s?"),
               spell_name_art(s, ART_DEF, GC_ACC, false));
    position pos = display_get_position(p, buffer, false, false, 0, false, true);

    /* player pressed ESC */
    if (!pos_valid(pos))
    {
        log_add_entry(nlarn->log, _("Aborted."));
        return false;
    }

    switch (s->id)
    {
    case SP_CKL:
        radius = 3;
        type = LT_CLOUD;
        amount = (guint64)10 * s->knowledge + p->level;
        break;

    case SP_FLO:
        radius = 4;
        type = LT_WATER;
        amount = (guint64)25 * s->knowledge + p->level;
        break;

    case SP_MFI:
        radius = 4;
        type = LT_FIRE;
        amount = (guint64)20 * s->knowledge + p->level;
        break;

    default:
        /* this shouldn't happen */
        break;
    }

    area *obstacles = map_get_obstacles(game_map(nlarn, Z(pos)), pos, radius, false);
    area *range = area_new_circle_flooded(pos, radius, obstacles);

    if (area_pos_get(range, p->pos)
            && !display_get_yesno(_("The spell is going to hit you. "
                                    "Cast anyway?"), NULL, NULL, NULL))
    {
        log_add_entry(nlarn->log, _("Aborted."));
        area_destroy(range);
        return false;
    }

    map_set_tiletype(game_map(nlarn, Z(pos)), range, type, MIN(amount, G_MAXUINT32));
    area_destroy(range);

    return true;
}

static bool spell_type_blast(spell *s, struct player *p)
{
    g_assert(s != NULL && p != NULL && (spell_type(s) == SC_BLAST));

    char buffer[61];
    int amount = 0;
    int radius = 0;
    damage_originator damo = { DAMO_PLAYER, p };
    map *cmap = game_map(nlarn, Z(p->pos));

    switch (s->id)
    {
    case SP_BAL:
    case SP_CLD:
    default:
        radius = 2;
        amount = (3 + rand_1n(15)) * s->knowledge + p->level;
        break;
    }

    g_snprintf(buffer, 60, _("Point to the center of the %s."),
               spell_name_gen(s));
    /* Allow non-visible positions if the player is blinded. */
    position pos = display_get_position(p, buffer, false, true, radius, false,
                                        !player_effect(p, ET_BLINDNESS));

    /* player pressed ESC */
    if (!pos_valid(pos))
    {
        log_add_entry(nlarn->log, _("Aborted."));
        return false;
    }

    /* get the affected area to determine if the player would be hit */
    area *ball = area_new_circle_flooded(pos, radius, map_get_obstacles(cmap, pos,
                                                                        radius, true));

    bool player_affected = area_pos_get(ball, p->pos);
    area_destroy(ball);

    if (player_affected
        && !display_get_yesno(_("The spell is going to hit you. Cast anyway?"), NULL, NULL, NULL))
    {
        log_add_entry(nlarn->log, _("Aborted."));
        return false;
    }

    /* shoot the projectile; blast_pos tracks where it actually lands */
    position blast_pos = pos;
    map_trajectory(p->pos, pos, &damo, spell_blast_traj_pos_hit,
                   &blast_pos, NULL, false, '*', spell_colour(s), false);

    damage *dam = damage_new(spells[s->id].damage_type, ATT_MAGIC,
                             amount, DAMO_PLAYER, p);
    area_blast(blast_pos, radius, &damo, spell_area_pos_hit, s, dam, '*', spell_colour(s));

    /* destroy the damage as the callbacks deliver a copy */
    damage_free(dam);

    return true;
}

static bool spell_alter_reality(spell *s, player *p)
{
    position pos = { { 0, 0, Z(p->pos) } };

    if (Z(p->pos) == 0)
    {
        log_add_entry(nlarn->log, spell_msg_fail(s));
        return false;
    }

    /* reset the player's memory of the current map */
    memset(&player_memory_of(p, pos), 0,
           MAP_MAX_Y * MAP_MAX_X * sizeof(player_tile_memory));

    map_destroy(game_map(nlarn, Z(p->pos)));

    /* create new map */
    map *nlevel = nlarn->maps[Z(p->pos)] = map_new(Z(p->pos), nlarn_mazefile);

    /* reposition player (if needed) */
    if (!map_pos_passable(nlevel, p->pos))
    {
        position npos = map_find_space(nlevel, LE_MONSTER, false);

        /* settle for any passable tile if the new map is crowded */
        if (!pos_valid(npos))
            npos = map_find_space(nlevel, LE_GROUND, false);

        /* the player keeps the position if there is no passable tile,
           which can not happen on a map that passed validation */
        if (pos_valid(npos))
            p->pos = npos;
    }

    return true;
}

bool spell_create_monster(spell *s __attribute__((unused)), struct player *p)
{
    /* this spell doesn't work in town */
    if (Z(p->pos) == 0)
    {
        log_add_entry(nlarn->log, _("Nothing happens."));
        return false;
    }

    /* try to find a space for the monster near the player */
    position mpos = map_find_space_in(game_map(nlarn, Z(p->pos)),
                                      rect_new_sized(p->pos, 2), LE_MONSTER, false);

    if (pos_valid(mpos))
    {
        monster_new_by_level(mpos);
        return true;
    }
    else
    {
        log_add_entry(nlarn->log, _("You feel failure."));
        return false;
    }
}

static bool spell_create_sphere(spell *s, struct player *p)
{
    g_assert(p != NULL);

    position pos = display_get_new_position(p, p->pos,
            _("Where do you want to place the sphere?"),
            false, false, false, 0, true, true);

    if (pos_valid(pos))
    {
        sphere *sph = sphere_new(pos, p, p->level * 10 * s->knowledge);
        g_ptr_array_add(nlarn->spheres, sph);

        return true;
    }
    else
    {
        log_add_entry(nlarn->log, _("Huh?"));

        return false;
    }
}

static bool spell_cure_poison(spell *s __attribute__((unused)), struct player *p)
{
    effect *eff = NULL;

    g_assert(p != NULL);

    if ((eff = player_effect_get(p, ET_POISON)))
    {
        player_effect_del(p, eff);
        return true;
    }
    else
    {
        log_add_entry(nlarn->log, _("You weren't even poisoned!"));
        return false;
    }
}

static bool spell_cure_blindness(spell *s __attribute__((unused)), struct player *p)
{
    effect *eff = NULL;

    g_assert(p != NULL);

    if ((eff = player_effect_get(p, ET_BLINDNESS)))
    {
        player_effect_del(p, eff);
        return true;
    }
    else
    {
        log_add_entry(nlarn->log, _("You weren't even blinded!"));
        return false;
    }
}

static bool spell_phantasmal_forces(spell *s, struct player *p)
{
    monster *m = NULL;

    position mpos = display_get_position(p, _("Choose a target for phantasmal forces."),
                                         false, false, 0, true, true);

    if (!pos_valid(mpos))
    {
        return false;
    }

    m = map_get_monster_at(game_map(nlarn, Z(mpos)), mpos);

    if (m == NULL)
    {
        return false;
    }

    gint64 power = (gint64)player_get_int(p) + s->knowledge - game_difficulty(nlarn);
    if (power > (gint64)monster_int(m))
    {
        if (monster_in_sight(m))
        {
            const char *msg = spell_msg_succ(s);
            log_add_entry(nlarn->log, msg,
                    monster_name_art(m, ART_DEF, spells[s->id].msg_succ_case,
                                     g_str_has_prefix(msg, "%s")));
        }

        monster_effect_add(m, effect_new(ET_SCARED));
        return true;
    }
    else
    {
        if (monster_in_sight(m))
        {
            const char *msg = spell_msg_fail(s);
            log_add_entry(nlarn->log, msg,
                    monster_name_art(m, ART_DEF, spells[s->id].msg_fail_case,
                                     g_str_has_prefix(msg, "%s")));
        }
        return false;
    }
}

static bool spell_scare_monsters(spell *s, struct player *p)
{
    int count = 0;
    position pos = pos_invalid;
    map *cmap = game_map(nlarn, Z(p->pos));
    Z(pos) = Z(p->pos);

    /* the radius of this spell is determined by the player's level of
       spell knowledge */
    area *a = area_new_circle(p->pos, 1 + s->knowledge, false);

    for (int y = a->start_y; y < a->start_y + a->size_y; y++)
    {
        Y(pos) = y;

        for (int x = a->start_x; x < a->start_x + a->size_x; x++)
        {
            X(pos) = x;

            if (!pos_valid(pos) || !area_pos_get(a, pos))
            {
                /* possibly reached the level boundary */
                continue;
            }

            monster *m = map_get_monster_at(cmap, pos);

            /* no monster at position? */
            if (m == NULL || !map_pos_is_visible(cmap, p->pos, pos)) continue;

            /* there is a monster, check if it is affected */
            if (player_get_int(p) > (int)monster_int(m))
            {
                monster_effect_add(m, effect_new(ET_SCARED));
                count++;
            }
        }
    }

    /* free allocated memory */
    area_destroy(a);

    return (count > 0);
}

static bool spell_summon_demon(spell *s, struct player *p)
{
    /* find a place near the player for the demon servant */
    position pos = map_find_space_in(game_map(nlarn, Z(p->pos)),
                                     rect_new_sized(p->pos, 2),
                                     LE_MONSTER, false);

    if (!pos_valid(pos))
        return false;

    /* generate a demon */
    monster *demon = monster_new(min(MT_DEMONLORD_I + (s->knowledge - 1),
                                     MT_DEMONLORD_VII), pos, NULL);

    /* turn the demon into a servant */
    monster_update_action(demon, MA_SERVE);

    return true;
}

static bool spell_make_wall(spell *s __attribute__((unused)), player *p)
{
    position pos = display_get_new_position(p, p->pos,
        _("Select a position where you want to place a wall."),
        false, false, false, 0, false, true);

    if (pos_identical(pos, p->pos))
    {
        log_add_entry(nlarn->log, _("You are actually standing there."));
        return false;
    }
    else if (!pos_valid(pos))
    {
        log_add_entry(nlarn->log, _("No wall today."));
        return false;
    }

    map *pmap = game_map(nlarn, Z(p->pos));
    if (map_tiletype_at(pmap, pos) != LT_WALL)
    {
        map_tile *tile = map_tile_at(pmap, pos);

        /* destroy all items at that position */
        if (tile->ilist != NULL)
        {
            inv_destroy(tile->ilist, true);
            tile->ilist = NULL;
        }

        sobject_destroy_at(p, pmap, pos);

        log_add_entry(nlarn->log, _("You have created a wall."));

        tile->type = tile->base_type = LT_WALL;

        monster *m;
        if ((m = map_get_monster_at(pmap, pos)))
        {
            if (monster_type(m) != MT_XORN)
            {
                if (monster_in_sight(m))
                {
                    /* briefly display the new monster before it dies */
                    display_paint_screen(nlarn->p);
                    display_nap(250);

                    log_add_entry(nlarn->log, _("%s is trapped in the wall!"),
                                  monster_get_name_art(m, ART_DEF, GC_NOM, true));
                }

                monster_die(m, nlarn->p);
            }
        }

        return true;
    }
    else
    {
        log_add_entry(nlarn->log, _("There was a wall already."));
        return false;
    }
}

static bool spell_drain_life(spell *s __attribute__((unused)), struct player *p)
{
    int amount;

    /* Calculate range based on wisdom: WIS 12 -> 1, WIS 14 -> 2, WIS 16 -> 3, etc. */
    int range = max(1, (player_get_wis(p) - 12) / 2 + 1);

    /* Calculate HP to sacrifice (up to half of max HP) */
    amount = min(p->hp - 1, (int)p->hp_max / 2);

    /* If no HP to sacrifice, fail */
    if (amount <= 0)
    {
        log_add_entry(nlarn->log, _("You have no life energy to sacrifice!"));
        return false;
    }

    /* Calculate damage per HP: base 5, plus bonus for goodwill > 50 */
    int damage_per_hp = 5;
    if (p->godly_goodwill > 50)
    {
        damage_per_hp += (p->godly_goodwill - 50) / 5;
    }

    int total_damage = amount * damage_per_hp;
    int count = 0;
    position pos = pos_invalid;
    map *cmap = game_map(nlarn, Z(p->pos));
    Z(pos) = Z(p->pos);

    /* Create area around player */
    area *a = area_new_circle(p->pos, range, false);

    for (int y = a->start_y; y < a->start_y + a->size_y; y++)
    {
        Y(pos) = y;

        for (int x = a->start_x; x < a->start_x + a->size_x; x++)
        {
            X(pos) = x;

            if (!pos_valid(pos) || !area_pos_get(a, pos))
            {
                continue;
            }

            monster *m = map_get_monster_at(cmap, pos);

            if (m == NULL || !map_pos_is_visible(cmap, p->pos, pos)) continue;

            if (p->godly_goodwill < 50)
            {
                /* Goodwill < 50: monsters GAIN HP */
                monster_hp_inc(m, total_damage);
                if (monster_in_sight(m))
                    log_add_entry(nlarn->log, _("%s gains health from your sacrifice!"),
                                  monster_get_name_art(m, ART_DEF, GC_NOM, true));
            }
            else
            {
                /* Normal: deal damage */
                m = monster_damage_take(m, damage_new(DAM_MAGICAL, ATT_MAGIC, total_damage,
                                        DAMO_PLAYER, p));
                if (m && monster_in_sight(m))
                    log_add_entry(nlarn->log, _("%s is drained by your sacrifice!"),
                                  monster_get_name_art(m, ART_DEF, GC_NOM, true));
            }
            count++;
        }
    }

    /* Free allocated memory */
    area_destroy(a);

    /* Sacrifice the player's HP */
    player_damage_take(p, damage_new(DAM_MAGICAL, ATT_MAGIC, amount,
                             DAMO_PLAYER, NULL), PD_SPELL, SP_DRL);

    /* Log result */
    if (count > 0)
    {
        log_add_entry(nlarn->log,
                      ngettext("Your sacrifice affected %d monster.",
                               "Your sacrifice affected %d monsters.", count),
                      count);
    }
    else
    {
        log_add_entry(nlarn->log, _("Your sacrifice did not cause any pain."));
    }

    return (count > 0);
}

bool spell_vaporize_rock(spell *sp __attribute__((unused)), player *p)
{
    monster *m;
    map *pmap = game_map(nlarn, Z(p->pos));

    position pos = display_get_new_position(p, p->pos,
        _("What do you want to vaporize?"),
        false, false, false, 0, false, true);

    if (!pos_valid(pos))
    {
        log_add_entry(nlarn->log, _("So you chose not to vaporize anything."));
        return false;
    }

    if (map_tiletype_at(pmap, pos) == LT_WALL)
    {
        map_tiletype_set(pmap, pos, LT_FLOOR);
        p->stats.vandalism++;
    }

    if ((m = map_get_monster_at(pmap, pos)))
    {
        /* xorns take damage from vpr */
        if (monster_type(m) == MT_XORN)
        {
            monster_damage_take(m, damage_new(DAM_PHYSICAL, ATT_NONE,
                                              divert(200, 10), DAMO_PLAYER, p));
        }
        else if (monster_in_sight(m))
        {
            log_add_entry(nlarn->log, _("%s can't be vaporized."),
                          monster_get_name_art(m, ART_DEF, GC_NOM, true));
        }
    }

    sobject_destroy_at(p, pmap, pos);

    return true;
}

/* offer only the spells the permanence spell may bind to an armour item */
static int spell_filter_permanence_candidate(spell *s)
{
    switch (s->id)
    {
    case SP_HEL:
    case SP_CPO:
    case SP_CBL:
        return false;

    /* a permanent, always-on time stop would freeze the game around the
       player for good - binding it to an item must never be possible */
    case SP_STP:
        return false;

    default:
        return true;
    }
}

/* offer only the elemental attack spells the permanence spell may bind
   to a weapon as a limited number of on-hit charges */
static int spell_filter_permanence_weapon_candidate(spell *s)
{
    switch (s->id)
    {
    case SP_BAL:
    case SP_CLD:
    case SP_LIT:
    case SP_CKL:
        return true;

    default:
        return false;
    }
}

/* an item is a permanence target if it is either an unenchanted piece of
   armour or a melee weapon without an already-bound on-hit proc */
static int item_filter_permanence_target_combined(item *it)
{
    return item_filter_permanence_target(it) || item_filter_poisonable(it);
}

static bool spell_permanence(spell *s __attribute__((unused)), struct player *p)
{
    g_assert(p != NULL);

    if (inv_length_filtered(p->inventory, item_filter_permanence_target_combined) == 0)
    {
        log_add_entry(nlarn->log, _("You don't have anything suitable to enchant."));
        return false;
    }

    bool has_candidate = false;
    for (guint idx = 0; idx < p->known_spells->len; idx++)
    {
        spell *known = g_ptr_array_index(p->known_spells, idx);
        if ((spell_type(known) == SC_PLAYER && spell_filter_permanence_candidate(known))
                || spell_filter_permanence_weapon_candidate(known))
        {
            has_candidate = true;
            break;
        }
    }

    if (!has_candidate)
    {
        log_add_entry(nlarn->log, _("You don't know a spell suitable for binding."));
        return false;
    }

    /* choose the item that shall receive the enchantment */
    item *it = display_inventory(_("Choose an item to enchant"), p, &p->inventory,
                                 NULL, false, false, false,
                                 item_filter_permanence_target_combined);

    if (it == NULL)
    {
        log_add_entry(nlarn->log, _("Aborted."));
        return false;
    }

    /* choose the spell to bind to it: weapons take a limited number of
       elemental attack charges, armour takes a permanent player buff */
    bool is_weapon = (it->type == IT_WEAPON);
    spell *bound = is_weapon
        ? display_spell_select(_("Choose a spell to bind to it"), p,
                               SC_MAX, spell_filter_permanence_weapon_candidate)
        : display_spell_select(_("Choose a spell to bind to it"), p,
                               SC_PLAYER, spell_filter_permanence_candidate);

    if (bound == NULL)
    {
        log_add_entry(nlarn->log, _("Aborted."));
        return false;
    }

    /* description of the item before the enchantment changes its name */
    gchar *desc = item_describe(it, player_item_known(p, it), false, true);

    if (is_weapon)
    {
        /* a weapon gets a limited number of on-hit charges instead of a
           permanent effect; more knowledge of the spell buys more charges,
           capped by the width of item::charges */
        it->charges = min((int)(5 * bound->knowledge), 15);
        it->charge_source = bound->id;
    }
    else
    {
        /* create the bound effect at the caster's current knowledge of the
           spell; binding it permanently costs a knowledge level (see below),
           which is what keeps this from being far too powerful */
        effect_t et = spell_effect(bound);
        effect *e = effect_new(et);

        if (effect_type_inc_amount(et))
            e->amount = effect_type_amount(et) * bound->knowledge;

        item_effect_add(it, e);

        /* if the item is currently worn, the effect takes hold immediately;
           otherwise it will activate the next time the item is equipped */
        if (player_item_is_equipped(p, it))
            player_effect_add(p, e);
    }

    if (is_weapon)
    {
        /* charges are consumed and eventually run out, unlike an armour
           effect, so "permanently" would be misleading here */
        log_add_entry(nlarn->log, _("You imbue %s with %d charges of %s."),
                     desc, it->charges, spell_name(bound));
    }
    else
    {
        log_add_entry(nlarn->log, _("You bind %s permanently to %s."),
                     spell_name(bound), desc);
    }
    g_free(desc);

    /* the caster's own knowledge of the spell is diminished in exchange */
    bound->knowledge--;

    if (bound->knowledge == 0)
    {
        log_add_entry(nlarn->log, _("You have forgotten how to cast %s."),
                      spell_name(bound));

        if (p->last_spell == bound)
            p->last_spell = NULL;

        g_ptr_array_remove(p->known_spells, bound);
    }

    return true;
}

const char *spell_enchantment_name_raw(spell_id id)
{
    switch (id)
    {
    case SP_HAS:
        return g_dpgettext2(NULL, "spell", NC_("spell", "speed"));

    case SP_WTW:
        return g_dpgettext2(NULL, "spell", NC_("spell", "wall-walking"));

    /* weapon charges read better as the elemental noun than the spell's
       own name (a "sword of fire", not a "sword of fireball") */
    case SP_BAL:
        return g_dpgettext2(NULL, "spell", NC_("spell", "fire"));

    case SP_CLD:
        return g_dpgettext2(NULL, "spell", NC_("spell", "cold"));

    case SP_CKL:
        return g_dpgettext2(NULL, "spell", NC_("spell", "acid"));

    default:
        return spell_name_raw(id);
    }
}

const char *book_desc(spell_id book_id)
{
    g_assert(book_id < SP_MAX);
    return g_dpgettext2(NULL, "book",
            book_obfuscation[nlarn->book_desc_mapping[book_id]].desc);
}

int book_weight(item *book)
{
    g_assert (book != NULL && book->type == IT_BOOK);
    return book_obfuscation[nlarn->book_desc_mapping[book->id]].weight;
}

colour_t book_colour(item *book)
{
    g_assert (book != NULL && book->type == IT_BOOK);
    return book_obfuscation[nlarn->book_desc_mapping[book->id]].fg;
}

item_usage_result book_read(struct player *p, item *book)
{
    item_usage_result result = { false, false };
    gchar *desc = item_describe(book, player_item_known(p, book),
                                true, true);

    if (player_effect(p, ET_BLINDNESS))
    {
        log_add_entry(nlarn->log, _("As you are blind you can't read %s."),
                      desc);

        g_free(desc);
        return result;
    }

    if (book->cursed && book->blessed_known)
    {
        log_add_entry(nlarn->log, _("You'd rather not read this cursed book."));
        g_free(desc);
        return result;
    }

    log_add_entry(nlarn->log, _("You start reading %s."), desc);

    /*
     * Try to complete reading the book.
     * Reading a book takes ten turns per spell level.
     */
    if (!player_make_move(p, 10 * spell_level_by_id(book->id),
                          true, _("reading %s"), desc))
    {
        /* the action has been aborted */
        g_free(desc);
        return result;
    }

    g_free(desc);

    /* the book has successfully been read - increase number of books read */
    p->stats.books_read++;

    /* cursed spell books have nasty effects */
    if (book->cursed)
    {
        log_add_entry(nlarn->log, _("There was something wrong with this book! "
                      "It crumbles to dust."));

        player_mp_lose(p, rand_0n(p->mp));
        result.used_up = true;
    }
    else
    {
        switch (spell_learn(p, book->id))
        {
        case 0:
            log_add_entry(nlarn->log, _("You cannot understand the content of this book."));
            // Bad pun. Compare against the untranslated description.
            if (strcmp(book_obfuscation[nlarn->book_desc_mapping[book->id]].desc, "dull") == 0)
                log_add_entry(nlarn->log, _("It seems really boring, though."));
            break;

        case 1:
            /* learnt spell */
            log_add_entry(nlarn->log, _("You master the spell %s."),
                          spell_name_by_id(book->id));

            result.used_up = true;
            result.identified = true;
            break;

        default:
            /* improved knowledge of spell */
            log_add_entry(nlarn->log, _("You improved your knowledge of the spell %s."),
                          spell_name_by_id(book->id));

            result.used_up = true;
            result.identified = true;
            break;
        }

        /* five percent chance to increase intelligence */
        if (result.used_up && chance(2))
        {
            log_add_entry(nlarn->log, _("Reading makes you ingenious."));
            p->intelligence++;
        }
    }

    return result;
}

static int spell_cast(player *p, spell *s)
{
    int turns = 0;
    bool well_done = false;

    /* insufficient mana */
    if (p->mp < spell_level(s))
    {
        log_add_entry(nlarn->log, _("You lack the power to cast %s."),
                      spell_name(s));

        return 0;
    }
    else if (spell_success_value(p, s) < 1)
    {
        log_add_entry(nlarn->log, _("This spell is too difficult for you."));
        return 0;
    }

    log_add_entry(nlarn->log, _("You cast %s."), spell_name(s));

    /* time usage */
    turns = 1;

    /* bad luck, low intelligence */
    if (chance(1) || spell_success_value(p, s) < (int)rand_1n(16))
    {
        log_add_entry(nlarn->log, _("It didn't work!"));
        player_mp_lose(p, spell_level(s));

        return turns;
    }

    /* call the spell's function */
    well_done = spells[s->id].function(s, p);

    if (!well_done)
        return 0;

    /* spell has been cast successfully, set mp usage accordingly */
    player_mp_lose(p, spell_level(s));

    /* increase number of spells cast */
    p->stats.spells_cast++;

    /* increase usage counter for this specific spell */
    s->used++;

    return turns;
}

static void spell_print_success_message(spell *s, monster *m)
{
    g_assert(s != NULL && m != NULL);

    /* invisible monster -> no message */
    if (!monster_in_sight(m))
    {
        log_add_entry(nlarn->log, _("You think you've hit something."));
        return;
    }

    /* no message defined */
    if (spell_msg_succ(s) == NULL)
        return;

    const char *msg = spell_msg_succ(s);
    log_add_entry(nlarn->log, msg,
            monster_get_name_art(m, ART_DEF, spells[s->id].msg_succ_case,
                                 g_str_has_prefix(msg, "%s")));
}

static void spell_print_failure_message(spell *s, monster *m)
{
    g_assert(s != NULL && m != NULL);

    /* invisible monster -> no message */
    if (!monster_in_sight(m))
        return;

    /* no message defined */
    if (spell_msg_fail(s) == NULL)
        return;

    const char *msg = spell_msg_fail(s);
    log_add_entry(nlarn->log, msg,
            monster_get_name_art(m, ART_DEF, spells[s->id].msg_fail_case,
                                 g_str_has_prefix(msg, "%s")));
}

static int count_adjacent_water_squares(position pos)
{
    position p = pos_invalid;
    Z(p) = Z(pos);

    int count = 0;
    for (X(p) = X(pos) - 1; X(p) <= X(pos) + 1; X(p)++)
        for (Y(p) = Y(pos) - 1; Y(p) <= Y(pos) + 1; Y(p)++)
        {
            if (!pos_valid(p))
                continue;

            if (pos_identical(p, pos))
                continue;

            const map_tile *tile = map_tile_at(game_map(nlarn, Z(pos)), p);
            if (tile->type == LT_WATER || tile->type == LT_DEEPWATER)
                count++;
        }

    return count;
}

static int try_drying_ground(position pos)
{
    map_tile *tile = map_tile_at(game_map(nlarn, Z(pos)), pos);
    if (tile->type == LT_DEEPWATER)
    {
        /* success chance depends on number of adjacent water squares */
        const int adj_water = count_adjacent_water_squares(pos);
        if ((int)rand_1n(9) <= adj_water)
        {
            log_add_entry(nlarn->log, _("Nothing happens."));
            return false;
        }

        tile->type = LT_WATER;
        log_add_entry(nlarn->log, _("The water is more shallow now."));
        return true;
    }
    else if (tile->type == LT_WATER)
    {
        /* success chance depends on number of adjacent water squares */
        const int adj_water = count_adjacent_water_squares(pos);
        if ((int)rand_1n(9) <= adj_water)
        {
            log_add_entry(nlarn->log, _("Nothing happens."));
            return false;
        }

        if (tile->base_type == LT_NONE)
            tile->type = LT_DIRT;
        else
            tile->type = tile->base_type;

        if (tile->timer)
            tile->timer = 0;

        log_add_entry(nlarn->log, _("The water evaporates!"));
        return true;
    }
    return false;
}

static bool spell_blast_traj_pos_hit(const GList *traj,
        const damage_originator *damo __attribute__((unused)),
        gpointer data1,
        gpointer data2 __attribute__((unused)))
{
    position pos;
    pos_val(pos) = GPOINTER_TO_UINT(traj->data);

    map *cmap = game_map(nlarn, Z(pos));

    /* stop at walls without updating the blast position,
       so the explosion lands in the last open tile */
    if (map_tiletype_at(cmap, pos) == LT_WALL)
        return true;

    /* advance the blast centre to this open tile */
    *(position *)data1 = pos;

    /* statues block the projectile; the blast is centred on the statue tile */
    if (map_sobject_at(cmap, pos) == LS_STATUE)
        return true;

    /* stop at medium-or-larger monsters, as they block the projectile */
    monster *m = map_get_monster_at(cmap, pos);
    if (m != NULL && monster_size(m) >= MEDIUM)
        return true;

    return false;
}

static bool spell_traj_pos_hit(const GList *traj,
        const damage_originator *damo,
        gpointer data1, gpointer data2)
{
    position pos;
    pos_val(pos) = GPOINTER_TO_UINT(traj->data);

    return spell_area_pos_hit(pos, damo, data1, data2);
}

static bool spell_area_pos_hit(position pos,
        const damage_originator *damo,
        gpointer data1, gpointer data2)
{
    spell *sp = (spell *)data1;
    damage *dam = (damage *)data2;
    map *cmap = game_map(nlarn, Z(pos));
    sobject_t mst = map_sobject_at(cmap, pos);
    monster *m = map_get_monster_at(cmap, pos);
    item_erosion_type iet;
    bool terminated = false;

    /* determine if the spell causes item erosion */
    switch (sp->id)
    {
    case SP_BAL:
        iet = IET_BURN;
        break;

    default:
        iet = IET_NONE;
        break;
    }

    /* The spell hit a sobject. */
    if (mst > LS_NONE)
    {
        if (mst == LS_MIRROR && fov_get(nlarn->p->fv, pos))
        {
            /* reflection is handled in map_trajectory, but we need
               to generate a message here if the mirror is visible */
            log_add_entry(nlarn->log, _("The mirror reflects %s!"),
                          spell_name_art(sp, ART_DEF, GC_ACC, false));
            return terminated;
        }

        if (mst == LS_STATUE
                && game_difficulty(nlarn) < 3
                && dam->amount >= 45)
        {
            sobject_destroy_at(damo->originator, cmap, pos);
            terminated = true;
        }

        if (mst == LS_CLOSEDDOOR && (spell_level(sp) > 2))
        {
            /* Blast the door away */
            sobject_destroy_at(damo->originator, cmap, pos);
            terminated = true;
        }
    }

    /* The spell hit a monster */
    if (m != NULL)
    {
        spell_print_success_message(sp, m);

        /* erode the monster's inventory */
        if (iet > IET_NONE)
            inv_erode(monster_inv(m), iet, false, NULL);

        damage *mon_dam = damage_copy(dam);
        if (sp->id == SP_SSP)
            mon_dam->amount = mon_dam->amount * monster_size(m) / MEDIUM;
        monster_damage_take(m, mon_dam);

        /*
         * If the monster is at least of human size, the spell stops at
         * the monster, otherwise it passes and may hit other monsters
         */
        if (monster_size(m) >= MEDIUM)
            terminated = true;
    }

    /* The spell hit the player */
    if (pos_identical(nlarn->p->pos, pos))
    {
        if (player_effect(nlarn->p, ET_REFLECTION))
        {
            /* The player reflects the spell. Actual handling of the reflection
               is done in map_trajectory, just give a message here. */
            log_add_entry(nlarn->log, _("Your amulet reflects %s!"),
                          spell_name_art(sp, ART_DEF, GC_ACC, false));
        }
        else
        {
            if (player_evade(nlarn->p))
            {
                if (!player_effect(nlarn->p, ET_BLINDNESS))
                {
                    log_add_entry(nlarn->log, _("%s whizzes by you!"),
                                  spell_name_art(sp, ART_DEF, GC_NOM, true));
                }

                /* missed */
                terminated = false;
            }
            else
            {
                log_add_entry(nlarn->log, _("%s hits you!"),
                              spell_name_art(sp, ART_DEF, GC_NOM, true));
                player_damage_take(nlarn->p, damage_copy(dam), PD_SPELL, sp->id);

                /* erode the player's inventory */
                if (iet > IET_NONE)
                {
                    /*
                     * Filter equipped and exposed items, e.g.
                     * a body armour will not be affected by erosion
                     * when the player wears a cloak over it.
                     */
                    inv_erode(&(nlarn->p->inventory), iet, true,
                            player_item_filter_unequippable);
                }

                /* hit */
                terminated = true;
            }
        } /* The spell wasn't reflected */
    } /* The spell hit the player's position */

    if (iet > IET_NONE && map_ilist_at(cmap, pos))
    {
        /* there are items at the given map position, erode them */
        inv_erode(map_ilist_at(cmap, pos), iet,
                fov_get(nlarn->p->fv, pos), NULL);
    }

    return terminated;
}

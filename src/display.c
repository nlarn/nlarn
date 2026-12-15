/*
 * display.c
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
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#ifdef SDLPDCURSES
# define PDC_WIDE
/* request the ncurses-compatible mouse interface */
# define PDC_NCMOUSE
# include "sdl2/pdcsdl.h"
# undef min
# undef max

static gchar *font_name;

const int DEFAULT_ROWS = 25;
const int DEFAULT_COLS = 90;
#endif

#include <glib/gi18n.h>

#include "colours.h"
#include "config.h"
#include "display.h"
#include "fov.h"
#include "map.h"
#include "extdefs.h"
#include "spheres.h"

static bool display_initialised = false;

/* linked list of opened windows */
static GList *windows = NULL;

/* The mouse event belonging to the last KEY_MOUSE key code returned
   by display_getch(). Retrieving the event right away keeps the mouse
   event queue in sync with the key codes even when a KEY_MOUSE key is
   discarded by an input loop that does not care for the mouse. */
static MEVENT display_mouse_event;

/* A one-shot target position set by the context menu (via
   display_set_pending_target); consumed by the next display_get_position
   call so a spell or thrown item hits the clicked tile without a second
   prompt. All-ones makes X negative, i.e. an invalid (no target) position. */
static position display_pending_target = { .val = 0xFFFFFFFFu };

/* Screen geometry of the scroll bar drawn most recently by
   display_window_scrollbar(), so a click on the track can be turned into
   a page up/down. Only one scrollable window is active at a time; col is
   -1 when no track is currently shown. */
static struct {
    int col;          /* screen column of the scroll bar */
    int track_top;    /* screen row of the first track cell */
    int track_bottom; /* screen row of the last track cell */
    int thumb_top;    /* screen row of the thumb's top */
    int thumb_bottom; /* screen row of the thumb's bottom */
} display_scrollbar = { .col = -1 };

static attr_t mvwcprintw(WINDOW *win, attr_t defattr, attr_t currattr,
                         colour_t bg, int y, int x, const char *fmt, ...);

static void display_inventory_help(GPtrArray *callbacks);

static display_window *display_window_new(int x1, int y1, int width,
        int height, const char *title);

static void display_window_update_title(display_window *dwin, const char *title);
static void display_window_update_caption(display_window *dwin, char *caption);
static void display_window_scrollbar(display_window *dwin, guint offset,
                                     guint visible, guint total);
static int display_window_arrow_at(display_window *dwin, int x, int y);
static int display_scroll_getch(display_window *dwin, int *autoscroll);
static int display_mouse_key(WINDOW *win);

static display_window *display_item_details(guint x1, guint y1, guint width,
                                            item *it, player *p, bool shop);

static void display_spheres_paint(sphere *s, player *p);

const int DISPLAY_WINDOW_MAX_WIDTH = 78;

void display_init()
{
#ifdef NCURSES_VERSION
    /*
     * Don't wait for trailing key codes after an ESC key is pressed.
     * This breaks compatibility with very old terminals connected over
     * very slow serial lines - I think I can live with that.
     */
    set_escdelay(0);
#endif

#ifdef SDLPDCURSES
    /* Set the window icon */
    char *icon_name = g_strdup_printf("%s/nlarn-128.bmp", nlarn_libdir);
    g_setenv("PDC_ICON", icon_name, 1);
    g_free(icon_name);

    /* If a font size was defined, export it to the environment
     * before initialising PDCurses. */
    if (config.font_size)
    {
        gchar size[4];
        g_snprintf(size, 3, "%d", config.font_size);
        g_setenv("PDC_FONT_SIZE", size, true);
    }

    /* Set the font - allow overriding this default */
    font_name = g_strdup_printf("%s/FiraMono-Medium.otf", nlarn_libdir);
    g_setenv("PDC_FONT", font_name, 0);
#endif

    /* Start curses mode */
    initscr();

#ifdef SDLPDCURSES
    /* These initialisations have to be done after initscr(), otherwise
       the window is not yet available. */
    /* Set the window title */
    char *window_title = g_strdup_printf("NLarn %s", nlarn_version);

    PDC_set_title(window_title);
    g_free(window_title);

    /* default to 90 columns when using SDL PDCurses */
    resize_term(DEFAULT_ROWS, DEFAULT_COLS);

    display_toggle_fullscreen(false);

    /* return modifier keys pressed with key */
    PDC_return_key_modifiers(true);
#endif

    /* initialize colours */
    start_color();  /* Curses */
    colours_init(config.colour_scheme); /* We */

    /* control special keys in application */
    raw();

    /* suppress input echo */
    noecho();

    /* enable function keys */
    keypad(stdscr, true);

    /* want all 8 bits */
    meta(stdscr, true);

    /* Enable mouse support: window dragging needs the left button's
       press and release events plus the pointer position while the
       button is held. PDCurses reports the latter as BUTTONn_MOVED
       events, ncurses as REPORT_MOUSE_POSITION. The right button is
       used for context actions, and the mouse wheel is reported as
       BUTTON4 (up) and BUTTON5 (down) by both. */
#ifdef NCURSES_VERSION
    mousemask(BUTTON1_PRESSED | BUTTON1_RELEASED | BUTTON1_CLICKED
            | BUTTON3_PRESSED | BUTTON3_CLICKED
            | BUTTON4_PRESSED | BUTTON5_PRESSED
            | REPORT_MOUSE_POSITION, NULL);
#else
    mousemask(BUTTON1_PRESSED | BUTTON1_RELEASED | BUTTON1_CLICKED
            | BUTTON3_PRESSED | BUTTON3_CLICKED
            | BUTTON4_PRESSED | BUTTON5_PRESSED
            | BUTTON1_MOVED, NULL);
#endif

    /* Report press and release events separately and immediately
       instead of merging them into click events after a delay. */
    mouseinterval(0);

    /* make cursor invisible */
    curs_set(0);

    /* update display initialisation status */
    display_initialised = true;
}

/* convenience helper against endless repetition */
static int waddwach(WINDOW *win, const wchar_t ch, short color_pair, attr_t attrs)
{
    cchar_t cchar = {0};
    /* transform the given character into a zero-terminated string */
    const wchar_t chs[] = { ch, 0 };

    setcchar(&cchar, chs, attrs, color_pair, NULL);
    return wadd_wch(win, &cchar);
}

#define addwach(ch, color_pair, attrs) waddwach(stdscr, ch, color_pair, attrs)

/* mvaddch for wide characters with an additional attribute parameter */
static int mvaddwach(int y, int x, attr_t attrs, wchar_t ch)
{
    move(y, x);
    return waddwach(stdscr, ch, PAIR_NUMBER(attrs), attrs & ~A_COLOR);
}

/* printw with an additional attribute parameter */
#define aprintw(attrs, fmt, ...) \
    attron(attrs); \
    printw(fmt, ##__VA_ARGS__); \
    attroff(attrs)

/* mvwprintw with an additional attribute parameter */
#define mvwaprintw(win, y, x, attrs, fmt, ...) \
    wattron(win, attrs); \
    mvwprintw(win, y, x, fmt, ##__VA_ARGS__); \
    wattroff(win, attrs)

/* mvprintw with an additional attribute parameter */
#define mvaprintw(y, x, attrs, fmt, ...) \
    mvwaprintw(stdscr, y, x, attrs, fmt, ##__VA_ARGS__)

attr_t display_player_hp_colour(const player *p, bool status)
{
    attr_t attrs = 0;
    if (p->hp <= ((int)p->hp_max / 10))      /* 10% hp left */
        attrs = COLOR_PAIR(LUMINOUS_RED) | A_BLINK;
    else if (p->hp <= ((int)p->hp_max / 4))  /* 25% hp left */
        attrs = COLOR_PAIR(STRAWBERRY_RED);
    else if (p->hp <= ((int)p->hp_max / 2))  /* 50% hp left */
        attrs = COLOR_PAIR(BLOOD_RED);
    else
        attrs = COLOR_PAIR(status ? LIGHT_BRIGHT_GREEN : WHEAT);

#ifdef SDLPDCURSES
    /* enable blinking on SDL PDCurses display for very low hp */
    if (attrs & A_BLINK) {
        PDC_set_blink(true);
    } else {
        PDC_set_blink(false);
    }
#endif

    return attrs;
}

void display_paint_screen(player *p)
{
    position pos = pos_invalid;
    attr_t attrs;              /* curses attributes */

    /* draw line around map */
    (void)mvhline(MAP_MAX_Y, 0, ACS_HLINE, MAP_MAX_X);
    (void)mvvline(0, MAP_MAX_X, ACS_VLINE, MAP_MAX_Y);
    (void)mvaddch(MAP_MAX_Y, MAP_MAX_X, ACS_LRCORNER);

    /* make shortcut to the visible map */
    map *vmap = game_map(nlarn, Z(p->pos));

    /* draw map */
    Z(pos) = Z(p->pos);
    for (Y(pos) = 0; Y(pos) < MAP_MAX_Y; Y(pos)++)
    {
        /* position cursor */
        move(Y(pos), 0);

        for (X(pos) = 0; X(pos) < MAP_MAX_X; X(pos)++)
        {
            if (game_fullvis(nlarn) || fov_get(p->fv, pos))
            {
                /* draw the truth */
                display_cell dc = map_get_tile(vmap, pos);
                addwach(dc.glyph, dc.colour, dc.reversed ? WA_REVERSE : 0);
            }
            else /* i.e. !fullvis && !visible: draw players memory */
            {
                const bool has_items = player_memory_of(p, pos).item;
                if (player_memory_of(p, pos).sobject)
                {
                    /* draw stationary object */
                    sobject_t ms = player_memory_of(p, pos).sobject;

                    wchar_t glyph;
                    if (ms == LS_CLOSEDDOOR || ms == LS_OPENDOOR)
                        glyph = map_get_door_glyph(vmap, pos, ms);
                    else
                        glyph = so_get_glyph(ms);

                    addwach(glyph, so_get_colour(ms), has_items ? WA_REVERSE : 0);
                }
                else if (has_items)
                {
                    /* draw items */
                    const bool has_trap = (player_memory_of(p, pos).trap);

                    addwach(item_glyph(
                        player_memory_of(p, pos).item),
                        player_memory_of(p, pos).item_colour,
                        has_trap ? WA_REVERSE : 0
                    );
                }
                else if (player_memory_of(p, pos).trap)
                {
                    /* draw trap */
                    addwach('^', trap_colour(player_memory_of(p, pos).trap), 0);
                }
                else
                {
                    /* draw tile */
                    addwach(mt_get_glyph(player_memory_of(p, pos).type), FUSCOUS_GREY, 0);
                }
            }

            /* draw monsters */
            monster *monst = map_get_monster_at(vmap, pos);

            if (monst == NULL)
            {
                /* no monster found */
                continue;
            }

            if (game_fullvis(nlarn)
                    || player_effect(p, ET_DETECT_MONSTER)
                    || monster_in_sight(monst))
            {
                position mpos = monster_pos(monst);
                mvaddwach(Y(mpos), X(mpos), COLOR_PAIR(monster_color(monst)), monster_glyph(monst));
            }
        }
    }

    /* draw spheres */
    g_ptr_array_foreach(nlarn->spheres, (GFunc)display_spheres_paint, p);

    /* draw player */
    wchar_t pc;
    attr_t player_attributes = display_player_hp_colour(p, false);

    if (player_effect(p, ET_INVISIBILITY))
    {
        pc = ' ';
        attrs = A_REVERSE | player_attributes;
    }
    else
    {
        pc = '@';
        attrs = player_attributes;
    }

    mvaddwach(Y(p->pos), X(p->pos), attrs, pc);


    /* *** first status line below map *** */
    move(MAP_MAX_Y + 1, 0);
    clrtoeol();

    /* player name */
    if (p->name)
    {
        /* the player's name can be NULL directly after starting the game */
        printw("%s", p->name);
    }

    /* current HPs */
    mvaprintw(MAP_MAX_Y + 1, MAP_MAX_X - 21, display_player_hp_colour(p, true),
            "HP %3d", p->hp);

    /* max HPs */
    mvaprintw(MAP_MAX_Y + 1, MAP_MAX_X - 15,
        COLOR_PAIR(LIGHT_BRIGHT_GREEN), "/%-3d", player_get_hp_max(p));

    /* current MPs */
    if (p->mp <= ((int)p->mp_max / 10)) /* 10% mp left */
        attrs = COLOR_PAIR(AQUA_BLUE);
    else if (p->mp <= ((int)p->mp_max / 4))  /* 25% mp left */
        attrs = COLOR_PAIR(CERULEAN);
    else if (p->mp <= ((int)p->mp_max / 2))  /* 50% mp left */
        attrs = COLOR_PAIR(WATER_BLUE);
    else
        attrs = COLOR_PAIR(AZUL);

    mvaprintw(MAP_MAX_Y + 1, MAP_MAX_X - 10, attrs, "MP %3d", p->mp);

    /* max MPs */
    mvaprintw(MAP_MAX_Y + 1, MAP_MAX_X - 4,
        COLOR_PAIR(AZUL), "/%-3d", player_get_mp_max(p));

    /* game time */
    mvprintw(MAP_MAX_Y + 1, MAP_MAX_X + 1, "T %-6d", game_turn(nlarn));

    /* *** second status line below map *** */
    move(MAP_MAX_Y + 2, 0);
    clrtoeol();

    /* player level description */
    char *pld = g_strdup(player_get_level_desc(p));
    pld[0] = g_ascii_toupper(pld[0]);
    printw("%s", pld);
    g_free(pld);

    /* experience points / level */
    mvaprintw(MAP_MAX_Y + 2, MAP_MAX_X - 21, COLOR_PAIR(LED_BLUE),
        "XP %3d/%-5d", p->level, p->experience);

    /* dungeon map */
    mvprintw(MAP_MAX_Y + 2, MAP_MAX_X + 1, "Lvl: %s", map_name(vmap));


    /* *** RIGHT STATUS *** */

    /* strength */
    mvprintw(1, MAP_MAX_X + 3, "STR ");

    if (player_get_str(p) > (int)p->strength)
        attrs = COLOR_PAIR(GREEN_HAZE);
    else if (player_get_str(p) < (int)p->strength)
        attrs = COLOR_PAIR(STRAWBERRY_RED);
    else
        attrs = COLOR_PAIR(WHITE);

    aprintw(attrs, "%2d", player_get_str(p));
    clrtoeol();

    /* dexterity */
    mvprintw(2, MAP_MAX_X + 3, "DEX ");

    if (player_get_dex(p) > (int)p->dexterity)
        attrs = COLOR_PAIR(GREEN_HAZE);
    else if (player_get_dex(p) < (int)p->dexterity)
        attrs = COLOR_PAIR(STRAWBERRY_RED);
    else
        attrs = COLOR_PAIR(WHITE);

    aprintw(attrs, "%2d", player_get_dex(p));
    clrtoeol();

    /* constitution */
    mvprintw(3, MAP_MAX_X + 3, "CON ");

    if (player_get_con(p) > (int)p->constitution)
        attrs = COLOR_PAIR(GREEN_HAZE);
    else if (player_get_con(p) < (int)p->constitution)
        attrs = COLOR_PAIR(STRAWBERRY_RED);
    else
        attrs = COLOR_PAIR(WHITE);

    aprintw(attrs, "%2d", player_get_con(p));
    clrtoeol();

    /* intelligence */
    mvprintw(4, MAP_MAX_X + 3, "INT ");

    if (player_get_int(p) > (int)p->intelligence)
        attrs = COLOR_PAIR(GREEN_HAZE);
    else if (player_get_int(p) < (int)p->intelligence)
        attrs = COLOR_PAIR(STRAWBERRY_RED);
    else
        attrs = COLOR_PAIR(WHITE);

    aprintw(attrs, "%2d", player_get_int(p));
    clrtoeol();

    /* wisdom */
    mvprintw(5, MAP_MAX_X + 3, "WIS ");

    if (player_get_wis(p) > (int)p->wisdom)
        attrs = COLOR_PAIR(GREEN_HAZE);
    else if (player_get_wis(p) < (int)p->wisdom)
        attrs = COLOR_PAIR(STRAWBERRY_RED);
    else
        attrs = COLOR_PAIR(WHITE);

    aprintw(attrs, "%2d", player_get_wis(p));
    clrtoeol();

    /* clear line below Wisdom */
    move(6, MAP_MAX_X + 1);
    clrtoeol();

    /* wielded weapon */
    if (p->eq_weapon)
    {
        char *wdesc = weapon_shortdesc(p->eq_weapon, COLS - MAP_MAX_X - 4);
        mvprintw(7, MAP_MAX_X + 3, "%s", wdesc);
        g_free(wdesc);
    }
    else
    {
        mvaprintw(7, MAP_MAX_X + 3, COLOR_PAIR(LUMINOUS_RED), "%s", _("unarmed"));
    }
    clrtoeol();

    /* armour class */
    mvprintw(8, MAP_MAX_X + 3, "AC: %2d", player_get_ac(p));
    clrtoeol();

    /* gold */
    mvaprintw(9, MAP_MAX_X + 3, COLOR_PAIR(PIRATE_GOLD), "$%-7d", player_get_gold(p));
    clrtoeol();

    /* clear line below gold */
    move(10, MAP_MAX_X + 1);
    clrtoeol();

    /* clear lines */
    for (guint i = 0; i < 7; i++)
    {
        move(11 + i, MAP_MAX_X + 3);
        clrtoeol();
    }

    /* display effect descriptions */
    if (p->effects->len > 0)
    {
        const guint available_space = COLS - MAP_MAX_X - 4;
        char **efdescs = strv_new();

        /* collect effect descriptions */
        for (guint i = 0; i < p->effects->len; i++)
        {
            effect *e = game_effect_get(nlarn, g_ptr_array_index(p->effects, i));

            if (effect_get_desc(e) == NULL)
                continue;

            char *desc = g_strdup(effect_get_desc(e));

            if (g_utf8_strlen(desc, -1) > (glong)available_space)
            {
                /* truncate at a character boundary, not mid-sequence */
                char *cut = g_utf8_offset_to_pointer(desc, available_space - 1);
                cut[0] = '.';
                cut[1] = '\0';
            }

            if ((e->type == ET_WALL_WALK || e->type == ET_LEVITATION)
                    && e->turns < 6)
            {
                /* fading effects */
                gchar *cdesc = g_strdup_printf("`LUMINOUS_RED`%s`end`", desc);
                strv_append_unique(&efdescs, cdesc);
                g_free(cdesc);
            }
            else if (e->type > ET_LEVITATION)
            {
                /* negative effects */
                gchar *cdesc = g_strdup_printf("`LIGHT_MAGENTA`%s`end`", desc);
                strv_append_unique(&efdescs, cdesc);
                g_free(cdesc);
            }
            else
            {
                /* other effects */
                strv_append_unique(&efdescs, desc);
            }

            g_free(desc);
        }

        /* display effect descriptions */
        attr_t currattr = COLOURLESS;
        for (guint i = 0; i < g_strv_length(efdescs); i++)
        {
            currattr = mvwcprintw(stdscr, COLOR_PAIR(CORNFLOWER_BLUE),
                currattr, PF_BG, 11 + i, MAP_MAX_X + 3, efdescs[i]);
        }

        g_strfreev(efdescs);
    }

    /* *** MESSAGES *** */
    /* number of lines which can be displayed */
    guint y = LINES > 20 ? LINES - 20 : 0;

    /* storage for the game time of messages */
    /* at least one element: an array of zero length is not allowed, and
       there are no message lines on a screen of 20 lines or less */
    guint ttime[max(y, 1)];

    /* hold original length of text */
    guint x = 1;

    /* line counter */
    guint i = 0;

    /* storage for formatted messages */
    GPtrArray *text = NULL;

    /* if log contains buffered messaged, display them */
    if (log_buffer(nlarn->log))
    {
        text = text_wrap(log_buffer(nlarn->log), COLS, 2);
        for (x = 1; x <= (unsigned)min(text->len, y); x++)
            ttime[x - 1] = game_turn(nlarn);
    }

    /* retrieve game log and reformat messages to window width */
    while (((text == NULL) || (text->len < y)) && (log_length(nlarn->log) > i))
    {
        message_log_entry *le = log_get_entry(nlarn->log,
                                              log_length(nlarn->log) - 1 - i);

        if (text == NULL)
            text = text_wrap(le->message, COLS, 2);
        else
            text = text_append(text, text_wrap(le->message, COLS, 2));

        /* store game time for associated text line */
        while ((x <= text->len) && (x <= y))
        {
            ttime[x - 1] = le->gtime;
            x++;
        }

        i++;
    }

    /* ensure consistent colours for messages spanning multiple lines */
    attr_t currattr = COLOURLESS;
    /* there is no text at all as long as nothing has been logged */
    for (y = 20, i = 0;
            (text != NULL) && (y < (unsigned)LINES) && (i < text->len);
            i++, y++)
    {
        /* default colour for the line */
        attr_t def_attrs = (i == 0 && game_turn(nlarn) - ttime[i] < 5)
            ? COLOR_PAIR(WHITE)
            : COLOR_PAIR(OSLO_GREY);

        /* reset current color when switching log entries */
        if (i > 0 && ttime[i - 1] != ttime[i])
            currattr = COLOURLESS;

        currattr = mvwcprintw(stdscr, def_attrs, currattr,
            BLACK, y, 0, g_ptr_array_index(text, i));

        clrtoeol();
    }

    if (text != NULL)
        text_destroy(text);

    display_draw();
}

void display_shutdown()
{
#ifdef SDLPDCURSES
    g_free(font_name);
    font_name = NULL;
#endif

    /* only terminate curses mode when the display has been initialised */
    if (display_initialised)
    {
        /* end curses mode */
        endwin();

        /* update display initialisation status */
        display_initialised = false;
    }
}

bool display_available()
{
    return display_initialised;
}

void display_draw()
{
#ifdef PDCURSES
    /* I have no idea why, but panels are not redrawn when
     * using PDCurses without calling touchwin for it. */
    GList *iterator = windows;
    while (iterator) {
        display_window *win = (display_window *)iterator->data;
        touchwin(win->window);
        iterator = iterator->next;
    }
#endif

    /* mark stdscr and all panels for redraw */
    update_panels();

    /* finally commit all the prepared updates */
    doupdate();
}

void display_paint_glyph(position pos, wchar_t glyph, colour_t fg)
{
    move(Y(pos), X(pos));
    (void)waddwach(stdscr, glyph, fg, 0);
}

void display_nap(guint ms)
{
    napms(ms);
}

void display_animate_glyph(position pos, wchar_t glyph, colour_t fg, bool keep)
{
    display_paint_glyph(pos, glyph, fg);
    display_draw();

    /* sleep a while to show the glyph's position */
    napms(100);

    /* repaint the screen unless requested otherwise */
    if (!keep)
        display_paint_screen(nlarn->p);
}

void display_flash_monsters(player *p, GList *monsters)
{
    if (monsters == NULL)
        return;

    /* blink the given monsters a few times to draw the player's
       attention to what interrupted the automatic movement */
    for (int blink = 0; blink < 3; blink++)
    {
        /* highlight the monsters' cells */
        for (GList *iter = monsters; iter != NULL; iter = iter->next)
        {
            position mpos = monster_pos((monster *)iter->data);
            mvwchgat(stdscr, Y(mpos), X(mpos), 1,
                     A_REVERSE | A_BOLD, LUMINOUS_RED, NULL);
        }
        display_draw();
        napms(90);

        /* restore the normal screen */
        display_paint_screen(p);
        napms(90);
    }
}

static int item_sort_normal(gconstpointer a, gconstpointer b, gpointer data)
{
    return item_sort(a, b, data, false);
}

static int item_sort_shop(gconstpointer a, gconstpointer b, gpointer data)
{
    return item_sort(a, b, data, true);
}

/* ---------------------------------------------------------------------------
 * Scroll state
 *
 * Tracks all position bookkeeping for a scrollable list widget. Both
 * display_inventory (with category headers) and display_spell_select
 * (without headers) share these helpers.
 *
 * Fields
 * ------
 *   curr          1-based index of the selected item inside the visible
 *                 window (1 … max_item_vis).
 *   offset        number of list items above the visible window.
 *   maxvis        total visible lines: item rows + header rows.
 *   max_item_vis  visible item rows only (= maxvis − shown header rows).
 *
 * For lists without headers maxvis == max_item_vis at all times.
 * --------------------------------------------------------------------------- */

typedef struct {
    guint curr;
    guint offset;
    guint maxvis;        // lines in window: items + headers
    guint max_item_vis;  // lines in window: items only
    guint len;           // number of total elements in list
} list_scroll_state;

/* Count category-header rows that appear when the visible window starts at
 * item index 'from' and has room for 'capacity' combined lines.
 * Headers are only emitted at category boundaries inside the visible range;
 * we prime last_type with the item just above the window so that a category
 * that started above the scroll position does not produce a spurious header.
 *
 * When suppress_first is true the header that would appear on the very first
 * visible line is not counted. This models the special case where the whole
 * list's items fit but its headers do not. */
static guint count_headers_in_range(inventory **inv, int (*ifilter)(item *),
                                    guint from, guint capacity, bool suppress_first)
{
    if (inv == NULL)
        return 0;

    item_t last_type = IT_NONE;
    if (from > 0) {
        item *prev = inv_get_filtered(*inv, from - 1, ifilter);
        last_type = prev->type;
    }

    guint headers = 0;
    guint len = inv_length_filtered(*inv, ifilter);
    for (guint idx = from; idx < len && (idx - from) + headers < capacity; idx++)
    {
        item *it = inv_get_filtered(*inv, idx, ifilter);
        if (it->type != last_type) {
            last_type = it->type;
            /* Skip counting the header on the first visible line when
             * suppression is requested. */
            if (idx == from && suppress_first)
                continue;
            headers++;
        }
    }
    return headers;
}

/* Decide whether the first visible category header should be suppressed at a
 * given offset to fit all the items in the window.
 *
 * Suppression applies when the remaining items plus their headers overflow the
 * window, but dropping the single first header brings them within the window.
 */
static bool lss_suppress_at(inventory **inv, int (*ifilter)(item *),
                            guint offset, guint len, guint target)
{
    if (inv == NULL || len == 0 || offset >= len)
        return false;

    guint items_below = len - offset;

    /* True total header count for the tail. The capacity passed to
     * count_headers_in_range bounds *combined* lines (items + headers), so it
     * must be large enough to never truncate a header: there can be at most
     * one header per item, so items_below*2 is a safe bound. */
    guint full_hdrs = count_headers_in_range(inv, ifilter, offset,
                                             items_below * 2, false);

    /* Tail does not fit with all headers, but fits with one fewer. */
    return (items_below + full_hdrs > target)
        && (items_below + (full_hdrs > 0 ? full_hdrs - 1 : 0) <= target);
}

/* Convenience wrapper for the current scroll state. */
static bool lss_suppress_first_header(list_scroll_state *s, inventory **inv,
                                      int (*ifilter)(item *), guint target)
{
    return lss_suppress_at(inv, ifilter, s->offset, s->len, target);
}

/* Find the offset that shows the last item while filling the window as much
 * as possible.
 *
 * Returns 0 when the whole list fits from the top. */
static guint find_last_page_offset(list_scroll_state *s, inventory **inv,
                                   int (*ifilter)(item *))
{
    const guint max_height = LINES - 10;
    const guint target = max_height - 2;

    /* If the entire list fits within the window from the top, offset=0 */
    guint hdrs_at_zero = count_headers_in_range(inv, ifilter, 0, target, false);
    if (s->len + hdrs_at_zero <= target)
    {
        return 0;
    }

    /* Scan all offsets, tracking the one whose (possibly suppressed) tail
     * fills the window most without overflowing. */
    guint best_offset = s->len > 0 ? s->len - 1 : 0;
    guint best_lines  = 0;

    for (guint off = 0; off < s->len; off++)
    {
        guint items_below = s->len - off;
        bool  sup = lss_suppress_at(inv, ifilter, off, s->len, target);
        guint hdrs = count_headers_in_range(inv, ifilter, off, target, sup);
        guint lines_used = items_below + hdrs;

        if (lines_used <= target && lines_used > best_lines)
        {
            best_lines  = lines_used;
            best_offset = off;

            if (lines_used == target)
                break;
        }
    }

    return best_offset;
}

/* --- State initialisation --- */

/* Initialise scroll state for a list that fits entirely in the window. */
static void lss_init(list_scroll_state *s, guint len, guint window_lines)
{
    guint vis = min(len, window_lines);
    s->curr         = (len > 0) ? 1 : 0;
    s->offset       = 0;
    s->maxvis       = vis;
    s->max_item_vis = vis;
    s->len          = len;
}

/* Recompute the derived fields after the window height or scroll position
 * has changed. Call once per render loop iteration for inventory lists. */
static void lss_recalc(list_scroll_state *s, inventory **inv,
                       int (*ifilter)(item *), guint len, guint max_height)
{
    /* check for data size change */
    if (s->len > len && len > 0)
    {
        /* The number of entries is smaller than before. Keep the selection
         * on the same list position, so that after the removal of the
         * selected item the item following it becomes selected (or the new
         * last item, if the removed item was the last one). */
        guint sel = min(s->curr + s->offset - 1, len - 1);

        /* update len *before* calling find_last_page_offset, so that it
         * computes the offset for the new, smaller list. */
        s->len = len;

        /* Only scroll back when the window has been scrolled further down
         * than the last page of the smaller list needs, i.e. when it would
         * be left underfilled. Otherwise the scroll position stays as it
         * is, wherever in the list the item has been removed. */
        guint last_offset = find_last_page_offset(s, inv, ifilter);
        if (s->offset > last_offset)
            s->offset = last_offset;

        s->curr = sel - s->offset + 1;
    }

    s->len = len;

    const guint target = max_height - 2;
    guint vis_hdrs;

    for (;;)
    {
        /* Determine whether the first category header must be dropped so
         * that all items fit (only relevant at offset 0). */
        bool suppress_first = lss_suppress_first_header(s, inv, ifilter, target);

        vis_hdrs = count_headers_in_range(inv, ifilter,
            s->offset, max_height - 2, suppress_first);

        guint height = min((guint)max_height,len + vis_hdrs + 2);

        s->maxvis = min(len + vis_hdrs, height - 2);

        /* Invariant: maxvis must not exceed the number of lines actually
         * needed to display the items below the current offset plus their
         * headers. maxvis is derived from the *total* list size, but when
         * offset > 0 fewer items remain below it. Clamping maxvis (rather
         * than pulling offset back) keeps the final items reachable even in
         * heavily fragmented lists where the whole list never fits the
         * window at once. */
        guint items_below = len - s->offset;
        guint lines_needed = items_below + vis_hdrs;
        if (s->maxvis > lines_needed)
            s->maxvis = lines_needed;

        /* The selected item may have dropped out of the window, e.g. when
         * the removal of an item brought an additional category header into
         * view. Scroll down line by line until it is visible again instead
         * of moving the selection to a different item. */
        if (s->curr > 1 && s->curr > s->maxvis - vis_hdrs
                && s->offset + 1 < len)
        {
            s->offset++;
            s->curr--;
            continue;
        }

        break;
    }

    /* max_item_vis is updated after the render loop once shown_headers is
     * known; this pre-render value is used for navigation decisions. */
    s->max_item_vis = s->maxvis - vis_hdrs;

    if (s->curr > len)
        s->curr = len;

    if (s->curr > s->max_item_vis)
        s->curr = s->max_item_vis;
}

/* --- Navigation operations --- */

/* Move selection to the first item. */
static void lss_home(list_scroll_state *s)
{
    s->curr   = 1;
    s->offset = 0;
}

/* Move selection to the last item. */
static void lss_end(list_scroll_state *s,
                    inventory **inv, int (*ifilter)(item *))
{
    if (inv != NULL) {
        s->offset = find_last_page_offset(s, inv, ifilter);
    } else {
        s->offset = (s->len > s->max_item_vis) ? s->len - s->max_item_vis : 0;
    }

    s->curr = s->len - s->offset;
}

/* Move selection one item up. */
static void lss_up(list_scroll_state *s)
{
    if (s->curr > 1)
        s->curr--;
    else if (s->offset > 0)
        s->offset--;
}

/* Move selection one item down.
 * For inventory lists pass inv and ifilter so the function can detect
 * a newly visible category header and scroll one extra line to keep the
 * selected item inside the window.  Pass inv == NULL for header-free lists. */
static void lss_down(list_scroll_state *s, inventory **inv,
                     int (*ifilter)(item *), guint visible_category_headers)
{
    if (s->curr + s->offset >= s->len)
        /* already at last item */
        return;

    if (s->curr == s->max_item_vis) {
        s->offset++;

        /* If the newly scrolled-in item is the first of a new
         * category a header row will appear above it. */
        if (inv != NULL) {
            guint hdrs = count_headers_in_range(inv, ifilter, s->offset, s->maxvis, false);

            if (hdrs > visible_category_headers) {
                s->offset++;
                s->curr--;
            }
        }

        /* If we have just reached the bottom of the list, the incremental
         * offset++ may have advanced one step further than necessary,
         * leaving the window underfilled (the last item is visible, but a
         * line at the bottom stays blank because fewer headers are now in
         * view). Snap offset to the optimal last-page position so the window
         * is filled as much as possible while keeping the last item visible.
         * Compensate curr so the selection stays on the same item. */
        if (inv != NULL && s->curr + s->offset >= s->len) {
            guint old_offset = s->offset;
            s->offset = find_last_page_offset(s, inv, ifilter);
            s->curr  += old_offset - s->offset;
        }
    } else {
        s->curr++;

        /* curr may now exceed max_item_vis if a new category header became
         * visible since the last render (reducing max_item_vis by 1).
         * Transfer the excess to offset. */
        if (s->curr > s->max_item_vis) {
            s->offset += s->curr - s->max_item_vis;
            s->curr    = s->max_item_vis;
        }
    }
}

/* Scroll one page up. */
static void lss_page_up(list_scroll_state *s)
{
    if ((s->curr == s->max_item_vis) || s->offset == 0)
        s->curr = 1;
    else
        s->offset = (s->offset > s->max_item_vis)
                    ? (s->offset - s->max_item_vis) : 0;
}

/* Scroll one page down.
 * Pass inv == NULL for header-free lists. */
static void lss_page_down(list_scroll_state *s,
                          inventory **inv, int (*ifilter)(item *))
{
    if (s->curr == 1) {
        s->curr = s->max_item_vis;
        return;
    }

    int old_dist = s->max_item_vis - s->curr;
    s->offset += s->max_item_vis;

    if (inv != NULL) {
        guint hdrs = count_headers_in_range(inv, ifilter, s->offset, s->maxvis, false);
        s->curr = max(1, (int)s->maxvis - (int)hdrs - old_dist);
    } else {
        s->curr = s->max_item_vis;
    }

    if (s->offset + s->curr > s->len) {
        if (inv != NULL) {
            s->offset = find_last_page_offset(s, inv, ifilter);
        } else {
            s->offset = (s->len > s->max_item_vis) ? s->len - s->max_item_vis : 0;
        }

        s->curr = s->len - s->offset;
    } else {
        /* The new offset may lie beyond the start of the last page without
         * the selection running off the end of the list. This would leave
         * the bottom of the window empty, hence snap back to the last page
         * and keep the selection on the same item. */
        guint last_offset;

        if (inv != NULL) {
            last_offset = find_last_page_offset(s, inv, ifilter);
        } else {
            last_offset = (s->len > s->max_item_vis) ? s->len - s->max_item_vis : 0;
        }

        if (s->offset > last_offset) {
            s->curr  += s->offset - last_offset;
            s->offset = last_offset;
        }
    }
}

/* Jump to a specific absolute list index (0-based).
 * Adjusts offset so the target is visible, preferring it at the top of the
 * window; falls back to lss_end positioning when near the end of the list.
 * Pass inv == NULL for header-free lists. */
static void lss_scroll_to(list_scroll_state *s, inventory **inv,
                          int (*ifilter)(item *), guint target)
{
    if (target >= s->len)
        return;

    if (target >= s->offset && target < s->offset + s->max_item_vis) {
        /* already visible */
        s->curr = target - s->offset + 1;
    } else if (target < s->offset) {
        /* above window: scroll up */
        s->offset = target;
        s->curr   = 1;
    } else {
        /* below window: place target at the top */
        s->offset = target;
        s->curr   = 1;

        if (inv != NULL) {
            guint hdrs = count_headers_in_range(inv, ifilter,
                s->offset, s->maxvis, false);

            if (s->offset + (s->maxvis - hdrs) >= s->len) {
                guint new_offset = find_last_page_offset(s, inv, ifilter);

                if (new_offset <= target) {
                    s->offset = new_offset;
                    s->curr   = target - s->offset + 1;
                }
            }
        } else {
            guint last = (s->len > s->max_item_vis) ? s->len - s->max_item_vis : 0;

            if (s->offset >= last) {
                s->offset = last;
                s->curr   = target - s->offset + 1;
            }
        }
    }
}

/* Handle a keystroke for a scrollable list.
 *
 * Processes all generic navigation keys (HOME, END, UP, DOWN, PAGE_UP,
 * PAGE_DOWN) and updates the given list_scroll_state accordingly.
 *
 * The inv/ifilter parameters are only relevant for inventory lists that have
 * category headers; pass NULL for both when used with header-free lists such
 * as the spell selector.
 *
 * The visible_category_headers parameter must reflect the number of header
 * lines currently rendered in the window (used by lss_down to detect a newly
 * appearing header at the bottom edge of the window). Pass 0 for header-free
 * lists.
 *
 * Returns true if the key was a navigation key and was handled, false if the
 * caller should continue processing the key itself. */
/* Check whether a message catalog is loaded: gettext("") returns the
   catalog header when a translation is active, and the empty string for
   the untranslated original. */
static bool translation_active(void)
{
    static int active = -1;

    if (active == -1)
        active = (gettext("")[0] != '\0');

    return active;
}

static bool list_handle_scroll_key(list_scroll_state *s, int key,
                                   inventory **inv, int (*ifilter)(item *),
                                   guint visible_category_headers)
{
    /* The vi-style letter aliases are only available in the English
       original: translated dialogues derive their action hotkeys from
       the translated labels and may legitimately assign these letters
       (e.g. the German shop's "(k)aufen"), which the aliases would
       otherwise shadow. */
    if ((key == 'j' || key == 'k') && translation_active())
        return false;

    switch (key)
    {
    case '7':
    case KEY_HOME:
    case KEY_A1:
        lss_home(s);
        return true;

    case '9':
    case KEY_PPAGE:
    case KEY_A3:
    case 21: /* ^U */
        lss_page_up(s);
        return true;

    case 'k':
    case '8':
    case KEY_UP:
#ifdef KEY_A2
    case KEY_A2:
#endif
        lss_up(s);
        return true;

    case 'j':
    case '2':
    case KEY_DOWN:
#ifdef KEY_C2
    case KEY_C2:
#endif
        lss_down(s, inv, ifilter, visible_category_headers);
        return true;

    case '3':
    case KEY_NPAGE:
    case KEY_C3:
    case 4: /* ^D */
        lss_page_down(s, inv, ifilter);
        return true;

    case '1':
    case KEY_END:
    case KEY_C1:
        lss_end(s, inv, ifilter);
        return true;

    default:
        return false;
    }
}

/* Number of visible columns a caption segment occupies, i.e. its
   length in characters with the `tag` colour markup removed. Mirrors
   how mvwcprintw() renders the string. */
static guint caption_visible_len(const char *s)
{
    guint len = 0;

    for (const char *p = s; *p != '\0'; )
    {
        if (*p == '`')
        {
            /* skip over the colour tag up to its terminator */
            const char *tend = strchr(p + 1, '`');
            if (tend == NULL)
                break;
            p = tend + 1;
            continue;
        }

        len++;
        p = g_utf8_next_char(p);
    }

    return len;
}

/* The hotkey of a caption segment: the character the translator marked
   up with `KEY`...`end`, so the accelerator is the letter highlighted
   in the (translated) verb. Returns 0 when the segment carries no such
   markup. */
static int caption_hotkey(const char *s)
{
    const char *k = strstr(s, "`KEY`");

    /* strlen("`KEY`") == 5; the marked character - a full, possibly
       multi-byte UTF-8 code point - follows the tag. Return it as a
       Unicode code point so non-ASCII hotkeys (e.g. "ö") work. */
    return k ? (int)g_utf8_get_char(k + 5) : 0;
}

item *display_inventory(const char *title, player *p, inventory **inv,
                        GPtrArray *callbacks, bool show_price,
                        bool show_weight, bool show_account,
                        int (*ifilter)(item *))
{
    /* the inventory window */
    display_window *iwin = NULL;
    /* the item description pop-up */
    display_window *ipop = NULL;

    /* the dialogue width and starting position */
    const guint width = min(COLS - 4, DISPLAY_WINDOW_MAX_WIDTH);
    const int startx = (COLS - width) / 2;

    guint len_curr;
    bool redraw = false;

    /* the window title used for shops */
    char *stitle = NULL;

    int key;

    /* string array used to assemble the window caption
       from the callback descriptions */
    char **captions;

    /* scroll position state */
    list_scroll_state s = { .curr = 1, .offset = 0, .maxvis = 0, .max_item_vis = 0 };

    item *it;

    /* curses attributes */
    attr_t attrs;

    g_assert(p != NULL && inv != NULL);

    /* sort inventory by item type */
    if (show_price)
        inv_sort(*inv, (GCompareDataFunc)item_sort_shop, (gpointer)p);
    else
        inv_sort(*inv, (GCompareDataFunc)item_sort_normal, (gpointer)p);

    /* store inventory length */
    guint len_orig = len_curr = inv_length_filtered(*inv, ifilter);

    /* main loop */
    bool keep_running = true;
    int autoscroll = 0; /* scroll-arrow auto-repeat state */

    /* maps each visible window row to the selection ordinal (the s.curr
       value) of the item drawn there, or 0 for header and empty rows;
       filled while drawing and used to select an item by mouse click */
    guint *row_curr = g_new0(guint, LINES + 1);

    /* window column and visible width of each callback's caption
       segment, so an action can be triggered by clicking its hotkey;
       indices match the callbacks array (0 column = inactive) */
    guint *cap_col = callbacks ? g_new0(guint, callbacks->len) : NULL;
    guint *cap_len = callbacks ? g_new0(guint, callbacks->len) : NULL;

    /* Derive each action's hotkey from the `KEY` markup of its (possibly
       translated) description, so the key that triggers an action is
       always the letter highlighted in the shown verb, in any language.
       Falls back to the caller-provided key when a segment is unmarked. */
    for (guint i = 0; callbacks != NULL && i < callbacks->len; i++)
    {
        display_inv_callback *cb = g_ptr_array_index(callbacks, i);
        const int k = caption_hotkey(cb->description);

        if (k != 0)
            cb->key = k;
    }

    do
    {
        /* Recompute window geometry and scroll state derived fields. */
        const guint max_height = LINES - 10;
        lss_recalc(&s, inv, ifilter, len_curr, max_height);

        guint height = min((guint)max_height,len_curr + (s.maxvis - s.max_item_vis) + 2);

        /* rebuild screen if needed */
        if (iwin != NULL && redraw)
        {
            display_window_destroy(iwin);
            iwin = NULL;

            display_paint_screen(p);
            redraw = false;

            if (len_curr > len_orig)
            {
                /* inventory has grown - sort inventory again */
                if (show_price)
                    inv_sort(*inv, (GCompareDataFunc)item_sort_shop, (gpointer)p);
                else
                    inv_sort(*inv, (GCompareDataFunc)item_sort_normal, (gpointer)p);
            }

            len_orig = len_curr;
        }

        if (!iwin)
        {
            iwin = display_window_new(startx, 2, width, height, title);
            if (callbacks != NULL)
            {
                iwin->destructor = (void (*)(void *))display_inv_callbacks_clean;
                iwin->destructor_data = callbacks;
            }
        }

        /*** draw all items ***/
        /* Seed last_type with the item just above the visible window so that
         * a category header is only rendered when the category boundary truly
         * falls inside the visible range. */
        item_t last_type = IT_NONE;
        if (s.offset > 0)
        {
            item *prev_it = inv_get_filtered(*inv, s.offset - 1, ifilter);
            last_type = prev_it->type;
        }

        /* count how many headlines we did show so far */
        guint shown_headers = 0;

        /* Mirror lss_recalc: when all items fit but their headers do not, the
         * first category header is suppressed at offset 0 so every item stays
         * visible. This must match count_headers_in_range exactly, otherwise
         * shown_headers would diverge from the pre-computed vis_hdrs and the
         * item_no arithmetic would run off the end of the list. */
        bool suppress_first = lss_suppress_first_header(&s, inv, ifilter,
                                                        max_height - 2);

        /* discard the previous frame's row mapping before redrawing */
        memset(row_curr, 0, sizeof(guint) * (LINES + 1));

        for (guint line = 1; line <= s.maxvis; line++)
        {
            guint item_no = (line - 1) + s.offset - shown_headers;

            /* Guard against out-of-bounds access: log the full state so the
             * faulty transition can be reconstructed, then stop drawing
             * rather than crashing. */
            if (item_no >= len_curr)
            {
                break;
            }

            it = inv_get_filtered(*inv, item_no, ifilter);

            /* Check if we need to display a category header */
            if (it->type != last_type)
            {
                last_type = it->type;

                /* Suppress the very first header when required, so all items
                 * fit. The item itself is still drawn on this line below. */
                if (line == 1 && suppress_first)
                {
                    /* fall through to draw the item, no header, no
                     * shown_headers increment */
                }
                else
                {
                    /* Display category header */
                    const char *category_name = item_name_pl(it->type);
                    /* Capitalize the first letter for display */
                    gchar *capitalized = str_capitalize(g_strdup(category_name));

                    mvwhline(iwin->window, line, 1, ACS_HLINE | CP_UI_BORDER, width - 2);
                    mvwaprintw(iwin->window, line, 4, CP_UI_BRIGHT_FG | A_BOLD,
                        " %s ", capitalized);
                    g_free(capitalized);

                    shown_headers++;

                    continue;
                }
            }

            /* remember which item this row shows, for mouse selection */
            row_curr[line] = line - shown_headers;

            bool item_equipped = false;

            if (!show_price)
            {
                /* shop items are definitely not equipped */
                item_equipped = player_item_is_equipped(p, it);
            }

            /* currently selected */
            if (s.curr == line - shown_headers)
            {
                if (item_equipped)
                    attrs = CP_UI_HL_REVERSE;
                else
                    attrs = CP_UI_FG_REVERSE;
            }
            else if (item_equipped)
                attrs = CP_UI_BRIGHT_FG;
            else
                attrs = CP_UI_FG;

            if (show_price)
            {
                /* inside shop */
                gchar *item_desc = item_describe_gc(it, true, false, false, GC_NOM);
                mvwaprintw(iwin->window, line, 1, attrs, _(" %-*s %5d gold "),
                          utf8_pad(item_desc, width - 15), item_desc,
                          item_price(it));

                g_free(item_desc);
            }
            else
            {
                gchar *item_desc = item_describe_gc(it, player_item_known(p, it),
                        false, false, GC_NOM);
                mvwaprintw(iwin->window, line, 1, attrs, " %-*s %c ",
                          utf8_pad(item_desc, width - 6), item_desc,
                          player_item_is_equipped(p, it) ? '*' : ' ');

                g_free(item_desc);
            }
        }

        /* update max_item_vis now that shown_headers is known exactly */
        s.max_item_vis = s.maxvis - shown_headers;

        /* keep the visible_category_headers value for lss_down */
        const guint visible_category_headers = shown_headers;

        /* prepare the window title */
        if (show_account)
        {
            /* show the balance of the bank account */
            stitle = g_strdup_printf(_("%s - %d gold on bank account"),
                                     title, p->bank_account);

            display_window_update_title(iwin, stitle);
            g_free(stitle);
        }
        else if (show_weight)
        {
            /* show the weight of the inventory */
            stitle = g_strdup_printf(_("%s - %s of %s carried"),
                                     title, player_inv_weight(p),
                                     player_can_carry(p));

            display_window_update_title(iwin, stitle);
            g_free(stitle);
        }

        /* get the currently selected item */
        it = inv_get_filtered(*inv, s.curr + s.offset - 1, ifilter);

        /* prepare the string array which will hold all the captions */
        captions = strv_new();

        /* The caption is drawn at window column 4 (see
           display_window_update_caption); track the running column so
           each segment's span can be hit-tested by mouse. */
        guint cap_x = 4;
        guint help_col = 0, help_len = 0;

        /* assemble window caption (if callbacks have been defined) */
        for (guint cb_nr = 0; callbacks != NULL && cb_nr < callbacks->len; cb_nr++)
        {
            display_inv_callback *cb = g_ptr_array_index(callbacks, cb_nr);

            /* check if callback is appropriate for this item */
            /* if no check function is set, always display item */
            if ((cb->checkfun == NULL) || cb->checkfun(p, cb->inv, it))
            {
                cb->active = true;

                /* record the segment's column span for mouse clicks */
                cap_len[cb_nr] = caption_visible_len(cb->description);
                cap_col[cb_nr] = cap_x;
                cap_x += cap_len[cb_nr] + 1; /* + the joining space */

                strv_append(&captions, cb->description);
            }
            else
            {
                /* it isn't */
                cb->active = false;
                cap_col[cb_nr] = 0;
            }
        }

        /* refresh the item description pop-up */
        if (ipop != NULL)
            display_window_destroy(ipop);

        ipop = display_item_details(iwin->x1, iwin->y1 + iwin->height,
                                    iwin->width, it, p, show_price);

        if (g_strv_length(captions) > 0)
        {
            /* append "(?) help" to trigger the help pop-up */
            const char *help = _("(`KEY`?`end`) help");

            /* record its span, too, so it can be clicked */
            help_col = cap_x;
            help_len = caption_visible_len(help);

            strv_append(&captions, help);

            /* update the window's caption with the assembled array of captions */
            display_window_update_caption(iwin, g_strjoinv(" ", captions));
        }
        else
        {
            /* reset the window caption */
            display_window_update_caption(iwin, NULL);
        }

        /* free the array of caption strings */
        g_strfreev(captions);

        display_window_scrollbar(iwin, s.offset, s.maxvis, len_curr);

        wrefresh(iwin->window);

        switch (key = display_scroll_getch(iwin, &autoscroll))
        {
        case KEY_ESC:
            keep_running = false;
            break;

        case '?':
            display_inventory_help(callbacks);
            break;

        case KEY_LF:
        case KEY_CR:
#ifdef PADENTER
        case PADENTER:
#endif
        case KEY_ENTER:
            if (callbacks == NULL)
            {
                /* if no callbacks have been defined, enter selects item */
                keep_running = false;
            }
            break;

        case KEY_MOUSE:
            /* A left click on an item row selects it; clicking the item
               that is already selected returns it, exactly like pressing
               Enter does in a single-selection dialog. */
            if (display_mouse_event.bstate & (BUTTON1_PRESSED | BUTTON1_CLICKED))
            {
                const int row = display_mouse_event.y - (int)iwin->y1;
                const int col = display_mouse_event.x - (int)iwin->x1;

                if (row >= 1 && row <= (int)s.maxvis
                        && col >= 1 && col < (int)iwin->width - 1
                        && row_curr[row] > 0)
                {
                    if (callbacks == NULL && s.curr == row_curr[row])
                    {
                        /* already selected: return it like Enter */
                        keep_running = false;
                        break;
                    }

                    /* move the selection to the clicked item */
                    s.curr = row_curr[row];
                    break;
                }

                /* A click on an action hotkey in the caption row (the
                   bottom border) triggers that action, exactly like
                   pressing the corresponding key. */
                if (row == (int)iwin->height - 1)
                {
                    /* the "(?) help" segment */
                    if (help_len > 0 && col >= (int)help_col
                            && col < (int)(help_col + help_len))
                    {
                        display_inventory_help(callbacks);
                        break;
                    }

                    bool triggered = false;
                    for (guint i = 0; callbacks != NULL && i < callbacks->len; i++)
                    {
                        display_inv_callback *cb = g_ptr_array_index(callbacks, i);

                        if (!cb->active || cap_col[i] == 0
                                || col < (int)cap_col[i]
                                || col >= (int)(cap_col[i] + cap_len[i]))
                            continue;

                        item *sel_it = inv_get_filtered(*inv,
                                s.curr + s.offset - 1, ifilter);
                        cb->function(p, cb->inv, sel_it);
                        redraw = true;
                        triggered = true;
                        break;
                    }

                    if (triggered)
                        break;
                }
            }

            /* not on an item row or action: let the window handle the
               event, so a click on the title bar still drags the window */
            display_window_move(iwin, key);
            break;

        default:
            /* handle window movement (including dragging by mouse) */
            if (display_window_move(iwin, key))
                break;

            if (list_handle_scroll_key(&s, key, inv, ifilter, visible_category_headers))
                break;

            /* Check if the key matches an item type glyph
             * and jump to the first item of that type. */
            for (item_t type = IT_NONE + 1; type < IT_MAX; type++)
            {
                if (item_data[type].glyph != key)
                    continue;

                /* Find the first item of this type. */
                guint target = len_curr; /* sentinel: not found */
                for (guint idx = 0; idx < len_curr; idx++)
                {
                    item *candidate = inv_get_filtered(*inv, idx, ifilter);
                    if (candidate->type == type) {
                        target = idx;
                        break;
                    }
                }

                if (target == len_curr)
                    /* type not present */
                    break;

                lss_scroll_to(&s, inv, ifilter, target);
                break;
            }

            /* check callback function keys (if defined) */
            for (guint cb_nr = 0; callbacks != NULL && cb_nr < callbacks->len; cb_nr++)
            {
                display_inv_callback *cb = g_ptr_array_index(callbacks, cb_nr);

                if ((cb->key == key) && cb->active)
                {
                    guint sel_idx = s.curr + s.offset - 1;
                    item *sel_it = inv_get_filtered(*inv, sel_idx, ifilter);

                    /* trigger callback */
                    cb->function(p, cb->inv, sel_it);

                    redraw = true;

                    /* don't check other callback functions */
                    break;
                }
            }
        };

        len_curr = inv_length_filtered(*inv, ifilter);
    }
    while (keep_running && (len_curr > 0)); /* ESC pressed or empty inventory*/

    g_free(row_curr);
    g_free(cap_col);
    g_free(cap_len);

    display_window_destroy(ipop);
    display_window_destroy(iwin);

    if ((callbacks == NULL) && (key != KEY_ESC))
    {
        /* return selected item if no callbacks have been provided */
        return inv_get_filtered(*inv, s.offset + s.curr - 1, ifilter);
    }
    else
    {
        return NULL;
    }
}

void display_inv_callbacks_clean(GPtrArray *callbacks)
{
    if (!callbacks) return;

    while (callbacks->len > 0)
    {
        g_free(g_ptr_array_remove_index_fast(callbacks, callbacks->len - 1));
    }

    g_ptr_array_free(callbacks, true);
}

void display_config_autopickup(bool settings[IT_MAX])
{
    int RUN = true;
    attr_t attrs; /* curses attributes */

    /* left column: types 1-6 (IT_AMULET..IT_GEM); right column:
       types 7-11 (IT_GOLD..IT_WEAPON) */
    const item_t left_types[]  = { IT_AMULET, IT_AMMO, IT_ARMOUR, IT_BOOK, IT_CONTAINER, IT_GEM };
    const item_t right_types[] = { IT_GOLD, IT_POTION, IT_RING, IT_SCROLL, IT_WEAPON };
    const guint left_count = G_N_ELEMENTS(left_types);
    const guint right_count = G_N_ELEMENTS(right_types);

    /* determine the label column width from the longest translated
       category label, so the layout fits any language */
    glong label_width = 0;
    for (guint i = 0; i < left_count; i++)
        label_width = MAX(label_width,
                g_utf8_strlen(item_name_pl(left_types[i]), -1));
    for (guint i = 0; i < right_count; i++)
        label_width = MAX(label_width,
                g_utf8_strlen(item_name_pl(right_types[i]), -1));

    /* column geometry, in window-relative coordinates */
    const int left_glyph_col = 4;
    const int left_label_col = left_glyph_col + 2;
    const int column_gap = 3;
    const int right_glyph_col = left_label_col + (int)label_width + column_gap;
    const int right_label_col = right_glyph_col + 2;
    const int columns_width = right_label_col + (int)label_width + 2;

    /* the title and the introductory message may also require more
       width than the columns do */
    const char *title = _("Configure auto pick-up");
    int width = MAX(columns_width, (int)g_utf8_strlen(title, -1) + 10);
    width = MIN(width, min(COLS - 4, DISPLAY_WINDOW_MAX_WIDTH));

    GPtrArray *intro_lines = text_wrap(
            _("Item types which will be picked up automatically are "
              "shown inverted."), width - 4, 0);

    /* wrap the (possibly long, translated) hint to the window width */
    GPtrArray *toggle_lines = text_wrap(
            _("Type or click a symbol to toggle."), width - 4, 0);

    const int msg_row = (int)intro_lines->len + 1;
    const int item_row = msg_row + 1;
    const int toggle_row = item_row + 6 + 1;
    const int height = toggle_row + (int)toggle_lines->len + 1;

    const int starty = (LINES - height) / 2;
    const int startx = (min(MAP_MAX_X, COLS) - width) / 2;

    display_window *cwin = display_window_new(startx, starty, width, height, title);

    for (guint i = 0; i < intro_lines->len; i++)
    {
        mvwaprintw(cwin->window, 1 + (int)i, 2, CP_UI_FG, "%s",
                (char *)g_ptr_array_index(intro_lines, i));
    }
    text_destroy(intro_lines);

    for (guint i = 0; i < left_count; i++)
    {
        mvwaprintw(cwin->window, item_row + (int)i, left_label_col, CP_UI_FG, "%s",
                item_name_pl(left_types[i]));
    }
    for (guint i = 0; i < right_count; i++)
    {
        mvwaprintw(cwin->window, item_row + (int)i, right_label_col, CP_UI_FG, "%s",
                item_name_pl(right_types[i]));
    }

    for (guint i = 0; i < toggle_lines->len; i++)
    {
        const char *tl = g_ptr_array_index(toggle_lines, i);
        int tcol = MAX(2, (width - (int)g_utf8_strlen(tl, -1)) / 2);
        mvwaprintw(cwin->window, toggle_row + (int)i, tcol, CP_UI_FG, "%s", tl);
    }
    text_destroy(toggle_lines);

    do
    {
        int key; /* keyboard input */

        for (item_t it = 1; it < IT_MAX; it++)
        {
            if (settings[it])
                attrs = CP_UI_FG_REVERSE;
            else
                attrs = CP_UI_FG;

            /* x / y position of the glyph depends on the item type number */
            int xpos = it < 7 ? left_glyph_col : right_glyph_col;
            int ypos = item_row + (it < 7 ? (int)it - 1 : (int)it - 7);
            mvwaprintw(cwin->window, ypos, xpos, attrs, "%c", item_glyph(it));
        }

        wrefresh(cwin->window);

        switch (key = display_getch(cwin->window))
        {
        case KEY_LF:
        case KEY_CR:
#ifdef PADENTER
        case PADENTER:
#endif
        case KEY_ENTER:
        case KEY_ESC:
        case KEY_SPC:
            RUN = false;
            break;

        case KEY_MOUSE:
            /* a left click on an item's row - glyph or label - toggles it */
            if (display_mouse_event.bstate & (BUTTON1_PRESSED | BUTTON1_CLICKED))
            {
                const int row = display_mouse_event.y - (int)cwin->y1;
                const int col = display_mouse_event.x - (int)cwin->x1;
                bool toggled = false;

                for (item_t it = 1; it < IT_MAX; it++)
                {
                    const bool left = (it < 7);
                    const int r = item_row + (left ? (int)it - 1 : (int)it - 7);
                    const int gcol = left ? left_glyph_col : right_glyph_col;
                    const int lend = (left ? left_label_col : right_label_col)
                            + (int)label_width;

                    if (row == r && col >= gcol && col < lend)
                    {
                        settings[it] = !settings[it];
                        toggled = true;
                        break;
                    }
                }

                if (toggled)
                    break;
            }

            /* not on an item: let the window handle dragging */
            display_window_move(cwin, key);
            break;

        default:
            if (!display_window_move(cwin, key))
            {
                for (item_t it = 1; it < IT_MAX; it++)
                {
                    if (item_glyph(it) == key)
                    {
                        settings[it] = !settings[it];
                        break;
                    }
                }
            }
        }
    }
    while (RUN);

    display_window_destroy(cwin);
}

/*
 * Generic selection list without category headers
 *
 * display_list_select() shows the entries of a pointer array in a
 * scrollable window and returns the entry chosen by the player. It provides
 * keyboard and mouse navigation, the scroll bar, window dragging and,
 * optionally, a description pop-up below the list and type-ahead selection.
 * Everything specific to the kind of entry on offer is supplied by the
 * caller through a display_list_ops structure.
 */

typedef struct {
    /* Returns the newly allocated text of the list row for an entry. The
       text is padded to the inner width of the window. Mandatory. */
    gchar *(*row)(gpointer entry);

    /* Title and newly allocated body of the description pop-up shown below
       the list for the highlighted entry. Set desc to NULL to show no
       pop-up; desc_title may be NULL for an untitled pop-up. */
    const char *(*desc_title)(gpointer entry);
    gchar *(*desc)(gpointer entry);

    /* Returns the string type-ahead keys are matched against as a prefix
       (lower case letters only). Set to NULL to disable type-ahead. */
    const char *(*code)(gpointer entry);

    /* Called when an entry is activated. "immediate" is true when the
       preselected first entry is activated by the very first input, i.e.
       possibly by accident. Returning false closes the list without a
       selection. Set to NULL to accept every activation. */
    bool (*confirm)(gpointer entry, bool immediate);
} display_list_ops;

/* Let the player choose one of the entries.
 *
 *   title     window title
 *   entries   the entries on offer; the array is not modified
 *   width     outer width of the list window
 *   code_len  maximum number of type-ahead keys (0 when ops->code is NULL)
 *   ops       entry specific callbacks, see above
 *
 * Returns the selected entry, or NULL if the list is empty or the player
 * left the list without choosing. */
static gpointer display_list_select(const char *title, GPtrArray *entries,
                                    guint width, guint code_len,
                                    const display_list_ops *ops)
{
    display_window *ipop = NULL;
    int key; /* keyboard input */
    int RUN = true;
    int autoscroll = 0; /* scroll-arrow auto-repeat state */

    /* currently highlighted entry; return value */
    gpointer entry;

    g_assert(entries != NULL && ops != NULL && ops->row != NULL);

    /* nothing to offer */
    if (entries->len == 0)
        return NULL;

    /* type-ahead is only available if the entries provide a code */
    if (ops->code == NULL)
        code_len = 0;

    /* buffer for type-ahead keys */
    char *code_buf = g_malloc0(code_len + 1);

    /* set height according to entry count */
    guint height = min((LINES - 7), (entries->len + 2));

    guint starty = (LINES - 3 - height) / 2;
    guint startx = (min(MAP_MAX_X, COLS) - width) / 2;

    display_window *lwin = display_window_new(startx, starty, width, height, title);

    /* scroll state: no headers in this kind of list */
    list_scroll_state s;
    lss_init(&s, entries->len, height - 2);

    int prev_key = 0;
    do
    {
        /* display entries */
        for (guint pos = 1; pos <= s.maxvis; pos++)
        {
            entry = g_ptr_array_index(entries, pos + s.offset - 1);

            gchar *row = ops->row(entry);
            mvwaprintw(lwin->window, pos, 1,
                      (s.curr == pos) ? CP_UI_FG_REVERSE : CP_UI_FG,
                      "%-*s", utf8_pad(row, width - 2), row);
            g_free(row);
        }

        /* display up / down markers */
        display_window_scrollbar(lwin, s.offset, s.maxvis, entries->len);

        /* construct the window caption: display type ahead keys */
        gchar *caption = g_strdup_printf("%s%s%s",
                (strlen(code_buf) ? "[" : ""),
                code_buf,
                (strlen(code_buf) ? "]" : ""));

        display_window_update_caption(lwin, caption);

        /* store currently highlighted entry */
        entry = g_ptr_array_index(entries, s.curr + s.offset - 1);

        /* refresh the description pop-up */
        if (ops->desc != NULL)
        {
            if (ipop != NULL)
                display_window_destroy(ipop);

            gchar *desc = ops->desc(entry);
            ipop = display_popup(lwin->x1, lwin->y1 + lwin->height, width,
                    ops->desc_title ? ops->desc_title(entry) : NULL, desc, 0);
            g_free(desc);
        }

        switch (key = display_scroll_getch(lwin, &autoscroll))
        {
        case KEY_ESC:
            RUN = false;
            entry = NULL;
            break;

        case KEY_LF:
        case KEY_CR:
#ifdef PADENTER
        case PADENTER:
#endif
        case KEY_ENTER:
        case KEY_SPC:
activate_entry:
            /* give the caller the chance to veto the selection, e.g. when
               the preselected entry was confirmed by the first key press */
            if (ops->confirm != NULL
                    && !ops->confirm(entry, s.curr == 1 && prev_key == 0))
                entry = NULL;

            RUN = false;
            break;

        case KEY_BS:
        case KEY_BACKSPACE:
            if (strlen(code_buf))
            {
                code_buf[strlen(code_buf) - 1] = '\0';
            }
            else
            {
                if (!beep())
                    flash();
            }
            break;

        case KEY_MOUSE:
            /* A left click on a row focuses it; clicking the entry that
               is already focused activates it exactly as pressing Enter
               does. Rows are drawn at window rows 1 .. maxvis. */
            if (display_mouse_event.bstate & (BUTTON1_PRESSED | BUTTON1_CLICKED))
            {
                const int row = display_mouse_event.y - (int)lwin->y1;
                const int col = display_mouse_event.x - (int)lwin->x1;

                if (row >= 1 && row <= (int)s.maxvis
                        && col >= 1 && col < (int)lwin->width - 1
                        && (guint)(row + s.offset - 1) < entries->len)
                {
                    if (s.curr == (guint)row)
                        /* already focused: activate it like Enter */
                        goto activate_entry;

                    /* focus the clicked entry */
                    s.curr = (guint)row;
                    code_buf[0] = '\0';
                    break;
                }
            }

            /* not on a row: let the window handle the event, so a click
               on the title bar still drags the window */
            display_window_move(lwin, key);
            break;

        default:
            /* check if the key is used for window placement */
            if (display_window_move(lwin, key))
                break;

            /* 'k' and 'j' redirect to mnemonics when a code is being typed */
            if ((key == 'k' || key == 'j') && strlen(code_buf) > 0)
                goto mnemonics;

            if (list_handle_scroll_key(&s, key, NULL, NULL, 0))
            {
                code_buf[0] = '\0';
                break;
            }

mnemonics:
            /* add key to the type-ahead buffer */
            if (code_len > 0 && (key >= 'a') && (key <= 'z'))
            {
                if (strlen(code_buf) < code_len)
                {
                    code_buf[strlen(code_buf)] = key;

                    /* search for match */
                    for (guint pos = 1; pos <= entries->len; pos++)
                    {
                        entry = g_ptr_array_index(entries, pos - 1);

                        if (g_str_has_prefix(ops->code(entry), code_buf)) {
                            /* match found: jump to the entry */
                            lss_scroll_to(&s, NULL, NULL, pos - 1);
                            break;
                        }
                    }

                    /* if no match has been found remove key from buffer */
                    entry = g_ptr_array_index(entries, s.curr + s.offset - 1);
                    if (!g_str_has_prefix(ops->code(entry), code_buf))
                    {
                        code_buf[strlen(code_buf) - 1] = '\0';

                        if (!beep())
                            flash();
                    }
                }
                else
                {
                    if (!beep())
                        flash();
                }
            }

            break;
        }
        prev_key = key;
    }
    while (RUN);

    g_free(code_buf);

    display_window_destroy(lwin);
    if (ipop != NULL)
        display_window_destroy(ipop);

    return entry;
}

/* display_list_select() callbacks for the spell list */

static gchar *spell_list_row(gpointer entry)
{
    spell *sp = entry;
    const char *sp_name = spell_name(sp);

    return g_strdup_printf(" %3s - %-*s (Level %d) %2d ",
                           spell_code(sp),
                           utf8_pad(sp_name, 23), sp_name,
                           spell_level(sp),
                           sp->knowledge);
}

static const char *spell_list_desc_title(gpointer entry)
{
    return spell_name((spell *)entry);
}

static gchar *spell_list_desc(gpointer entry)
{
    return spell_desc_by_id(((spell *)entry)->id);
}

static const char *spell_list_code(gpointer entry)
{
    return spell_code((spell *)entry);
}

static bool spell_list_confirm(gpointer entry, bool immediate)
{
    spell *sp = entry;

    // It is much too easy to accidentally cast alter reality,
    // simply by pressing m + Enter. If the first key press in
    // the menu confirms this auto selected first spell, prompt.
    if (immediate && sp->id == SP_ALT)
    {
        char prompt[60];
        g_snprintf(prompt, 60, _("Really cast %s?"), spell_name(sp));
        return display_get_yesno(prompt, NULL, NULL, NULL);
    }

    return true;
}

spell *display_spell_select(const char *title, player *p, spell_t type,
                            int (*filter)(spell *))
{
    static const display_list_ops spell_list_ops = {
        .row        = spell_list_row,
        .desc_title = spell_list_desc_title,
        .desc       = spell_list_desc,
        .code       = spell_list_code,
        .confirm    = spell_list_confirm,
    };

    g_assert(p != NULL);

    /* sort spell list  */
    g_ptr_array_sort(p->known_spells, &spell_sort);

    /* Build the list of spells to offer, optionally filtered by spell
       type. The array holds borrowed pointers into p->known_spells and
       is freed (without freeing the spells) before returning. Not
       named "spells" to avoid shadowing the global spell data table
       used by the spell_type() macro. */
    GPtrArray *slist = g_ptr_array_new();
    for (guint i = 0; i < p->known_spells->len; i++)
    {
        spell *s = g_ptr_array_index(p->known_spells, i);
        if ((type == SC_MAX || spell_type(s) == type) && (!filter || filter(s)))
            g_ptr_array_add(slist, s);
    }

    /* returns NULL if there is nothing to offer for the requested type;
       the spell codes used for type-ahead are three letters long */
    spell *sp = display_list_select(title, slist, 46, 3, &spell_list_ops);

    /* slist has no element free func, so freeing the container
       (TRUE) does not touch the borrowed spell pointers */
    g_ptr_array_free(slist, true);

    return sp;
}

/* display_list_select() entries and callbacks for the monster list */

/* maximum number of type-ahead keys in the monster list */
#define MONSTER_LIST_CODE_LEN 12

typedef struct {
    monster_t type;
    /* the letters of the monster's name in lower case: type-ahead code */
    char code[MONSTER_LIST_CODE_LEN + 1];
} monster_list_entry;

static gchar *monster_list_row(gpointer entry)
{
    const monster_t type = ((monster_list_entry *)entry)->type;
    const char *name = monster_type_name(type);

    return g_strdup_printf(" %c  %-*s (Level %2d) ",
                           monster_type_glyph(type),
                           utf8_pad(name, 28), name,
                           monster_type_level(type));
}

static const char *monster_list_code(gpointer entry)
{
    return ((monster_list_entry *)entry)->code;
}

monster_t display_monster_select(const char *title)
{
    static const display_list_ops monster_list_ops = {
        .row  = monster_list_row,
        .code = monster_list_code,
    };

    /* Offer all monster types that can be created, in the order of the
       monster table, i.e. sorted by the depth they appear at. */
    GPtrArray *mlist = g_ptr_array_new_with_free_func(g_free);
    for (monster_t type = 0; type < MT_MAX; type++)
    {
        /* genocided monsters can not be created */
        if (monster_is_genocided(type))
            continue;

        monster_list_entry *entry = g_new0(monster_list_entry, 1);
        entry->type = type;

        /* The type-ahead code consists of the plain letters of the name,
           so that "giantant" finds the giant ant. */
        guint len = 0;
        for (const char *c = monster_type_name(type);
                *c != '\0' && len < MONSTER_LIST_CODE_LEN; c++)
        {
            if (g_ascii_isalpha(*c))
                entry->code[len++] = g_ascii_tolower(*c);
        }

        g_ptr_array_add(mlist, entry);
    }

    monster_list_entry *chosen = display_list_select(title, mlist, 46,
            MONSTER_LIST_CODE_LEN, &monster_list_ops);

    const monster_t type = chosen ? chosen->type : MT_MAX;

    g_ptr_array_free(mlist, true);

    return type;
}

int display_get_count(const char *caption, int value)
{
    /* toggle insert / overwrite mode; start with overwrite */
    int insert_mode = false;

    /* user input */
    int key;

    /* cursor position */
    int ipos = 0;

    /* input as char */
    char ivalue[8] = { 0 };

    /* continue editing the number */
    int cont = true;

    /* 8: input field width; 5: 3 spaces between border, caption + input field, 2 border */
    int basewidth = 8 + 5;

    /* choose a sane dialogue width */
    int width = min(basewidth + g_utf8_strlen(caption, -1), COLS - 4);

    GPtrArray *text = text_wrap(caption, width - basewidth, 0);

    /* the OK button sits below the input field with one empty row of
       padding above and below it */
    int height = 5 + text->len;

    int starty = (LINES - height) / 2;
    int startx = (COLS - width) / 2;

    display_window *mwin = display_window_new(startx, starty, width, height, NULL);

    for (guint line = 0; line < text->len; line++)
    {
        /* print text */
        mvwaprintw(mwin->window, 1 + line, 2, CP_UI_FG,
            "%s", (char *)g_ptr_array_index(text, line));
    }

    /* The input field shares the last caption row (at field_col); the OK
       button sits on its own row just below. */
    const int input_row = (int)text->len;
    const int field_col = width - 10;
    const int button_row = (int)text->len + 2;

    const char *ok = _("OK");
    const int ok_w = (int)g_utf8_strlen(ok, -1) + 2; /* + padding spaces */
    const int ok_col = (width - ok_w) / 2;

    mvwaprintw(mwin->window, button_row, ok_col, CP_UI_FG_REVERSE, " %s ", ok);

    /* prepare string to edit */
    g_snprintf(ivalue, 8, "%d", value);

    do
    {
        int ilen = strlen(ivalue); /* input length */

        /* make cursor visible and set according to insert mode */
        if (insert_mode)
            curs_set(1); /* underline */
        else
            curs_set(2); /* block */

        mvwaprintw(mwin->window,  input_row, field_col,
                  CP_UI_HL_REVERSE, "%-8s", ivalue);

        wmove(mwin->window, input_row, field_col + ipos);
        wrefresh(mwin->window);

        switch (key = display_getch(mwin->window))
        {
        case KEY_LEFT:
            if (ipos > 0)
                ipos--;
            break;

        case KEY_RIGHT:
            if (ipos < ilen)
                ipos++;
            break;

        case KEY_BS:
        case KEY_BACKSPACE:
            if ((ipos == ilen) && (ipos > 0))
            {
                ivalue[ipos - 1] = '\0';
                ipos--;
            }
            else if (ipos > 0)
            {
                for (int tmp = ipos - 1; tmp < ilen; tmp++)
                    ivalue[tmp] = ivalue[tmp + 1];

                ipos--;
            }
            break;

        case KEY_IC:
            /* toggle insert mode */
            insert_mode = !insert_mode;
            break;

        case KEY_DC:
            if (ipos < ilen)
            {
                for (int tmp = ipos; tmp < ilen; tmp++)
                    ivalue[tmp] = ivalue[tmp + 1];
            }
            break;

        case KEY_END:
            ipos = ilen;
            break;

        case KEY_HOME:
            ipos = 0;
            break;

            /* special cases to speed up getting/dropping multiple items */
        case 'y': /* yes */
        case 'd': /* drop */
        case 'g': /* get */
        case 'p': /* put */
            /* reset value to original value */
            g_snprintf(ivalue, 8, "%d", value);
            cont = false;
            break;

            /* special case to speed up aborting */
        case 'n': /* no */
            /* set value to 0 */
            g_snprintf(ivalue, 8, "%d", 0);
            cont = false;
            break;


        case KEY_LF:
        case KEY_CR:
#ifdef PADENTER
        case PADENTER:
#endif
        case KEY_ENTER:
        case KEY_ESC:
            cont = false;
            break;

        case KEY_MOUSE:
            /* the mouse wheel steps the value up or down */
            if (display_mouse_event.bstate & (BUTTON4_PRESSED | BUTTON5_PRESSED))
            {
                int v = atoi(ivalue);
                v += (display_mouse_event.bstate & BUTTON4_PRESSED) ? 1 : -1;
                if (v < 0) v = 0;
                if (v > 9999999) v = 9999999;
                g_snprintf(ivalue, 8, "%d", v);
                ipos = strlen(ivalue);
                break;
            }

            if (display_mouse_event.bstate & (BUTTON1_PRESSED | BUTTON1_CLICKED))
            {
                const int row = display_mouse_event.y - (int)mwin->y1;
                const int col = display_mouse_event.x - (int)mwin->x1;

                /* a click on the OK button confirms the entered value */
                if (row == button_row && col >= ok_col && col < ok_col + ok_w)
                {
                    cont = false;
                    break;
                }

                /* a click in the input field positions the cursor */
                if (row == input_row && col >= field_col && col < field_col + 8)
                {
                    ipos = min(col - field_col, ilen);
                    break;
                }
            }

            /* not on a control: let the window handle the event, so a
               click on the title bar still drags the window */
            display_window_move(mwin, key);
            break;

        default:
            if ((key >= '0') && (key <= '9'))
            {
                if (insert_mode)
                {
                    /* insert */
                    if (strlen(ivalue) < 7)
                    {
                        int cppos = strlen(ivalue) + 1;

                        /* shift the digits from the cursor position on,
                           including the terminator, one place to the right */
                        while (cppos > ipos)
                        {
                            ivalue[cppos] = ivalue[cppos - 1];
                            cppos--;
                        }

                        ivalue[ipos] = key;

                        /* move position */
                        if (ipos < 7) ipos++;
                    }
                    else if (!beep()) flash();
                }
                else
                {
                    /* overwrite; the last byte of the buffer is reserved
                       for the terminator */
                    if (ipos < 7)
                    {
                        ivalue[ipos] = key;
                        /* move position */
                        if (ipos < 7) ipos++;
                    }

                    else if (!beep()) flash();
                }
            }
            else if (!display_window_move(mwin, key))
            {
                if (!beep())
                    flash();
            }

            break;
        }
    }
    while (cont);

    /* hide cursor */
    curs_set(0);

    text_destroy(text);
    display_window_destroy(mwin);

    if (key == KEY_ESC)
        return 0;

    return atoi(ivalue);
}

static int text_char_columns(gunichar ch)
{
    if (g_unichar_iszerowidth(ch))
        return 0;
    return g_unichar_iswide(ch) ? 2 : 1;
}

static int text_columns(const char *str, const char *end)
{
    int columns = 0;
    for (; str < end; str = g_utf8_next_char(str))
        columns += text_char_columns(g_utf8_get_char(str));
    return columns;
}

static int display_read_text_key(WINDOW *win, bool *special)
{
#ifdef SDLPDCURSES
    /* Wide PDCurses returns a Unicode value from wgetch(). On Windows
       wint_t can be narrower, so preserve the full value here. */
    int key = wgetch(win);
    if (key >= '1' && key <= '9'
            && (PDC_get_key_modifiers() & PDC_KEY_MODIFIER_NUMLOCK)
            && PDC_check_key())
        key = wgetch(win);
    *special = SP->key_code;
#else
    wint_t ch;
    int status = wget_wch(win, &ch);
    if (status == ERR)
        return ERR;
    int key = ch;
    *special = status == KEY_CODE_YES;
#endif
    return *special && key == KEY_MOUSE ? display_mouse_key(win) : key;
}

char *display_get_string(const char *title, const char *caption, const char *value, size_t max_len)
{
    int key = ERR;
    bool insert_mode = true;
    bool cont = true;

    /* Byte offset, always at a UTF-8 character boundary. */
    size_t ipos = 0;

    /* 3 spaces between border, caption + input field, 2 border */
    int basewidth = 5;

    /* choose a sane dialogue width */
    guint width;
    guint maxwidth = COLS - 4;

    /* prevent overly large input fields */
    if (max_len + basewidth > maxwidth)
    {
        max_len = maxwidth - basewidth;
    }

    g_autofree char *valid = value ? g_utf8_make_valid(value, -1) : NULL;
    GString *string = g_string_new(NULL);
    int columns = 0;
    for (const char *ch = valid; ch && *ch; ch = g_utf8_next_char(ch))
    {
        gunichar c = g_utf8_get_char(ch);
        int width = text_char_columns(c);
        if (!g_unichar_isprint(c))
            continue;
        if ((size_t)(columns + width) > max_len
                || (size_t)g_utf8_strlen(string->str, -1) >= max_len)
            break;
        g_string_append_unichar(string, c);
        columns += width;
    }

    const guint caption_len = text_columns(caption, caption + strlen(caption));

    if (basewidth + caption_len + max_len > maxwidth)
    {
        if (caption_len + basewidth > maxwidth)
        {
            width = maxwidth - basewidth;
        }
        else
        {
            width = basewidth + max(caption_len, max_len);
        }
    }
    else
    {
        /* input box fits on same line as caption */
        width = basewidth + caption_len + max_len + 1;
    }

    GPtrArray *text = text_wrap(caption, width - basewidth, 0);

    /* determine if the input box fits on the last line */
    const char *last_line = g_ptr_array_index(text, text->len - 1);
    int box_start = 3 + text_columns(last_line, last_line + strlen(last_line));
    if (box_start + max_len + 2 > width)
        box_start = 2;

    int height = 2 + text->len; /* borders and text length */
    if (box_start == 2) height += 1; /* grow the dialogue if input box doesn't fit */

    int starty = (LINES - height) / 2;
    int startx = (COLS - width) / 2;

    display_window *mwin = display_window_new(startx, starty, width, height, title);

    for (guint line = 0; line < text->len; line++)
    {
        /* print text */
        const char *tline = g_ptr_array_index(text, line);
        mvwaprintw(mwin->window, 1 + line, 1, CP_UI_FG,
            " %-*s ", utf8_pad(tline, width - 4), tline);
    }

    do
    {
        columns = text_columns(string->str, string->str + string->len);
        mvwaprintw(mwin->window, mwin->height - 2, box_start,
            CP_UI_HL_REVERSE, "%s%*s", string->str,
            (int)max_len + 1 - columns, "");

        wmove(mwin->window, mwin->height - 2,
              box_start + text_columns(string->str, string->str + ipos));
        curs_set(insert_mode ? 1 : 2);
        wrefresh(mwin->window);

        bool special = false;
        key = display_read_text_key(mwin->window, &special);
        if (key == ERR)
            continue;

        if (!special && g_unichar_validate(key) && g_unichar_isprint(key))
        {
            const char *current = string->str + ipos;
            bool overwrite = !insert_mode && ipos < string->len;
            size_t remove = overwrite ? g_utf8_next_char(current) - current : 0;
            int old_width = overwrite ? text_char_columns(g_utf8_get_char(current)) : 0;
            int new_width = columns - old_width + text_char_columns(key);

            if ((size_t)new_width > max_len || (!overwrite
                    && (size_t)g_utf8_strlen(string->str, -1) >= max_len))
            {
                if (beep() == ERR)
                    flash();
                continue;
            }

            g_string_erase(string, ipos, remove);
            g_string_insert_unichar(string, ipos, key);
            ipos += g_unichar_to_utf8(key, NULL);
            continue;
        }

        /* Nonprinting Unicode code points are not curses command keys. */
        if (!special && key > 127)
            continue;

        switch (key)
        {
        case KEY_LEFT:
            if (ipos > 0)
                ipos = g_utf8_prev_char(string->str + ipos) - string->str;
            break;

        case KEY_RIGHT:
            if (ipos < string->len)
                ipos = g_utf8_next_char(string->str + ipos) - string->str;
            break;

        case KEY_BACKSPACE:
        case KEY_BS:
        case 127:
            if (ipos > 0)
            {
                size_t start = g_utf8_prev_char(string->str + ipos) - string->str;
                g_string_erase(string, start, ipos - start);
                ipos = start;
            }
            break;

        case KEY_IC:
            insert_mode = !insert_mode;
            break;

        case KEY_DC:
            if (ipos < string->len)
            {
                const char *current = string->str + ipos;
                g_string_erase(string, ipos, g_utf8_next_char(current) - current);
            }
            break;

        case KEY_END:
            ipos = string->len;
            break;

        case KEY_HOME:
            ipos = 0;
            break;

        case KEY_LF:
        case KEY_CR:
#ifdef PADENTER
        case PADENTER:
#endif
        case KEY_ENTER:
        case KEY_ESC:
            cont = false;
            break;

        default:
            if (!display_window_move(mwin, key) && beep() == ERR)
                flash();
            break;
        }
    }
    while (cont);

    /* hide cursor */
    curs_set(0);

    text_destroy(text);
    display_window_destroy(mwin);

    if (key == KEY_ESC || string->len == 0)
    {
        g_string_free(string, true);
        return NULL;
    }

    return g_string_free(string, false);
}

/* Wrap the first character of `s` in `KEY` markup so display_menu() uses
   it as the option's hotkey. The caller owns the returned string. */
static char *yesno_hotkey_label(const char *s)
{
    if (s == NULL || *s == '\0')
        return g_strdup(s ? s : "");

    const char *rest = g_utf8_next_char(s);
    return g_strdup_printf("`KEY`%.*s`end`%s", (int)(rest - s), s, rest);
}

int display_get_yesno(const char *question, const char *title,
                      const char *yes, const char *no)
{
    if (!yes)
        yes = _("Yes");

    if (!no)
        no = _("No");

    /* the first letter of each label becomes its hotkey */
    char *yes_label = yesno_hotkey_label(yes);
    char *no_label = yesno_hotkey_label(no);

    const char *options[2] = { yes_label, no_label };

    /* focus "no" initially, so a stray enter does not confirm */
    int choice = display_menu(title, question, options, NULL, NULL, 2, 1);

    g_free(yes_label);
    g_free(no_label);

    /* the first option is "yes"; "no" and abort (ESC) count as no */
    return choice == 0;
}

direction display_get_direction(const char *title, const char *message,
                                int *available)
{
    int *dirs = NULL;
    int RUN = true;

    /* direction to return */
    direction dir = GD_NONE;

    if (!available)
    {
        dirs = g_malloc0(sizeof(int) * GD_MAX);
        for (int x = 0; x < GD_MAX; x++)
            dirs[x] = true;

        dirs[GD_CURR] = false;
    }
    else
    {
        dirs = available;
    }

    const int title_len = (int)g_utf8_strlen(title, -1);
    const int msg_len = message ? (int)g_utf8_strlen(message, -1) : 0;

    /* The window must be wide enough for the direction cross, for the
       message on the first content row (interior width), and for the
       title in the border, which reserves space for the frame corners
       and scroll markers (hence title_len + 10). */
    int width = max(9, max(msg_len + 4, title_len + 10));
    width = min(width, COLS - 4);

    /* set startx and starty to something that makes sense */
    int startx = (min(MAP_MAX_X, COLS) / 2) - (width / 2);
    int starty = (LINES / 2) - 4;

    display_window *dwin = display_window_new(startx, starty, width, 10, title);

    /* the full question, centred on the first content row */
    if (message != NULL)
    {
        mvwaprintw(dwin->window, 1, max(1, (width - msg_len) / 2),
                   CP_UI_FG, "%s", message);
    }

    /* horizontally centre the direction cross (5 columns wide) within
       the window, which may be wider to accommodate the message */
    const int cx = max(1, (width - 5) / 2);

    mvwaprintw(dwin->window, 4, cx + 1, CP_UI_FG, "\\|/");
    mvwaprintw(dwin->window, 5, cx + 1, CP_UI_FG, "- -");
    mvwaprintw(dwin->window, 6, cx + 1, CP_UI_FG, "/|\\");

    for (int x = 0; x < 3; x++)
        for (int y = 0; y < 3; y++)
        {
            if (dirs[(x + 1) + (y * 3)])
            {
                mvwaprintw(dwin->window,
                          7 - (y * 2),  /* start in the last row, move up, skip one */
                          (x * 2) + cx, /* centred, numbers two columns apart */
                          CP_UI_TITLE,
                          "%d",
                          (x + 1) + (y * 3));
            }
        }

    wrefresh(dwin->window);

    do
    {
        int key; /* input key buffer */

        switch (key = display_getch(dwin->window))
        {

        case 'h':
        case '4':
        case KEY_LEFT:
#ifdef KEY_B1
        case KEY_B1:
#endif
            if (dirs[GD_WEST]) dir = GD_WEST;
            break;

        case 'y':
        case '7':
        case KEY_HOME:
        case KEY_A1:
            if (dirs[GD_NW]) dir = GD_NW;
            break;

        case 'l':
        case '6':
        case KEY_RIGHT:
#ifdef KEY_B3
        case KEY_B3:
#endif
            if (dirs[GD_EAST]) dir = GD_EAST;
            break;

        case 'n':
        case '3':
        case KEY_NPAGE:
        case KEY_C3:
            if (dirs[GD_SE]) dir = GD_SE;
            break;

        case 'k':
        case '8':
        case KEY_UP:
#ifdef KEY_A2
        case KEY_A2:
#endif
            if (dirs[GD_NORTH]) dir = GD_NORTH;
            break;

        case 'u':
        case '9':
        case KEY_PPAGE:
        case KEY_A3:
            if (dirs[GD_NE]) dir = GD_NE;
            break;

        case 'j':
        case '2':
        case KEY_DOWN:
#ifdef KEY_C2
        case KEY_C2:
#endif
            if (dirs[GD_SOUTH]) dir = GD_SOUTH;
            break;

        case 'b':
        case '1':
        case KEY_END:
        case KEY_C1:
            if (dirs[GD_SW]) dir = GD_SW;
            break;

        case '.':
        case '5':
            if (dirs[GD_CURR]) dir = GD_CURR;
            break;

        case KEY_ESC:
            RUN = false;
            break;

        case KEY_MOUSE:
            /* A left click on (or next to) a direction in the wind rose
               selects it, exactly like pressing the matching number. */
            if (display_mouse_event.bstate & (BUTTON1_PRESSED | BUTTON1_CLICKED))
            {
                /* click position relative to the leftmost number of the
                   bottom row of the (centred) wind rose */
                const int rc = display_mouse_event.x - (int)dwin->x1 - cx;
                const int rr = 7 - (display_mouse_event.y - (int)dwin->y1);

                if (rc >= 0 && rc <= 4 && rr >= 0 && rr <= 4)
                {
                    /* snap to the nearest cell; cells sit two columns and
                       two rows apart */
                    const int num = (((rc + 1) / 2) + 1) + (((rr + 1) / 2) * 3);

                    if (dirs[num])
                    {
                        dir = num;
                        break;
                    }
                }
            }

            /* not on the wind rose: let the window handle the event so a
               click on the title bar still drags the window */
            display_window_move(dwin, key);
            break;

        default:
            /* perhaps the window shall be moved */
            display_window_move(dwin, key);
        }
    }
    while ((dir == GD_NONE) && RUN);

    if (!available)
    {
        g_free(dirs);
    }

    display_window_destroy(dwin);

    return dir;
}

void display_set_pending_target(position pos)
{
    display_pending_target = pos;
}

position display_get_position(player *p,
                              const char *message,
                              bool ray,
                              bool ball,
                              guint radius,
                              bool passable,
                              bool visible)
{
    /* A pending target set by the context menu bypasses interactive
       targeting, so a spell or thrown item hits the tile the player
       clicked without a second prompt. It is consumed once. */
    if (pos_valid(display_pending_target))
    {
        position cpos = display_pending_target;
        display_pending_target = pos_invalid;

        /* remember a monster at the target, as the interactive path does */
        monster *tm = map_get_monster_at(game_map(nlarn, Z(cpos)), cpos);
        if (tm != NULL)
            p->ptarget = monster_oid(tm);

        return cpos;
    }

    /* start at player's position */
    position start = p->pos;

    /* if the player has recently targeted a monster... */
    if (visible && p->ptarget != NULL)
    {
        monster *m = game_monster_get(nlarn, p->ptarget);

        /* ...check if it is still alive */
        if (m == NULL)
        {
            /* the monster has been eliminated */
            p->ptarget = NULL;
        }
        else
        {
            /* start at the monster's current position */
            start = monster_pos(m);

            /* don't use invisible position if unwanted */
            if (!fov_get(p->fv, start)) start = p->pos;
        }
    }

    /* check for visible opponents if no previous opponent has been found */
    if (visible && pos_identical(p->pos, start))
    {
        monster *m = fov_get_closest_monster(p->fv);

        /* found a visible monster -> use it as target */
        if (m != NULL)
            start = monster_pos(m);
    }

    /* the position chosen by the player */
    position cpos = display_get_new_position(p, start, message, ray, ball,
        false, radius, passable, visible);

    if (pos_valid(cpos))
    {
        /* the player has chosen a valid position, check if there
         * is a monster at that position. */
        map *gmap = game_map(nlarn, Z(cpos));
        monster *m = map_get_monster_at(gmap, cpos);

        if (m != NULL)
        {
            /* there is a monster, store its oid for later use */
            p->ptarget = monster_oid(m);
        }
    }

    return cpos;
}

position display_get_new_position(player *p,
                                  position start,
                                  const char *message,
                                  bool ray,
                                  bool ball,
                                  bool travel,
                                  guint radius,
                                  bool passable,
                                  bool visible)
{
    bool RUN = true;
    direction dir = GD_NONE;
    position pos;
    attr_t attrs; /* curses attributes */
    display_window *msgpop = NULL;

    /* list of visible monsters and the iterator for these */
    GList *mlist = NULL, *miter = NULL;

    /* variables for ray or ball painting */
    GList *r = NULL;      /* a ray position list */
    monster *m;

    /* check the starting position makes sense */
    if (pos_valid(start) && Z(start) == Z(p->pos))
        pos = start;
    else
        pos = p->pos;

    /* make shortcut to visible map */
    map *vmap = game_map(nlarn, Z(p->pos));

    /* get the list of visible monsters if looking for a visible position */
    if (visible)
        miter = mlist = fov_get_visible_monsters(p->fv);

    if (!visible)
        msgpop = display_popup(3, min(MAP_MAX_Y + 4, LINES - 4), 0, NULL, message, 0);

    /* if a starting position for a ray has been provided, check if it works */
    if (ray && !pos_identical(p->pos, start))
    {
        /* paint a ray to validate the starting position */
        r = map_ray(vmap, p->pos, pos);

        if (r == NULL)
        {
            /* it's not possible to draw a ray between the points
               -> leave everything as it has been */
            pos = p->pos;
        }
        else
        {
            /* position is valid */
            g_list_free(r);
            r = NULL;
        }
    } /* ray starting position validity check */

    do
    {
        /* refresh the pop-up content for every position change
           while looking for visible positions */
        if (visible)
        {
            /* clean old pop-up windows */
            if (msgpop != NULL)
                display_window_destroy(msgpop);

            /* display message or description of selected position */
            if (pos_identical(pos, p->pos))
            {
                msgpop = display_popup(3, min(MAP_MAX_Y + 4, LINES - 4), 0, NULL, message, 0);
            }
            else
            {
                char *desc = map_pos_examine(pos);
                msgpop = display_popup(3, min(MAP_MAX_Y + 4, LINES - 4), 0, message, desc, 0);
                g_free(desc);
            }
        } /* visible */

        /* redraw screen to erase previous modifications */
        display_paint_screen(p);

        /* reset npos to an invalid position */
        position npos = pos_invalid;

        /* draw a ray if the starting position is not the player's position */
        if (ray && !pos_identical(pos, p->pos))
        {
            r = map_ray(vmap, p->pos, pos);

            if (r == NULL)
            {
                /* It wasn't possible to paint a ray to the target position.
                   Revert to the player's position.*/
                pos = p->pos;
            }
        }

        if (ray && (r != NULL))
        {
            /* draw a line between source and target if told to */
            monster *target = map_get_monster_at(vmap, pos);

            if (target && monster_in_sight(target))
                attrs = COLOR_PAIR(LUMINOUS_RED);
            else
                attrs = COLOR_PAIR(ELECTRIC_BLUE);

            GList *iter = r;

            do
            {
                position tpos;
                pos_val(tpos) = GPOINTER_TO_UINT(iter->data);

                /* skip the player's position */
                if (pos_identical(p->pos, tpos))
                    continue;

                if (target && pos_identical(monster_pos(target), tpos)
                    && monster_in_sight(target))
                {
                    /* ray is targeted at a visible monster */
                    mvaddwach(Y(tpos), X(tpos), attrs, monster_glyph(target));
                }
                else if ((m = map_get_monster_at(vmap, tpos))
                         && monster_in_sight(m))
                {
                    /* ray sweeps over a visible monster */
                    mvaddwach(Y(tpos), X(tpos), attrs, monster_glyph(m));
                }
                else
                {
                    /* a position with no or an invisible monster on it */
                    mvaddwach(Y(tpos), X(tpos), attrs, '*');
                }
            } while ((iter = iter->next));

            g_list_free(r);
            r = NULL;
        }
        else if (ball && radius)
        {
            /* paint a ball if told to */
            area *obstacles = map_get_obstacles(vmap, pos, radius, false);
            area *b = area_new_circle_flooded(pos, radius, obstacles);
            position cursor = pos;

            for (Y(cursor) = b->start_y; Y(cursor) < b->start_y + b->size_y; Y(cursor)++)
            {
                for (X(cursor) = b->start_x; X(cursor) < b->start_x + b->size_x; X(cursor)++)
                {
                    if (area_pos_get(b, cursor))
                    {
                        colour_t fg;
                        wchar_t glyph;

                        if ((m = map_get_monster_at(vmap, cursor)) && monster_in_sight(m))
                        {
                            fg = monster_color(m) == STRAWBERRY_RED ? LUMINOUS_RED : STRAWBERRY_RED;
                            glyph = monster_glyph(m);
                        }
                        else if (pos_identical(p->pos, cursor))
                        {
                            fg = DEEP_ORANGE;
                            glyph = '@';
                        }
                        else
                        {
                            fg = ELECTRIC_BLUE;
                            glyph = '*';
                        }

                        move(Y(cursor), X(cursor));
                        addwach(glyph, fg, 0);
                    }
                }
            }
            area_destroy(b);
        }
        else
        {
            /* show the position of the cursor by inverting the attributes */
            (void)mvwchgat(stdscr, Y(pos), X(pos), 1, A_BOLD | A_STANDOUT,
                WHITE, NULL);
        }

        /* wait for input */
        const int ch = display_getch(NULL);
        switch (ch)
        {
            /* abort */
        case KEY_ESC:
            pos = pos_invalid;
            RUN = false;
            break;

            /* finish */
        case KEY_LF:
        case KEY_CR:
#ifdef PADENTER
        case PADENTER:
#endif
        case KEY_ENTER:
            RUN = false;
            /* if a passable position has been requested check if it
               actually is passable. Only known positions are allowed. */
            if (passable
                && (!(player_memory_of(nlarn->p, pos).type > LT_NONE
                      || game_wizardmode(nlarn))
                    || !map_pos_passable(vmap, pos)))
            {
                if (!beep()) flash();
                RUN = true;
            }
            break;

            /* jump to next visible monster */
        case KEY_SPC:
            if ((mlist == NULL) && visible)
            {
                flash();
            }
            else if (mlist != NULL)
            {
                /* jump to the next list entry or to the start of
                   the list if the end has been reached */
                if ((miter = miter->next) == NULL)
                    miter = mlist;

                /* get the currently selected monster */
                m = (monster *)miter->data;

                /* jump to the selected monster */
                npos = monster_pos(m);
            }
            break;

            /* mouse targeting */
        case KEY_MOUSE:
            /* a left click on the map moves the cursor to the clicked
               cell; clicking the cell the cursor already occupies
               confirms the choice, just like pressing ENTER */
            if (display_mouse_event.bstate
                    & (BUTTON1_PRESSED | BUTTON1_CLICKED))
            {
                const int mx = display_mouse_event.x;
                const int my = display_mouse_event.y;

                /* the map occupies screen rows 0 .. MAP_MAX_Y - 1 and
                   columns 0 .. MAP_MAX_X - 1, one character per cell */
                if (mx >= 0 && mx < MAP_MAX_X && my >= 0 && my < MAP_MAX_Y)
                {
                    position mpos = pos;
                    X(mpos) = mx;
                    Y(mpos) = my;

                    if (pos_identical(mpos, pos))
                        /* confirm via the ENTER handling, so the
                           passability checks are applied there */
                        ungetch(KEY_ENTER);
                    else
                        npos = mpos;
                }
            }
            break;

            /* move cursor */
        case 'h':
        case '4':
        case KEY_LEFT:
#ifdef KEY_B1
        case KEY_B1:
#endif
            dir = GD_WEST;
            break;

        case 'y':
        case '7':
        case KEY_HOME:
        case KEY_A1:
            dir = GD_NW;
            break;

        case 'l':
        case '6':
        case KEY_RIGHT:
#ifdef KEY_B3
        case KEY_B3:
#endif
            dir = GD_EAST;
            break;

        case 'n':
        case '3':
        case KEY_NPAGE:
        case KEY_C3:
            dir = GD_SE;
            break;

        case 'k':
        case '8':
        case KEY_UP:
#ifdef KEY_A2
        case KEY_A2:
#endif
            dir = GD_NORTH;
            break;

        case 'u':
        case '9':
        case KEY_PPAGE:
        case KEY_A3:
            dir = GD_NE;
            break;

        case 'j':
        case '2':
        case KEY_DOWN:
#ifdef KEY_C2
        case KEY_C2:
#endif
            dir = GD_SOUTH;
            break;

        case 'b':
        case '1':
        case KEY_END:
        case KEY_C1:
            dir = GD_SW;
            break;

        case '@':
            /* bring the cursor back to the player */
            npos = p->pos;
            break;

        default:
            /* if travelling, use sobject glyphs as shortcuts */
            if (travel)
            {
                sobject_t sobj = LS_NONE;
                for (int i = LS_NONE + 1; i < LS_MAX; i++)
                    if (so_get_glyph(i) == (char) ch)
                    {
                        sobj = i;
                        log_add_entry(nlarn->log, _("Looking for '%c' (%s)."),
                                      (char) ch, so_get_desc(sobj));
                        break;
                    }

                /* found a matching glyph, now search the remembered level */
                if (sobj != LS_NONE)
                {
                    position origin = pos;
                    while (true)
                    {
                        if (++X(pos) >= MAP_MAX_X)
                        {
                            X(pos) = 0;
                            if (++Y(pos) >= MAP_MAX_Y)
                                Y(pos) = 0;
                        }
                        if (pos_identical(origin, pos))
                            break;

                        /* When in wizard mode, compare the selected glyph
                           with the real map, otherwise with the player's
                           memory of the map.
                           As multiple objects share the same glyph, it is
                           required to compare the glyph of the present
                           object with the glyph of the requested object. */
                        if ((game_wizardmode(nlarn)
                             && so_get_glyph(map_sobject_at(vmap, pos)) == (char) ch)
                            || (player_memory_of(nlarn->p, pos).sobject != LS_NONE
                                && so_get_glyph(player_memory_of(nlarn->p, pos).sobject) == (char) ch))
                        {
                            break;
                        }
                    }
                }
            } /* if (travel) */
            break;
        }

        /* get new position if cursor has been moved */
        if (dir)
        {
            npos = pos_move(pos, dir);
            dir = GD_NONE;
        }

        /* don't want to deal with invalid positions */
        if (pos_valid(npos))
        {
            /* don't use invisible positions */
            if (visible && !fov_get(p->fv, npos))
                npos = pos;

            if (ray)
            {
                /* paint a ray to validate the new position */
                r = map_ray(vmap, p->pos, npos);

                if (r == NULL)
                {
                    /* it's not possible to draw a ray between the points
                       -> return to previous position */
                    npos = pos;
                }
                else
                {
                    g_list_free(r);
                    r = NULL;
                }
            }

            if (ball)
            {
                /* check bounds of the ball */
                if (!map_pos_passable(vmap, npos)) npos = pos;
            }

            /* new position is within bounds and visible */
            pos = npos;
        } /* if (pos_valid(npos) */
    }
    while (RUN);

    /* destroy list of visible monsters */
    if (mlist != NULL)
        g_list_free(mlist);

    /* destroy the message pop-up */
    display_window_destroy(msgpop);

    /* hide cursor */
    curs_set(0);

    return pos;
}

void display_show_history(message_log *log, const char *title)
{
    GString *text = g_string_new(NULL);
    char intrep[11] = { 0 }; /* string representation of the game time */

    /* determine the number of characters of the current game turn */
    g_snprintf(intrep, 10, "%d", nlarn->gtime);
    int twidth = strlen(intrep);

    /* assemble reversed game log */
    for (guint idx = log_length(log); idx > 0; idx--)
    {
        message_log_entry *le = log_get_entry(log, idx - 1);
        g_string_append_printf(text, "%*d: %s\n", twidth, le->gtime, le->message);
    }

    /* display the log */
    display_show_message(title, text->str, twidth + 2);

    /* free the assembled log */
    g_string_free(text, true);
}

int display_show_message(const char *title, const char *message, int indent)
{
    int key;

    /* Number of columns required for
         a) the window border and the text padding
         b) the margin around the window */
    const guint wred = 4;

    bool RUN = true;

    /* default window width */
    guint width = min(COLS - 4, DISPLAY_WINDOW_MAX_WIDTH);

    /* wrap message according to width (minus border and padding) */
    GPtrArray *text = text_wrap(message, width - wred, indent);

    /* determine the length of longest text line */
    guint max_len = text_get_longest_line(text);

    /* shrink the window width if the default width is not required */
    if (max_len + wred < width)
        width = max_len + wred;

    /* set height according to message line count */
    guint height = min((LINES - 3), (text->len + 2));

    guint starty = (LINES - height) / 2;
    guint startx = (COLS - width) / 2;
    display_window *mwin = display_window_new(startx, starty, width, height, title);
    guint maxvis = min(text->len, height - 2);
    guint offset = 0;
    int autoscroll = 0; /* scroll-arrow auto-repeat state */

    do
    {
        /* display the window content */
        attr_t currattr = COLOURLESS;

        for (guint idx = 0; idx < maxvis; idx++)
        {
            currattr = mvwcprintw(mwin->window,
                CP_UI_FG, currattr, UI_BG, idx + 1, 2, "%s",
                g_ptr_array_index(text, idx + offset));

            /* erase to the end of the line (spare the borders of the window) */
            for (int pos = getcurx(mwin->window); pos < getmaxx(mwin->window) - 1; pos++)
            {
                waddch(mwin->window, ' ' | currattr);
            }
        }

        display_window_scrollbar(mwin, offset, maxvis, text->len);

        wrefresh(mwin->window);

        key = display_scroll_getch(mwin, &autoscroll);
        switch (key)
        {
        case 'k':
        case '8':
        case KEY_UP:
#ifdef KEY_A2
        case KEY_A2:
#endif
            if (offset > 0)
                offset--;
            break;

        case '9':
        case KEY_PPAGE:
        case KEY_A3:
        case 21: /* ^U */
            if (offset > maxvis + 1)
                offset -= maxvis;
            else
                offset = 0;
            break;

        case '7':
        case KEY_HOME:
        case KEY_A1:
            offset = 0;
            break;

        case 'j':
        case '2':
        case KEY_DOWN:
#ifdef KEY_C2
        case KEY_C2:
#endif
            if (text->len > (maxvis + offset))
                offset++;
            break;

        case '3':
        case KEY_NPAGE:
        case KEY_C3:
        case 4: /* ^D */
            offset = min((offset + maxvis - 1), text->len - maxvis);
            break;

        case '1':
        case KEY_END:
        case KEY_C1:
            offset = text->len - maxvis;
            break;

        default:
            /* perhaps the window shall be moved */
            if (!display_window_move(mwin, key))
            {
                /* some other key -> close window */
                RUN = false;
            }
        }
    }
    while (RUN);

    display_window_destroy(mwin);
    text_destroy(text);

    return key;
}

/* Draw (draw == true) or remove (draw == false) the " ■ " close button on
   a window's top border, at columns width-5..width-3. Interactive windows
   show it (a click aborts the dialogue, see display_getch); non-interactive
   pop-ups remove it again. */
static void display_window_close_button(display_window *dwin, bool draw)
{
    if (dwin->width < 8)
        return;

    if (draw)
    {
        mvwaprintw(dwin->window, 0, dwin->width - 5, CP_UI_BRIGHT_FG,
                " \xE2\x96\xA0 ");
    }
    else
    {
        mvwhline(dwin->window, 0, dwin->width - 5, ACS_HLINE | CP_UI_BORDER, 3);
    }
}

display_window *display_popup(int x1, int y1, int width, const char *title, const char *msg, int indent)
{
    const guint max_width = COLS - x1 - 1;
    const guint max_height = LINES - y1;

    if (width == 0)
    {
        guint maxlen;

        /* The title is padded by 6 additional characters */
        if ((title != NULL)
                && (g_utf8_strlen(title, -1) + 6 > g_utf8_strlen(msg, -1)))
            maxlen = g_utf8_strlen(title, -1) + 6;
        else
            maxlen = g_utf8_strlen(msg, -1);

        /* determine window width */
        if (maxlen > (max_width - 4))
            width = max_width - 4;
        else
            width = maxlen + 4;
    }
    else
    {
        /* width supplied. Sanity check */
        if ((unsigned)width > max_width)
            width = max_width;
    }

    GPtrArray *text = text_wrap(msg, width - 4, indent);
    int height = min(text->len + 2, max_height);

    display_window *win = display_window_new(x1, y1, width, height, title);

    /* pop-ups are not interactive, so they carry no close button */
    display_window_close_button(win, false);

    /* display message */
    attr_t currattr = COLOURLESS;
    for (guint idx = 0; idx < text->len; idx++)
    {
        const char *tline = g_ptr_array_index(text, idx);
        currattr = mvwcprintw(win->window,
            CP_UI_FG, currattr, UI_BG, idx + 1, 1, " %-*s ",
            utf8_pad(tline, width - 4), tline);
    }

    /* clean up */
    text_destroy(text);

    /* show the window */
    wrefresh(win->window);

    return win;
}

int display_menu_at(int anchor_x, int anchor_y,
                    const char *title, const char *message,
                    const char **options, const bool *disabled,
                    const char **details, guint n_options, guint initial)
{
    /* Prepare the options: the hotkey (the code point highlighted in the
       label), the label (trimmed, but keeping the `KEY` markup so the
       hotkey is drawn in the KEY colour) and its visible width. The
       widest option sizes the buttons. */
    int *opt_key = g_new0(int, n_options);
    int *opt_len = g_new0(int, n_options);
    char **opt_txt = g_new0(char *, n_options);
    guint opt_w = 0;
    for (guint i = 0; i < n_options; i++)
    {
        opt_key[i] = caption_hotkey(options[i]);
        opt_txt[i] = g_strstrip(g_strdup(options[i]));
        opt_len[i] = (int)caption_visible_len(opt_txt[i]);
        opt_w = max(opt_w, (guint)opt_len[i]);
    }

    /* each option is a fixed-width button "▶ <centred text> ◀", the text
       padded to the widest option, so a button is opt_w + 4 columns */
    const guint button_w = opt_w + 4;

    /* Optional details panel to the right of the options: wrap each
       option's detail text to a fixed width and remember the tallest, so
       the window can show any of them without resizing. */
    const guint sep_w = 3; /* space, vertical rule, space */
    guint details_w = 0;
    guint details_rows = 0;
    GPtrArray **detail_lines = NULL;
    if (details != NULL)
    {
        int dw = COLS - 8 - (int)button_w - (int)sep_w;
        dw = min(dw, 34);
        dw = max(dw, 10);
        details_w = (guint)dw;

        detail_lines = g_new0(GPtrArray *, n_options);
        for (guint i = 0; i < n_options; i++)
        {
            detail_lines[i] = text_wrap(details[i] ? details[i] : "", details_w, 0);
            details_rows = max(details_rows, detail_lines[i]->len);
        }
    }

    /* the content area below the message: option buttons on the left and,
       when present, the details panel on the right */
    const guint content_rows = max(n_options, details_rows);

    /* content width fits the message and the columns, kept readable */
    guint content_w;
    if (details != NULL)
    {
        content_w = button_w + sep_w + details_w;
    }
    else
    {
        content_w = max(button_w, (guint)g_utf8_strlen(message, -1));
        content_w = min(content_w, (guint)(COLS - 6));
        if (content_w > 58)
            content_w = 58;
        content_w = max(content_w, button_w);
    }

    /* wrap to the same width the message lines are padded to below, so a
       full-width line cannot spill over the right border */
    GPtrArray *text = text_wrap(message, content_w, 0);
    const guint msg_lines = text->len;

    /* layout: border, message, blank, content rows, blank, border */
    const guint width = content_w + 4;
    const guint height = msg_lines + content_rows + 4;
    const guint opt_row0 = msg_lines + 2;

    /* Placement: centred when no anchor is given (anchor_x/y < 0),
       otherwise near the anchor (e.g. a right-clicked map tile), clamped
       so the whole window stays on screen. */
    int startx, starty;
    if (anchor_x < 0 || anchor_y < 0)
    {
        startx = (COLS - (int)width) / 2;
        starty = (LINES - (int)height) / 2;
    }
    else
    {
        startx = CLAMP(anchor_x + 1, 0, MAX(0, COLS - (int)width));
        starty = CLAMP(anchor_y, 0, MAX(0, LINES - (int)height));
    }

    display_window *mwin = display_window_new(startx, starty, width, height, title);

    /* render the message (may carry `EMPH` etc. markup) */
    attr_t currattr = COLOURLESS;
    for (guint i = 0; i < msg_lines; i++)
    {
        const char *tline = g_ptr_array_index(text, i);
        currattr = mvwcprintw(mwin->window, CP_UI_FG, currattr, UI_BG,
                              i + 1, 1, " %-*s ", utf8_pad(tline, content_w), tline);
    }
    text_destroy(text);

    /* column geometry: the option buttons are left-aligned when a details
       panel is shown, otherwise centred */
    const int button_col = (details != NULL)
        ? 2 : ((int)width - (int)button_w) / 2;
    const int sep_col = button_col + (int)button_w + 1;
    const int details_col = button_col + (int)button_w + (int)sep_w;

    /* the details panel is set off by a vertical rule */
    if (details != NULL)
        mvwvline(mwin->window, opt_row0, sep_col,
                 ACS_VLINE | CP_UI_BORDER, content_rows);

    /* focus the requested option, falling back to the first selectable
       one when the requested option is out of range or disabled */
    guint sel = (initial < n_options) ? initial : 0;
    if (disabled != NULL && n_options > 0 && disabled[sel])
        for (guint i = 0; i < n_options; i++)
            if (!disabled[i]) { sel = i; break; }

    int ret = -1;
    bool run = true;
    while (run)
    {
        /* (re)draw the buttons: the selected one is a solid reversed bar,
           a disabled one is dimmed, and the rest keep their KEY colour */
        for (guint i = 0; i < n_options; i++)
        {
            const int pad = (int)opt_w - opt_len[i];
            const int lpad = pad / 2;
            const int rpad = pad - lpad;

            const bool dis = (disabled != NULL && disabled[i]);

            if (i == sel)
            {
                /* Only the selected item is framed by the arrows and drawn
                   as a solid reversed bar (greyed when it is disabled); the
                   markup is stripped so the hotkey stays reversed too. */
                const attr_t a = dis ? CP_UI_HL_REVERSE : CP_UI_FG_REVERSE;
                char *plain = str_strip(opt_txt[i]);
                mvwaprintw(mwin->window, opt_row0 + i, button_col, a,
                           "\xE2\x96\xBA %*s%s%*s \xE2\x97\x84",
                           lpad, "", plain, rpad, "");
                g_free(plain);
            }
            else if (dis)
            {
                /* an unselected, disabled item: no arrows, wholly dimmed */
                char *plain = str_strip(opt_txt[i]);
                mvwaprintw(mwin->window, opt_row0 + i, button_col, CP_UI_BORDER,
                           "  %*s%s%*s  ", lpad, "", plain, rpad, "");
                g_free(plain);
            }
            else
            {
                /* an unselected item: no arrows, drawn in the border colour
                   but keeping its KEY-coloured hotkey */
                mvwcprintw(mwin->window, CP_UI_BORDER, COLOURLESS, UI_BG,
                           opt_row0 + i, button_col,
                           "  %*s%s%*s  ", lpad, "", opt_txt[i], rpad, "");
            }
        }

        /* (re)draw the details of the selected option, clearing the panel */
        if (details != NULL && n_options > 0)
        {
            GPtrArray *dl = detail_lines[sel];
            for (guint r = 0; r < content_rows; r++)
            {
                const char *dline = (r < dl->len)
                    ? g_ptr_array_index(dl, r) : "";
                mvwaprintw(mwin->window, opt_row0 + r, details_col, CP_UI_FG,
                           "%-*s", utf8_pad(dline, details_w), dline);
            }
        }

        wrefresh(mwin->window);

        const int key = display_getch(mwin->window);

        switch (key)
        {
        case KEY_ESC:
            run = false;
            break;

        case KEY_UP:
            if (n_options > 0)
                sel = (sel + n_options - 1) % n_options;
            break;

        case KEY_DOWN:
            if (n_options > 0)
                sel = (sel + 1) % n_options;
            break;

        case KEY_LF:
        case KEY_CR:
#ifdef PADENTER
        case PADENTER:
#endif
        case KEY_ENTER:
        case KEY_SPC:
            /* activate the selected button unless it is disabled */
            if (n_options > 0 && (disabled == NULL || !disabled[sel]))
            {
                ret = (int)sel;
                run = false;
            }
            break;

        case KEY_MOUSE:
            /* a left click anywhere on an enabled button - the arrows
               included - selects and activates it */
            if (display_mouse_event.bstate & (BUTTON1_PRESSED | BUTTON1_CLICKED))
            {
                const int row = display_mouse_event.y - (int)mwin->y1;
                const int col = display_mouse_event.x - (int)mwin->x1;

                for (guint i = 0; i < n_options; i++)
                {
                    if (row == (int)(opt_row0 + i)
                            && col >= button_col
                            && col < button_col + (int)button_w)
                    {
                        sel = i;
                        if (disabled == NULL || !disabled[i])
                        {
                            ret = (int)i;
                            run = false;
                        }
                        break;
                    }
                }
            }

            /* not on a button: let the window handle dragging */
            if (run)
                display_window_move(mwin, key);
            break;

        default:
            /* a hotkey (matched case-insensitively) focuses its option
               and, when enabled, activates it */
            for (guint i = 0; i < n_options; i++)
            {
                if (opt_key[i] != 0
                        && g_unichar_tolower((gunichar)key)
                           == g_unichar_tolower((gunichar)opt_key[i]))
                {
                    sel = i;
                    if (disabled == NULL || !disabled[i])
                    {
                        ret = (int)i;
                        run = false;
                    }
                    break;
                }
            }

            if (run)
                display_window_move(mwin, key);
        }
    }

    for (guint i = 0; i < n_options; i++)
        g_free(opt_txt[i]);
    if (detail_lines != NULL)
    {
        for (guint i = 0; i < n_options; i++)
            text_destroy(detail_lines[i]);
        g_free(detail_lines);
    }
    g_free(opt_txt);
    g_free(opt_key);
    g_free(opt_len);
    display_window_destroy(mwin);

    return ret;
}

int display_menu(const char *title, const char *message,
                 const char **options, const bool *disabled,
                 const char **details, guint n_options, guint initial)
{
    /* a centred menu (no anchor) */
    return display_menu_at(-1, -1, title, message, options, disabled,
                           details, n_options, initial);
}

void display_window_destroy(display_window *dwin)
{
    del_panel(dwin->panel);
    delwin(dwin->window);

    /* remove window from the list of windows */
    windows = g_list_remove(windows, dwin);

    /* free title as it is a clone */
    if (dwin->title != NULL) g_free(dwin->title);

    g_free(dwin);

    if (nlarn != NULL && nlarn->p != NULL)
    {
        /* repaint the screen if the game has been initialized */
        display_paint_screen(nlarn->p);
    }
    else
    {
        /* refresh the screen */
        display_draw();
    }
}

void display_windows_hide()
{
    GList *iterator = windows;

    while (iterator)
    {
        display_window *win = (display_window *)iterator->data;
        hide_panel(win->panel);
        iterator = iterator->next;
    }
}

void display_windows_show()
{
    GList *iterator = windows;

    while (iterator)
    {
        display_window *win = (display_window *)iterator->data;
        show_panel(win->panel);
        iterator = iterator->next;
    }
}

void display_windows_destroy_all()
{
    while (windows)
    {
        display_window *win = (display_window *)windows->data;
        if (win->destructor != NULL)
            win->destructor(win->destructor_data);
        del_panel(win->panel);
        delwin(win->window);
        if (win->title != NULL) g_free(win->title);
        g_free(win);
        windows = g_list_delete_link(windows, windows);
    }
}

/* Find the managed window wrapping the given curses window, or NULL. */
static display_window *display_window_from_curses(WINDOW *win)
{
    for (GList *e = windows; e != NULL; e = e->next)
    {
        display_window *dw = e->data;
        if (dw->window == win)
            return dw;
    }

    return NULL;
}

int display_getch(WINDOW *win) {
    int ch = wgetch(win ? win : stdscr);
#ifdef SDLPDCURSES
        /* on SDL2 PDCurses, keys entered on the numeric keypad while num
           lock is enabled are returned twice, hence we need to swallow
           the first one here. */
        if ((ch >= '1' && ch <= '9')
                && (PDC_get_key_modifiers() & PDC_KEY_MODIFIER_NUMLOCK)
                && PDC_check_key())
        {
            ch = wgetch(win ? win : stdscr);
        }
#endif

    return ch == KEY_MOUSE ? display_mouse_key(win) : ch;
}

static int display_mouse_key(WINDOW *win)
{
    memset(&display_mouse_event, 0, sizeof(display_mouse_event));
    /* A failed retrieval leaves an all-zero event. */
    getmouse(&display_mouse_event);

    /* A click on the window close button aborts the dialogue. */
    display_window *dw = display_window_from_curses(win);
    if (dw != NULL
            && (display_mouse_event.bstate & (BUTTON1_PRESSED | BUTTON1_CLICKED))
            && display_mouse_event.y == (int)dw->y1
            && display_mouse_event.x >= (int)(dw->x1 + dw->width) - 5
            && display_mouse_event.x <= (int)(dw->x1 + dw->width) - 3)
        return KEY_ESC;

    return KEY_MOUSE;
}

position display_get_mouse_position(mmask_t button_mask)
{
    position pos = pos_invalid;

    /* only react to the requested mouse button(s) */
    if (display_mouse_event.bstate & button_mask)
    {
        const int mx = display_mouse_event.x;
        const int my = display_mouse_event.y;

        /* the map occupies screen rows 0 .. MAP_MAX_Y - 1 and columns
           0 .. MAP_MAX_X - 1, one character per cell */
        if (mx >= 0 && mx < MAP_MAX_X && my >= 0 && my < MAP_MAX_Y)
        {
            X(pos) = mx;
            Y(pos) = my;
            Z(pos) = Z(nlarn->p->pos);
        }
    }

    return pos;
}

/* Determine which scroll arrow of a window's scroll bar is at the given
   screen position: -1 for the ▲ button, +1 for the ▼ button, 0 for
   neither. The buttons sit at the top and bottom of the right border
   column, as drawn by display_window_scrollbar(). */
static int display_window_arrow_at(display_window *dwin, int x, int y)
{
    if (x != (int)(dwin->x1 + dwin->width - 1))
        return 0;

    if (y == (int)(dwin->y1 + 1))
        return -1;
    if (y == (int)(dwin->y1 + dwin->height - 2))
        return 1;

    return 0;
}

/* Determine whether the given screen position is on the scroll bar track
   above or below the thumb: -1 for page up, +1 for page down, 0 for
   neither (off the track, or on the thumb itself). Uses the geometry
   stored by the most recent display_window_scrollbar() call. */
static int display_window_track_at(int x, int y)
{
    if (x != display_scrollbar.col
            || y < display_scrollbar.track_top
            || y > display_scrollbar.track_bottom)
        return 0;

    if (y < display_scrollbar.thumb_top)
        return -1;
    if (y > display_scrollbar.thumb_bottom)
        return 1;

    return 0;
}

/* Input reader for scrollable windows. Behaves like display_getch(),
   but additionally turns a left click on a scroll arrow into the
   matching KEY_UP / KEY_DOWN key code, and keeps emitting that code at
   a slow rate while the button is held on the arrow (auto-repeat).

   *autoscroll carries the repeat state between calls: it holds the
   active scroll direction (-1 / +1) while an arrow is held, and 0
   otherwise. Callers start it at 0 and pass the same variable each
   time. */
static int display_scroll_getch(display_window *dwin, int *autoscroll)
{
    /* auto-repeat delay in milliseconds - deliberately slow */
    const int repeat_ms = 120;

    if (*autoscroll != 0)
    {
        /* wait a short while for an event that would end the repeat */
        wtimeout(dwin->window, repeat_ms);
        int key = wgetch(dwin->window);
        wtimeout(dwin->window, -1);

        /* no event: the button is still held, keep scrolling */
        if (key == ERR)
            return (*autoscroll < 0) ? KEY_UP : KEY_DOWN;

        /* any event ends the current repeat */
        int dir = *autoscroll;
        *autoscroll = 0;

        if (key == KEY_MOUSE)
        {
            memset(&display_mouse_event, 0, sizeof(display_mouse_event));
            if (getmouse(&display_mouse_event) == OK
                    && !(display_mouse_event.bstate & BUTTON1_RELEASED)
                    && display_window_arrow_at(dwin, display_mouse_event.x,
                            display_mouse_event.y) == dir)
            {
                /* still pressing the same arrow: resume scrolling */
                *autoscroll = dir;
                return (dir < 0) ? KEY_UP : KEY_DOWN;
            }

            /* released or moved off the arrow: swallow the event */
            return KEY_MOUSE;
        }

        /* a genuine key press ends the repeat and is handled normally */
        ungetch(key);
    }

    int key = display_getch(dwin->window);

    if (key == KEY_MOUSE)
    {
        /* the mouse wheel scrolls one line per notch */
        if (display_mouse_event.bstate & BUTTON4_PRESSED)
            return KEY_UP;
        if (display_mouse_event.bstate & BUTTON5_PRESSED)
            return KEY_DOWN;

        /* a left click on a scroll arrow scrolls, and keeps scrolling
           while the button is held */
        if (display_mouse_event.bstate & (BUTTON1_PRESSED | BUTTON1_CLICKED))
        {
            int dir = display_window_arrow_at(dwin, display_mouse_event.x,
                    display_mouse_event.y);
            if (dir != 0)
            {
                /* a held button auto-repeats; a completed click (press
                   and release already merged by the backend) scrolls
                   once */
                if (display_mouse_event.bstate & BUTTON1_PRESSED)
                    *autoscroll = dir;

                return (dir < 0) ? KEY_UP : KEY_DOWN;
            }

            /* a click on the track above/below the thumb pages once */
            int page = display_window_track_at(display_mouse_event.x,
                    display_mouse_event.y);
            if (page != 0)
                return (page < 0) ? KEY_PPAGE : KEY_NPAGE;
        }
    }

    return key;
}

#ifdef SDLPDCURSES
void display_toggle_fullscreen(bool toggle)
{
    if (toggle)
        config.fullscreen = !config.fullscreen;

    int fullscreen = config.fullscreen
        ? SDL_WINDOW_FULLSCREEN_DESKTOP
        : false;

    SDL_SetWindowFullscreen(pdc_window, fullscreen);

    /* adapt and resize PDCurses internal structures */
    pdc_screen = SDL_GetWindowSurface(pdc_window);
    pdc_sheight = pdc_screen->h - pdc_xoffset;
    pdc_swidth = pdc_screen->w - pdc_yoffset;

    /* Ensure the window has the required minimum size, as when changing
       the font: the window may have been shrunk by the user, and the game
       relies on a screen of at least the default dimensions. */
    resize_term(
        max(DEFAULT_ROWS, PDC_get_rows()),
        max(DEFAULT_COLS, PDC_get_columns())
    );
}

void display_change_font()
{
    /* clearing ensures there are no fragments left after redraw */
    clear();
    pdc_font_size = config.font_size;

    TTF_CloseFont(pdc_ttffont);
    pdc_ttffont = TTF_OpenFont(font_name, pdc_font_size);

    /* adapt PDCurses internal variables */
    TTF_SizeText(pdc_ttffont, "W", &pdc_fwidth, &pdc_fheight);
    pdc_fthick = pdc_font_size / 20 + 1;

    /* ensure the window has the required minimum size  */
    resize_term(
        max(DEFAULT_ROWS, PDC_get_rows()),
        max(DEFAULT_COLS, PDC_get_columns())
    );

    /* redraw the screen as all dimensions have changed; stdscr is not a
       panel, so it has to be refreshed explicitly to reach the window */
    clear();
    display_paint_screen(nlarn->p);
    wrefresh(stdscr);
}
#endif

static attr_t mvwcprintw(WINDOW *win, attr_t defattr, attr_t currattr,
                         const colour_t bg, int y, int x, const char *fmt, ...)
{
    /* assemble the message */
    va_list argp;

    va_start(argp, fmt);
    gchar *msg = g_strdup_vprintf(fmt, argp);
    va_end(argp);

    /* move to the starting position */
    wmove(win, y, x);

    /* restore the previously used attribute or use the default */
    attr_t attr = (currattr == COLOURLESS) ? defattr : currattr;

    const char *pos = msg;
    while (*pos != '\0')
    {
        /* parse tags */
        if (*pos == '`')
        {
            /* find the tag terminator; it must exist before
               the end of the string */
            const char *tend = strchr(pos + 1, '`');
            g_assert(tend != NULL);

            /* extract the tag value */
            char *tval = g_strndup(pos + 1, tend - pos - 1);

            /* find colour value for the tag content */
            if (strcmp(tval, "end") == 0)
                attr = defattr;
            else
                attr = COLOR_PAIR(colour_lookup(tval, bg));

            /* free temporary memory */
            g_free(tval);

            /* advance position over the end of the tag */
            pos = tend + 1;
            continue;
        }

        /* print the message character wise, as a character
           may be encoded as a multi-byte UTF-8 sequence */
        waddwach(win, g_utf8_get_char(pos), PAIR_NUMBER(attr), attr & ~A_COLOR);

        /* advance to the beginning of the next character */
        pos = g_utf8_next_char(pos);
    }

    /* clean assembled string */
    g_free(msg);

    /* return active attribute */
    return attr;
}

static void display_inventory_help(GPtrArray *callbacks)
{
    size_t maxlen = 0;
    GString *help = g_string_new(NULL);

    if (callbacks == NULL || callbacks->len == 0)
    {
        /* no callbacks available => select item with ENTER */
        g_string_append(help, _("Select the desired item with ENTER.\n"
                        "You may abort by pressing the escape key."));
    }
    else
    {
        /* determine the maximum length of the description */
        for (guint i = 0; i < callbacks->len; i++)
        {
            display_inv_callback *cb = g_ptr_array_index(callbacks, i);

            /* skip this callback function if it is not active */
            if (!cb->active) continue;

            char *sdesc = str_strip(cb->description);
            size_t desclen = g_utf8_strlen(sdesc, -1);
            if (desclen > maxlen)
                maxlen = desclen;
            g_free(sdesc);
        }

        if (maxlen == 0)
        {
            /* no active callbacks */
            g_string_append(help, _("There are no options available for the selected item."));
        }
        else
        {
            for (guint i = 0; i < callbacks->len; i++)
            {
                display_inv_callback *cb = g_ptr_array_index(callbacks, i);

                if (cb->active && cb->helpmsg != NULL)
                {
                    char *sdesc = str_strip(cb->description);
                    g_string_append_printf(help, "`TITLE`%*s`end`: %s\n",
                            (int)maxlen, sdesc, cb->helpmsg);
                    g_free(sdesc);
                }
            }
        }
    }

    display_show_message(_("Help"), help->str, maxlen + 2);
    g_string_free(help, true);
}

static display_window *display_window_new(int x1, int y1, int width,
                                          int height, const char *title)
{
    display_window *dwin = g_malloc0(sizeof(display_window));

    dwin->x1 = x1;
    dwin->y1 = y1;
    dwin->width = width;
    dwin->height = height;

    dwin->window = newwin(dwin->height, dwin->width, dwin->y1, dwin->x1);
    keypad(dwin->window, true);

    /* fill window background */
    wbkgd(dwin->window, CP_UI_FG);

    /* draw borders */
    wborder(
        dwin->window,
        ACS_VLINE | CP_UI_BORDER,
        ACS_VLINE | CP_UI_BORDER,
        ACS_HLINE | CP_UI_BORDER,
        ACS_HLINE | CP_UI_BORDER,
        ACS_ULCORNER | CP_UI_BORDER,
        ACS_URCORNER | CP_UI_BORDER,
        ACS_LLCORNER | CP_UI_BORDER,
        ACS_LRCORNER | CP_UI_BORDER
    );

    /* set the window title */
    display_window_update_title(dwin, title);

    /* a close button on the top border (the space freed by moving the
       scroll arrows to the scroll bar) */
    display_window_close_button(dwin, true);

    /* create a panel for the window */
    dwin->panel = new_panel(dwin->window);

    /* add window to the list of opened windows */
    windows = g_list_append(windows, dwin);

    if (nlarn != NULL && nlarn->p != NULL)
    {
        /* repaint the screen if the game has been initialized */
        display_paint_screen(nlarn->p);
    }
    else
    {
        /* refresh panels */
        update_panels();
    }

    return dwin;
}

/* Move the window while the left mouse button, pressed on the
   window's title bar, is held down. Reacts on the mouse event stored
   by display_getch(); returns true when that event grabbed the title
   bar. */
static bool display_window_drag(display_window *dwin)
{
    const MEVENT *me = &display_mouse_event;

    /* only a left button press on the top border starts a drag */
    if (!(me->bstate & BUTTON1_PRESSED)
            || me->y != (int)dwin->y1
            || me->x < (int)dwin->x1
            || me->x >= (int)(dwin->x1 + dwin->width))
    {
        return false;
    }

    /* the grabbed spot shall stay under the pointer while dragging */
    const int grab_x = me->x - dwin->x1;

    int key;
    while ((key = display_getch(dwin->window)) != ERR)
    {
        if (key != KEY_MOUSE)
        {
            /* keyboard input ends the drag; leave the key for the
               window's own input handling */
            ungetch(key);
            break;
        }

        if (me->bstate & BUTTON1_RELEASED)
            break;

        /* clamp the new position to the screen */
        int nx = me->x - grab_x;
        int ny = me->y;
        nx = CLAMP(nx, 0, MAX(0, COLS - (int)dwin->width));
        ny = CLAMP(ny, 0, MAX(0, LINES - (int)dwin->height));

        if ((guint)nx != dwin->x1 || (guint)ny != dwin->y1)
        {
            dwin->x1 = nx;
            dwin->y1 = ny;
            move_panel(dwin->panel, dwin->y1, dwin->x1);
            display_draw();
        }
    }

    return true;
}

int display_window_move(display_window *dwin, int key)
{
    bool need_refresh = true;

    g_assert (dwin != NULL);

    switch (key)
    {
    case KEY_MOUSE:
        /* a mouse event is always consumed by the window system: it
           either drags the window or is ignored, but must never be
           treated as an unhandled key that closes the window */
        display_window_drag(dwin);
        break;

    case 0:
        /* The Windows keys generate two key presses, of which the first
           is a zero. Flush the buffer or the second key code will confuse
           everything. This happens here as all dialogue call this function
           after everything else. */
        flushinp();
        break;

        /* ^left */
    case 541: /* NCurses - Linux */
    case 443: /* PDCurses - Windows */
        if (dwin->x1 > 0) dwin->x1--;
        break;

        /* ^right */
    case 556: /* NCurses - Linux */
    case 444: /* PDCurses - Windows */
        if (dwin->x1 < (COLS - dwin->width)) dwin->x1++;
        break;

        /* ^up */
    case 562: /* NCurses - Linux */
    case 480: /* PDCurses - Windows */
        if (dwin->y1 > 0) dwin->y1--;
        break;

        /* ^down */
    case 521: /* NCurses - Linux */
    case 481: /* PDCurses - Windows */
        if (dwin->y1 < (LINES - dwin->height)) dwin->y1++;
        break;

        /* redraw screen */
    case 12: /* ^L */
#ifdef SDLPDCURSES
    case KEY_RESIZE: /* SDL window size event */
#endif
        clear();
        display_draw();
        break;

#ifdef SDLPDCURSES
    case 13: /* ENTER */
        if (PDC_get_key_modifiers() & PDC_KEY_MODIFIER_ALT)
            display_toggle_fullscreen(true);

        break;
#endif

    default:
        need_refresh = false;
    }

    if (need_refresh)
    {
        move_panel(dwin->panel, dwin->y1, dwin->x1);
        display_draw();
    }

    return need_refresh;
}

static void display_window_update_title(display_window *dwin, const char *title)
{
    g_assert (dwin != NULL && dwin->window != NULL);

    if (dwin->title)
    {
        /* free the previous title */
        g_free(dwin->title);

        /* repaint line to overwrite previous title */
        mvwhline(dwin->window, 0, 2, ACS_HLINE | CP_UI_BORDER,
            dwin->width - 7);
    }

    /* print the provided title */
    if (title && strlen(title))
    {
        /* copy the new title
         * the maximum length is determined by the window width
         * minus the space required for the left corner (3)
         * minus the space required for the right corner
         *       and the scroll marker (7)
         * truncate at a character boundary, not mid-sequence
         */
        const glong tmax = MIN(g_utf8_strlen(title, -1),
                               (glong)(dwin->width - 10));
        dwin->title = g_strndup(title,
                g_utf8_offset_to_pointer(title, tmax) - title);

        /* make sure the first letter of the window title is upper case */
        dwin->title[0] = g_ascii_toupper(dwin->title[0]);

        mvwaprintw(dwin->window, 0, 2, CP_UI_TITLE, " %s ", dwin->title);
    }

    wrefresh(dwin->window);
}

static void display_window_update_caption(display_window *dwin, char *caption)
{
    g_assert (dwin != NULL && dwin->window != NULL);

    /* repaint line to overwrite previous captions */
    mvwhline(dwin->window, dwin->height - 1, 3,
        ACS_HLINE | CP_UI_BORDER, dwin->width - 7);

    /* print caption if caption is set */
    if (caption && strlen(caption))
    {
        mvwcprintw(dwin->window, CP_UI_BRIGHT_FG, COLOURLESS, UI_BG,
                dwin->height - 1, 3, " %s ", caption);
    }

    if (caption)
    {
        /* free the provided caption */
        g_free(caption);
    }

    wrefresh(dwin->window);
}

/* Draw a vertical scroll bar on the window's right border: a ▲ button at
   the top, a ▼ button at the bottom and, between them, a track holding a
   thumb whose size and position reflect the visible fraction and the
   scroll offset. When everything fits, the plain border is restored. */
static void display_window_scrollbar(display_window *dwin, guint offset,
                                     guint visible, guint total)
{
    g_assert (dwin != NULL && dwin->window != NULL);

    /* no track paging unless a track is drawn below */
    display_scrollbar.col = -1;

    const int col = (int)dwin->width - 1;
    const int top = 1;
    const int bottom = (int)dwin->height - 2;

    /* nothing to scroll (or the window is too small): plain border */
    if (total <= visible || bottom < top)
    {
        for (int y = top; y <= bottom; y++)
            mvwaddch(dwin->window, y, col, ACS_VLINE | CP_UI_BORDER);
        return;
    }

    /* the arrow buttons, dimmed at their respective end of travel */
    mvwaprintw(dwin->window, top, col,
            offset > 0 ? CP_UI_BRIGHT_FG : CP_UI_BORDER, "\xE2\x96\xB2");
    mvwaprintw(dwin->window, bottom, col,
            (offset + visible) < total ? CP_UI_BRIGHT_FG : CP_UI_BORDER,
            "\xE2\x96\xBC");

    /* the track sits between the two arrows */
    const int track_top = top + 1;
    const int track_h = bottom - track_top;

    if (track_h < 1)
        return;

    /* thumb size proportional to the visible fraction, position
       proportional to the scroll offset */
    int thumb_h = (int)((guint64)track_h * visible / total);
    if (thumb_h < 1) thumb_h = 1;
    if (thumb_h > track_h) thumb_h = track_h;

    const guint range = total - visible;
    const int travel = track_h - thumb_h;
    int thumb_pos = (range > 0) ? (int)((guint64)travel * offset / range) : 0;
    thumb_pos = CLAMP(thumb_pos, 0, travel);

    /* remember the track and thumb in screen coordinates, so a click on
       the track can be turned into a page up/down */
    display_scrollbar.col = (int)dwin->x1 + col;
    display_scrollbar.track_top = (int)dwin->y1 + track_top;
    display_scrollbar.track_bottom = (int)dwin->y1 + track_top + track_h - 1;
    display_scrollbar.thumb_top = (int)dwin->y1 + track_top + thumb_pos;
    display_scrollbar.thumb_bottom = display_scrollbar.thumb_top + thumb_h - 1;

    for (int i = 0; i < track_h; i++)
    {
        if (i >= thumb_pos && i < thumb_pos + thumb_h)
        {
            /* thumb: full block */
            mvwaprintw(dwin->window, track_top + i, col, CP_UI_BRIGHT_FG,
                    "\xE2\x96\x88");
        }
        else
        {
            mvwaddch(dwin->window, track_top + i, col, ACS_VLINE | CP_UI_BORDER);
        }
    }
}

static display_window *display_item_details(guint x1, guint y1, guint width,
                                            item *it, player *p, bool shop)
{
    /* determine if the item is known or displayed in the shop */
    const bool known = shop | player_item_known(p, it);

    /* the detailed item description */
    char *msg = item_detailed_description(it, known, shop);

    /* the pop-up window created by display_popup */
    display_window *idpop = display_popup(x1, y1, width, _("Item details"), msg, 0);

    /* tidy up */
    g_free(msg);

    return idpop;
}

static void display_spheres_paint(sphere *s, player *p)
{
    /* check if sphere is on current level */
    if (Z(s->pos) != Z(p->pos))
        return;

    if (game_fullvis(nlarn) || fov_get(p->fv, s->pos))
    {
        mvaddwach(Y(s->pos), X(s->pos), COLOR_PAIR(BRIGHT_MAGENTA), '0');
    }
}

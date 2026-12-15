/*
 * pathfinding.h
 * Copyright (C) 2009-2020 Joachim de Groot <jdegroot@web.de>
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

#ifndef PATHFINDING_H
#define PATHFINDING_H

#include <glib.h>

#include "map.h"

/* Structure for path elements */
typedef struct path_element
{
    position pos;
    guint32 g_score;
    guint32 h_score;
    bool in_closed;
    struct path_element* parent;
} path_element;

/* opaque binary min-heap of open path_elements, ordered by g_score + h_score;
   defined in pathfinding.c */
typedef struct path_heap path_heap;

typedef struct path
{
    GQueue *path;
    GHashTable *nodes;  /* position.val -> the one path_element for that
                            position seen so far during this search */
    path_heap *open;
    position start;
    position goal;
} path;

/**
 * @brief Find a path between two positions
 *
 * @param m the map to work on
 * @param start the starting position
 * @param goal the destination
 * @param element the map_element_t that can be travelled
 * @return a path or NULL if none could be found
 */
path *path_find(map *m, position start, position goal,
                map_element_t element);

/**
 * @brief Free memory allocated for a given path.
 *
 * @param path a path returned by path_find()
 */
void path_destroy(path *path);

#endif
